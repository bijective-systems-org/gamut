#include "stored.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <numeric>
#include <set>
#include <type_traits>
#include <tuple>
#include <utility>

#include "capi_common.hpp"
#include "frames.hpp"
#include "storage.hpp"
#include "types.hpp"

namespace gamut_core {
namespace exchange {

namespace {

using internal::Runs;

const std::uint64_t kMostBytes = std::numeric_limits<std::uint64_t>::max();
// What a block is read in, but for a single row that is larger.
const std::size_t kBatchBytes = std::size_t(1) << 26;
// A row above this many bytes is read in parts.
const std::size_t kLargeRow = std::size_t(1) << 26;

void need(bool ok, const char* rule, const std::string& message, const std::string& path) {
  if (!ok) throw Error(rule, message, path);
}

// Whether a failure says something about the file, not about this reader or
// this request.
bool about_the_file(std::exception_ptr failure) {
  try {
    std::rethrow_exception(failure);
  } catch (const Error& e) {
    return !e.rule().empty() && e.rule() != "V1" && e.rule() != "V2";
  } catch (...) {
    return false;
  }
}

// An array that makes its checks before it gives anything out.
template <class T>
class GuardedArray : public Source<T> {
 public:
  using Check = std::function<void(std::size_t, const T*, std::size_t)>;
  GuardedArray(std::shared_ptr<StoredStudy> study, Array<T> raw, std::function<void()> before,
               Check check, Once* own)
      : study_(std::move(study)), raw_(std::move(raw)), before_(std::move(before)),
        check_(std::move(check)), own_(own) {}

  std::size_t size() const override { return raw_.size(); }
  std::size_t step() const override {
    return raw_.source() != nullptr ? raw_.source()->step() : Source<T>::kStep;
  }
  void read(std::size_t first, std::size_t n, T* out) const override {
    checked([&] {
      raw_.read(first, n, out);
      if (check_) check_(first, out, n);
    });
  }
  std::vector<T> whole() const override {
    std::vector<T> out;
    checked([&] {
      out = raw_.source() != nullptr ? raw_.source()->whole() : raw_.held();
      if (check_) check_(0, out.data(), out.size());
    });
    return out;
  }

 private:
  template <class Read>
  void checked(Read read) const {
    if (study_->all_checked()) {
      read();
      return;
    }
    own_->check();
    if (before_) before_();
    try {
      read();
    } catch (...) {
      own_->fail(std::current_exception());
      throw;
    }
  }

