// One set of calls for a study of either format, gamut/1 or gamut/2: study.h in
// C++ terms, header-only.
//
//   gamut::OpenStudy study = gamut::open_study("sweep.gamut");
//   std::cout << study;                                         // what it holds
//   gamut::Array<double> p = study.values("pressure");          // every row
//   gamut::Mesh wing = study.mesh("wing", gamut::row(1));       // of the second row
//
//   gamut::NewStudy sweep = gamut::create_study("again.gamut", "gamut/2");
//   sweep.input("angle", {{"units", "degree"}, {"role", "condition"}});
//   sweep.result("pressure", {{"units", "Pa"}, {"at", "cell"}});
//   sweep.mesh("wing", {{"units", "m"}, {"varies", "points"}});
//   sweep.add_run({{"angle", 2.0}}, wing);
//   sweep.close();
//
// The calls and the words of a declaration are those of the Python package.
// Rows, points and cells are positions from 0; what is called an id is the
// producer's own number.  A failure throws gamut::Error.  Several threads may use
// one study, open or new, and close it.  Moving or destroying it is for one, as for
// any object.  gamut.hpp and gamut/exchange.hpp have what is particular to each format.
#ifndef GAMUT_STUDY_HPP
#define GAMUT_STUDY_HPP

#include <gamut/exchange.hpp>
#include <gamut/gamut.hpp>
#include <gamut/study.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <ostream>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace gamut {

// Things by name.  A list in braces that gives a name twice is refused, where a
// std::map would keep one of the two and say nothing.
template <class T>
class Named : public std::map<std::string, T> {
 public:
  Named() = default;
  Named(std::initializer_list<std::pair<const std::string, T>> list) {
    for (const auto& [name, value] : list) {
      if (!this->emplace(name, value).second) throw Error("", name + " is given twice");
    }
  }
  Named(std::map<std::string, T> given) : std::map<std::string, T>(std::move(given)) {}
};

// Which part of a study a call is about: rows, and nodes or cells of a field;
// or which mesh.  Made by the functions below and put together:
//
//   study.values("pressure", gamut::row(1).cells({0, 4, 9}))
//
// Several rows, nodes or cells keep their dimension in what is returned, and a
// single one has none.
class At {
 public:
  At& rows(std::vector<int64_t> positions) { return set(rows_, std::move(positions), false, "rows"); }
  At& row(int64_t position) { return set(rows_, {position}, true, "rows"); }
  At& row_ids(std::vector<int64_t> ids) { return set(row_ids_, std::move(ids), false, "row IDs"); }
  At& row_id(int64_t id) { return set(row_ids_, {id}, true, "row IDs"); }
  At& nodes(std::vector<int64_t> positions) { return sites("node", std::move(positions), false); }
  At& node(int64_t position) { return sites("node", {position}, true); }
  At& cells(std::vector<int64_t> positions) { return sites("cell", std::move(positions), false); }
  At& cell(int64_t position) { return sites("cell", {position}, true); }
  // Of a mesh: the stored shape with this ID; the shape that a mesh whose points
  // are a result is compared with; and its points and cells alone, without the
  // values on it.
  At& shape_id(int64_t id) {
    shape_id_ = id;
    return *this;
  }
  At& reference() {
    reference_ = true;
    return *this;
  }
  At& without_data() {
    data_ = false;
    return *this;
  }

 private:
  friend class OpenStudy;
  struct Chosen {
    std::vector<int64_t> at;
    bool single = false;
  };
  std::optional<Chosen> rows_, row_ids_, sites_;
  std::string where_;
  std::optional<int64_t> shape_id_;
  bool reference_ = false, data_ = true;

  At& set(std::optional<Chosen>& to, std::vector<int64_t> v, bool single, const char* what) {
    if (to) throw Error("", std::string(what) + " are given twice");
    to = Chosen{std::move(v), single};
    return *this;
  }
  At& sites(const char* where, std::vector<int64_t> v, bool single) {
    set(sites_, std::move(v), single, "nodes or cells");
    where_ = where;
    return *this;
  }
};

inline At rows(std::vector<int64_t> positions) {
  At at;
  at.rows(std::move(positions));
  return at;
}
inline At row(int64_t position) {
  At at;
  at.row(position);
  return at;
}
inline At row_ids(std::vector<int64_t> ids) {
  At at;
  at.row_ids(std::move(ids));
  return at;
}
inline At row_id(int64_t id) {
  At at;
  at.row_id(id);
  return at;
}
inline At nodes(std::vector<int64_t> positions) {
  At at;
  at.nodes(std::move(positions));
  return at;
}
inline At node(int64_t position) {
  At at;
  at.node(position);
  return at;
}
inline At cells(std::vector<int64_t> positions) {
  At at;
  at.cells(std::move(positions));
  return at;
}
inline At cell(int64_t position) {
  At at;
  at.cell(position);
  return at;
}
inline At shape_id(int64_t id) {
  At at;
  at.shape_id(id);
  return at;
}
inline At reference() {
  At at;
  at.reference();
  return at;
}

// Values with their shape, in the type they are stored in: float64, float32,
// int64 or text.
class Data {
 public:
  std::vector<int64_t> shape;
  std::variant<std::vector<double>, std::vector<float>, std::vector<int64_t>, std::vector<std::string>> values;
  // Of a vector or a component on a mesh from a study: its frame, if any, and the
  // direction of each column.  A study that declares others refuses the values.
  std::string frame;
  std::vector<std::string> directions;

  Data() = default;
  // One value per node or cell, or per row.
  template <class T>
  Data(std::vector<T> v) : shape{static_cast<int64_t>(v.size())}, values(std::move(v)) {}
  template <class T>
  Data(Array<T> a) : shape(std::move(a.shape)), values(std::move(a.values)) {}
  template <class T>
  Data(std::vector<int64_t> s, std::vector<T> v) : shape(std::move(s)), values(std::move(v)) {}

  bool is_text() const { return values.index() == 3; }
  size_t size() const {
    return std::visit([](const auto& v) { return v.size(); }, values);
  }
  // As T, where T holds every one of them exactly: any number as double, unless
  // it is a whole number above 2^53.
  template <class T>
  Array<T> as() const {
    return {shape, std::visit([](const auto& v) { return exactly<T>(v); }, values)};
  }

 private:
  template <class T, class From>
  static std::vector<T> exactly(const std::vector<From>& v) {
    if constexpr (std::is_same_v<T, From>) {
      return v;
    } else if constexpr (std::is_same_v<T, std::string> || std::is_same_v<From, std::string>) {
      throw Error("", std::is_same_v<From, std::string> ? "the values are text; read them as std::string"
                                                         : "the values are numbers, not text");
    } else if constexpr (std::is_same_v<T, double>) {
      std::vector<double> out;
      out.reserve(v.size());
      for (const From x : v) {
        if constexpr (std::is_same_v<From, int64_t>) {
          if (x > (int64_t(1) << 53) || x < -(int64_t(1) << 53))
            throw Error("", std::to_string(x) + " is not a double exactly; read the values as int64_t");
        }
        out.push_back(static_cast<double>(x));
      }
      return out;
    } else {
      throw Error("", std::string("the values are stored as ") +
                          (std::is_same_v<From, double> ? "float64" : std::is_same_v<From, float> ? "float32" : "int64") +
                          "; read them as " +
                          (std::is_same_v<From, double> ? "double" : std::is_same_v<From, float> ? "float or double"
                                                                                                 : "int64_t or double"));
    }
  }
};

namespace detail {

inline std::string words(const char* text) {
  if (text == nullptr) throw Error("", "a text is NULL");
  return text;
}
template <class T>
using if_text = std::enable_if_t<std::is_same_v<T, std::string>, int>;

}  // namespace detail

// Points, the cells that join them, and values on either.  A run or a row that has
// none, where the mesh varies as "mesh", takes the reason in its place, such as
// "failed", in the words of a missing result (gamut/2).
struct Mesh {
  Mesh() = default;
  Mesh(const char* reason) : missing(detail::words(reason)) {}
  // A template, so that two texts in braces, a name and a reason, do not make one std::string.
  template <class T, detail::if_text<T> = 0>
  Mesh(const T& reason) : missing(reason) {}

