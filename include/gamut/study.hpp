// One set of calls for a study of either format, gamut/1 or gamut/2: study.h in
// C++ terms, header-only.
//
//   gamut::OpenStudy study = gamut::open_study("sweep.gamut");
//   std::cout << study;                                         // what it holds
//   gamut::Array<double> p = study.values("pressure");          // every row
//   gamut::Mesh wing = study.mesh("wing", gamut::row(1));       // of the second row
//
//   gamut::NewStudy sweep = gamut::create_study("sweep.gamut", "gamut/2");
//   sweep.input("angle", {{"units", "degree"}, {"role", "condition"}});
//   sweep.result("pressure", {{"units", "Pa"}, {"at", "cell"}});
//   sweep.mesh("wing", {{"units", "m"}, {"varies", "points"}});
//   sweep.add_run({{"angle", 2.0}}, wing);
//   sweep.close();
//
// The calls and the words of a declaration are those of the Python package.
// Rows, points and cells are positions from 0; what is called an id is the
// producer's own number.  A failure throws gamut::Error.  gamut.hpp and
// gamut/exchange.hpp have what is particular to each format.
#ifndef GAMUT_STUDY_HPP
#define GAMUT_STUDY_HPP

#include <gamut/gamut.hpp>
#include <gamut/study.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <optional>
#include <ostream>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace gamut {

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

inline At rows(std::vector<int64_t> positions) { return At().rows(std::move(positions)); }
inline At row(int64_t position) { return At().row(position); }
inline At row_ids(std::vector<int64_t> ids) { return At().row_ids(std::move(ids)); }
inline At row_id(int64_t id) { return At().row_id(id); }
inline At nodes(std::vector<int64_t> positions) { return At().nodes(std::move(positions)); }
inline At node(int64_t position) { return At().node(position); }
inline At cells(std::vector<int64_t> positions) { return At().cells(std::move(positions)); }
inline At cell(int64_t position) { return At().cell(position); }
inline At shape_id(int64_t id) { return At().shape_id(id); }
inline At reference() { return At().reference(); }

// Values with their shape, in the type they are stored in: float64, float32,
// int64 or text.
class Data {
 public:
  std::vector<int64_t> shape;
  std::variant<std::vector<double>, std::vector<float>, std::vector<int64_t>, std::vector<std::string>> values;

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

// Points, the cells that join them, and values on either.
struct Mesh {
  std::vector<double> points;                  // n_points x dimensions, in C order
  int dimensions = 3;
  std::vector<uint8_t> celltypes;              // a VTK type per cell
  std::vector<int64_t> cell_offsets;           // where each cell starts, and last where the last one ends
  std::vector<int64_t> cell_connectivity;      // the points of the cells, as positions
  std::map<std::string, Data> point_data, cell_data;   // a value per point or cell first
  std::vector<int64_t> point_ids, cell_ids;    // the producer's numbers; empty to count them
  // Of a mesh from a study.
  std::string name, units;
  std::optional<int64_t> shape_id;

