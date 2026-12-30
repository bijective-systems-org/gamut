// Reading a study of either format by one set of calls (gamut/study.h). What
// a name is comes from the schema of a gamut/1 file or the study of a gamut/2
// file, and values come through the calls of gamut.h and gamut/exchange.h, which
// check them.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <memory>
#include <numeric>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "capi_common.hpp"
#include "handles.hpp"
#include "names.hpp"
#include "notice.hpp"
#include "study_common.hpp"

#include <zlib.h>

#include <deque>
#include "../formats/gamut2/src/exchange_capi.hpp"
#include "../formats/gamut2/src/align.hpp"
#include "../formats/gamut2/src/frames.hpp"
#include "../formats/gamut2/src/stored.hpp"

namespace ex = gamut_core::exchange;
using namespace gamut_core;
using namespace gamut_core::internal;

struct gamut_study {
  std::string path;
  const gamut_file* one = nullptr;        // exactly one of the two
  const gamut_exchange* two = nullptr;
  gamut_file* own_one = nullptr;          // closed with this handle
  gamut_exchange* own_two = nullptr;
  std::int64_t first = 0;                 // where the caller counts from
  // Made when first asked for.
  mutable std::optional<std::vector<std::int64_t>> ids;
  mutable std::unordered_map<std::int64_t, std::int64_t> position;

  const Schema& schema() const { return one->reader->schema(); }
  const ex::Study& study() const { return ex::capi::study_of(two); }

  gamut_study() = default;
  gamut_study(const gamut_study&) = delete;
  gamut_study& operator=(const gamut_study&) = delete;
  ~gamut_study() {
    gamut_exchange_release(own_two);
    if (own_one != nullptr) gamut_abandon(own_one, 0);
  }
};

namespace {
std::uint64_t print_of(const void* values, std::size_t bytes) {
  const auto* p = static_cast<const Bytef*>(values);
  return static_cast<std::uint64_t>(crc32_z(0, p, bytes)) << 32 | (adler32_z(1, p, bytes) & 0xffffffffu);
}
// The last few thousand, under the lock that every call here holds.
struct ReadFields {
  std::map<std::pair<std::string, std::uint64_t>, std::string> from;
  std::deque<std::pair<std::string, std::uint64_t>> order;
};
ReadFields& read_fields() {
  static auto* all = new ReadFields();
  return *all;
}
}  // namespace

namespace gamut_core {
namespace internal {

void field_was_read(const std::string& name, const void* values, std::size_t bytes, const std::string& from) {
  ReadFields& all = read_fields();
  const auto put = all.from.insert_or_assign({name, print_of(values, bytes)}, from);
  if (!put.second) return;
  all.order.push_back(put.first->first);
  if (all.order.size() > 4096) {
    all.from.erase(all.order.front());
    all.order.pop_front();
  }
}

std::string field_read_from(const std::string& name, const std::vector<unsigned char>& values) {
  const auto at = read_fields().from.find({name, print_of(values.data(), values.size())});
  return at == read_fields().from.end() ? std::string() : at->second;
}

}  // namespace internal
}  // namespace gamut_core

namespace {

const gamut_study& of(const gamut_study* s) {
  require(s != nullptr, "the study is NULL");
  return *s;
}

using Names = std::vector<std::string>;

// --- What the names are ------------------------------------------------------

// The vectors of a study: the quantities that are the components of one, by
// direction, under a name that is no other object's.
struct Vector {
  std::string name;
  Names components;    // the quantities, in the order r, theta, x, y, z
  Names directions;    // "-z" for the opposite one
};

struct Vectors {
  std::vector<Vector> all;
  std::map<std::string, std::size_t> at;

