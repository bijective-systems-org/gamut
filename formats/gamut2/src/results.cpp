#include "results.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <type_traits>

#include "align.hpp"
#include "compose.hpp"
#include "names.hpp"
#include "storage.hpp"
#include "types.hpp"

namespace gamut_core {
namespace exchange {

namespace {

using internal::format_i64;

void need(bool ok, const char* rule, const std::string& message, const std::string& path) {
  if (!ok) throw Error(rule, message, path);
}

std::string quoted(const std::string& s) { return "\"" + s + "\""; }

// Runs `compare`, whose refusals call the second study the batch.
template <class Compare>
void of_results(Compare compare) {
  try {
    compare();
  } catch (const Error& e) {
    std::string said = e.what();
    for (std::size_t at = said.find("the batch"); at != std::string::npos;
         at = said.find("the batch", at)) {
      said.replace(at, 9, "the results");
    }
    throw Error(e.rule(), said, e.path());
  }
}

const std::size_t kNoRow = std::numeric_limits<std::size_t>::max();

// Where the values of one quantity come from, row by row of the base: from
// the base, from the results, or from neither. Both hold the same positions
// for a row, in the same order.
class Rows {
 public:
  // In units of `width` values: where each base row's values start, and the
  // end; and where its values are in the results, or kNoRow. Quantities on
  // the same support share these.
  struct Places {
    std::vector<std::size_t> starts, theirs;
  };
  Rows(std::shared_ptr<const Places> places, std::size_t width)
      : places_(std::move(places)), width_(width) {}

  std::size_t rows() const { return places_->theirs.size(); }
  std::size_t size() const { return places_->starts.back() * width_; }
  std::size_t start(std::size_t r) const { return places_->starts[r] * width_; }
  std::size_t theirs(std::size_t r) const {
    return places_->theirs[r] == kNoRow ? kNoRow : places_->theirs[r] * width_;
  }
  // The row that holds the value `at`; `at` < size().
  std::size_t row_of(std::size_t at) const {
    const std::vector<std::size_t>& starts = places_->starts;
    return static_cast<std::size_t>(
        std::upper_bound(starts.begin(), starts.end(), at / width_) - starts.begin() - 1);
  }

 private:
  std::shared_ptr<const Places> places_;
  std::size_t width_;
};

// Both sides of one value or its code.
template <class T>
struct Sides {
  Array<T> mine, theirs;                          // `mine` empty for a new quantity
  Array<std::uint8_t> my_codes, their_codes;      // empty: all present
  std::uint8_t missing = kPresent;                // of a new quantity's rows without results
};

// Reads the merged values and codes of a quantity: a value the base has, or
// else the results' value and code. That equal places hold equal values is
// decided before.
template <class T>
class Merge {
 public:
  Merge(Sides<T> sides, std::shared_ptr<const Rows> rows)
      : sides_(std::move(sides)), rows_(std::move(rows)), mine_(sides_.mine),
        theirs_(sides_.theirs), my_codes_(sides_.my_codes), their_codes_(sides_.their_codes) {}

  std::size_t size() const { return rows_->size(); }

  // Calls visit(at, n, mine, my_codes, theirs, their_codes) for the parts of
  // rows within [first, first + n), `at` from `first` on; the pointers are
  // null where a side has no values, or no codes since all are present.
  template <class Visit>
  void each_part(std::size_t first, std::size_t n, Visit visit) {
    if (n == 0) return;
    std::size_t r = rows_->row_of(first);
    const std::size_t end = first + n;
    for (std::size_t at = first; at < end; ++r) {
      std::size_t left = std::min(end, rows_->start(r + 1)) - at;
      while (left > 0) {
        const std::size_t part = std::min(left, kPart);
        const std::size_t inside = at - rows_->start(r);
        const bool results = rows_->theirs(r) != kNoRow;
        const std::size_t there = results ? rows_->theirs(r) + inside : 0;
        const bool base = !sides_.mine.empty();
        visit(at - first, part, base ? mine_.at(at, part) : nullptr,
              base && !sides_.my_codes.empty() ? my_codes_.at(at, part) : nullptr,
              results ? theirs_.at(there, part) : nullptr,
              results && !sides_.their_codes.empty() ? their_codes_.at(there, part) : nullptr);
        at += part;
        left -= part;
      }
    }
  }