  int64_t n_points() const { return dimensions > 0 ? static_cast<int64_t>(points.size()) / dimensions : 0; }
  int64_t n_cells() const { return static_cast<int64_t>(celltypes.size()); }
};

// What one name is.  What does not apply is empty or not there.
struct Info {
  std::string name, units;
  std::string at, mesh;                 // "row", "node" or "cell", and of which mesh; none for a constant
  std::string role;                     // of an input or a label, or "result"
  std::string dtype, run_group, long_name, description;
  std::optional<std::pair<double, double>> bounds;
  std::vector<std::string> axes, categories;
  std::optional<int64_t> length;        // of an axis, or the values per row of a gamut/1 array
  std::string of, statistic, method, with_respect_to, axis;   // what it describes, and how
  std::optional<double> q;
  std::string vector, component;        // the vector it is a part of, and its direction
  std::vector<std::string> components;  // of a vector
  // A mesh.  varies is empty where every row has the same, or "points" or "mesh".
  std::string varies, positions, group;
  std::optional<int64_t> dimensions, n_shapes, n_points, n_cells;
  bool has_reference = false;
  std::string kind;                     // of an axis: "coordinates", "labels" or "index"
  std::string from_mesh, to_mesh;       // of a correspondence
};

// The word for a reason code of OpenStudy::reasons: "" for 0, where the value is there.
inline const char* reason_word(int code) {
  static const char* const words[] = {"", "not observed", "failed", "withheld", "unspecified"};
  if (code < 0 || code > 4) throw Error("", std::to_string(code) + " is no reason");
  return words[code];
}

namespace detail {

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

}  // namespace detail

// A study open to read, of either format, from open_study.  Several threads may
// use one study.
class OpenStudy {
 public:
  explicit OpenStudy(gamut_study* owned) : s_(owned) {}
  // These calls for a study that gamut/exchange.hpp or gamut.hpp has open, such as
  // the inputs of a request: OpenStudy(request.inputs().handle()).  Its owner keeps
  // it until this is destroyed, and closes it.
  explicit OpenStudy(const gamut_exchange* open) {
    call([&](gamut_error* e) { return gamut_study_of(nullptr, open, "the study", &s_, e); });
  }
  explicit OpenStudy(const gamut_file* open) {
    call([&](gamut_error* e) { return gamut_study_of(open, nullptr, "the study", &s_, e); });
  }
  OpenStudy(OpenStudy&& other) noexcept : s_(std::exchange(other.s_, nullptr)) {}
  OpenStudy& operator=(OpenStudy&& other) noexcept {
    if (this != &other) {
      close();
      s_ = std::exchange(other.s_, nullptr);
    }
    return *this;
  }
  OpenStudy(const OpenStudy&) = delete;
  OpenStudy& operator=(const OpenStudy&) = delete;
  ~OpenStudy() { close(); }

  void close() noexcept { gamut_study_close(std::exchange(s_, nullptr)); }
  gamut_study* handle() const { return s_; }