  void add(const std::string& vector, const std::string& axis, const std::string& field) {
    const auto put = at.emplace(vector, all.size());
    if (put.second) all.push_back({vector, {}, {}});
    Vector& v = all[put.first->second];
    const auto before = std::upper_bound(v.directions.begin(), v.directions.end(), axis, [](const std::string& a, const std::string& b) {
      return ex::unsigned_direction(a) < ex::unsigned_direction(b);
    });
    v.components.insert(v.components.begin() + (before - v.directions.begin()), field);
    v.directions.insert(before, axis);
  }
  template <class Taken>
  std::vector<Vector> without(Taken taken) {
    all.erase(std::remove_if(all.begin(), all.end(), [&](const Vector& v) { return taken(v.name); }), all.end());
    return std::move(all);
  }
};

std::vector<Vector> vectors_of(const gamut_study& s) {
  Vectors out;
  if (s.one != nullptr) {
    for (const Result& r : s.schema().results) {
      if (!r.vector.empty()) out.add(r.vector, r.axis, r.name);
    }
    return out.without([&](const std::string& name) { return s.schema().name_taken(name) || name == kOneMesh; });
  }
  const ex::Study& m = s.study();
  for (const ex::Quantity& q : m.quantities) {
    // One without a vector is a quantity of its own.
    if (!q.component.vector.empty()) out.add(q.component.vector, q.component.axis, q.name);
  }
  std::set<std::string> held;
  if (!out.all.empty()) {
    for (const ex::Quantity& q : m.quantities) held.insert(q.name);
  }
  return out.without([&](const std::string& name) {
    return held.count(name) != 0 || m.find_support(name) || m.find_axis(name) || m.find_label(name) ||
           m.find_mesh_label(name) || m.find_correspondence(name) || m.find_frame(name);
  });
}

const char* const kKinds[] = {"inputs", "results",     "other", "labels",  "constants",
                              "meshes", "mesh_labels", "axes",  "vectors", "correspondences", "frames"};

template <class T>
Names names_in(const std::vector<T>& items) {
  Names out;
  for (const T& x : items) out.push_back(x.name);
  return out;
}

Names names_one(const Reader& r, const std::string& kind) {
  const auto both = [&](const char* a, const char* b) {
    Names out = r.names(a);
    const Names more = r.names(b);
    out.insert(out.end(), more.begin(), more.end());
    return out;
  };
  if (kind == "inputs") {
    // Those of a model in the order in which it reads them, which an array of its inputs has to follow.
    Names left = both("parameters", "arrays"), out;
    for (const Model& m : r.schema().models) {
      for (const std::string& name : m.inputs) {
        const auto at = std::find(left.begin(), left.end(), name);
        if (at == left.end()) continue;
        out.push_back(name);
        left.erase(at);
      }
    }
    out.insert(out.end(), left.begin(), left.end());
    return out;
  }
  if (kind == "results") {
    Names out = r.names("scalars");
    const Names fields = both("node_fields", "cell_fields");
    out.insert(out.end(), fields.begin(), fields.end());
    return out;
  }
  if (kind == "labels" || kind == "constants") return r.names(kind);
  if (kind == "mesh_labels") return both("node_labels", "cell_labels");
  if (kind == "meshes" && !r.schema().mesh.kind.empty()) return {kOneMesh};
  return {};
}

// In a contract or prediction the operations take every row label and
// every nonconstant quantity they do not supply (SPEC 7.4 and 8.3).
bool has_bindings(const gamut_study& study) {
  return study.two != nullptr && (study.two->of_contract != nullptr || study.study().attribution);
}

Names names_two(const gamut_study& study, const std::string& kind) {
  const ex::Study& s = study.study();
  if (kind == "meshes") return names_in(s.supports);
  if (kind == "axes") return names_in(s.axes);
  if (kind == "labels") return names_in(s.labels);
  if (kind == "mesh_labels") return names_in(s.mesh_labels);
  if (kind == "correspondences") return names_in(s.correspondences);
  if (kind == "frames") return names_in(s.frames);
  const bool bound = has_bindings(study);
  Names out;
  for (const ex::Quantity& q : s.quantities) {
    const char* is = q.association == ex::Association::Constant ? "constants"
                     : !q.role.empty()                          ? "inputs"
                     : ex::capi::stated_result(study.two, q)      ? "results"
                     : bound                                    ? "inputs"
                                                                : "other";
    if (kind == is) out.push_back(q.name);
  }
  // An input can be a word, such as a turbulence model.  It is among the labels too.
  for (const ex::RowLabel& l : s.labels) {
    if (kind == "inputs" && (bound || l.role == "design" || l.role == "condition")) out.push_back(l.name);
  }
  return out;
}

// The groups of gamut_names, which a gamut/1 study has too.
const char* const kGroups[] = {"parameters", "arrays", "scalars", "node_fields", "cell_fields",
                               "node_labels", "cell_labels", "tables", "models"};

Names names(const gamut_study& s, const std::string& kind) {
  const auto among = [&](const auto& all) { return std::find(std::begin(all), std::end(all), kind) != std::end(all); };
  if (s.one != nullptr && among(kGroups)) return s.one->reader->names(kind);
  require(among(kKinds), "no kind of names \"" + kind + "\"; the kinds are " +
                             listed(Names(std::begin(kKinds), std::end(kKinds))) +
                             (s.one == nullptr ? std::string()
                                               : ", and of a gamut/1 file also " +
                                                     listed(Names(std::begin(kGroups), std::end(kGroups)))));
  if (kind == "vectors") return names_in(vectors_of(s));
  return s.one != nullptr ? names_one(*s.one->reader, kind) : names_two(s, kind);
}

// Everything a caller can name, for a refusal to list.
[[noreturn]] void no_name(const gamut_study& s, const std::string& name) {
  Names all;
  for (const char* kind : kKinds) {
    for (const std::string& n : names(s, kind)) {
      if (std::find(all.begin(), all.end(), "\"" + n + "\"") != all.end()) continue;   // an input that is a label
      if (all.size() < 12) all.push_back("\"" + n + "\"");
      else if (all.size() == 12) all.push_back("more");
    }
  }
  throw Error("", "nothing is called \"" + name + "\"" +
                      (all.empty() ? "; the study is empty" : "; the study has " + listed(all)),
              name);
}

// --- What one name is --------------------------------------------------------

Value text(const std::string& v) { return v.empty() ? Value::null() : Value::text(v); }
template <class T>
Value count(T n) { return Value::integer(static_cast<std::int64_t>(n)); }
Value strings_value(const Names& v) {
  return Value::strings({static_cast<std::int64_t>(v.size())}, v);
}
Value bounds(const std::optional<double>& lower, const std::optional<double>& upper) {
  if (!lower || !upper) return Value::null();
  const double both[2] = {*lower, *upper};
  std::vector<unsigned char> bytes(sizeof both);
  std::memcpy(bytes.data(), both, sizeof both);
  return Value::numbers(DType::Float64, {2}, std::move(bytes));
}

// Every key a quantity, label, vector or mesh label has, each null.
Dict blank(const std::string& name) {
  Dict d;
  for (const char* key : {"units", "at", "mesh", "role", "dtype", "bounds", "length", "categories",
                          "relation", "vector", "component", "components", "frame", "reference_values", "run_group", "round_bits",
                          "long_name", "description"}) {
    d[key] = Value::null();
  }
  d["name"] = Value::text(name);
  d["axes"] = strings_value({});
  return d;
}

Value relation(const std::string& of, const std::string& statistic, const std::optional<double>& q,
               const std::string& method, const std::string& with_respect_to,
               const std::string& axis) {
  if (of.empty()) return Value::null();
  Dict d;
  d["of"] = Value::text(of);
  d["statistic"] = text(statistic);
  d["q"] = q ? Value::real(*q) : Value::null();
  d["method"] = text(method);
  d["with_respect_to"] = text(with_respect_to);
  d["axis"] = text(axis);
  return Value::dict(std::move(d));
}

// The vector that holds the field `name` as its component along `direction`.
std::string vector_with(const std::vector<Vector>& all, const std::string& name, const std::string& direction) {
  for (const Vector& v : all) {
    for (std::size_t i = 0; i < v.components.size(); ++i) {
      if (v.components[i] == name && v.directions[i] == direction) return v.name;
    }
  }
  return {};
}

bool same(const Value& a, const Value& b) {
  if (a.kind() != b.kind()) return false;
  if (a.kind() != Value::Kind::Dict) {
    return a.as_int() == b.as_int() && a.as_float() == b.as_float() && a.as_text() == b.as_text() &&
           a.shape() == b.shape() && a.bytes() == b.bytes() && a.items() == b.items();
  }
  return a.as_dict().size() == b.as_dict().size() &&
         std::all_of(a.as_dict().begin(), a.as_dict().end(), [&](const auto& item) {
           const auto other = b.as_dict().find(item.first);
           return other != b.as_dict().end() && same(item.second, other->second);
         });
}

// What all of its components have in common.  Where they describe the components of
// another vector, it describes that vector.
Dict vector_of(const gamut_study& s, const std::vector<Vector>& all, const Vector& v,
               Dict (*one)(const gamut_study&, const std::string&)) {
  Dict d = one(s, v.components.front());
  const auto of_vector = [&](Dict c, std::size_t i) {
    if (c.at("relation").kind() != Value::Kind::Dict) return c;
    Dict r = c.at("relation").as_dict();
    r["of"] = text(vector_with(all, r.at("of").as_text(), v.directions[i]));
    c["relation"] = r.at("of").kind() == Value::Kind::Null ? Value::null() : Value::dict(std::move(r));
    return c;
  };
  d = of_vector(std::move(d), 0);
  for (std::size_t i = 1; i < v.components.size(); ++i) {
    const Dict other = of_vector(one(s, v.components[i]), i);
    for (auto& [key, value] : d) {
      const auto at = other.find(key);
      if (at == other.end() || !same(value, at->second)) value = Value::null();
    }
  }
  d["name"] = Value::text(v.name);
  d["vector"] = d["component"] = Value::null();
  d["components"] = strings_value(v.components);
  d["directions"] = strings_value(v.directions);
  return d;
}

Value table_of(const Schema& s, const std::string& category) {
  const auto at = s.tables.find(category);
  return category.empty() || at == s.tables.end() ? Value::null() : strings_value(at->second);
}

Dict mesh_one(const Schema& s) {
  const Mesh& m = s.mesh;
  Dict d;
  d["name"] = Value::text(kOneMesh);
  d["units"] = text(m.coordinate_units);
  d["dimensions"] = count(m.axes);
  d["varies"] = m.kind == "changing" ? Value::text("mesh") : m.per == "fixed" ? Value::null() : Value::text("points");
  const bool varies = d["varies"].kind() != Value::Kind::Null;
  d["n_shapes"] = varies ? count(m.n_instances) : Value::null();
  d["group"] = text(m.per_group());
  d["n_points"] = m.kind == "changing" ? Value::null() : count(m.n_nodes);
  d["n_cells"] = m.kind == "changing" ? Value::null() : count(m.n_cells);
  d["positions"] = d["frame"] = d["coordinates"] = d["long_name"] = d["description"] = Value::null();
  d["has_reference"] = Value::boolean(false);
  return d;
}

Dict describe_one(const gamut_study& s, const std::string& name) {
  const Schema& m = s.schema();
  if (name == kOneMesh && !m.mesh.kind.empty()) return mesh_one(m);
  Dict d = blank(name);
  const auto put = [&](const char* key, const std::string& v) { d[key] = text(v); };
  if (const Parameter* p = m.parameter(name)) {
    put("units", p->units);
    put("at", "row");
    put("role", p->role);
    put("dtype", dtype_name(p->dtype));
    d["bounds"] = bounds(p->lower, p->upper);
    put("run_group", p->run_group);
    return d;
  }
  if (const Array* a = m.array(name)) {
    put("units", a->units);
    put("at", "row");
    put("role", a->role);
    put("dtype", dtype_name(a->dtype));
    d["bounds"] = bounds(a->lower, a->upper);
    d["length"] = count(a->length);
    return d;
  }
  if (const Label* l = m.label(name)) {
    put("at", "row");
    put("role", l->role);
    put("dtype", dtype_name(l->dtype));
    d["categories"] = table_of(m, l->category);
    return d;
  }
  if (const Constant* c = m.constant(name)) {
    put("units", c->units);
    put("dtype", dtype_name(c->dtype));
    return d;
  }
  for (const Result& r : m.results) {
    if (r.name != name) continue;
    const bool field = r.where != "scalar";
    put("units", r.units);
    put("at", field ? r.where : "row");
    if (field) put("mesh", kOneMesh);
    put("role", "result");
    if (!r.served()) put("dtype", dtype_name(r.dtype));
    d["relation"] = relation(r.relation.of, r.relation.statistic, r.relation.q, r.relation.method,
                             r.relation.with_respect_to, r.relation.axis);
    put("vector", r.vector);
    put("component", r.vector.empty() ? "" : r.axis);
    if (r.rounding && r.rounding->dtype) d["round_bits"] = count(r.rounding->bits);
    return d;
  }
  for (const MeshLabel& l : m.mesh.labels) {
    if (l.name != name) continue;
    put("at", l.where);
    put("mesh", kOneMesh);
    put("dtype", dtype_name(l.dtype));
    d["categories"] = table_of(m, l.category);
    return d;
  }
  no_name(s, name);
}

const char* place_name(ex::Association a) {
  return a == ex::Association::Node ? "node" : a == ex::Association::Cell ? "cell" : "row";
}

void shown(Dict& d, const ex::Shown& given) {
  d["long_name"] = text(given.name);
  d["description"] = text(given.description);
}

Dict mesh_two(const ex::Support& m) {
  Dict d;
  d["name"] = Value::text(m.name);
  d["units"] = text(m.units);
  d["dimensions"] = count(m.dimensions);
  d["varies"] = m.fixed() ? Value::null() : Value::text(m.changing() ? "mesh" : "points");
  d["n_shapes"] = m.selecting() ? count(m.instance_ids.size()) : Value::null();
  d["group"] = text(m.group.value_or(""));
  d["n_points"] = m.changing() ? Value::null() : count(m.site_ids.size());
  d["n_cells"] = m.changing() ? Value::null() : count(m.cells ? m.cells->ids.size() : 0);
  d["positions"] = text(m.position_vector);
  d["has_reference"] = Value::boolean(m.position_fields() && m.reference);
  d["frame"] = text(m.frame);
  d["coordinates"] = m.frame.empty() ? Value::null() : strings_value(m.directions);
  shown(d, m.shown);
  return d;
}

// The frame that a quantity is along a direction of: its own, or for a component that names none that of its mesh.
std::string frame_of(const ex::Study& m, const ex::Quantity& q) {
  if (q.component.empty() || !q.component.frame.empty()) return q.component.frame;
  const ex::Support* mesh = m.find_support(q.support);
  return mesh == nullptr ? std::string() : mesh->frame;
}

Dict frame_two(const gamut_study& s, const ex::Frame& f) {
  const ex::Study& m = s.study();
  if (m.stored) m.stored->need_frame(static_cast<std::size_t>(&f - m.frames.data()));   // its axes, checked first
  const auto part = [](const std::string& v) { return v == ex::kSameAsParent ? Value::text("same") : text(v); };
  Dict d, axes;
  for (std::size_t k = 0; k < 3; ++k) {
    if (!f.axes[k].empty()) axes[std::string(1, "xyz"[k])] = part(f.axes[k]);
  }
  d["name"] = Value::text(f.name);
  d["parent"] = text(f.parent);
  d["origin"] = part(f.origin);
  d["axes"] = axes.empty() ? Value::null() : Value::dict(std::move(axes));
  d["cylindrical_axis"] = text(f.cylindrical_axis);
  shown(d, f.shown);
  return d;
}

Dict describe_two(const gamut_study& s, const std::string& name) {
  const ex::Study& m = s.study();
  if (const ex::Frame* f = m.find_frame(name)) return frame_two(s, *f);
  if (const ex::Support* x = m.find_support(name)) return mesh_two(*x);
  if (const ex::Axis* a = m.find_axis(name)) {
    Dict d;
    d["name"] = Value::text(name);
    d["units"] = text(a->units);
    d["kind"] = Value::text(a->kind == ex::AxisKind::Coordinates ? "coordinates"
                            : a->kind == ex::AxisKind::Labels    ? "labels"
                                                                 : "index");
    d["length"] = count(a->size());
    shown(d, a->shown);
    return d;
  }
  if (const ex::Correspondence* c = m.find_correspondence(name)) {
    Dict d;
    d["name"] = Value::text(name);
    d["from_mesh"] = Value::text(c->from);
    d["to_mesh"] = Value::text(c->to);
    shown(d, c->shown);
    return d;
  }
  Dict d = blank(name);
  const auto put = [&](const char* key, const std::string& v) { d[key] = text(v); };
  if (const ex::Quantity* q = m.find_quantity(name)) {
    put("units", q->units);
    if (q->association != ex::Association::Constant) put("at", place_name(q->association));
    put("mesh", q->support);
    put("role", !q->role.empty() ? q->role : ex::capi::stated_result(s.two, *q) ? "result" : "");
    put("dtype", dtype_name(q->values.dtype()));
    d["bounds"] = bounds(q->lower, q->upper);
    d["axes"] = strings_value(q->axes);
    d["relation"] = relation(q->relation.of, q->relation.statistic, q->relation.q, q->relation.method,
                             q->relation.with_respect_to, "");
    put("vector", q->component.vector);
    put("component", q->component.axis);
    put("frame", frame_of(m, *q));
    if (!q->reference_values.empty()) {
      Dict made;
      for (const auto& [word, of] : q->reference_values) made[word] = Value::text(of);
      d["reference_values"] = Value::dict(std::move(made));
    }
    put("run_group", q->run_group.value_or(""));
    if (q->round_bits) d["round_bits"] = count(*q->round_bits);
    shown(d, q->shown);
    return d;
  }
  if (const ex::RowLabel* l = m.find_label(name)) {
    put("at", "row");
    put("role", l->role);
    put("dtype", dtype_name(l->dtype));
    d["categories"] = strings_value(l->categories);
    if (l->role == ex::kGroupRole) {
      ex::UsedCategories local;
      if (!m.stored) ex::check_row_codes(*l, &local);
      const auto& used = m.stored ? m.stored->decide_row_label(name) : local;
      Names absent;
      for (std::size_t i = 0; i < l->categories.size(); ++i) {
        if (!used.at(i)) absent.push_back(l->categories[i]);
      }
      d["without_rows"] = strings_value(absent);
    }
    shown(d, l->shown);
    return d;
  }
  if (const ex::MeshLabel* l = m.find_mesh_label(name)) {
    put("at", place_name(l->association));
    put("mesh", l->support);
    put("dtype", dtype_name(l->dtype));
    if (!l->categories.empty()) d["categories"] = strings_value(l->categories);
    shown(d, l->shown);
    return d;
  }
  no_name(s, name);
}

Dict describe_file(const gamut_study& s);

Dict describe(const gamut_study& s, const std::string& name) {
  if (name.empty()) return describe_file(s);
  const auto one = s.one != nullptr ? describe_one : describe_two;
  const std::vector<Vector> vectors = vectors_of(s);
  for (const Vector& v : vectors) {
    if (v.name == name) return vector_of(s, vectors, v, one);
  }
  return one(s, name);
}

const std::vector<std::int64_t>& row_ids(const gamut_study& s) {
  // A study that is being built can be given other rows.
  if (s.two != nullptr && !s.two->opened) s.position.clear();
  if (!s.ids || (s.two != nullptr && !s.two->opened)) {
    std::vector<std::int64_t> ids;
    if (s.one != nullptr) {
      ids.resize(static_cast<std::size_t>(s.schema().rows));
      if (!ids.empty()) {
        call([&](gamut_error* e) {
          return gamut_read(s.one, "row", nullptr, nullptr, GAMUT_INT64, ids.data(),
                            static_cast<std::int64_t>(ids.size() * 8), e);
        });
      }
    } else {
      ids = s.study().rows.held();
    }
    s.ids = std::move(ids);
  }
  return *s.ids;
}

std::size_t row_count(const gamut_study& s) {
  return s.one != nullptr ? static_cast<std::size_t>(s.schema().rows) : s.study().rows.size();
}

Dict describe_file(const gamut_study& s) {
  Dict d;
  const auto put = [&](const char* key, const std::string& v) { d[key] = text(v); };
  d["n_rows"] = count(row_count(s));
  put("format", gamut_study_format(&s));
  if (s.one != nullptr) {
    const Schema& m = s.schema();
    put("writer", m.writer);
    put("written_with", "");
    put("created", m.created);
    put("file_id", m.file_id);
    put("title", m.title);
    put("license", m.license);
    put("references", m.references);
    put("source", m.source);
    put("portion_marking", m.portion_marking);
    put("generalisation_group", m.generalisation_group);
    put("kind", m.kind == "model" ? "model" : "study");
    return d;
  }
  const ex::Study& study = s.study();
  const ex::Metadata& m = study.metadata;
  put("writer", "");
  put("written_with", m.writer.value_or(""));
  put("created", m.created.value_or(""));
  put("file_id", m.file_id.value_or(""));
  put("version_id", m.version_id.value_or(""));
  d["revision"] = m.revision ? count(*m.revision) : Value::null();
  put("title", m.title.value_or(""));
  put("license", m.license.value_or(""));
  put("references", m.references.value_or(""));
  put("source", m.source.value_or(""));
  put("note", m.note.value_or(""));
  put("portion_marking", m.marking.value_or(""));
  put("generalisation_group", study.generalisation_group.value_or(""));
  // Where it comes from.
  d["parent_revision"] = m.parent_revision ? count(*m.parent_revision) : Value::null();
  d["ancestor_version_ids"] = strings_value(m.ancestors);
  d["ancestor_row_counts"] = Value::null();
  if (!m.ancestor_rows.empty()) {
    std::vector<unsigned char> bytes(m.ancestor_rows.size() * sizeof(std::int64_t));
    std::memcpy(bytes.data(), m.ancestor_rows.data(), bytes.size());
    d["ancestor_row_counts"] =
        Value::numbers(DType::Int64, {static_cast<std::int64_t>(m.ancestor_rows.size())}, std::move(bytes));
  }
  d["added_version_ids"] = strings_value(m.added);
  put("computed_from_version_id", m.computed_from.value_or(""));
  d["derived_from_version_ids"] = strings_value(m.derived_from);
  put("kind", study.attribution ? "prediction" : "study");
  d["model"] = d["query"] = Value::null();
  if (study.attribution) {
    const ex::Attribution& a = *study.attribution;
    const auto source = [&](const char* key, const std::string& id, std::int64_t revision, const std::string& version) {
      d[key] = Value::dict({{"file_id", text(id)}, {"revision", count(revision)}, {"version_id", text(version)}});
    };
    source("model", a.model_id, a.model_revision, a.model_version_id.value_or(""));
    source("query", a.query_id, a.query_revision, a.query_version_id.value_or(""));
  }
  return d;
}

// --- Selections --------------------------------------------------------------

// Positions a caller chose along one dimension: `at`, each once and rising, and
// for the order they were asked in, where each is among them. Both are empty
// where that is every position.
struct Chosen {
  bool all = true;
  std::vector<std::int64_t> at;
  std::vector<std::size_t> order;   // empty where the caller's order is that of `at`
  std::size_t count = 0;            // what the caller gets