  std::vector<double> points;                  // n_points x dimensions, in C order
  int dimensions = 3;
  std::vector<uint8_t> celltypes;              // a VTK type per cell
  std::vector<int64_t> cell_offsets;           // where each cell starts, and last where the last one ends
  std::vector<int64_t> cell_connectivity;      // the points of the cells, as positions
  Named<Data> point_data, cell_data;           // a value per point or cell first
  std::vector<int64_t> point_ids, cell_ids;    // the producer's numbers; empty to count them
  // Of a mesh from a study.  units are those of the points: a study that declares
  // others refuses the mesh.
  std::string name, units;
  // The frame that its points are in, and which of its coordinates they have, as
  // {"x", "z"}.  A study that declares others refuses the mesh.  Empty where they are
  // not known.
  std::string frame;
  std::vector<std::string> coordinates;
  std::optional<int64_t> shape_id;
  std::string missing;                         // why there is no mesh, and then nothing else

  int64_t n_points() const { return dimensions > 0 ? static_cast<int64_t>(points.size()) / dimensions : 0; }
  int64_t n_cells() const { return static_cast<int64_t>(celltypes.size()); }
};

// What one name is, or the file itself.  What does not apply is empty or not there.
struct Info {
  // What it says of another: the statistic, or the derivative with respect to.
  struct Relation {
    std::string of, statistic, method, with_respect_to, axis;
    std::optional<double> q;
  };
  // One version of a file.
  struct Version {
    std::string file_id, version_id;
    std::optional<int64_t> revision;
  };

  std::string name, units;
  std::string at, mesh;                 // "row", "node" or "cell", and of which mesh; none for a constant
  std::string role;                     // of an input or a label, or "result"
  std::string dtype, run_group, long_name, description;
  std::optional<std::pair<double, double>> bounds;
  std::vector<std::string> axes, categories;
  std::optional<int64_t> length;        // of an axis, or the values per row of a gamut/1 array
  std::optional<Relation> relation;
  std::string vector, component;        // the vector it is a part of, and its direction
  std::vector<std::string> components;  // of a vector
  std::vector<std::string> directions;  // of a vector, those of its columns
  std::string frame;                    // whose directions they are, or that the points of a mesh are in
  std::vector<std::string> coordinates; // of a mesh in a frame, those that its points have
  // What it was made with: a word, such as "area", and the name of a constant,
  // quantity or vector.
  std::map<std::string, std::string> reference_values;
  // A frame.  origin and frame_axes, by "x", "y" and "z", are names of vectors, or
  // "same" for that of the parent, and are left out where they are not stated.
  std::string parent, origin, cylindrical_axis;
  std::map<std::string, std::string> frame_axes;
  // A mesh.  varies is empty where every row has the same, or "points" or "mesh".
  std::string varies, positions, group;
  std::optional<int64_t> dimensions, n_shapes, n_points, n_cells;
  bool has_reference = false;
  // Of an axis "coordinates", "labels" or "index"; of the file "study",
  // "prediction" or "model".
  std::string kind;
  std::string from_mesh, to_mesh;       // of a correspondence
  // The file.
  std::string format, title, source, writer, written_with, created, license, references, note;
  std::string portion_marking, generalisation_group, file_id, version_id;
  std::optional<int64_t> n_rows, revision, parent_revision;
  std::vector<std::string> ancestor_version_ids, added_version_ids, derived_from_version_ids;
  std::vector<int64_t> ancestor_row_counts;
  std::string computed_from_version_id;
  std::optional<Version> model, query;  // what a prediction was computed with and for
  // For a gamut/2 group, categories used by no row. Empty for other labels.
  std::vector<std::string> without_rows;
};

// The word for a reason code of OpenStudy::reasons: "" for 0, where the value is there.
inline const char* reason_word(int code) {
  static const char* const words[] = {"", "not observed", "failed", "withheld", "unspecified", "not applicable"};
  if (code < 0 || code > 5) throw Error("", std::to_string(code) + " is no reason");
  return words[code];
}

namespace detail {

inline uint8_t reason_code(const std::string& word) {
  std::string all;
  for (uint8_t code = GAMUT_EXCHANGE_PRESENT; code <= GAMUT_EXCHANGE_NOT_APPLICABLE; ++code) {
    if (word == reason_word(code)) return code;
    all += std::string(all.empty() ? "" : ", ") + "\"" + reason_word(code) + "\"";
  }
  throw Error("", "the reason \"" + word + "\" is none of " + all);
}

struct Tree {
  gamut_tree* t = nullptr;
  Tree() = default;
  Tree(Tree&& other) noexcept : t(std::exchange(other.t, nullptr)) {}
  Tree(const Tree&) = delete;
  Tree& operator=(const Tree&) = delete;
  ~Tree() { gamut_tree_free(t); }

  int kind(const char* key) const {
    int k = GAMUT_TREE_ABSENT;
    gamut_error e{};
    check(gamut_tree_kind(t, key, &k, &e), e);
    return k;
  }
  std::vector<std::string> list(const char* key) const {
    const int k = kind(key);
    if (k != GAMUT_TREE_STRING && k != GAMUT_TREE_STRINGS) return {};
    gamut_error e{};
    Strings s;
    check(gamut_tree_strings(t, key, &s.s, &e), e);
    return s.take();
  }
  std::string word(const char* key) const {
    return kind(key) == GAMUT_TREE_STRING ? list(key).at(0) : std::string();
  }
  std::map<std::string, std::string> words(const std::string& key) const {
    std::map<std::string, std::string> out;
    if (kind(key.c_str()) != GAMUT_TREE_DICT) return out;
    gamut_error e{};
    Strings s;
    check(gamut_tree_keys(t, key.c_str(), &s.s, &e), e);
    for (const std::string& each : s.take()) out[each] = word((key + "/" + each).c_str());
    return out;
  }
  std::pair<int64_t, double> scalar(const char* key) const {
    std::pair<int64_t, double> v{0, 0.0};
    gamut_error e{};
    check(gamut_tree_scalar(t, key, &v.first, &v.second, &e), e);
    return v;
  }
  std::optional<int64_t> whole(const char* key) const {
    if (kind(key) != GAMUT_TREE_INT) return std::nullopt;
    return scalar(key).first;
  }
  std::optional<double> real(const char* key) const {
    if (kind(key) != GAMUT_TREE_FLOAT) return std::nullopt;
    return scalar(key).second;
  }
};

template <class T>
const T* or_null(const std::vector<T>& v) { return v.empty() ? nullptr : v.data(); }

template <class T>
using if_whole = std::enable_if_t<std::is_integral_v<T> && !std::is_same_v<T, bool>, int>;
template <class T>
using if_bool = std::enable_if_t<std::is_same_v<T, bool>, int>;
template <class T>
int64_t whole(T v) {
  if constexpr (std::is_unsigned_v<T> && sizeof(T) >= sizeof(int64_t)) {
    if (v > static_cast<T>(INT64_MAX)) throw Error("", std::to_string(v) + " is above the largest int64");
  }
  return static_cast<int64_t>(v);
}

}  // namespace detail

// A study open to read, of either format, from open_study.
class OpenStudy {
 public:
  explicit OpenStudy(gamut_study* owned) : s_(owned, gamut_study_close) {}
  // These calls for a study that gamut/exchange.hpp or gamut.hpp has open, such as
  // the inputs of a request: OpenStudy(request.inputs().handle()).  Its owner keeps
  // it until this is destroyed, and closes it.
  explicit OpenStudy(const gamut_exchange* open) {
    view(nullptr, open);
  }
  explicit OpenStudy(const gamut_file* open) {
    view(open, nullptr);
  }
  OpenStudy(OpenStudy&& other) noexcept : s_(std::move(other.s_)) {}
  OpenStudy& operator=(OpenStudy&& other) noexcept {
    if (this != &other) s_ = std::move(other.s_);
    return *this;
  }
  OpenStudy(const OpenStudy&) = delete;
  OpenStudy& operator=(const OpenStudy&) = delete;

  // Later calls are refused.  One that another thread has begun is still answered.
  void close() noexcept {
    std::shared_ptr<gamut_study> last;
    const std::lock_guard<std::mutex> turn(turn_);
    last.swap(s_);
  }
  // For the calls of study.h; NULL once it is closed.
  gamut_study* handle() const {
    const std::lock_guard<std::mutex> turn(turn_);
    return s_.get();
  }

