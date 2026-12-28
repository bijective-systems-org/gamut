#include "validate.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <type_traits>

#include "chunk.hpp"
#include "codec.hpp"
#include "h5.hpp"
#include "nearest.hpp"
#include "names.hpp"
#include "reader.hpp"
#include "sha256.hpp"
#include "types.hpp"
#include "units.hpp"

namespace gamut_core {
namespace internal {

bool Report::ok() const { return errors() == 0; }

std::size_t Report::errors() const {
  std::size_t n = 0;
  for (const auto& f : findings) n += f.severity == "error";
  return n;
}

std::size_t Report::warnings() const {
  std::size_t n = 0;
  for (const auto& f : findings) n += f.severity == "warning";
  return n;
}

namespace {


enum class Kind { S, F, I, Bits };   // string, float64, int64, int32-or-int64

using AttrSpec = std::map<std::string, Kind>;

const AttrSpec kRootAttrs = {
    {"format", Kind::S}, {"kind", Kind::S}, {"writer", Kind::S}, {"created", Kind::S},
    {"file_id", Kind::S}, {"title", Kind::S}, {"license", Kind::S}, {"references", Kind::S},
    {"source", Kind::S}, {"portion_marking", Kind::S}, {"generalisation_group", Kind::S},
    {"trained_on", Kind::S}, {"evaluated_from", Kind::S}, {kUnfinished, Kind::S}};
const AttrSpec kParameterAttrs = {{"role", Kind::S}, {"units", Kind::S}, {"lower", Kind::F},
                                  {"upper", Kind::F}, {"run_group", Kind::S}};
const AttrSpec kArrayAttrs = {{"role", Kind::S}, {"units", Kind::S}, {"lower", Kind::F},
                              {"upper", Kind::F}};
const AttrSpec kLabelAttrs = {{"role", Kind::S}, {"category", Kind::S}};
const AttrSpec kResultAttrs = {
    {"role", Kind::S}, {"units", Kind::S}, {"of", Kind::S}, {"statistic", Kind::S},
    {"q", Kind::F}, {"method", Kind::S}, {"with_respect_to", Kind::S}, {"axis", Kind::S},
    {"vector", Kind::S}, {"model", Kind::S}, {"output", Kind::S}, {"coordinates", Kind::S},
    {"_QuantizeBitRoundNumberOfSignificantBits", Kind::Bits}};
const AttrSpec kConstantAttrs = {{"role", Kind::S}, {"units", Kind::S}};
const AttrSpec kMeshAttrs = {{"kind", Kind::S}, {"per", Kind::S}, {"support_id", Kind::S}};
const AttrSpec kCoordinateAttrs = {{"units", Kind::S}, {"model", Kind::S}, {"output", Kind::S}};
const AttrSpec kMeshLabelAttrs = {{"category", Kind::S}};
const AttrSpec kModelAttrs = {{"type", Kind::S}, {"inputs", Kind::S}, {"repr", Kind::S}};
const AttrSpec kNone = {};

// "1 row is", "3 rows are": a count with its noun (and verb) agreeing.
std::string counted(std::int64_t n, const char* one, const char* many) {
  return std::to_string(n) + " " + (n == 1 ? one : many);
}

std::string where_word(const std::string& prefix) {
  return prefix.compare(0, 4, "node") == 0 ? "node" : "cell";
}

// Rows, nodes and cells are said as the file counts them; MATLAB and Julia
// count from 1.
const char* const kFromZero = " (counting from 0)";

// One dataset or served object, as the validator sees it.
struct Object {
  std::string h5;          // HDF5 path
  std::string concept;     // concept path for findings
  std::string name;
  DsetInfo info;
  std::vector<RawAttr> attrs;
  std::string text(const std::string& key) const {
    for (const auto& a : attrs) {
      if (a.name == key && a.value.kind() == AttrValue::Kind::Str) return a.value.as_text();
    }
    return std::string();
  }
  bool has(const std::string& key) const {
    for (const auto& a : attrs) {
      if (a.name == key) return true;
    }
    return false;
  }
  std::optional<double> real(const std::string& key) const {
    for (const auto& a : attrs) {
      if (a.name != key) continue;
      if (a.value.kind() == AttrValue::Kind::Float) return a.value.as_float();
      if (a.value.kind() == AttrValue::Kind::Int) return static_cast<double>(a.value.as_int());
    }
    return std::nullopt;
  }
};

class Validator {
 public:
  explicit Validator(const std::string& path) : path_(path) {}
  Report run();

 private:
  void add(const std::string& rule, const std::string& path, const std::string& message) {
    report_.findings.push_back({rule, rule[0] == 'E' ? "error" : "warning", path, message});
  }
  // Runs a check, and reports a failure under the path of the object that
  // failed, or else `path` (E23 when it names no rule): false then, and the
  // validator goes on.
  bool guarded(const std::string& path, const std::function<void()>& check) {
    try {
      check();
      return true;
    } catch (const Error& e) {
      add_once(e.rule().empty() ? "E23" : e.rule(), e.path().empty() ? path : e.path(), e.what());
    } catch (const std::exception& e) {
      add_once("E23", path, std::string("cannot be read: ") + e.what());
    }
    return false;
  }
  // The group's members, those that cannot be read reported (E23) and left out.
  std::vector<Member> members(const std::string& path) {
    std::vector<Error> damaged;
    std::vector<Member> out = file_->members(path, &damaged);
    for (const Error& e : damaged) add_once(e.rule(), e.path(), e.what());
    return out;
  }
  // A fault met again (an object read twice, a filter check_storage already
  // reported) is reported once.
  void add_once(const std::string& rule, const std::string& path, const std::string& message) {
    for (const auto& f : report_.findings) {
      if (f.rule == rule && f.path == path) return;
    }
    add(rule, path, message);
  }

  Object object(const std::string& h5, const std::string& concept, const std::string& name);
  void check_attrs(const Object& o, const AttrSpec& spec);
  void check_name(const std::string& name, const std::string& concept, bool root);
  bool check_dims(const Object& o, const std::vector<std::string>& dims,
                  const std::vector<std::string>& scale_paths);
  void check_storage(const Object& o, bool leading_class, const std::vector<bool>& growable);
  void check_written(const Object& o);
  void check_units(const Object& o, bool required);
  std::vector<std::int64_t> ints(const Object& o);
  std::vector<double> floats(const Object& o);
  // W11, once per object: it holds more than kMaxCheckElements values, so
  // the checks that read its values do not run.
  void unchecked(const std::string& concept);
  // Every element of `o` in blocks along its first axis, with its flat
  // index: memory stays bounded whatever the file declares. Skipped above
  // the checker's element cap, as ints() and floats(), and reported (W11).
  template <class T, class F>
  void each(const Object& o, F f);
  bool check_cells(const Object& t, const Object& o, const Object& c,
                   const std::vector<std::int64_t>& cn, const std::vector<std::int64_t>& cc,
                   Sha256* digest);

  void root_attrs();
  void walk_links();
  void tables();
  void row();
  void root_objects();
  void mesh();
  void models();
  void scales();
  void relations_and_vectors();
  void warnings();