  std::size_t read(std::size_t length) const { return all ? length : at.size(); }
};

Chosen chosen(const std::int64_t* given, std::int64_t n, std::size_t length, std::int64_t first,
              const std::string& what) {
  Chosen c;
  c.count = length;
  if (given == nullptr) return c;
  require(n >= 0, "a negative count of " + what);
  c.all = false;
  c.count = static_cast<std::size_t>(n);
  c.at.reserve(c.count);
  bool rising = true;
  for (std::size_t i = 0; i < c.count; ++i) {
    const std::int64_t p = given[i] - first;
    if (p < 0 || static_cast<std::uint64_t>(p) >= length) {
      const std::string counted = " (counting from " + std::to_string(first) + ")";
      throw Error("", "no " + what + " " + std::to_string(given[i]) +
                          (length == 0 ? "; there are none"
                                       : "; the last is " +
                                             std::to_string(static_cast<std::int64_t>(length) - 1 + first) + counted));
    }
    rising = rising && (c.at.empty() || c.at.back() < p);
    c.at.push_back(p);
  }
  if (rising) return c;
  const std::vector<std::int64_t> asked = c.at;
  std::sort(c.at.begin(), c.at.end());
  c.at.erase(std::unique(c.at.begin(), c.at.end()), c.at.end());
  c.order.reserve(asked.size());
  for (const std::int64_t p : asked) {
    c.order.push_back(static_cast<std::size_t>(std::lower_bound(c.at.begin(), c.at.end(), p) - c.at.begin()));
  }
  return c;
}

// The runs of consecutive positions.  Those with less than this between them are one: a
// file is read in chunks of about as much, and each run is a read of its own.
const std::size_t kNearby = std::size_t{1} << 15;

std::vector<std::pair<std::size_t, std::size_t>> segments(const Chosen& c, std::size_t length) {
  if (c.all) return {{0, length}};
  std::vector<std::pair<std::size_t, std::size_t>> out;   // first, one past the last
  for (const std::int64_t p : c.at) {
    const auto at = static_cast<std::size_t>(p);
    if (!out.empty() && at <= out.back().second + kNearby) out.back().second = at + 1;
    else out.push_back({at, at + 1});
  }
  return out;
}

// --- Values ------------------------------------------------------------------

// How the values of one name lie: rows, the nodes or cells of a mesh, the rest.
struct Layout {
  // A mesh has no values; what can be asked is why a row has none.
  enum class What { Quantity, Label, MeshLabel, Axis, Constant, Mesh } what = What::Quantity;
  std::string name;
  std::string place = "row";      // or "node" or "cell"
  std::string mesh;
  DType dtype = DType::Float64;
  bool as_text = false;
  bool own_mesh = false;          // another mesh in each row
  bool result = false;
  std::vector<std::size_t> rest;  // the axes
  std::size_t length = 0;         // of an axis; the nodes or cells of the mesh or of the row's own
};

const ex::Quantity* quantity_two(const gamut_study& s, const std::string& name, std::int64_t* index) {
  const auto& all = s.study().quantities;
  for (std::size_t i = 0; i < all.size(); ++i) {
    if (all[i].name != name) continue;
    *index = static_cast<std::int64_t>(i);
    return &all[i];
  }
  return nullptr;
}

// The position among its instances of the shape that row `row` has.
std::size_t instance_at(const ex::Support& m, std::size_t row) {
  std::int64_t k = 0;
  m.selectors.read(row, 1, &k);
  return static_cast<std::size_t>(k);
}

std::size_t sites_two(const ex::Support& m, bool cells, std::optional<std::size_t> row) {
  if (!m.changing()) return cells ? (m.cells ? m.cells->ids.size() : 0) : m.site_ids.size();
  const std::size_t k = instance_at(m, *row);
  if (cells) return m.cells ? ex::instance_cells(m, k).count : 0;
  return ex::instance_sites(m, k).count;
}

// `row` is the one row chosen, when there is one.
Layout layout(const gamut_study& s, const std::string& name, std::optional<std::size_t> row, bool rows_given,
              std::size_t n_rows) {
  Layout out;
  out.name = name;
  const auto one_row = [&](const std::string& mesh) {
    if (n_rows == 1 && rows_given && row) return;
    throw Error("", name + ": " + mesh + " is another mesh in each row, with its own number of points and "
                        "cells, so the values of several rows make no one array. Read one row at a time",
                name);
  };
  const auto no_rows = [&](const std::string& has) {
    require(!rows_given, name + " has " + has + ", the same for every row; leave out the rows", name);
  };
  if (s.one != nullptr) {
    const Schema& m = s.schema();
    out.own_mesh = m.mesh.kind == "changing";
    if (const Parameter* p = m.parameter(name)) {
      out.dtype = p->dtype;
    } else if (const Array* a = m.array(name)) {
      out.dtype = a->dtype;
      out.rest = {static_cast<std::size_t>(a->length)};
    } else if (m.label(name) != nullptr) {
      out.what = Layout::What::Label;
      out.as_text = true;
    } else if (const Constant* c = m.constant(name)) {
      out.what = Layout::What::Constant;
      out.dtype = c->dtype;
      no_rows("one value");
    } else {
      const std::string kind = [&] {
        for (const Result& r : m.results) {
          if (r.name != name) continue;
          out.result = true;
          out.dtype = r.dtype;
          out.place = r.where == "scalar" ? "row" : r.where;
          return std::string("result");
        }
        for (const MeshLabel& l : m.mesh.labels) {
          if (l.name != name) continue;
          out.what = Layout::What::MeshLabel;
          out.place = l.where;
          out.dtype = DType::Int64;
          out.as_text = !l.category.empty();
          return std::string("label");
        }
        return std::string();
      }();
      if (kind.empty()) {
        if (name != kOneMesh || m.mesh.kind.empty()) no_name(s, name);
        out.what = Layout::What::Mesh;
        out.own_mesh = false;
        return out;
      }
    }
    if (out.place != "row") {
      out.mesh = kOneMesh;
      if (out.own_mesh) one_row("the mesh");
    } else {
      out.own_mesh = false;
    }
    if (out.what == Layout::What::MeshLabel && !out.own_mesh && rows_given && n_rows != 1) {
      no_rows("one value per " + out.place);
    }
    return out;
  }
  const ex::Study& m = s.study();
  std::int64_t index = 0;
  if (const ex::Quantity* q = quantity_two(s, name, &index)) {
    out.dtype = q->values.dtype();
    out.result = q->role.empty();
    if (q->association == ex::Association::Constant) {
      out.what = Layout::What::Constant;
      no_rows("one value");
      return out;
    }
    out.place = place_name(q->association);
    out.mesh = q->support;
    for (const std::string& a : q->axes) out.rest.push_back(m.find_axis(a)->size());
  } else if (m.find_label(name) != nullptr) {
    out.what = Layout::What::Label;
    out.as_text = true;
  } else if (const ex::MeshLabel* l = m.find_mesh_label(name)) {
    out.what = Layout::What::MeshLabel;
    out.place = place_name(l->association);
    out.mesh = l->support;
    out.dtype = DType::Int64;
    out.as_text = !l->categories.empty();
  } else if (const ex::Axis* a = m.find_axis(name)) {
    out.what = Layout::What::Axis;
    no_rows("positions of its own");
    out.as_text = a->kind == ex::AxisKind::Labels;
    out.dtype = a->kind == ex::AxisKind::Coordinates ? DType::Float64 : DType::Int64;
    out.length = a->size();
    return out;
  } else {
    if (const ex::Support* mesh = m.find_support(name)) {
      require(!mesh->position_fields(), "\"" + name + "\" is a mesh whose points are the values of " + mesh->position_vector +
                                            "; ask for those, or for the reasons why some are missing", name);
      out.what = Layout::What::Mesh;
      return out;
    }
    if (m.find_correspondence(name) != nullptr) {
      throw Error("", "\"" + name + "\" is a correspondence between two meshes, which has pairs of points and "
                          "no values", name);
    }
    require(m.find_frame(name) == nullptr, "\"" + name + "\" is a frame, which has directions and no values; describe it for the names of the "
                                               "vectors that hold its origin and its axes", name);
    no_name(s, name);
  }
  if (!out.mesh.empty()) {
    const ex::Support& mesh = *m.find_support(out.mesh);
    out.own_mesh = mesh.changing();
    if (out.own_mesh) one_row(out.mesh);
    if (out.what == Layout::What::MeshLabel && !out.own_mesh && rows_given && n_rows != 1) {
      no_rows("one value per " + out.place);
    }
    out.length = sites_two(mesh, out.place == "cell", row);
  }
  return out;
}

gamut_sel selection(const Chosen& c) {
  gamut_sel out{};
  if (c.all) return out;
  const std::size_t n = c.at.size();
  if (n > 0 && static_cast<std::size_t>(c.at.back() - c.at.front()) == n - 1) {
    out.kind = GAMUT_SEL_RANGE;
    out.start = c.at.front();
    out.stop = c.at.back() + 1;
    return out;
  }
  out.kind = GAMUT_SEL_INDEX;
  out.index = c.at.data();
  out.count = static_cast<std::int64_t>(n);
  return out;
}

// What a caller asked for, decided against the study: the layout, and the
// positions along the rows and the nodes or cells.
struct Request {
  Layout l;
  Chosen rows, sites;
  std::size_t n_sites = 0;   // of the whole mesh
  bool has_rows = true, has_sites = false;