  std::string format() const { return gamut_study_format(need().get()); }
  int64_t n_rows() const {
    int64_t n = 0;
    call([&](gamut_error* e) { return gamut_study_row_ids(need().get(), nullptr, 0, &n, e); });
    return n;
  }
  std::vector<int64_t> row_ids() const {
    std::vector<int64_t> ids(static_cast<size_t>(n_rows()));
    int64_t n = 0;
    call([&](gamut_error* e) {
      return gamut_study_row_ids(need().get(), ids.data(), static_cast<int64_t>(ids.size()), &n, e);
    });
    return ids;
  }
  // kind: "inputs", "results", "other" (quantities whose producer said neither),
  // "labels" (including input labels), "constants", "meshes", "mesh_labels", "axes", "vectors" (quantities that
  // are the components of one), "correspondences" or "frames". In a gamut/2 model or prediction, the operations
  // identify inputs even when a field has no role or a label is categorical. The inputs of a gamut/1 model come in the order in
  // which it reads them, and of a file with several models in that of the first.
  std::vector<std::string> names(const std::string& kind) const {
    return strings([&](gamut_strings** out, gamut_error* e) {
      return gamut_study_names(need().get(), detail::text(kind), out, e);
    });
  }
  // What one name is, or without a name the file itself, its title among the rest.
  Info describe(const std::string& name = "") const {
    detail::Tree t;
    call([&](gamut_error* e) { return gamut_study_describe(need().get(), detail::text(name), &t.t, e); });
    Info d;
    for (const auto& [key, to] : std::initializer_list<std::pair<const char*, std::string*>>{
             {"name", &d.name}, {"units", &d.units}, {"at", &d.at}, {"mesh", &d.mesh}, {"role", &d.role},
             {"dtype", &d.dtype}, {"run_group", &d.run_group}, {"long_name", &d.long_name},
             {"description", &d.description}, {"vector", &d.vector}, {"component", &d.component}, {"varies", &d.varies},
             {"positions", &d.positions}, {"group", &d.group}, {"kind", &d.kind}, {"from_mesh", &d.from_mesh},
             {"to_mesh", &d.to_mesh}, {"format", &d.format}, {"title", &d.title}, {"source", &d.source},
             {"writer", &d.writer}, {"written_with", &d.written_with}, {"created", &d.created}, {"license", &d.license},
             {"references", &d.references}, {"note", &d.note}, {"portion_marking", &d.portion_marking},
             {"generalisation_group", &d.generalisation_group}, {"file_id", &d.file_id}, {"version_id", &d.version_id},
             {"computed_from_version_id", &d.computed_from_version_id}, {"frame", &d.frame}, {"parent", &d.parent},
             {"origin", &d.origin}, {"cylindrical_axis", &d.cylindrical_axis}})
      *to = t.word(key);
    for (const auto& [key, to] : std::initializer_list<std::pair<const char*, std::vector<std::string>*>>{
             {"axes", &d.axes}, {"categories", &d.categories}, {"without_rows", &d.without_rows},
             {"components", &d.components},
             {"directions", &d.directions}, {"coordinates", &d.coordinates},
             {"ancestor_version_ids", &d.ancestor_version_ids}, {"added_version_ids", &d.added_version_ids},
             {"derived_from_version_ids", &d.derived_from_version_ids}})
      *to = t.list(key);
    for (const auto& [key, to] : std::initializer_list<std::pair<const char*, std::optional<int64_t>*>>{
             {"length", &d.length}, {"dimensions", &d.dimensions}, {"n_shapes", &d.n_shapes}, {"n_points", &d.n_points},
             {"n_cells", &d.n_cells}, {"n_rows", &d.n_rows}, {"revision", &d.revision},
             {"parent_revision", &d.parent_revision}})
      *to = t.whole(key);
    d.reference_values = t.words("reference_values");
    if (t.kind("ancestor_row_counts") == GAMUT_TREE_NUMBERS) {
      auto& counts = d.ancestor_row_counts;
      counts.resize(d.ancestor_version_ids.size());
      call([&](gamut_error* e) {
        return gamut_tree_array(t.t, "ancestor_row_counts", counts.data(),
                                static_cast<int64_t>(counts.size() * sizeof(int64_t)), e);
      });
    }
    d.frame_axes = t.words("axes");
    d.has_reference = t.kind("has_reference") == GAMUT_TREE_BOOL && t.scalar("has_reference").first != 0;
    if (t.kind("bounds") == GAMUT_TREE_NUMBERS) {
      double both[2] = {0, 0};
      call([&](gamut_error* e) { return gamut_tree_array(t.t, "bounds", both, sizeof both, e); });
      d.bounds = {both[0], both[1]};
    }
    if (t.kind("relation") == GAMUT_TREE_DICT) {
      d.relation = Info::Relation{t.word("relation/of"), t.word("relation/statistic"), t.word("relation/method"),
                                  t.word("relation/with_respect_to"), t.word("relation/axis"), t.real("relation/q")};
    }
    const auto version = [&](const std::string& of) -> std::optional<Info::Version> {
      if (t.kind(of.c_str()) != GAMUT_TREE_DICT) return std::nullopt;
      return Info::Version{t.word((of + "/file_id").c_str()), t.word((of + "/version_id").c_str()),
                           t.whole((of + "/revision").c_str())};
    };
    d.model = version("model");
    d.query = version("query");
    return d;
  }
  // The free public notes: a text, a whole number or a number for each key.
  std::map<std::string, std::variant<std::string, int64_t, double>> notes() const {
    detail::Tree t;
    call([&](gamut_error* e) { return gamut_study_notes(need().get(), &t.t, e); });
    std::map<std::string, std::variant<std::string, int64_t, double>> out;
    for (const std::string& key : strings([&](gamut_strings** s, gamut_error* e) {
           return gamut_tree_keys(t.t, "", s, e);
         })) {
      const int kind = t.kind(key.c_str());
      if (kind == GAMUT_TREE_STRING) out[key] = t.word(key.c_str());
      else if (kind == GAMUT_TREE_FLOAT) out[key] = *t.real(key.c_str());
      else out[key] = t.scalar(key.c_str()).first;
    }
    return out;
  }
  // What it holds in a few lines, which << writes too.
  std::string summary() const {
    std::string out;
    for (const std::string& line : strings([&](gamut_strings** s, gamut_error* e) {
           return gamut_study_summary(need().get(), s, e);
         })) {
      out += (out.empty() ? "" : "\n") + line;
    }
    return out;
  }

  // The values of a quantity, label, axis or mesh label.  One per row, or per row
  // and node or cell of its mesh; then its own axes; and last, for a vector, one
  // per direction.  A label gives its categories, as T = std::string.  A missing
  // value is NaN, and reasons says why.  Where each row has a mesh of its own, read
  // one row at a time.
  template <class T = double>
  Array<T> values(const std::string& name, const At& at = {}) const {
    return data(name, at).template as<T>();
  }
  // The same in the type they are stored in.
  Data data(const std::string& name, const At& at = {}) const {
    const Asked a(*this, name, at);
    const auto [dtype, whole] = a.shape();
    if (dtype == GAMUT_TEXT) {
      return {a.dropped(whole), strings([&](gamut_strings** out, gamut_error* e) {
                return gamut_study_texts(need().get(), a.name, a.rows(), a.n_rows, a.where, a.sites(), a.n_sites, out, e);
              })};
    }
    if (dtype == GAMUT_FLOAT32) return a.read<float>(dtype, whole);
    if (dtype == GAMUT_INT64) return a.read<int64_t>(dtype, whole);
    return a.read<double>(dtype, whole);
  }
  // Why values are missing: a GAMUT_EXCHANGE_* reason code for each, 0 where it is
  // there; reason_word has the words.  gamut/1 keeps no reason.  For a changing
  // mesh, give its name for one reason per row.  For positions stored as fields,
  // give the position vector's name for one reason per coordinate.
  Array<uint8_t> reasons(const std::string& name, const At& at = {}) const {
    const Asked a(*this, name, at);
    const std::vector<int64_t> whole = a.shape().second;
    Array<uint8_t> out{a.dropped(whole), std::vector<uint8_t>(a.size(whole))};
    call([&](gamut_error* e) {
      return gamut_study_values(need().get(), a.name, a.rows(), a.n_rows, a.where, a.sites(), a.n_sites, 0, nullptr,
                                out.values.data(), static_cast<int64_t>(out.values.size()), e);
    });
    return out;
  }