  std::shared_ptr<StoredStudy> study_;
  Array<T> raw_;
  std::function<void()> before_;
  Check check_;
  Once* own_;   // in *study_
};

// Consecutive positions merged into runs.
void add_run(Runs& runs, std::size_t first, std::size_t count) {
  if (count == 0) return;
  if (!runs.empty() && static_cast<std::size_t>(runs.back().first + runs.back().second) == first) {
    runs.back().second += static_cast<std::int64_t>(count);
  } else {
    runs.emplace_back(static_cast<std::int64_t>(first), static_cast<std::int64_t>(count));
  }
}

}  // namespace

OpenFile::~OpenFile() {
  // Whichever array was the last, HDF5 closes the file under its lock.
  internal::Lock lock(internal::hdf5_mutex());
  try {
    if (!temporary.empty()) file->discard(temporary);
    file.reset();
  } catch (const std::exception&) {
    // What is left behind has the staging name, which says what it is.
  }
}

void OpenFile::settle(const internal::FileState& opened) {
  settled = opened;
  edges = file->edges();
}

void OpenFile::need_unchanged() {
  if (!settled.exists) return;
  const internal::FileState now = file->state();
  if (now.size == settled.size && now.modified == settled.modified) {
    if (now.touched == settled.touched) return;
    // A new name or permission touches it as much as other bytes under the
    // old time do. Those have other metadata, their version id for one.
    if (file->edges() == edges) {
      settled = now;
      return;
    }
  }
  throw Error("", "the file was changed after the study was opened, so its values may be another "
                  "study's; open it again");
}

void OpenFile::take(std::uint64_t bytes, const std::string& what) {
  need(bytes <= memory && used <= memory - bytes, "V2",
       "all of " + what + " takes " + bytes_text(bytes) + " and the budget is " +
           bytes_text(memory) + (used > 0 ? ", of which " + bytes_text(used) + " are in use" : "") +
           "; read a part of it, or raise the budget",
       what);
  used += bytes;
}

// --- stored arrays -----------------------------------------------------------

template <class T>
StoredArray<T>::StoredArray(std::shared_ptr<OpenFile> file, std::string path, DType mem,
                            std::vector<hsize_t> shape, std::vector<hsize_t> chunk)
    : file_(std::move(file)), path_(std::move(path)), mem_(mem), shape_(std::move(shape)) {
  stride_.assign(shape_.size(), 1);
  for (std::size_t a = shape_.size(); a-- > 0;) {
    stride_[a] = size_;
    size_ *= static_cast<std::size_t>(shape_[a]);
  }
  if (chunk.empty() || size_ == 0) return;
  // The consecutive values that whole chunks hold: a row of chunks on the
  // first axis, or on the first that chunks divide after axes of one entry
  // each. A row that is large by itself is read a chunk at a time.
  std::size_t a = 0;
  while (a + 1 < shape_.size() && chunk[a] == 1 && stride_[a] * sizeof(T) > kLargeRow) ++a;
  step_ = static_cast<std::size_t>(chunk[a]) * stride_[a];
}

template <class T>
std::size_t StoredArray<T>::step() const {
  // Chunks that hold many rows and few positions of each make it large.
  if (step_ > file_->memory / sizeof(T)) {
    throw Error("V2",
                "reading " + path_.substr(1) + " in order takes blocks of " +
                    bytes_text(std::uint64_t(step_) * sizeof(T)) + ", because of the shape of its "
                    "chunks, and the budget is " + bytes_text(file_->memory) + "; raise the budget",
                path_.substr(1));
  }
  return step_;
}

template <class T>
void StoredArray<T>::read_runs(const std::vector<Runs>& runs, T* out, std::size_t n) const {
  internal::Lock lock(internal::hdf5_mutex());
  // Before, since what is known of its chunks holds only for the file it was;
  // and after, so that what was read, was read before any change.
  file_->need_unchanged();
  file_->file->read_runs(path_, mem_, runs, out, n * sizeof(T), read_threads(n * sizeof(T)));
  file_->need_unchanged();
}

// The values [first, first + n) below the positions `prefix` fixes: part of
// one entry of an axis, then whole entries, then part of one again.
template <class T>
void StoredArray<T>::read_box(std::vector<Runs>& prefix, std::size_t first, std::size_t n,
                              T* out) const {
  const std::size_t a = prefix.size();
  const std::size_t stride = stride_[a];
  const auto inside = [&](std::size_t at, std::size_t from, std::size_t count, T* to) {
    prefix.push_back({{static_cast<std::int64_t>(at), 1}});
    read_box(prefix, from, count, to);
    prefix.pop_back();
  };
  if (first % stride != 0 || n < stride) {
    const std::size_t part = std::min(n, stride - first % stride);
    inside(first / stride, first % stride, part, out);
    first += part;
    out += part;
    n -= part;
  }
  if (n >= stride) {
    std::vector<Runs> runs = prefix;
    const std::size_t entries = n / stride;
    runs.push_back({{static_cast<std::int64_t>(first / stride),
                     static_cast<std::int64_t>(entries)}});
    for (std::size_t b = a + 1; b < shape_.size(); ++b) {
      runs.push_back({{0, static_cast<std::int64_t>(shape_[b])}});
    }
    read_runs(runs, out, entries * stride);
    first += entries * stride;
    out += entries * stride;
    n -= entries * stride;
  }
  if (n > 0) inside(first / stride, first % stride, n, out);
}

template <class T>
void StoredArray<T>::read(std::size_t first, std::size_t n, T* out) const {
  if (n == 0) return;
  if (shape_.empty()) {
    internal::Lock lock(internal::hdf5_mutex());
    file_->need_unchanged();
    file_->file->read(path_, mem_, {}, out, sizeof(T));
    file_->need_unchanged();
    return;
  }
  std::vector<Runs> prefix;
  read_box(prefix, first, n, out);
}

template <class T>
std::vector<T> StoredArray<T>::whole() const {
  file_->take(size_ > kMostBytes / sizeof(T) ? kMostBytes : std::uint64_t(size_) * sizeof(T),
              path_.substr(1));
  try {
    std::vector<T> out(size_);
    read(0, size_, out.data());
    return out;
  } catch (...) {
    file_->used -= std::uint64_t(size_) * sizeof(T);
    throw;
  }
}

template class StoredArray<double>;
template class StoredArray<float>;
template class StoredArray<std::int64_t>;
template class StoredArray<std::uint8_t>;

// --- the steps -----------------------------------------------------------------

void Once::fail(std::exception_ptr failure) {
  if (state_ == Failed || !about_the_file(failure)) return;
  state_ = Failed;
  failure_ = std::move(failure);
}

StoredStudy::StoredStudy(Study raw, std::map<std::string, Array<std::int64_t>> positions)
    : raw_(std::move(raw)), positions_(std::move(positions)), supports_(raw_.supports.size()),
      labels_(raw_.labels.size()), axes_(raw_.axes.size()), pairs_(raw_.correspondences.size()),
      mesh_labels_(raw_.mesh_labels.size()), quantities_(raw_.quantities.size()),
      dimensions_(raw_.quantities.size()), frames_(raw_.frames.size()) {
  for (const Quantity& q : raw_.quantities) radii_.push_back(is_radius(raw_, q));
  for (std::size_t i = 0; i < supports_.size(); ++i) {
    if (!raw_.supports[i].changing()) continue;
    supports_[i].instances.assign(raw_.supports[i].instance_ids.size(), false);
    supports_[i].instance_cells = supports_[i].instances;
  }
}

std::shared_ptr<StoredStudy> StoredStudy::make(
    Study raw, std::map<std::string, Array<std::int64_t>> positions) {
  return std::shared_ptr<StoredStudy>(new StoredStudy(std::move(raw), std::move(positions)));
}

std::size_t StoredStudy::support_at(const std::string& name) const {
  std::size_t i = 0;
  while (raw_.supports[i].name != name) ++i;   // decided with the declarations
  return i;
}

void StoredStudy::use_rows() {
  if (all_) return;
  rows_.run([&] { check_rows(raw_.rows); });
}

const UsedCategories& StoredStudy::decide_row_label(const std::string& name) {
  use_rows();
  std::size_t i = 0;
  while (raw_.labels[i].name != name) ++i;   // decided with the declarations
  const RowLabel& l = raw_.labels[i];
  const bool group = l.role == kGroupRole;
  LabelStep& step = labels_[i];
  // Whole-file validation decides validity but does not collect membership.
  if (!all_ || group) {
    step.codes.run([&] { check_row_codes(l, group ? &step.used : nullptr); });
  }
  return step.used;
}

void StoredStudy::use_support(std::size_t i) {
  if (all_) return;
  supports_[i].own.check();
  use_rows();
  supports_[i].index.run([&] {
    const Support& s = raw_.supports[i];
    const std::string path = support_path(s.name);
    if (s.group) decide_row_label(*s.group);
    check_support_index(s);
    if (s.changing() && s.cells) check_cell_geometry(s);
    check_support_rows(s, raw_.rows.size());
    if (s.changing()) {
      need(static_cast<std::uint64_t>(s.row_offsets.back()) == *s.declared_samples, "X5",
           path + " selects another number of sites than its sample dimension", path);
      need(!s.cells ||
               static_cast<std::uint64_t>(s.cells->row_offsets.back()) == *s.declared_cell_samples,
           "X5", path + " selects another number of cells than its cell sample dimension", path);
    }
    check_grouped_rows(raw_, s);
  });
}

void StoredStudy::use_instance_at(std::size_t i, std::size_t k, bool cells) {
  if (all_) return;
  use_support(i);
  SupportSteps& steps = supports_[i];
  steps.catalog.check();
  if (cells) steps.cells.check();
  std::vector<bool>& done = cells ? steps.instance_cells : steps.instances;
  if (done[k]) return;
  try {
    if (cells) {
      check_instance_cells(raw_.supports[i], k);   // its sites too
    } else {
      check_instance(raw_.supports[i], k);
    }
  } catch (...) {
    (cells ? steps.cells : steps.catalog).fail(std::current_exception());
    throw;
  }
  done[k] = true;
  steps.instances[k] = true;
}

void StoredStudy::use_instance(const std::string& support, std::size_t k, bool cells) {
  use_instance_at(support_at(support), k, cells);
}

void StoredStudy::decide_mesh_label(std::size_t i) {
  if (all_) return;
  const MeshLabel& l = raw_.mesh_labels[i];
  mesh_labels_[i].check();
  use_labeled(support_at(l.support), l.association == Association::Cell);
  mesh_labels_[i].run([&] {
    l.codes.each_block([&](std::size_t first, const std::int64_t* codes, std::size_t n) {
      check_mesh_codes(l, first, codes, n);
    });
  });
}

void StoredStudy::instance_failed(const std::string& support, std::exception_ptr failure) {
  supports_[support_at(support)].own.fail(std::move(failure));
}

const Support& StoredStudy::instance_source(const std::string& support, std::size_t k) {
  const std::size_t i = support_at(support);
  use_instance_at(i, k, raw_.supports[i].cells.has_value());
  return raw_.supports[i];
}

void StoredStudy::use_catalog(std::size_t i) {
  if (all_) return;
  use_support(i);
  if (!raw_.supports[i].changing()) return;
  supports_[i].catalog.run([&] {
    for (std::size_t k = 0; k < supports_[i].instances.size(); ++k) use_instance_at(i, k, false);
  });
}

void StoredStudy::use_labeled(std::size_t i, bool cells) {
  if (all_) return;
  use_catalog(i);
  if (cells) use_cells(i);
}

void StoredStudy::use_cells(std::size_t i) {
  if (all_) return;
  use_support(i);
  supports_[i].cells.run([&] {
    const Support& s = raw_.supports[i];
    check_cells(s, *s.cells, support_path(s.name));
  });
}

void StoredStudy::use_axis(std::size_t i) {
  if (all_) return;
  axes_[i].run([&] {
    const Axis& a = raw_.axes[i];
    const auto stored = positions_.find(a.name);
    if (stored == positions_.end()) {
      check_coordinates(a);
    } else {
      check_positions(a, stored->second);
    }
  });
}

void StoredStudy::use_pairs(std::size_t i) {
  if (all_) return;
  for (const std::string* on : {&raw_.correspondences[i].from, &raw_.correspondences[i].to}) {
    supports_[support_at(*on)].own.check();
  }
  const Correspondence& c = raw_.correspondences[i];
  use_support(support_at(c.from));
  use_support(support_at(c.to));
  pairs_[i].run([&] { check_pairs(raw_, c); });
}

void StoredStudy::use_dimensions(std::size_t i) {
  if (all_) return;
  // A read of the support can have failed since they were decided.
  const std::string& on = raw_.quantities[i].support;
  if (!on.empty()) supports_[support_at(on)].own.check();
  dimensions_[i].run([&] {
    const Quantity& q = raw_.quantities[i];
    if (q.association == Association::Constant) return;
    use_rows();
    if (!q.support.empty()) use_support(support_at(q.support));
    for (const std::string& name : q.axes) {
      std::size_t a = 0;
      while (raw_.axes[a].name != name) ++a;
      use_axis(a);
    }
  });
}

template <class T>
void StoredStudy::check_read(std::size_t quantity, const T* values, const std::uint8_t* codes,
                             std::size_t first, std::size_t n) const {
  const Quantity& q = raw_.quantities[quantity];
  const std::string path = quantity_path(q.name);
  check_value_block(values, codes, first, n, path);
  if (q.relation.statistic == kStdStatistic) check_deviations(values, n, path);
  if (radii_[quantity]) check_radii(values, n, path);
}

template <class T>
std::size_t StoredStudy::read_block(const Quantity& q, const Block& b, T* values,
                                    std::uint8_t* reasons,
                                    const std::function<void(std::size_t)>& decide) {
  std::size_t i = 0;
  while (raw_.quantities[i].name != q.name) ++i;
  quantities_[i].check();
  use_dimensions(i);
  const Quantity& stored = raw_.quantities[i];
  if (!all_) {
    if (b.packed) {
      const std::size_t s = support_at(q.support);
      for (const std::size_t r : b.rows) {
        use_instance_at(s, static_cast<std::size_t>(raw_.supports[s].selectors[r]), false);
      }
    }
  }
  const std::size_t n = static_cast<std::size_t>(b.shape.size.values());
  if (n == 0) {
    decide(0);
    return 0;
  }

  const std::size_t rank = b.shape.dims.size();
  const std::size_t width = static_cast<std::size_t>(b.shape.trailing(1).values());
  const std::size_t most = std::max<std::size_t>(1, kBatchBytes / sizeof(T));
  std::vector<Segment> segments;
  if (b.packed) {
    // In pieces that a batch holds.
    const std::size_t per = std::max<std::size_t>(1, most / width);
    for (const Segment& s : b.segments) {
      for (std::size_t from = 0; from < s.count || from == 0; from += per) {
        segments.push_back({s.first + from, std::min(per, s.count - from)});
      }
    }
  } else {
    for (const std::size_t r : b.rows) segments.push_back({r, 1});
  }
  std::vector<Runs> runs(rank);
  for (std::size_t d = 1; d < rank; ++d) {
    add_run(runs[d], static_cast<std::size_t>(b.start[d]),
            static_cast<std::size_t>(b.shape.dims[d].extent));
  }
  const auto read = [&](const auto& array, auto* out, std::size_t count) {
    using V = std::remove_pointer_t<decltype(out)>;
    const auto* source = dynamic_cast<const StoredArray<V>*>(array.source());
    need(source != nullptr, "", "a stored quantity has no stored values", "");
    source->read_runs(runs, out, count);
  };

  // Some segments at a time, each batch read in rising order. Where that is
  // the caller's order the values go straight to the caller, and otherwise
  // through a buffer of a batch. The caller keeps them only once all are
  // decided.
  std::vector<T> held;
  std::vector<std::uint8_t> codes;
  std::size_t missing = 0;
  try {
    std::size_t at = 0;   // where the batch starts in the block
    for (std::size_t first = 0; first < segments.size();) {
      std::size_t last = first, count = 0;
      while (last < segments.size() &&
             (last == first || count + segments[last].count * width <= most)) {
        count += segments[last++].count * width;
      }
      std::vector<std::size_t> order(last - first);
      std::iota(order.begin(), order.end(), first);
      const auto before = [&](std::size_t x, std::size_t y) {
        return segments[x].first < segments[y].first;
      };
      const bool rising = std::is_sorted(order.begin(), order.end(), before);
      if (!rising) std::sort(order.begin(), order.end(), before);
      runs[0].clear();
      for (const std::size_t k : order) add_run(runs[0], segments[k].first, segments[k].count);
      if (count > most && rank > 1) {
        // One row that is larger, in the caller's order: pieces along the
        // first axis whose entries fit, for each position of those before it.
        std::size_t axis = 1;
        while (axis + 1 < rank && b.shape.trailing(axis + 1).values() > most) ++axis;
        const std::size_t inner =
            axis + 1 < rank ? static_cast<std::size_t>(b.shape.trailing(axis + 1).values()) : 1;
        const std::size_t per = std::max<std::size_t>(1, most / inner);
        const std::vector<Runs> all = runs;
        const auto entries = static_cast<std::size_t>(b.shape.dims[axis].extent);
        for (std::size_t end = at + count; at < end;) {
          // Where the piece starts, from its place in the row.
          std::size_t place = (at + count - end) / inner;
          const std::size_t from = place % entries;
          place /= entries;
          for (std::size_t d = axis; d-- > 1;) {
            const auto extent = static_cast<std::size_t>(b.shape.dims[d].extent);
            runs[d].clear();
            add_run(runs[d], static_cast<std::size_t>(b.start[d]) + place % extent, 1);
            place /= extent;
          }
          const std::size_t part = std::min(per, entries - from), n_here = part * inner;
          runs[axis].clear();
          add_run(runs[axis], static_cast<std::size_t>(b.start[axis]) + from, part);
          if (values == nullptr) held.resize(n_here);
          T* const into = values != nullptr ? values + at : held.data();
          codes.resize(stored.reasons.empty() ? 0 : n_here);
          read(*stored.values.as<T>(), into, n_here);
          if (!codes.empty()) read(stored.reasons, codes.data(), n_here);
          if (!all_) check_read(i, into, codes.empty() ? nullptr : codes.data(), at, n_here);
          for (const std::uint8_t c : codes) missing += c != kPresent ? 1 : 0;
          if (reasons != nullptr && codes.empty()) std::memset(reasons + at, kPresent, n_here);
          if (reasons != nullptr && !codes.empty()) std::copy_n(codes.data(), n_here, reasons + at);
          at += n_here;
        }
        runs = all;
        first = last;
        continue;
      }
      const bool direct = rising && values != nullptr;
      if (!direct) held.resize(count);
      T* const into = direct ? values + at : held.data();
      codes.resize(stored.reasons.empty() ? 0 : count);
      if (count > 0) {
        read(*stored.values.as<T>(), into, count);
        if (!codes.empty()) read(stored.reasons, codes.data(), count);
        if (!all_) check_read(i, into, codes.empty() ? nullptr : codes.data(), at, count);
      }
      for (const std::uint8_t c : codes) missing += c != kPresent ? 1 : 0;

      std::vector<std::size_t> to(last - first);   // where each segment starts in the batch
      std::size_t start = 0;
      for (std::size_t k = first; k < last; ++k) {
        to[k - first] = start;
        start += segments[k].count * width;
      }
      std::size_t from = 0;
      for (const std::size_t k : order) {
        const std::size_t n_here = segments[k].count * width, there = at + to[k - first];
        if (values != nullptr && !direct) std::copy_n(held.data() + from, n_here, values + there);
        if (reasons != nullptr && !codes.empty()) {
          std::copy_n(codes.data() + from, n_here, reasons + there);
        }
        from += n_here;
      }
      if (reasons != nullptr && codes.empty()) std::memset(reasons + at, kPresent, count);
      at += count;
      first = last;
    }
    decide(missing);
  } catch (...) {
    if (values != nullptr) std::fill(values, values + n, no_value<T>());
    if (reasons != nullptr) std::memset(reasons, kUnspecified, n);
    quantities_[i].fail(std::current_exception());
    throw;
  }
  return missing;
}

template std::size_t StoredStudy::read_block(const Quantity&, const Block&, double*, std::uint8_t*,
                                             const std::function<void(std::size_t)>&);
template std::size_t StoredStudy::read_block(const Quantity&, const Block&, float*, std::uint8_t*,
                                             const std::function<void(std::size_t)>&);
template std::size_t StoredStudy::read_block(const Quantity&, const Block&, std::int64_t*,
                                             std::uint8_t*,
                                             const std::function<void(std::size_t)>&);

void StoredStudy::check_all() {
  if (all_) return;
  whole_.run([&] {
    for (std::size_t i = 0; i < axes_.size(); ++i) use_axis(i);
    for (std::size_t i = 0; i < supports_.size(); ++i) use_support(i);
    try {
      validate(raw_);
    } catch (const Error& e) {
      fail_named(e.path());
      throw;
    }
  });
  all_ = true;
}

// Some rules are decided only when everything is checked, such as a reason
// plane of zeros. What they refuse is refused to later reads too. `path` is
// an object's own ("quantity/y"), or for a damaged chunk its dataset's.
void StoredStudy::fail_named(const std::string& path) {
  std::vector<std::tuple<std::string, std::string, Once*>> objects;   // name, path, its step
  const auto list = [&](const auto& items, auto path_of, auto step) {
    for (std::size_t i = 0; i < items.size(); ++i) {
      objects.emplace_back(items[i].name, path_of(items[i].name), step(i));
    }
  };
  list(raw_.quantities, quantity_path, [&](std::size_t i) { return &quantities_[i]; });
  list(raw_.supports, support_path, [&](std::size_t i) { return &supports_[i].own; });
  list(raw_.axes, axis_path, [&](std::size_t i) { return &axes_[i]; });
  list(raw_.correspondences, correspondence_path, [&](std::size_t i) { return &pairs_[i]; });
  list(raw_.labels, label_path, [&](std::size_t i) { return &labels_[i].codes; });
  list(raw_.mesh_labels, mesh_label_path, [&](std::size_t i) { return &mesh_labels_[i]; });
  for (const auto& [name, own, step] : objects) {
    if (own == path || holds_part_of(path, name)) step->fail(std::current_exception());
  }
  for (const Frame& f : raw_.frames) {
    if (frame_path(f.name) == path) fail_frame(f.name);
  }
}

void StoredStudy::fail_frame(const std::string& name) {
  std::multimap<std::string, std::string> given_in;
  for (const Frame& f : raw_.frames) given_in.emplace(f.parent, f.name);
  std::set<std::string> failed;
  for (std::vector<std::string> next = {name}; !next.empty();) {
    const std::string one = next.back();
    next.pop_back();
    failed.insert(one);   // no chain of parents returns to a frame
    const auto children = given_in.equal_range(one);
    for (auto at = children.first; at != children.second; ++at) next.push_back(at->second);
  }
  for (std::size_t i = 0; i < frames_.size(); ++i) {
    if (failed.count(raw_.frames[i].name) != 0) frames_[i].fail(std::current_exception());
  }
  for (std::size_t i = 0; i < supports_.size(); ++i) {
    if (failed.count(raw_.supports[i].frame) != 0) supports_[i].own.fail(std::current_exception());
  }
  for (std::size_t i = 0; i < quantities_.size(); ++i) {
    if (failed.count(raw_.quantities[i].component.frame) != 0) {
      quantities_[i].fail(std::current_exception());
    }
  }
}

template <class T>
Array<T> StoredStudy::guarded(const Array<T>& raw, std::function<void()> before,
                              std::function<void(std::size_t, const T*, std::size_t)> check,
                              Once* own) {
  if (raw.empty()) return raw;
  return Array<T>(std::make_shared<GuardedArray<T>>(shared_from_this(), raw, std::move(before),
                                                    std::move(check), own));
}

Study StoredStudy::study() {
  Study s = raw_;
  s.stored = shared_from_this();
  s.rows = guarded<std::int64_t>(raw_.rows, [this] { use_rows(); }, {}, &rows_);
  for (std::size_t i = 0; i < s.labels.size(); ++i) {
    s.labels[i].codes = guarded<std::int64_t>(
        raw_.labels[i].codes, [this] { use_rows(); },
        [this, i](std::size_t first, const std::int64_t* codes, std::size_t n) {
          check_row_codes(raw_.labels[i], first, codes, n);
        },
        &labels_[i].codes);
  }
  for (std::size_t i = 0; i < s.supports.size(); ++i) {
    Support& out = s.supports[i];
    const Support& in = raw_.supports[i];
    SupportSteps& steps = supports_[i];
    const auto index = [this, i] { use_support(i); };
    const auto catalog = [this, i] { use_catalog(i); };
    const auto cells = [this, i] { use_cells(i); };
    out.instance_ids = guarded<std::int64_t>(in.instance_ids, index, {}, &steps.own);
    out.geometry = guarded<std::int64_t>(in.geometry, index, {}, &steps.own);
    out.reasons = guarded<std::uint8_t>(in.reasons, index, {}, &steps.own);
    out.selectors = guarded<std::int64_t>(in.selectors, index, {}, &steps.own);
    out.row_offsets = guarded<std::int64_t>(in.row_offsets, index, {}, &steps.own);
    out.site_ids = guarded<std::int64_t>(in.site_ids, catalog, {}, &steps.own);
    out.points = guarded<double>(
        in.points, catalog,
        [this, i](std::size_t first, const double* v, std::size_t n) {
          check_points(raw_.supports[i], v, first, n);
        },
        &steps.own);
    if (!in.cells) continue;
    out.cells->instance_offsets =
        guarded<std::int64_t>(in.cells->instance_offsets, index, {}, &steps.own);
    out.cells->row_offsets = guarded<std::int64_t>(in.cells->row_offsets, index, {}, &steps.own);
    out.cells->ids = guarded<std::int64_t>(in.cells->ids, cells, {}, &steps.own);
    out.cells->types = guarded<std::uint8_t>(in.cells->types, cells, {}, &steps.own);
    out.cells->offsets = guarded<std::int64_t>(in.cells->offsets, cells, {}, &steps.own);
    out.cells->node_ids = guarded<std::int64_t>(in.cells->node_ids, cells, {}, &steps.own);
  }
  for (std::size_t i = 0; i < s.mesh_labels.size(); ++i) {
    const std::size_t support = support_at(raw_.mesh_labels[i].support);
    const bool cell = raw_.mesh_labels[i].association == Association::Cell;
    s.mesh_labels[i].codes = guarded<std::int64_t>(
        raw_.mesh_labels[i].codes, [this, support, cell] { use_labeled(support, cell); },
        [this, i](std::size_t first, const std::int64_t* codes, std::size_t n) {
          check_mesh_codes(raw_.mesh_labels[i], first, codes, n);
        },
        &mesh_labels_[i]);
  }
  for (std::size_t i = 0; i < s.axes.size(); ++i) {
    s.axes[i].coordinates =
        guarded<double>(raw_.axes[i].coordinates, [this, i] { use_axis(i); }, {}, &axes_[i]);
  }
  for (std::size_t i = 0; i < s.correspondences.size(); ++i) {
    const auto before = [this, i] { use_pairs(i); };
    s.correspondences[i].from_sites =
        guarded<std::int64_t>(raw_.correspondences[i].from_sites, before, {}, &pairs_[i]);
    s.correspondences[i].to_sites =
        guarded<std::int64_t>(raw_.correspondences[i].to_sites, before, {}, &pairs_[i]);
  }
  for (std::size_t i = 0; i < s.quantities.size(); ++i) {
    // Read without a selection: every row, so every instance.
    const auto before = [this, i] {
      use_dimensions(i);
      if (all_ || raw_.quantities[i].association == Association::Constant) return;
      if (!raw_.quantities[i].support.empty()) use_catalog(support_at(raw_.quantities[i].support));
    };
    s.quantities[i].values = raw_.quantities[i].values.visit([&](const auto& values) {
      using T = typename std::decay_t<decltype(values)>::value_type;
      return QuantityValues(guarded<T>(
          values, before,
          [this, i](std::size_t first, const T* v, std::size_t n) {
            const Array<std::uint8_t>& reasons = raw_.quantities[i].reasons;
            std::vector<std::uint8_t> codes(reasons.empty() ? 0 : n);
            reasons.read(first, codes.size(), codes.data());
            check_read(i, v, codes.empty() ? nullptr : codes.data(), first, n);
          },
          &quantities_[i]));
    });
    s.quantities[i].reasons = guarded<std::uint8_t>(
        raw_.quantities[i].reasons, before,
        [this, i](std::size_t first, const std::uint8_t* codes, std::size_t n) {
          raw_.quantities[i].values.visit([&](const auto& values) {
            using T = typename std::decay_t<decltype(values)>::value_type;
            std::vector<T> held(n);
            values.read(first, n, held.data());
            check_read(i, held.data(), codes, first, n);
          });
        },
        &quantities_[i]);
  }
  return s;
}

}  // namespace exchange
}  // namespace gamut_core