  std::vector<std::int64_t> shape() const {
    std::vector<std::int64_t> out;
    if (has_rows) out.push_back(static_cast<std::int64_t>(rows.count));
    if (has_sites) out.push_back(static_cast<std::int64_t>(sites.count));
    for (const std::size_t n : l.rest) out.push_back(static_cast<std::int64_t>(n));
    return out;
  }
};

struct Asked {
  const std::int64_t* rows;
  std::int64_t n_rows;
  std::string where;
  const std::int64_t* sites;
  std::int64_t n_sites;
};

Request request(const gamut_study& s, const std::string& name, const Asked& a) {
  Request r;
  const std::size_t all = row_count(s);
  r.rows = chosen(a.rows, a.n_rows, all, s.first, "row");
  std::optional<std::size_t> row;
  if (!r.rows.all && r.rows.at.size() == 1) row = static_cast<std::size_t>(r.rows.at.front());
  r.l = layout(s, name, row, a.rows != nullptr, r.rows.count);
  const Layout& l = r.l;
  const auto what = l.what;
  r.has_rows = what == Layout::What::Quantity || what == Layout::What::Label || what == Layout::What::Mesh;
  r.has_sites = l.place != "row" || what == Layout::What::Axis;
  if (what == Layout::What::Constant) r.has_sites = false;
  if (l.place != "row" && s.one != nullptr) {
    // The reader counts them, and refuses what a model would have to compute.
    const Mesh& m = s.schema().mesh;
    const gamut_sel one = selection(r.rows);
    int rank = 0;
    std::int64_t shape[4] = {0, 0, 0, 0};
    call([&](gamut_error* e) {
      return gamut_shape(s.one, name.c_str(), m.kind == "changing" ? &one : nullptr, nullptr, &rank, shape, 4, e);
    });
    r.l.length = static_cast<std::size_t>(shape[rank - 1]);
  }
  r.n_sites = r.l.length;
  if (a.sites != nullptr) {
    require(l.place != "row", name + " has no nodes or cells to choose from", name);
    const std::string where = place_in(a.where);
    require(where == l.place, name + " has its values at the " + l.place + "s of " +
                                  (s.one != nullptr ? std::string("the mesh") : l.mesh) + ", not at " + where + "s",
            name);
    r.sites = chosen(a.sites, a.n_sites, r.n_sites, s.first, l.place);
  } else {
    r.sites.count = r.n_sites;
  }
  return r;
}

std::size_t product(const std::vector<std::size_t>& v) {
  return std::accumulate(v.begin(), v.end(), std::size_t(1), std::multiplies<std::size_t>());
}

std::size_t values_in(const std::vector<std::int64_t>& shape) {
  std::uint64_t n = 1;
  for (const std::int64_t d : shape) {
    const auto x = static_cast<std::uint64_t>(d);
    require(x == 0 || n <= ex::kMaxCount / 8 / x, "that is more values than one array holds; read a part of the rows");
    n *= x;
  }
  return static_cast<std::size_t>(n);
}

// The reason code of the shape that row `row` has: 0 where it has points.
std::uint8_t why_none(const ex::Support& m, std::size_t row) {
  std::uint8_t code = ex::kPresent;
  if (!m.changing()) return code;
  const std::size_t k = instance_at(m, row);   // which checks the shapes, those without a reason too
  if (!m.reasons.empty()) m.reasons.read(k, 1, &code);
  return code;
}

// The values at `rows` and `sites` as they are read, rising, into `out`; and
// their reasons into `why`, which can be null.
void read_one(const gamut_study& s, const Request& r, void* out, std::size_t n, std::uint8_t* why) {
  const Layout& l = r.l;
  const std::size_t width = dtype_size(l.dtype);
  const gamut_sel rows = selection(r.rows), sites = selection(r.sites);
  std::vector<unsigned char> held;
  if (out == nullptr && l.result) {
    held.resize(n * width);
    out = held.data();
  }
  if (out != nullptr) {
    call([&](gamut_error* e) {
      return gamut_read(s.one, l.name.c_str(), &rows, l.place == "row" ? nullptr : &sites,
                        static_cast<int>(l.dtype), out, static_cast<std::int64_t>(n * width), e);
    });
  }
  if (why == nullptr) return;
  std::fill(why, why + n, std::uint8_t{ex::kPresent});
  if (!l.result) return;
  const auto mark = [&](const auto* v) {
    for (std::size_t i = 0; i < n; ++i) {
      if (std::isnan(v[i])) why[i] = ex::kUnspecified;
    }
  };
  if (l.dtype == DType::Float64) mark(static_cast<const double*>(out));
  if (l.dtype == DType::Float32) mark(static_cast<const float*>(out));
}

void read_two(const gamut_study& s, const Request& r, void* out, std::size_t n, std::uint8_t* why) {
  const Layout& l = r.l;
  std::int64_t index = 0;
  quantity_two(s, l.name, &index);
  const std::size_t width = dtype_size(l.dtype), rest = product(l.rest);
  const int dtype = static_cast<int>(l.dtype);
  std::vector<std::uint8_t> codes;
  if (why == nullptr) {
    codes.resize(n);
    why = codes.data();
  }
  std::vector<std::int64_t> ids;
  if (r.rows.all) {
    ids = row_ids(s);
  } else {
    for (const std::int64_t p : r.rows.at) ids.push_back(row_ids(s)[static_cast<std::size_t>(p)]);
  }
  const auto n_ids = static_cast<std::int64_t>(ids.size());
  const auto n64 = [](std::size_t v) { return static_cast<std::int64_t>(v); };
  std::int64_t extents[ex::kMaxQuantityAxes + 2];
  const auto block = [&](const std::int64_t* row, std::int64_t n_row, const gamut_exchange_span* span,
                         void* values, std::uint8_t* reasons, std::size_t capacity) {
    call([&](gamut_error* e) {
      if (l.place == "cell") {
        return gamut_exchange_cell_block(s.two, index, l.mesh.c_str(), row, n_row, span, span ? 1 : 0, extents,
                                         ex::kMaxQuantityAxes + 2, dtype, values, n64(capacity), reasons,
                                         n64(capacity), nullptr, nullptr, e);
      }
      return gamut_exchange_typed_block(s.two, index, nullptr, row, n_row, span, span ? 1 : 0, extents,
                                        ex::kMaxQuantityAxes + 2, dtype, values, n64(capacity), reasons,
                                        n64(capacity), nullptr, 0, nullptr, 0, nullptr, nullptr, e);
    });
  };
  if (l.own_mesh) {
    // One row, whole; then the nodes or cells that were chosen.
    const std::size_t whole = r.n_sites * rest;
    std::vector<unsigned char> values;
    std::vector<std::uint8_t> reasons;
    void* into = out;
    std::uint8_t* codes_into = why;
    if (!r.sites.all) {
      values.resize(whole * width);
      reasons.resize(whole);
      into = out != nullptr ? values.data() : nullptr;
      codes_into = reasons.data();
    }
    std::int64_t instance = 0, offsets[2] = {0, 0};
    call([&](gamut_error* e) {
      const auto f = l.place == "cell" ? gamut_exchange_changing_cell_block : gamut_exchange_typed_block;
      return f(s.two, index, l.mesh.c_str(), ids.data(), 1, nullptr, 0, extents, ex::kMaxQuantityAxes + 2, dtype,
               into, n64(whole), codes_into, n64(whole), &instance, 1, offsets, 2, nullptr, nullptr, e);
    });
    for (std::size_t i = 0; !r.sites.all && i < r.sites.at.size(); ++i) {
      const std::size_t from = static_cast<std::size_t>(r.sites.at[i]) * rest;
      if (out != nullptr) {
        std::memcpy(static_cast<unsigned char*>(out) + i * rest * width, values.data() + from * width, rest * width);
      }
      std::memcpy(why + i * rest, reasons.data() + from, rest);
    }
    return;
  }
  if (l.place == "row" || r.sites.all) {
    block(ids.data(), n_ids, nullptr, out, why, n);
    return;
  }
  const auto parts = segments(r.sites, r.n_sites);
  const std::size_t picked = r.sites.at.size();
  if (parts.size() == 1 && parts[0].second - parts[0].first == picked) {
    const gamut_exchange_span span{l.mesh.c_str(), n64(parts[0].first), n64(picked)};
    block(ids.data(), n_ids, &span, out, why, n);
    return;
  }
  // Each run of nodes or cells for as many rows as fit a buffer.
  std::vector<unsigned char> values;
  std::vector<std::uint8_t> reasons;
  std::size_t done = 0;   // of the chosen
  for (const auto& part : parts) {
    const std::size_t span_length = part.second - part.first;
    std::size_t here = 0;
    while (done + here < picked && static_cast<std::size_t>(r.sites.at[done + here]) < part.second) ++here;
    const std::size_t one = span_length * rest;
    const std::size_t step = std::max<std::size_t>(1, (std::size_t(1) << 26) / std::max<std::size_t>(1, one * width));
    const gamut_exchange_span span{l.mesh.c_str(), n64(part.first), n64(span_length)};
    for (std::size_t row = 0; row < ids.size(); row += step) {
      const std::size_t some = std::min(step, ids.size() - row);
      values.resize(some * one * width);
      reasons.resize(some * one);
      block(ids.data() + row, n64(some), &span, out != nullptr ? values.data() : nullptr, reasons.data(), some * one);
      for (std::size_t k = 0; k < some; ++k) {
        for (std::size_t i = 0; i < here; ++i) {
          const std::size_t from = (k * span_length + static_cast<std::size_t>(r.sites.at[done + i]) - part.first) * rest;
          const std::size_t to = ((row + k) * picked + done + i) * rest;
          if (out != nullptr) {
            std::memcpy(static_cast<unsigned char*>(out) + to * width, values.data() + from * width, rest * width);
          }
          std::memcpy(why + to, reasons.data() + from, rest);
        }
      }
    }
    done += here;
  }
}

// The codes of a mesh label for the nodes or cells of the mesh or of the row.
std::vector<std::int64_t> mesh_codes(const gamut_study& s, const Request& r) {
  std::vector<std::int64_t> out(r.sites.count);
  std::vector<std::int64_t> whole(r.n_sites);
  if (s.one != nullptr) {
    const gamut_sel rows = selection(r.rows);
    if (!whole.empty()) {
      call([&](gamut_error* e) {
        return gamut_read(s.one, r.l.name.c_str(), r.l.own_mesh ? &rows : nullptr, nullptr, GAMUT_INT64, whole.data(),
                          static_cast<std::int64_t>(whole.size() * 8), e);
      });
    }
  } else {
    const ex::MeshLabel& l = *s.study().find_mesh_label(r.l.name);
    const ex::Support& m = *s.study().find_support(l.support);
    std::size_t from = 0;
    if (m.changing()) {
      const std::size_t k = instance_at(m, static_cast<std::size_t>(r.rows.at.front()));
      from = r.l.place == "cell" ? ex::instance_cells(m, k).first : ex::instance_sites(m, k).first;
    }
    l.codes.read(from, whole.size(), whole.data());
  }
  for (std::size_t i = 0; i < out.size(); ++i) {
    const std::size_t p = r.sites.all ? i
                          : static_cast<std::size_t>(r.sites.at[r.sites.order.empty() ? i : r.sites.order[i]]);
    out[i] = whole[p];
  }
  return out;
}

// The values of one name in the caller's order.
void read_values(const gamut_study& s, const Request& r, void* out, std::uint8_t* why) {
  const Layout& l = r.l;
  const std::vector<std::int64_t> shape = r.shape();
  const std::size_t n = values_in(shape), width = dtype_size(l.dtype);
  const auto present = [&] {
    if (why != nullptr) std::fill(why, why + n, std::uint8_t{ex::kPresent});
  };
  if (l.what == Layout::What::Constant) {
    present();
    if (out == nullptr) return;
    if (s.one != nullptr) {
      call([&](gamut_error* e) {
        return gamut_read(s.one, l.name.c_str(), nullptr, nullptr, static_cast<int>(l.dtype), out,
                          static_cast<std::int64_t>(width), e);
      });
      return;
    }
    std::int64_t index = 0;
    quantity_two(s, l.name, &index);
    call([&](gamut_error* e) {
      return gamut_exchange_quantity_typed_values(s.two, index, static_cast<int>(l.dtype), out, 1, nullptr, 0,
                                                  nullptr, nullptr, e);
    });
    return;
  }
  if (l.what == Layout::What::Axis) {
    present();
    if (out == nullptr) return;
    const auto& axes = s.study().axes;
    const auto at = std::find_if(axes.begin(), axes.end(), [&](const ex::Axis& a) { return a.name == l.name; });
    const auto index = static_cast<std::int64_t>(at - axes.begin());
    if (at->kind == ex::AxisKind::Coordinates) {
      call([&](gamut_error* e) {
        return gamut_exchange_axis_coordinates(s.two, index, static_cast<double*>(out),
                                               static_cast<std::int64_t>(n), e);
      });
      return;
    }
    std::int64_t length = 0;
    call([&](gamut_error* e) {
      return gamut_exchange_axis(s.two, index, nullptr, 0, nullptr, nullptr, 0, &length, e);
    });
    std::iota(static_cast<std::int64_t*>(out), static_cast<std::int64_t*>(out) + n, s.first);
    return;
  }
  if (l.what == Layout::What::Mesh) {
    require(out == nullptr, "\"" + l.name + "\" is a mesh, which has points and cells and no values", l.name);
    const ex::Support* m = s.one != nullptr ? nullptr : s.study().find_support(l.name);
    for (std::size_t i = 0; why != nullptr && i < n; ++i) {
      const std::size_t at = r.rows.order.empty() ? i : r.rows.order[i];
      why[i] = m == nullptr ? ex::kPresent : why_none(*m, r.rows.all ? i : static_cast<std::size_t>(r.rows.at[at]));
    }
    return;
  }
  if (l.what == Layout::What::MeshLabel) {
    present();
    const std::vector<std::int64_t> codes = mesh_codes(s, r);
    if (out != nullptr && n > 0) std::memcpy(out, codes.data(), n * 8);
    return;
  }
  const auto read = s.one != nullptr ? read_one : read_two;
  const std::size_t rows = r.rows.read(row_count(s)), sites = r.has_sites ? r.sites.read(r.n_sites) : 1;
  const std::size_t rest = product(l.rest);
  if (rows * sites * rest == 0 || n == 0) return;
  if (r.rows.order.empty() && r.sites.order.empty()) {
    read(s, r, out, n, why);
    return;
  }
  // Read each once and rising, then put them where they were asked for.
  const std::size_t held = rows * sites * rest;
  std::vector<unsigned char> values(out != nullptr ? held * width : 0);
  std::vector<std::uint8_t> reasons(why != nullptr ? held : 0);
  read(s, r, out != nullptr ? values.data() : nullptr, held, why != nullptr ? reasons.data() : nullptr);
  const std::size_t asked_sites = r.has_sites ? r.sites.count : 1;
  const std::size_t piece = r.sites.order.empty() ? sites * rest : rest;
  const std::size_t pieces = r.sites.order.empty() ? 1 : asked_sites;
  for (std::size_t i = 0; i < r.rows.count; ++i) {
    const std::size_t row = r.rows.order.empty() ? i : r.rows.order[i];
    for (std::size_t j = 0; j < pieces; ++j) {
      const std::size_t from = row * sites * rest + (r.sites.order.empty() ? 0 : r.sites.order[j] * rest);
      const std::size_t to = i * asked_sites * rest + j * piece;
      if (out != nullptr) {
        std::memcpy(static_cast<unsigned char*>(out) + to * width, values.data() + from * width, piece * width);
      }
      if (why != nullptr) std::memcpy(why + to, reasons.data() + from, piece);
    }
  }
}

std::optional<Vector> find_vector(const gamut_study& s, const std::string& name) {
  for (Vector& v : vectors_of(s)) {
    if (v.name == name) return std::move(v);
  }
  return std::nullopt;
}

// A vector's values have one type: that of its components where they agree.
DType vector_dtype(const std::vector<Request>& parts, const std::string& name) {
  DType t = parts.front().l.dtype;
  for (const Request& r : parts) {
    if (r.l.dtype == t) continue;
    require(r.l.dtype != DType::Int64 && t != DType::Int64,
            name + " has components of whole numbers and of floating-point numbers; read each by its own name", name);
    t = DType::Float64;
  }
  return t;
}

void read_vector(const gamut_study& s, const std::vector<Request>& parts, DType t, void* out, std::uint8_t* why) {
  const std::size_t n = values_in(parts.front().shape()), k = parts.size(), width = dtype_size(t);
  std::vector<std::uint8_t> reasons(why != nullptr ? n : 0);
  std::vector<unsigned char> values;
  for (std::size_t c = 0; c < k; ++c) {
    const DType own = parts[c].l.dtype;
    values.resize(out != nullptr ? n * dtype_size(own) : 0);
    read_values(s, parts[c], out != nullptr ? values.data() : nullptr, why != nullptr ? reasons.data() : nullptr);
    for (std::size_t i = 0; i < n; ++i) {
      if (why != nullptr) why[i * k + c] = reasons[i];
      if (out == nullptr) continue;
      unsigned char* to = static_cast<unsigned char*>(out) + (i * k + c) * width;
      if (own == t) {
        std::memcpy(to, values.data() + i * width, width);
      } else {
        float narrow;
        std::memcpy(&narrow, values.data() + i * sizeof narrow, sizeof narrow);
        const double wide = narrow;
        std::memcpy(to, &wide, sizeof wide);
      }
    }
  }
}

std::vector<Request> parts_of(const gamut_study& s, const Vector& v, const Asked& a) {
  std::vector<Request> out;
  for (const std::string& name : v.components) out.push_back(request(s, name, a));
  return out;
}

Names read_texts(const gamut_study& s, const Request& r) {
  const Layout& l = r.l;
  const std::string& name = l.name;
  require(l.as_text, name + " has numbers, not text", name);
  if (l.what == Layout::What::Axis) {
    std::int64_t index = 0;
    for (const ex::Axis& a : s.study().axes) {
      if (a.name == name) break;
      ++index;
    }
    const ex::Axis& a = *s.study().find_axis(name);
    // Asking for one checks them all.
    if (!a.labels.empty()) {
      call([&](gamut_error* e) { return gamut_exchange_axis_label(s.two, index, 0, nullptr, 0, nullptr, e); });
    }
    return a.labels;
  }
  if (l.what == Layout::What::MeshLabel) {
    const std::vector<std::int64_t> codes = mesh_codes(s, r);
    Names table;
    if (s.one != nullptr) {
      for (const MeshLabel& m : s.schema().mesh.labels) {
        if (m.name == name) table = s.one->reader->table(m.category);
      }
    } else {
      table = s.study().find_mesh_label(name)->categories;
    }
    Names out;
    out.reserve(codes.size());
    for (const std::int64_t c : codes) {
      if (c < 0 || static_cast<std::uint64_t>(c) >= table.size()) {
        throw Error("E9", name + ": code " + std::to_string(c) + " is outside its table", name);
      }
      out.push_back(table[static_cast<std::size_t>(c)]);
    }
    return out;
  }
  Names held;
  if (s.one != nullptr) {
    held = s.one->reader->label_names(name, r.rows.all ? Selection::all() : Selection::list(r.rows.at));
  } else {
    const ex::RowLabel& label = *s.study().find_label(name);
    const auto add = [&](std::int64_t code) { held.push_back(label.categories[static_cast<std::size_t>(code)]); };
    const std::vector<std::int64_t>& codes = label.codes.held();
    if (r.rows.all) {
      for (const std::int64_t c : codes) add(c);
    } else {
      for (const std::int64_t p : r.rows.at) add(codes[static_cast<std::size_t>(p)]);
    }
  }
  if (r.rows.order.empty()) return held;
  Names out;
  for (const std::size_t i : r.rows.order) out.push_back(held[i]);
  return out;
}

// --- Meshes ------------------------------------------------------------------

std::string mesh_name(const gamut_study& s, const char* asked) {
  const Names all = names(s, "meshes");
  const std::string name = given(asked);
  if (name.empty()) {
    require(!all.empty(), "the study has no mesh");
    require(all.size() == 1, "the study has the meshes " + listed(all) + "; name one of them");
    return all.front();
  }
  if (std::find(all.begin(), all.end(), name) == all.end()) {
    throw Error("", "no mesh \"" + name + "\"" +
                        (all.empty() ? "; the study has none"
                         : s.one != nullptr
                             ? "; a gamut/1 file keeps no name for its one mesh, which is called \"mesh\" here"
                             : "; the study has " + listed(all)),
                name);
  }
  return name;
}

// One mesh of a study, found: `row` of gamut/1, or the shape of gamut/2.
struct Found {
  std::string name;
  std::int64_t index = 0;        // gamut/2: the support
  std::int64_t row = -1;         // its position, or -1
  std::optional<std::int64_t> shape_id;
  bool reference = false;
  std::int64_t n_points = 0, n_cells = 0, n_corners = 0;
  int dimensions = 0;
};

const ex::Support& support(const gamut_study& s, const Found& f) {
  return s.study().supports[static_cast<std::size_t>(f.index)];
}

Found find_mesh(const gamut_study& s, const char* asked, int which, std::int64_t at) {
  Found f;
  f.name = mesh_name(s, asked);
  const Value varies = (s.one != nullptr ? mesh_one(s.schema()) : mesh_two(*s.study().find_support(f.name))).at("varies");
  switch (which) {
    case GAMUT_MESH_OF_ALL:
      require(varies.kind() == Value::Kind::Null,
              f.name + (varies.kind() != Value::Kind::Null && varies.as_text() == "points"
                            ? " has other points in each row"
                            : " is another mesh in each row") + "; say which row", f.name);
      break;
    case GAMUT_MESH_OF_ROW:
      f.row = chosen(&at, 1, row_count(s), s.first, "row").at.front();
      break;
    case GAMUT_MESH_OF_SHAPE:
      require(s.one == nullptr, "gamut/1 gives the shapes of its mesh no IDs; say which row", f.name);
      f.shape_id = at;
      break;
    case GAMUT_MESH_REFERENCE:
      f.reference = true;
      break;
    default:
      throw Error("", "which mesh is " + std::to_string(which) + ", which is no GAMUT_MESH_* value");
  }
  if (s.one != nullptr) {
    const Mesh& m = s.schema().mesh;
    require(!f.reference, "a gamut/1 mesh has no reference shape", f.name);
    const std::int64_t row = f.row;
    gamut_sel one{};
    if (m.kind == "changing") {
      one.kind = GAMUT_SEL_RANGE;
      one.start = row;
      one.stop = row + 1;
    }
    const auto length = [&](const char* name, int from_end) {
      int rank = 0;
      std::int64_t shape[4] = {0, 0, 0, 0};
      call([&](gamut_error* e) { return gamut_shape(s.one, name, &one, nullptr, &rank, shape, 4, e); });
      return shape[rank - from_end];
    };
    f.dimensions = m.axes;
    f.n_points = m.kind == "changing" ? length("coordinates", 2) : m.n_nodes;
    f.n_cells = length("cells/types", 1);
    f.n_corners = f.n_cells == 0 ? 0 : length("cells/connectivity", 1);
    return f;
  }
  const auto& all = s.study().supports;
  while (all[static_cast<std::size_t>(f.index)].name != f.name) ++f.index;
  const ex::Support& m = support(s, f);
  f.dimensions = static_cast<int>(m.dimensions);
  if (f.reference) {
    require(m.position_fields(), f.name + " has no reference shape: its points are not a quantity of the study", f.name);
    require(m.reference, f.name + " has no reference shape", f.name);
  }
  if (f.shape_id) {
    require(m.selecting(), f.name + (m.fixed() ? " is the same in every row" : " takes its points from " + m.position_vector) +
                               ", so its shapes have no IDs", f.name);
    for (std::size_t k = 0; !m.reasons.empty() && k < m.instance_ids.size(); ++k) {
      if (m.instance_ids[k] != *f.shape_id) continue;
      require(m.reasons[k] == ex::kPresent, "the shape " + std::to_string(*f.shape_id) + " of " + f.name + " has no points, for the reason \"" +
                                                ex::reason_name(m.reasons[k]) + "\"", f.name);
    }
  }
  if (m.position_fields()) {
    f.n_points = static_cast<std::int64_t>(m.site_ids.size());
    if (m.cells) {
      f.n_cells = static_cast<std::int64_t>(m.cells->ids.size());
      f.n_corners = static_cast<std::int64_t>(m.cells->node_ids.size());
    }
    return f;
  }
  if (m.selecting() && f.row >= 0) {
    std::int64_t id = 0;
    m.instance_ids.read(instance_at(m, static_cast<std::size_t>(f.row)), 1, &id);
    f.shape_id = id;
    const std::uint8_t why = why_none(m, static_cast<std::size_t>(f.row));
    const std::int64_t own = row_ids(s)[static_cast<std::size_t>(f.row)], place = f.row + s.first;
    require(why == ex::kPresent, "row " + std::to_string(place) + (own == place ? "" : " (ID " + std::to_string(own) + ")") + " has no " +
                                     f.name + ", for the reason \"" +
                                     ex::reason_name(why) + "\". The reasons of " + f.name + " say it for every row", f.name);
  }
  call([&](gamut_error* e) {
    return gamut_exchange_instance_info(s.two, f.index, f.shape_id.value_or(0), &f.n_points, &f.n_cells, &f.n_corners, e);
  });
  return f;
}

struct MeshOut {
  double* points;
  std::int64_t* point_ids;
  std::uint8_t* types;
  std::int64_t* offsets;
  std::int64_t* connectivity;
  std::int64_t* cell_ids;
};

void mesh_out(const gamut_study& s, const Found& f, const MeshOut& out) {
  const auto n_points = static_cast<std::size_t>(f.n_points), n_cells = static_cast<std::size_t>(f.n_cells);
  const auto n_corners = static_cast<std::size_t>(f.n_corners);
  const std::size_t n_values = n_points * static_cast<std::size_t>(f.dimensions);
  if (s.one != nullptr) {
    const Mesh& m = s.schema().mesh;
    gamut_sel row{};
    row.kind = GAMUT_SEL_RANGE;
    row.start = f.row;
    row.stop = f.row + 1;
    const auto read = [&](const char* name, const gamut_sel* rows, int dtype, void* into, std::size_t bytes) {
      if (into == nullptr || bytes == 0) return;
      call([&](gamut_error* e) {
        return gamut_read(s.one, name, rows, nullptr, dtype, into, static_cast<std::int64_t>(bytes), e);
      });
    };
    const gamut_sel* own = m.kind == "changing" ? &row : nullptr;
    read("coordinates", m.per == "fixed" ? nullptr : &row, GAMUT_FLOAT64, out.points, n_values * 8);
    if (n_cells > 0) {
      read("cells/types", own, GAMUT_UINT8, out.types, n_cells);
      read("cells/offsets", own, GAMUT_INT64, out.offsets, (n_cells + 1) * 8);
      read("cells/connectivity", own, GAMUT_INT64, out.connectivity, n_corners * 8);
    } else if (out.offsets != nullptr) {
      out.offsets[0] = 0;
    }
    if (out.point_ids != nullptr) std::iota(out.point_ids, out.point_ids + n_points, std::int64_t{0});
    if (out.cell_ids != nullptr) std::iota(out.cell_ids, out.cell_ids + n_cells, std::int64_t{0});
  } else {
    const ex::Support& m = support(s, f);
    std::vector<std::int64_t> ids(n_points);
    std::vector<std::int64_t> offsets(n_cells + 1), corners(n_corners);
    if (m.position_fields()) {
      m.site_ids.read(0, n_points, ids.data());
      if (out.points != nullptr && f.reference) {
        m.points.read(0, n_values, out.points);
      } else if (out.points != nullptr) {
        call([&](gamut_error* e) {
          return gamut_exchange_row_positions(s.two, f.index, row_ids(s)[static_cast<std::size_t>(f.row)], f.dimensions,
                                              out.points, static_cast<std::int64_t>(n_values), e);
        });
      }
      if (n_cells > 0) {
        call([&](gamut_error* e) {
          return gamut_exchange_cells(s.two, f.index, out.cell_ids, f.n_cells, out.types, f.n_cells, offsets.data(),
                                      f.n_cells + 1, corners.data(), f.n_corners, e);
        });
      }
    } else {
      call([&](gamut_error* e) {
        return gamut_exchange_instance(s.two, f.index, f.shape_id.value_or(0), f.dimensions, ids.data(), f.n_points,
                                       out.points, static_cast<std::int64_t>(n_values), out.cell_ids, out.types,
                                       f.n_cells, offsets.data(), f.n_cells + 1, corners.data(), f.n_corners, e);
      });
    }
    if (out.point_ids != nullptr) std::copy(ids.begin(), ids.end(), out.point_ids);
    if (out.offsets != nullptr) std::copy(offsets.begin(), offsets.end(), out.offsets);
    if (out.connectivity != nullptr) {
      // A cell names its points by ID; here they are positions.
      std::vector<std::size_t> order(n_points);
      std::iota(order.begin(), order.end(), std::size_t{0});
      if (!std::is_sorted(ids.begin(), ids.end())) {
        std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return ids[a] < ids[b]; });
      }
      for (std::size_t i = 0; i < n_corners; ++i) {
        const auto at = std::lower_bound(order.begin(), order.end(), corners[i],
                                         [&](std::size_t p, std::int64_t id) { return ids[p] < id; });
        out.connectivity[i] = static_cast<std::int64_t>(*at);
      }
    }
  }
  if (s.first == 0) return;
  for (std::size_t i = 0; out.offsets != nullptr && i <= n_cells; ++i) out.offsets[i] += s.first;
  for (std::size_t i = 0; out.connectivity != nullptr && i < n_corners; ++i) out.connectivity[i] += s.first;
}