  std::string path_;
  std::unique_ptr<File> file_;
  Report report_;
  std::string kind_;
  std::int64_t rows_ = 0;
  std::map<std::string, std::vector<std::string>> tables_;
  bool stored_outside_ = false;
  std::map<std::string, Object> parameters_, arrays_, labels_, scalars_, constants_;
  std::map<std::string, Object> fields_;      // by name; concept path inside
  std::map<std::string, Object> mesh_labels_;
  std::set<std::string> used_names_;
  std::string mesh_kind_, per_;
  std::string coordinate_model_, coordinate_output_;   // coordinates a model computes
  std::set<std::string> unchecked_;
  std::int64_t n_nodes_ = 0, n_cells_ = 0, instances_ = 0;
  int axes_ = 0;
  std::set<std::string> model_ids_;
  std::vector<std::string> scale_paths_seen_;
};

Object Validator::object(const std::string& h5, const std::string& concept,
                         const std::string& name) {
  Object o;
  o.h5 = h5;
  o.concept = concept;
  o.name = name;
  o.info = file_->dataset_info(h5);
  o.attrs = file_->attributes(h5);
  return o;
}

void Validator::check_attrs(const Object& o, const AttrSpec& spec) {
  for (const auto& a : o.attrs) {
    if (kMachinery.count(a.name)) continue;
    const auto it = spec.find(a.name);
    if (it == spec.end()) {
      add("W5", o.concept, "the attribute " + a.name + " is not defined by this version; it is "
                           "ignored");
      continue;
    }
    if (a.too_large) {
      add("E3", o.concept, a.name + " declares more elements than a reader will read; it must "
                           "be a scalar");
      continue;
    }
    bool good = false;
    switch (it->second) {
      case Kind::S: good = is_spec_text(a); break;
      case Kind::F: good = is_spec_float64(a.type); break;
      case Kind::I: good = is_spec_int64(a.type); break;
      case Kind::Bits: good = is_spec_int64(a.type) || is_spec_int32(a.type); break;
    }
    if (!good) {
      const char* want = it->second == Kind::S   ? "a fixed-length UTF-8 string"
                         : it->second == Kind::F ? "a float64"
                                                 : "an integer";
      add("E3", o.concept, a.name + " must be stored as " + want + " with a scalar dataspace "
                           "(spec section 9.2)");
    }
  }
}

void Validator::check_name(const std::string& name, const std::string& concept, bool root) {
  if (const std::string problem = name_problem(name); !problem.empty()) {
    add("E8", concept, "\"" + name + "\"" + problem);
  } else if (reserved_read_name(name)) {
    add("E8", concept, "\"" + name + "\" is a reserved name (spec section 9.3)");
  } else if (root && reserved_root_name(name)) {
    add("E8", concept, "\"" + name + "\" is a reserved name at the root (spec section 9.3)");
  }
  if (!used_names_.insert(name).second) {
    add("E8", concept, "the name \"" + name + "\" is used twice; names are unique in a file "
                       "(spec section 4.4)");
  }
}

void Validator::check_units(const Object& o, bool required) {
  const std::string units = o.text("units");
  if (units.empty()) {
    if (required) add("E7", o.concept, "units are required; give a UDUNITS string such as Pa or 1");
  } else if (!units_parse(units)) {
    add("E7", o.concept, "the units \"" + units + "\" do not parse by the grammar of spec "
                         "section 13");
  }
}

bool Validator::check_dims(const Object& o, const std::vector<std::string>& dims,
                           const std::vector<std::string>& scale_paths) {
  if (o.info.shape.size() != dims.size()) {
    add("E5", o.concept, "has " + std::to_string(o.info.shape.size()) + " axes and spec section "
                         "10 gives it " + std::to_string(dims.size()));
    return false;
  }
  for (std::size_t a = 0; a < dims.size(); ++a) {
    // Lengths the file fixes elsewhere (E5).
    std::int64_t want = -1;
    if (dims[a] == "row") want = rows_;
    if (mesh_kind_ == "shared" && dims[a] == "node") want = n_nodes_;
    if (mesh_kind_ == "shared" && dims[a] == "cell") want = n_cells_;
    if (want >= 0 && static_cast<std::int64_t>(o.info.shape[a]) != want) {
      add("E5", o.concept, "axis " + std::to_string(a) + " (" + dims[a] + ") has " +
                           std::to_string(o.info.shape[a]) + " entries and needs " +
                           std::to_string(want));
    }
    const auto& attached = o.info.scales.size() > a ? o.info.scales[a] : std::vector<std::string>();
    if (attached.size() != 1) {
      add("E19", o.concept, "axis " + std::to_string(a) + " needs exactly one dimension scale, "
                            "named " + dims[a] + ", and has " + std::to_string(attached.size()));
      continue;
    }
    if (attached[0] != dims[a]) {
      add("E19", o.concept, "axis " + std::to_string(a) + " is attached to " + attached[0] +
                            " and should be " + dims[a]);
      continue;
    }
    // The scale §10 names, not another of its name elsewhere in the file.
    if (o.info.scale_keys.size() > a && o.info.scale_keys[a].size() == 1 &&
        o.info.scale_keys[a][0] != file_->object_key(scale_paths[a])) {
      add("E19", o.concept, "axis " + std::to_string(a) + " is attached to a scale named " +
                            dims[a] + " that is not " + scale_paths[a].substr(1));
      continue;
    }
    const DsetInfo s = file_->dataset_info(scale_paths[a]);
    if (s.is_dataset && !s.is_scale) {
      add("E19", o.concept, "axis " + std::to_string(a) + " is attached to " + scale_paths[a].substr(1) +
                            ", which is not a dimension scale, or whose CLASS or REFERENCE_LIST is damaged");
    }
    const auto length = scale_length(s);
    if (s.is_dataset && !length) {
      add("E19", o.concept, "axis " + std::to_string(a) + " is attached to " + scale_paths[a].substr(1) +
                            ", which is a scalar and gives no length");
    } else if (s.is_dataset && *length != o.info.shape[a]) {
      add("E19", o.concept, "axis " + std::to_string(a) + " has " + std::to_string(o.info.shape[a]) +
                            " entries and its scale " + dims[a] + " says " +
                            std::to_string(*length));
    }
  }
  return true;
}

void Validator::check_storage(const Object& o, bool leading_class,
                              const std::vector<bool>& growable) {
  const DsetInfo& i = o.info;
  bool any_unlimited = false;
  for (std::size_t a = 0; a < i.maxshape.size(); ++a) {
    const bool unlimited = i.maxshape[a] == H5S_UNLIMITED;
    any_unlimited = any_unlimited || unlimited;
    const bool may = a < growable.size() && growable[a];
    if (unlimited && !may) {
      add("E19", o.concept, "axis " + std::to_string(a) + " is unlimited and spec section 10 "
                            "does not let it grow");
    }
  }
  if (any_unlimited && !i.chunked) {
    add("E20", o.concept, "a dataset with a growable axis must be chunked");
  }
  check_written(o);
  if (i.chunked && !i.shape.empty()) {
    const std::size_t item = i.type.size == 0 ? 1 : i.type.size;
    const std::vector<hsize_t> trailing(i.shape.begin() + 1, i.shape.end());
    const std::vector<hsize_t> dflt =
        leading_class ? leading_chunk(item, trailing) : end_to_end_chunk(item, trailing);
    // Only the leading axis is compared for size; trailing axes must not
    // exceed the default either.
    if (chunk_larger_than_default(i.chunk, dflt)) {
      add("W6", o.concept, "its chunks are larger than the default of spec section 11.4, which "
                           "makes partial reads slower; rewriting the file restores it");
    }
  }
}

// What holds for every dataset, a constant's and a model's too: the filters,
// no fill value, every element written (E20).
void Validator::check_written(const Object& o) {
  const DsetInfo& i = o.info;
  for (const auto& flt : i.filters) {
    const bool ok = flt.first == H5Z_FILTER_SHUFFLE ||
                    (flt.first == H5Z_FILTER_DEFLATE && !flt.second.empty() &&
                     flt.second[0] >= 1 && flt.second[0] <= 9);
    if (!ok) {
      add("E20", o.concept, "uses filter " + std::to_string(flt.first) + "; only gzip (levels 1 "
                            "to 9) and shuffle are allowed (spec section 11.2)");
    }
  }
  if (i.has_fill_value_set || o.has("_FillValue")) {
    add("E20", o.concept, "sets a fill value; every element is written and no fill value is "
                          "declared (spec section 11.1)");
  }
  guarded(o.concept, [&] {
    file_->check_chunks(o.h5);
    if (file_->has_unwritten_part(o.h5)) {
      add("E20", o.concept, "part of it was never written and would read as zeros; every element is "
                            "written (spec section 11.1)");
    }
  });
}

namespace {

// Elements in `shape`, or more than `cap` when the product exceeds it.
std::size_t elements(const std::vector<hsize_t>& shape, std::size_t cap) {
  std::size_t n = 1;
  for (const hsize_t x : shape) {
    if (x != 0 && n > cap / x) return cap + 1;
    n *= static_cast<std::size_t>(x);
  }
  return n;
}

}  // namespace

void Validator::unchecked(const std::string& concept) {
  if (!unchecked_.insert(concept).second) return;
  add("W11", concept, "holds more than " + std::to_string(kMaxCheckElements) +
                          " values, the validator's limit, so its values were not checked");
}

template <class T, class F>
void Validator::each(const Object& o, F f) {
  const std::size_t n = elements(o.info.shape, kMaxCheckElements);
  if (n > kMaxCheckElements) unchecked(o.concept.empty() ? o.h5 : o.concept);
  if (n > kMaxCheckElements || n == 0 || o.info.shape.empty()) return;
  const std::size_t stride = n / static_cast<std::size_t>(o.info.shape[0]);
  // Small blocks also bound what HDF5 keeps per chunk touched.
  const std::size_t rows = std::max<std::size_t>(1, (std::size_t(1) << 16) / std::max<std::size_t>(stride, 1));
  const DType t = std::is_same<T, double>::value ? DType::Float64 : DType::Int64;
  std::vector<T> block;
  std::size_t index = 0;
  for (std::size_t a = 0; a < o.info.shape[0]; a += rows) {
    const std::size_t b = std::min<std::size_t>(o.info.shape[0], a + rows);
    block.resize((b - a) * stride);
    file_->read(o.h5, t, {Selection::range(static_cast<std::int64_t>(a), static_cast<std::int64_t>(b))},
                block.data(), block.size() * sizeof(T));
    for (const T x : block) {
      if (!f(index++, x)) return;   // the callback stops the walk
    }
  }
}

std::vector<std::int64_t> Validator::ints(const Object& o) {
  const std::size_t n = elements(o.info.shape, kMaxCheckElements);
  if (n > kMaxCheckElements) {
    unchecked(o.concept.empty() ? o.h5 : o.concept);
    return {};
  }
  std::vector<std::int64_t> out(n);
  if (n) file_->read(o.h5, DType::Int64, {}, out.data(), n * 8);
  return out;
}

std::vector<double> Validator::floats(const Object& o) {
  const std::size_t n = elements(o.info.shape, kMaxCheckElements);
  if (n > kMaxCheckElements) {
    unchecked(o.concept.empty() ? o.h5 : o.concept);
    return {};
  }
  std::vector<double> out(n);
  if (n) file_->read(o.h5, DType::Float64, {}, out.data(), n * 8);
  return out;
}

// The cells, a block at a time, so a mesh of any size is checked in bounded
// memory: each type against spec section 15, offsets from 0 to the
// connectivity's length with each cell's node count, and every node number
// inside its instance (cn, cc: where each instance's nodes and cells start;
// one instance on a shared mesh). `digest`, when given, takes the types, the
// offsets and the connectivity in that order (spec section 14). False when a
// finding stopped the walk.
bool Validator::check_cells(const Object& t, const Object& o, const Object& c,
                            const std::vector<std::int64_t>& cn,
                            const std::vector<std::int64_t>& cc, Sha256* digest) {
  for (const Object* x : {&t, &o, &c}) {
    if (x->info.shape.size() != 1) return false;   // check_dims reports the shape
    if (x->info.shape[0] > kMaxDatasetElements) {
      add("E26", x->concept, "holds " + std::to_string(x->info.shape[0]) + " entries, more than the " +
                                 std::to_string(kMaxDatasetElements) + " a checker reads");
      return false;
    }
  }
  const auto n = static_cast<std::int64_t>(t.info.shape[0]);
  const auto nc = static_cast<std::int64_t>(c.info.shape[0]);
  if (static_cast<std::int64_t>(o.info.shape[0]) != n + 1) {
    add("E10", "cells", "cell_offsets needs one more entry than there are cells");
    return false;
  }
  const std::int64_t block = std::int64_t(1) << 16;
  std::vector<std::int64_t> tv, ov, cv;
  auto read = [&](const Object& x, std::int64_t a, std::int64_t b, std::vector<std::int64_t>& out) {
    out.resize(static_cast<std::size_t>(b - a));
    if (b > a) file_->read(x.h5, DType::Int64, {Selection::range(a, b)}, out.data(), out.size() * 8);
  };
  for (std::int64_t a = 0; a < n; a += block) {
    const std::int64_t b = std::min(n, a + block);
    read(t, a, b, tv);
    for (std::int64_t j = a; j < b; ++j) {
      const auto type = tv[static_cast<std::size_t>(j - a)];
      if (nodes_of_type(static_cast<int>(type)) == 0) {
        add("E6", "cells", "cell " + std::to_string(j) + kFromZero + " has type " + std::to_string(type) +
                               ", not in spec section 15");
        return false;
      }
    }
    if (digest) {
      const std::vector<std::uint8_t> t8(tv.begin(), tv.end());
      digest->update(t8.data(), t8.size());
    }
  }
  // Offsets, with the types again for each cell's node count; where each
  // instance's connectivity starts is noted on the way.
  std::vector<std::int64_t> bound;
  std::size_t next = 0;
  for (std::int64_t a = 0; a <= n; a += block) {
    const std::int64_t b = std::min(n, a + block);    // cells [a, b), offsets [a, b]
    read(o, a, b + 1, ov);
    read(t, a, b, tv);
    if (a == 0 && ov[0] != 0) {
      add("E10", "cells", "cell_offsets must start at 0");
      return false;
    }
    for (std::int64_t j = a; j <= b; ++j) {
      while (next < cc.size() && cc[next] == j) {
        bound.push_back(ov[static_cast<std::size_t>(j - a)]);
        ++next;
      }
      if (j == b) break;
      const int want = nodes_of_type(static_cast<int>(tv[static_cast<std::size_t>(j - a)]));
      const std::int64_t lo = ov[static_cast<std::size_t>(j - a)];
      const std::int64_t hi = ov[static_cast<std::size_t>(j - a + 1)];
      // Bounded before the difference, which arbitrary values would overflow.
      if (lo < 0 || hi < lo || hi > nc) {
        add("E10", "cells", "cell " + std::to_string(j) + kFromZero + ": its offsets decrease or run past the "
                                "connectivity's length, " + std::to_string(nc));
        return false;
      }
      const std::int64_t have = hi - lo;
      if ((want > 0 && have != want) || (want < 0 && have < 3)) {
        add("E10", "cells", "cell " + std::to_string(j) + kFromZero + " has " + std::to_string(have) +
                                " nodes, which its type does not allow");
        return false;
      }
    }
    if (digest) digest->update(ov.data(), static_cast<std::size_t>(b - a) * 8);
    if (b == n) {
      if (ov.back() != nc) {
        add("E10", "cells", "cell_offsets must end at the connectivity's length, " +
                                std::to_string(nc));
        return false;
      }
      if (digest) digest->update(&ov.back(), 8);
      break;
    }
  }
  // Node numbers, each inside its instance.
  std::size_t k = 0;
  for (std::int64_t a = 0; a < nc; a += block) {
    const std::int64_t b = std::min(nc, a + block);
    read(c, a, b, cv);
    for (std::int64_t q = a; q < b; ++q) {
      while (k + 2 < bound.size() && q >= bound[k + 1]) ++k;
      const std::int64_t nodes = cn[k + 1] - cn[k];
      const auto v = cv[static_cast<std::size_t>(q - a)];
      if (v < 0 || v >= nodes) {
        add("E10", "cells", cn.size() == 2
                                ? "a node number is outside [0, " + std::to_string(nodes) + ")"
                                : "connectivity entry " + std::to_string(q) + " names node " +
                                      std::to_string(v) + ", outside its instance's " +
                                      std::to_string(nodes) + " nodes");
        return false;
      }
    }
    if (digest) digest->update(cv.data(), cv.size() * 8);
  }
  return true;
}

void Validator::root_attrs() {
  Object root;
  root.h5 = "/";
  root.concept = "";
  root.attrs = file_->attributes("/");
  check_attrs(root, kRootAttrs);
  const std::string format = root.text("format");
  if (format != "gamut/1") {
    add("E1", "", format.empty() ? "the file has no format attribute; it is not a file of this "
                                   "format"
                                 : "format is \"" + format + "\"; this validator expects gamut/1");
  }
  kind_ = root.text("kind");
  if (kind_ != "data" && kind_ != "model") {
    add("E1", "", "kind must be data or model, and is \"" + kind_ + "\"");
  }
  if (!root.text(kUnfinished).empty()) {
    add("W12", "", "the program that writes the file has not closed it. If it stopped, the file has the runs added until "
                   "then, and the last ones can be missing");
  }
  for (const char* req : {"writer", "created", "file_id"}) {
    if (!root.has(req)) add("E2", "", std::string("the file needs the attribute ") + req);
  }
  const std::string created = root.text("created");
  if (root.has("created") && !iso8601_utc(created)) {
    add("W8", "", "created is \"" + created + "\", not an ISO 8601 UTC timestamp of a time that exists");
  }
  for (const auto& a : file_->attributes("/notes")) {
    if (!a.as_stored) {
      add("W5", "notes/" + a.name, "a note is one text, integer or number (spec section 9.2); this "
                                   "one is something else, or cannot be read, and is ignored");
    } else if (const std::string problem = name_problem(a.name); !problem.empty()) {
      add("W5", "notes/" + a.name, "the note key \"" + a.name + "\"" + problem + ". It is read, and a "
                                   "copy cannot keep it");
    }
  }
  if (kind_ == "data" && root.has("trained_on")) {
    add("W5", "", "trained_on belongs to model files and is ignored here");
  }
}

void Validator::walk_links() {
  // Every link of the public tree: hard links only (E22), bounded depth
  // (E26). Every dataset, /private and /VTKHDF included, since readers and
  // copies refuse them there too: values stored in the file (E22).
  struct Group {
    std::string path;
    int depth;
    bool open;   // in the public tree
  };
  std::vector<Group> todo = {{"/", 0, true}};
  // Groups reachable by several hard links, by object: walked at most once in
  // the public tree and once outside it, since the public tree is held to more.
  std::set<std::string> walked_public, walked_private;
  while (!todo.empty()) {
    const Group here = todo.back();
    todo.pop_back();
    if (here.depth > kMaxGroupDepth) {
      add("E26", concept_path(here.path), "nested deeper than this reader walks (" +
                                              std::to_string(kMaxGroupDepth) + ")");
      continue;
    }
    for (const Member& m : members(here.path)) {
      const std::string child = (here.path == "/" ? "/" : here.path + "/") + m.name;
      if (m.kind != LinkKind::Hard) {
        if (here.open) {
          add("E22", child, std::string("is ") + link_kind_name(m.kind) +
                            "; a file holds hard links only, and readers never follow others");
        }
        continue;
      }
      if (m.is_dataset) {
        // One dataset that cannot be opened is reported, and the walk goes on.
        guarded(concept_path(child), [&] {
          const std::string outside = file_->stored_outside(child);
          if (!outside.empty()) {
            add("E22", concept_path(child), outside);
            stored_outside_ = true;
          }
        });
      }
      // A group reachable by several hard links is walked once in each context:
      // §8 lets /private hold any structure, and walking every path takes
      // exponential time.
      const bool open = here.open && child != "/private" && child != "/VTKHDF";
      if (m.is_group && m.links > 1) {
        const std::string key = file_->object_key(child);
        if (!(open ? walked_public : walked_private).insert(key).second) continue;
        if (!open && walked_public.count(key)) continue;   // the public walk checked more
      }
      if (m.is_group) {
        todo.push_back({child, here.depth + 1, open});
      }
    }
  }
}

void Validator::tables() {
  // The budget a reader opening the file shares across its tables (§9.6).
  std::size_t entries_left = kMaxTableEntries, bytes_left = kMaxTableBytes;
  for (const Member& m : members("/categories")) {
    if (m.kind != LinkKind::Hard) continue;
    const std::string concept = "categories/" + m.name;
    guarded(concept, [&] {
      if (!m.is_dataset) {
        add("W5", concept, "is not a table and is ignored");
        return;
      }
      Object o = object("/categories/" + m.name, concept, m.name);
      if (!legal_netcdf_name(m.name) || reserved_name(m.name)) {
        add("E8", concept, "\"" + m.name + "\" is not a legal table name");
      }
      check_attrs(o, kNone);
      if (o.info.type.klass != H5T_STRING || o.info.type.variable_length) {
        add("E4", concept, "a category table is a fixed-length UTF-8 string dataset");
        return;
      }
      if (o.info.type.cset != H5T_CSET_UTF8 || o.info.type.strpad != H5T_STR_NULLPAD) {
        add("E4", concept, "a category table is UTF-8 and NUL-padded");
      }
      check_dims(o, {"category_" + m.name}, {"/category_" + m.name});
      check_storage(o, true, {true});
      const std::vector<std::string> entries = file_->read_strings(o.h5, entries_left, bytes_left);
      entries_left -= entries.size();
      bytes_left -= entries.size() * o.info.type.size;
      std::set<std::string> seen;
      std::size_t longest = 1;
      bool repeated = false, invalid = false;
      for (const auto& e : entries) {
        if (!valid_utf8(e) && !invalid) {
          add("E4", concept, "an entry is not valid UTF-8");
          invalid = true;
        }
        if (!seen.insert(e).second && !repeated) {   // once a table, not once a repeat
          add("E9", concept, "the entry \"" + e + "\" is listed twice");
          repeated = true;
        }
        longest = std::max(longest, e.size());
      }
      if (o.info.type.size > longest) {
        add("W7", concept, "its strings are " + std::to_string(o.info.type.size) +
                           " bytes wide and the longest entry needs " + std::to_string(longest));
      }
      tables_[m.name] = entries;
    });
  }
}

void Validator::row() {
  guarded("row", [&] {
    if (!file_->is_dataset("/row")) {
      add("E2", "row", "the file needs the row ids (/row)");
      return;
    }
    Object o = object("/row", "row", "row");
    DType t;
    if (!dtype_of(o.info.type, &t) || t != DType::Int64) add("E4", "row", "row ids are int64");
    if (!o.info.is_scale) add("E19", "row", "row is a coordinate variable: a dimension scale");
    if (!(o.info.attr_order_tracked && o.info.attr_order_indexed)) {
      add("E19", "row", "a dimension scale has attribute creation order tracked and indexed");
    }
    if (o.info.shape.size() != 1) {
      add("E5", "row", "row is one-dimensional");
      return;
    }
    rows_ = static_cast<std::int64_t>(o.info.shape[0]);
    check_storage(o, true, {true});
    // Writers give increasing ids, checked as they stream; other orders
    // are sorted (within the checker's cap) to find a repeat.
    bool increasing = true;
    std::int64_t last = 0;
    each<std::int64_t>(o, [&](std::size_t i, std::int64_t id) {
      if (i > 0 && id <= last) increasing = false;
      last = id;
      return increasing;
    });
    if (!increasing) {
      std::vector<std::int64_t> ids = ints(o);
      std::sort(ids.begin(), ids.end());
      const auto rep = std::adjacent_find(ids.begin(), ids.end());
      if (rep != ids.end()) add("E14", "row", "the row id " + std::to_string(*rep) + " is used twice");
    }
  });
}

void Validator::root_objects() {
  for (const Member& m : members("/")) {
    if (m.kind != LinkKind::Hard) continue;
    if (m.name == "row") continue;
    // category_<t> is a table's dimension scale; anything else by that
    // name takes a reserved prefix (E8, through check_name below).
    if (m.name.compare(0, 9, "category_") == 0 && m.is_dataset &&
        file_->dataset_info("/" + m.name, false).is_dataset &&
        file_->attributes("/" + m.name).size() > 0) {
      bool scale = false;
      for (const auto& a : file_->attributes("/" + m.name)) scale = scale || a.name == "CLASS";
      if (scale) continue;
    }
    if (m.is_group) {
      if (m.name == "categories" || m.name == "mesh" || m.name == "models" ||
          m.name == "notes" || m.name == "private" || m.name == "VTKHDF") {
        continue;
      }
      add("W5", m.name, "the group " + m.name + " is not defined by this version and is ignored");
      continue;
    }
    guarded(m.name, [&] {
      Object o = object("/" + m.name, m.name, m.name);
      const std::string role = o.text("role");
      if (role.empty() && o.has("role")) {
        const std::size_t before = report_.findings.size();
        check_attrs(o, {{"role", Kind::S}});   // not stored as text (E3)
        if (report_.findings.size() > before) return;
      }
      if (role.empty()) {
        if (!o.info.is_scale) add("W5", m.name, "has no role and is ignored");
        return;
      }
      check_name(m.name, m.name, true);
      DType t = DType::Float64;
      const bool typed = dtype_of(o.info.type, &t);
      if (kParameterRoles.count(role)) {
        check_attrs(o, kParameterAttrs);
        if (!typed || (t != DType::Float64 && t != DType::Int64)) {
          add("E4", m.name, "a parameter is float64 or int64");
        }
        check_units(o, true);
        const auto lo = o.real("lower"), hi = o.real("upper");
        if (lo.has_value() != hi.has_value()) {
          add("E16", m.name, "give both bounds or neither");
        } else if (lo && (!std::isfinite(*lo) || !std::isfinite(*hi) || *lo > *hi)) {
          add("E16", m.name, "bounds must be finite with lower <= upper");
        }
        if (kind_ == "model" && !lo) {
          add("E16", m.name, "a model file's parameters need bounds: the model's domain");
        }
        if (!o.text("run_group").empty() && role != "time") {
          add("E15", m.name, "run_group belongs on a time parameter");
        }
        if (check_dims(o, {"row"}, {"/row"})) check_storage(o, true, {true});
        parameters_[m.name] = o;
      } else if (!array_role_of(role).empty()) {
        // run_group is a parameter's attribute; on an array it is E15, not W5.
        Object named = o;
        named.attrs.clear();
        for (const auto& a : o.attrs) {
          if (a.name != "run_group") named.attrs.push_back(a);
        }
        check_attrs(named, kArrayAttrs);
        if (o.has("run_group")) add("E15", m.name, "run_group belongs on a time parameter, never on an array");
        if (!typed || (t != DType::Float64 && t != DType::Int64)) {
          add("E4", m.name, "an array is float64 or int64");
        }
        check_units(o, true);
        const auto lo = o.real("lower"), hi = o.real("upper");
        if (lo.has_value() != hi.has_value()) {
          add("E16", m.name, "give both bounds or neither");
        } else if (lo && (!std::isfinite(*lo) || !std::isfinite(*hi) || *lo > *hi)) {
          add("E16", m.name, "bounds must be finite with lower <= upper");
        }
        if (kind_ == "model" && !lo) {
          add("E16", m.name, "a model file's arrays need bounds: the model's domain");
        }
        const std::string scale = array_scale(m.name);
        if (o.info.shape.size() == 2 && o.info.shape[1] == 0) {
          add("E5", m.name, "an array has at least one value per row");
        }
        // The values' scale is fixed (§10.1): only the row axis grows.
        const DsetInfo si = file_->dataset_info(scale, false);
        if (si.is_dataset && !si.maxshape.empty() && si.maxshape[0] == H5S_UNLIMITED) {
          add("E19", m.name, "its scale " + scale.substr(1) + " is unlimited, and an array's length is fixed");
        }
        if (check_dims(o, {"row", scale.substr(1)}, {"/row", scale})) {
          check_storage(o, true, {true, false});
        }
        arrays_[m.name] = o;
      } else if (kLabelRoles.count(role)) {
        check_attrs(o, kLabelAttrs);
        if (!typed || (t != DType::Int32 && t != DType::Int64)) {
          add("E4", m.name, "a label's codes are int32 or int64");
        }
        if (o.has("lower") || o.has("upper")) add("E16", m.name, "a label has no bounds");
        if (check_dims(o, {"row"}, {"/row"})) check_storage(o, true, {true});
        labels_[m.name] = o;
      } else if (role == "scalar") {
        check_attrs(o, kResultAttrs);
        if (!typed || (t != DType::Float32 && t != DType::Float64)) {
          add("E4", m.name, "a scalar is float32 or float64");
        }
        check_units(o, true);
        if (check_dims(o, {"row"}, {"/row"})) check_storage(o, true, {true});
        scalars_[m.name] = o;
      } else if (role == "constant") {
        check_attrs(o, kConstantAttrs);
        if (!typed || (t != DType::Float32 && t != DType::Float64 && t != DType::Int64)) {
          add("E4", m.name, "a constant is float32, float64 or int64");
        }
        check_units(o, true);
        if (!o.info.shape.empty()) add("E5", m.name, "a constant has no axes");
        check_written(o);
        constants_[m.name] = o;
      } else {
        used_names_.erase(m.name);
        add("W5", m.name, "the role \"" + role + "\" is not defined by this version; the object "
                          "is ignored");
      }
    });
  }
  // Labels and their tables; status at most once; the groups that are named.
  int status = 0;
  for (auto& kv : labels_) {
    const Object& o = kv.second;
    status += o.text("role") == "status";
    const std::string table = o.text("category");
    if (!o.has("category")) {
      add("E2", kv.first, "a label needs its category, the name of its table");
      continue;
    }
    if (!tables_.count(table)) {
      add("E9", kv.first, "category must name a table under categories/");
      continue;
    }
    const std::int64_t size = static_cast<std::int64_t>(tables_[table].size());
    guarded(kv.first, [&] {
      each<std::int64_t>(o, [&](std::size_t i, std::int64_t c) {
        if (c >= 0 && c < size) return true;
        add("E9", kv.first, "row " + std::to_string(i) + kFromZero + " has code " + std::to_string(c) +
                            ", outside its table of " + std::to_string(size));
        return false;
      });
    });
  }
  if (status > 1) add("E15", "", "a file has at most one status label");
  auto is_group_label = [&](const std::string& name) {
    const auto it = labels_.find(name);
    return it != labels_.end() && it->second.text("role") == "group";
  };
  Object root;
  root.attrs = file_->attributes("/");
  const std::string gg = root.text("generalisation_group");
  if (!gg.empty() && !is_group_label(gg)) {
    add("E15", "", "generalisation_group must name a group label, and \"" + gg + "\" is not one");
  }
  for (const auto& kv : parameters_) {
    const std::string rg = kv.second.text("run_group");
    if (!rg.empty() && !is_group_label(rg)) {
      add("E15", kv.first, "run_group must name a group label, and \"" + rg + "\" is not one");
    }
  }
}

void Validator::mesh() {
  if (!file_->exists("/mesh")) return;
  if (!file_->is_group("/mesh")) {
    add("E2", "mesh", "mesh must be a group");
    return;
  }
  Object m;
  m.h5 = "/mesh";
  m.concept = "mesh";
  m.attrs = file_->attributes("/mesh");
  check_attrs(m, kMeshAttrs);
  mesh_kind_ = m.text("kind");
  per_ = m.text("per");
  if (!m.has("kind")) {
    add("E2", "mesh", "the mesh needs its kind, shared or changing");
    return;
  }
  if (mesh_kind_ != "shared" && mesh_kind_ != "changing") {
    add("E6", "mesh", "kind must be shared or changing, and is \"" + mesh_kind_ + "\"");
    return;
  }
  if (!m.has("per")) {
    add("E2", "mesh", "the mesh needs its per: fixed, run or group:<label>");
    return;
  }
  const bool group = per_.compare(0, 6, "group:") == 0;
  if (kind_ == "model" && group) {
    add("E6", "mesh", "per \"" + per_ + "\" is not allowed in a model file, whose mesh is per fixed or run");
    return;
  }
  if (!(per_ == "fixed" || per_ == "run" || group) ||
      (mesh_kind_ == "changing" && per_ == "fixed")) {
    add("E6", "mesh", "per \"" + per_ + "\" is not allowed for a " + mesh_kind_ + " mesh");
    return;
  }
  if (group) {
    const auto it = labels_.find(per_.substr(6));
    if (it == labels_.end() || it->second.text("role") != "group") {
      add("E6", "mesh", "per = " + per_ + " must name a group label");
    }
  }
  auto scale_len = [&](const std::string& p) -> std::int64_t {
    const DsetInfo i = file_->dataset_info(p, false);
    const auto length = scale_length(i);
    return i.is_dataset && length ? static_cast<std::int64_t>(*length) : -1;
  };
  const bool shared = mesh_kind_ == "shared";
  n_nodes_ = scale_len("/mesh/node");
  n_cells_ = std::max<std::int64_t>(0, scale_len("/mesh/cell"));
  for (const std::string p : {"mesh/node", "mesh/cell"}) {
    const DsetInfo i = file_->dataset_info("/" + p, false);
    if (!i.is_dataset || !i.shape.empty()) continue;
    add("E19", p, "a dimension scale has at least one axis, and this is a scalar, which gives no length");
    n_nodes_ = n_cells_ = -1;   // nothing is measured against it
    return;
  }
  if (n_nodes_ < 0) {
    add("E2", "mesh", "the mesh needs its node dimension scale");
    return;
  }
  static const std::set<std::string> known = {
      "node", "axis", "cell", "cell_plus_one", "index", "instance", "instance_plus_one",
      "node_value", "cell_value", "coordinates", "cell_types", "cell_offsets",
      "cell_connectivity", "node_labels", "cell_labels", "node_fields", "cell_fields",
      "row_instance", "instance_nodes", "instance_cells", "row_node_start", "row_cell_start"};
  for (const Member& mm : members("/mesh")) {
    if (mm.kind == LinkKind::Hard && !known.count(mm.name)) {
      add("W5", "mesh/" + mm.name, "is not defined by this version and is ignored");
    }
  }
  if (!shared && file_->exists("/mesh/instance")) {
    add("W5", "mesh/instance", "a changing mesh has no instance scale; it is ignored");
  }
  // Coordinates.
  Object coords;
  if (!file_->is_dataset("/mesh/coordinates")) {
    add("E2", "coordinates", "the mesh needs coordinates");
    return;
  }
  coords = object("/mesh/coordinates", "coordinates", "coordinates");
  check_attrs(coords, kCoordinateAttrs);
  check_units(coords, true);
  coordinate_model_ = coords.text("model");
  coordinate_output_ = coords.text("output");
  DType ct;
  if (!dtype_of(coords.info.type, &ct) || (ct != DType::Float32 && ct != DType::Float64)) {
    add("E4", "coordinates", "coordinates are float32 or float64");
  }
  if (coords.info.shape.empty()) {
    add("E5", "coordinates", "coordinates have axes");
    return;
  }
  axes_ = static_cast<int>(coords.info.shape.back());
  if (axes_ < 1 || axes_ > 3) add("E24", "coordinates", "coordinates have one to three axes");
  // A mesh has cells when any cell array is present; one absent is then E2.
  const bool cells = file_->exists("/mesh/cell_types") || file_->exists("/mesh/cell_offsets") ||
                     file_->exists("/mesh/cell_connectivity");
  // Cells.
  std::optional<Object> cell_types, cell_offsets, cell_connectivity;
  std::int64_t n_cells = 0;
  if (cells) {
    guarded("cells", [&] {
      bool absent = false;
      for (const char* p : {"/mesh/cell_types", "/mesh/cell_offsets", "/mesh/cell_connectivity"}) {
        if (!file_->is_dataset(p)) {
          add("E2", std::string(p).substr(1), "a mesh with cells needs it, and it is absent");
          absent = true;
        }
      }
      if (absent) {
        // The cell count the present arrays give, so nothing else cascades.
        const DsetInfo ti = file_->dataset_info("/mesh/cell_types", false);
        const DsetInfo oi = file_->dataset_info("/mesh/cell_offsets", false);
        if (ti.is_dataset && ti.shape.size() == 1) n_cells = static_cast<std::int64_t>(ti.shape[0]);
        else if (oi.is_dataset && oi.shape.size() == 1 && oi.shape[0] > 0) {
          n_cells = static_cast<std::int64_t>(oi.shape[0]) - 1;
        }
        return;
      }
      Object t = object("/mesh/cell_types", "cells/types", "cell_types");
      Object o = object("/mesh/cell_offsets", "cells/offsets", "cell_offsets");
      Object c = object("/mesh/cell_connectivity", "cells/connectivity", "cell_connectivity");
      DType d;
      if (!dtype_of(t.info.type, &d) || d != DType::UInt8) add("E4", "cells/types", "cell types are uint8");
      if (!dtype_of(o.info.type, &d) || d != DType::Int64) add("E4", "cells/offsets", "offsets are int64");
      if (!dtype_of(c.info.type, &d) || d != DType::Int64) add("E4", "cells/connectivity", "connectivity is int64");
      const bool grows = !shared;
      // Cells whose lengths disagree with their scales are reported there
      // and not walked: a declared length is not read past what it claims.
      const bool types_dims = check_dims(t, {"cell"}, {"/mesh/cell"});
      const bool offsets_dims = check_dims(o, {"cell_plus_one"}, {"/mesh/cell_plus_one"});
      const bool connectivity_dims = check_dims(c, {"index"}, {"/mesh/index"});
      const bool dims = types_dims && offsets_dims && connectivity_dims;
      check_storage(t, false, {grows});
      check_storage(o, false, {grows});
      check_storage(c, false, {grows});
      if (t.info.shape.size() == 1) n_cells = static_cast<std::int64_t>(t.info.shape[0]);
      if (!dims) return;
      cell_types = t;
      cell_offsets = o;
      cell_connectivity = c;
    });
  }
  const bool have_cells = cell_types && cell_offsets && cell_connectivity;
  // Mesh labels.
  for (const char* prefix : {"node_labels", "cell_labels"}) {
    for (const Member& mm : members(std::string("/mesh/") + prefix)) {
      if (mm.kind != LinkKind::Hard) continue;
      const std::string concept = std::string(prefix) + "/" + mm.name;
      guarded(concept, [&] {
        Object o = object(std::string("/mesh/") + prefix + "/" + mm.name, concept, mm.name);
        check_name(mm.name, concept, false);
        check_attrs(o, kMeshLabelAttrs);
        DType d;
        if (!dtype_of(o.info.type, &d) || (d != DType::Int32 && d != DType::Int64)) {
          add("E4", concept, "a mesh label is int32 or int64");
        }
        const std::string w = where_word(prefix);
        if (w == "cell" && !cells) add("E5", concept, "a mesh without cells has no cell labels");
        if (check_dims(o, {w}, {"/mesh/" + w})) check_storage(o, false, {!shared});
        const std::string table = o.text("category");
        if (!table.empty()) {
          if (!tables_.count(table)) {
            add("E9", concept, "category names no table");
          } else {
            const std::int64_t size = static_cast<std::int64_t>(tables_[table].size());
            for (const auto v : ints(o)) {
              if (v < 0 || v >= size) {
                add("E9", concept, "a code is outside its table");
                break;
              }
            }
          }
        } else {
          each<std::int64_t>(o, [](std::size_t, std::int64_t) { return true; });   // that it can be read
        }
        mesh_labels_[mm.name] = o;
      });
    }
  }
  // Fields.
  for (const char* prefix : {"node_fields", "cell_fields"}) {
    for (const Member& mm : members(std::string("/mesh/") + prefix)) {
      if (mm.kind != LinkKind::Hard) continue;
      const std::string concept = std::string(prefix) + "/" + mm.name;
      guarded(concept, [&] {
        if (!mm.is_dataset) {
          add("E5", concept, "a field is a dataset (a served field is a zero-length one)");
          return;
        }
        Object o = object(std::string("/mesh/") + prefix + "/" + mm.name, concept, mm.name);
        check_name(mm.name, concept, false);
        check_attrs(o, kResultAttrs);
        if (o.has("role")) add("W5", concept, "a field carries no role; it is ignored");
        DType d;
        if (!dtype_of(o.info.type, &d) || (d != DType::Float32 && d != DType::Float64)) {
          add("E4", concept, "a field is float32 or float64");
        }
        check_units(o, true);
        const std::string w = where_word(prefix);
        if (w == "cell" && !cells) add("E5", concept, "a mesh without cells has no cell fields");
        if (shared) {
          if (check_dims(o, {"row", w}, {"/row", "/mesh/" + w})) check_storage(o, true, {true, false});
        } else {
          const std::string dim = w + "_value";
          if (check_dims(o, {dim}, {"/mesh/" + dim})) check_storage(o, false, {true});
        }
        fields_[mm.name] = o;
      });
    }
  }
  guarded("coordinates", [&] {   // that they can be read
    each<double>(coords, [](std::size_t, double) { return true; });
  });
  if (shared) {
    if (per_ == "fixed") {
      if (check_dims(coords, {"node", "axis"}, {"/mesh/node", "/mesh/axis"})) {
        check_storage(coords, false, {false, false});
      }
    } else if (per_ == "run") {
      if (check_dims(coords, {"row", "node", "axis"}, {"/row", "/mesh/node", "/mesh/axis"})) {
        check_storage(coords, true, {true, false, false});
      }
      instances_ = rows_;
    } else {
      if (check_dims(coords, {"instance", "node", "axis"},
                     {"/mesh/instance", "/mesh/node", "/mesh/axis"})) {
        check_storage(coords, true, {true, false, false});
      }
      instances_ = static_cast<std::int64_t>(coords.info.shape[0]);
    }
    for (const char* cut : {"n_nodes", "n_cells", "n_instances"}) {
      if (m.has(cut)) add("W5", "mesh", std::string(cut) + " is not an attribute of version 1");
    }
    // Cells and the support id (spec section 14), a block at a time.
    guarded("mesh", [&] {
      Sha256 h;
      const std::int64_t nn = n_nodes_;
      h.update(&nn, 8);
      if (cells && (!have_cells || !check_cells(*cell_types, *cell_offsets, *cell_connectivity,
                                                {0, n_nodes_}, {0, n_cells}, &h))) {
        return;
      }
      if (!cells && per_ == "fixed" && coords.info.shape.size() == 2) {
        // A point cloud's fixed coordinates, as float64, a block of nodes at a time.
        const std::int64_t nodes = static_cast<std::int64_t>(coords.info.shape[0]);
        const std::int64_t width = static_cast<std::int64_t>(coords.info.shape[1]);
        if (static_cast<std::uint64_t>(nodes) * static_cast<std::uint64_t>(width) > kMaxDatasetElements) {
          add("E26", "coordinates", "holds " + std::to_string(nodes) + " × " + std::to_string(width) +
                                        " values, more than the " + std::to_string(kMaxDatasetElements) +
                                        " a checker reads");
          return;
        }
        const std::int64_t step = std::max<std::int64_t>(1, (std::int64_t(1) << 16) / std::max<std::int64_t>(width, 1));
        std::vector<double> pts;
        for (std::int64_t a = 0; a < nodes; a += step) {
          const std::int64_t b = std::min(nodes, a + step);
          pts.resize(static_cast<std::size_t>((b - a) * width));
          file_->read(coords.h5, DType::Float64, {Selection::range(a, b)}, pts.data(), pts.size() * 8);
          h.update(pts.data(), pts.size() * 8);
        }
      }
      const std::string want = h.hex();
      const std::string have = m.text("support_id");
      if (have != want) {
        if (!m.has("support_id")) add("E2", "mesh", "the mesh needs its support_id");
        else add("E11", "mesh", "support_id does not match the mesh (spec section 14)");
      }
    });
  } else {
    // Changing mesh.
    guarded("mesh", [&] {
      // Without cells, every cell object is absent (spec section 10.4).
      if (!cells) {
        for (const char* p : {"/mesh/instance_cells", "/mesh/row_cell_start", "/mesh/cell_value",
                              "/mesh/cell", "/mesh/cell_plus_one", "/mesh/index",
                              "/mesh/cell_offsets", "/mesh/cell_connectivity"}) {
          if (file_->exists(p)) {
            add("E5", "mesh", std::string(p).substr(1) + " is present in a mesh without cells");
          }
        }
      }
      if (!file_->is_dataset("/mesh/instance_nodes")) {
        add("E2", "mesh/instance_nodes", "a changing mesh needs it, and it is absent");
        return;
      }
      const auto starts_int64 = [&](const Object& o) {
        DType t;
        if (!dtype_of(o.info.type, &t) || t != DType::Int64) add("E4", o.concept, "it is int64");
      };
      Object in = object("/mesh/instance_nodes", "mesh/instance_nodes", "instance_nodes");
      starts_int64(in);
      check_dims(in, {"instance_plus_one"}, {"/mesh/instance_plus_one"});
      check_storage(in, false, {true});
      if (check_dims(coords, {"node", "axis"}, {"/mesh/node", "/mesh/axis"})) {
        check_storage(coords, false, {true, false});
      }
      const auto cn = ints(in);
      std::vector<std::int64_t> cc;
      if (cells) {
        if (!file_->is_dataset("/mesh/instance_cells")) {
          add("E2", "mesh/instance_cells", "a changing mesh with cells needs it, and it is absent");
          return;
        }
        Object ic = object("/mesh/instance_cells", "mesh/instance_cells", "instance_cells");
        starts_int64(ic);
        check_dims(ic, {"instance_plus_one"}, {"/mesh/instance_plus_one"});
        check_storage(ic, false, {true});
        cc = ints(ic);
      }
      auto monotone = [&](const std::vector<std::int64_t>& v, std::int64_t end, const char* what) {
        if (v.empty() || v[0] != 0) {
          add("E21", "mesh", std::string(what) + " must start at 0");
          return false;
        }
        for (std::size_t k = 1; k < v.size(); ++k) {
          if (v[k] < v[k - 1]) {
            add("E21", "mesh", std::string(what) + " decreases");
            return false;
          }
        }
        if (v.back() != end) {
          add("E21", "mesh", std::string(what) + " must end at " + std::to_string(end));
          return false;
        }
        return true;
      };
      const bool nodes_ok = monotone(cn, n_nodes_, "instance_nodes");
      const bool cells_ok = !cells || monotone(cc, n_cells, "instance_cells");
      instances_ = std::max<std::int64_t>(0, static_cast<std::int64_t>(cn.size()) - 1);
      if (cells && cc.size() != cn.size()) {
        add("E21", "mesh", "instance_nodes and instance_cells differ in length");
      }
      if (nodes_ok && cells_ok && cells && have_cells && cc.size() == cn.size()) {
        check_cells(*cell_types, *cell_offsets, *cell_connectivity, cn, cc, nullptr);
      }
      // Row starts: checked while the rows fit the checker's cap, as ints().
      if (static_cast<std::uint64_t>(rows_) > kMaxCheckElements) {
        unchecked(group ? "mesh/row_instance" : "mesh/row_node_start");
        return;
      }
      std::vector<std::int64_t> inst(static_cast<std::size_t>(rows_));
      if (group) {
        if (!file_->is_dataset("/mesh/row_instance")) {
          add("E2", "mesh", "a mesh that changes per group needs row_instance");
          return;
        }
        inst = ints(object("/mesh/row_instance", "mesh/row_instance", "row_instance"));
      } else {
        for (std::int64_t r = 0; r < rows_; ++r) inst[static_cast<std::size_t>(r)] = r;
      }
      for (const char* which : {"node", "cell"}) {
        if (!cells && std::string(which) == "cell") continue;
        const std::string p = std::string("/mesh/row_") + which + "_start";
        if (!file_->is_dataset(p)) {
          add("E2", "mesh", std::string("a changing mesh needs row_") + which + "_start");
          continue;
        }
        Object rs = object(p, std::string("mesh/row_") + which + "_start", "");
        starts_int64(rs);
        if (check_dims(rs, {"row"}, {"/row"})) check_storage(rs, true, {true});
        const auto starts = ints(rs);
        const auto& cum = std::string(which) == "node" ? cn : cc;
        // Sizes come from differences of cum: only once it is known to start at 0
        // and never decrease, so no difference or sum below can overflow.
        if (!(std::string(which) == "node" ? nodes_ok : cells_ok)) continue;
        std::int64_t at = 0;
        for (std::size_t r = 0; r < starts.size() && r < inst.size(); ++r) {
          const std::int64_t k = inst[r];
          if (k < 0 || k >= static_cast<std::int64_t>(cum.size()) - 1) {
            add("E21", "mesh", "row " + std::to_string(r) + kFromZero + " names instance " + std::to_string(k) +
                               ", which does not exist");
            return;
          }
          if (starts[r] != at) {
            add("E21", "mesh", std::string("row_") + which + "_start disagrees with the instance "
                               "sizes at row " + std::to_string(r) + kFromZero);
            break;
          }
          const std::int64_t size = cum[static_cast<std::size_t>(k + 1)] - cum[static_cast<std::size_t>(k)];
          if (size > std::numeric_limits<std::int64_t>::max() - at) {
            add("E21", "mesh", std::string("the rows' ") + which + " counts add up past int64");
            break;
          }
          at += size;
        }
        const std::string vdim = std::string("/mesh/") + which + "_value";
        const std::int64_t values = scale_len(vdim);
        if (values >= 0 && values != at) {
          add("E21", "mesh", std::string(which) + " fields hold " + std::to_string(values) +
                             " values and the rows need " + std::to_string(at));
        }
      }
    });
  }
  // row_instance (per group, both kinds).
  if (group) {
    guarded("mesh/row_instance", [&] {
      if (!file_->is_dataset("/mesh/row_instance")) {
        add("E2", "mesh", "a mesh per group needs row_instance");
        return;
      }
      Object ri = object("/mesh/row_instance", "mesh/row_instance", "row_instance");
      DType t;
      if (!dtype_of(ri.info.type, &t) || t != DType::Int64) add("E4", "mesh/row_instance", "it is int64");
      if (check_dims(ri, {"row"}, {"/row"})) check_storage(ri, true, {true});
      const auto inst = ints(ri);
      const std::string label = per_.substr(6);
      if (!labels_.count(label)) return;
      const auto codes = ints(labels_[label]);
      std::map<std::int64_t, std::int64_t> of_code;
      std::int64_t next = 0;
      for (std::size_t r = 0; r < inst.size() && r < codes.size(); ++r) {
        const auto it = of_code.find(codes[r]);
        if (it == of_code.end()) {
          if (inst[r] != next) {
            add("E21", "mesh/row_instance", "instances must be numbered by first appearance; row " +
                                                std::to_string(r) + kFromZero + " has " + std::to_string(inst[r]) +
                                                " where " + std::to_string(next) + " comes next");
            return;
          }
          of_code[codes[r]] = next++;
        } else if (it->second != inst[r]) {
          add("E21", "mesh/row_instance", "two rows of one category have different instances (row " +
                                              std::to_string(r) + ", counting from 0)");
          return;
        }
      }
      if (next != instances_) {
        add("E21", "mesh/row_instance", "the rows use " + std::to_string(next) + " instances and the "
                                        "mesh holds " + std::to_string(instances_));
      }
    });
  }
}

void Validator::models() {
  const bool has = file_->is_group("/models");
  const bool computed = !coordinate_model_.empty() || !coordinate_output_.empty();
  if (computed && !(kind_ == "model" && per_ == "run")) {
    add("E16", "coordinates", "coordinates computed by a model belong to a model file whose mesh "
                              "is per run");
  }
  if (kind_ == "data") {
    if (has) add("E16", "models", "a data file holds no models");
    for (const auto* group : {&scalars_, &fields_}) {
      for (const auto& kv : *group) {
        if (kv.second.has("model")) {
          add("E16", kv.second.concept, "a data file stores its results; model belongs to model "
                                        "files");
        }
      }
    }
    return;
  }
  if (kind_ != "model") return;
  if (rows_ != 0) add("E16", "", "a model file has no rows");
  if (!has) {
    add("E16", "models", "a model file holds at least one model");
    return;
  }
  for (const Member& m : members("/models")) {
    if (m.kind != LinkKind::Hard || !m.is_group) continue;
    const std::string concept = "models/" + m.name;
    Object o;
    o.h5 = "/models/" + m.name;
    o.concept = concept;
    o.attrs = file_->attributes(o.h5);
    std::vector<RawAttr> named;
    for (const auto& a : o.attrs) {
      if (kModelAttrs.count(a.name)) named.push_back(a);
    }
    Object only = o;
    only.attrs = named;
    check_attrs(only, kModelAttrs);
    if (o.text("type").empty()) add("E17", concept, "a model needs its type");
    const auto inputs = split_spaces(o.text("inputs"));
    if (inputs.empty()) add("E17", concept, "a model lists its inputs");
    for (const auto& in : inputs) {
      if (in == "coordinates" ? !file_->exists("/mesh")
                              : !parameters_.count(in) && !arrays_.count(in) && !labels_.count(in)) {
        add("E17", concept, in == "coordinates" ? "it reads coordinates, and the file has no mesh"
                                                : "the input \"" + in + "\" is not a parameter, an array, a "
                                                  "label or coordinates");
      }
    }
    model_ids_.insert(m.name);
    // Every axis of model data has its one scale, named as §12 names it (E19).
    std::function<void(const std::string&, int)> model_scales = [&](const std::string& g,
                                                                     int depth) {
      if (depth >= kMaxDictDepth) return;
      const auto check_key = [&](const std::string& key) {
        const std::string problem = name_problem(key);
        if (!problem.empty()) add("E8", g.substr(1) + "/" + key, "the model-data key \"" + key + "\"" + problem);
      };
      for (const RawAttr& a : file_->attributes(g)) {
        if (!kMachinery.count(a.name)) check_key(a.name);
      }
      for (const Member& d : members(g)) {
        if (d.kind != LinkKind::Hard) continue;
        const std::string p = g + "/" + d.name;
        // The arrays' dimension scales, and only they, take the reserved prefix (§12).
        if (!(d.is_dataset && reserved_name(d.name) && file_->dataset_info(p).is_scale)) check_key(d.name);
        if (reserved_name(d.name)) continue;
        if (depth == 0 && kModelAttrs.count(d.name)) {
          add("E18", p.substr(1), "the model data's top level may not use \"" + d.name + "\", which is an "
                                  "attribute of the model");
        }
        if (d.is_group) {
          if (d.links == 1) model_scales(p, depth + 1);
          continue;
        }
        if (!d.is_dataset) continue;
        const Object array = object(p, p.substr(1), d.name);
        const DsetInfo& i = array.info;
        check_written(array);
        for (std::size_t a = 0; a < i.shape.size(); ++a) {
          const std::vector<std::string> none;
          const auto& at = a < i.scales.size() ? i.scales[a] : none;
          const std::string want = scale_name(d.name, a);
          if (at.size() != 1 || at[0] != want) {
            add("E19", p.substr(1), "axis " + std::to_string(a) + " needs exactly one dimension "
                                    "scale, named " + want);
            continue;
          }
          // The scale beside the dataset, as §12 places it, and no other of its
          // name; then as every scale (§9.4): the axis's extent, its
          // attribute creation order tracked and indexed.
          const std::string sp = g + "/" + want;
          if (i.scale_keys[a].size() != 1 || i.scale_keys[a][0] != file_->object_key(sp)) {
            add("E19", p.substr(1), "axis " + std::to_string(a) + " is attached to a scale named " +
                                    want + " that is not " + sp.substr(1));
            continue;
          }
          const DsetInfo sc = file_->dataset_info(sp);
          (void)file_->attributes(sp);   // that they can be read, for a copy
          if (!sc.is_scale) {
            add("E19", p.substr(1), "axis " + std::to_string(a) + " is attached to " + sp.substr(1) +
                                    ", which is not a dimension scale, or whose CLASS or REFERENCE_LIST is "
                                    "damaged");
          }
          const auto length = scale_length(sc);
          if (!length) {
            add("E19", p.substr(1), "axis " + std::to_string(a) + " is attached to " + sp.substr(1) +
                                    ", which is a scalar and gives no length");
          } else if (*length != i.shape[a]) {
            add("E19", p.substr(1), "axis " + std::to_string(a) + " has " +
                                    std::to_string(i.shape[a]) + " entries and its scale " + want +
                                    " says " + std::to_string(*length));
          }
          const auto grows = [&](const DsetInfo& x, std::size_t axis) {
            return axis < x.maxshape.size() && x.maxshape[axis] == H5S_UNLIMITED;
          };
          if (i.shape[a] != 0 && (grows(i, a) || grows(sc, 0))) {
            add("E19", p.substr(1), "axis " + std::to_string(a) + " is unlimited, which only an empty axis of "
                                    "model data may be");
          }
          if (!(sc.attr_order_tracked && sc.attr_order_indexed)) {
            add("E19", p.substr(1), "the scale " + want + " of axis " + std::to_string(a) +
                                    " needs attribute creation order tracked and indexed");
          }
        }
      }
    };
    guarded(concept, [&] { model_scales(o.h5, 0); });
    guarded(concept, [&] {
      const Dict numbers = read_dict_group(*file_, o.h5, true);
      if (o.text("type") != "nearest") return;
      const NearestLayout nm = nearest_from(numbers);
      const auto problems = nearest_input_problems(
          nm, inputs, [&](const std::string& c) -> std::optional<NearestInput> {
            if (auto it = parameters_.find(c); it != parameters_.end()) {
              return NearestInput{false, 1, it->second.real("lower"), it->second.real("upper")};
            }
            const auto it = arrays_.find(c);
            if (it == arrays_.end()) return std::nullopt;
            const auto& shape = it->second.info.shape;
            const auto width = shape.size() == 2 ? static_cast<std::int64_t>(shape[1]) : -1;
            return NearestInput{true, width, it->second.real("lower"), it->second.real("upper")};
          });
      for (const auto& problem : problems) add("E17", concept, problem);
      // Each output holds, for each point, what one row of the result or
      // coordinates it serves holds, and only values are served.  An output
      // left unnamed, or a mesh of unknown size, is reported by its own
      // check and skipped here (the kind is still checked).
      auto serves = [&](const std::string& kind, const std::string& what, const std::string& output,
                        std::int64_t per_row) {
        if (kind == "values" && (output.empty() || per_row < 0)) return;
        const std::string problem = nearest_request_problem(nm, output, kind, per_row);
        if (!problem.empty()) add("E17", concept, "a nearest model serving " + what + ": " + problem);
      };
      auto kind_of = [](const Object& o) {
        return request_kind(o.text("statistic"), o.real("q").has_value(), o.text("with_respect_to"));
      };
      for (const auto& kv : scalars_) {
        if (kv.second.text("model") != m.name) continue;
        serves(kind_of(kv.second), kv.second.concept, kv.second.text("output"), 1);
      }
      const bool sized = !mesh_kind_.empty() && n_nodes_ >= 0;
      for (const auto& kv : fields_) {
        if (kv.second.text("model") != m.name) continue;
        const bool node = kv.second.concept.rfind("node_fields/", 0) == 0;
        serves(kind_of(kv.second), kv.second.concept, kv.second.text("output"),
               !sized ? -1 : node ? n_nodes_ : n_cells_);
      }
      if (sized && axes_ > 0 && coordinate_model_ == m.name) {
        serves("values", "coordinates", coordinate_output_, n_nodes_ * axes_);
      }
    });
  }
  if (model_ids_.empty()) add("E16", "models", "a model file holds at least one model");
  if (!computed && per_ == "run" && !mesh_kind_.empty()) {
    add("E16", "coordinates", "a model file's coordinates per run are computed by a model; "
                              "name it");
  }
  if (computed && per_ == "run") {
    if (!model_ids_.count(coordinate_model_)) {
      add("E17", "coordinates", "names the model \"" + coordinate_model_ + "\", which does not exist");
    } else if (coordinate_output_.empty()) {
      add("E17", "coordinates", "coordinates a model computes name its output");
    }
  }
  for (const auto* group : {&scalars_, &fields_}) {
    for (const auto& kv : *group) {
      const Object& o = kv.second;
      const std::string model = o.text("model");
      if (model.empty()) {
        add("E16", o.concept, "every result of a model file names the model that computes it");
      } else if (!model_ids_.count(model)) {
        add("E17", o.concept, "names the model \"" + model + "\", which does not exist");
      } else if (o.text("output").empty()) {
        add("E17", o.concept, "a served result names its model's output");
      }
    }
  }
}

void Validator::relations_and_vectors() {
  std::map<std::string, const Object*> results;
  for (const auto& kv : scalars_) results[kv.first] = &kv.second;
  for (const auto& kv : fields_) results[kv.first] = &kv.second;
  std::map<std::string, std::vector<const Object*>> vectors;
  for (const auto& kv : results) {
    const Object& o = *kv.second;
    const std::string of = o.text("of"), stat = o.text("statistic"), wrt = o.text("with_respect_to");
    const bool is_field = o.concept.find('/') != std::string::npos;
    const std::string loc = is_field ? where_word(o.concept) : "scalar";
    // A statistic this version does not define: read as a plain result, so its
    // relation is not checked, but its vector and axis still are.
    const bool plain = !stat.empty() && stat != "std" && stat != "quantile";
    if (plain) {
      add("W5", o.concept, "the statistic \"" + stat + "\" is not defined by this version; the "
                           "result is read as a plain result");
    }
    if (!plain) {
      if (o.has("q") && stat != "quantile") add("E12", o.concept, "q belongs to a quantile");
      if (stat == "quantile") {
        const auto q = o.real("q");
        if (!q || !(*q > 0.0 && *q < 1.0)) add("E12", o.concept, "a quantile needs q in (0, 1)");
      }
      if (!stat.empty() && !wrt.empty()) {
        add("E12", o.concept, "a result is a statistic or a derivative, not both");
      }
      if ((!stat.empty() || !wrt.empty()) && of.empty()) {
        add("E12", o.concept, "a relation names its result in of");
      }
      if (!of.empty() && stat.empty() && wrt.empty()) {
        add("E12", o.concept, "of needs a statistic or with_respect_to");
      }
      if (!of.empty()) {
        const auto t = results.find(of);
        if (t == results.end()) {
          add("E12", o.concept, "of names \"" + of + "\", which is not a result");
        } else {
          const Object& target = *t->second;
          // One with a statistic this version does not define is a plain result.
          const std::string of_stat = target.text("statistic");
          if (of_stat == "std" || of_stat == "quantile" ||
              (of_stat.empty() && !target.text("with_respect_to").empty())) {
            add("E12", o.concept, "of names a relation");
          }
          const bool target_field = target.concept.find('/') != std::string::npos;
          const std::string tloc = target_field ? where_word(target.concept) : "scalar";
          if (wrt == "coordinates") {
            if (!(loc == "node" && tloc == "scalar")) {
              add("E12", o.concept, "a derivative with respect to node position is a node field whose "
                                    "of is a scalar");
            }
          } else if (tloc != loc) {
            add("E12", o.concept, "a relation has the location of its of");
          }
          if ((stat == "std" || stat == "quantile") && target.text("units") != o.text("units")) {
            add("E12", o.concept, "a " + stat + " has the units of its result");
          }
        }
      }
      if (!wrt.empty() && wrt != "coordinates" && !parameters_.count(wrt)) {
        add("E12", o.concept, "with_respect_to names \"" + wrt + "\", which is not a parameter" +
                              std::string(arrays_.count(wrt) ? " (it is an array)" : ""));
      }
      if (wrt == "coordinates" && o.text("axis").empty()) {
        add("E12", o.concept, "a derivative with respect to coordinates names its axis");
      }
    }
    const std::string vec = o.text("vector"), axis = o.text("axis");
    if (!vec.empty()) {
      if (!is_field) add("E13", o.concept, "scalars do not declare vectors");
      else if (axis.empty()) add("E13", o.concept, "a field of a vector names its axis");
      vectors[vec].push_back(&o);
    } else if (!axis.empty() && wrt != "coordinates") {
      add("E13", o.concept, "axis without vector on a field that is not a derivative");
    }
    if (!axis.empty() && axis != "x" && axis != "y" && axis != "z") {
      add("E13", o.concept, "axis is x, y or z");
    } else if (wrt == "coordinates" && axes_ > 0 && !axis.empty() &&
               (axis == "z" ? 2 : axis == "y" ? 1 : 0) >= axes_) {
      add("E13", o.concept, "axis " + axis + " is not among the coordinates' axes");
    }
  }
  for (const auto& kv : vectors) {
    std::set<std::string> axes;
    for (const Object* o : kv.second) {
      if (where_word(o->concept) != where_word(kv.second[0]->concept) ||
          o->text("units") != kv.second[0]->text("units")) {
        add("E13", o->concept, "the fields of vector " + kv.first + " differ in location or units");
      }
      if (!o->text("axis").empty() && !axes.insert(o->text("axis")).second) {
        add("E13", o->concept, "two fields of vector " + kv.first + " claim axis " + o->text("axis"));
      }
      const std::string a = o->text("axis");
      if (a.empty()) continue;   // reported above
      const int index = a == "x" ? 0 : (a == "y" ? 1 : 2);
      if (axes_ > 0 && index >= axes_) {
        add("E13", o->concept, "axis " + a + " is not among the coordinates' axes");
      }
    }
  }
}

void Validator::scales() {
  // Every pure dimension scale: creation order (E19).
  std::vector<std::string> candidates;
  for (const Member& m : members("/")) {
    if (m.kind == LinkKind::Hard && m.is_dataset && m.name.compare(0, 9, "category_") == 0) {
      candidates.push_back("/" + m.name);
    }
  }
  // An array's values' scale (gamut_<array>_d1); one that is missing is E19 there.
  for (const auto& kv : arrays_) {
    if (file_->is_dataset(array_scale(kv.first))) candidates.push_back(array_scale(kv.first));
  }
  for (const Member& m : members("/mesh")) {
    if (m.kind == LinkKind::Hard && m.is_dataset) candidates.push_back("/mesh/" + m.name);
  }
  for (const auto& p : candidates) {
    guarded(p.substr(1), [&] { (void)file_->attributes(p); });   // that they can be read, for a copy
    const DsetInfo i = file_->dataset_info(p);
    if (!i.is_scale) continue;
    if (!(i.attr_order_tracked && i.attr_order_indexed)) {
      add("E19", p.substr(1), "a dimension scale has attribute creation order tracked and indexed "
                              "(spec section 9.4)");
    }
  }
}

void Validator::warnings() {
  // Each object's values are read under its own path: one that cannot be
  // read is reported there (spec section 9.6), and the rest are checked.
  // W2 status, W3 non-finite results, W4 bounds, W10 negative std.
  for (const auto& kv : labels_) {
    if (kv.second.text("role") != "status") continue;
    const std::string table = kv.second.text("category");
    if (!tables_.count(table)) continue;
    const std::vector<std::string>& names = tables_[table];
    std::vector<std::int64_t> by_code(names.size(), 0);
    std::int64_t bad = 0, first = -1;
    const bool read = guarded(kv.first, [&] {
      each<std::int64_t>(kv.second, [&](std::size_t r, std::int64_t c) {
        if (c >= 0 && c < static_cast<std::int64_t>(names.size()) &&
            names[static_cast<std::size_t>(c)] != "converged") {
          if (first < 0) first = static_cast<std::int64_t>(r);
          ++bad;
          ++by_code[static_cast<std::size_t>(c)];
        }
        return true;
      });
    });
    if (read && bad > 0) {
      std::string counts;
      for (std::size_t c = 0; c < names.size(); ++c) {
        if (by_code[c] == 0) continue;
        counts += (counts.empty() ? "" : ", ") + std::to_string(by_code[c]) + " " + names[c];
      }
      const bool named = std::find(names.begin(), names.end(), "converged") != names.end();
      add("W2", kv.first, counted(bad, "row is", "rows are") + " not converged (" + counts +
                          "), the first row " + std::to_string(first) + kFromZero +
                          (named ? "; tools that train on the file may leave such rows out or "
                                   "refuse the file"
                                 : "; no status is named converged, the one name that marks a "
                                   "row as usable"));
    }
  }
  auto nonfinite = [&](const Object& o, bool scalar) {
    if (!o.text("model").empty()) return;
    std::int64_t bad = 0, first = -1;
    bool negative = false;
    const bool read = guarded(o.concept, [&] {
      each<double>(o, [&](std::size_t i, double x) {
        if (!std::isfinite(x)) {
          if (first < 0) first = static_cast<std::int64_t>(i);
          ++bad;
        }
        negative = negative || x < 0;
        return true;
      });
    });
    if (!read) return;
    if (bad > 0) {
      // Where a reader would look: a row, and on a shared mesh the node or
      // cell; a changing mesh's values are stored end to end.
      const auto f = static_cast<std::uint64_t>(first);
      const std::vector<hsize_t>& shape = o.info.shape;
      const bool node = o.h5.find("/node_fields/") != std::string::npos;
      std::string at = "element " + std::to_string(f);
      if (scalar) {
        at = "row " + std::to_string(f);
      } else if (shape.size() == 2 && shape[1] > 0) {
        at = "row " + std::to_string(f / shape[1]) + ", " + (node ? "node " : "cell ") +
             std::to_string(f % shape[1]);
      } else if (shape.size() == 1) {
        // A changing mesh: rows' values end to end, each row's start recorded.
        const std::string p = node ? "/mesh/row_node_start" : "/mesh/row_cell_start";
        std::vector<std::int64_t> starts;
        if (file_->is_dataset(p)) {
          guarded(p.substr(1), [&] { starts = ints(object(p, p.substr(1), "")); });
          const auto it = std::upper_bound(starts.begin(), starts.end(), static_cast<std::int64_t>(f));
          if (it != starts.begin()) {
            const auto r = static_cast<std::size_t>(it - starts.begin() - 1);
            at = "row " + std::to_string(r) + ", " + (node ? "node " : "cell ") +
                 std::to_string(static_cast<std::int64_t>(f) - starts[r]);
          }
        }
      }
      add("W3", o.concept, counted(bad, "value is", "values are") + " missing or not finite, the "
                           "first at " + at + kFromZero);
    }
    if (o.text("statistic") == "std" && negative) add("W10", o.concept, "a std is never negative");
  };
  for (const auto& kv : scalars_) nonfinite(kv.second, true);
  for (const auto& kv : fields_) nonfinite(kv.second, false);
  // Compare integers directly with the declared bounds. Converting to
  // double first can hide a W4 beyond 2^53. Invalid NaN bounds get E16.
  const auto beyond = [](auto x, double lo, double hi) {
    if constexpr (std::is_same<decltype(x), std::int64_t>::value) {
      return (!std::isnan(lo) && compare_int64(x, lo) < 0) ||
             (!std::isnan(hi) && compare_int64(x, hi) > 0);
    } else {
      return x < lo || x > hi;
    }
  };
  const auto integer_input = [](const Object& o) {
    DType t = DType::Float64;
    return dtype_of(o.info.type, &t) && t == DType::Int64;
  };
  const auto each_in_dtype = [&](const Object& o, const auto& f) {
    if (integer_input(o)) {
      each<std::int64_t>(o, f);
    } else {
      each<double>(o, f);
    }
  };
  for (const auto& kv : parameters_) {
    // A parameter is never missing (spec section 3.8): E5, as the writer
    // refuses it. Bounds give W4.
    const auto lo = kv.second.real("lower"), hi = kv.second.real("upper");
    bool missing = false, outside = false;
    guarded(kv.first, [&] {
      each_in_dtype(kv.second, [&](std::size_t r, auto x) {
        if (std::isnan(x) && !missing) {
          missing = true;
          add("E5", kv.first, "row " + std::to_string(r) + kFromZero + " has no value; a parameter is never "
                              "missing (spec section 3.8)");
        } else if (lo && hi && !outside && beyond(x, *lo, *hi)) {
          outside = true;
          add("W4", kv.first, "row " + std::to_string(r) + kFromZero + " is outside the bounds [" +
                              format_f64(*lo) + ", " + format_f64(*hi) + "]");
        }
        return !(missing && (outside || !lo || !hi));
      });
    });
  }
  for (const auto& kv : arrays_) {
    // An array is never missing (spec section 3.8): E5; bounds give W4.
    const DsetInfo& info = kv.second.info;
    const std::size_t width =
        info.shape.size() == 2 && info.shape[1] > 0 ? static_cast<std::size_t>(info.shape[1]) : 1;
    const auto lo = kv.second.real("lower"), hi = kv.second.real("upper");
    bool missing = false, outside = false;
    guarded(kv.first, [&] {
      each_in_dtype(kv.second, [&](std::size_t i, auto x) {
        const std::string at = "row " + std::to_string(i / width) + ", value " + std::to_string(i % width) + kFromZero;
        if (std::isnan(x) && !missing) {
          missing = true;
          add("E5", kv.first, at + " is missing; an array is never missing (spec section 3.8)");
        } else if (lo && hi && !outside && beyond(x, *lo, *hi)) {
          outside = true;
          add("W4", kv.first, at + " is outside the bounds [" + format_f64(*lo) + ", " +
                              format_f64(*hi) + "]");
        }
        return !(missing && (outside || !lo || !hi));
      });
    });
  }
  // W1: a published split dividing a generalisation group or a run.
  Object root;
  root.attrs = file_->attributes("/");
  std::vector<std::string> units;
  const std::string gg = root.text("generalisation_group");
  if (!gg.empty() && labels_.count(gg)) units.push_back(gg);
  for (const auto& kv : parameters_) {
    const std::string rg = kv.second.text("run_group");
    if (!rg.empty() && labels_.count(rg) &&
        std::find(units.begin(), units.end(), rg) == units.end()) {
      units.push_back(rg);
    }
  }
  for (const auto& kv : labels_) {
    if (kv.second.text("role") != "split") continue;
    std::vector<std::int64_t> split;
    if (!guarded(kv.first, [&] { split = ints(kv.second); })) continue;
    for (const auto& u : units) {
      std::vector<std::int64_t> groups;
      if (!guarded(u, [&] { groups = ints(labels_[u]); })) continue;
      std::map<std::int64_t, std::int64_t> side;
      std::set<std::int64_t> divided;
      std::int64_t first = 0;
      std::size_t first_row = 0;
      for (std::size_t r = 0; r < split.size() && r < groups.size(); ++r) {
        const auto it = side.find(groups[r]);
        if (it == side.end()) {
          side[groups[r]] = split[r];
        } else if (it->second != split[r] && divided.insert(groups[r]).second &&
                   divided.size() == 1) {
          first = groups[r];
          first_row = r;
        }
      }
      if (divided.empty()) continue;
      // The divided group by name, as its table gives it.
      const auto table = tables_.find(labels_[u].text("category"));
      std::string name = "code " + std::to_string(first);
      if (table != tables_.end() && first >= 0 &&
          first < static_cast<std::int64_t>(table->second.size())) {
        name = "\"" + table->second[static_cast<std::size_t>(first)] + "\"";
      }
      add("W1", kv.first, "the split places rows of one " + u + " on both sides: " + name +
                          " (row " + std::to_string(first_row) + ", counting from 0)" +
                          (divided.size() > 1
                               ? " and " + std::to_string(divided.size() - 1) + " more"
                               : std::string()));
    }
  }
  // W9: two rows of one run at the same time.
  for (const auto& kv : parameters_) {
    const std::string rg = kv.second.text("run_group");
    if (kv.second.text("role") != "time" || rg.empty() || !labels_.count(rg)) continue;
    std::vector<std::int64_t> g;
    if (!guarded(rg, [&] { g = ints(labels_[rg]); })) continue;
    // Consecutive integer ticks can coincide when rounded to double.
    const auto check_times = [&](const auto& t, auto format) {
      using Time = typename std::decay_t<decltype(t)>::value_type;
      std::set<std::pair<std::int64_t, Time>> seen;
      for (std::size_t r = 0; r < t.size() && r < g.size(); ++r) {
        if (std::isnan(t[r])) continue;   // E5, not an observation time
        if (!seen.insert({g[r], t[r]}).second) {
          add("W9", kv.first, "two rows of one run share the time " + format(t[r]) +
                              " (row " + std::to_string(r) + ", counting from 0)");
          break;
        }
      }
    };
    guarded(kv.first, [&] {
      if (integer_input(kv.second)) {
        check_times(ints(kv.second), format_i64);
      } else {
        check_times(floats(kv.second), format_f64);
      }
    });
  }
}

Report Validator::run() {
  try {
    file_.reset(new File(File::open_read(path_)));
  } catch (const Error& e) {
    add("E1", "", e.what());
    return report_;
  }
  guarded("", [&] { root_attrs(); });
  guarded("", [&] { walk_links(); });
  // The checks below read datasets, and one whose values are outside the
  // file is never read.
  if (stored_outside_) return report_;
  guarded("categories", [&] { tables(); });
  row();
  guarded("", [&] { root_objects(); });
  guarded("mesh", [&] { mesh(); });
  guarded("models", [&] { models(); });
  guarded("", [&] { relations_and_vectors(); });
  guarded("", [&] { scales(); });
  guarded("", [&] { warnings(); });
  return report_;
}

}  // namespace

Report validate_file(const std::string& path) { return Validator(path).run(); }

}  // namespace internal
}  // namespace gamut_core