  std::string format() const { return gamut_study_format(need()); }
  int64_t n_rows() const {
    int64_t n = 0;
    call([&](gamut_error* e) { return gamut_study_row_ids(need(), nullptr, 0, &n, e); });
    return n;
  }
  std::vector<int64_t> row_ids() const {
    std::vector<int64_t> ids(static_cast<size_t>(n_rows()));
    int64_t n = 0;
    call([&](gamut_error* e) {
      return gamut_study_row_ids(need(), ids.data(), static_cast<int64_t>(ids.size()), &n, e);
    });
    return ids;
  }
  // kind: "inputs", "results", "other" (quantities whose producer said neither),
  // "labels", "constants", "meshes", "mesh_labels", "axes", "vectors" (fields that
  // are the components of one) or "correspondences".
  std::vector<std::string> names(const std::string& kind) const {
    return strings([&](gamut_strings** out, gamut_error* e) {
      return gamut_study_names(need(), detail::text(kind), out, e);
    });
  }
  Info describe(const std::string& name) const {
    if (name.empty()) throw Error("", "describe needs a name; about() is for the file");
    const detail::Tree t = tree(name);
    Info d;
    const std::pair<const char*, std::string*> words[] = {
        {"name", &d.name}, {"units", &d.units}, {"at", &d.at}, {"mesh", &d.mesh}, {"role", &d.role},
        {"dtype", &d.dtype}, {"run_group", &d.run_group}, {"long_name", &d.long_name},
        {"description", &d.description}, {"relation/of", &d.of}, {"relation/statistic", &d.statistic},
        {"relation/method", &d.method}, {"relation/with_respect_to", &d.with_respect_to},
        {"relation/axis", &d.axis}, {"vector", &d.vector}, {"component", &d.component}, {"varies", &d.varies},
        {"positions", &d.positions}, {"group", &d.group}, {"kind", &d.kind}, {"from_mesh", &d.from_mesh},
        {"to_mesh", &d.to_mesh}};
    const bool related = t.kind("relation") == GAMUT_TREE_DICT;
    for (const auto& [key, to] : words) {
      if (related || std::strncmp(key, "relation/", 9) != 0) *to = t.word(key);
    }
    if (related) d.q = t.real("relation/q");
    if (t.kind("bounds") == GAMUT_TREE_NUMBERS) {
      double both[2] = {0, 0};
      call([&](gamut_error* e) { return gamut_tree_array(t.t, "bounds", both, sizeof both, e); });
      d.bounds = {both[0], both[1]};
    }
    d.axes = t.list("axes");
    d.categories = t.list("categories");
    d.components = t.list("components");
    d.length = t.whole("length");
    d.dimensions = t.whole("dimensions");
    d.n_shapes = t.whole("n_shapes");
    d.n_points = t.whole("n_points");
    d.n_cells = t.whole("n_cells");
    d.has_reference = t.kind("has_reference") == GAMUT_TREE_BOOL && t.scalar("has_reference").first != 0;
    return d;
  }
  // What the file says about itself, its title and license among them.
  std::map<std::string, std::string> about() const {
    const detail::Tree t = tree("");
    std::map<std::string, std::string> out;
    for (const std::string& key : strings([&](gamut_strings** s, gamut_error* e) {
           return gamut_tree_keys(t.t, "", s, e);
         })) {
      const int kind = t.kind(key.c_str());
      if (kind == GAMUT_TREE_STRING) out[key] = t.word(key.c_str());
      if (kind == GAMUT_TREE_INT) out[key] = std::to_string(*t.whole(key.c_str()));
      if (kind == GAMUT_TREE_STRINGS) {
        for (const std::string& each : t.list(key.c_str())) out[key] += (out[key].empty() ? "" : "/") + each;
      }
      if (kind != GAMUT_TREE_DICT) continue;                 // of a prediction, its "model" and "query"
      for (const char* part : {"file_id", "revision", "version_id"}) {
        const std::string whole = key + "/" + part;
        if (t.kind(whole.c_str()) == GAMUT_TREE_STRING) out[whole] = t.word(whole.c_str());
        if (t.kind(whole.c_str()) == GAMUT_TREE_INT) out[whole] = std::to_string(*t.whole(whole.c_str()));
      }
    }
    return out;
  }
  // The free public notes: a text, a whole number or a number for each key.
  std::map<std::string, std::variant<std::string, int64_t, double>> notes() const {
    detail::Tree t;
    call([&](gamut_error* e) { return gamut_study_notes(need(), &t.t, e); });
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
           return gamut_study_summary(need(), s, e);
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
                return gamut_study_texts(need(), a.name, a.rows(), a.n_rows, a.where, a.sites(), a.n_sites, out, e);
              })};
    }
    if (dtype == GAMUT_FLOAT32) return a.read<float>(dtype, whole);
    if (dtype == GAMUT_INT64) return a.read<int64_t>(dtype, whole);
    return a.read<double>(dtype, whole);
  }
  // Why values are missing: a GAMUT_EXCHANGE_* reason code for each, 0 where it is
  // there; reason_word has the words.  gamut/1 keeps no reason.
  Array<uint8_t> reasons(const std::string& name, const At& at = {}) const {
    const Asked a(*this, name, at);
    const std::vector<int64_t> whole = a.shape().second;
    Array<uint8_t> out{a.dropped(whole), std::vector<uint8_t>(a.size(whole))};
    call([&](gamut_error* e) {
      return gamut_study_values(need(), a.name, a.rows(), a.n_rows, a.where, a.sites(), a.n_sites, 0, nullptr,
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
      return gamut_study_mesh_size(need(), given, which, of, &n, &m.dimensions, &n_cells, &corners, &has_shape,
                                   &shape, e);
    });
    m.points.resize(static_cast<size_t>(n * m.dimensions));
    m.point_ids.resize(static_cast<size_t>(n));
    m.celltypes.resize(static_cast<size_t>(n_cells));
    m.cell_ids.resize(static_cast<size_t>(n_cells));
    m.cell_offsets.resize(static_cast<size_t>(n_cells) + 1);
    m.cell_connectivity.resize(static_cast<size_t>(corners));
    call([&](gamut_error* e) {
      return gamut_study_mesh(need(), given, which, of, n, m.dimensions, n_cells, corners, m.points.data(),
                              m.point_ids.data(), m.celltypes.data(), m.cell_offsets.data(),
                              m.cell_connectivity.data(), m.cell_ids.data(), e);
    });
    m.name = name.empty() ? names("meshes").at(0) : name;
    m.units = describe(m.name).units;
    if (has_shape != 0) m.shape_id = shape;
    if (which != GAMUT_MESH_OF_ROW || !at.data_) return m;
    for (const char* where : {"node", "cell"}) {
      for (const std::string& field : strings([&](gamut_strings** out, gamut_error* e) {
             return gamut_study_mesh_data(need(), m.name.c_str(), where, out, e);
           })) {
        (where[0] == 'n' ? m.point_data : m.cell_data)[field] = data(field, gamut::row(of));
      }
    }
    return m;
  }

  // The positions of the rows with these IDs.
  std::vector<int64_t> find_rows(const std::vector<int64_t>& ids) const {
    std::vector<int64_t> out(ids.size());
    call([&](gamut_error* e) {
      return gamut_study_find_rows(need(), ids.data(), static_cast<int64_t>(ids.size()), out.data(), e);
    });
    return out;
  }

 private:
  gamut_study* s_ = nullptr;

  gamut_study* need() const {
    if (s_ == nullptr) throw Error("", "the study is closed");
    return s_;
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
  detail::Tree tree(const std::string& name) const {
    detail::Tree t;
    call([&](gamut_error* e) { return gamut_study_describe(need(), detail::text(name), &t.t, e); });
    return t;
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
        return gamut_study_shape(s.need(), name, rows(), n_rows, where, sites(), n_sites, &dtype, &rank, out.data(),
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
        return gamut_study_values(s.need(), name, rows(), n_rows, where, sites(), n_sites, dtype, out.data(), nullptr,
                                  static_cast<int64_t>(out.size()), e);
      });
      return {dropped(whole), std::move(out)};
    }
  };
};