  // The mesh of a row, as mesh("wing", row(1)), with the values on it.  One that is
  // the same in every row needs no row, and then has no values.  The name can be
  // "" where the study has one mesh.
  Mesh mesh(const std::string& name = "", const At& at = {}) const {
    if (at.sites_) throw Error("", "a mesh is read whole; leave its nodes and cells out");
    if (!!at.rows_ + !!at.row_ids_ + !!at.shape_id_ + at.reference_ > 1)
      throw Error("", "say which mesh by one of row, row_id, shape_id and reference");
    int which = at.reference_ ? GAMUT_MESH_REFERENCE : GAMUT_MESH_OF_ALL;
    int64_t of = 0;
    if (at.rows_ || at.row_ids_) {
      const At::Chosen& c = at.rows_ ? *at.rows_ : *at.row_ids_;
      if (!c.single) throw Error("", "a mesh is that of one row; give row or row_id");
      which = GAMUT_MESH_OF_ROW;
      of = at.rows_ ? c.at.front() : find_rows(c.at).front();
    } else if (at.shape_id_) {
      which = GAMUT_MESH_OF_SHAPE;
      of = *at.shape_id_;
    }
    const char* given = detail::text(name);
    Mesh m;
    int64_t n = 0, n_cells = 0, corners = 0, shape = 0;
    int has_shape = 0;
    call([&](gamut_error* e) {
      return gamut_study_mesh_size(need().get(), given, which, of, &n, &m.dimensions, &n_cells, &corners, &has_shape,
                                   &shape, e);
    });
    m.points.resize(static_cast<size_t>(n * m.dimensions));
    m.point_ids.resize(static_cast<size_t>(n));
    m.celltypes.resize(static_cast<size_t>(n_cells));
    m.cell_ids.resize(static_cast<size_t>(n_cells));
    m.cell_offsets.resize(static_cast<size_t>(n_cells) + 1);
    m.cell_connectivity.resize(static_cast<size_t>(corners));
    call([&](gamut_error* e) {
      return gamut_study_mesh(need().get(), given, which, of, n, m.dimensions, n_cells, corners, m.points.data(),
                              m.point_ids.data(), m.celltypes.data(), m.cell_offsets.data(),
                              m.cell_connectivity.data(), m.cell_ids.data(), e);
    });
    m.name = name.empty() ? names("meshes").at(0) : name;
    const Info d = describe(m.name);
    m.units = d.units;
    m.frame = d.frame;
    m.coordinates = d.coordinates;
    if (has_shape != 0) m.shape_id = shape;
    if (which != GAMUT_MESH_OF_ROW || !at.data_) return m;
    for (const char* where : {"node", "cell"}) {
      for (const std::string& field : strings([&](gamut_strings** out, gamut_error* e) {
             return gamut_study_mesh_data(need().get(), m.name.c_str(), where, out, e);
           })) {
        Data& on = (where[0] == 'n' ? m.point_data : m.cell_data)[field] = data(field, gamut::row(of));
        const Info f = describe(field);
        on.directions = f.directions;
        if (on.directions.empty() && !f.component.empty()) on.directions = {f.component};
        if (!on.directions.empty()) on.frame = f.frame;
      }
    }
    return m;
  }

  // The positions of the rows with these IDs.
  std::vector<int64_t> find_rows(const std::vector<int64_t>& ids) const {
    std::vector<int64_t> out(ids.size());
    call([&](gamut_error* e) {
      return gamut_study_find_rows(need().get(), ids.data(), static_cast<int64_t>(ids.size()), out.data(), e);
    });
    return out;
  }

 private:
  // Shared with the calls underway, so that the last of them frees what another
  // thread closes.
  std::shared_ptr<gamut_study> s_;
  mutable std::mutex turn_;

  std::shared_ptr<gamut_study> need() const {
    const std::lock_guard<std::mutex> turn(turn_);
    if (!s_) throw Error("", "the study is closed");
    return s_;
  }
  void view(const gamut_file* one, const gamut_exchange* two) {
    gamut_study* s = nullptr;
    call([&](gamut_error* e) { return gamut_study_of(one, two, "the study", &s, e); });
    s_ = {s, gamut_study_close};
  }
  template <class F>
  static void call(F f) {
    gamut_error e{};
    detail::check(f(&e), e);
  }
  template <class F>
  static std::vector<std::string> strings(F f) {
    detail::Strings s;
    call([&](gamut_error* e) { return f(&s.s, e); });
    return s.take();
  }

  // A part of one name, as the C calls take it.
  struct Asked {
    const OpenStudy& s;
    const char* name;
    const char* where;
    const At& at;
    std::vector<int64_t> found;
    int64_t n_rows = 0, n_sites = 0;

    Asked(const OpenStudy& study, const std::string& called, const At& part)
        : s(study), name(detail::text(called)), where(part.sites_ ? part.where_.c_str() : nullptr), at(part) {
      if (at.rows_ && at.row_ids_) throw Error("", "give rows, which are positions, or row_ids, not both");
      if (at.shape_id_ || at.reference_) throw Error("", "a shape is asked for with mesh, not with values");
      if (at.row_ids_) found = s.find_rows(at.row_ids_->at);
      if (at.rows_) n_rows = static_cast<int64_t>(at.rows_->at.size());
      if (at.row_ids_) n_rows = static_cast<int64_t>(found.size());
      if (at.sites_) n_sites = static_cast<int64_t>(at.sites_->at.size());
    }
    // NULL is every row or site, so none of them needs a pointer too.
    static const int64_t* chosen(const std::vector<int64_t>& v) {
      static const int64_t none = 0;
      return v.empty() ? &none : v.data();
    }
    const int64_t* rows() const { return at.rows_ ? chosen(at.rows_->at) : at.row_ids_ ? chosen(found) : nullptr; }
    const int64_t* sites() const { return at.sites_ ? chosen(at.sites_->at) : nullptr; }
    std::pair<int, std::vector<int64_t>> shape() const {
      int dtype = 0, rank = 0;
      std::vector<int64_t> out(16);
      call([&](gamut_error* e) {
        return gamut_study_shape(s.need().get(), name, rows(), n_rows, where, sites(), n_sites, &dtype, &rank, out.data(),
                                 static_cast<int>(out.size()), e);
      });
      out.resize(static_cast<size_t>(rank));
      return {dtype, out};
    }
    static size_t size(const std::vector<int64_t>& shape) {
      size_t n = 1;
      for (const int64_t d : shape) n *= static_cast<size_t>(d);
      return n;
    }
    // Without the dimensions of a single row, node or cell.
    std::vector<int64_t> dropped(std::vector<int64_t> shape) const {
      const bool one_row = (at.rows_ && at.rows_->single) || (at.row_ids_ && at.row_ids_->single);
      const bool one_site = at.sites_ && at.sites_->single;
      if (!one_row && !one_site) return shape;
      const std::vector<std::string> labels = s.names("mesh_labels");   // whose values have no rows
      const bool has_rows = std::find(labels.begin(), labels.end(), name) == labels.end();
      if (one_site) shape.erase(shape.begin() + (has_rows ? 1 : 0));
      if (one_row && has_rows) shape.erase(shape.begin());
      return shape;
    }
    template <class T>
    Data read(int dtype, const std::vector<int64_t>& whole) const {
      std::vector<T> out(size(whole));
      call([&](gamut_error* e) {
        return gamut_study_values(s.need().get(), name, rows(), n_rows, where, sites(), n_sites, dtype, out.data(), nullptr,
                                  static_cast<int64_t>(out.size()), e);
      });
      return {dropped(whole), std::move(out)};
    }
  };
};

inline std::ostream& operator<<(std::ostream& out, const OpenStudy& study) { return out << study.summary(); }

// Opens a study of either format.  Of options, a gamut/2 file takes check and
// memory, and a gamut/1 file none.  A model is not a study: gamut.h and
// gamut/exchange.hpp read those.
inline OpenStudy open_study(const std::string& path, const exchange::Options& options = {}) {
  const exchange::detail::Given given(options);
  gamut_study* s = nullptr;
  gamut_error e{};
  detail::check(gamut_study_open(detail::text(path), given.get(), &s, &e), e);
  return OpenStudy(s);
}

// --- Writing ----------------------------------------------------------------------------