Names mesh_data(const gamut_study& s, const std::string& mesh, const std::string& where) {
  Names out;
  const Names vectors = names(s, "vectors");
  for (const char* kind : {"results", "inputs", "other", "vectors", "mesh_labels"}) {
    for (const std::string& name : names(s, kind)) {
      const Dict d = describe(s, name);
      // A vector is one array, so its components are not others.
      const auto part = d.find("vector");
      if (part != d.end() && part->second.kind() == Value::Kind::Str &&
          std::find(vectors.begin(), vectors.end(), part->second.as_text()) != vectors.end()) {
        continue;
      }
      if (d.at("mesh").kind() == Value::Kind::Str && d.at("mesh").as_text() == mesh &&
          d.at("at").as_text() == where) {
        out.push_back(name);
      }
    }
  }
  return out;
}

// --- The summary -------------------------------------------------------------

std::string or_empty(const Value& v) { return v.kind() == Value::Kind::Str ? v.as_text() : std::string(); }

std::size_t characters(const std::string& s) {
  return static_cast<std::size_t>(std::count_if(s.begin(), s.end(), [](char c) { return (c & 0xC0) != 0x80; }));
}
std::string padded(const std::string& s, std::size_t width) {
  return s + std::string(width - std::min(width, characters(s)), ' ');
}