inline std::ostream& operator<<(std::ostream& out, const OpenStudy& study) { return out << study.summary(); }

// Opens a study of either format.  A model is not one: gamut.h and
// gamut/exchange.hpp read those.
inline OpenStudy open_study(const std::string& path) {
  gamut_study* s = nullptr;
  gamut_error e{};
  detail::check(gamut_study_open(detail::text(path), nullptr, &s, &e), e);
  return OpenStudy(s);
}

// --- Writing ----------------------------------------------------------------------------

// The value of a word in a declaration.
class Entry {
 public:
  Entry(const char* v) : v_(std::string(v)) {}
  Entry(std::string v) : v_(std::move(v)) {}
  Entry(double v) : v_(v) {}
  Entry(int v) : v_(int64_t(v)) {}
  Entry(int64_t v) : v_(v) {}
  Entry(bool v) : v_(v) {}
  Entry(std::vector<std::string> v) : v_(std::move(v)) {}
  Entry(std::initializer_list<const char*> v) : v_(std::vector<std::string>(v.begin(), v.end())) {}
  Entry(std::vector<double> v) : v_(std::move(v)) {}
  bool is(const char* text) const {
    const auto* s = std::get_if<std::string>(&v_);
    return s != nullptr && *s == text;
  }

 private:
  friend class NewStudy;
  std::variant<std::string, double, int64_t, bool, std::vector<std::string>, std::vector<double>> v_;
};

// A declaration: its words and their values, as {{"units", "Pa"}, {"at", "cell"}},
// or the units alone.  study.h has the words of each kind, which are those of the
// Python package.
class Entries : public std::map<std::string, Entry> {
 public:
  using std::map<std::string, Entry>::map;
  Entries() = default;
  Entries(const char* units) { emplace("units", units); }
  Entries(const std::string& units) { emplace("units", units); }
};