// The value of a word in a declaration: a text, a number, a list of either, or a
// dictionary of such, as {{"area", "sref"}, {"dynamic_pressure", "q"}}.
class Entry {
 public:
  Entry() : v_(std::vector<std::string>()) {}      // {}, a list without texts
  Entry(const char* v) : v_(detail::words(v)) {}
  template <class T, detail::if_text<T> = 0>       // so that two texts in braces do not make one std::string
  Entry(const T& v) : v_(v) {}
  Entry(double v) : v_(v) {}
  Entry(float v) : v_(v) {}
  template <class T, detail::if_whole<T> = 0>
  Entry(T v) : v_(detail::whole(v)) {}
  template <class T, detail::if_bool<T> = 0>       // and no pointer, which C++ would take as true
  Entry(T v) : v_(v) {}
  Entry(std::vector<std::string> v) : v_(std::move(v)) {}
  Entry(std::initializer_list<const char*> v) {
    std::vector<std::string> texts;
    for (const char* each : v) texts.push_back(detail::words(each));
    v_ = std::move(texts);
  }
  Entry(std::vector<double> v) : v_(std::move(v)) {}
  // A direction or a position, as {0.0, 0.0, 1.0}.  C++ takes a whole 0 for a text
  // that is NULL, so give at least one of three zeros its point.
  Entry(double x, double y, double z) : v_(std::vector<double>{x, y, z}) {}
  // Three numbers with their units, as {{6.0, 0.0, 0.5}, "m"} for the origin of a frame.
  Entry(Entry value, const char* units) : Entry(Named<Entry>{{"value", std::move(value)}, {"units", units}}) {
    if (std::get_if<std::vector<double>>(&dictionary().at("value").v_) == nullptr) {
      throw Error("", "a pair in braces is numbers with their units, as {{6.0, 0.0, 0.5}, \"m\"}; a dictionary has braces for each entry, as "
                      "{{\"area\", \"sref\"}} in braces of its own");
    }
  }
  template <class T, detail::if_text<T> = 0>
  Entry(Entry value, const T& units) : Entry(std::move(value), detail::text(units)) {}
  Entry(std::initializer_list<std::pair<const std::string, Entry>> v) : Entry(Named<Entry>(v)) {}
  Entry(Named<Entry> v) : v_(std::make_shared<const Named<Entry>>(std::move(v))) {}
  bool is(const char* text) const {
    const auto* s = std::get_if<std::string>(&v_);
    return s != nullptr && *s == text;
  }

 private:
  friend class NewStudy;
  const Named<Entry>& dictionary() const { return *std::get<std::shared_ptr<const Named<Entry>>>(v_); }
  // The dictionary is behind a pointer, since an Entry is not complete here.
  std::variant<std::string, double, float, int64_t, bool, std::vector<std::string>, std::vector<double>,
               std::shared_ptr<const Named<Entry>>> v_;
};

// A declaration: its words and their values, as {{"units", "Pa"}, {"at", "cell"}},
// or the units alone where nothing else is said.  study.h has the words of each kind, which are those of the
// Python package.
class Entries : public Named<Entry> {
 public:
  using Named<Entry>::Named;
  Entries() = default;
  Entries(const char* units) { emplace("units", units); }
  Entries(const std::string& units) { emplace("units", units); }
};

// The same of a frame, where a text alone is its description.
class FrameEntries : public Named<Entry> {
 public:
  using Named<Entry>::Named;
  FrameEntries() = default;
  FrameEntries(const char* description) { emplace("description", description); }
  template <class T, detail::if_text<T> = 0>
  FrameEntries(const T& description) { emplace("description", description); }
};

// What a run has under one name: a number, an array, or the category of a label.  A
// result that the run does not have is NaN, or in gamut/2 the reason, such as "failed".
class RunValue {
 public:
  RunValue(double v) : data_(std::vector<int64_t>{}, std::vector<double>{v}) {}
  RunValue(float v) : data_(std::vector<int64_t>{}, std::vector<float>{v}) {}
  template <class T, detail::if_whole<T> = 0>
  RunValue(T v) : data_(std::vector<int64_t>{}, std::vector<int64_t>{detail::whole(v)}) {}
  template <class T, detail::if_bool<T> = 0>
  RunValue(T v) : RunValue(std::string(v ? "true" : "false")) {}
  RunValue(const char* text) : RunValue(detail::words(text)) {}
  RunValue(std::string text) : data_(std::vector<int64_t>{}, std::vector<std::string>{std::move(text)}) {}
  template <class T>
  RunValue(std::vector<T> v) : data_(std::move(v)) {}
  template <class T>
  RunValue(Array<T> v) : data_(std::move(v)) {}
  RunValue(Data v) : data_(std::move(v)) {}

 private:
  friend class NewStudy;
  Data data_;
};

using Run = Named<RunValue>;

// Why values of a result are missing (gamut/2): one word for all that are NaN, such as
// "failed"; or in the shape of the values a word for each, "" where there is one, or a
// GAMUT_EXCHANGE_* code, as OpenStudy::reasons gives them.
class Reasons {
 public:
  Reasons() = default;
  Reasons(const char* word) : word_(detail::words(word)) {}
  Reasons(std::string word) : word_(std::move(word)) {}
  Reasons(std::initializer_list<const char*> words) {
    codes_.shape = {static_cast<int64_t>(words.size())};
    for (const char* word : words) codes_.values.push_back(detail::reason_code(detail::words(word)));
  }
  Reasons(const std::vector<std::string>& words) : Reasons(Array<std::string>{{static_cast<int64_t>(words.size())}, words}) {}
  Reasons(const Array<std::string>& words) {
    codes_.shape = words.shape;
    for (const std::string& word : words.values) codes_.values.push_back(detail::reason_code(word));
  }
  Reasons(std::initializer_list<uint8_t> codes) : Reasons(std::vector<uint8_t>(codes)) {}
  Reasons(std::vector<uint8_t> codes) : codes_{{static_cast<int64_t>(codes.size())}, std::move(codes)} {}
  Reasons(Array<uint8_t> codes) : codes_(std::move(codes)) {}

 private:
  friend class NewStudy;
  std::optional<std::string> word_;
  Array<uint8_t> codes_;
  const char* word() const { return word_ ? detail::text(*word_) : nullptr; }
};

// How the numbers of a run and its shapes are given (gamut/2).
struct RunIds {
  std::optional<int64_t> row_id;
  // The shape a mesh of the run has, by mesh name, or by "" where it has one; runs
  // that share a shape store it once.  Leave it out where a group says which it is.
  Named<int64_t> shape_ids;
};

// The shapes of a mesh that varies, for add_mesh.
struct Shapes {
  std::vector<int64_t> shape_ids;      // empty to count them
  std::vector<int64_t> shape_of_row;   // the position of each row's shape; empty where row k has shape k
};

// How many points and cells each shape has, and how many entries all their
// connectivity: needed first where the shapes of varies "mesh" are given one by one.
struct Counts {
  std::vector<int64_t> n_points, n_cells;
  int64_t n_corners = 0;
};

// A new study: declared, then given its runs one at a time, or its rows and then
// its columns. Destroying a writer before close finishes the runs accepted so
// far. A study written by column needs an explicit close.
class NewStudy {
 public:
  explicit NewStudy(const std::string& path, const std::string& format = gamut_writer_default_format())
      : path_(path) {
    call([&](gamut_error* e) { return gamut_writer_new(detail::text(path), detail::text(format), &w_, e); });
  }
  // Adds columns to a study that is being built with gamut/exchange.hpp, whose rows
  // are set: the layout of a model, or results that arrive later.  Its owner
  // finishes it, and keeps it until this is destroyed.
  explicit NewStudy(gamut_exchange* building) : path_("the study") {
    call([&](gamut_error* e) { return gamut_writer_of(building, &w_, e); });
  }
  NewStudy(NewStudy&& other) noexcept { take(other); }
  NewStudy& operator=(NewStudy&& other) noexcept {
    if (this != &other) {
      give_up();
      take(other);
    }
    return *this;
  }
  NewStudy(const NewStudy&) = delete;
  NewStudy& operator=(const NewStudy&) = delete;
  ~NewStudy() { give_up(); }

  // For the calls of study.h; NULL once it is closed.
  gamut_writer* handle() const { return w_; }

  // --- declarations ------------------------------------------------------------