// The start of a text that is long, and how long it is.
std::string brief(std::string s) {
  const std::size_t n = characters(s), most = 100;
  if (n <= most) return s;
  std::size_t end = 0;
  for (std::size_t seen = 0; seen < most; ++end) seen += (s[end] & 0xC0) != 0x80 ? 1 : 0;
  while ((s[end] & 0xC0) == 0x80) ++end;   // no character is cut
  return s.substr(0, end) + "... (" + std::to_string(n) + " characters)";
}

// The names of a list, some of them where it is long.
std::string some_of(const Names& all, bool group = false) {
  const std::size_t n = all.size();
  Names shown(all.begin(), n > 6 ? all.begin() + 5 : all.end());
  if (group) {
    // A name can contain the words and punctuation of the report itself.
    for (std::string& name : shown) {
      if (legal_netcdf_name(name)) continue;
      std::ostringstream out;
      out << std::quoted(name);
      name = out.str();
    }
  }
  return listed(shown, n > 6 ? "," : "and") + (n > 6 ? " and " + std::to_string(n - 5) + " more" : "");
}

std::string category_words(const Dict& d) {
  const Names& all = d.at("categories").items();
  const auto group = d.find("without_rows");
  if (group == d.end()) return ": " + some_of(all);
  if (group->second.items().empty()) return ": " + some_of(all, true);
  const Names& absent = group->second.items();
  // Both lists follow the dictionary, even where the rows arrived out of order.
  Names present;
  auto next = absent.begin();
  for (const std::string& name : all) {
    if (next != absent.end() && name == *next) ++next;
    else present.push_back(name);
  }
  return (present.empty() ? "" : ": " + some_of(present, true)) + "; without rows: " + some_of(absent, true);
}

std::string mesh_words(const Dict& d, std::size_t rows) {
  const std::string varies = or_empty(d.at("varies"));
  std::string counts;
  if (d.at("n_points").kind() == Value::Kind::Int) {
    const auto counted = [&](const char* key, const char* one) {
      const std::int64_t n = d.at(key).as_int();
      return ", " + std::to_string(n) + " " + one + (n == 1 ? "" : "s");
    };
    counts = counted("n_points", "point") + (d.at("n_cells").as_int() > 0 ? counted("n_cells", "cell") : "");
  }
  if (!or_empty(d.at("frame")).empty()) counts += ", its points in " + listed(d.at("coordinates").items(), ",") + " of " + or_empty(d.at("frame"));
  if (varies.empty()) return "the same in every row" + counts;
  if (!or_empty(d.at("positions")).empty()) {
    return "same points and cells, positions given by " + or_empty(d.at("positions")) + counts;
  }
  std::string out = (varies == "points" ? "same points and cells, other positions per row" : "a mesh per row") + counts;
  const std::int64_t shapes = d.at("n_shapes").as_int();
  if (static_cast<std::uint64_t>(shapes) != rows) out += ", " + std::to_string(shapes) + (shapes == 1 ? " shape" : " shapes");
  return out;
}

// The value of a constant, one for each component of a vector, or that it has one where it cannot be read.
std::string constant_words(const gamut_study& s, const std::string& name) {
  try {
    if (const auto v = find_vector(s, name)) {
      std::string out;
      for (const std::string& part : v->components) out += (out.empty() ? "" : ", ") + constant_words(s, part);
      return out;
    }
    const Request r = request(s, name, {nullptr, 0, "", nullptr, 0});
    if (r.l.dtype == DType::Int64) {
      std::int64_t v = 0;
      read_values(s, r, &v, nullptr);
      return std::to_string(v);
    }
    float narrow = 0;
    double v = 0;
    const bool single = r.l.dtype == DType::Float32;
    read_values(s, r, single ? static_cast<void*>(&narrow) : static_cast<void*>(&v), nullptr);
    return format_f64(single ? static_cast<double>(narrow) : v);
  } catch (const Error&) {
    return "one for the study";
  }
}

std::string shown_note(const AttrValue& v) {
  return v.kind() == AttrValue::Kind::Str     ? v.as_text()
         : v.kind() == AttrValue::Kind::Float ? format_f64(v.as_float())
         : v.kind() == AttrValue::Kind::Bool  ? (v.as_bool() ? "true" : "false")
                                              : std::to_string(v.as_int());
}
std::string shown_note(const ex::NoteValue& v) {
  if (const auto* text = std::get_if<std::string>(&v)) return *text;
  if (const auto* whole = std::get_if<std::int64_t>(&v)) return std::to_string(*whole);
  return format_f64(std::get<double>(v));
}

// The labels of an axis, such as directions, or nothing where they cannot be read.
std::string axis_words(const gamut_study& s, const std::string& name, const Dict& d) {
  if (or_empty(d.at("kind")) != "labels" || d.at("length").as_int() == 0) return {};
  try {
    return ": " + some_of(read_texts(s, request(s, name, {nullptr, 0, "", nullptr, 0})));
  } catch (const Error&) {
    return {};   // what else the file declares still prints
  }
}

// The components of a vector in a frame that one line can say, by the vector: they differ in nothing but their directions.
// Those of a vector without a frame are lines of their own.
std::map<std::string, std::string> on_one_line(const gamut_study& s) {
  std::map<std::string, std::string> out;
  if (s.one != nullptr) return out;
  const ex::Study& m = s.study();
  for (const Vector& v : vectors_of(s)) {
    const ex::Quantity& first = *m.find_quantity(v.components.front());
    if (frame_of(m, first).empty()) continue;
    const bool alike = std::all_of(v.components.begin(), v.components.end(), [&](const std::string& part) {
      const ex::Quantity& q = *m.find_quantity(part);
      return q.role == first.role && ex::capi::stated_result(s.two, q) == ex::capi::stated_result(s.two, first) &&
             q.lower == first.lower && q.upper == first.upper && q.run_group == first.run_group && q.values.dtype() == first.values.dtype() &&
             q.relation.of.empty();
    });
    for (const std::string& part : v.components) {
      if (alike) out[part] = v.name;
    }
  }
  return out;
}

// What the vector `name` is to the frames: "the x axis of wind, written in body", or "".
std::string use_words(const gamut_study& s, const std::string& name) {
  Names uses;
  std::string parent;
  for (const ex::Frame& f : s.study().frames) {
    if (f.origin == name) uses.push_back("the origin of " + f.name);
    for (std::size_t k = 0; k < 3; ++k) {
      if (f.axes[k] == name) uses.push_back(std::string("the ") + "xyz"[k] + " axis of " + f.name);
    }
    if (f.origin == name || std::find(f.axes.begin(), f.axes.end(), name) != f.axes.end()) parent = f.parent;
  }
  return uses.empty() ? std::string() : listed(uses) + ", written in " + parent;
}

// What a frame says of itself, and its description.
std::string frame_words(const ex::Study& study, const ex::Frame& f) {
  Names is;
  const auto same = [](const std::string& v) { return v == ex::kSameAsParent; };
  if (!f.parent.empty()) is.push_back("in " + f.parent);
  if (!f.parent.empty()) is.push_back(f.origin.empty() ? "origin not stated" : same(f.origin) ? "same origin" : "origin " + f.origin);
  // The third follows from two, and shows a sign that somebody meant otherwise.
  const auto third = [&]() -> std::string {
    if (std::count(f.axes.begin(), f.axes.end(), "") != 1) return {};
    const std::size_t k = static_cast<std::size_t>(std::find(f.axes.begin(), f.axes.end(), "") - f.axes.begin()), i = (k + 1) % 3, j = (k + 2) % 3;
    std::array<std::array<double, 3>, 3> at{};
    for (const std::size_t a : {i, j}) {
      if (same(f.axes[a])) {
        at[a][a] = 1;
        continue;
      }
      for (const ex::Quantity* q : ex::named_by(study, f.axes[a])) {
        if (q->association != ex::Association::Constant) return std::string(1, "xyz"[k]) + " is " + "xyz"[i] + " cross " + "xyz"[j];
        const auto c = static_cast<std::size_t>(q->component.axis[0] - 'x');
        q->values.visit([&](const auto& v) { at[a][c] = static_cast<double>(v[0]); });
      }
    }
    std::string out = std::string(1, "xyz"[k]) + " is then along ";
    for (std::size_t c = 0; c < 3; ++c) {
      const double v = at[i][(c + 1) % 3] * at[j][(c + 2) % 3] - at[i][(c + 2) % 3] * at[j][(c + 1) % 3];
      char digits[32];
      std::snprintf(digits, sizeof digits, "%.3g", v == 0 ? 0.0 : v);   // no -0
      out += (c == 0 ? "" : " ") + std::string(digits);
    }
    return out;
  };
  for (std::size_t k = 0; k < 3; ++k) {
    const std::string axis(1, "xyz"[k]);
    if (!f.axes[k].empty()) is.push_back(same(f.axes[k]) ? "same " + axis : axis + " along " + f.axes[k]);
  }
  if (const std::string follows = third(); !follows.empty()) is.push_back(follows);
  if (!f.cylindrical_axis.empty()) is.push_back("r and theta about " + f.cylindrical_axis);
  // Its words are what says where the axes point, so they are not cut.
  const std::string text = f.shown.description.empty() ? f.shown.name : f.shown.description, what = listed(is, ",");
  return what.empty() && text.empty() ? "without a description" : what + (what.empty() || text.empty() ? "" : "; ") + text;
}