// What a run has under one name: a number, an array, the category of a label, or
// for a result that is missing its reason, such as "failed".
class RunValue {
 public:
  RunValue(double v) : data_(std::vector<int64_t>{}, std::vector<double>{v}) {}
  RunValue(float v) : data_(std::vector<int64_t>{}, std::vector<float>{v}) {}
  RunValue(int v) : data_(std::vector<int64_t>{}, std::vector<int64_t>{v}) {}
  RunValue(int64_t v) : data_(std::vector<int64_t>{}, std::vector<int64_t>{v}) {}
  RunValue(bool v) : RunValue(std::string(v ? "true" : "false")) {}
  RunValue(const char* text) : RunValue(std::string(text)) {}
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

using Run = std::map<std::string, RunValue>;

// How the numbers of a run and its shapes are given (gamut/2).
struct RunIds {
  std::optional<int64_t> row_id;
  // The shape a mesh of the run has, by mesh name, or by "" where it has one; runs
  // that share a shape store it once.
  std::map<std::string, int64_t> shape_ids;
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
// its columns.  What is given is stored exactly or refused.  Destroyed before
// close, gamut/1 keeps the runs that were added, and gamut/2 writes no file.
class NewStudy {
 public:
  NewStudy(const std::string& path, const std::string& format) {
    call([&](gamut_error* e) { return gamut_writer_new(detail::text(path), detail::text(format), &w_, e); });
  }
  // Adds columns to a study that is being built with gamut/exchange.hpp, whose rows
  // are set: the layout of a model, or results that arrive later.  Its owner
  // finishes it, and keeps it until this is destroyed.
  explicit NewStudy(gamut_exchange* building) {
    call([&](gamut_error* e) { return gamut_writer_of(building, &w_, e); });
  }
  NewStudy(NewStudy&& other) noexcept
      : w_(std::exchange(other.w_, nullptr)), remarks_(std::move(other.remarks_)) {}
  NewStudy& operator=(NewStudy&& other) noexcept {
    if (this != &other) {
      give_up();
      w_ = std::exchange(other.w_, nullptr);
      remarks_ = std::move(other.remarks_);
    }
    return *this;
  }
  NewStudy(const NewStudy&) = delete;
  NewStudy& operator=(const NewStudy&) = delete;
  ~NewStudy() { give_up(); }

  gamut_writer* handle() const { return w_; }

  // --- declarations ------------------------------------------------------------

  // A text about the file, or how to store it: "writer", "title", "compression"
  // and the others of gamut_writer_set.
  void set(const std::string& key, const std::string& value) {
    call([&](gamut_error* e) { return gamut_writer_set(need(), detail::text(key), detail::text(value), e); });
  }
  void note(const std::string& key, const Entry& value) {
    const detail::Tree t = tree({{key, value}});
    call([&](gamut_error* e) { return gamut_writer_note(need(), t.t, e); });
  }
  void input(const std::string& name, const Entries& entries) { declare("input", name, entries); }
  void result(const std::string& name, const Entries& entries) { declare("result", name, entries); }
  void mesh(const std::string& name, const Entries& entries) { declare("mesh", name, entries); }
  void label(const std::string& name, const Entries& entries = {}) { declare("label", name, entries); }
  void mesh_label(const std::string& name, const Entries& entries) { declare("mesh_label", name, entries); }
  void axis(const std::string& name, const Entries& entries) { declare("axis", name, entries); }
  void constant(const std::string& name, const Entry& value, const std::string& units) {
    declare("constant", name, {{"value", value}, {"units", units}});
  }

  // --- runs --------------------------------------------------------------------

  // One run: every input, result and label by name.  A declared result that is an
  // array on the mesh is taken from there; others are left out, and remarks()
  // names them.  A mesh that is the same in every run is needed once.  Returns the
  // ID of its row.  A run that is refused leaves nothing behind.
  int64_t add_run(const Run& values, const RunIds& ids = {}) { return add_run(values, std::map<std::string, Mesh>{}, ids); }
  int64_t add_run(const Run& values, const Mesh& mesh, const RunIds& ids = {}) {
    return add(values, {{std::string(), &mesh}}, ids);
  }
  int64_t add_run(const Run& values, const std::map<std::string, Mesh>& meshes, const RunIds& ids = {}) {
    std::vector<std::pair<std::string, const Mesh*>> given;
    for (const auto& [name, m] : meshes) given.emplace_back(name, &m);
    return add(values, given, ids);
  }
  // What the calls so far remarked on, which is on stderr too.
  const std::vector<std::string>& remarks() const { return remarks_; }

  // --- a column at a time (gamut/2) ----------------------------------------------

  // The rows, by how many or by their IDs.  Inputs, results and meshes are then
  // not declared, but added with their values.
  void rows(int64_t n) {
    call([&](gamut_error* e) { return gamut_writer_rows(need(), nullptr, n, e); });
  }
  void row_ids(const std::vector<int64_t>& ids) {
    call([&](gamut_error* e) {
      return gamut_writer_rows(need(), ids.data(), static_cast<int64_t>(ids.size()), e);
    });
  }
  // The one mesh of every row.
  void add_mesh(const std::string& name, const Mesh& mesh, const Entries& entries) {
    add_shapes(name, 1, [&](int64_t) -> const Mesh& { return mesh; }, entries, {}, {});
  }
  // One that varies from row to row, by its shapes.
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
  // The same with n shapes, each made by next(k) when it is written.
  void add_mesh(const std::string& name, int64_t n, const std::function<Mesh(int64_t)>& next, const Entries& entries,
                const Shapes& which = {}, const Counts& counts = {}) {
    Mesh held;
    add_shapes(name, n, [&](int64_t k) -> const Mesh& { return held = next(k); }, entries, which, counts);
  }