  // A text about the file, or how to store it: "source", "title", "compression"
  // and the others of gamut_writer_set.
  void set(const std::string& key, const std::string& value) {
    const Turn turn(turn_);
    call([&](gamut_error* e) { return gamut_writer_set(need(), detail::text(key), detail::text(value), e); });
  }
  // A free public note: a text, a whole number or a number.
  void note(const std::string& key, const Entry& value) {
    const Turn turn(turn_);
    const detail::Tree t = tree({{key, value}});
    call([&](gamut_error* e) { return gamut_writer_note(need(), t.t, e); });
  }
  // An input says its role: "design", "condition" or "time".
  void input(const std::string& name, const Entries& entries) { declare("input", name, entries); }
  void result(const std::string& name, const Entries& entries) { declare("result", name, entries); }
  // Every row has the same mesh, unless varies says what differs: "points", which move
  // on the same cells, or "mesh".  With group, a label of the role "group", the runs of
  // one of its categories have one shape: each brings it, and it is stored once.
  void mesh(const std::string& name, const Entries& entries) { declare("mesh", name, entries); }
  void label(const std::string& name, const Entries& entries = {}) { declare("label", name, entries); }
  void mesh_label(const std::string& name, const Entries& entries) { declare("mesh_label", name, entries); }
  void axis(const std::string& name, const Entries& entries) { declare("axis", name, entries); }
  // A right-handed coordinate frame (gamut/2), which quantities and meshes name with
  // "frame".  Its description alone, or its words:
  // {{"parent", "body"}, {"origin", "same"}, {"axes", {{"x", "drag_direction"}, {"z", "lift_direction"}}}}.
  // The origin and each axis is the name of a vector, "same" for that of the parent, or
  // three numbers, which for an origin have units: {{6.0, 0.0, 0.5}, "m"}.
  void frame(const std::string& name, const FrameEntries& entries = {}) { declare("frame", name, entries); }
  // One number for the whole study, or a number for each direction of a "vector", of
  // which entries say the units, or more.  A float is stored as float32 unless they give
  // a dtype.
  void constant(const std::string& name, const Entry& value, Entries entries) {
    if (!entries.emplace("value", value).second) throw Error("", name + ": its value is given twice");
    if (std::holds_alternative<float>(value.v_)) entries.emplace("dtype", "float32");
    declare("constant", name, entries);
  }
  // Ends the declarations and checks them together, so that a wrong one is refused
  // before the first simulation and not after it.  Otherwise the first run does so.
  void start() {
    const Turn turn(turn_);
    call([&](gamut_error* e) { return gamut_writer_start(need(), e); });
  }

  // --- runs --------------------------------------------------------------------

  // One run: every input, result and label by name.  A declared result that is an
  // array on the mesh is taken from there; others are left out, and remarks()
  // names them.  A mesh that is the same in every run is needed once.  Where every
  // run has a mesh of its own in gamut/2, a run without one says why in its place, as
  // add_run(values, "failed"), and leaves out the results on it.  Returns the ID of
  // its row.  A run that is refused leaves nothing behind.
  //
  // A field can miss some of its values, which are then NaN.  In gamut/2 reasons says
  // why, by the name of the result, as add_run(values, mesh, {}, {{"cp", "failed"}}).
  // A NaN without a reason is stored as "unspecified", and close says how many there
  // are of each result, on stderr or to the function of set_marking_notice.
  int64_t add_run(const Run& values, const RunIds& ids = {}, const Named<Reasons>& reasons = {}) {
    return add(values, {}, ids, reasons);
  }
  int64_t add_run(const Run& values, const Mesh& mesh, const RunIds& ids = {}, const Named<Reasons>& reasons = {}) {
    return add(values, {{std::string(), &mesh}}, ids, reasons);
  }
  int64_t add_run(const Run& values, const Named<Mesh>& meshes, const RunIds& ids = {},
                  const Named<Reasons>& reasons = {}) {
    std::vector<std::pair<std::string, const Mesh*>> given;
    for (const auto& [name, m] : meshes) given.emplace_back(name, &m);
    return add(values, given, ids, reasons);
  }
  // What the calls so far remarked on, which is on stderr too.
  std::vector<std::string> remarks() const {
    const Turn turn(turn_);
    return remarks_;
  }

  // The IDs already present, including runs recovered from a stopped program.
  std::vector<int64_t> row_ids() const {
    const Turn turn(turn_);
    int64_t n = 0;
    call([&](gamut_error* e) { return gamut_writer_row_ids(need(), nullptr, 0, &n, e); });
    std::vector<int64_t> ids(static_cast<size_t>(n));
    call([&](gamut_error* e) { return gamut_writer_row_ids(need(), ids.data(), n, nullptr, e); });
    return ids;
  }

  // --- a column at a time (gamut/2) ----------------------------------------------

  // The rows, by how many or by their IDs.  Inputs, results and meshes are then
  // not declared, but added with their values.
  void n_rows(int64_t n) { rows(nullptr, n); }
  void row_ids(const std::vector<int64_t>& ids) {
    static const int64_t none = 0;                     // NULL would count the rows
    rows(ids.empty() ? &none : ids.data(), static_cast<int64_t>(ids.size()));
  }
  // A frame, after its parent and before what names it.  The vectors that hold its
  // origin and its axes can follow, and are needed when the study is closed.
  void add_frame(const std::string& name, const FrameEntries& entries = {}) { frame(name, entries); }
  // The one mesh of every row.
  void add_mesh(const std::string& name, const Mesh& mesh, const Entries& entries) {
    add_shapes(name, 1, [&](int64_t) -> const Mesh& { return mesh; }, entries, {}, {});
  }
  // One that varies from row to row, by its shapes.  Where it varies as "mesh", the
  // reason in place of a shape, such as "failed", says why there is none.
  void add_mesh(const std::string& name, const std::vector<Mesh>& shapes, const Entries& entries,
                const Shapes& which = {}) {
    Counts counts;
    const auto varies = entries.find("varies");
    const bool own = varies != entries.end() && varies->second.is("mesh");
    for (size_t k = 0; own && k < shapes.size(); ++k) {
      counts.n_points.push_back(shapes[k].n_points());
      counts.n_cells.push_back(shapes[k].n_cells());
      counts.n_corners += static_cast<int64_t>(shapes[k].cell_connectivity.size());
    }
    add_shapes(name, static_cast<int64_t>(shapes.size()),
               [&](int64_t k) -> const Mesh& { return shapes[static_cast<size_t>(k)]; }, entries, which, counts);
  }
  // The same with n shapes, each made by next(k) when it is written, for one larger
  // than memory.  counts has 0 points and 0 cells for a shape that is not there.
  void add_mesh(const std::string& name, int64_t n, const std::function<Mesh(int64_t)>& next, const Entries& entries,
                const Shapes& which = {}, const Counts& counts = {}) {
    Mesh held;
    add_shapes(name, n, [&](int64_t k) -> const Mesh& { return held = next(k); }, entries, which, counts);
  }

  // A quantity for all rows: a value per row, or per row and node or cell; then its
  // axes; and for a vector one per direction.  entries are as for a result, with
  // "role" "result" or that of an input.  A missing value is NaN, and reasons says why.
  // One without a reason is stored as "unspecified", and a notice says how many there
  // are, as close does of runs.
  template <class T>
  void add_quantity(const std::string& name, const Entries& entries, const Array<T>& values,
                    const Reasons& reasons = {}) {
    column(name, entries, detail::dtype<T>(), reasons.word(), [&] { part(name, values, reasons.codes_); });
  }
  template <class T>
  void add_quantity(const std::string& name, const Entries& entries, const std::vector<T>& values,
                    const Reasons& reasons = {}) {
    add_quantity(name, entries, Array<T>{{static_cast<int64_t>(values.size())}, values}, reasons);
  }
  // One larger than memory: next fills a part, some whole rows or one row, with a
  // GAMUT_EXCHANGE_* code for each value or none, and returns whether there was one.
  // reason is why the values that are NaN are missing in the parts without codes.
  template <class T>
  void add_quantity(const std::string& name, const Entries& entries,
                    const std::function<bool(Array<T>&, std::vector<uint8_t>&)>& next, const char* reason = nullptr) {
    column(name, entries, detail::dtype<T>(), reason, [&] {
      for (;;) {
        Array<T> values;
        std::vector<uint8_t> reasons;
        if (!next(values, reasons)) return;
        part(name, values, {{static_cast<int64_t>(reasons.size())}, std::move(reasons)});
      }
    });
  }
  // A category for each row; or with "mesh" and "at" in entries, for each node or
  // cell, where whole numbers do without categories.
  void add_label(const std::string& name, const std::vector<std::string>& texts, const Entries& entries = {}) {
    const Turn turn(turn_);
    const detail::Tree t = tree(entries);
    const std::vector<const char*> p = detail::pointers(texts);
    call([&](gamut_error* e) {
      return gamut_writer_label(need(), detail::text(name), t.t, p.data(), nullptr, static_cast<int64_t>(p.size()), e);
    });
  }
  void add_label(const std::string& name, const std::vector<int64_t>& numbers, const Entries& entries) {
    const Turn turn(turn_);
    const detail::Tree t = tree(entries);
    call([&](gamut_error* e) {
      return gamut_writer_label(need(), detail::text(name), t.t, nullptr, numbers.data(),
                                static_cast<int64_t>(numbers.size()), e);
    });
  }