Names summary(const gamut_study& s) {
  struct Line {
    std::string kind, name, units, what;
  };
  std::vector<Line> lines;
  const bool one = s.one != nullptr;
  const Dict file = describe_file(s);
  std::vector<Line> origin;
  for (const char* key : {"model", "query"}) {
    const auto at = file.find(key);
    if (at == file.end() || at->second.kind() != Value::Kind::Dict) continue;
    const Dict& d = at->second.as_dict();
    origin.push_back({key, "", "", or_empty(d.at("file_id")) + " revision " + std::to_string(d.at("revision").as_int())});
  }
  // Which version of the study it is, where its producer named it or it has another before it.
  const auto revision = file.find("revision");
  if (revision != file.end() && revision->second.kind() == Value::Kind::Int) {
    const std::string id = or_empty(file.at("file_id"));
    const std::size_t before = file.at("ancestor_version_ids").items().size();
    if (!id.empty() && (!ex::canonical_uuid(id) || revision->second.as_int() > 1)) {
      const Value& parent = file.at("parent_revision");
      origin.push_back({"identity", "", "", id + " revision " + std::to_string(revision->second.as_int()) +
                                                (parent.kind() == Value::Kind::Int
                                                     ? ", parent revision " + std::to_string(parent.as_int()) : "") +
                                                (before == 0 ? "" : ", grew from " + std::to_string(before) +
                                                                        " earlier version" + (before == 1 ? "" : "s"))});
    }
  }
  if (one && s.schema().unfinished) {
    origin.push_back({"unfinished", "", "", "the program that writes it has not closed it, so more runs may have been planned"});
  }
  // The inputs are listed as the first model reads them.  Where another has them in another order, each is shown.
  if (one && s.schema().kind == "model") {
    const Names listed_so = names(s, "inputs");
    std::string each;
    bool differ = false;
    for (const Model& m : s.schema().models) {
      auto at = listed_so.begin();
      for (const std::string& name : m.inputs) {
        if (std::find(listed_so.begin(), listed_so.end(), name) == listed_so.end()) continue;
        at = std::find(at, listed_so.end(), name);
        differ = differ || at == listed_so.end();
      }
      each += (each.empty() ? "" : "; ") + m.id + " reads " + listed(m.inputs, ",");
    }
    if (differ) origin.push_back({"order", "", "", "the models read their inputs in different orders: " + each});
  }
  for (const char* key : {"title", "source", "portion_marking", "note"}) {
    const auto at = file.find(key);
    if (at == file.end() || or_empty(at->second).empty()) continue;
    origin.push_back({key == std::string("portion_marking") ? "marking" : key, "", "",
                      key == std::string("note") ? brief(or_empty(at->second)) : or_empty(at->second)});
  }
  Names notes;
  if (one) {
    for (const auto& [key, v] : s.one->reader->notes()) notes.push_back(key + ": " + brief(shown_note(v)));
  } else {
    for (const auto& [key, v] : s.study().metadata.keyed_notes) notes.push_back(key + ": " + brief(shown_note(v)));
  }
  const std::size_t shown_notes = notes.size() > 12 ? 10 : notes.size();
  for (std::size_t i = 0; i < shown_notes; ++i) origin.push_back({i == 0 ? "notes" : "", "", "", notes[i]});
  if (notes.size() > shown_notes) origin.push_back({"", "", "", "and " + std::to_string(notes.size() - shown_notes) + " more"});
  const std::map<std::string, std::string> joined = on_one_line(s);
  std::size_t described = file.count("description") == 0 || or_empty(file.at("description")).empty() ? 0 : 1;
  for (const char* kind : {"inputs", "results", "other", "labels", "constants", "axes", "meshes", "mesh_labels",
                           "correspondences"}) {
    bool first = true;
    const Names labels = std::strcmp(kind, "inputs") == 0 ? names(s, "labels") : Names();
    std::set<std::string> told;
    for (const std::string& each : names(s, kind)) {
      if (std::find(labels.begin(), labels.end(), each) != labels.end()) continue;   // with the labels, by its role
      const auto whole = joined.find(each);
      const std::string& name = whole == joined.end() ? each : whole->second;
      if (whole != joined.end() && !told.insert(name).second) continue;
      const Dict d = describe(s, name);
      if (d.count("description") != 0 && !or_empty(d.at("description")).empty()) ++described;
      Line l{first ? kind : "", name, d.count("units") ? or_empty(d.at("units")) : "", ""};
      std::replace(l.kind.begin(), l.kind.end(), '_', ' ');
      first = false;
      const std::string is = kind;
      if (is == "meshes") {
        l.what = mesh_words(d, row_count(s));
      } else if (is == "axes") {
        const std::int64_t n = d.at("length").as_int();
        l.what = std::to_string(n) + (n == 1 ? " position" : " positions") + axis_words(s, name, d);
      } else if (is == "correspondences") {
        l.what = "points of " + or_empty(d.at("from_mesh")) + " to points of " + or_empty(d.at("to_mesh"));
      } else {
        const std::string at = or_empty(d.at("at")), mesh = one ? "the mesh" : or_empty(d.at("mesh"));
        l.what = at.empty() ? constant_words(s, name)
                 : at == "row" ? (d.at("length").kind() == Value::Kind::Int
                                      ? std::to_string(d.at("length").as_int()) + " per row"
                                      : "one per row")
                 : at == "node" ? "at the nodes of " + mesh
                                : "in the cells of " + mesh;
        if (!d.at("axes").items().empty()) l.what += ", over " + listed(d.at("axes").items());
        const std::string role = or_empty(d.at("role"));
        if ((is == "inputs" || is == "labels") && !role.empty()) l.what += ", " + role;
        if (is == "labels" && role == "categorical" && has_bindings(s)) l.what += ", model input";
        if ((is == "labels" || is == "mesh_labels") && d.at("categories").kind() == Value::Kind::Strings) {
          l.what += category_words(d);
        }
        if (d.at("bounds").kind() == Value::Kind::Numbers) {
          double both[2];
          std::memcpy(both, d.at("bounds").bytes().data(), sizeof both);
          l.what += " from " + format_f64(both[0]) + " to " + format_f64(both[1]);
        }
        const std::string dtype = or_empty(d.at("dtype"));
        if (is != "labels" && is != "mesh_labels" && !at.empty() && !dtype.empty() && dtype != "float64") {
          l.what += ", " + dtype;
        }
        if (!or_empty(d.at("run_group")).empty()) l.what += ", its runs by " + or_empty(d.at("run_group"));
        if (!or_empty(d.at("vector")).empty()) {
          l.what += ", " + or_empty(d.at("component")) + " of " + or_empty(d.at("vector"));
        }
        const std::string frame = or_empty(d.at("frame")), use = one ? std::string() : use_words(s, name);
        // An origin can lack a direction; an axis has them all.
        if (!frame.empty() && (use.empty() || d.count("directions") == 0 || d.at("directions").items().size() < 3)) {
          l.what += ", along " + (d.count("directions") != 0 ? listed(d.at("directions").items(), ",") : or_empty(d.at("component"))) + " of " + frame;
        }
        if (!use.empty()) l.what += ", " + use;
        else if (is == "other") l.what += ", input or result not stated";
        if (d.at("relation").kind() == Value::Kind::Dict) {
          const Dict& r = d.at("relation").as_dict();
          const std::string statistic = or_empty(r.at("statistic")), of = or_empty(r.at("of"));
          l.what += statistic == "std" ? ", standard deviation of " + of
                    : statistic == "quantile" ? ", quantile " + (r.at("q").kind() == Value::Kind::Float
                                                                     ? format_f64(r.at("q").as_float()) : "") + " of " + of
                                              : ", derivative of " + of + " by " + or_empty(r.at("with_respect_to"));
        }
        if (d.at("reference_values").kind() == Value::Kind::Dict) {
          Names made;
          for (const auto& [word, of] : d.at("reference_values").as_dict()) made.push_back(word + " " + of.as_text());
          l.what += "; made with " + listed(made, ",");
        } else if (!one && is == "results" && !frame.empty() && use.empty()) {
          const ex::Quantity* q = s.study().find_quantity(name);
          for (const ex::Quantity& part : s.study().quantities) {
            if (q == nullptr && part.component.vector == name) q = &part;
          }
          if (q != nullptr && q->relation.empty() && ex::lacks_reference_values(*q)) l.what += "; no reference values";
        }
      }
      lines.push_back(std::move(l));
    }
  }
  // What the lines above leave out, so that nobody has to guess that it is there.
  Names also;
  if (described > 0) also.push_back(std::to_string(described) + (described == 1 ? " description" : " descriptions"));
  Names missing;
  if (!one) {
    for (const ex::Quantity& q : s.study().quantities) {
      if (q.reasons.empty()) continue;
      const auto whole = joined.find(q.name);
      const std::string& called = whole == joined.end() ? q.name : whole->second;
      if (std::find(missing.begin(), missing.end(), called) == missing.end()) missing.push_back(called);
    }
  }
  Names without;
  if (!one) {
    for (const ex::Support& m : s.study().supports) {
      if (!m.reasons.empty()) without.push_back(m.name);
    }
  }
  if (!without.empty()) also.push_back("rows without " + listed(without, "or"));
  if (!missing.empty()) {
    const std::size_t n = missing.size();
    if (n > 6) missing.resize(5);
    also.push_back("missing values in " + listed(missing, n > 6 ? "," : "and") +
                   (n > 6 ? " and " + std::to_string(n - 5) + " more" : ""));
  }
  if (!also.empty()) {
    std::string what;
    for (const std::string& a : also) what += (what.empty() ? "" : ", ") + a;
    origin.push_back({"also", "", "", what});
  }
  std::size_t kinds = 8, wide = 0, units = 0;
  for (const Line& l : lines) {
    kinds = std::max(kinds, characters(l.kind));
    wide = std::max(wide, characters(l.name));
    units = std::max(units, characters(l.units));
  }
  for (const Line& l : origin) kinds = std::max(kinds, characters(l.kind));
  Names out;
  const std::string is = or_empty(file.at("kind"));
  const std::string called = is == "prediction" ? "Prediction" : is == "model" ? "Model" : "Study";
  out.push_back(called + (s.path.empty() ? "" : " '" + shown_text(s.path) + "'") + " (" + gamut_study_format(&s) + ")");
  std::string rows = "  " + padded("rows", kinds + 2) + std::to_string(row_count(s));
  try {
    const std::vector<std::int64_t>& ids = row_ids(s);
    for (std::size_t i = 0; i < ids.size() && i < 5; ++i) {
      rows += (i == 0 ? (ids.size() == 1 ? ", ID " : ", IDs ") : ", ") + (i == 4 ? std::string("...") : std::to_string(ids[i]));
    }
  } catch (const Error&) {
    rows += ", IDs that cannot be read";   // what else the file declares still prints
  }
  out.push_back(rows);
  for (const Line& l : lines) {
    out.push_back("  " + padded(l.kind, kinds + 2) + padded(l.name, wide + 2) + padded(l.units, units + 2) + l.what);
  }
  if (!one) {
    const std::vector<ex::Frame>& frames = s.study().frames;
    std::size_t longest = 0;
    for (const ex::Frame& f : frames) longest = std::max(longest, characters(f.name));
    for (std::size_t i = 0; i < frames.size(); ++i) {
      std::string what = frame_words(s.study(), frames[i]);
      std::replace(what.begin(), what.end(), '\n', ' ');
      out.push_back("  " + padded(i == 0 ? "frames" : "", kinds + 2) + padded(frames[i].name, longest + 2) + what);
    }
  }
  // Where a prediction comes from, and what the file says of itself, on one line each.
  for (Line& l : origin) {
    std::replace(l.what.begin(), l.what.end(), '\n', ' ');
    out.push_back("  " + padded(l.kind, kinds + 2) + l.what);
  }
  for (std::string& line : out) line = shown_text(line);
  return out;
}