  // A quantity for all rows: a value per row, or per row and node or cell; then its
  // axes; and for a vector one per direction.  entries are as for a result, with
  // "role" "result" or that of an input.  reasons holds a GAMUT_EXCHANGE_* code
  // for each value, 0 where it is there.
  template <class T>
  void add_quantity(const std::string& name, const Entries& entries, const Array<T>& values,
                    const std::vector<uint8_t>& reasons = {}) {
    column(name, entries, detail::dtype<T>(), [&] { part(name, values, reasons); });
  }
  template <class T>
  void add_quantity(const std::string& name, const Entries& entries, const std::vector<T>& values,
                    const std::vector<uint8_t>& reasons = {}) {
    add_quantity(name, entries, Array<T>{{static_cast<int64_t>(values.size())}, values}, reasons);
  }
  // One larger than memory: next fills a part, some whole rows or one row, and
  // returns whether there was one.
  template <class T>
  void add_quantity(const std::string& name, const Entries& entries,
                    const std::function<bool(Array<T>&, std::vector<uint8_t>&)>& next) {
    column(name, entries, detail::dtype<T>(), [&] {
      for (;;) {
        Array<T> values;
        std::vector<uint8_t> reasons;
        if (!next(values, reasons)) return;
        part(name, values, reasons);
      }
    });
  }
  // A category for each row; or with "mesh" and "at" in entries, for each node or
  // cell, where whole numbers do without categories.
  void add_label(const std::string& name, const std::vector<std::string>& texts, const Entries& entries = {}) {
    const detail::Tree t = tree(entries);
    const std::vector<const char*> p = detail::pointers(texts);
    call([&](gamut_error* e) {
      return gamut_writer_label(need(), detail::text(name), t.t, p.data(), nullptr, static_cast<int64_t>(p.size()), e);
    });
  }
  void add_label(const std::string& name, const std::vector<int64_t>& numbers, const Entries& entries) {
    const detail::Tree t = tree(entries);
    call([&](gamut_error* e) {
      return gamut_writer_label(need(), detail::text(name), t.t, nullptr, numbers.data(),
                                static_cast<int64_t>(numbers.size()), e);
    });
  }

  // Another path for a gamut/2 study that is not finished, as when its own was taken
  // meanwhile.
  void move_to(const std::string& path) {
    call([&](gamut_error* e) { return gamut_writer_move(need(), detail::text(path), e); });
  }
  // Finishes the file.  A refusal keeps what was added, so that it can be called
  // again.
  void close() {
    if (w_ == nullptr) return;
    remember(call([&](gamut_error* e) { return gamut_writer_finish(w_, e); }));
    gamut_writer_free(std::exchange(w_, nullptr));
  }

 private:
  gamut_writer* w_ = nullptr;
  std::vector<std::string> remarks_;