  // Another path for a gamut/2 study that is not finished, as when its own was taken
  // meanwhile.
  void move_to(const std::string& path) {
    const Turn turn(turn_);
    call([&](gamut_error* e) { return gamut_writer_move(need(), detail::text(path), e); });
    path_ = path;
  }
  // Finishes the file. If an open reader blocks replacement, close the reader
  // and retry. If an append ends with a separate copy, the error names it
  // and the session is over.
  void close() {
    const Turn turn(turn_);
    if (w_ == nullptr) return;
    told_ = true;                                      // a refusal says why there is no file
    remember(call([&](gamut_error* e) { return gamut_writer_finish(w_, e); }));
    gamut_writer_free(std::exchange(w_, nullptr));
  }

 private:
  // Threads take turns, one call at a time, so that no run gets values of another.
  // What fills a part is called in a turn, and can call this study itself.
  using Turn = std::lock_guard<std::recursive_mutex>;

  gamut_writer* w_ = nullptr;
  std::string path_;
  bool columns_ = false;           // whether it was given the rows for writing by column
  bool told_ = false;
  std::vector<std::string> remarks_;
  mutable std::recursive_mutex turn_;

  friend NewStudy add_to_study(const std::string& path);
  struct Existing {};
  NewStudy(Existing, const std::string& path) : path_(path) {
    call([&](gamut_error* e) { return gamut_writer_add_to(nullptr, detail::text(path), &w_, e); });
  }

  void take(NewStudy& other) noexcept {
    w_ = std::exchange(other.w_, nullptr);
    path_ = std::move(other.path_);
    columns_ = other.columns_;
    told_ = other.told_;
    remarks_ = std::move(other.remarks_);
  }
  void give_up() noexcept {
    if (w_ == nullptr) return;
    gamut_error e{};
    if (gamut_writer_stop(w_, 1, &e) != 0) {
      std::fprintf(stderr, "gamut: %s: %s\n", path_.c_str(), e.message);
    } else if (columns_ && !told_) {
      std::fprintf(stderr, "gamut: %s was not written: its study was never closed. close() writes the file\n",
                   path_.c_str());
    }
    gamut_writer_free(std::exchange(w_, nullptr));
  }
  gamut_writer* need() const {
    if (w_ == nullptr) throw Error("", "the study is closed");
    return w_;
  }
  // What the call remarked on.
  template <class F>
  static std::string call(F f) {
    gamut_error e{};
    detail::check(f(&e), e);
    return e.message;
  }
  // On stderr too, as the marking notice is, so that nobody has to ask.
  void remember(const std::string& remark) {
    if (remark.empty()) return;
    std::fprintf(stderr, "gamut: %s\n", remark.c_str());
    remarks_.push_back(remark);
  }

  static detail::Tree tree(const Named<Entry>& entries) {
    detail::Tree t;
    call([&](gamut_error* e) { return gamut_tree_new(&t.t, e); });
    fill(t, "", entries);
    return t;
  }
  // Those of a dictionary have its name and a "/" before their own, so a "/" in a word
  // would name another dictionary.
  static void fill(const detail::Tree& t, const std::string& of, const Named<Entry>& entries) {
    for (const auto& [name, entry] : entries) {
      if (!of.empty() && name.find('/') != std::string::npos)
        throw Error("", "\"" + name + "\" in " + of.substr(0, of.size() - 1) + " has a \"/\", which a word there cannot have");
      const std::string path = of + name;
      const char* key = detail::text(path);
      if (const auto* d = std::get_if<std::shared_ptr<const Named<Entry>>>(&entry.v_)) {
        call([&](gamut_error* e) { return gamut_tree_set_dict(t.t, key, e); });
        fill(t, path + "/", **d);
        continue;
      }
      call([&, &v = entry.v_](gamut_error* e) {
        if (const auto* s = std::get_if<std::string>(&v)) return gamut_tree_set_string(t.t, key, detail::text(*s), e);
        if (const auto* d = std::get_if<double>(&v)) return gamut_tree_set_float(t.t, key, *d, e);
        if (const auto* i = std::get_if<int64_t>(&v)) return gamut_tree_set_int(t.t, key, *i, e);
        if (const auto* b = std::get_if<bool>(&v)) return gamut_tree_set_bool(t.t, key, *b ? 1 : 0, e);
        if (const auto* l = std::get_if<std::vector<std::string>>(&v)) {
          const std::vector<const char*> p = detail::pointers(*l);
          return gamut_tree_set_strings(t.t, key, p.data(), static_cast<int64_t>(p.size()), e);
        }
        if (const auto* f = std::get_if<float>(&v)) return gamut_tree_set_float(t.t, key, *f, e);
        const auto& n = std::get<std::vector<double>>(v);
        const auto size = static_cast<int64_t>(n.size());
        return gamut_tree_set_array(t.t, key, GAMUT_FLOAT64, n.data(), size, 1, &size, e);
      });
    }
  }
  void declare(const char* kind, const std::string& name, const Named<Entry>& entries) {
    const Turn turn(turn_);
    const detail::Tree t = tree(entries);
    call([&](gamut_error* e) { return gamut_writer_declare(need(), kind, detail::text(name), t.t, e); });
  }

  void rows(const int64_t* ids, int64_t n) {
    const Turn turn(turn_);
    call([&](gamut_error* e) { return gamut_writer_rows(need(), ids, n, e); });
    columns_ = true;
  }
  int64_t add(const Run& values, const std::vector<std::pair<std::string, const Mesh*>>& meshes, const RunIds& ids,
              const Named<Reasons>& reasons) {
    const Turn turn(turn_);
    call([&](gamut_error* e) { return gamut_writer_run(need(), e); });
    try {
      return add_begun(values, meshes, ids, reasons);
    } catch (...) {
      gamut_writer_drop(w_, nullptr);
      throw;
    }
  }
  int64_t add_begun(const Run& values, const std::vector<std::pair<std::string, const Mesh*>>& meshes, const RunIds& ids,
                    const Named<Reasons>& reasons) {
    for (const auto& [name, value] : values) {
      const char* n = detail::text(name);
      if (value.data_.is_text()) {
        const auto& texts = std::get<3>(value.data_.values);
        if (texts.size() != 1) throw Error("", name + ": a run has one category of a label");
        call([&](gamut_error* e) { return gamut_writer_text(w_, n, detail::text(texts.front()), e); });
        continue;
      }
      numbers(name, value.data_, [&](int dtype, int rank, const int64_t* shape, const void* v, gamut_error* e) {
        return gamut_writer_value(w_, n, dtype, rank, shape, v, e);
      });
    }
    for (const auto& [name, why] : reasons) {
      const char* n = detail::text(name);
      call([&, &r = why](gamut_error* e) {
        if (r.word_) return gamut_writer_reason(w_, n, r.word(), e);
        need_shape(n, r.codes_.shape, r.codes_.values.size());
        return gamut_writer_reasons(w_, n, static_cast<int>(r.codes_.shape.size()), r.codes_.shape.data(),
                                    r.codes_.values.data(), e);
      });
    }
    for (const auto& [name, m] : meshes) {
      const auto id = ids.shape_ids.find(name);
      if (missing(name, *m)) {
        call([&, &called = name, &why = m->missing](gamut_error* e) {
          return gamut_writer_no_mesh(w_, detail::text(called), detail::text(why), id != ids.shape_ids.end() ? 1 : 0,
                                      id != ids.shape_ids.end() ? id->second : 0, e);
        });
        continue;
      }
      const std::vector<int64_t> offsets = checked(name, *m);
      came_with(name, *m);
      call([&, &called = name, &g = *m](gamut_error* e) {
        return gamut_writer_mesh(w_, detail::text(called), detail::text(g.units), g.n_points(), g.dimensions,
                                 GAMUT_FLOAT64, g.points.data(), detail::or_null(g.point_ids), g.n_cells(),
                                 detail::or_null(g.celltypes), offsets.data(),
                                 static_cast<int64_t>(g.cell_connectivity.size()),
                                 detail::or_null(g.cell_connectivity), detail::or_null(g.cell_ids),
                                 id != ids.shape_ids.end() ? 1 : 0, id != ids.shape_ids.end() ? id->second : 0, e);
      });
      on(name, "node", m->point_data);
      on(name, "cell", m->cell_data);
    }
    for (const auto& [name, id] : ids.shape_ids) {
      if (std::none_of(meshes.begin(), meshes.end(), [&, &n = name](const auto& m) { return m.first == n; }))
        throw Error("", "shape_ids names \"" + name + "\", which is not among the meshes of the run");
    }
    int64_t got = 0;
    const std::string remark = call([&](gamut_error* e) {
      return gamut_writer_add(w_, ids.row_id ? 1 : 0, ids.row_id.value_or(0), &got, e);
    });
    remember(remark);
    return got;
  }
  // The core compares the frame that a mesh or the values on it come with, if any, with
  // the declared one.
  void came_with(const std::string& mesh, const Mesh& m) {
    if (!m.frame.empty()) came_with(mesh, nullptr, nullptr, m.frame, m.coordinates);
  }
  void came_with(const std::string& mesh, const char* where, const char* name, const std::string& frame,
                 const std::vector<std::string>& directions) {
    const std::vector<const char*> p = detail::pointers(directions);
    call([&](gamut_error* e) {
      return gamut_writer_mesh_frame(w_, detail::text(mesh), where, name, detail::or_null(frame),
                                     p.data(), static_cast<int64_t>(p.size()), e);
    });
  }
  void on(const std::string& mesh, const char* where, const Named<Data>& data) {
    for (const auto& [name, d] : data) {
      const char* n = detail::text(name);
      if (!d.frame.empty() || !d.directions.empty()) came_with(mesh, where, n, d.frame, d.directions);
      if (d.is_text()) {
        need_shape(name, d.shape, d.size());
        const std::vector<const char*> p = detail::pointers(std::get<3>(d.values));
        call([&](gamut_error* e) {
          return gamut_writer_mesh_texts(w_, detail::text(mesh), where, n, p.data(), static_cast<int64_t>(p.size()), e);
        });
        continue;
      }
      numbers(name, d, [&](int dtype, int rank, const int64_t* shape, const void* v, gamut_error* e) {
        return gamut_writer_mesh_data(w_, detail::text(mesh), where, n, nullptr, dtype, rank, shape, v, e);
      });
    }
  }
  // Calls f with the values of d, which are numbers.
  template <class F>
  static void numbers(const std::string& name, const Data& d, F f) {
    std::visit([&](const auto& v) {
      using T = typename std::decay_t<decltype(v)>::value_type;
      if constexpr (!std::is_same_v<T, std::string>) {
        need_shape(name, d.shape, v.size());
        call([&](gamut_error* e) {
          return f(detail::dtype<T>(), static_cast<int>(d.shape.size()), d.shape.data(), v.data(), e);
        });
      }
    }, d.values);
  }
  static void need_shape(const std::string& name, const std::vector<int64_t>& shape, size_t n) {
    if (!detail::holds(shape, n)) throw Error("", name + ": its shape does not hold its " + std::to_string(n) + " values");
  }
  // Whether m is the reason why there is no mesh.
  static bool missing(const std::string& name, const Mesh& m) {
    if (m.missing.empty()) return false;
    if (!m.points.empty() || !m.celltypes.empty() || !m.point_data.empty() || !m.cell_data.empty())
      throw Error("", (name.empty() ? "the mesh" : name) + " is \"" + m.missing + "\" and has points, cells or values too; "
                      "give one of the two");
    return true;
  }
  // C reads as many as the counts say, so the arrays of a mesh are measured here.
  // Returns its offsets, those of no cells where it has none.
  static std::vector<int64_t> checked(const std::string& name, const Mesh& m) {
    const std::string which = name.empty() ? "the mesh" : name;
    const size_t cells = m.celltypes.size();
    if (m.dimensions < 1 || m.points.size() % static_cast<size_t>(m.dimensions) != 0)
      throw Error("", which + ": points are n_points x dimensions values");
    if (!m.point_ids.empty() && m.point_ids.size() != static_cast<size_t>(m.n_points()))
      throw Error("", which + ": give an ID for every point, or none");
    if (!m.cell_ids.empty() && m.cell_ids.size() != cells) throw Error("", which + ": give an ID for every cell, or none");
    if (cells == 0 && m.cell_offsets.empty()) return {0};
    if (m.cell_offsets.size() != cells + 1)
      throw Error("", which + ": cell_offsets has one more entry than there are cells");
    return m.cell_offsets;
  }