// A whole field of one row can come back on a mesh that is given with another run.
void remember(const gamut_study& s, const std::string& name, const Asked& a, const void* values, std::size_t bytes) {
  if (values == nullptr || a.rows == nullptr || a.n_rows != 1 || !a.where.empty() || a.sites != nullptr || bytes == 0) return;
  if (describe(s, name).at("mesh").kind() != Value::Kind::Str) return;
  field_was_read(name, values, bytes, "row " + std::to_string(a.rows[0]) + " of " + (s.path.empty() ? std::string("the study") : "\"" + s.path + "\""));
}

Asked asked(const std::int64_t* rows, std::int64_t n_rows, const char* where, const std::int64_t* sites,
            std::int64_t n_sites) {
  return {rows, n_rows, given(where), sites, n_sites};
}

}  // namespace

int gamut_study_of(const gamut_file* one, const gamut_exchange* two, const char* path, gamut_study** out,
                   gamut_error* err) {
  return guarded(err, [&] {
    require(out != nullptr, "out is NULL");
    *out = nullptr;
    require((one == nullptr) != (two == nullptr), "give a gamut/1 file or a gamut/2 study");
    require(one == nullptr || one->reader != nullptr, "the file is open to write; close it and open it to read");
    auto s = std::make_unique<gamut_study>();
    s->one = one;
    s->two = two;
    s->path = given(path);
    if (two != nullptr) s->study();   // refuses one with a quantity half written
    *out = s.release();
  });
}

int gamut_study_open(const char* path, const gamut_exchange_options* options, gamut_study** out, gamut_error* err) {
  const DeliverNotices notices;
  return guarded(err, [&] {
    require(out != nullptr, "out is NULL");
    *out = nullptr;
    int reader = 0;
    call([&](gamut_error* e) { return gamut_exchange_identify(path, &reader, e); });
    auto s = std::make_unique<gamut_study>();
    s->path = given(path);
    if (reader == GAMUT_EXCHANGE_CONTRACT) {
      throw Error("", "\"" + s->path + "\" is a model of gamut/2, not a study; open_contract opens it");
    }
    if (reader == GAMUT_EXCHANGE_STUDY) {
      call([&](gamut_error* e) { return gamut_exchange_open_with(path, options, &s->own_two, e); });
      s->two = s->own_two;
    } else {
      require(options == nullptr || (!options->memory && !options->as_read && !options->version && !options->level &&
                                     !options->strict && !options->use_model_constants),
              "\"" + s->path + "\" is a gamut/1 file, which is always read as it is asked for; options are for gamut/2");
      call([&](gamut_error* e) { return gamut_open(path, &s->own_one, e); });
      s->one = s->own_one;
    }
    *out = s.release();
  });
}

void gamut_study_close(gamut_study* s) {
  if (s == nullptr) return;
  const Lock lock(hdf5_mutex());
  delete s;
}

int gamut_study_count_from(gamut_study* s, int first, gamut_error* err) {
  return guarded(err, [&] {
    of(s);
    count_from(s->first, first);
  });
}

const char* gamut_study_format(const gamut_study* s) {
  return s != nullptr && s->one != nullptr ? gamut_format() : gamut_exchange_format();
}
const gamut_file* gamut_study_file(const gamut_study* s) { return s == nullptr ? nullptr : s->one; }
const gamut_exchange* gamut_study_exchange(const gamut_study* s) { return s == nullptr ? nullptr : s->two; }

int gamut_study_row_ids(const gamut_study* s, std::int64_t* ids, std::int64_t capacity, std::int64_t* n,
                        gamut_error* err) {
  return guarded(err, [&] {
    const std::size_t rows = row_count(of(s));
    if (n != nullptr) *n = static_cast<std::int64_t>(rows);
    if (ids == nullptr) return;
    require(capacity >= 0 && static_cast<std::size_t>(capacity) >= rows, "the study has " + std::to_string(rows) +
                                                                            " rows and room was given for " +
                                                                            std::to_string(capacity));
    const auto& all = row_ids(*s);
    std::copy(all.begin(), all.end(), ids);
  });
}

int gamut_study_find_rows(const gamut_study* s, const std::int64_t* ids, std::int64_t n, std::int64_t* rows,
                          gamut_error* err) {
  return guarded(err, [&] {
    of(s);
    require(n >= 0 && (n == 0 || (ids != nullptr && rows != nullptr)), "the row IDs or their positions are NULL");
    const auto& all = row_ids(*s);
    if (s->position.empty() && !all.empty()) {
      for (std::size_t i = 0; i < all.size(); ++i) s->position.emplace(all[i], static_cast<std::int64_t>(i));
    }
    for (std::int64_t i = 0; i < n; ++i) {
      const auto at = s->position.find(ids[i]);
      if (at == s->position.end()) {
        std::string first;
        for (std::size_t k = 0; k < all.size() && k < 5; ++k) {
          first += (k == 0 ? "" : ", ") + (k == 4 ? std::string("...") : std::to_string(all[k]));
        }
        throw Error("", "no row has the ID " + std::to_string(ids[i]) +
                            (all.empty() ? "; the study has no rows" : "; the IDs are " + first));
      }
      rows[i] = at->second + s->first;
    }
  });
}

int gamut_study_names(const gamut_study* s, const char* kind, gamut_strings** out, gamut_error* err) {
  return guarded(err, [&] {
    require(out != nullptr, "out is NULL");
    *out = strings(names(of(s), given(kind)));
  });
}

int gamut_study_describe(const gamut_study* s, const char* name, gamut_tree** out, gamut_error* err) {
  return guarded(err, [&] {
    require(out != nullptr, "out is NULL");
    auto tree = std::make_unique<gamut_tree>();
    tree->root = describe(of(s), given(name));
    *out = tree.release();
  });
}

int gamut_study_notes(const gamut_study* s, gamut_tree** out, gamut_error* err) {
  return guarded(err, [&] {
    require(out != nullptr, "out is NULL");
    auto tree = std::make_unique<gamut_tree>();
    if (of(s).one != nullptr) {
      for (const auto& [key, v] : s->one->reader->notes()) {
        tree->root[key] = v.kind() == AttrValue::Kind::Str     ? Value::text(v.as_text())
                          : v.kind() == AttrValue::Kind::Float ? Value::real(v.as_float())
                          : v.kind() == AttrValue::Kind::Bool  ? Value::boolean(v.as_bool())
                                                               : Value::integer(v.as_int());
      }
    } else {
      for (const auto& [key, v] : s->study().metadata.keyed_notes) {
        tree->root[key] = std::holds_alternative<std::string>(v)    ? Value::text(std::get<std::string>(v))
                          : std::holds_alternative<std::int64_t>(v) ? Value::integer(std::get<std::int64_t>(v))
                                                                    : Value::real(std::get<double>(v));
      }
    }
    *out = tree.release();
  });
}

int gamut_study_summary(const gamut_study* s, gamut_strings** out, gamut_error* err) {
  return guarded(err, [&] {
    require(out != nullptr, "out is NULL");
    *out = strings(summary(of(s)));
  });
}

int gamut_study_shape(const gamut_study* s, const char* name, const std::int64_t* rows, std::int64_t n_rows,
                      const char* where, const std::int64_t* sites, std::int64_t n_sites, int* dtype, int* rank,
                      std::int64_t* shape, int capacity, gamut_error* err) {
  return guarded(err, [&] {
    of(s);
    require(rank != nullptr, "rank is NULL");
    const Asked a = asked(rows, n_rows, where, sites, n_sites);
    std::vector<std::int64_t> out;
    int type = 0;
    if (const auto v = find_vector(*s, given(name))) {
      const auto parts = parts_of(*s, *v, a);
      out = parts.front().shape();
      out.push_back(static_cast<std::int64_t>(parts.size()));
      type = static_cast<int>(vector_dtype(parts, v->name));
    } else {
      const Request r = request(*s, given(name), a);
      out = r.shape();
      type = r.l.as_text ? static_cast<int>(GAMUT_TEXT) : static_cast<int>(r.l.dtype);
    }
    *rank = static_cast<int>(out.size());
    require(capacity >= *rank, "the shape has " + std::to_string(out.size()) + " dimensions and room was given for " +
                                   std::to_string(capacity));
    require(shape != nullptr || out.empty(), "shape is NULL");
    std::copy(out.begin(), out.end(), shape);
    if (dtype != nullptr) *dtype = type;
  });
}

int gamut_study_values(const gamut_study* s, const char* name, const std::int64_t* rows, std::int64_t n_rows,
                       const char* where, const std::int64_t* sites, std::int64_t n_sites, int dtype, void* values,
                       std::uint8_t* reasons, std::int64_t capacity, gamut_error* err) {
  return guarded(err, [&] {
    of(s);
    const Asked a = asked(rows, n_rows, where, sites, n_sites);
    const auto room = [&](std::size_t n, DType t) {
      require(capacity >= 0 && static_cast<std::uint64_t>(capacity) >= n,
              given(name) + " has " + std::to_string(n) + " values here and room was given for " +
                  std::to_string(capacity), given(name));
      require(values == nullptr || dtype == static_cast<int>(t),
              given(name) + " is " + dtype_name(t) + "; ask for its values as that", given(name));
    };
    if (const auto v = find_vector(*s, given(name))) {
      const auto parts = parts_of(*s, *v, a);
      const DType t = vector_dtype(parts, v->name);
      room(values_in(parts.front().shape()) * parts.size(), t);
      read_vector(*s, parts, t, values, reasons);
      remember(*s, given(name), a, values, values_in(parts.front().shape()) * parts.size() * dtype_size(t));
      return;
    }
    const Request r = request(*s, given(name), a);
    if (r.l.as_text) {
      // A label is never missing.
      const std::size_t n = values_in(r.shape());
      require(values == nullptr, given(name) + " has text; read it with gamut_study_texts", given(name));
      room(n, r.l.dtype);
      if (reasons != nullptr) std::fill(reasons, reasons + n, std::uint8_t{ex::kPresent});
      return;
    }
    room(values_in(r.shape()), r.l.dtype);
    read_values(*s, r, values, reasons);
    remember(*s, given(name), a, values, values_in(r.shape()) * dtype_size(r.l.dtype));
  });
}

int gamut_study_texts(const gamut_study* s, const char* name, const std::int64_t* rows, std::int64_t n_rows,
                      const char* where, const std::int64_t* sites, std::int64_t n_sites, gamut_strings** out,
                      gamut_error* err) {
  return guarded(err, [&] {
    of(s);
    require(out != nullptr, "out is NULL");
    require(!find_vector(*s, given(name)), given(name) + " has numbers, not text", given(name));
    *out = strings(read_texts(*s, request(*s, given(name), asked(rows, n_rows, where, sites, n_sites))));
  });
}

int gamut_study_mesh_size(const gamut_study* s, const char* mesh, int which, std::int64_t at, std::int64_t* n_points,
                          int* dimensions, std::int64_t* n_cells, std::int64_t* n_corners, int* has_shape_id,
                          std::int64_t* shape_id, gamut_error* err) {
  return guarded(err, [&] {
    const Found f = find_mesh(of(s), mesh, which, at);
    if (n_points != nullptr) *n_points = f.n_points;
    if (dimensions != nullptr) *dimensions = f.dimensions;
    if (n_cells != nullptr) *n_cells = f.n_cells;
    if (n_corners != nullptr) *n_corners = f.n_corners;
    if (has_shape_id != nullptr) *has_shape_id = f.shape_id ? 1 : 0;
    if (shape_id != nullptr && f.shape_id) *shape_id = *f.shape_id;
  });
}

int gamut_study_mesh(const gamut_study* s, const char* mesh, int which, std::int64_t at, std::int64_t n_points,
                     int dimensions, std::int64_t n_cells, std::int64_t n_corners, double* points,
                     std::int64_t* point_ids, std::uint8_t* cell_types, std::int64_t* cell_offsets,
                     std::int64_t* cell_connectivity, std::int64_t* cell_ids, gamut_error* err) {
  return guarded(err, [&] {
    const Found f = find_mesh(of(s), mesh, which, at);
    require(f.n_points == n_points && f.dimensions == dimensions && f.n_cells == n_cells && f.n_corners == n_corners,
            "the arrays are not of the sizes that gamut_study_mesh_size gives", f.name);
    mesh_out(*s, f, {points, point_ids, cell_types, cell_offsets, cell_connectivity, cell_ids});
  });
}

int gamut_study_mesh_data(const gamut_study* s, const char* mesh, const char* where, gamut_strings** out,
                          gamut_error* err) {
  return guarded(err, [&] {
    require(out != nullptr, "out is NULL");
    of(s);
    *out = strings(mesh_data(*s, mesh_name(*s, mesh), place_in(given(where))));
  });
}