  void give_up() noexcept {
    if (w_ == nullptr) return;
    gamut_writer_stop(w_, 1, nullptr);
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

  static detail::Tree tree(const Entries& entries) {
    detail::Tree t;
    call([&](gamut_error* e) { return gamut_tree_new(&t.t, e); });
    for (const auto& [name, entry] : entries) {
      const char* key = detail::text(name);
      call([&, &v = entry.v_](gamut_error* e) {
        if (const auto* s = std::get_if<std::string>(&v)) return gamut_tree_set_string(t.t, key, detail::text(*s), e);
        if (const auto* d = std::get_if<double>(&v)) return gamut_tree_set_float(t.t, key, *d, e);
        if (const auto* i = std::get_if<int64_t>(&v)) return gamut_tree_set_int(t.t, key, *i, e);
        if (const auto* b = std::get_if<bool>(&v)) return gamut_tree_set_bool(t.t, key, *b ? 1 : 0, e);
        if (const auto* l = std::get_if<std::vector<std::string>>(&v)) {
          const std::vector<const char*> p = detail::pointers(*l);
          return gamut_tree_set_strings(t.t, key, p.data(), static_cast<int64_t>(p.size()), e);
        }
        const auto& n = std::get<std::vector<double>>(v);
        const auto size = static_cast<int64_t>(n.size());
        return gamut_tree_set_array(t.t, key, GAMUT_FLOAT64, n.data(), size, 1, &size, e);
      });
    }
    return t;
  }
  void declare(const char* kind, const std::string& name, const Entries& entries) {
    const detail::Tree t = tree(entries);
    call([&](gamut_error* e) { return gamut_writer_declare(need(), kind, detail::text(name), t.t, e); });
  }

  int64_t add(const Run& values, const std::vector<std::pair<std::string, const Mesh*>>& meshes, const RunIds& ids) {
    call([&](gamut_error* e) { return gamut_writer_run(need(), e); });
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
    for (const auto& [name, m] : meshes) {
      const auto id = ids.shape_ids.find(name);
      const std::vector<int64_t> offsets = checked(name, *m);
      call([&, &called = name, &g = *m](gamut_error* e) {
        return gamut_writer_mesh(w_, detail::text(called), g.n_points(), g.dimensions, GAMUT_FLOAT64, g.points.data(),
                                 detail::or_null(g.point_ids), g.n_cells(), detail::or_null(g.celltypes),
                                 detail::or_null(offsets), static_cast<int64_t>(g.cell_connectivity.size()),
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
    remember(call([&](gamut_error* e) { return gamut_writer_add(w_, ids.row_id ? 1 : 0, ids.row_id.value_or(0), &got, e); }));
    return got;
  }
  void on(const std::string& mesh, const char* where, const std::map<std::string, Data>& data) {
    for (const auto& [name, d] : data) {
      const char* n = detail::text(name);
      if (d.is_text()) {
        const std::vector<const char*> p = detail::pointers(std::get<3>(d.values));
        call([&](gamut_error* e) {
          return gamut_writer_mesh_texts(w_, detail::text(mesh), where, n, p.data(), static_cast<int64_t>(p.size()), e);
        });
        continue;
      }
      numbers(name, d, [&](int dtype, int rank, const int64_t* shape, const void* v, gamut_error* e) {
        return gamut_writer_mesh_data(w_, detail::text(mesh), where, n, dtype, rank, shape, v, e);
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
    const detail::Tree t = tree(entries);
    const Mesh* first = n > 0 ? &next(0) : nullptr;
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
      for (int64_t k = 0; k < n; ++k) {
        const Mesh& g = k == 0 ? *first : next(k);
        const std::vector<int64_t> offsets = checked(name, g);
        call([&](gamut_error* e) {
          return gamut_writer_shape(w_, g.n_points(), g.dimensions, GAMUT_FLOAT64, g.points.data(),
                                    detail::or_null(g.point_ids), g.n_cells(), detail::or_null(g.celltypes),
                                    offsets.data(), static_cast<int64_t>(g.cell_connectivity.size()),
                                    detail::or_null(g.cell_connectivity), detail::or_null(g.cell_ids), e);
        });
      }
    });
  }
  template <class Parts>
  void column(const std::string& name, const Entries& entries, int dtype, Parts parts) {
    const detail::Tree t = tree(entries);
    call([&](gamut_error* e) { return gamut_writer_begin_quantity(need(), detail::text(name), t.t, dtype, e); });
    or_drop(parts);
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
  void part(const std::string& name, const Array<T>& a, const std::vector<uint8_t>& reasons) {
    need_shape(name, a.shape, a.values.size());
    if (!reasons.empty() && reasons.size() != a.values.size())
      throw Error("", name + ": give a reason code for each value, or none");
    call([&](gamut_error* e) {
      return gamut_writer_part(w_, detail::dtype<T>(), static_cast<int>(a.shape.size()), a.shape.data(), a.values.data(),
                               detail::or_null(reasons), e);
    });
  }
};

// A new study at a path that is free, in "gamut/1" or "gamut/2".  gamut/1 needs
// set("writer", the name of your program) and has each run on the disk at once;
// gamut/2 writes its file when the study is closed.
inline NewStudy create_study(const std::string& path, const std::string& format) { return NewStudy(path, format); }

}  // namespace gamut

#endif  // GAMUT_STUDY_HPP