  template <class Next>
  void add_shapes(const std::string& name, int64_t n, Next next, const Entries& entries, const Shapes& which,
                  const Counts& counts) {
    const Turn turn(turn_);
    const detail::Tree t = tree(entries);
    // The first that is there says how many coordinates a point has.
    const Mesh* first = nullptr;
    std::vector<std::string> none;                     // why those before it are not
    while (first == nullptr && static_cast<int64_t>(none.size()) < n) {
      const Mesh& g = next(static_cast<int64_t>(none.size()));
      if (missing(name, g)) none.push_back(g.missing);
      else first = &g;
    }
    std::string left;                                  // the arrays on the first, which are not stored
    if (first != nullptr) {
      for (const auto* on : {&first->point_data, &first->cell_data}) {
        for (const auto& kv : *on) left += (left.empty() ? "" : ", ") + kv.first;
      }
    }
    const auto size = [](const std::vector<int64_t>& v) { return static_cast<int64_t>(v.size()); };
    if ((!which.shape_ids.empty() && size(which.shape_ids) != n) ||
        (!counts.n_points.empty() && (size(counts.n_points) != n || size(counts.n_cells) != n)))
      throw Error("", name + ": give a shape ID and the counts for each of the " + std::to_string(n) + " shapes");
    call([&](gamut_error* e) {
      return gamut_writer_begin_mesh(need(), detail::text(name), t.t, first != nullptr ? first->dimensions : 3, n,
                                     detail::or_null(which.shape_ids), detail::or_null(which.shape_of_row),
                                     size(which.shape_of_row), detail::or_null(counts.n_points),
                                     detail::or_null(counts.n_cells), counts.n_corners, e);
    });
    or_drop([&] {
      const auto no_shape = [&](const std::string& why) {
        call([&](gamut_error* e) { return gamut_writer_no_shape(w_, detail::text(why), e); });
      };
      for (const std::string& why : none) no_shape(why);
      const auto from = static_cast<int64_t>(none.size());
      for (int64_t k = from; k < n; ++k) {
        const Mesh& g = k == from ? *first : next(k);
        if (missing(name, g)) {
          no_shape(g.missing);
          continue;
        }
        const std::vector<int64_t> offsets = checked(name, g);
        came_with(name, g);
        call([&](gamut_error* e) {
          return gamut_writer_shape(w_, detail::text(g.units), g.n_points(), g.dimensions, GAMUT_FLOAT64,
                                    g.points.data(), detail::or_null(g.point_ids), g.n_cells(), detail::or_null(g.celltypes),
                                    offsets.data(), static_cast<int64_t>(g.cell_connectivity.size()),
                                    detail::or_null(g.cell_connectivity), detail::or_null(g.cell_ids), e);
        });
      }
    });
    if (!left.empty()) {
      remember(name + ": a mesh added by itself is stored without the arrays on it, which are " + left +
               ". Add those that you need with add_quantity or add_label");
    }
  }
  template <class Parts>
  void column(const std::string& name, const Entries& entries, int dtype, const char* reason, Parts parts) {
    const Turn turn(turn_);
    const detail::Tree t = tree(entries);
    call([&](gamut_error* e) { return gamut_writer_begin_quantity(need(), detail::text(name), t.t, dtype, e); });
    or_drop([&] {
      if (reason != nullptr) call([&](gamut_error* e) { return gamut_writer_reason(w_, detail::text(name), reason, e); });
      parts();
    });
  }
  // Ends what was begun, or drops it where it is refused.
  template <class F>
  void or_drop(F f) {
    try {
      f();
      call([&](gamut_error* e) { return gamut_writer_end(w_, e); });
    } catch (...) {
      gamut_writer_drop(w_, nullptr);
      throw;
    }
  }
  template <class T>
  void part(const std::string& name, const Array<T>& a, const Array<uint8_t>& reasons) {
    need_shape(name, a.shape, a.values.size());
    if (reasons.size() != 0 && (reasons.size() != a.size() || (reasons.shape.size() > 1 && reasons.shape != a.shape)))
      throw Error("", name + ": give a reason for each value, in their shape, or none");
    call([&](gamut_error* e) {
      return gamut_writer_part(w_, detail::dtype<T>(), static_cast<int>(a.shape.size()), a.shape.data(), a.values.data(),
                               detail::or_null(reasons.values), e);
    });
  }
};

// Create a study at an unused path. By default, gamut/2 keeps completed runs
// beside the study until close writes the file. Choose "gamut/1" for an older reader.
inline NewStudy create_study(const std::string& path, const std::string& format = gamut_writer_default_format()) {
  return NewStudy(path, format);
}
// Add runs to a study of either format. A mesh shared by all runs is already
// there. In gamut/2, close replaces the file with the next revision.
inline NewStudy add_to_study(const std::string& path) { return NewStudy(NewStudy::Existing{}, path); }

}  // namespace gamut

#endif  // GAMUT_STUDY_HPP