  void values(std::size_t first, std::size_t n, T* out) {
    each_part(first, n, [&](std::size_t at, std::size_t part, const T* mine,
                            const std::uint8_t* my_codes, const T* theirs, const std::uint8_t*) {
      for (std::size_t k = 0; k < part; ++k) {
        const bool have = mine != nullptr && (my_codes == nullptr || my_codes[k] == kPresent);
        out[at + k] = have ? mine[k] : theirs != nullptr ? theirs[k]
                             : mine != nullptr           ? mine[k]
                                                         : missing_value();
      }
    });
  }

  void codes(std::size_t first, std::size_t n, std::uint8_t* out) {
    each_part(first, n, [&](std::size_t at, std::size_t part, const T* mine,
                            const std::uint8_t* my_codes, const T* theirs,
                            const std::uint8_t* their_codes) {
      for (std::size_t k = 0; k < part; ++k) {
        out[at + k] = code(mine, my_codes, theirs, their_codes, k);
      }
    });
  }

  // The code of the merged value: the results' only where they have a value
  // or the base has nothing at all.
  std::uint8_t code(const T* mine, const std::uint8_t* my_codes, const T* theirs,
                    const std::uint8_t* their_codes, std::size_t k) const {
    const std::uint8_t there = theirs == nullptr ? sides_.missing
                               : their_codes == nullptr ? kPresent
                                                        : their_codes[k];
    if (mine == nullptr) return there;
    const std::uint8_t here = my_codes == nullptr ? kPresent : my_codes[k];
    return here == kPresent || theirs == nullptr || there != kPresent ? here : kPresent;
  }

 private:
  static T missing_value() {
    if constexpr (std::is_floating_point<T>::value) return std::numeric_limits<T>::quiet_NaN();
    return kNetcdfFillInt64;   // never used: an integer misses no value
  }
  static constexpr std::size_t kPart = std::size_t(1) << 18;

  Sides<T> sides_;
  std::shared_ptr<const Rows> rows_;
  Window<T> mine_, theirs_;
  Window<std::uint8_t> my_codes_, their_codes_;
};

template <class T>
class MergedValues : public Source<T> {
 public:
  explicit MergedValues(std::shared_ptr<Merge<T>> merge) : merge_(std::move(merge)) {}
  std::size_t size() const override { return merge_->size(); }
  void read(std::size_t first, std::size_t n, T* out) const override {
    merge_->values(first, n, out);
  }

 private:
  std::shared_ptr<Merge<T>> merge_;
};

template <class T>
class MergedCodes : public Source<std::uint8_t> {
 public:
  explicit MergedCodes(std::shared_ptr<Merge<T>> merge) : merge_(std::move(merge)) {}
  std::size_t size() const override { return merge_->size(); }
  void read(std::size_t first, std::size_t n, std::uint8_t* out) const override {
    merge_->codes(first, n, out);
  }

 private:
  std::shared_ptr<Merge<T>> merge_;
};

// Whether two values are the same bits.
template <class T>
bool equal_bits(T a, T b) {
  return std::memcmp(&a, &b, sizeof a) == 0;
}

class Adding {
 public:
  Adding(const Study& base, const Study& results, const ResultsOptions& options)
      : base_(base), results_(results), options_(options) {}

  AddedResults add(std::int64_t revision);

 private:
  void check_inputs() const;
  void check_belong() const;
  void join_rows();
  void add_supports();
  void add_axes();
  void check_labels();
  void change_status();
  void add_mesh_labels();
  void add_correspondences();
  void add_quantities();
  // The shared supports' rows select the same instances.
  void check_instances(const Support& mine, const Support& theirs) const;
  // A moving or changing support that the base lacks, its rows in the base's
  // order.
  Support reordered(const Support& theirs);
  // Whether `name` is new; refuses a name that names something else in the
  // base than among `mine`.
  template <class T>
  const T* shared(const std::vector<T>& mine, const std::string& name, const std::string& path);
  // The merged quantity `q` of the results, `mine` the base's or null.
  void add_quantity(const Quantity& q, const Quantity* mine);
  template <class T>
  void merge(Quantity& out, const Quantity& q, const Quantity* mine, std::shared_ptr<Rows> rows,
             const PositionMap* map, std::size_t block);
  void keep_display(std::string& mine, const std::string& theirs, const std::string& path) const;

  bool all_rows() const { return row_of_.size() == base_.rows.size(); }

  const Study& base_;
  const Study& results_;
  const ResultsOptions& options_;
  AddedResults out_;
  std::vector<std::size_t> row_of_;       // each results row's position in the base
  std::vector<std::size_t> result_of_;    // each base row's position in the results, or kNoRow
  std::map<std::string, SupportPlan> plans_;   // of the supports both hold
  std::map<std::string, std::shared_ptr<const Rows::Places>> places_;   // by what is sampled
  bool any_ = false;                      // something was given for the base's rows
};

void Adding::check_inputs() const {
  const Metadata& m = base_.metadata;
  need(!base_.attribution && !results_.attribution, "P7",
       "a prediction takes no results and is none for another study; its rows and quantities are "
       "fixed by its attribution",
       "attribution");
  const Metadata& r = results_.metadata;
  need(r.marking == m.marking, "R2",
       "the results' marking is not the base's; the new revision keeps the base's, so both carry "
       "the same or none",
       "marking");
  need(!r.has_description() && !r.note && r.keyed_notes.empty(), "R2",
       "the results have a note or description, which the new revision would drop", "the results");
}

void Adding::check_belong() const {
  const Metadata& m = base_.metadata;
  const std::optional<std::string>& from = results_.metadata.computed_from;
  if (!from) {
    need(options_.belong, "R5",
         "the results do not say which study they were computed from (computed_from_version_id), "
         "and equal rows and inputs cannot show it; state that they belong to this base if they do",
         "computed_from_version_id");
    return;
  }
  const bool known = m.version_id == *from || std::find(m.ancestors.begin(), m.ancestors.end(),
                                                        *from) != m.ancestors.end();
  need(known, "R5",
       "the results were computed from the version " + *from +
           ", which is neither this base nor a version it grew from" +
           (m.version_id ? "" : "; the base is of version 3.0 and has no version id"),
       "computed_from_version_id");
}

void Adding::join_rows() {
  need(!results_.rows.empty(), "R5", "the results have no rows", "row");
  row_of_ = row_positions(base_, results_.rows, "R5", "the base");
  result_of_.assign(base_.rows.size(), kNoRow);
  for (std::size_t r = 0; r < row_of_.size(); ++r) result_of_[row_of_[r]] = r;
}

template <class T>
const T* Adding::shared(const std::vector<T>& mine, const std::string& name,
                        const std::string& path) {
  const T* found = named(mine, name);
  if (found == nullptr) {
    of_results([&] { check_unused(base_, name, path); });
  }
  return found;
}

void Adding::keep_display(std::string& mine, const std::string& theirs,
                          const std::string& path) const {
  need(mine.empty() || theirs.empty() || mine == theirs, "R3",
       path + " has another display name in the results than in the base", path);
  if (mine.empty()) mine = theirs;
}

void Adding::check_instances(const Support& mine, const Support& theirs) const {
  const std::string path = support_path(mine.name);
  for (std::size_t r = 0; r < row_of_.size(); ++r) {
    const std::int64_t a =
        mine.instance_ids[static_cast<std::size_t>(mine.selectors[row_of_[r]])];
    const std::int64_t b = theirs.instance_ids[static_cast<std::size_t>(theirs.selectors[r])];
    if (a == b) continue;
    throw Error("R3",
                path + ": row ID " + format_i64(results_.rows[r]) + " has instance ID " +
                    format_i64(a) + " in the base and " + format_i64(b) + " in the results",
                path);
  }
}

Support Adding::reordered(const Support& theirs) {
  const std::string path = support_path(theirs.name);
  need(all_rows(), "R5",
       path + " is new and selects an instance for each row; the results need every row of the "
              "base to add it",
       path);
  Support s = theirs;
  std::vector<std::int64_t> selectors(base_.rows.size());
  for (std::size_t r = 0; r < row_of_.size(); ++r) selectors[row_of_[r]] = theirs.selectors[r];
  s.selectors = std::move(selectors);
  if (s.changing()) {
    s.row_offsets = derive_row_offsets(s.geometry, s.selectors, path);
    s.declared_samples.reset();
    if (s.cells) {
      s.cells->row_offsets = derive_cell_row_offsets(s.cells->instance_offsets, s.selectors, path);
      s.declared_cell_samples.reset();
    }
  }
  return s;
}

void Adding::add_supports() {
  SiteIndex index;
  for (const Support& theirs : results_.supports) {
    const std::string path = support_path(theirs.name);
    const Support* mine = shared(base_.supports, theirs.name, path);
    if (mine == nullptr) {
      out_.next.supports.push_back(theirs.selecting() ? reordered(theirs) : theirs);
      continue;
    }
    of_results([&] {
      SupportPlan& plan = plans_[theirs.name] =
          plan_support(*mine, theirs, results_.rows.size(), index);
      need(plan.added.empty(), "R3",
           plan.added.empty() ? std::string()
                              : path + ": instance ID " +
                                    format_i64(theirs.instance_ids[plan.added.front()]) +
                                    " of the batch is not in the base",
           path);
    });
    if (mine->selecting()) check_instances(*mine, theirs);
    for (Support& s : out_.next.supports) {
      if (s.name == theirs.name) keep_display(s.display, theirs.display, path);
    }
  }
}

void Adding::add_axes() {
  for (const Axis& theirs : results_.axes) {
    const std::string path = axis_path(theirs.name);
    const Axis* mine = shared(base_.axes, theirs.name, path);
    if (mine == nullptr) {
      out_.next.axes.push_back(theirs);
      continue;
    }
    of_results([&] { same_axis(*mine, theirs); });
    for (Axis& a : out_.next.axes) {
      if (a.name == theirs.name) keep_display(a.display, theirs.display, path);
    }
  }
}

void Adding::check_labels() {
  for (const RowLabel& theirs : results_.labels) {
    const std::string path = label_path(theirs.name);
    const RowLabel* mine = shared(base_.labels, theirs.name, path);
    need(mine != nullptr, "R3", path + " of the results is not a row label of the base", path);
    of_results([&] { same_label(*mine, theirs); });
    for (RowLabel& l : out_.next.labels) {
      if (l.name == theirs.name) keep_display(l.display, theirs.display, path);
    }
    // What a run has become can differ from what it was when it was handed
    // out; the base's status stands unless the caller changes it.
    if (mine->role == kStatusRole) continue;
    for (std::size_t r = 0; r < row_of_.size(); ++r) {
      const std::int64_t a = mine->codes[row_of_[r]], b = theirs.codes[r];
      if (a == b) continue;
      throw Error("R3",
                  path + ": row ID " + format_i64(results_.rows[r]) + " is " +
                      quoted(mine->categories[static_cast<std::size_t>(a)]) +
                      " in the base and " + quoted(mine->categories[static_cast<std::size_t>(b)]) +
                      " in the results",
                  path);
    }
  }
  need(!results_.generalisation_group ||
           results_.generalisation_group == base_.generalisation_group,
       "R3", "the results' generalisation group is not the base's", kGeneralisationGroupPath);
}

void Adding::change_status() {
  if (options_.status.empty()) return;
  RowLabel* label = nullptr;
  for (RowLabel& l : out_.next.labels) {
    if (l.role == kStatusRole) label = &l;
  }
  need(label != nullptr, "R5", "the base has no status label to change", "label");
  const std::string path = label_path(label->name);
  std::vector<std::int64_t> ids;
  for (const auto& change : options_.status) ids.push_back(change.first);
  const std::vector<std::size_t> rows = row_positions(results_, ids, "R5", "the results");
  std::vector<std::int64_t>& codes = label->codes.edit();
  for (std::size_t k = 0; k < rows.size(); ++k) {
    const std::string& category = options_.status[k].second;
    const auto at = std::find(label->categories.begin(), label->categories.end(), category);
    need(at != label->categories.end(), "R5",
         path + " has no category " + quoted(category), path);
    codes[row_of_[rows[k]]] = at - label->categories.begin();
  }
}

void Adding::add_mesh_labels() {
  for (const MeshLabel& theirs : results_.mesh_labels) {
    const std::string path = mesh_label_path(theirs.name);
    const MeshLabel* mine = shared(base_.mesh_labels, theirs.name, path);
    if (mine != nullptr) {
      of_results([&] {
        same_mesh_label(*mine, theirs, *base_.find_support(mine->support),
                        *results_.find_support(theirs.support), plans_.at(mine->support));
      });
      for (MeshLabel& l : out_.next.mesh_labels) {
        if (l.name == theirs.name) keep_display(l.display, theirs.display, path);
      }
      continue;
    }
    // On a support of the base it would follow the results' order of sites.
    need(base_.find_support(theirs.support) == nullptr, "R3",
         path + " is a new mesh label of a support that the base has; results add mesh labels "
                "with new supports alone",
         path);
    out_.next.mesh_labels.push_back(theirs);
  }
}

void Adding::add_correspondences() {
  for (const Correspondence& theirs : results_.correspondences) {
    const std::string path = correspondence_path(theirs.name);
    const Correspondence* mine = shared(base_.correspondences, theirs.name, path);
    if (mine == nullptr) {
      out_.next.correspondences.push_back(theirs);
      continue;
    }
    of_results([&] { same_correspondence(*mine, theirs); });
    for (Correspondence& c : out_.next.correspondences) {
      if (c.name == theirs.name) keep_display(c.display, theirs.display, path);
    }
  }
}

template <class T>
void Adding::merge(Quantity& out, const Quantity& q, const Quantity* mine,
                   std::shared_ptr<Rows> rows, const PositionMap* map, std::size_t block) {
  const std::string path = quantity_path(q.name);
  Sides<T> sides;
  if (mine != nullptr) {
    sides.mine = *mine->values.as<T>();
    sides.my_codes = mine->reasons;
  }
  sides.theirs = aligned(*q.values.as<T>(), map, block);
  sides.their_codes = aligned(q.reasons, map, block);
  if (mine == nullptr && !all_rows()) {
    need(q.values.dtype() != DType::Int64, "R5",
         path + " is a new int64 quantity, which misses no value; the results need every row of "
                "the base to add it",
         path);
    need(options_.missing.has_value() || rows->size() == 0, "R5",
         path + " is new and the results lack " +
             std::to_string(base_.rows.size() - row_of_.size()) +
             " rows of the base; name the reason why their values are missing",
         path);
    sides.missing = options_.missing.value_or(kUnspecified);
  }
  const auto merge = std::make_shared<Merge<T>>(sides, rows);
  // One pass over both decides the values given again and what is still
  // missing; writing makes the second.
  const bool input = !q.role.empty();
  bool missing = false;
  for (std::size_t r = 0; r < rows->rows(); ++r) {
    const std::size_t first = rows->start(r), n = rows->start(r + 1) - first;
    if (rows->theirs(r) == kNoRow && mine != nullptr && mine->reasons.empty()) continue;
    merge->each_part(first, n, [&](std::size_t at, std::size_t part, const T* a,
                                   const std::uint8_t* a_codes, const T* b,
                                   const std::uint8_t* b_codes) {
      for (std::size_t k = 0; k < part; ++k) {
        missing = missing || merge->code(a, a_codes, b, b_codes, k) != kPresent;
        if (b == nullptr || (b_codes != nullptr && b_codes[k] != kPresent)) continue;
        if (a == nullptr || (a_codes != nullptr && a_codes[k] != kPresent)) {
          ++out_.added;
          continue;
        }
        if (equal_bits(a[k], b[k])) {
          if (!input) ++out_.repeated;
          continue;
        }
        throw Error(input ? "R3" : "R6",
                    path + ": row ID " + format_i64(base_.rows[r]) + " has " +
                        shown(a[k]) + " in the base and " + shown(b[k]) + " in the results, at " +
                        "value " + std::to_string(at + k) + " of the row" +
                        (input ? "; an input is the same in both"
                               : "; results fill in what is missing and replace nothing"),
                    path);
      }
    });
  }
  if (input) return;   // equal, so the base's stand
  any_ = true;
  out.values = QuantityValues(Array<T>(std::make_shared<MergedValues<T>>(merge)));
  out.reasons = missing ? Array<std::uint8_t>(std::make_shared<MergedCodes<T>>(merge))
                        : Array<std::uint8_t>();
}

void Adding::add_quantity(const Quantity& q, const Quantity* mine) {
  const std::string path = quantity_path(q.name);
  if (mine != nullptr) {
    of_results([&] { same_quantity(*mine, q); });
  } else {
    need(q.role.empty(), "R5",
         path + " is an input that the base lacks; results add results", path);
    need(q.association != Association::Constant, "R5",
         path + " is a constant that the base lacks; a constant belongs to the whole study, and "
                "results add results", path);
  }
  Quantity out = mine != nullptr ? *mine : q;
  if (mine != nullptr) keep_display(out.display, q.display, path);
  if (q.association != Association::Constant) {
    // The base's rows on the quantity's own dimensions.
    const Support* support = q.support.empty() ? nullptr : named(out_.next.supports, q.support);
    const Support* theirs = q.support.empty() ? nullptr : results_.find_support(q.support);
    const bool cells = q.association == Association::Cell;
    const QuantityShape shape = shape_of(results_, q);
    const std::size_t block =
        static_cast<std::size_t>(shape.trailing(shape.dims.size() - q.axes.size()).values());
    const bool packed = support != nullptr && support->changing();
    std::shared_ptr<const Rows::Places>& places =
        places_[packed ? q.support + (cells ? "/cells" : "/sites") : std::string()];
    if (!places) {
      auto made = std::make_shared<Rows::Places>();
      made->starts.push_back(0);
      const auto offsets = [&](const Support& s) -> const Array<std::int64_t>& {
        return cells ? s.cells->row_offsets : s.row_offsets;
      };
      for (std::size_t r = 0; r < base_.rows.size(); ++r) {
        const std::size_t in = result_of_[r];
        made->starts.push_back(packed ? static_cast<std::size_t>(offsets(*support)[r + 1]) : r + 1);
        made->theirs.push_back(in == kNoRow || !packed
                                   ? in
                                   : static_cast<std::size_t>(offsets(*theirs)[in]));
      }
      places = std::move(made);
    }
    const auto rows = std::make_shared<Rows>(
        places, packed ? block : static_cast<std::size_t>(shape.trailing(1).values()));
    const auto plan = plans_.find(q.support);
    const PositionMap* map = plan == plans_.end() ? nullptr
                             : cells              ? &plan->second.cells
                                                  : &plan->second.sites;
    q.values.visit([&](const auto& values) {
      using T = typename std::decay_t<decltype(values)>::value_type;
      merge<T>(out, q, mine, rows, map, block);
    });
  }
  if (mine == nullptr) {
    out_.next.quantities.push_back(std::move(out));
    return;
  }
  for (Quantity& o : out_.next.quantities) {
    if (o.name == q.name) o = std::move(out);
  }
}

void Adding::add_quantities() {
  for (const Quantity& q : results_.quantities) {
    add_quantity(q, shared(base_.quantities, q.name, quantity_path(q.name)));
  }
  need(any_, "R5", "the results hold no result for the base's rows", "the results");
}

AddedResults Adding::add(std::int64_t revision) {
  const Metadata metadata = continued(base_.metadata, revision);
  check_inputs();
  check_belong();
  join_rows();
  Study& next = out_.next;
  next = base_;
  next.stored.reset();
  next.spool.reset();
  next.metadata = metadata;
  next.version = kLatest;
  add_supports();
  add_axes();
  check_labels();
  change_status();
  add_mesh_labels();
  add_correspondences();
  add_quantities();
  // Its values are those of two valid studies. A new support's rows are in
  // another order than they were.
  for (const Support& s : next.supports) {
    if (base_.find_support(s.name) == nullptr) check_support_rows(s, next.rows.size());
  }
  check_links(next);
  check_declarations(next);
  next.decided = true;
  return std::move(out_);
}

}  // namespace

Metadata continued(const Metadata& base, std::int64_t revision) {
  need(!base.computed_from, "R1",
       "the base holds results for rows of another study (computed_from_version_id); add them to "
       "that study instead",
       "computed_from_version_id");
  Metadata next = base;
  if (!next.file_id) next.file_id = new_version_id();
  const std::int64_t parent = base.revision.value_or(1);
  need(revision > parent, "R1",
       "revision " + format_i64(revision) + " is not later than the base's revision " +
           format_i64(parent),
       "revision");
  next.revision = revision;
  next.parent_revision = parent;
  next.ancestors.clear();
  if (base.version_id) {
    next.ancestors.push_back(*base.version_id);
    for (const std::string& id : base.ancestors) {
      if (next.ancestors.size() == kMaxAncestors) break;
      next.ancestors.push_back(id);
    }
  }
  next.version_id.reset();
  next.created.reset();
  next.writer.reset();
  return next;
}

AddedResults add_results(const Study& base, const Study& results, std::int64_t revision,
                         const ResultsOptions& options) {
  need(!options.missing || (*options.missing > kPresent && *options.missing <= kMaxReason), "X12",
       "the reason for missing rows is a reason code of 1 to 4", "missing");
  validate(base);
  validate(results);
  return Adding(base, results, options).add(revision);
}

}  // namespace exchange
}  // namespace gamut_core
