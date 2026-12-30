// Writing a study of either format by one set of calls (gamut/study.h). The
// declarations, the runs and the meshes are checked here, once for every
// language; what is stored goes through the calls of gamut.h and
// gamut/exchange.h, which check it again by the rules of their format.
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <set>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "file_state.hpp"
#include "handles.hpp"
#include "names.hpp"
#include "notice.hpp"
#include "run_log.hpp"
#include "session.hpp"
#include "study_common.hpp"
#include "value.hpp"
#include "../formats/gamut2/src/exchange_capi.hpp"
#include "../formats/gamut2/src/frames.hpp"
#include "../formats/gamut2/src/publish.hpp"
#include "../formats/gamut2/src/results.hpp"
#include "../formats/gamut2/src/revision.hpp"

namespace ex = gamut_core::exchange;
using namespace gamut_core;
using namespace gamut_core::internal;

namespace {

using Names = std::vector<std::string>;
using Shape = std::vector<std::int64_t>;

const char* const kReasonWords[] = {"", "not observed", "failed", "withheld", "unspecified", "not applicable"};

std::string quoted(const Names& items, const char* last = "and") {
  Names out;
  for (const std::string& s : items) out.push_back("\"" + s + "\"");
  return listed(out, last);
}

std::string shape_words(const Shape& s) {
  if (s.empty()) return "one number";
  std::string out;
  for (const std::int64_t n : s) out += (out.empty() ? "" : " x ") + std::to_string(n);
  return "an array of " + out + (s.size() == 1 ? " numbers" : "");
}

std::int64_t n64(std::size_t n) { return static_cast<std::int64_t>(n); }

std::size_t product(const Shape& s) {
  std::uint64_t n = 1;
  for (const std::int64_t d : s) {
    require(d >= 0, "a negative extent");
    const auto x = static_cast<std::uint64_t>(d);
    require(x == 0 || n <= ex::kMaxCount / 8 / x, "that is more values than one array holds");
    n *= x;
  }
  return static_cast<std::size_t>(n);
}

// --- Values --------------------------------------------------------------------

// Numbers as a caller gave them, of float64, float32 or int64: any narrower
// whole number is int64 here.
struct Numbers {
  DType dtype = DType::Float64;
  Shape shape;
  std::vector<unsigned char> bytes;

  std::size_t size() const { return bytes.size() / dtype_size(dtype); }
  // Calls f with the values as an array of their type.
  template <class F>
  void visit(F f) const {
    if (dtype == DType::Float64) f(reinterpret_cast<const double*>(bytes.data()), size());
    else if (dtype == DType::Float32) f(reinterpret_cast<const float*>(bytes.data()), size());
    else f(reinterpret_cast<const std::int64_t*>(bytes.data()), size());
  }
  double real(std::size_t i) const {
    if (dtype == DType::Float64) return at<double>(i);
    if (dtype == DType::Float32) return static_cast<double>(at<float>(i));
    return static_cast<double>(at<std::int64_t>(i));
  }
  template <class T>
  T at(std::size_t i) const {
    T v;
    std::memcpy(&v, bytes.data() + i * sizeof v, sizeof v);
    return v;
  }
};

template <class From, class To>
void widen(const void* from, std::size_t n, std::vector<unsigned char>& out) {
  const auto* p = static_cast<const From*>(from);
  out.resize(n * sizeof(To));
  for (std::size_t i = 0; i < n; ++i) {
    const To v = static_cast<To>(p[i]);
    std::memcpy(out.data() + i * sizeof v, &v, sizeof v);
  }
}

Numbers numbers(int dtype, const Shape& shape, const void* values, const std::string& what) {
  DType t = DType::Float64;
  require(dtype_from_int(dtype, &t) && t != DType::String,
          what + ": dtype " + std::to_string(dtype) + " is not one of the GAMUT_* codes", what);
  Numbers out;
  out.shape = shape;
  const std::size_t n = product(shape);
  require(n == 0 || values != nullptr, what + ": the values are NULL", what);
  out.dtype = t;
  switch (t) {
    case DType::Int32: widen<std::int32_t, std::int64_t>(values, n, out.bytes); break;
    case DType::Int8: widen<std::int8_t, std::int64_t>(values, n, out.bytes); break;
    case DType::UInt8: widen<std::uint8_t, std::int64_t>(values, n, out.bytes); break;
    default: {
      const auto* p = static_cast<const unsigned char*>(values);
      out.bytes.assign(p, p + n * dtype_size(t));
      return out;
    }
  }
  out.dtype = DType::Int64;
  return out;
}

// Whether the whole number x is the same as T.
template <class T>
bool exact_as(std::int64_t x) {
  const T there = static_cast<T>(x);
  // 2^63, which the largest int64 rounds to, is no int64 to compare with.
  return there < static_cast<T>(9223372036854775808.0) && static_cast<std::int64_t>(there) == x;
}

// Refuses what `t` would not hold: a fraction or a large number in int64, a
// whole number that a floating-point type would round. A float64 asked for as
// float32 is rounded, which is what was asked.
void need_fits(const Numbers& v, DType t, const std::string& what, bool int64 = true, bool in_file = false) {
  if (v.dtype == t || (v.dtype == DType::Float32 && t == DType::Float64)) return;
  v.visit([&](const auto* p, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
      const auto x = p[i];
      if constexpr (std::is_same_v<decltype(x), const std::int64_t>) {
        require(t == DType::Float32 ? exact_as<float>(x) : exact_as<double>(x), [&] {
          return what + ": the whole number " + std::to_string(x) + " is none that " + dtype_name(t) +
                 " holds. " + (in_file ? "That is its type in the file, so give a number that it holds"
                                : t == DType::Float32 && exact_as<double>(x) ? "Give its dtype as float64"
                                : int64 ? "Give its dtype as int64"
                                        : "gamut/1 has no results of int64; use format gamut/2 and give its dtype as int64");
        }, what);
      } else if (t == DType::Int64) {
        require(std::isfinite(x) && x == std::trunc(x) && std::fabs(static_cast<double>(x)) < 9223372036854775808.0, [&] {
          return what + " is int64, and " + format_f64(static_cast<double>(x)) + " is not a whole number that fits";
        }, what);
      } else {
        require(!std::isfinite(x) || std::isfinite(static_cast<float>(x)), [&] {
          return what + ": " + format_f64(static_cast<double>(x)) + " is too large for float32";
        }, what);
      }
    }
  });
}

// `v` as `t`, every `step`th value from `first`.
std::vector<unsigned char> as(const Numbers& v, DType t, std::size_t first = 0, std::size_t step = 1) {
  const std::size_t n = v.size() / step, width = dtype_size(t);
  if (v.dtype == t && step == 1) return v.bytes;
  std::vector<unsigned char> out(n * width);
  for (std::size_t i = 0; i < n; ++i) {
    unsigned char* to = out.data() + i * width;
    const std::size_t k = i * step + first;
    if (t == v.dtype) {
      std::memcpy(to, v.bytes.data() + k * width, width);
    } else if (t == DType::Int64) {
      const auto x = static_cast<std::int64_t>(v.real(k));
      std::memcpy(to, &x, sizeof x);
    } else if (t == DType::Float32) {
      const auto x = static_cast<float>(v.real(k));
      std::memcpy(to, &x, sizeof x);
    } else {
      const double x = v.real(k);
      std::memcpy(to, &x, sizeof x);
    }
  }
  return out;
}

std::vector<unsigned char> missing(DType t, std::size_t n) {
  std::vector<unsigned char> out(n * dtype_size(t));
  for (std::size_t i = 0; i < n; ++i) {
    if (t == DType::Float32) {
      const float v = std::numeric_limits<float>::quiet_NaN();
      std::memcpy(out.data() + i * sizeof v, &v, sizeof v);
    } else {
      const double v = std::numeric_limits<double>::quiet_NaN();
      std::memcpy(out.data() + i * sizeof v, &v, sizeof v);
    }
  }
  return out;
}

// --- Declarations ----------------------------------------------------------------

// The entries of one declaration, each taken once; one that nobody took is
// refused with those that there are.
class Entries {
 public:
  Entries(const Dict& d, std::string what) : d_(d), what_(std::move(what)) {}

  const Value* find(const char* key) {
    known_.emplace_back(key);
    const auto at = d_.find(key);
    return at == d_.end() || at->second.kind() == Value::Kind::Null ? nullptr : &at->second;
  }
  std::string text(const char* key, const std::string& otherwise = {}) {
    const Value* v = find(key);
    if (v == nullptr) return otherwise;
    need(v->kind() == Value::Kind::Str, key, "text");
    return v->as_text();
  }
  std::string units() {
    const Value* v = find("units");
    units_missing_ = v == nullptr;
    if (units_missing_) return {};          // done says so, after a word that may be meant for it
    need(v->kind() == Value::Kind::Str, "units", "text");
    return v->as_text();
  }
  std::optional<double> number(const char* key) {
    const Value* v = find(key);
    if (v == nullptr) return std::nullopt;
    if (v->kind() == Value::Kind::Int) {
      const auto x = static_cast<double>(v->as_int());
      need(exact_as<double>(v->as_int()), key, "a number that float64 holds exactly");
      return x;
    }
    need(v->kind() == Value::Kind::Float, key, "a number");
    return v->as_float();
  }
  std::optional<std::int64_t> whole(const char* key) {
    const Value* v = find(key);
    if (v == nullptr) return std::nullopt;
    need(v->kind() == Value::Kind::Int, key, "a whole number");
    return v->as_int();
  }
  Names list(const char* key) {
    const Value* v = find(key);
    if (v == nullptr) return {};
    if (v->kind() == Value::Kind::Str) return {v->as_text()};
    // An empty list has no type of its own.
    if (v->kind() == Value::Kind::Numbers && v->size() == 0) return {};
    need(v->kind() == Value::Kind::Strings, key, "a list of texts");
    return v->items();
  }
  std::optional<DType> dtype() {
    const std::string t = text("dtype");
    if (t.empty()) return std::nullopt;
    for (const DType known : {DType::Float32, DType::Float64, DType::Int64}) {
      if (t == dtype_name(known)) return known;
    }
    throw Error("", what_ + ": dtype is \"float32\", \"float64\" or \"int64\", not \"" + t + "\"", what_);
  }
  // advice: what to say of a word that is not known, besides those that are.
  void done(const std::string& advice = {}) const {
    for (const auto& [key, v] : d_) {
      if (std::find(known_.begin(), known_.end(), key) != known_.end()) continue;
      Names all = known_;
      std::sort(all.begin(), all.end());
      all.erase(std::unique(all.begin(), all.end()), all.end());
      throw Error("", what_ + ": \"" + key + "\" is none of " + listed(all) + advice, what_);
    }
    require(!units_missing_, what_ + ": units is missing. A number without units has \"1\"", what_);
  }

 private:
  void need(bool ok, const char* key, const char* kind) const {
    require(ok, what_ + ": " + key + " is " + kind, what_);
  }
  const Dict& d_;
  std::string what_;
  Names known_;
  bool units_missing_ = false;
};

struct Words {
  std::string long_name, description;
};

Words words(Entries& e, bool gamut1, const std::string& what) {
  Words w{e.text("long_name"), e.text("description")};
  require(!gamut1 || (w.long_name.empty() && w.description.empty()),
          what + ": gamut/1 has no place for a long_name or a description; gamut/2 has", what);
  return w;
}

// Along what the numbers of one name are given, and what they were made with.
struct Placed {
  std::string name;
  Names directions;                   // of a vector, one for each column
  Names fields;                       // the names of the columns in a file that has others than field() gives
  std::string frame, component;       // component: of one that is no vector
  std::map<std::string, std::string> made_with;

  std::size_t columns() const { return directions.empty() ? 1 : directions.size(); }
  // The name in the file of column c.  It shows a minus sign, for programs that read the name alone.
  std::string field(std::size_t c) const {
    if (directions.empty()) return name;
    if (!fields.empty()) return fields[c];
    return name + (directions[c][0] == '-' ? "_minus_" : "_") + ex::unsigned_direction(directions[c]);
  }
  const std::string& direction(std::size_t c) const { return directions.empty() ? component : directions[c]; }
};

// An input or a result, as the caller declared it: a vector is one.
struct Quantity : Placed {
  std::string units, role;            // role: of an input, "result", or empty
  std::string place = "row", mesh;    // or "node" or "cell"
  std::optional<DType> dtype;
  std::optional<double> lower, upper;
  Names axes;
  std::int64_t length = 0;            // of a gamut/1 array
  std::string of, statistic, method, with_respect_to, axis, run_group;
  std::optional<double> q;
  Words shown;

  bool input() const { return !role.empty() && role != "result"; }
};

struct DeclaredMesh {
  std::string name, units, varies;
  std::string group;                  // the label of the rows whose categories each have one shape
  std::string frame;                  // that its points are in, and the names of their coordinates there
  Names coordinates;
  std::optional<DType> dtype;         // of its points, in gamut/1
  std::string positions;              // the vector that has its points, in a study that runs are added to
  Words shown;
};

struct LabelGiven {
  std::string name, role;
  Names categories;
  std::string mesh, place;            // of a mesh label
  Words shown;
  bool on_mesh() const { return !place.empty(); }
};

struct ConstantGiven : Placed {
  std::string units;
  DType dtype = DType::Float64;
  std::vector<double> real;           // one for each column
  std::vector<std::int64_t> whole;
  Words shown;
};

// A frame, its parts as they are stored: ex::kSameAsParent for what is that of the parent.
struct FrameGiven {
  ex::Frame frame;
  std::vector<ConstantGiven> fixed;   // the vectors that it was given as numbers
  Words shown;
};

struct AxisGiven {
  std::string name, units;
  std::vector<double> coordinates;
  Names labels;
  std::int64_t length = -1;           // of an index axis
  Words shown;
  std::int64_t size() const {
    return length >= 0 ? length : static_cast<std::int64_t>(labels.empty() ? coordinates.size() : labels.size());
  }
};

// --- Meshes and runs ----------------------------------------------------------------

// What lies on a mesh by name: numbers, or the categories of a mesh label.
struct OnMesh {
  std::string place, name;
  Numbers values;
  std::optional<Names> texts;
};

struct Shaped {
  std::int64_t n_points = 0, n_cells = 0;
  int dimensions = 0;
  Numbers points;
  std::vector<std::int64_t> point_ids, cell_ids;
  std::vector<std::uint8_t> types;
  std::vector<std::int64_t> offsets, connectivity;    // from 0
  std::vector<OnMesh> data;
  std::optional<std::int64_t> shape_id;
  bool with_units = false;         // it says them, as one from a study does
  std::optional<DType> stored;     // of its points, where it was read from a file that runs are added to
  std::uint8_t none = ex::kPresent;   // or why the run has no mesh, and this no points
  // Where its arrays are when it has only its counts: among the runs that are kept, or a shape of the
  // study that runs are added to.
  std::optional<Kept> kept;
  std::optional<std::size_t> of_base;
  std::int64_t corners = 0;           // then the length of the connectivity
  std::int64_t n_corners() const { return kept || of_base ? corners : static_cast<std::int64_t>(connectivity.size()); }

  std::int64_t sites(const std::string& place) const { return place == "cell" ? n_cells : n_points; }
  std::vector<std::int64_t> node_ids() const {
    std::vector<std::int64_t> out;
    out.reserve(connectivity.size());
    for (const std::int64_t p : connectivity) out.push_back(point_ids[static_cast<std::size_t>(p)]);
    return out;
  }
  bool same_cells(const Shaped& o) const {
    return n_points == o.n_points && dimensions == o.dimensions && types == o.types && offsets == o.offsets &&
           connectivity == o.connectivity && point_ids == o.point_ids && cell_ids == o.cell_ids;
  }
  bool same_points(const Shaped& o) const {
    if (n_points != o.n_points || dimensions != o.dimensions) return false;
    if (o.stored == DType::Float32) {   // as the file would round these
      for (std::size_t i = 0; i < points.size(); ++i) {
        if (static_cast<float>(points.real(i)) != static_cast<float>(o.points.real(i))) return false;
      }
      return true;
    }
    if (points.dtype == o.points.dtype) return points.bytes == o.points.bytes;
    for (std::size_t i = 0; i < points.size(); ++i) {
      if (points.real(i) != o.points.real(i)) return false;
    }
    return true;
  }
};

using ShapedPtr = std::shared_ptr<Shaped>;

// Why some values are missing, as the caller says it: a code for each, or one for all that are NaN.
struct Why {
  Shape shape;
  std::vector<std::uint8_t> codes;
  std::optional<std::uint8_t> each;
};

// A value of a run, or why it has none.
struct Given {
  Numbers values;
  std::uint8_t reason = ex::kPresent;
  std::vector<std::uint8_t> codes;    // or why some are missing
  std::optional<Kept> kept;           // where both are when they are not here
};

struct Run {
  std::map<std::string, std::shared_ptr<Given>> values;   // by quantity
  std::map<std::string, Why> reasons;
  std::map<std::string, std::uint64_t> unstated;          // missing values without a reason, how many
  std::map<std::string, std::pair<std::uint8_t, bool>> stated;   // the one reason for all NaN, and whether there was any
  std::map<std::string, std::string> labels;
  std::map<std::string, ShapedPtr> meshes;                // what the run brought
  std::optional<std::int64_t> id;
};

ShapedPtr shaped(std::int64_t first, const DeclaredMesh& declared, const char* units, std::int64_t n_points, int dimensions, int dtype,
                 const void* points, const std::int64_t* point_ids, std::int64_t n_cells, const std::uint8_t* types,
                 const std::int64_t* offsets, std::int64_t n_corners, const std::int64_t* connectivity,
                 const std::int64_t* cell_ids) {
  const std::string& mesh = declared.name;
  const auto need = [&](bool ok, const std::string& what) { require(ok, mesh + ": " + what, mesh); };
  need(given(units).empty() || given(units) == declared.units,
       "its points are in " + given(units) + ", and it is declared in " + declared.units + ". Convert the points and "
       "say so with mesh.units = \"" + declared.units + "\", or declare the mesh in " + given(units));
  need(n_points >= 0 && n_cells >= 0 && n_corners >= 0, "a negative count");
  need(dimensions >= 1 && dimensions <= 3, "a point has 1, 2 or 3 coordinates, not " + std::to_string(dimensions));
  auto out = std::make_shared<Shaped>();
  out->n_points = n_points;
  out->n_cells = n_cells;
  out->dimensions = dimensions;
  out->with_units = !given(units).empty();
  out->points = numbers(dtype, {n_points, dimensions}, points, mesh);
  need(out->points.dtype != DType::Int64, "points are float32 or float64");
  for (std::size_t i = 0; i < out->points.size(); ++i) {
    if (std::isfinite(out->points.real(i))) continue;
    need(false, "point " + std::to_string(static_cast<std::int64_t>(i) / dimensions + first) +
                    " has a coordinate that is NaN or infinite");
  }
  const auto ids = [&](const std::int64_t* given_ids, std::int64_t n, const char* what) {
    std::vector<std::int64_t> v(static_cast<std::size_t>(n));
    if (given_ids == nullptr) {
      std::iota(v.begin(), v.end(), std::int64_t{0});
      return v;
    }
    v.assign(given_ids, given_ids + n);
    std::vector<std::int64_t> sorted = v;
    std::sort(sorted.begin(), sorted.end());
    const auto twice = std::adjacent_find(sorted.begin(), sorted.end());
    need(twice == sorted.end(), std::string("two ") + what + " have the ID " +
                                    (twice == sorted.end() ? "" : std::to_string(*twice)));
    need(sorted.empty() || sorted.front() >= 0, std::string("the ID of ") + what + " is not negative");
    return v;
  };
  out->point_ids = ids(point_ids, n_points, "points");
  out->cell_ids = ids(cell_ids, n_cells, "cells");
  if (n_cells == 0) {
    need(n_corners == 0, "there are points of cells and no cells");
    out->offsets = {0};
    return out;
  }
  need(types != nullptr && offsets != nullptr && (n_corners == 0 || connectivity != nullptr), "a cell array is NULL");
  out->types.assign(types, types + n_cells);
  out->offsets.assign(offsets, offsets + n_cells + 1);
  out->connectivity.assign(connectivity, connectivity + n_corners);
  for (std::int64_t& v : out->offsets) v -= first;
  for (std::int64_t& v : out->connectivity) v -= first;
  need(out->offsets.front() == 0 && out->offsets.back() == n_corners &&
           std::is_sorted(out->offsets.begin(), out->offsets.end()),
       "the cell offsets say where each cell starts, from " + std::to_string(first) + " on, and last where the last "
       "one ends, " + std::to_string(n_corners + first) + " here");
  for (const std::int64_t p : out->connectivity) {
    if (p >= 0 && p < n_points) continue;
    need(false, "a cell names the point " + std::to_string(p + first) + ", and the mesh has " +
                                     std::to_string(n_points) + " (counting from " + std::to_string(first) + ")");
  }
  for (std::size_t k = 0; k < out->types.size(); ++k) {
    // A positive count is exact; a negative one is the least that a cell of the type has.
    const int type = out->types[k], has = nodes_of_type(type);
    const std::int64_t got = out->offsets[k + 1] - out->offsets[k];
    if (has > 0 ? got == has : has < 0 && got >= -has) continue;
    const std::string cell = "cell " + std::to_string(static_cast<std::int64_t>(k) + first);
    need(has != 0, cell + " has the VTK type " + std::to_string(type) + ", which is not known");
    need(false, cell + " has " + std::to_string(got) + " points, and VTK type " + std::to_string(type) + " has " +
             (has > 0 ? std::to_string(has) : "at least " + std::to_string(-has)));
  }
  return out;
}

template <class F>
void with(gamut_exchange* x, F f) {
  call([&](gamut_error* e) { return f(x, e); });
}

}  // namespace

// --- The writer ------------------------------------------------------------------------

// The gamut/2 study that runs are added to.  Its new version is written beside it, and takes its place
// when it is whole.
struct Extended {
  gamut_exchange* x = nullptr;
  std::unique_ptr<AppendSession> session;   // no other program adds to it meanwhile
  std::int64_t rows = 0;
  bool counted = true;                      // its rows have the IDs 0, 1, 2 and so on
  std::vector<std::int64_t> prior_ids;       // custom IDs after the base is closed for replacement
  std::set<std::string> plain;              // meshes whose shapes have the IDs of their rows
  bool written = false;                     // the new version is there, and only has to take the place
  bool tried = false;                       // the first run was joined to it for a trial

  Extended() = default;
  Extended(const Extended&) = delete;
  Extended& operator=(const Extended&) = delete;
  ~Extended() { gamut_exchange_release(x); }
  const ex::Study& study() const { return x->study; }
  void release() {
    gamut_exchange_release(x);
    x = nullptr;
  }
};

// Of the directions of a vector: "-z" has the place of z.
struct ByDirection {
  bool operator()(const std::string& a, const std::string& b) const { return ex::unsigned_direction(a) < ex::unsigned_direction(b); }
};

struct gamut_writer {
  std::string path;                   // as given, for messages
  std::string target;                 // the same, wherever the program goes meanwhile
  bool gamut1 = false;
  std::int64_t first = 0;
  enum class State { Declaring, Runs, Columns, Finished, Stopped } state = State::Declaring;

  std::map<std::string, std::string> texts;
  Dict notes;
  std::vector<Quantity> quantities;
  std::vector<DeclaredMesh> meshes;
  std::vector<LabelGiven> labels;
  std::vector<ConstantGiven> constants;
  std::vector<AxisGiven> axes;
  std::vector<FrameGiven> frames;
  struct Said {
    std::string kind, name;
    Dict entries;
  };
  std::vector<Said> said;             // gamut/2: the declarations as they were given, for the runs that are kept

  // Run by run.
  std::optional<Run> run;             // begun and not added
  std::vector<Run> runs;              // gamut/2: all of them; gamut/1 has them in its file
  std::unique_ptr<RunLog> log;        // gamut/2: where they are kept until the study is finished
  bool taken = false;                 // `log` has runs of another program that are not in `runs` yet
  bool reported = false;              // an explicit close already reported the failed save
  std::unique_ptr<Extended> base;     // gamut/2: the study that they are added to
  std::int64_t added = 0;
  std::set<std::int64_t> ids;
  std::map<std::string, ShapedPtr> known;                      // the first of each mesh
  std::map<std::string, std::map<std::string, ShapedPtr>> shapes;   // those that several runs share, as shape_key says
  std::set<std::string> told;         // what was remarked on, once each
  std::map<std::string, std::uint64_t> unstated;   // missing values without a reason, by result
  std::int64_t first_unstated = -1;   // the first run that had one
  std::map<std::string, std::pair<std::uint8_t, bool>> stated;   // one reason for all NaN, and whether any run had one
  std::map<std::string, DType> types;  // gamut/1: that of a result's first values
  gamut_file* file = nullptr;         // gamut/1
  bool added_to = false;              // `file` had a study before this writer
  bool lent = false;                  // `file` is the caller's
  bool mesh_stored = false;

  // By column.
  std::optional<std::vector<std::int64_t>> rows;
  gamut_exchange* columns = nullptr;
  bool borrowed = false;              // `columns` is the caller's
  struct Column {
    enum class What { Mesh, Quantity } what = What::Quantity;
    DeclaredMesh mesh;
    std::string positions;
    bool reference = true;            // the shape of a mesh with positions is one to compare with
    int dimensions = 0;
    std::vector<std::int64_t> shape_ids, shape_of_row, n_points, n_cells;
    std::int64_t n_corners = 0, given = 0;
    bool open = false;                // the builder has it begun
    ShapedPtr one;                    // its cells, of all shapes
    Quantity quantity;
    DType dtype = DType::Float64;
    std::vector<std::int64_t> row;    // the shape of one row, without the rows
    std::int64_t values = 0, rows = 0;
    std::optional<std::uint8_t> each;   // why those that are NaN are missing
    std::uint64_t unstated = 0;         // those that say nothing of it
    bool missing = false;               // whether any value was missing so far
    std::vector<ex::QuantitySupply> others;   // the components after the first, which is the pending one
    std::optional<ex::Before> before;
  };
  std::optional<Column> column;
  std::set<std::string> labeled;
  // In a file that runs are added to: the vectors whose fields have names of their own, by direction.
  std::map<std::string, std::map<std::string, std::string, ByDirection>> vectors;
  std::map<std::string, std::string> brought;   // fields that this run's mesh has from a study, and from where
  std::set<std::string> rounded;      // float64 values that this run gave for a float32 of the file

  gamut_writer() = default;
  gamut_writer(const gamut_writer&) = delete;
  gamut_writer& operator=(const gamut_writer&) = delete;
  ~gamut_writer() {
    release_columns();
    // One with runs stays, as an unfinished file; they are on the disk already.
    if (file != nullptr && !lent) gamut_abandon(file, added == 0 ? 1 : 0);
    if (log != nullptr && runs.empty() && !taken) {
      try {
        log->remove();
      } catch (const std::exception&) {
      }
    }
  }
  // The rows before the runs of this writer.
  std::int64_t before() const { return base == nullptr ? 0 : base->rows; }
  // Takes back the mesh or quantity that was begun, with all that it has added.
  void drop() {
    if (!column) return;
    if (column->open && column->what == Column::What::Mesh) columns->geometry.reset();
    if (column->open && column->what == Column::What::Quantity) columns->pending.reset();
    column->others.clear();
    // One that is not open has added nothing, and a caller's study can have grown since.
    if (column->open) column->before->restore(columns->study);
    column.reset();
  }
  void release_columns() {
    if (columns != nullptr) drop();
    if (!borrowed) gamut_exchange_release(columns);
    columns = nullptr;
  }
  // The rows of the columns, how many.
  std::int64_t n_rows() const {
    return static_cast<std::int64_t>(borrowed ? columns->study.rows.size() : rows->size());
  }
  std::vector<std::int64_t> row_ids() const {
    return borrowed ? std::vector<std::int64_t>(columns->study.rows.begin(), columns->study.rows.end()) : *rows;
  }

  const DeclaredMesh* mesh(const std::string& name) const {
    for (const DeclaredMesh& m : meshes) {
      if (m.name == name) return &m;
    }
    return nullptr;
  }
};

namespace {

std::string absolute(const std::string& path) {
  std::error_code failed;
  const auto whole = std::filesystem::absolute(std::filesystem::u8path(path), failed);
  return failed ? path : whole.u8string();
}

gamut_writer& of(gamut_writer* w) {
  require(w != nullptr, "the writer is NULL");
  return *w;
}

using State = gamut_writer::State;

void need_open(const gamut_writer& w) {
  require(w.state != State::Finished, w.path + " is finished");
  require(w.state != State::Stopped, w.path + " was given up");
}

void need_editable(const gamut_writer& w) {
  need_open(w);
  require(!w.base || !w.base->written, "the new version of \"" + w.path +
          "\" is ready for replacement. Try close again, then reopen the study to make further changes");
}

void need_declaring(const gamut_writer& w, const std::string& what) {
  need_open(w);
  require(w.state == State::Declaring, what + " is declared before the first run or column");
}

Names names_of(const gamut_writer& w) {
  Names out;
  for (const auto& m : w.meshes) out.push_back(m.name);
  return out;
}

// The mesh a caller means: the one there is, or the one named.
std::string mesh_in(const gamut_writer& w, const std::string& asked, const std::string& what) {
  const Names all = names_of(w);
  if (asked.empty()) {
    require(!all.empty(), what + " needs a mesh, and none is declared", what);
    require(all.size() == 1, what + ": say which mesh, " + listed(all, "or"), what);
    return all.front();
  }
  require(w.mesh(asked) != nullptr,
          what + ": \"" + asked + "\" is not declared as a mesh" +
              (all.empty() ? std::string() : "; the meshes are " + listed(all)),
          what);
  return asked;
}

void need_axes(const gamut_writer& w, const Quantity& q) {
  for (const std::string& a : q.axes) {
    require(std::any_of(w.axes.begin(), w.axes.end(), [&](const AxisGiven& x) { return x.name == a; }),
            q.name + ": the axis \"" + a + "\" is not declared", q.name);
  }
}

// What refuses frames for a study that has none.
void need_frames(const gamut_writer& w, const std::string& what, const std::string& name) {
  require(!w.gamut1, name + ": gamut/1 has no " + what + "; use format gamut/2", name);
}

// The place of a direction in a vector, whatever its sign: that of its column.
std::size_t place_of(const std::string& direction) {
  static const Names order = {"r", "theta", "x", "y", "z"};
  return static_cast<std::size_t>(std::find(order.begin(), order.end(), ex::unsigned_direction(direction)) - order.begin());
}

// Reads what a declaration says of directions, a frame and reference values.  field: its values are on a mesh.
void placed_in(const gamut_writer& w, Entries& e, Placed& q, bool field) {
  const std::string& name = q.name;
  const bool several = e.find("vector") != nullptr;
  if (several) q.directions = e.list("vector");
  if (e.find("frame") != nullptr || e.find("component") != nullptr) need_frames(w, "frames", name);
  q.frame = e.text("frame");
  q.component = e.text("component");
  if (const Value* v = e.find("reference_values")) {
    need_frames(w, "reference values", name);
    require(v->kind() == Value::Kind::Dict,
            name + ": reference_values gives the name of each by a word of yours, as {\"area\": \"sref\"}", name);
    for (const auto& [word, of] : v->as_dict()) {
      if (of.kind() == Value::Kind::Null) continue;
      require(!word.empty(), name + ": a reference value has an empty word; say what it is, such as \"area\"", name);
      require(of.kind() == Value::Kind::Str,
              name + ": the reference value " + word + " is the name of a constant or of a quantity with one value per row, and no "
                     "number; declare the number in constants and name it here", name);
      q.made_with[word] = of.as_text();
    }
  }
  require(!several || q.component.empty(), name + ": vector is for several directions and component for one; give one of the two", name);
  require(q.component.empty() || !q.frame.empty(), name + ": component is a direction of a frame; name the frame", name);
  require(q.frame.empty() || several || !q.component.empty(),
          name + ": a frame goes with the directions that the values are along in it, vector for several or component for one. What has no "
                 "direction, such as a pressure, names no frame", name);
  const bool describes = e.find("of") != nullptr;   // then the frame is that of the vector which it describes
  require(!several || field || !q.frame.empty() || describes,
          name + (w.gamut1 ? ": a vector is a field; say which mesh it is on, and at its nodes or cells"
                           : ": a vector that is not on a mesh needs the frame that its directions are of, which frames declares, if only by "
                             "a description; or use axes, with names such as \"x aft\". One on a mesh says which, and at its nodes or cells"), name);
  std::set<std::size_t> once;
  Names all = several ? q.directions : q.component.empty() ? Names() : Names{q.component};
  for (const std::string& d : all) {
    const std::size_t place = place_of(d);
    require(place < 5 && once.insert(place).second && !(w.gamut1 && (place < 2 || d[0] == '-')),
            name + (several ? ": vector lists its directions, each once, of " : ": component is one of ") +
                (w.gamut1 || (q.frame.empty() && w.frames.empty()) ? "\"x\", \"y\" and \"z\"" : "\"r\", \"theta\", \"x\", \"y\" and \"z\", with a minus sign for the opposite one, as \"-z\""),
            name);
    require(d[0] != '-' || !q.frame.empty() || describes, name + ": the direction " + d + " is one of a frame; name the frame", name);
    require(place > 1 || field, name + ": r and theta point another way at each place, so only a value on a mesh is along them", name);
  }
  require(!several || !all.empty(), name + ": vector lists its directions, as [\"x\", \"y\", \"z\"]", name);
  // Its columns are read in this order, whatever order they were given in.
  std::sort(all.begin(), all.end(), [](const std::string& a, const std::string& b) { return place_of(a) < place_of(b); });
  require(!several || all == q.directions, name + ": give the directions of a vector, and its columns, in the order " +
                                               (once.count(0) + once.count(1) == 0 ? "" : "r, theta, ") + "x, y, z, here " + listed(all), name);
}

// Reads a declaration of an input or result, in either way of writing.  The meshes
// and axes it names can be declared after it, so start looks for them.
Quantity quantity_in(const gamut_writer& w, const std::string& name, const Dict& d, bool input, bool by_column) {
  Entries e(d, name);
  Quantity q;
  q.name = name;
  q.units = e.units();
  q.dtype = e.dtype();
  q.mesh = e.text("mesh");
  const std::string at = e.text("at");
  if (!q.mesh.empty() || !at.empty()) {
    q.place = at.empty() ? "node" : place_in(at);
    require(!by_column || !q.mesh.empty(), name + ": at needs a mesh", name);
  }
  if (w.gamut1) {
    require(d.count("axes") == 0, name + ": gamut/1 has no axes; use format gamut/2" +
                                      std::string(input ? ", or give the length of an array" : ""), name);
  } else {
    q.axes = e.list("axes");
    if (by_column) need_axes(w, q);
  }
  placed_in(w, e, q, q.place != "row");
  q.shown = words(e, w.gamut1, name);
  const std::string role = input || by_column ? e.text("role") : "result";
  if (by_column) {
    require(role.empty() || role == "result" || role == "design" || role == "condition" || role == "time",
            name + ": role is \"result\", or for an input \"design\", \"condition\" or \"time\"", name);
  } else if (input) {
    require(role == "design" || role == "condition" || role == "time",
            name + (role.empty() ? ": say its role: \"design\" for what is built, \"time\", or \"condition\" for everything else that is set for the "
                                   "run, such as a speed, a mesh size or a seed"
                                 : ": the role of an input is \"design\", \"condition\" or \"time\", not \"" + role + "\"") +
                (w.gamut1 ? "" : ". A quantity that is neither input nor result is added by column, with add_quantity in a "
                                 "study that is created with its rows"), name);
  }
  q.role = role;
  const bool may_input = input || by_column, may_result = !input;
  if (may_input) {
    q.lower = e.number("lower");
    q.upper = e.number("upper");
    require(q.lower.has_value() == q.upper.has_value(), name + ": give both lower and upper, or neither", name);
    q.run_group = e.text("run_group");
    if (w.gamut1) {
      const auto length = e.whole("length");
      require(!length || *length >= 1, name + ": the length of an array is at least 1", name);
      q.length = length.value_or(0);
      require(q.place == "row", name + ": an input of gamut/1 is one value or an array per run, not a field; use "
                                       "format gamut/2", name);
      require(q.dtype != DType::Float32, name + ": gamut/1 stores an input as float64 or int64", name);
    }
  }
  if (may_result) {
    q.of = e.text("of");
    q.statistic = e.text("statistic");
    q.q = e.number("q");
    q.method = e.text("method");
    q.with_respect_to = e.text("with_respect_to");
    if (w.gamut1) q.axis = e.text("axis");
    require(q.axis.empty() || q.directions.empty(), name + ": axis is for one component; vector lists the directions", name);
    require(!w.gamut1 || q.dtype != DType::Int64, name + ": gamut/1 stores a result as float32 or float64", name);
  }
  e.done();
  require(!by_column || q.input() || (!q.lower && q.run_group.empty()),
          name + ": bounds and a run_group belong to an input; give its role", name);
  return q;
}

DeclaredMesh mesh_declared(const gamut_writer& w, const std::string& name, Entries& e) {
  DeclaredMesh m;
  m.name = name;
  m.units = e.units();
  m.varies = e.text("varies");
  require(m.varies.empty() || m.varies == "points" || m.varies == "mesh",
          name + ": varies is \"points\" or \"mesh\", or left out where every row has the same, not \"" + m.varies + "\"",
          name);
  m.group = e.text("group");
  require(m.group.empty() || !m.varies.empty(),
          name + " is one mesh for every row until varies says what differs, \"points\" or \"mesh\"; then " + m.group +
              " says which shape each row has", name);
  if (e.find("frame") != nullptr || e.find("coordinates") != nullptr) need_frames(w, "frames", name);
  m.frame = e.text("frame");
  m.coordinates = e.list("coordinates");
  require(m.coordinates.empty() || !m.frame.empty(), name + ": its coordinates are those of a frame; name the frame", name);
  m.dtype = e.dtype();
  require(m.dtype != DType::Int64 && (w.gamut1 || m.dtype != DType::Float32),
          name + (w.gamut1 ? ": the dtype of points is \"float32\" or \"float64\"" : ": gamut/2 stores points as float64"), name);
  m.shown = words(e, w.gamut1, name);
  return m;
}

LabelGiven label_in(const gamut_writer& w, const std::string& name, const Dict& d, bool on_mesh, bool by_column) {
  Entries e(d, name);
  LabelGiven l;
  l.name = name;
  l.categories = e.list("categories");
  if (on_mesh) {
    l.mesh = e.text("mesh");
    const std::string at = e.text("at");
    require(!at.empty(), name + ": say where its values are, at \"node\" or \"cell\"", name);
    l.place = place_in(at);
    require(!by_column || !l.mesh.empty(), name + ": say which mesh", name);
  } else {
    l.role = e.text("role", "categorical");
  }
  l.shown = words(e, w.gamut1, name);
  e.done();
  std::set<std::string> once;
  for (const std::string& c : l.categories) {
    require(once.insert(c).second, name + ": the category \"" + c + "\" is listed twice", name);
  }
  return l;
}

// The numbers of a constant, one for each of its columns.
void take_numbers(ConstantGiven& c, const Value& v, bool gamut1) {
  const std::string& name = c.name;
  const auto kind = v.kind();
  Numbers n;
  if (kind == Value::Kind::Numbers) {
    require(!c.directions.empty(), name + ": value is one number. " +
                                       (gamut1 ? "Give several as constants of their own, or use format gamut/2, which takes a vector"
                                               : "Several are a vector: list its directions in vector, and name the frame that they are of"), name);
    n = numbers(static_cast<int>(v.dtype()), v.shape(), v.bytes().data(), name);
    require(n.shape == Shape{n64(c.columns())}, name + ": value needs " + std::to_string(c.columns()) + " numbers, along " +
                                                    listed(c.directions) + ", not " + shape_words(n.shape), name);
  } else {
    const bool whole = kind == Value::Kind::Int;
    require(whole || kind == Value::Kind::Float, name + ": value is a number", name);
    require(c.directions.empty(), name + ": value needs " + std::to_string(c.columns()) + " numbers, along " + listed(c.directions) +
                                      ", not one", name);
    n.dtype = whole ? DType::Int64 : DType::Float64;
    n.bytes.resize(8);
    const std::int64_t x = v.as_int();
    const double y = v.as_float();
    std::memcpy(n.bytes.data(), whole ? static_cast<const void*>(&x) : static_cast<const void*>(&y), 8);
  }
  need_fits(n, c.dtype, name);
  for (std::size_t i = 0; i < n.size(); ++i) {
    c.real.push_back(n.real(i));
    c.whole.push_back(n.dtype == DType::Int64 ? n.at<std::int64_t>(i)
                                              : static_cast<std::int64_t>(c.dtype == DType::Int64 ? n.real(i) : 0));
  }
}

ConstantGiven constant_in(const gamut_writer& w, const std::string& name, const Dict& d) {
  Entries e(d, name);
  ConstantGiven c;
  c.name = name;
  c.units = e.units();
  if (e.find("vector") != nullptr) need_frames(w, "constant that is a vector", name);
  placed_in(w, e, c, false);
  const Value* v = e.find("value");
  require(v != nullptr, name + ": value is missing", name);
  c.dtype = e.dtype().value_or(DType::Float64);
  c.shown = words(e, w.gamut1, name);
  e.done();
  take_numbers(c, *v, w.gamut1);
  return c;
}

const Names kXyz = {"x", "y", "z"};

// Reads the origin of a frame, or one of its axes, whose units are 1: the name of a vector, "same", or three numbers,
// which become a constant called `as`.
std::string frame_part(FrameGiven& f, const Value& v, const std::string& what, const std::string& as, bool origin) {
  const std::string& name = f.frame.name;
  const std::string whose = name + ": its " + what;
  if (v.kind() == Value::Kind::Str) {
    require(!v.as_text().empty(), whose + " is empty; leave it out where it is not known", name);
    return v.as_text() == "same" ? std::string(ex::kSameAsParent) : v.as_text();
  }
  const Value* given_numbers = &v;
  std::string units = origin ? "" : "1";
  if (v.kind() == Value::Kind::Dict) {
    Entries e(v.as_dict(), whose);
    given_numbers = e.find("value");
    units = e.text("units", units);
    e.done();
    require(given_numbers != nullptr, whose + " has no value", name);
  }
  const std::string& parent = f.frame.parent;
  require(given_numbers->kind() == Value::Kind::Numbers && given_numbers->shape() == Shape{3},
          whose + " is the name of a vector, \"same\", or three numbers, " +
              (origin ? "its position in " : "its direction in ") + parent +
              (origin ? " with their units" : ". An angle is turned into directions first: turned by a about y, x is [cos a, 0, -sin a] and z is [sin a, 0, cos a]"), name);
  require(!units.empty(), whose + " is three numbers without units; give them as {\"value\": [6.0, 0.0, 0.5], \"units\": \"m\"}", name);
  require(origin || units == "1", whose + " is a direction of length 1, whose units are \"1\" and not \"" + units + "\"", name);
  ConstantGiven c;
  c.name = as;
  c.units = units;
  c.directions = kXyz;
  c.frame = parent;
  take_numbers(c, *given_numbers, false);
  f.fixed.push_back(std::move(c));
  return as;
}

FrameGiven frame_in(const std::string& name, const Dict& d) {
  Entries e(d, name);
  FrameGiven f;
  f.frame.name = name;
  f.frame.parent = e.text("parent");
  f.frame.cylindrical_axis = e.text("cylindrical_axis");
  const Value *origin = e.find("origin"), *axes = e.find("axes");
  f.shown = words(e, false, name);
  require(d.count("handedness") == 0, name + ": every frame is right-handed, z along x cross y, so handedness is left out. Components that "
                                             "were measured along left-handed axes are given with a minus sign for the axis that is turned around, as in \"vector\": [\"x\", \"-y\", \"z\"]", name);
  e.done(". Axes are given as directions, not as angles or a matrix. A frame that is turned by a about y of its parent, by the "
         "right-hand rule, has x = [cos a, 0, -sin a] and z = [sin a, 0, cos a]");
  require((origin == nullptr && axes == nullptr) || !f.frame.parent.empty(),
          name + ": its origin and axes are given in another frame; name that as its parent", name);
  if (origin != nullptr) f.frame.origin = frame_part(f, *origin, "origin", name + "_origin", true);
  if (axes == nullptr) return f;
  require(axes->kind() == Value::Kind::Dict, name + ": axes gives the direction of each axis by its letter, as {\"x\": \"drag_direction\", "
                                                    "\"z\": \"lift_direction\"}", name);
  for (const auto& [axis, v] : axes->as_dict()) {
    const auto k = static_cast<std::size_t>(std::find(kXyz.begin(), kXyz.end(), axis) - kXyz.begin());
    require(k < 3, name + ": the axes of a frame are x, y and z, not \"" + axis + "\"", name);
    if (v.kind() == Value::Kind::Null) continue;
    f.frame.axes[k] = frame_part(f, v, axis + " axis", name + "_" + axis + "_axis", false);
  }
  return f;
}

AxisGiven axis_in(const std::string& name, const Dict& d) {
  Entries e(d, name);
  AxisGiven a;
  a.name = name;
  const Value* coordinates = e.find("coordinates");
  const Value* labels = e.find("labels");
  const auto length = e.whole("length");
  require((coordinates != nullptr) + (labels != nullptr) + length.has_value() == 1,
          name + ": an axis has coordinates, labels or a length, one of them", name);
  a.units = e.text("units");
  if (coordinates != nullptr) {
    require(!a.units.empty(), name + ": units is missing. A number without units has \"1\"", name);
    if (coordinates->kind() == Value::Kind::Int) a.coordinates = {static_cast<double>(coordinates->as_int())};
    else if (coordinates->kind() == Value::Kind::Float) a.coordinates = {coordinates->as_float()};
    else {
      require(coordinates->kind() == Value::Kind::Numbers && coordinates->shape().size() == 1,
              name + ": coordinates are a list of numbers", name);
      const Numbers n = numbers(static_cast<int>(coordinates->dtype()), coordinates->shape(),
                                coordinates->bytes().data(), name);
      need_fits(n, DType::Float64, name);
      for (std::size_t i = 0; i < n.size(); ++i) a.coordinates.push_back(n.real(i));
    }
  } else {
    require(a.units.empty(), name + ": only an axis of coordinates has units", name);
    if (labels != nullptr) a.labels = e.list("labels");
    if (length) {
      require(*length >= 0, name + ": length is not negative", name);
      a.length = *length;
    }
  }
  a.shown = words(e, false, name);
  e.done();
  return a;
}

const Quantity* quantity_named(const gamut_writer& w, const std::string& name) {
  for (const Quantity& q : w.quantities) {
    if (q.name == name) return &q;
  }
  return nullptr;
}

const LabelGiven* label_named(const gamut_writer& w, const std::string& name) {
  for (const LabelGiven& l : w.labels) {
    if (l.name == name) return &l;
  }
  return nullptr;
}

bool declared(const gamut_writer& w, const std::string& name) {
  return quantity_named(w, name) != nullptr || w.mesh(name) != nullptr || label_named(w, name) != nullptr ||
         std::any_of(w.constants.begin(), w.constants.end(), [&](const ConstantGiven& c) { return c.name == name; }) ||
         std::any_of(w.axes.begin(), w.axes.end(), [&](const AxisGiven& a) { return a.name == name; }) ||
         std::any_of(w.frames.begin(), w.frames.end(), [&](const FrameGiven& f) { return f.frame.name == name; });
}

const ConstantGiven* constant_named(const gamut_writer& w, const std::string& name) {
  for (const ConstantGiven& c : w.constants) {
    if (c.name == name) return &c;
  }
  return nullptr;
}

// What the vector `name` is to a frame, "the x axis of wind", or "".
std::string use_of(const ex::Frame& f, const std::string& name) {
  if (f.origin == name) return "the origin of " + f.name;
  for (std::size_t k = 0; k < 3; ++k) {
    if (f.axes[k] == name) return "the " + kXyz[k] + " axis of " + f.name;
  }
  return {};
}
std::string use_of(const gamut_writer& w, const std::string& name) {
  for (const FrameGiven& f : w.frames) {
    const std::string use = use_of(f.frame, name);
    if (!use.empty()) return use;
  }
  return {};
}

// The frame that something names is one of the study.
void need_frame(const gamut_writer& w, const std::string& frame, const std::string& what) {
  if (frame.empty()) return;
  Names all;
  if (w.columns != nullptr) {
    for (const ex::Frame& f : w.columns->study.frames) all.push_back(f.name);
  } else {
    for (const FrameGiven& f : w.frames) all.push_back(f.frame.name);
  }
  require(std::find(all.begin(), all.end(), frame) != all.end(),
          what + ": \"" + frame + "\" is not declared as a frame" +
              (all.empty() ? std::string("; declare it in frames, if only by a description") : "; the frames are " + listed(all)), what);
}

// The names of the coordinates of a mesh whose points have so many.
Names coordinates_of(const DeclaredMesh& m, int dimensions) {
  if (!m.coordinates.empty()) {
    require(n64(m.coordinates.size()) == dimensions, m.name + ": coordinates names " + listed(m.coordinates) + ", and its points have " +
                                                         std::to_string(dimensions), m.name);
    return m.coordinates;
  }
  require(m.frame.empty() || dimensions == 3, m.name + ": its points have " + std::to_string(dimensions) + (dimensions == 1 ? " coordinate" : " coordinates") +
                                                  "; say which of " + m.frame + " in coordinates, as [\"x\", \"z\"]", m.name);
  return Names(kXyz.begin(), kXyz.begin() + dimensions);
}

// What each column of `q` describes: the column of the same direction where its
// relation names a vector.
Names targets(const std::vector<Quantity>& all, const Quantity& q) {
  for (const Quantity& x : all) {
    if (x.name != q.of || x.directions.empty()) continue;
    require(x.directions == q.directions,
            q.name + ": " + q.of + " is a vector, so what describes it is one too, with the same directions in vector: " + listed(x.directions), q.name);
    Names out;
    for (std::size_t c = 0; c < x.columns(); ++c) out.push_back(x.field(c));
    return out;
  }
  return Names(q.columns(), q.of);
}

// The same among the quantities that a study has already.
Names targets(const ex::Study& study, const Quantity& q) {
  if (q.of.empty() || study.find_quantity(q.of) != nullptr) return Names(q.columns(), q.of);
  std::map<std::string, std::string> fields;
  for (const ex::Quantity& x : study.quantities) {
    if (x.component.vector == q.of) fields[x.component.axis] = x.name;
  }
  require(!fields.empty(), q.name + ": there is no \"" + q.of + "\" to describe; add it first", q.name);
  Names out;
  for (const std::string& d : q.directions) {
    if (fields.count(d) != 0) out.push_back(fields.at(d));
  }
  require(out.size() == fields.size() && out.size() == q.directions.size(),
          q.name + ": " + q.of + " is a vector, so what describes it is one too, with the same directions in vector", q.name);
  return out;
}

// A vector that describes another is in its frame, which it need not say again.
void take_frame(Quantity& q, const std::string& frame_of_target) {
  if (q.of.empty() || q.directions.empty() || !q.frame.empty()) return;
  q.frame = frame_of_target;
  require(!q.frame.empty() || q.place != "row", q.name + ": it describes " + q.of + ", which is no vector", q.name);
  require(!q.frame.empty() || std::none_of(q.directions.begin(), q.directions.end(), [](const std::string& d) { return d[0] == '-'; }),
          q.name + ": a direction with a minus sign is one of a frame, and " + q.of + " names none", q.name);
}

const char* or_null(const std::string& s) { return s.empty() ? nullptr : s.c_str(); }

std::vector<const char*> pointers(const Names& v) {
  std::vector<const char*> out;
  for (const std::string& s : v) out.push_back(s.c_str());
  return out;
}

// --- gamut/2: into the builder ------------------------------------------------------------

struct Options {
  gamut_exchange_options* o = nullptr;
  ~Options() { gamut_exchange_options_release(o); }
  void set(const char* key, const std::string& value) {
    if (o == nullptr) call([&](gamut_error* e) { return gamut_exchange_options_new(&o, e); });
    call([&](gamut_error* e) { return gamut_exchange_options_set(o, key, value.c_str(), e); });
  }
};

std::string text_of(const gamut_writer& w, const std::string& key) {
  const auto at = w.texts.find(key);
  return at == w.texts.end() ? std::string() : at->second;
}

std::int64_t whole_number(const std::string& text, const std::string& what) {
  char* end = nullptr;
  errno = 0;
  const long long v = std::strtoll(text.c_str(), &end, 10);
  require(!text.empty() && *end == '\0' && errno == 0, what + " is a whole number, not \"" + text + "\"");
  return v;
}

struct Builder {
  gamut_exchange* x = nullptr;
  ~Builder() { gamut_exchange_release(x); }
  gamut_exchange* release() {
    gamut_exchange* out = x;
    x = nullptr;
    return out;
  }
};

// A study to build: straight into its file, or in memory to check declarations.
void begin(const gamut_writer& w, Builder& b, bool to_file) {
  if (!to_file) {
    call([&](gamut_error* e) { return gamut_exchange_new(&b.x, e); });
    return;
  }
  Options o;
  if (w.texts.count("compression") != 0) o.set("compression", text_of(w, "compression"));
  call([&](gamut_error* e) { return gamut_exchange_new_at(w.target.c_str(), o.o, &b.x, e); });
}

void show(gamut_exchange* x, const std::string& name, const Words& w) {
  if (!w.long_name.empty()) {
    with(x, [&](auto* s, auto* e) { return gamut_exchange_set_long_name(s, name.c_str(), w.long_name.c_str(), e); });
  }
  if (!w.description.empty()) {
    with(x, [&](auto* s, auto* e) { return gamut_exchange_set_description(s, name.c_str(), w.description.c_str(), e); });
  }
}

void add_notes(const Dict& given, gamut_exchange* x);

void add_texts(const gamut_writer& w, gamut_exchange* x) {
  for (const auto& [key, value] : w.texts) {
    if (key == "compression" || key == "generalisation_group" || key == "revision" ||
        key == "parent_revision") {
      continue;
    }
    const char* to = key == "portion_marking" ? "marking" : key.c_str();
    with(x, [&, v = value](auto* s, auto* e) { return gamut_exchange_set_text(s, to, v.c_str(), e); });
  }
  const std::string revision = text_of(w, "revision"), parent = text_of(w, "parent_revision");
  require(parent.empty() || !revision.empty(), "a parent_revision goes with the revision of this study");
  if (!revision.empty()) {
    with(x, [&](auto* s, auto* e) {
      return gamut_exchange_set_revision(s, whole_number(revision, "revision"), parent.empty() ? 0 : 1,
                                         parent.empty() ? 0 : whole_number(parent, "parent_revision"), e);
    });
  }
  add_notes(w.notes, x);
}

void need_note(const std::string& key, const Value& v) {
  require(v.kind() != Value::Kind::Bool, "notes: " + key + " is true or false, and a note is text or a number; write it as text, "
                                                          "such as \"" + (v.as_bool() ? "yes" : "no") + "\"", key);
}

void add_notes(const Dict& given, gamut_exchange* x) {
  if (given.empty()) return;
  std::vector<gamut_exchange_note> notes;
  for (const auto& [key, v] : given) {
    need_note(key, v);
    gamut_exchange_note n{};
    n.key = key.c_str();
    n.kind = v.kind() == Value::Kind::Str     ? GAMUT_EXCHANGE_NOTE_TEXT
             : v.kind() == Value::Kind::Float ? GAMUT_EXCHANGE_NOTE_FLOAT64
                                              : GAMUT_EXCHANGE_NOTE_INT64;
    n.text = v.kind() == Value::Kind::Str ? v.as_text().c_str() : nullptr;
    n.integer = v.as_int();
    n.real = v.as_float();
    notes.push_back(n);
  }
  with(x, [&](auto* s, auto* e) { return gamut_exchange_set_notes(s, notes.data(), n64(notes.size()), e); });
}

void add_axes(const gamut_writer& w, gamut_exchange* x) {
  for (const AxisGiven& a : w.axes) {
    with(x, [&](auto* s, auto* e) {
      const char* name = a.name.c_str();
      if (a.length >= 0) return gamut_exchange_add_index_axis(s, name, a.length, e);
      if (a.units.empty()) {
        const auto p = pointers(a.labels);
        return gamut_exchange_add_label_axis(s, name, p.data(), n64(p.size()), e);
      }
      return gamut_exchange_add_coordinate_axis(s, name, a.units.c_str(), a.coordinates.data(),
                                                n64(a.coordinates.size()), e);
    });
    show(x, a.name, a.shown);
  }
}

// Along what column c is given, once it is there.
void place(gamut_exchange* x, const Placed& q, std::size_t c) {
  if (q.direction(c).empty()) return;
  with(x, [&](auto* s, auto* e) {
    return gamut_exchange_set_frame_component(s, q.field(c).c_str(), q.directions.empty() ? nullptr : q.name.c_str(),
                                              or_null(q.frame), q.direction(c).c_str(), e);
  });
}

// What it was made with, once all its columns are there, which have that in common.
void make_with(gamut_exchange* x, const Placed& q) {
  if (q.made_with.empty()) return;
  Names words, named;
  for (const auto& [word, name] : q.made_with) {
    words.push_back(word);
    named.push_back(name);
  }
  const auto p = pointers(words), of = pointers(named);
  with(x, [&](auto* s, auto* e) {
    return gamut_exchange_set_reference_values(s, q.name.c_str(), p.data(), of.data(), n64(p.size()), e);
  });
}

void add_constant(gamut_exchange* x, const ConstantGiven& c) {
  for (std::size_t i = 0; i < c.columns(); ++i) {
    const auto narrow = static_cast<float>(c.real[i]);
    const void* value = c.dtype == DType::Int64     ? static_cast<const void*>(&c.whole[i])
                        : c.dtype == DType::Float32 ? static_cast<const void*>(&narrow)
                                                    : static_cast<const void*>(&c.real[i]);
    with(x, [&](auto* s, auto* e) {
      return gamut_exchange_add_constant(s, c.field(i).c_str(), c.units.c_str(), static_cast<int>(c.dtype), value, e);
    });
    place(x, c, i);
    show(x, c.field(i), c.shown);
  }
  make_with(x, c);
}

void add_constants(const gamut_writer& w, gamut_exchange* x) {
  for (const ConstantGiven& c : w.constants) add_constant(x, c);
}

// Before what names one.  The vectors of a frame can follow it.
void add_frame(gamut_exchange* x, const FrameGiven& given_frame) {
  const ex::Frame& f = given_frame.frame;
  with(x, [&](auto* s, auto* e) {
    return gamut_exchange_add_frame(s, f.name.c_str(), or_null(f.parent), or_null(f.origin), or_null(f.axes[0]), or_null(f.axes[1]),
                                    or_null(f.axes[2]), or_null(f.cylindrical_axis), e);
  });
  show(x, f.name, given_frame.shown);
}

// In which frame the points of a mesh are, once it is there.
void place_mesh(gamut_exchange* x, const DeclaredMesh& m, int dimensions) {
  if (m.frame.empty()) return;
  const std::string names = ex::join_names(coordinates_of(m, dimensions));
  with(x, [&](auto* s, auto* e) {
    return gamut_exchange_set_support_frame(s, m.name.c_str(), m.frame.c_str(), names.c_str(), e);
  });
}

// Where the value i is, for a message: " in row 3, node 5".
using Where = std::function<std::string(std::size_t)>;

// What gamut/2 asks of the values it stores as `t`, asked when they are given and not
// once the study is written.  codes: why each is missing, or none.
void check_stored(const Numbers& v, const std::vector<std::uint8_t>& codes, DType t, const std::string& name,
                  const Where& where) {
  if (v.dtype != t) {
    Numbers stored;
    stored.dtype = t;
    stored.bytes = as(v, t);
    return check_stored(stored, codes, t, name, where);
  }
  v.visit([&](const auto* p, std::size_t n) {
    try {
      ex::check_value_block(p, codes.empty() ? nullptr : codes.data(), 0, n, name);
    } catch (const Error& refused) {
      // The first value it refuses, in the words of these calls.
      for (std::size_t i = 0; i < n; ++i) {
        const std::uint8_t code = codes.empty() ? static_cast<std::uint8_t>(ex::kPresent) : codes[i];
        try {
          ex::check_value(p[i], code, i, name);
        } catch (const Error&) {
          const std::string value = t == DType::Int64 ? std::to_string(static_cast<std::int64_t>(p[i]))
                                                      : format_f64(static_cast<double>(p[i]));
          throw Error(refused.rule(),
                      name + " holds " + value + where(i) +
                          (code > ex::kMaxReason ? ", with the reason code " + std::to_string(code) + ", which there is not"
                           : code == ex::kPresent ? ", which netCDF files use where nothing was written"
                           : t == DType::Int64 ? " and a reason why it is missing. Whole numbers are never missing; give its "
                                                 "dtype as float64"
                                               : " and a reason why it is missing. A missing value is NaN"),
                      name);
        }
      }
      throw;
    }
  });
}

// Why each value of a result is missing, or nothing where all are there.  A NaN says so without a reason,
// which `unstated` counts, unless the caller gave reasons for the values.
std::vector<std::uint8_t> codes_of(const Numbers& v, const Quantity& q, const Why* why, const Where& where,
                                   std::uint64_t& unstated) {
  const bool each_told = why != nullptr && !why->each;
  if (each_told) {
    require(why->shape == v.shape, q.name + ": its reasons are " + shape_words(why->shape) + " and its values " + shape_words(v.shape) +
                                       "; give one for each value, \"\" where there is one", q.name);
  }
  const std::uint8_t rest = why != nullptr && why->each ? *why->each : ex::kUnspecified;
  std::vector<std::uint8_t> out;
  v.visit([&](const auto* p, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
      const auto x = static_cast<double>(p[i]);
      const std::uint8_t code = each_told ? why->codes[i] : std::isnan(x) ? rest : std::uint8_t{ex::kPresent};
      if (!std::isfinite(x) && !(std::isnan(x) && code != ex::kPresent)) {
        throw Error("", q.name + " holds " + (std::isnan(x) ? "NaN" : "infinity") + where(i) +
                            (std::isnan(x) ? ", and its reasons have none there" : ". A result that is not there is NaN"), q.name);
      }
      if (code == ex::kPresent) continue;
      if (out.empty()) out.assign(n, ex::kPresent);
      out[i] = code;
      if (why == nullptr) ++unstated;
    }
  });
  return out;
}

// A missing value is NaN, which is not negative.
void check_deviations(const Numbers& v, const Quantity& q) {
  if (q.statistic != "std") return;
  v.visit([&](const auto* p, std::size_t n) { ex::check_deviations(p, n, q.name); });
}

// Everything of a quantity but its values and its relation.
void state(gamut_exchange* x, const Quantity& q, std::size_t c) {
  const std::string name = q.field(c);
  if (q.input()) {
    with(x, [&](auto* s, auto* e) {
      return gamut_exchange_declare_input(s, name.c_str(), q.role.c_str(), q.lower ? 1 : 0, q.lower.value_or(0),
                                          q.upper.value_or(0), e);
    });
  } else if (q.role == "result") {
    with(x, [&](auto* s, auto* e) { return gamut_exchange_declare_result(s, name.c_str(), 1, e); });
  }
  place(x, q, c);
  show(x, name, q.shown);
}

void relate(gamut_exchange* x, const Quantity& q, const Names& of_each) {
  if (q.of.empty() && q.statistic.empty() && !q.q && q.method.empty() && q.with_respect_to.empty()) return;
  for (std::size_t c = 0; c < q.columns(); ++c) {
    const std::string &of = of_each[c], name = q.field(c);
    with(x, [&](auto* s, auto* e) {
      return gamut_exchange_set_relation(s, name.c_str(), or_null(of), or_null(q.statistic), or_null(q.method),
                                         q.q ? 1 : 0, q.q.value_or(0), or_null(q.with_respect_to), e);
    });
  }
}

void group_runs(gamut_exchange* x, const Quantity& q) {
  if (q.run_group.empty()) return;
  with(x, [&](auto* s, auto* e) { return gamut_exchange_set_run_group(s, q.name.c_str(), q.run_group.c_str(), e); });
}

int association(const std::string& place) {
  return place == "row"    ? static_cast<int>(GAMUT_EXCHANGE_ROW_VALUES)
         : place == "node" ? static_cast<int>(GAMUT_EXCHANGE_SITE_VALUES)
                           : static_cast<int>(GAMUT_EXCHANGE_CELL_VALUES);
}

std::int64_t begin_values(gamut_exchange* x, const Quantity& q, std::size_t c, DType t) {
  const auto axes = pointers(q.axes);
  std::int64_t n = 0;
  with(x, [&](auto* s, auto* e) {
    return gamut_exchange_begin_typed_quantity(s, q.field(c).c_str(), q.units.c_str(), or_null(q.mesh), axes.data(),
                                               n64(axes.size()), static_cast<int>(t), association(q.place), &n, e);
  });
  return n;
}

void write_values(gamut_exchange* x, std::int64_t at, DType t, const std::vector<unsigned char>& bytes,
                  const std::vector<std::uint8_t>& reasons) {
  const std::int64_t n = n64(bytes.size() / dtype_size(t));
  if (n == 0) return;
  with(x, [&](auto* s, auto* e) {
    return gamut_exchange_write_typed_values(s, at, static_cast<int>(t), bytes.data(), n,
                                             reasons.empty() ? nullptr : reasons.data(), n64(reasons.size()), e);
  });
}

void finish_values(gamut_exchange* x) {
  with(x, [](auto* s, auto* e) { return gamut_exchange_finish_quantity(s, e); });
}

void set_cells(gamut_exchange* x, const std::string& mesh, const Shaped& m) {
  if (m.n_cells == 0) return;
  const auto nodes = m.node_ids();
  with(x, [&](auto* s, auto* e) {
    return gamut_exchange_set_cells(s, mesh.c_str(), m.cell_ids.data(), m.n_cells, m.types.data(), m.n_cells,
                                    m.offsets.data(), m.n_cells + 1, nodes.data(), n64(nodes.size()), e);
  });
}

void add_fixed(gamut_exchange* x, const DeclaredMesh& d, const Shaped& m, const std::string& positions = {},
               bool reference = true) {
  const auto bytes = as(m.points, DType::Float64);
  std::vector<double> points(bytes.size() / 8);
  if (!points.empty()) std::memcpy(points.data(), bytes.data(), bytes.size());
  with(x, [&](auto* s, auto* e) {
    if (!positions.empty()) {
      return gamut_exchange_add_position_field_support(s, d.name.c_str(), d.units.c_str(), m.dimensions,
                                                       m.point_ids.data(), m.n_points,
                                                       reference ? points.data() : nullptr,
                                                       reference ? n64(points.size()) : 0, positions.c_str(), e);
    }
    return gamut_exchange_add_support_nd(s, d.name.c_str(), d.units.c_str(), m.dimensions, m.point_ids.data(),
                                         m.n_points, points.data(), n64(points.size()), e);
  });
  set_cells(x, d.name, m);
}

void write_shape(gamut_exchange* x, std::int64_t id, const Shaped& m, bool whole) {
  if (m.none != ex::kPresent) {
    with(x, [&](auto* s, auto* e) { return gamut_exchange_write_no_instance(s, id, m.none, e); });
    return;
  }
  const auto bytes = as(m.points, DType::Float64);
  std::vector<double> points(bytes.size() / 8);
  if (!points.empty()) std::memcpy(points.data(), bytes.data(), bytes.size());
  const auto nodes = whole ? m.node_ids() : std::vector<std::int64_t>();
  const bool cells = whole && m.n_cells > 0;
  with(x, [&](auto* s, auto* e) {
    return gamut_exchange_write_instance(s, id, whole ? m.point_ids.data() : nullptr, whole ? m.n_points : 0,
                                         points.data(), n64(points.size()), cells ? m.cell_ids.data() : nullptr,
                                         cells ? m.types.data() : nullptr, cells ? m.n_cells : 0,
                                         cells ? m.offsets.data() : nullptr, cells ? m.n_cells + 1 : 0,
                                         cells ? nodes.data() : nullptr, cells ? n64(nodes.size()) : 0, e);
  });
}

void add_row_label(gamut_exchange* x, const LabelGiven& l, const Names& categories, const std::vector<std::int32_t>& codes) {
  const auto p = pointers(categories);
  with(x, [&](auto* s, auto* e) {
    return gamut_exchange_add_row_label(s, l.name.c_str(), l.role.c_str(), p.data(), n64(p.size()), GAMUT_INT32,
                                        codes.data(), n64(codes.size()), e);
  });
  show(x, l.name, l.shown);
}

// The codes of texts among categories, which grow by what is new.
std::int64_t code_of(Names& categories, std::map<std::string, std::int64_t>& at, const std::string& text) {
  if (at.size() < categories.size()) {
    for (std::size_t i = 0; i < categories.size(); ++i) at.emplace(categories[i], n64(i));
  }
  const auto found = at.find(text);
  if (found != at.end()) return found->second;
  const std::int64_t code = n64(categories.size());
  categories.push_back(text);
  at.emplace(text, code);
  return code;
}

void add_mesh_codes(gamut_exchange* x, const LabelGiven& l, const Names& categories, const std::vector<std::int64_t>& codes) {
  const auto p = pointers(categories);
  const bool narrow = std::all_of(codes.begin(), codes.end(), [](std::int64_t c) {
    return c > std::numeric_limits<std::int32_t>::min() + 1 && c <= std::numeric_limits<std::int32_t>::max();
  });
  const std::vector<std::int32_t> small(narrow ? codes.size() : 0);
  std::vector<std::int32_t> held = small;
  for (std::size_t i = 0; narrow && i < codes.size(); ++i) held[i] = static_cast<std::int32_t>(codes[i]);
  with(x, [&](auto* s, auto* e) {
    return gamut_exchange_add_mesh_label(
        s, l.name.c_str(), l.mesh.c_str(),
        l.place == "cell" ? static_cast<int>(GAMUT_EXCHANGE_CELL_DIMENSION) : static_cast<int>(GAMUT_EXCHANGE_SITE_DIMENSION),
        p.data(), n64(p.size()), narrow ? GAMUT_INT32 : GAMUT_INT64,
        narrow ? static_cast<const void*>(held.data()) : static_cast<const void*>(codes.data()), n64(codes.size()), e);
  });
  show(x, l.name, l.shown);
}

const OnMesh* on_mesh(const Shaped& m, const std::string& place, const std::string& name) {
  for (const OnMesh& o : m.data) {
    if (o.place == place && o.name == name) return &o;
  }
  return nullptr;
}

// The codes a mesh label has on one mesh, by its categories.
std::vector<std::int64_t> mesh_label_codes(const LabelGiven& l, const Shaped& m, Names& categories,
                                           std::map<std::string, std::int64_t>& at) {
  if (m.none != ex::kPresent) return {};
  const OnMesh& o = *on_mesh(m, l.place, l.name);
  std::vector<std::int64_t> out;
  if (o.texts) {
    for (const std::string& t : *o.texts) out.push_back(code_of(categories, at, t));
  } else {
    for (std::size_t i = 0; i < o.values.size(); ++i) out.push_back(o.values.at<std::int64_t>(i));
  }
  return out;
}

// How many values one row of a component of `q` has in this run.
std::size_t values_in(const gamut_writer& w, const Quantity& q, const Run& r,
                      const std::map<std::string, ShapedPtr>& known) {
  std::size_t n = 1;
  for (const std::string& a : q.axes) {
    for (const AxisGiven& x : w.axes) {
      if (x.name == a) n *= static_cast<std::size_t>(x.size());
    }
  }
  if (q.mesh.empty()) return n;
  const auto own = r.meshes.find(q.mesh);
  const Shaped& m = own != r.meshes.end() ? *own->second : *known.at(q.mesh);
  return n * static_cast<std::size_t>(m.sites(q.place));
}

// What names a shape that several runs can have: its member of the group, or the ID that the caller gave.
// A gamut/1 file knows the shapes of its members itself.
std::optional<std::string> shape_key(const gamut_writer& w, const DeclaredMesh& d, const Shaped& m, const Run& r) {
  if (w.gamut1) return std::nullopt;
  if (!d.group.empty()) return r.labels.at(d.group);
  return m.shape_id ? std::optional<std::string>(std::to_string(*m.shape_id)) : std::nullopt;
}

// Whether something is declared in the cells of this mesh.
bool in_cells(const gamut_writer& w, const std::string& mesh) {
  return std::any_of(w.quantities.begin(), w.quantities.end(),
                     [&](const Quantity& q) { return q.mesh == mesh && q.place == "cell"; }) ||
         std::any_of(w.labels.begin(), w.labels.end(), [&](const LabelGiven& l) { return l.mesh == mesh && l.place == "cell"; });
}

// --- Runs that are kept, and a study that runs are added to ---------------------------------

// Arrays of fewer bytes stay in memory as well.
const std::uint64_t kWorthKeeping = 4096;
// Where the values and the meshes of a run are kept, by their addresses.
using Places = std::map<const void*, Kept>;

// The records of a RunLog.
enum Record : std::uint64_t { kDeclared = 1, kRun = 2, kNotes = 3, kPublishing = 4 };
// How a run has a mesh: with its arrays, or as a shape that is known by its key.
enum : std::uint64_t { kWithArrays = 1, kKnownShape = 2 };

struct Put {
  RunLog& log;

  void number(std::uint64_t v) const { log.put(&v, sizeof v); }
  void real(double v) const { log.put(&v, sizeof v); }
  void text(const std::string& s) const {
    number(s.size());
    log.put(s.data(), s.size());
  }
  template <class T>
  void array(const std::vector<T>& v) const {
    number(v.size());
    log.put(v.data(), v.size() * sizeof(T));
  }
  void texts(const Names& v) const {
    number(v.size());
    for (const std::string& s : v) text(s);
  }
  void numbers(const Numbers& v) const {
    number(static_cast<std::uint64_t>(v.dtype));
    array(v.shape);
    array(v.bytes);
  }
  void dict(const Dict& d) const {
    number(d.size());
    for (const auto& [key, v] : d) {
      text(key);
      value(v);
    }
  }
  void value(const Value& v) const {
    number(static_cast<std::uint64_t>(v.kind()));
    switch (v.kind()) {
      case Value::Kind::Null: break;
      case Value::Kind::Bool: number(v.as_bool() ? 1 : 0); break;
      case Value::Kind::Int: number(static_cast<std::uint64_t>(v.as_int())); break;
      case Value::Kind::Float: real(v.as_float()); break;
      case Value::Kind::Str: text(v.as_text()); break;
      case Value::Kind::Numbers:
        number(static_cast<std::uint64_t>(v.dtype()));
        array(v.shape());
        array(v.bytes());
        break;
      case Value::Kind::Strings:
        array(v.shape());
        texts(v.items());
        break;
      case Value::Kind::Dict: dict(v.as_dict()); break;
    }
  }
  void given_value(const Given& v) const {
    number(v.reason);
    numbers(v.values);
    array(v.codes);
  }
  // points_only: of a mesh whose cells and labels are those of the first.
  void shaped(const Shaped& m, const std::vector<const OnMesh*>& labels, bool points_only) const {
    number(static_cast<std::uint64_t>(m.n_points));
    number(static_cast<std::uint64_t>(m.n_cells));
    number(static_cast<std::uint64_t>(m.dimensions));
    number(m.none);
    number(m.shape_id ? 1 : 0);
    number(static_cast<std::uint64_t>(m.shape_id.value_or(0)));
    numbers(m.points);
    number(points_only ? 0 : 1);
    if (points_only) return;
    array(m.point_ids);
    array(m.cell_ids);
    array(m.types);
    array(m.offsets);
    array(m.connectivity);
    number(labels.size());
    for (const OnMesh* o : labels) {
      text(o->place);
      text(o->name);
      numbers(o->values);
      number(o->texts ? 1 : 0);
      if (o->texts) texts(*o->texts);
    }
  }
};

struct Take {
  const std::vector<unsigned char>& bytes;
  std::size_t at = 0;

  const unsigned char* some(std::uint64_t n) {
    require(n <= bytes.size() - at, "the runs that were kept cannot be read back");
    const unsigned char* p = bytes.data() + at;
    at += static_cast<std::size_t>(n);
    return p;
  }
  template <class T>
  T plain_one() {
    T v;
    std::memcpy(&v, some(sizeof v), sizeof v);
    return v;
  }
  std::uint64_t number() { return plain_one<std::uint64_t>(); }
  std::int64_t whole() { return static_cast<std::int64_t>(number()); }
  // A count of things of at least one byte each.
  std::size_t count() {
    const std::uint64_t n = number();
    require(n <= bytes.size() - at, "the runs that were kept cannot be read back");
    return static_cast<std::size_t>(n);
  }
  std::string text() {
    const std::size_t n = count();
    const unsigned char* p = some(n);
    return std::string(reinterpret_cast<const char*>(p), n);
  }
  template <class T>
  std::vector<T> array() {
    const std::size_t n = count();
    std::vector<T> out(n);
    require(n <= bytes.size() / sizeof(T), "the runs that were kept cannot be read back");
    const unsigned char* p = some(n * sizeof(T));
    if (n > 0) std::memcpy(out.data(), p, n * sizeof(T));
    return out;
  }
  Names texts() {
    Names out(count());
    for (std::string& s : out) s = text();
    return out;
  }
  DType dtype() {
    DType t = DType::Float64;
    require(dtype_from_int(static_cast<int>(number()), &t), "the runs that were kept cannot be read back");
    return t;
  }
  Numbers numbers() {
    Numbers v;
    v.dtype = dtype();
    v.shape = array<std::int64_t>();
    v.bytes = array<unsigned char>();
    return v;
  }
  Dict dict() {
    Dict out;
    for (std::size_t n = count(); n > 0; --n) {
      std::string key = text();
      out[key] = value();
    }
    return out;
  }
  Value value() {
    switch (static_cast<Value::Kind>(number())) {
      case Value::Kind::Null: return Value::null();
      case Value::Kind::Bool: return Value::boolean(number() != 0);
      case Value::Kind::Int: return Value::integer(whole());
      case Value::Kind::Float: return Value::real(plain_one<double>());
      case Value::Kind::Str: return Value::text(text());
      case Value::Kind::Numbers: {
        const DType t = dtype();
        auto shape = array<std::int64_t>();
        return Value::numbers(t, std::move(shape), array<unsigned char>());
      }
      case Value::Kind::Strings: {
        auto shape = array<std::int64_t>();
        return Value::strings(std::move(shape), texts());
      }
      case Value::Kind::Dict: return Value::dict(dict());
    }
    throw Error("", "the runs that were kept cannot be read back");
  }
  std::shared_ptr<Given> given_value() {
    auto v = std::make_shared<Given>();
    v->reason = static_cast<std::uint8_t>(number());
    v->values = numbers();
    v->codes = array<std::uint8_t>();
    return v;
  }
  ShapedPtr shaped() {
    auto m = std::make_shared<Shaped>();
    m->n_points = whole();
    m->n_cells = whole();
    m->dimensions = static_cast<int>(number());
    m->none = static_cast<std::uint8_t>(number());
    const bool has_id = number() != 0;
    const std::int64_t id = whole();
    if (has_id) m->shape_id = id;
    m->points = numbers();
    if (number() == 0) return m;
    m->point_ids = array<std::int64_t>();
    m->cell_ids = array<std::int64_t>();
    m->types = array<std::uint8_t>();
    m->offsets = array<std::int64_t>();
    m->connectivity = array<std::int64_t>();
    for (std::size_t n = count(); n > 0; --n) {
      OnMesh o;
      o.place = text();
      o.name = text();
      o.values = numbers();
      if (number() != 0) o.texts = texts();
      m->data.push_back(std::move(o));
    }
    return m;
  }
};

// The mesh `s` of a study as a run gives it: of a catalog the shape k, or without k what all its shapes share.
ShapedPtr shaped_of(const ex::Study& study, const ex::Support& s, std::optional<std::size_t> k) {
  auto m = std::make_shared<Shaped>();
  m->dimensions = static_cast<int>(s.dimensions);
  m->offsets = {0};
  if (s.changing() && !k) return m;
  if (k && !s.reasons.empty()) m->none = s.reasons[*k];
  ex::Segment sites{0, s.site_ids.size()}, cells{0, s.cells ? s.cells->ids.size() : 0};
  if (s.changing()) {
    sites = ex::instance_sites(s, *k);
    cells = s.cells ? ex::instance_cells(s, *k) : ex::Segment{0, 0};
  }
  const auto part = [](const auto& all, std::size_t first, std::size_t n) {
    typename std::decay_t<decltype(all)>::Vector out(n);
    if (n > 0) all.read(first, n, out.data());
    return out;
  };
  m->n_points = n64(sites.count);
  m->n_cells = n64(cells.count);
  m->point_ids = part(s.site_ids, sites.first, sites.count);
  if (s.one_shape() || k) {
    const std::size_t first = s.moving() ? *k * sites.count : sites.first;
    const auto points = part(s.points, first * s.dimensions, sites.count * s.dimensions);
    m->points = numbers(GAMUT_FLOAT64, {m->n_points, m->dimensions}, points.data(), s.name);
  }
  if (cells.count > 0) {
    m->cell_ids = part(s.cells->ids, cells.first, cells.count);
    m->types = part(s.cells->types, cells.first, cells.count);
    m->offsets = part(s.cells->offsets, cells.first, cells.count + 1);
    const std::int64_t first = m->offsets.front();
    for (std::int64_t& v : m->offsets) v -= first;
    m->connectivity = part(s.cells->node_ids, static_cast<std::size_t>(first), static_cast<std::size_t>(m->offsets.back()));
    std::unordered_map<std::int64_t, std::int64_t> position;
    for (std::size_t i = 0; i < m->point_ids.size(); ++i) position.emplace(m->point_ids[i], n64(i));
    for (std::int64_t& p : m->connectivity) p = position.at(p);
  }
  for (const ex::MeshLabel& l : study.mesh_labels) {
    if (l.support != s.name) continue;
    const bool cell = l.association == ex::Association::Cell;
    const ex::Segment& on = cell ? cells : sites;
    OnMesh o{cell ? "cell" : "node", l.name, {}, std::nullopt};
    const auto codes = part(l.codes, on.first, on.count);
    if (l.categories.empty()) {
      o.values = numbers(GAMUT_INT64, {n64(codes.size())}, codes.data(), l.name);
    } else {
      o.texts.emplace();
      for (const std::int64_t c : codes) o.texts->push_back(l.categories[static_cast<std::size_t>(c)]);
    }
    m->data.push_back(std::move(o));
  }
  return m;
}

// The same with its arrays, wherever they are.
std::shared_ptr<const Given> whole(const gamut_writer& w, const std::shared_ptr<Given>& v) {
  if (!v->kept) return v;
  const auto bytes = w.log->read(*v->kept);
  return Take{bytes}.given_value();
}
std::shared_ptr<const Shaped> whole(const gamut_writer& w, const std::string& mesh, const Shaped& m) {
  if (m.of_base) return shaped_of(w.base->study(), *w.base->study().find_support(mesh), m.of_base);
  if (!m.kept) return std::shared_ptr<const Shaped>(std::shared_ptr<const Shaped>(), &m);
  const auto bytes = w.log->read(*m.kept);
  return Take{bytes}.shaped();
}

// Takes the shapes that the study has already, by their keys, without their arrays.
void know_shapes(gamut_writer& w, const DeclaredMesh& d) {
  const ex::Study& study = w.base->study();
  const ex::Support& s = *study.find_support(d.name);
  auto& all = w.shapes[d.name];
  const Names* members = d.group.empty() ? nullptr : &study.find_label(d.group)->categories;
  for (std::size_t k = 0; k < s.instance_ids.size(); ++k) {
    const std::int64_t id = s.instance_ids[k];
    auto m = std::make_shared<Shaped>();
    m->dimensions = static_cast<int>(s.dimensions);
    m->of_base = k;
    if (members == nullptr) m->shape_id = id;
    if (!s.reasons.empty()) m->none = s.reasons[k];
    if (s.moving()) {
      m->n_points = n64(s.site_ids.size());
      m->n_cells = s.cells ? n64(s.cells->ids.size()) : 0;
      m->corners = s.cells ? n64(s.cells->node_ids.size()) : 0;
    } else {
      m->n_points = n64(ex::instance_sites(s, k).count);
      if (s.cells) {
        const ex::Segment cells = ex::instance_cells(s, k);
        m->n_cells = n64(cells.count);
        m->corners = cells.count == 0 ? 0 : s.cells->offsets[cells.first + cells.count] - s.cells->offsets[cells.first];
      }
    }
    all.emplace(members == nullptr ? std::to_string(id) : (*members)[static_cast<std::size_t>(id)], std::move(m));
  }
}

// What a study that runs are added to says of everything but its rows, for the rows that come.
void take_over(ex::Study& to, const ex::Study& base) {
  ex::Metadata& m = to.metadata;
  m.note = base.metadata.note;
  m.marking = base.metadata.marking;
  m.title = base.metadata.title;
  m.license = base.metadata.license;
  m.references = base.metadata.references;
  m.source = base.metadata.source;
  m.keyed_notes = base.metadata.keyed_notes;
  to.axes = base.axes;
  to.frames = base.frames;
  to.correspondences = base.correspondences;
  for (const ex::Support& s : base.supports) {
    if (!s.selecting()) to.supports.push_back(s);
  }
  for (const ex::Quantity& q : base.quantities) {
    if (q.association == ex::Association::Constant) to.quantities.push_back(q);
  }
  for (const ex::MeshLabel& l : base.mesh_labels) {
    if (!base.find_support(l.support)->changing()) to.mesh_labels.push_back(l);
  }
}

// The same of what has values for each row, once they are there.
void declare_as(ex::Study& to, const ex::Study& base) {
  for (ex::Support& s : to.supports) {
    const ex::Support& b = *base.find_support(s.name);
    s.shown = b.shown;
    s.frame = b.frame;
    s.directions = b.directions;
  }
  for (ex::Quantity& q : to.quantities) {
    const ex::Quantity& b = *base.find_quantity(q.name);
    q.role = b.role;
    q.result = b.result;
    q.lower = b.lower;
    q.upper = b.upper;
    q.run_group = b.run_group;
    q.relation = b.relation;
    q.component = b.component;
    q.round_bits = b.round_bits;
    q.shown = b.shown;
    q.reference_values = b.reference_values;
  }
  for (ex::RowLabel& l : to.labels) {
    const ex::RowLabel& b = *base.find_label(l.name);
    l.dtype = b.dtype;
    l.shown = b.shown;
  }
  for (ex::MeshLabel& l : to.mesh_labels) {
    const ex::MeshLabel& b = *base.find_mesh_label(l.name);
    l.dtype = b.dtype;
    l.shown = b.shown;
  }
  to.generalisation_group = base.generalisation_group;
}

ex::KeyedNotes notes_of(const Dict& given) {
  ex::KeyedNotes out;
  for (const auto& [key, v] : given) {
    if (v.kind() == Value::Kind::Str) out[key] = v.as_text();
    else if (v.kind() == Value::Kind::Float) out[key] = v.as_float();
    else out[key] = v.as_int();
  }
  return out;
}

// The study with the rows of `more` after its own, as its next revision.  Its declarations are those of the
// study, so nothing is told.
ex::Study join(const gamut_writer& w, const ex::Study& more) {
  const ex::Study base = ex::capi::own_study(w.base->x);
  ex::Stated stated;
  stated.notes = notes_of(w.notes);
  const std::int64_t revision = ex::next_revision(base.metadata);
  try {
    if (!more.rows.empty()) return ex::compose_revision(base, more, revision, ex::kLatest, nullptr, stated);
    ex::Study next = base;               // with other notes alone
    next.metadata = ex::continued(base, more, revision, stated, nullptr);
    next.version = ex::kLatest;
    return next;
  } catch (const Error& e) {
    throw Error(e.rule(), plain(e.what()), e.path());
  }
}

void log_declared(gamut_writer& w) {
  const Put to{*w.log};
  w.log->open(kDeclared);
  try {
    to.number(w.base != nullptr ? 1 : 0);
    if (w.base != nullptr) {
      const ex::Metadata& m = w.base->study().metadata;
      to.text(m.version_id.value_or(""));
      if (!m.version_id) to.number(w.base->session->original_sum());
      to.number(static_cast<std::uint64_t>(w.base->rows));
    } else {
      to.number(w.texts.size());
      for (const auto& [key, text] : w.texts) {
        to.text(key);
        to.text(text);
      }
      to.number(w.said.size());
      for (const gamut_writer::Said& s : w.said) {
        to.text(s.kind);
        to.text(s.name);
        to.dict(s.entries);
      }
    }
    to.dict(w.notes);
    w.log->close();
  } catch (...) {
    w.log->drop();
    throw;
  }
}

// Two writers can extend copies of one study with the same row IDs.
// Record the version of this attempt before it can take the destination.
void log_publication(RunLog& log, ex::Metadata& metadata) {
  ex::assign_new_version(metadata);
  log.open(kPublishing);
  try {
    Put{log}.text(*metadata.version_id);
    log.close();
  } catch (...) {
    log.drop();
    throw;
  }
}

// Writes the run, which was accepted, to the file that keeps it.
Places log_run(gamut_writer& w, const Run& r) {
  Places places;
  const Put to{*w.log};
  w.log->open(kRun);
  try {
    to.number(r.id ? 1 : 0);
    to.number(static_cast<std::uint64_t>(r.id.value_or(0)));
    to.number(r.labels.size());
    for (const auto& [name, text] : r.labels) {
      to.text(name);
      to.text(text);
    }
    to.number(r.values.size());
    for (const auto& [name, v] : r.values) {
      to.text(name);
      const std::uint64_t from = w.log->mark();
      to.given_value(*v);
      places[v.get()] = w.log->since(from);
    }
    to.number(r.meshes.size());
    for (const auto& [name, m] : r.meshes) {
      const DeclaredMesh& d = *w.mesh(name);
      to.text(name);
      const auto key = shape_key(w, d, *m, r);
      const auto known = w.shapes.find(name);
      if (key && known != w.shapes.end() && known->second.count(*key) != 0) {
        to.number(kKnownShape);
        to.text(*key);
        continue;
      }
      std::vector<const OnMesh*> labels;
      for (const LabelGiven& l : w.labels) {
        const OnMesh* o = l.mesh == name ? on_mesh(*m, l.place, l.name) : nullptr;
        if (o != nullptr) labels.push_back(o);
      }
      to.number(kWithArrays);
      const std::uint64_t from = w.log->mark();
      to.shaped(*m, labels, d.varies == "points" && w.known.count(name) != 0);
      places[m.get()] = w.log->since(from);
    }
    to.number(r.unstated.size());
    for (const auto& [name, n] : r.unstated) {
      to.text(name);
      to.number(n);
    }
    to.number(r.stated.size());
    for (const auto& [name, one] : r.stated) {
      to.text(name);
      to.number(one.first);
      to.number(one.second ? 1 : 0);
    }
    w.log->close();
  } catch (const Error& e) {
    w.log->drop();
    throw Error(e.rule(), std::string(e.what()) + ". The run is not added; those before it are kept", e.path());
  } catch (...) {
    w.log->drop();
    throw;
  }
  return places;
}

void need_new_path(const gamut_writer& w) {
  FileState there;
  const std::string problem = state_of(w.target, there);
  require(problem.empty(), problem);
  require(!there.exists, "\"" + w.path + "\" is there already; a new study never replaces a file");
}

// An empty writer has nothing to recover. Claim the path only when the first
// run has passed its checks, and check again under the lock in case another
// writer has already finished there.
Places keep(gamut_writer& w, const Run& r) {
  if (w.log != nullptr) return log_run(w, r);
  w.log = RunLog::begin(RunLog::beside(w.target), RunLog::beside(w.path));
  try {
    if (!w.base) need_new_path(w);
    log_declared(w);
    return log_run(w, r);
  } catch (...) {
    auto empty = std::move(w.log);
    empty->remove();
    throw;
  }
}

// A run that was kept, and in `places` where in the file its arrays are.
Run take_run(gamut_writer& w, const std::vector<unsigned char>& bytes, std::uint64_t first, Places& places) {
  Take from{bytes};
  Run r;
  const auto kept = [&](const void* what, std::size_t begin) {
    const std::size_t n = from.at - begin;
    places[what] = {first + begin, n, RunLog::sum(bytes.data() + begin, n)};
  };
  // Whether the shapes have IDs of their own, the first run that was added to a study decided.
  const auto numbered = [&](const std::string& name) {
    if (w.base != nullptr && w.base->plain.count(name) != 0 && w.shapes[name].empty()) know_shapes(w, *w.mesh(name));
  };
  const bool has_id = from.number() != 0;
  const std::int64_t id = from.whole();
  if (has_id) r.id = id;
  for (std::size_t n = from.count(); n > 0; --n) {
    const std::string name = from.text();
    r.labels[name] = from.text();
  }
  for (std::size_t n = from.count(); n > 0; --n) {
    const std::string name = from.text();
    const std::size_t begin = from.at;
    auto v = from.given_value();
    kept(v.get(), begin);
    r.values[name] = std::move(v);
  }
  for (std::size_t n = from.count(); n > 0; --n) {
    const std::string name = from.text();
    if (from.number() == kKnownShape) {
      numbered(name);
      r.meshes[name] = w.shapes.at(name).at(from.text());
      continue;
    }
    const std::size_t begin = from.at;
    auto m = from.shaped();
    kept(m.get(), begin);
    if (m->shape_id) numbered(name);
    r.meshes[name] = std::move(m);
  }
  for (std::size_t n = from.count(); n > 0; --n) {
    const std::string name = from.text();
    r.unstated[name] = from.number();
  }
  for (std::size_t n = from.count(); n > 0; --n) {
    const std::string name = from.text();
    const auto reason = static_cast<std::uint8_t>(from.number());
    r.stated[name] = {reason, from.number() != 0};
  }
  return r;
}

// The runs of a gamut/2 study as columns. Without runs it only checks the
// declarations, each mesh being one point.
void assemble(const gamut_writer& w, gamut_exchange* x, const std::vector<Run>& runs,
              const std::map<std::string, ShapedPtr>& all_known, bool declarations_only) {
  std::vector<std::int64_t> ids;
  for (std::size_t i = 0; i < runs.size(); ++i) ids.push_back(runs[i].id.value_or(w.before() + n64(i)));
  with(x, [&](auto* s, auto* e) { return gamut_exchange_set_rows(s, ids.data(), n64(ids.size()), e); });
  if (w.base != nullptr) {
    take_over(x->study, w.base->study());
  } else {
    add_texts(w, x);
    add_axes(w, x);
    for (const FrameGiven& f : w.frames) add_frame(x, f);
  }
  Shaped point;
  point.n_points = point.n_cells = 1;
  point.dimensions = 3;
  point.points.bytes.resize(24);
  point.point_ids = point.cell_ids = {0};
  point.types = {1};
  point.offsets = {0, 1};
  point.connectivity = {0};
  // The labels of the rows come first, since the shapes of a group are told by its codes.
  std::map<std::string, std::vector<std::int32_t>> codes_of_rows;
  for (const LabelGiven& l : w.labels) {
    if (l.on_mesh()) continue;
    Names categories = l.categories;
    if (declarations_only) {
      if (categories.empty()) categories = {"x"};
      add_row_label(x, l, categories, {});
      continue;
    }
    std::map<std::string, std::int64_t> at;
    std::vector<std::int32_t>& codes = codes_of_rows[l.name];
    for (const Run& r : runs) codes.push_back(static_cast<std::int32_t>(code_of(categories, at, r.labels.at(l.name))));
    require(!categories.empty(), l.name + ": a label without runs needs its categories", l.name);
    add_row_label(x, l, categories, codes);
  }
  // The shapes of each mesh in the order they are stored.
  std::map<std::string, std::vector<const Shaped*>> stored;
  for (const DeclaredMesh& m : w.meshes) {
    if (w.base != nullptr && m.varies.empty()) continue;   // it is there
    point.dimensions = m.coordinates.empty() ? 3 : static_cast<int>(m.coordinates.size());
    point.points.bytes.assign(static_cast<std::size_t>(point.dimensions) * 8, 0);
    if (declarations_only) {
      add_fixed(x, m, point);
      show(x, m.name, m.shown);
      place_mesh(x, m, point.dimensions);
      continue;
    }
    const auto known = all_known.find(m.name);
    // Where no run has the mesh, nothing says how many coordinates its points would have.
    require(known != all_known.end() || (m.varies == "mesh" && !runs.empty()),
            m.name + " is declared and was never given" + (runs.empty() ? "; the study has no runs" : ""), m.name);
    const Shaped& first = known != all_known.end() ? *known->second : point;
    if (m.varies.empty()) {
      add_fixed(x, m, first);
      show(x, m.name, m.shown);
      place_mesh(x, m, first.dimensions);
      stored[m.name] = {&first};
      continue;
    }
    std::vector<std::int64_t> shape_ids, of_row;
    std::vector<const Shaped*>& all = stored[m.name];
    std::map<const Shaped*, std::int64_t> place;
    for (std::size_t i = 0; i < runs.size(); ++i) {
      const Shaped* s = runs[i].meshes.at(m.name).get();
      const auto put = place.emplace(s, n64(all.size()));
      if (put.second) {
        all.push_back(s);
        // So that the shapes of two files differ as their rows do.
        shape_ids.push_back(!m.group.empty() ? codes_of_rows.at(m.group)[i] : s->shape_id.value_or(ids[i]));
      }
      of_row.push_back(put.first->second);
    }
    const auto n = n64(shape_ids.size()), rows = n64(of_row.size());
    if (m.varies == "points") {
      with(x, [&](auto* s, auto* e) {
        return gamut_exchange_begin_moving_support(s, m.name.c_str(), m.units.c_str(), first.dimensions,
                                                   shape_ids.data(), n, first.point_ids.data(), first.n_points,
                                                   of_row.data(), rows, or_null(m.group), e);
      });
    } else {
      std::vector<std::int64_t> sites{0}, cells{0};
      std::int64_t corners = 0;
      for (const Shaped* s : all) {
        sites.push_back(sites.back() + s->n_points);
        cells.push_back(cells.back() + s->n_cells);
        corners += s->n_corners();
      }
      const bool any = cells.back() > 0 || in_cells(w, m.name);
      with(x, [&](auto* s, auto* e) {
        return gamut_exchange_begin_changing_support(s, m.name.c_str(), m.units.c_str(), first.dimensions,
                                                     shape_ids.data(), n, sites.data(), n + 1,
                                                     any ? cells.data() : nullptr, any ? n + 1 : 0, corners,
                                                     of_row.data(), rows, or_null(m.group), e);
      });
    }
    for (std::size_t i = 0; i < all.size(); ++i) write_shape(x, shape_ids[i], *whole(w, m.name, *all[i]), m.varies == "mesh");
    with(x, [](auto* s, auto* e) { return gamut_exchange_finish_support(s, e); });
    if (m.varies == "points") set_cells(x, m.name, first);
    show(x, m.name, m.shown);
    place_mesh(x, m, first.dimensions);
  }
  for (const Quantity& q : w.quantities) {
    DType t = q.dtype.value_or(DType::Float64);
    if (!q.dtype) {
      // As it was given, where every run gave float32.
      bool any = false, narrow = true;
      for (const Run& r : runs) {
        const Given& v = *r.values.at(q.name);
        if (v.reason != ex::kPresent) continue;
        any = true;
        narrow = narrow && v.values.dtype == DType::Float32;
      }
      if (any && narrow) t = DType::Float32;
    }
    for (std::size_t c = 0; c < q.columns(); ++c) {
      begin_values(x, q, c, t);
      std::int64_t at = 0;
      for (const Run& r : runs) {
        const auto held = whole(w, r.values.at(q.name));
        const Given& v = *held;
        std::vector<unsigned char> bytes;
        std::vector<std::uint8_t> reasons;
        if (v.reason != ex::kPresent) {
          const std::size_t n = values_in(w, q, r, all_known);
          bytes = missing(t, n);
          reasons.assign(n, v.reason);
        } else {
          bytes = as(v.values, t, c, q.columns());
          for (std::size_t i = c; i < v.codes.size(); i += q.columns()) reasons.push_back(v.codes[i]);
        }
        write_values(x, at, t, bytes, reasons);
        at += n64(bytes.size() / dtype_size(t));
      }
      finish_values(x);
      if (w.base == nullptr) state(x, q, c);
    }
    if (w.base == nullptr) make_with(x, q);
  }
  for (const Quantity& q : w.quantities) {
    if (w.base == nullptr) relate(x, q, targets(w.quantities, q));
  }
  for (const LabelGiven& l : w.labels) {
    if (!l.on_mesh() || (w.base != nullptr && w.mesh(l.mesh)->varies != "mesh")) continue;
    Names categories = l.categories;
    std::map<std::string, std::int64_t> at;
    std::vector<std::int64_t> codes{0};
    if (!declarations_only) {
      codes.clear();
      for (const Shaped* m : stored.at(l.mesh)) {
        // Points that move keep the labels of the first.
        if (w.mesh(l.mesh)->varies == "points" && m != stored.at(l.mesh).front()) break;
        const auto held = whole(w, l.mesh, *m);
        const Shaped& from = w.mesh(l.mesh)->varies == "mesh" ? *held : *all_known.at(l.mesh);
        const auto more = mesh_label_codes(l, from, categories, at);
        codes.insert(codes.end(), more.begin(), more.end());
      }
    }
    add_mesh_codes(x, l, categories, codes);
  }
  if (w.base != nullptr) {
    declare_as(x->study, w.base->study());
    return;
  }
  for (const Quantity& q : w.quantities) group_runs(x, q);
  add_constants(w, x);
  const std::string group = text_of(w, "generalisation_group");
  if (!group.empty()) {
    with(x, [&](auto* s, auto* e) { return gamut_exchange_set_generalisation_group(s, group.c_str(), e); });
  }
}

// Whether the study could be written now, by all the rules of its file.
void check_ready(const gamut_exchange* x) {
  try {
    ex::prepared(x->study, ex::kLatest);
  } catch (const Error& e) {
    throw Error(e.rule(), plain(e.what()), e.path());
  }
}

std::string publish(const gamut_writer& w, gamut_exchange* x) {
  gamut_error e;
  if (w.log) {
    // A run writer builds a fresh spool for each attempt. Its version
    // must be the one recorded beside the runs, also for a new study.
    ex::Study& study = ex::capi::study_of(x);
    log_publication(*w.log, study.metadata);
    ex::publish_spooled(study, *study.spool, e.message, sizeof e.message);
    return e.message;
  }
  if (gamut_exchange_create(x, w.target.c_str(), &e) != 0) {
    throw Error(e.rule, plain(e.message), e.path);
  }
  return e.message;
}

// Where another program took the path meanwhile, says how to save what is there.
void need_path(const gamut_writer& w, const Error& e) {
  FileState there;
  if (!state_of(w.target, there).empty() || !there.exists) return;
  throw Error(e.rule(), std::string(e.what()) + ". Something else took the path meanwhile. What was added is kept: close the study "
                        "with another path to write it there", e.path());
}

// --- gamut/1: into its file --------------------------------------------------------------

template <class F>
void into(gamut_writer& w, F f) {
  call([&](gamut_error* e) { return f(w.file, e); });
}

int stored_dtype(const std::optional<DType>& t) {
  return t ? static_cast<int>(*t) : static_cast<int>(GAMUT_AS_GIVEN);
}

void begin_file(gamut_writer& w) {
  const DeclaredMesh* m = w.meshes.empty() ? nullptr : &w.meshes.front();
  const char* kind = m == nullptr ? "" : m->varies == "mesh" ? "changing" : "shared";
  const std::string per = m == nullptr ? "" : m->varies.empty() ? "fixed" : m->group.empty() ? "run" : "group:" + m->group;
  // The file has to name the program that wrote it.
  const std::string writer = !text_of(w, "writer").empty()   ? text_of(w, "writer")
                             : !text_of(w, "source").empty() ? text_of(w, "source")
                                                             : std::string("Gamut ") + gamut_version();
  call([&](gamut_error* e) { return gamut_create(w.target.c_str(), writer.c_str(), kind, per.c_str(), &w.file, e); });
  try {
    if (w.texts.count("compression") != 0) {
      const std::string level = text_of(w, "compression");
      into(w, [&](auto* f, auto* e) { return gamut_set_compression(f, level[0] - '0', level[0] != '0' ? 1 : 0, e); });
    }
    for (const char* key : {"title", "license", "references", "source", "portion_marking"}) {
      if (w.texts.count(key) == 0) continue;
      into(w, [&](auto* f, auto* e) { return gamut_set_attribute(f, key, text_of(w, key).c_str(), e); });
    }
    for (const LabelGiven& l : w.labels) {
      const auto p = pointers(l.categories);
      into(w, [&](auto* f, auto* e) {
        return l.on_mesh() ? gamut_declare_mesh_label(f, l.name.c_str(), l.place.c_str(), p.data(), n64(p.size()), e)
                           : gamut_declare_label(f, l.name.c_str(), l.role.c_str(), p.data(), n64(p.size()), e);
      });
    }
    for (const Quantity& q : w.quantities) {
      if (q.input()) {
        const double lower = q.lower.value_or(0), upper = q.upper.value_or(0);
        into(w, [&](auto* f, auto* e) {
          return q.length > 0 ? gamut_declare_array(f, q.name.c_str(), q.role.c_str(), q.units.c_str(), q.length,
                                                    stored_dtype(q.dtype), q.lower ? 1 : 0, lower, upper, e)
                              : gamut_declare_parameter(f, q.name.c_str(), q.role.c_str(), q.units.c_str(),
                                                        stored_dtype(q.dtype), q.lower ? 1 : 0, lower, upper,
                                                        q.run_group.c_str(), e);
        });
        continue;
      }
      const Names described = targets(w.quantities, q);
      for (std::size_t c = 0; c < q.columns(); ++c) {
        const std::string& of = described[c];
        const std::string axis = !q.directions.empty() ? q.directions[c] : q.axis;
        into(w, [&](auto* f, auto* e) {
          return gamut_declare_result(f, q.field(c).c_str(), q.place == "row" ? "scalar" : q.place.c_str(),
                                      q.units.c_str(), stored_dtype(q.dtype), of.c_str(), q.statistic.c_str(),
                                      q.q ? 1 : 0, q.q.value_or(0), q.method.c_str(), q.with_respect_to.c_str(),
                                      axis.c_str(), q.directions.empty() ? "" : q.name.c_str(), -1, "", "", e);
        });
      }
    }
    const std::string group = text_of(w, "generalisation_group");
    if (!group.empty()) {
      into(w, [&](auto* f, auto* e) { return gamut_set_generalisation_group(f, group.c_str(), e); });
    }
    for (const ConstantGiven& c : w.constants) {
      into(w, [&](auto* f, auto* e) {
        return gamut_set_constant(f, c.name.c_str(), c.units.c_str(), static_cast<int>(c.dtype), c.real[0], c.whole[0], e);
      });
    }
  } catch (...) {
    gamut_abandon(w.file, 1);
    w.file = nullptr;
    throw;
  }
}

void add_notes_one(gamut_writer& w, const Dict& notes) {
  for (const auto& [name, v] : notes) {
    need_note(name, v);
    const char* key = name.c_str();
    const Value& value = v;
    into(w, [&](auto* f, auto* e) {
      return value.kind() == Value::Kind::Str     ? gamut_set_note_text(f, key, value.as_text().c_str(), e)
             : value.kind() == Value::Kind::Float ? gamut_set_note_float(f, key, value.as_float(), e)
                                                  : gamut_set_note_int(f, key, value.as_int(), e);
    });
  }
}

void stage(gamut_writer& w, const Shaped& m, bool points, bool cells, bool labels) {
  const DeclaredMesh& d = w.meshes.front();
  const DType t = w.types.at(d.name);
  require(!points || d.dtype || t != DType::Float32 || m.points.dtype == DType::Float32,
          "the points of " + d.name + " are stored as float32" + (w.added_to ? "" : ", the type of the first ones,") +
              " and this run gives float64. " +
              (w.added_to ? "Give them as float32, rounded if that is what you want"
                          : "Declare the dtype of the mesh, \"float64\" to keep them or \"float32\" to round"), d.name);
  if (points) need_fits(m.points, t, d.name);
  const auto bytes = points ? as(m.points, t) : std::vector<unsigned char>();
  into(w, [](auto* f, auto* e) { return gamut_geometry_begin(f, e); });
  into(w, [&](auto* f, auto* e) {
    return gamut_geometry_points(f, static_cast<int>(t), points ? bytes.data() : nullptr,
                                 points ? n64(m.points.size()) : 0, m.n_points, m.dimensions, e);
  });
  if (cells && m.n_cells > 0) {
    into(w, [&](auto* f, auto* e) {
      return gamut_geometry_cells(f, m.types.data(), m.n_cells, m.offsets.data(), m.n_cells + 1, m.connectivity.data(),
                                  n64(m.connectivity.size()), e);
    });
  }
  if (!labels) return;
  for (const LabelGiven& l : w.labels) {
    if (!l.on_mesh()) continue;
    Names categories = l.categories;
    std::map<std::string, std::int64_t> at;
    const auto codes = mesh_label_codes(l, m, categories, at);
    // The table of a gamut/1 mesh label is written before the mesh.
    if (categories.size() != l.categories.size()) {
      throw Error("", l.name + ": \"" + categories.back() + "\" is none of its categories, which are " +
                          quoted(l.categories), l.name);
    }
    into(w, [&](auto* f, auto* e) { return gamut_geometry_label(f, l.name.c_str(), codes.data(), n64(codes.size()), e); });
  }
}

std::int64_t add_one(gamut_writer& w, const Run& r) {
  const DeclaredMesh* d = w.meshes.empty() ? nullptr : &w.meshes.front();
  const Shaped* m = nullptr;
  if (d != nullptr) {
    const auto own = r.meshes.find(d->name);
    m = own != r.meshes.end() ? own->second.get() : w.known.count(d->name) != 0 ? w.known.at(d->name).get() : nullptr;
    require(m != nullptr, d->name + " is missing; a gamut/1 file needs it with the first run", d->name);
    if (!w.mesh_stored) {
      w.types[d->name] = d->dtype.value_or(m->points.dtype);
      into(w, [&](auto* f, auto* e) {
        return gamut_declare_coordinates(f, d->units.c_str(), static_cast<int>(w.types.at(d->name)), m->dimensions, "", "", e);
      });
      if (d->varies != "mesh") {
        stage(w, *m, d->varies.empty(), true, true);
        into(w, [](auto* f, auto* e) { return gamut_set_mesh(f, e); });
      }
      w.mesh_stored = true;
    }
  }
  into(w, [](auto* f, auto* e) { return gamut_batch_begin(f, 1, e); });
  for (const Quantity& q : w.quantities) {
    const Given& v = *r.values.at(q.name);
    for (std::size_t c = 0; c < q.columns(); ++c) {
      // Asked for as float32, it is rounded here, as gamut/2 does.  Otherwise a result has the
      // type of its first values, and that of a missing one is float64.
      const DType t = q.dtype       ? *q.dtype
                      : q.input()   ? DType::Float64
                                    : w.types.emplace(q.name, v.reason != ex::kPresent || v.values.dtype != DType::Float32
                                                                  ? DType::Float64 : DType::Float32).first->second;
      std::vector<unsigned char> bytes;
      if (v.reason != ex::kPresent) {
        bytes = missing(t, q.place == "row" ? 1 : static_cast<std::size_t>(m->sites(q.place)));
      } else {
        require(q.dtype || t != DType::Float32 || v.values.dtype == DType::Float32,
                q.name + " is stored as float32" + (w.added_to ? "" : ", the type of its first values,") + " and this run gives " +
                    dtype_name(v.values.dtype) + (w.added_to ? ". Give it as float32, rounded if that is what you want"
                                                             : ". Declare its dtype, \"float64\" to keep them or "
                                                               "\"float32\" to round"), q.name);
        bytes = as(v.values, t, c, q.columns());
        if (w.added_to && t == DType::Float32 && v.values.dtype == DType::Float64) {
          for (std::size_t i = 0; i < bytes.size() / 4; ++i) {
            float there;
            std::memcpy(&there, &bytes[i * 4], 4);
            const double x = v.values.real(i * q.columns() + c);
            if (there != x && !std::isnan(x)) w.rounded.insert(q.name);
          }
        }
      }
      const std::int64_t n = n64(bytes.size() / dtype_size(t));
      into(w, [&](auto* f, auto* e) {
        return gamut_batch_values(f, q.field(c).c_str(), static_cast<int>(t), bytes.data(),
                                  q.place != "row" && d->varies != "mesh" ? 1 : q.length > 0 ? 1 : 0, n, e);
      });
    }
  }
  for (const LabelGiven& l : w.labels) {
    if (l.on_mesh()) continue;
    const char* text = r.labels.at(l.name).c_str();
    into(w, [&](auto* f, auto* e) { return gamut_batch_names(f, l.name.c_str(), &text, 1, e); });
  }
  if (d != nullptr && !d->varies.empty()) {
    stage(w, *m, true, d->varies == "mesh", d->varies == "mesh");
    // The file has one for each member, and compares one that it has already.
    into(w, [&](auto* f, auto* e) {
      return d->group.empty() ? gamut_batch_geometry_for_row(f, e) : gamut_batch_geometry_for_member(f, r.labels.at(d->group).c_str(), e);
    });
  }
  std::int64_t id = 0;
  into(w, [&](auto* f, auto* e) { return gamut_batch_commit(f, &id, e); });
  return id;
}

// The mesh a gamut/1 study has, as a run gave it: that of the first row where its points vary.
ShapedPtr mesh_of(const gamut_writer& w, const std::string& path) {
  struct Study {
    gamut_study* s = nullptr;
    ~Study() { gamut_study_close(s); }
  } from;
  call([&](gamut_error* e) { return gamut_study_open(path.c_str(), nullptr, &from.s, e); });
  const DeclaredMesh& d = w.meshes.front();
  const int which = d.varies.empty() ? static_cast<int>(GAMUT_MESH_OF_ALL) : static_cast<int>(GAMUT_MESH_OF_ROW);
  auto m = std::make_shared<Shaped>();
  std::int64_t corners = 0;
  const Mesh& schema = w.file->writer->schema().mesh;
  const bool points = !(w.file->writer->schema().rows == 0 && d.varies == "points");   // of a row, and there is none
  if (!points) {
    // Its cells and labels are there all the same, and a run has to have them.
    const gamut_file* f = gamut_study_file(from.s);
    const auto length = [&](const char* name) {
      int rank = 0;
      std::int64_t shape[4] = {0, 0, 0, 0};
      call([&](gamut_error* e) { return gamut_shape(f, name, nullptr, nullptr, &rank, shape, 4, e); });
      return shape[0];
    };
    m->n_points = schema.n_nodes;
    m->dimensions = schema.axes;
    m->n_cells = length("cells/types");
    corners = m->n_cells == 0 ? 0 : length("cells/connectivity");
    m->types.resize(static_cast<std::size_t>(m->n_cells));
    m->offsets.assign(static_cast<std::size_t>(m->n_cells) + 1, 0);
    m->connectivity.resize(static_cast<std::size_t>(corners));
    const auto read = [&](const char* name, int dtype, void* into, std::size_t bytes) {
      if (bytes == 0) return;
      call([&](gamut_error* e) { return gamut_read(f, name, nullptr, nullptr, dtype, into, n64(bytes), e); });
    };
    read("cells/types", GAMUT_UINT8, m->types.data(), m->types.size());
    if (m->n_cells > 0) read("cells/offsets", GAMUT_INT64, m->offsets.data(), m->offsets.size() * 8);
    read("cells/connectivity", GAMUT_INT64, m->connectivity.data(), m->connectivity.size() * 8);
    m->point_ids.resize(static_cast<std::size_t>(m->n_points));
    std::iota(m->point_ids.begin(), m->point_ids.end(), std::int64_t{0});
    m->cell_ids.resize(static_cast<std::size_t>(m->n_cells));
    std::iota(m->cell_ids.begin(), m->cell_ids.end(), std::int64_t{0});
  }
  if (points) call([&](gamut_error* e) {
    return gamut_study_mesh_size(from.s, nullptr, which, 0, &m->n_points, &m->dimensions, &m->n_cells, &corners, nullptr,
                                 nullptr, e);
  });
  std::vector<double> at(points ? static_cast<std::size_t>(m->n_points * m->dimensions) : 0);
  if (points) {
  m->point_ids.resize(static_cast<std::size_t>(m->n_points));
  m->cell_ids.resize(static_cast<std::size_t>(m->n_cells));
  m->types.resize(static_cast<std::size_t>(m->n_cells));
  m->offsets.resize(static_cast<std::size_t>(m->n_cells) + 1);
  m->connectivity.resize(static_cast<std::size_t>(corners));
  call([&](gamut_error* e) {
    return gamut_study_mesh(from.s, nullptr, which, 0, m->n_points, m->dimensions, m->n_cells, corners, at.data(),
                            m->point_ids.data(), m->types.data(), m->offsets.data(), m->connectivity.data(),
                            m->cell_ids.data(), e);
  });
  m->points = numbers(GAMUT_FLOAT64, {m->n_points, m->dimensions}, at.data(), d.name);
  }
  for (const LabelGiven& l : w.labels) {
    if (!l.on_mesh()) continue;
    OnMesh o{l.place, l.name, {}, std::nullopt};
    const std::int64_t row = 0;
    const std::int64_t* rows = d.varies.empty() || !points ? nullptr : &row;
    if (l.categories.empty()) {
      std::vector<std::int64_t> codes(static_cast<std::size_t>(m->sites(l.place)));
      call([&](gamut_error* e) {
        return gamut_study_values(from.s, l.name.c_str(), rows, rows == nullptr ? 0 : 1, nullptr, nullptr, 0, GAMUT_INT64,
                                  codes.data(), nullptr, n64(codes.size()), e);
      });
      o.values = numbers(GAMUT_INT64, {n64(codes.size())}, codes.data(), l.name);
    } else {
      gamut_strings* texts = nullptr;
      call([&](gamut_error* e) {
        return gamut_study_texts(from.s, l.name.c_str(), rows, rows == nullptr ? 0 : 1, nullptr, nullptr, 0, &texts, e);
      });
      o.texts = texts->items;
      gamut_strings_free(texts);
    }
    m->data.push_back(std::move(o));
  }
  return m;
}

// Takes the declarations of the gamut/1 study that `file` adds runs to.
void take_declared(gamut_writer& w, const std::string& path) {
  const Schema& s = w.file->writer->schema();
  for (const Parameter& p : s.parameters) {
    Quantity q;
    q.name = p.name;
    q.units = p.units;
    q.role = p.role;
    q.dtype = p.dtype;
    w.quantities.push_back(std::move(q));
  }
  for (const Array& a : s.arrays) {
    Quantity q;
    q.name = a.name;
    q.units = a.units;
    q.role = a.role;
    q.dtype = a.dtype;
    q.length = a.length;
    w.quantities.push_back(std::move(q));
  }
  const std::string mesh = s.mesh.kind.empty() ? "" : kOneMesh;
  // A vector is one where its fields have the names that it gives them.  Others are results of their
  // own, which a run can also give together by the name of their vector.
  std::map<std::string, std::map<std::string, const Result*>> vectors;
  for (const Result& r : s.results) {
    if (r.vector.empty() || s.name_taken(r.vector)) continue;
    if (r.name == r.vector + "_" + r.axis) vectors[r.vector][r.axis] = &r;
    else w.vectors[r.vector][r.axis] = r.name;
  }
  for (const auto& known : vectors) w.vectors.erase(known.first);   // of both kinds: only by their own names
  for (const Result& r : s.results) {
    const auto v = vectors.find(r.vector);
    const bool part = v != vectors.end() && v->second.count(r.axis) != 0 && v->second.at(r.axis) == &r &&
                      std::all_of(v->second.begin(), v->second.end(), [&](const auto& x) {
                        return x.second->where == r.where && x.second->dtype == r.dtype;
                      });
    if (part && v->second.begin()->second != &r) continue;
    Quantity q;
    q.name = part ? r.vector : r.name;
    q.units = r.units;
    q.role = "result";
    q.place = r.where == "scalar" ? "row" : r.where;
    q.mesh = r.where == "scalar" ? "" : mesh;
    q.statistic = r.relation.statistic;
    if (part) {
      for (const auto& [direction, field] : v->second) q.directions.push_back(direction);
    }
    q.dtype = r.dtype;                   // the type in the file, whoever chose it
    w.types[q.name] = r.dtype;
    w.quantities.push_back(std::move(q));
  }
  const auto categories = [&](const std::string& table) {
    const auto at = s.tables.find(table);
    return at == s.tables.end() ? Names() : at->second;
  };
  for (const Label& l : s.labels) {
    LabelGiven x;
    x.name = l.name;
    x.role = l.role;
    x.categories = categories(l.category);
    w.labels.push_back(std::move(x));
  }
  if (mesh.empty()) return;
  DeclaredMesh d;
  d.name = mesh;
  d.units = s.mesh.coordinate_units;
  d.varies = s.mesh.kind == "changing" ? "mesh" : s.mesh.per == "fixed" ? "" : "points";
  d.group = s.mesh.per_group();
  w.meshes.push_back(d);
  for (const MeshLabel& l : s.mesh.labels) {
    LabelGiven x;
    x.name = l.name;
    x.categories = l.category.empty() ? Names() : categories(l.category);
    x.mesh = mesh;
    x.place = l.where;
    w.labels.push_back(std::move(x));
  }
  if (!s.mesh.set_done && s.rows == 0) return;
  w.mesh_stored = true;
  w.types[mesh] = s.mesh.coordinate_dtype;
  if (d.varies == "mesh") {
    auto m = std::make_shared<Shaped>();
    m->dimensions = s.mesh.axes;
    w.known[mesh] = std::move(m);
  } else {
    w.known[mesh] = mesh_of(w, path);
    w.known[mesh]->stored = s.mesh.coordinate_dtype;
  }
}

// --- Runs --------------------------------------------------------------------------------

// "same" says of an origin or an axis that it is that of the parent, so in a study with frames that say it nothing
// else is called so.
void need_no_same(const gamut_writer& w) {
  for (const FrameGiven& f : w.frames) {
    const bool says = !use_of(f.frame, ex::kSameAsParent).empty();
    require(!says || !declared(w, "same"), f.frame.name + ": \"same\" says that a part is that of the parent, and is also a name here; call that "
                                                          "something else", f.frame.name);
  }
}

// Checks what the frames name, and declares the directions that nothing else declared: an axis says all there is to
// know of its vector.  An origin does not say its units.
void settle_frames(gamut_writer& w) {
  need_no_same(w);
  for (const FrameGiven& given_frame : w.frames) {
    const ex::Frame& f = given_frame.frame;
    need_frame(w, f.parent, f.name);
    const std::string in = "\"vector\": [\"x\", \"y\", \"z\"] and \"frame\": \"" + f.parent + "\"";
    require(f.origin.empty() || f.origin == ex::kSameAsParent || declared(w, f.origin),
            f.name + ": its origin is \"" + f.origin + "\", which is not declared. Declare it as a result or a constant, with its units, " + in, f.name);
    for (std::size_t k = 0; k < 3; ++k) {
      const std::string& axis = f.axes[k];
      if (axis.empty() || axis == ex::kSameAsParent) continue;
      if (!declared(w, axis)) {
        Quantity q;
        q.name = axis;
        q.units = "1";
        q.directions = kXyz;
        q.frame = f.parent;
        w.quantities.push_back(std::move(q));
        continue;
      }
      const Quantity* q = quantity_named(w, axis);
      const ConstantGiven* c = constant_named(w, axis);
      require((q != nullptr && !q->directions.empty()) || (c != nullptr && !c->directions.empty()),
              f.name + ": its " + kXyz[k] + " axis is \"" + axis + "\", which is declared and is no vector. Declare it with " + in +
                  ", or not at all", f.name);
    }
  }
}

// Refuses to begin a study where the runs of another wait to be finished.
void need_no_runs(const std::string& target, const std::string& path) {
  const std::string beside = RunLog::beside(target), shown = RunLog::beside(path);
  FileState there;
  const auto problem = state_of(beside, there);
  require(problem.empty(), problem);
  if (!there.exists) return;
  require(RunLog::left_at(beside), "\"" + path + "\" is being written by another program, which keeps its runs in \"" + shown + "\"");
  throw Error("", "\"" + shown + "\" has the finished runs of a study that was to be saved as \"" + path +
                      "\" and whose program stopped before it was closed. To keep them, open \"" + path +
                      "\" to add runs, also if there are none to add; to begin anew, remove that file");
}

void begin_study(gamut_writer& w) {
  if (!w.gamut1) {
    need_new_path(w);
    if (w.log == nullptr) need_no_runs(w.target, w.path);
    std::error_code failed;
    const auto folder = std::filesystem::u8path(w.target).parent_path();
    require(std::filesystem::is_directory(folder, failed), "there is no folder \"" + folder.u8string() + "\" for the file");
  }
  if (w.rows) {
    require(w.quantities.empty() && w.meshes.empty(),
            "with the rows given first, inputs, results and meshes are added one at a time and not declared");
    Builder b;
    begin(w, b, true);
    add_texts(w, b.x);
    with(b.x, [&](auto* s, auto* e) { return gamut_exchange_set_rows(s, w.rows->data(), n64(w.rows->size()), e); });
    add_axes(w, b.x);
    need_no_same(w);
    for (const FrameGiven& f : w.frames) add_frame(b.x, f);
    add_constants(w, b.x);
    ex::check_frames(b.x->study, ex::Named::Whole);
    w.columns = b.release();
    w.state = State::Columns;
    return;
  }
  settle_frames(w);
  for (Quantity& q : w.quantities) {
    if (q.place != "row") q.mesh = mesh_in(w, q.mesh, q.name);
    need_axes(w, q);
    const auto of = std::find_if(w.quantities.begin(), w.quantities.end(), [&](const Quantity& x) { return x.name == q.of; });
    if (of != w.quantities.end()) take_frame(q, of->frame);
    need_frame(w, q.frame, q.name);
  }
  for (const ConstantGiven& c : w.constants) need_frame(w, c.frame, c.name);
  for (LabelGiven& l : w.labels) {
    if (l.on_mesh()) l.mesh = mesh_in(w, l.mesh, l.name);
  }
  for (const DeclaredMesh& m : w.meshes) {
    const LabelGiven* group = label_named(w, m.group);
    require(m.group.empty() || (group != nullptr && group->role == "group"),
            m.name + ": the group \"" + m.group + "\" is not declared as a label of the role \"group\"", m.name);
    need_frame(w, m.frame, m.name);
  }
  Names fields;
  const auto parts = [&](const Placed& q) {
    Names out;
    for (std::size_t c = 0; !q.directions.empty() && c < q.columns(); ++c) {
      const std::string part = q.field(c);
      require(!declared(w, part), "\"" + part + "\" is declared, and is also the " + q.directions[c] + " of " + q.name +
                                      "; every name is of one thing", part);
      out.push_back(part);
    }
    return out;
  };
  for (const Quantity& q : w.quantities) {
    fields.push_back(q.name);
    for (const std::string& part : parts(q)) fields.push_back(part);
  }
  for (const ConstantGiven& c : w.constants) parts(c);
  for (const Quantity& q : w.quantities) {
    const Quantity* of = quantity_named(w, q.of);
    require(of == nullptr || q.statistic.empty() || of->units == q.units,
            q.name + " is in " + q.units + " and " + q.of + (of == nullptr ? "" : " in " + of->units) +
                "; a statistic has the units of what it describes", q.name);
    const LabelGiven* group = label_named(w, q.run_group);
    require(q.run_group.empty() || (group != nullptr && group->role == "group"),
            q.name + ": the run_group \"" + q.run_group + "\" is not declared as a label of the role \"group\"", q.name);
    for (const std::string& other : {q.of, q.with_respect_to}) {
      require(other.empty() || (w.gamut1 && other == "coordinates") ||
                  std::find(fields.begin(), fields.end(), other) != fields.end(),
              q.name + ": \"" + other + "\" is not declared", q.name);
    }
  }
  if (w.gamut1) {
    begin_file(w);
    try {
      add_notes_one(w, w.notes);
    } catch (...) {
      gamut_abandon(w.file, 1);
      w.file = nullptr;
      throw;
    }
  } else {
    Builder b;
    begin(w, b, false);
    assemble(w, b.x, {}, {}, true);
    check_ready(b.x);
  }
  w.state = State::Runs;
}

void start(gamut_writer& w) {
  need_open(w);
  if (w.state != State::Declaring) return;
  const std::size_t given_by_caller = w.quantities.size();
  try {
    begin_study(w);
  } catch (...) {
    // The directions that a frame declared are declared again with what is given next.
    w.quantities.resize(given_by_caller);
    throw;
  }
}

Run& run_of(gamut_writer& w) {
  need_open(w);
  require(w.run.has_value(), "no run was begun; gamut_writer_run begins one");
  return *w.run;
}

// Adds something to the run that was begun.  What is refused ends the run, so that none is
// stored without what its caller gave.
template <class F>
void piece(gamut_writer* w, F f) {
  Run& r = run_of(of(w));
  try {
    f(r);
  } catch (...) {
    w->run.reset();
    throw;
  }
}

// A vector of a study written by column is read by its name, so nothing after it has that name.  Programs that
// use gamut/exchange.h can have both.
void need_no_vector(const gamut_writer& w, const std::string& name) {
  const auto& all = w.columns->study.quantities;
  require(w.borrowed || std::none_of(all.begin(), all.end(), [&](const ex::Quantity& q) { return q.component.vector == name; }),
          "\"" + name + "\" is a vector of the study; every name is of one thing", name);
}

// What a frame names as its origin or an axis is a vector, which nothing else can become later.
void need_no_axis(const gamut_writer& w, const std::string& name) {
  for (const ex::Frame& f : w.columns->study.frames) {
    const std::string use = use_of(f, name);
    require(use.empty(), name + " is " + use + ", so it is a vector: give it with \"vector\": [\"x\", \"y\", \"z\"] and \"frame\": \"" +
                             f.parent + "\"", name);
  }
}

// The fields of a vector of the file, by their names there, from one array with a column for each.
std::vector<std::pair<std::string, Numbers>> by_field(const gamut_writer& w, const std::string& vector, const Numbers& all) {
  const auto& fields = w.vectors.at(vector);
  Names directions;
  for (const auto& [direction, field] : fields) directions.push_back(direction);
  require(!all.shape.empty() && all.shape.back() == n64(fields.size()),
          vector + " needs a last axis of " + std::to_string(fields.size()) + ", for " + listed(directions), vector);
  std::vector<std::pair<std::string, Numbers>> out;
  for (const auto& [direction, field] : fields) {
    Numbers one;
    one.dtype = all.dtype;
    one.shape.assign(all.shape.begin(), all.shape.end() - 1);
    one.bytes = all.size() == 0 ? all.bytes : as(all, all.dtype, out.size(), fields.size());
    out.emplace_back(field, std::move(one));
  }
  return out;
}

// How to store a number that some runs do not have although it is no result, instead of one that is made up.
std::string by_column(const gamut_writer& w) {
  return w.gamut1 ? "" : ". One that some runs do not have is added by column to a study created with its rows: add_quantity without a "
                         "role, with the reason where it is missing";
}

// Said once for each result, when it is whole.
std::string without_reason(const gamut_writer& w) {
  std::uint64_t n = 0;
  Names all;
  for (const auto& [name, count] : w.unstated) {
    n += count;
    if (all.size() < 3) all.push_back(name);
  }
  if (w.unstated.size() > 3) all.push_back(std::to_string(w.unstated.size() - 3) + " more");
  return std::to_string(n) + (n == 1 ? " value" : " values") + " of " + listed(all) + (n == 1 ? " is" : " are") +
         " NaN without a reason" + (w.first_unstated < 0 ? "" : (n == 1 ? ", in run " : ", first in run ") + std::to_string(w.first_unstated)) +
         ", and stored as \"unspecified\". To say why, give " +
         (w.first_unstated < 0 ? "reasons beside the values, such as \"failed\"" : "\"failed\" or another reason in place of a value, or reasons beside an array");
}

// A reason that no value took: a solver can have written another number than NaN where it failed.
std::string without_missing(std::uint8_t reason, const std::string& name) {
  return std::string("the reason \"") + kReasonWords[reason] + "\" is given for " + name + ", and none of its values is NaN, so all of them count "
         "as values. Where another number stands for one that is missing, make it NaN";
}

// The code of a reason that the caller gives, where `else_what` is what else could stand there.
std::uint8_t reason_in(const std::string& word, const std::string& else_what, const std::string& path) {
  const auto at = std::find(std::begin(kReasonWords) + 1, std::end(kReasonWords), word);
  require(at != std::end(kReasonWords),
          else_what + ": " + quoted(Names(std::begin(kReasonWords) + 1, std::end(kReasonWords)), "or") + ", not \"" + word + "\"", path);
  return static_cast<std::uint8_t>(at - std::begin(kReasonWords));
}

// The same beside values: "" says that there is one, as the reasons of a study that is read do.
std::uint8_t reason_beside(const std::string& word, const std::string& name) {
  return word.empty() ? std::uint8_t{ex::kPresent} : reason_in(word, "the reason why values of " + name + " are missing is one of these", name);
}

// What to say where a label got a word that says of a result why it is missing, or "".  It can be a category as
// any other, so it is stored.  "failed" is one of most statuses, and one that was declared is meant.
std::string no_reason(const LabelGiven& l, const std::string& given_text) {
  const bool word = std::find(std::begin(kReasonWords) + 1, std::end(kReasonWords), given_text) != std::end(kReasonWords);
  if (!word || l.role == "status" || std::find(l.categories.begin(), l.categories.end(), given_text) != l.categories.end()) return {};
  return l.name + " got \"" + given_text + "\" as a category of its own; a label has no missing values, so readers "
         "count it as any other";
}

std::string not_listed(const LabelGiven& l, const std::string& given_text) {
  const Names some(l.categories.begin(), l.categories.begin() + std::min<std::ptrdiff_t>(6, n64(l.categories.size())));
  return l.name + ": \"" + given_text + "\" was not among its categories, " + quoted(some) +
         (some.size() < l.categories.size() ? " and so on" : "") + ", and is one now";
}

void need_no_constant(const gamut_writer& w, const std::string& name, const std::string& which) {
  require(std::none_of(w.constants.begin(), w.constants.end(), [&](const ConstantGiven& c) { return c.name == name; }),
          which + name + " is a constant of the study, which has its value; leave it out of the runs", name);
}

std::string known_names(const gamut_writer& w) {
  Names all;
  for (const Quantity& q : w.quantities) all.push_back(q.name);
  for (const LabelGiven& l : w.labels) {
    if (!l.on_mesh()) all.push_back(l.name);
  }
  return all.empty() ? "nothing is" : quoted(all) + (all.size() == 1 ? " is" : " are");
}


// A run brings a mesh label with its mesh, and the categories that were declared are all
// there are.
void need_listed(const LabelGiven& l, const Names& texts) {
  const std::set<std::string> known(l.categories.begin(), l.categories.end());
  for (const std::string& t : texts) {
    if (known.count(t) != 0) continue;
    throw Error("", l.name + ": \"" + t + "\" is none of its categories, which are " + quoted(l.categories), l.name);
  }
}

// Where an array of this name lies on the meshes of a run, if it does: a value declared
// for another place.
std::string elsewhere(const gamut_writer& w, const Run& r, const Quantity& q) {
  for (const auto& [name, m] : r.meshes) {
    for (const OnMesh& o : m->data) {
      if (o.name != q.name) continue;
      const std::string mesh = w.gamut1 ? "the mesh" : name;
      const std::string found = o.place == "cell" ? "in the cells of " + mesh : "at the nodes of " + mesh;
      if (o.texts) return ": " + found + " it is text, and " + q.name + " is a number";
      return ": it is " + found + ", and was declared " +
             (q.place == "row" ? std::string("as one value per run")
                               : (q.place == "cell" ? "in the cells of " : "at the nodes of ") + (w.gamut1 ? "the mesh" : q.mesh)) +
             ". Declare it with \"at\": \"" + o.place + "\"" + (w.meshes.size() > 1 ? " and \"mesh\": \"" + name + "\"" : "");
    }
  }
  return {};
}

// Which point of a mesh that was declared fixed moved first, and how far.
std::string moved(const Shaped& m, const Shaped& before, const std::string& name, std::int64_t first) {
  for (std::int64_t p = 0; p < m.n_points; ++p) {
    double square = 0;
    for (int c = 0; c < m.dimensions; ++c) {
      const auto i = static_cast<std::size_t>(p * m.dimensions + c);
      const bool same = before.stored == DType::Float32 &&      // as the file has it
                        static_cast<float>(m.points.real(i)) == static_cast<float>(before.points.real(i));
      const double by = same ? 0 : m.points.real(i) - before.points.real(i);
      square += by * by;
    }
    if (square > 0) {
      return "the points of " + name + " moved, point " + std::to_string(p + first) + " by " + format_f64(std::sqrt(square)) +
             ". Declare varies as \"points\", or give every run the same points";
    }
  }
  return "the points of " + name + " moved. Declare varies as \"points\"";
}

// The axes that the run states of a frame: of length 1, at right angles and right-handed.  Its message names the run,
// which that of the whole study could not.
void check_axes(const gamut_writer& w, const ex::Frame& f, const Run& r) {
  ex::FrameAxes axes;
  for (std::size_t k = 0; k < 3; ++k) {
    const std::string& name = f.axes[k];
    if (name.empty()) continue;
    ex::AxisNumbers v = {};
    if (name == ex::kSameAsParent) {
      v[k] = 1;
    } else if (const ConstantGiven* c = constant_named(w, name)) {
      std::copy(c->real.begin(), c->real.end(), v.begin());
    } else {
      const Given& g = *r.values.at(name);
      const bool whole = g.reason == ex::kPresent && std::all_of(g.codes.begin(), g.codes.end(), [](std::uint8_t code) { return code == ex::kPresent; });
      if (!whole) continue;
      const bool narrow = quantity_named(w, name)->dtype == DType::Float32;
      for (std::size_t i = 0; i < 3; ++i) v[i] = narrow ? static_cast<double>(static_cast<float>(g.values.real(i))) : g.values.real(i);
    }
    axes[k] = v;
  }
  try {
    ex::check_frame_axes(f, axes, "");
  } catch (const Error& e) {
    throw Error(e.rule(), plain(e.what()), e.path());
  }
}

// Checks a run whole, and gives it the values that came on its meshes.
// left: what lies on them and was not declared.
void check_run(gamut_writer& w, Run& r, std::set<std::string>& left) {
  for (auto& [name, given_mesh] : r.meshes) {
    const DeclaredMesh& d = *w.mesh(name);
    Shaped& m = *given_mesh;
    require(d.positions.empty(), name + " takes its points from " + d.positions + " in every run; give that, and leave the mesh out", name);
    const auto known = w.known.find(name);
    const bool none = m.none != ex::kPresent;
    if (none && known != w.known.end()) m.dimensions = known->second->dimensions;
    if (known != w.known.end() && d.varies != "mesh") {
      const Shaped& f = *known->second;
      require(m.same_cells(f), name + " has other points or cells than before. If every run has a mesh of its own, "
                                      "declare varies as \"mesh\"", name);
      require(!d.varies.empty() || m.same_points(f), [&, &called = name] { return moved(m, f, called, w.first); }, name);
    }
    require(w.gamut1 || none || m.n_points > 0, name + " has no points. For a run that has no mesh, give the reason in its "
                                                       "place, such as \"failed\"", name);
    if (w.gamut1 && d.varies == "mesh" && w.file->writer->schema().rows > 0) {
      const bool cells = w.file->writer->schema().mesh.has_cells == 1;
      require(cells == (m.n_cells > 0), name + (cells ? " has no cells, and those of the runs before have"
                                                      : " has cells, and those of the runs before have none") +
                                            "; in gamut/1 every run's mesh has cells or none has. Use format gamut/2 for both", name);
    }
    if (known != w.known.end()) {
      require(m.dimensions == known->second->dimensions,
              name + " has " + std::to_string(m.dimensions) + " coordinates per point, and had " +
                  std::to_string(known->second->dimensions), name);
    }
    if (m.shape_id) {
      require(!d.varies.empty(), name + " is the same in every row, so its shapes have no IDs; leave shape_id out", name);
      require(d.group.empty(), name + ": the label " + d.group + " says which shape each run has; leave shape_id out", name);
      require(!w.gamut1, "gamut/1 gives shapes no IDs; leave shape_id out", name);
      require(*m.shape_id >= 0, name + ": a shape_id is not negative", name);
    }
    if (!d.group.empty()) {
      require(r.labels.count(d.group) != 0, d.group + " is missing; it says which shape of " + name + " the run has", d.group);
    }
    if (const auto key = shape_key(w, d, m, r)) {
      if (w.added == w.before() && m.shape_id && w.base != nullptr && w.base->plain.count(name) != 0) know_shapes(w, d);
      auto& all = w.shapes[name];
      const auto before = all.find(*key);
      const std::string shape = d.group.empty() ? "the shape " + *key : "that of " + d.group + " \"" + *key + "\"";
      if (before != all.end()) {
        const auto held = whole(w, name, *before->second);
        const Shaped& b = *held;
        const auto is = [](const Shaped& s) {
          return s.none == ex::kPresent ? std::string("has points") : "is \"" + std::string(kReasonWords[s.none]) + "\"";
        };
        require(m.none == b.none, name + ": " + shape + " " + is(m) + " in this run, and " + is(b) + " in an earlier one", name);
        // Where only the points vary, the cells and labels were compared with the first mesh's.
        bool same = none || ((d.varies == "points" || m.same_cells(b)) && m.same_points(b));
        for (const LabelGiven& l : w.labels) {
          if (l.mesh != name || d.varies == "points") continue;
          const OnMesh *now = on_mesh(m, l.place, l.name), *then = on_mesh(b, l.place, l.name);
          same = same && (now == nullptr || (then != nullptr && now->texts == then->texts && now->values.bytes == then->values.bytes));
        }
        require(same, name + " differs from " + shape + " that was given before" +
                          (d.group.empty() ? "" : "; each has one shape, so give another shape a " + d.group + " of its own"), name);
      }
    }
    if (w.added > 0 && !d.varies.empty() && d.group.empty() && !w.gamut1) {
      require(m.shape_id.has_value() == !w.shapes[name].empty(), name + ": give shape_id for every run or for none", name);
    }
    if (!w.gamut1) {
      check_stored(m.points, {}, DType::Float64, name, [&](std::size_t i) {
        return " at point " + std::to_string(n64(i) / m.dimensions + w.first);
      });
    }
    const Names has = none ? Names() : coordinates_of(d, m.dimensions);
    const auto radius = static_cast<std::size_t>(std::find(has.begin(), has.end(), "r") - has.begin());
    for (std::size_t i = radius; radius < has.size() && i < m.points.size(); i += has.size()) {
      require(!(m.points.real(i) < 0), [&, &called = name] {
        return "point " + std::to_string(n64(i / has.size()) + w.first) + " of " + called + " has r " + format_f64(m.points.real(i)) +
               ", and r is the distance from the cylindrical axis, never negative";
      }, name);
    }
    // Its labels, and the arrays that are the run's values.
    for (const LabelGiven& l : w.labels) {
      if (l.mesh != name || none) continue;
      const OnMesh* o = on_mesh(m, l.place, l.name);
      const bool first = known == w.known.end() || d.varies == "mesh";
      if (o == nullptr) {
        require(!first, l.name + " is missing: it is declared for the " + l.place + "s of " + name +
                            ", and comes with the arrays on that mesh", l.name);
        continue;
      }
      const std::size_t n = static_cast<std::size_t>(m.sites(l.place));
      require((o->texts ? o->texts->size() : o->values.size()) == n && (o->texts || o->values.shape.size() == 1),
              l.name + " needs one value per " + l.place + " of " + name + ", " + std::to_string(n), l.name);
      if (first && !w.gamut1) {
        for (std::size_t i = 0; o->texts && i < n; ++i) ex::check_category((*o->texts)[i], l.name);
        if (!o->texts) {
          check_stored(o->values, {}, o->values.dtype, l.name,
                       [&](std::size_t i) { return " at " + l.place + " " + std::to_string(n64(i) + w.first); });
        }
      }
      if (l.categories.empty()) {
        require(!o->texts, l.name + " is text; declare its categories", l.name);
        require(o->values.dtype == DType::Int64, l.name + " needs whole numbers, or categories and text", l.name);
      } else {
        require(o->texts.has_value(), l.name + " has categories, so give each " + l.place + " its category as text and "
                                               "not a number", l.name);
        if (first) need_listed(l, *o->texts);
      }
      if (first) continue;
      const OnMesh& f = *on_mesh(*known->second, l.place, l.name);
      require(o->texts == f.texts && o->values.bytes == f.values.bytes,
              l.name + " is another than before on " + name + ", which has the same cells in every run", l.name);
    }
    for (OnMesh& o : m.data) {
      const Quantity* q = quantity_named(w, o.name);
      const LabelGiven* l = label_named(w, o.name);
      if (l != nullptr && l->mesh == name && l->place == o.place) continue;
      if (q == nullptr || q->mesh != name || q->place != o.place || o.texts) {
        const std::string what = o.name + " (" + (o.place == "cell" ? "in the cells of " : "at the nodes of ") +
                                 (w.gamut1 ? "the mesh" : name) + ")";
        if (w.told.count(what) == 0) left.insert(what);
        continue;
      }
      require(r.values.count(o.name) == 0, o.name + " is given twice, on " + name + " and by itself", o.name);
      const std::string from = m.with_units ? field_read_from(o.name, o.values.bytes) : std::string();
      if (!from.empty()) w.brought.emplace(o.name, from);
      auto v = std::make_shared<Given>();
      v->values = std::move(o.values);
      r.values[o.name] = std::move(v);
    }
  }
  for (const DeclaredMesh& d : w.meshes) {
    if (r.meshes.count(d.name) != 0 || (d.varies.empty() && w.known.count(d.name) != 0)) continue;
    throw Error("", d.name + (d.varies.empty()  ? " is missing; it is declared, and comes with the first run"
                              : d.group.empty() ? " is missing, and it varies from run to run" +
                                                  std::string(d.varies == "mesh" && !w.gamut1 ? ". For a run that has none, give the reason in its place, such as \"failed\"" : "")
                                                : " is missing; give the mesh of its " + d.group + " with every run. It is stored once"),
                d.name);
  }
  for (const Quantity& q : w.quantities) {
    const auto at = r.values.find(q.name);
    const auto on = q.mesh.empty() ? r.meshes.end() : r.meshes.find(q.mesh);
    if (on != r.meshes.end() && on->second->none != ex::kPresent) {
      // No points and so no values: the reason stands with the shape, once.
      const std::uint8_t why = on->second->none;
      require(at == r.values.end() || at->second->reason != ex::kPresent,
              q.name + " is given, and the run has no " + q.mesh + ", which is \"" + kReasonWords[why] + "\"", q.name);
      require(at == r.values.end() || at->second->reason == why,
              q.name + (at == r.values.end() ? "" : std::string(" is \"") + kReasonWords[at->second->reason]) + "\", and the " + q.mesh +
                  " that it is on is \"" + kReasonWords[why] + "\". Without points there is no place for a reason of its own; "
                  "leave it out, or say it in a label", q.name);
      auto v = std::make_shared<Given>();
      v->reason = why;
      r.values[q.name] = std::move(v);
      continue;
    }
    if (at == r.values.end()) {
      const std::string found = elsewhere(w, r, q), use = use_of(w, q.name);
      throw Error("", q.name + (!found.empty() ? " is not where it was declared" + found
                                : !use.empty() ? " is missing; it is " + use + (q.input() ? "" : ". Where a run does not have it, give the "
                                                                                                "reason, such as \"failed\"")
                                : q.input()    ? " is missing; every run has its inputs" + by_column(w)
                                : w.gamut1     ? " is missing; for a result that the run does not have, give NaN"
                                               : " is missing; for a result that the run does not have, give the reason, "
                                                 "such as \"failed\", or NaN"), q.name);
    }
    Given& v = *at->second;
    const auto found_why = r.reasons.find(q.name);
    const Why* why = found_why == r.reasons.end() ? nullptr : &found_why->second;
    if (why != nullptr) {
      require(!q.input(), q.name + " is an input, which is never missing" + by_column(w), q.name);
      require(!w.gamut1, q.name + ": gamut/1 has no place for why a value is missing. Give NaN alone, and say it in a label; or use "
                                  "format gamut/2, which keeps the reason", q.name);
      require(v.reason == ex::kPresent, q.name + " is given as \"" + kReasonWords[v.reason] + "\" and has reasons too; give one of the "
                                            "two", q.name);
    }
    // One number is there or it is not.  Of several, a word is for those that are NaN.
    const bool one = why != nullptr && why->each && v.reason == ex::kPresent && v.values.shape.empty();
    require(!one || *why->each != ex::kPresent || !std::isnan(v.values.real(0)),
            q.name + " is NaN, and its reason \"\" says that it is there; give the reason why it is not", q.name);
    require(!one || *why->each == ex::kPresent || std::isnan(v.values.real(0)),
            q.name + " is given a value and the reason \"" + kReasonWords[why != nullptr && why->each ? *why->each : 0] + "\" for having none. Give NaN "
            "or the reason in its place to leave the value out, or keep it without a reason and say in a label what is wrong with it", q.name);
    // One NaN is how a run says that it has no value of a result, also of a field.
    if (!q.input() && v.reason == ex::kPresent && v.values.shape.empty() && std::isnan(v.values.real(0)) &&
        (w.gamut1 || q.dtype != DType::Int64) && (why == nullptr || why->each)) {
      v.reason = why != nullptr ? *why->each : ex::kUnspecified;
      if (why == nullptr && !w.gamut1) r.unstated[q.name] += values_in(w, q, r, w.known) * q.columns();
      if (why != nullptr) r.stated[q.name] = {v.reason, true};
    }
    if (v.reason != ex::kPresent) {
      require(!q.input(), q.name + " is an input, which is never missing" + by_column(w), q.name);
      require(q.dtype != DType::Int64, q.name + " is int64, which has no missing values; declare it as float64", q.name);
      require(!w.gamut1 || v.reason == ex::kUnspecified,
              q.name + ": gamut/1 has no place for why a value is missing, \"" + kReasonWords[v.reason] +
                  "\". Give NaN, and say it in a label; or use format gamut/2, which keeps the reason", q.name);
      continue;
    }
    Shape want;
    const Shaped* m = nullptr;
    if (!q.mesh.empty()) {
      const auto own = r.meshes.find(q.mesh);
      m = own != r.meshes.end() ? own->second.get() : w.known.count(q.mesh) != 0 ? w.known.at(q.mesh).get() : nullptr;
      require(m != nullptr, q.name + " needs " + q.mesh + ", which was not given yet", q.name);
      want.push_back(m->sites(q.place));
      require(q.place != "cell" || m->n_cells > 0 || w.mesh(q.mesh)->varies == "mesh",
              q.name + " is declared in the cells of " + q.mesh + ", which has none", q.name);
      // Without a frame of its own it is along the coordinates of the mesh.
      if (!w.gamut1 && q.frame.empty() && !q.directions.empty()) {
        const Names has = coordinates_of(*w.mesh(q.mesh), m->dimensions);
        for (const std::string& d : q.directions) {
          require(std::find(has.begin(), has.end(), d) != has.end(),
                  q.name + " has the direction " + d + ", and the points of " + q.mesh + " have " +
                      (w.mesh(q.mesh)->coordinates.empty() ? std::to_string(m->dimensions) + " coordinates"
                                                           : "the coordinates " + listed(has) + ". One along another direction names the frame"), q.name);
        }
      }
    }
    for (const std::string& a : q.axes) {
      for (const AxisGiven& x : w.axes) {
        if (x.name == a) want.push_back(x.size());
      }
    }
    if (q.length > 0) want.push_back(q.length);
    if (!q.directions.empty()) want.push_back(n64(q.directions.size()));
    if (v.values.shape != want) {
      std::string per;
      if (m != nullptr) per = ", one per " + q.place + " of " + q.mesh;
      if (!q.directions.empty()) {
        per += (m != nullptr ? " and direction " : ", one along each of ") + listed(q.directions);
        if (v.values.shape.size() == want.size() && v.values.shape.front() == want.front()) {
          throw Error("", q.name + " needs " + std::to_string(q.directions.size()) + " columns, " + listed(q.directions) +
                              ", and has " + std::to_string(v.values.shape.back()), q.name);
        }
      }
      throw Error("", q.name + " needs " + shape_words(want) + per + ", not " + shape_words(v.values.shape), q.name);
    }
    need_fits(v.values, q.dtype.value_or(DType::Float64), q.name, !w.gamut1 || q.input(), w.added_to);
    if (w.base != nullptr && q.dtype == DType::Float32 && v.values.dtype == DType::Float64) {
      for (std::size_t i = 0; i < v.values.size(); ++i) {
        const double x = v.values.real(i);
        if (std::isfinite(x) && static_cast<double>(static_cast<float>(x)) != x) w.rounded.insert(q.name);
      }
    }
    const bool nan_allowed = w.gamut1 && !q.input();
    const Where where = [&](std::size_t i) {
      if (m == nullptr) return std::string();
      const std::size_t each = v.values.size() / static_cast<std::size_t>(m->sites(q.place));
      return " at " + q.place + " " + std::to_string(n64(i / each) + w.first);
    };
    if (!w.gamut1 && !q.input()) {
      std::uint64_t unstated = 0;
      v.codes = codes_of(v.values, q, why, where, unstated);
      if (unstated > 0) r.unstated[q.name] += unstated;
    }
    if (why != nullptr && why->each && *why->each != ex::kPresent) r.stated[q.name] = {*why->each, !v.codes.empty()};
    v.values.visit([&](const auto* p, std::size_t n) {
      for (std::size_t i = 0; i < n; ++i) {
        const auto x = static_cast<double>(p[i]);
        if (std::isfinite(x) || ((nan_allowed || !v.codes.empty()) && std::isnan(x))) continue;
        throw Error("", q.name + " holds " + (std::isnan(x) ? "NaN" : "infinity") + where(i) +
                            (q.input() ? ", and an input is a number" + (std::isnan(x) ? by_column(w) : std::string()) : ""), q.name);
      }
    });
    if (!w.gamut1) check_stored(v.values, v.codes, q.dtype.value_or(v.values.dtype), q.name, where);
    check_deviations(v.values, q);
  }
  for (const FrameGiven& f : w.frames) check_axes(w, f.frame, r);
  for (const auto& [name, why] : r.reasons) {
    const Quantity* q = quantity_named(w, name);
    Names results;
    for (const Quantity& x : w.quantities) {
      if (!x.input()) results.push_back(x.name);
    }
    require(q != nullptr, name + " has reasons and is no declared result; " +
                              (results.empty() ? "none is" : quoted(results) + (results.size() == 1 ? " is" : " are")), name);
    const auto on = r.meshes.find(q->mesh);
    require(on == r.meshes.end() || on->second->none == ex::kPresent,
            name + " has reasons, and the run has no " + q->mesh + ", so it has no values", name);
  }
  for (const LabelGiven& l : w.labels) {
    if (l.on_mesh()) continue;
    require(r.labels.count(l.name) != 0, l.name + " is missing; every run has its labels", l.name);
    if (!w.gamut1) ex::check_category(r.labels.at(l.name), l.name);
  }
}

std::string not_stored(const std::set<std::string>& left) {
  Names shown;
  for (const std::string& what : left) {
    if (shown.size() < 12) shown.push_back(what);
  }
  const std::size_t rest = left.size() - shown.size();
  return "not declared, so not stored: " +
         (rest == 0 ? listed(shown) : listed(shown, ",") + " and " + std::to_string(rest) + " more");
}

// Writes a study of this run in memory, by all the rules of its file: what is accepted
// now is not refused once every run is there.  The first run is tried so, and each that brings
// a mesh of its own; of the others only the values are new, and those were checked.
void rehearse(const gamut_writer& w, const Run& r) {
  auto known = w.known;
  bool other = false;
  Run mine = r;
  for (const auto& [name, m] : r.meshes) {
    // The labels of a mesh that has the same cells in every run came with its first.
    if (m->none == ex::kPresent && (w.mesh(name)->varies == "mesh" || known.count(name) == 0)) known[name] = m;
    const auto shapes = w.shapes.find(name);
    const auto key = shape_key(w, *w.mesh(name), *m, r);
    const bool again = key && shapes != w.shapes.end() && shapes->second.count(*key) != 0;
    if (again) mine.meshes[name] = shapes->second.at(*key);   // stored once, as assemble reads it
    other = other || (w.mesh(name)->varies == "mesh" && !again);
  }
  const bool joined = w.base != nullptr && !w.base->tried;   // what the study that it is added to says otherwise
  if (w.added > w.before() && !other && !joined) return;
  std::vector<Run> runs{mine};
  if (w.base == nullptr) runs.front().id.reset();   // it was checked against all others
  Builder b;
  begin(w, b, false);
  assemble(w, b.x, runs, known, false);
  check_ready(b.x);
  if (!joined) return;
  join(w, b.x->study);
  w.base->tried = true;
}

// Takes a run that was accepted into the study.  places: where what it brought is kept.
void settle(gamut_writer& w, Run r, const Places& places) {
  // What stays of its meshes: the first whole, and of others what differs.
  for (auto& [name, m] : r.meshes) {
    const DeclaredMesh& d = *w.mesh(name);
    const bool first = m->none == ex::kPresent && w.known.emplace(name, m).second;
    if (const auto key = shape_key(w, d, *m, r)) {
      const auto before = w.shapes[name].emplace(*key, m);
      if (!before.second) {
        m = before.first->second;
        continue;
      }
    }
    // Arrays that nobody declared are not stored.
    m->data.erase(std::remove_if(m->data.begin(), m->data.end(), [&, &mesh = name](const OnMesh& o) {
      const LabelGiven* l = label_named(w, o.name);
      return l == nullptr || l->mesh != mesh || l->place != o.place;
    }), m->data.end());
    if (first) continue;
    if (d.varies == "points") {
      m->types.clear();
      m->offsets.clear();
      m->connectivity.clear();
      m->point_ids.clear();
      m->cell_ids.clear();
      m->data.clear();
    }
    if (w.gamut1) continue;
    if (const auto at = places.find(m.get()); at != places.end() && at->second.bytes > kWorthKeeping) {
      auto light = std::make_shared<Shaped>();
      light->n_points = m->n_points;
      light->n_cells = m->n_cells;
      light->dimensions = m->dimensions;
      light->shape_id = m->shape_id;
      light->none = m->none;
      light->corners = m->n_corners();
      light->kept = at->second;
      if (const auto key = shape_key(w, d, *m, r)) w.shapes[name][*key] = light;
      m = std::move(light);
    }
  }
  for (auto& [name, v] : r.values) {
    const auto at = places.find(v.get());
    if (at == places.end() || at->second.bytes <= kWorthKeeping) continue;
    auto light = std::make_shared<Given>();
    light->values.dtype = v->values.dtype;
    light->reason = v->reason;
    light->kept = at->second;
    v = std::move(light);
  }
  for (auto at = r.meshes.begin(); at != r.meshes.end();) {
    at = w.mesh(at->first)->varies.empty() ? r.meshes.erase(at) : std::next(at);
  }
  for (const auto& [name, n] : r.unstated) {
    if (n == 0) continue;
    w.unstated[name] += n;
    if (w.first_unstated < 0) w.first_unstated = w.added + w.first;
  }
  for (const auto& [name, one] : r.stated) {
    const auto at = w.stated.emplace(name, one).first;
    at->second.second = at->second.second || one.second;
  }
  if (r.id) w.ids.insert(*r.id);
  ++w.added;
  w.reported = false;
  if (!w.gamut1) w.runs.push_back(std::move(r));
}

std::int64_t add_run(gamut_writer& w, std::optional<std::int64_t> id, std::string& remark) {
  Run& r = run_of(w);
  const std::string which = "run " + std::to_string(w.added + w.first) + ": ";
  const auto types = w.types;
  std::int64_t out = 0;
  std::set<std::string> left;
  Places places;
  w.rounded.clear();
  w.brought.clear();
  try {
    r.id = id;
    if (id) {
      require(!w.gamut1, "gamut/1 numbers its rows itself; leave row_id out");
      require(*id >= 0, "a row_id is not negative");
      require(w.ids.count(*id) == 0, "the row_id " + std::to_string(*id) + " is used already");
    }
    if (w.base != nullptr && w.added == w.before()) {
      require(id || w.base->counted, "the rows of " + w.path + " have IDs of their own, so give row_id");
      if (id && w.base->counted) {
        require(*id >= w.before(), "the row_id " + std::to_string(*id) + " is used already");
        for (std::int64_t k = 0; k < w.before(); ++k) w.ids.insert(k);
      }
    } else {
      require(w.gamut1 || w.added == 0 || id.has_value() == !w.ids.empty(), "give row_id for every run or for none");
    }
    check_run(w, r, left);
    if (!w.gamut1) {
      rehearse(w, r);
      places = keep(w, r);
    }
    out = w.gamut1 ? add_one(w, r) : id.value_or(w.added);
  } catch (const Error& e) {
    if (w.base != nullptr && w.added == w.before() && w.base->counted) w.ids.clear();
    if (w.gamut1 && w.added == 0 && w.mesh_stored && !w.added_to) {
      // The file has the mesh of the run that was refused, so it is begun again.
      gamut_abandon(w.file, 1);
      w.file = nullptr;
      w.mesh_stored = false;
      begin_file(w);
      add_notes_one(w, w.notes);
    }
    w.types = types;
    if (w.gamut1 && w.added_to && w.mesh_stored && w.known.empty() && !r.meshes.empty()) {
      w.known.insert(*r.meshes.begin());   // the file has it now
    }
    w.run.reset();
    throw Error(e.rule(), which + e.what(), e.path());
  }
  if (!left.empty()) {
    remark = not_stored(left);
    w.told.insert(left.begin(), left.end());
  }
  for (const std::string& name : w.rounded) {
    if (!w.told.insert(name + " rounded").second) continue;
    remark += (remark.empty() ? "" : ". ") + name + " is float32 in the file, so its float64 values are rounded";
  }
  for (const auto& [name, from] : w.brought) {
    if (!w.told.insert(name + " brought").second) continue;
    remark += (remark.empty() ? "" : ". ") + name + " was not given by itself, and its values on the mesh are those of " + from +
              ". If this run has its own, give them with it";
  }
  for (const LabelGiven& l : w.labels) {
    if (l.on_mesh()) continue;
    const std::string said = no_reason(l, r.labels.at(l.name));
    if (!said.empty() && w.told.insert(said).second) remark += (remark.empty() ? "" : ". ") + said;
  }
  // A category that nobody listed is kept, and said: "convergd" would make the run one that tools leave out,
  // and "wing_a" beside "wing_A" a member with a shape of its own.
  for (const LabelGiven& l : w.labels) {
    if (l.on_mesh() || l.categories.empty() || (w.gamut1 && w.added_to)) continue;   // a gamut/1 file does not say whether it was listed
    if (w.base != nullptr && l.role == "group") continue;   // a new member is why runs are added
    const std::string& given_text = r.labels.at(l.name);
    if (std::find(l.categories.begin(), l.categories.end(), given_text) != l.categories.end()) continue;
    if (!w.told.insert(l.name + ": " + given_text).second) continue;
    remark += (remark.empty() ? "" : ". ") + not_listed(l, given_text);
  }
  settle(w, std::move(r), places);
  w.run.reset();
  return out;
}

// --- Columns -------------------------------------------------------------------------------

gamut_writer& columns_of(gamut_writer& w) {
  start(w);
  if (w.borrowed && !w.column) {
    // The caller may have released it, saved it or added axes meanwhile.
    const ex::Study& study = ex::capi::buildable(w.columns);
    w.axes.clear();
    for (const ex::Axis& a : study.axes) {
      AxisGiven known;
      known.name = a.name;
      w.axes.push_back(std::move(known));
    }
  }
  require(w.state == State::Columns, "this study is written run by run; give its rows first to add columns");
  return w;
}

gamut_writer::Column& column_of(gamut_writer& w, gamut_writer::Column::What what, const char* begins) {
  columns_of(w);
  require(w.column && w.column->what == what, std::string("none was begun; ") + begins + " begins one");
  return *w.column;
}

void need_none(const gamut_writer& w) {
  if (!w.column) return;
  throw Error("", (w.column->what == gamut_writer::Column::What::Mesh ? w.column->mesh.name : w.column->quantity.name) +
                      " was begun and not ended");
}

// Declares `q` as it will be once its values are there, and takes it back: what the
// study refuses of it is refused before its values are given.
void rehearse(gamut_exchange* x, const Quantity& q, DType t) {
  std::vector<ex::Quantity>& all = x->study.quantities;
  const ex::Before before(x->study);
  const auto back = [&] {
    x->pending.reset();
    before.restore(x->study);
  };
  try {
    for (std::size_t c = 0; c < q.columns(); ++c) {
      begin_values(x, q, c, t);
      ex::Quantity declared = x->pending->quantity();
      with(x, [](auto* s, auto* e) { return gamut_exchange_discard_quantity(s, e); });
      all.push_back(std::move(declared));
      state(x, q, c);
    }
    make_with(x, q);
    relate(x, q, targets(x->study, q));
    group_runs(x, q);
  } catch (...) {
    back();
    throw;
  }
  back();
}

void add_shape(gamut_writer& w, ShapedPtr m) {
  auto& c = column_of(w, gamut_writer::Column::What::Mesh, "gamut_writer_begin_mesh");
  const std::string& name = c.mesh.name;
  const auto k = static_cast<std::size_t>(c.given);
  require(m->dimensions == c.dimensions, name + " was begun with " + std::to_string(c.dimensions) +
                                             " coordinates per point, and shape " + std::to_string(c.given + w.first) +
                                             " has " + std::to_string(m->dimensions), name);
  require(k < c.shape_ids.size(), name + " has " + std::to_string(c.shape_ids.size()) + " shapes, and another is given", name);
  if (c.mesh.varies.empty()) {
    c.one = std::move(m);
    ++c.given;
    return;
  }
  if (c.mesh.varies == "points") {
    if (c.one == nullptr) {
      with(w.columns, [&](auto* s, auto* e) {
        return gamut_exchange_begin_moving_support(s, name.c_str(), c.mesh.units.c_str(), c.dimensions,
                                                   c.shape_ids.data(), n64(c.shape_ids.size()), m->point_ids.data(),
                                                   m->n_points, c.shape_of_row.data(), n64(c.shape_of_row.size()),
                                                   or_null(c.mesh.group), e);
      });
      c.open = true;
      c.one = m;
    }
    require(m->same_cells(*c.one), name + ": shape " + std::to_string(c.given + w.first) +
                                       " has other points or cells than the first; give varies as \"mesh\"", name);
    write_shape(w.columns, c.shape_ids[k], *m, false);
  } else {
    require(m->n_points == c.n_points[k] && m->n_cells == c.n_cells[k],
            name + ": shape " + std::to_string(c.given + w.first) + " has " + std::to_string(m->n_points) + " points and " +
                std::to_string(m->n_cells) + " cells, and was counted as " + std::to_string(c.n_points[k]) + " and " +
                std::to_string(c.n_cells[k]), name);
    write_shape(w.columns, c.shape_ids[k], *m, true);
  }
  ++c.given;
}

void append(ex::QuantitySupply& to, std::int64_t at, DType t, const std::vector<unsigned char>& bytes,
            const std::vector<std::uint8_t>& codes) {
  const std::size_t n = bytes.size() / dtype_size(t);
  if (n == 0) return;
  try {
    to.check_block(at, n, codes.size());
    const std::uint8_t* why = codes.empty() ? nullptr : codes.data();
    if (t == DType::Float32) to.append(reinterpret_cast<const float*>(bytes.data()), n, why);
    else if (t == DType::Int64) to.append(reinterpret_cast<const std::int64_t*>(bytes.data()), n, why);
    else to.append(reinterpret_cast<const double*>(bytes.data()), n, why);
  } catch (const Error& e) {
    throw Error(e.rule(), plain(e.what()), e.path());
  }
}

void add_part(gamut_writer& w, const Numbers& v, const std::uint8_t* reasons) {
  auto& c = column_of(w, gamut_writer::Column::What::Quantity, "gamut_writer_begin_quantity");
  const Quantity& q = c.quantity;
  const std::int64_t all = w.n_rows();
  if (all == 0 && v.size() == 0) return;     // the values of no rows, whatever their shape
  std::vector<std::int64_t> one = c.row;
  const ex::Study& study = w.columns->study;
  const ex::Support* mesh = q.mesh.empty() ? nullptr : study.find_support(q.mesh);
  if (mesh != nullptr && mesh->changing()) {
    require(c.rows < all, q.name + " has " + std::to_string(all) + " rows, and more are given", q.name);
    std::int64_t k = 0;
    mesh->selectors.read(static_cast<std::size_t>(c.rows), 1, &k);
    const auto i = static_cast<std::size_t>(k);
    one.front() = n64(q.place == "cell" ? ex::instance_cells(*mesh, i).count : ex::instance_sites(*mesh, i).count);
  }
  std::int64_t rows = 1;
  Shape got = v.shape;
  if (got.size() == one.size() + 1) {
    rows = got.front();
    got.erase(got.begin());
    require(mesh == nullptr || !mesh->changing() || rows == 1,
            q.name + ": " + q.mesh + " is another mesh in each row, so give its values one row at a time", q.name);
  }
  // One NaN is a row that has nothing of a field, as with runs, also where it has no mesh.
  if (v.shape.empty() && !one.empty() && !q.input() && c.dtype != DType::Int64 && std::isnan(v.real(0))) {
    Numbers none;
    none.dtype = c.dtype;
    none.shape = one;
    const std::size_t n = product(one);
    none.bytes.resize(n * dtype_size(c.dtype));
    for (std::size_t i = 0; i < n; ++i) {
      if (c.dtype == DType::Float32) {
        const float nan = std::numeric_limits<float>::quiet_NaN();
        std::memcpy(none.bytes.data() + i * sizeof nan, &nan, sizeof nan);
      } else {
        const double nan = std::numeric_limits<double>::quiet_NaN();
        std::memcpy(none.bytes.data() + i * sizeof nan, &nan, sizeof nan);
      }
    }
    const std::vector<std::uint8_t> why(n, reasons == nullptr ? std::uint8_t{ex::kPresent} : *reasons);
    require(reasons == nullptr || *reasons != ex::kPresent, q.name + " is NaN, and its reason says that it is there", q.name);
    add_part(w, none, reasons == nullptr ? nullptr : why.data());
    return;
  }
  if (got != one) {
    throw Error("", q.name + " needs " + shape_words(one) + " for one row, or rows of them, not " + shape_words(v.shape),
                q.name);
  }
  require(c.rows + rows <= all, q.name + " has " + std::to_string(all) + " rows, and more are given", q.name);
  require(q.dtype || c.dtype != DType::Float32 || v.dtype == DType::Float32,
          q.name + " is stored as float32, the type of its first values, and " + dtype_name(v.dtype) +
              " is given now. Give its dtype, \"float64\" to keep them or \"float32\" to round", q.name);
  need_fits(v, c.dtype, q.name);
  const std::size_t per_row = v.size() / static_cast<std::size_t>(std::max<std::int64_t>(rows, 1));
  const Where where = [&](std::size_t i) {
    std::string out = " in row " + std::to_string(c.rows + n64(i / per_row) + w.first);
    if (mesh != nullptr) out += ", " + q.place + " " + std::to_string(n64(i % per_row / (per_row / static_cast<std::size_t>(one.front()))) + w.first);
    return out;
  };
  // Before anything is written, so that a refused part leaves nothing behind.
  std::vector<std::uint8_t> codes;
  std::uint64_t unstated = 0;
  if (q.input()) {
    require(reasons == nullptr || std::all_of(reasons, reasons + v.size(), [](std::uint8_t c) { return c == ex::kPresent; }),
            q.name + " is an input, which is never missing. Without a role it can be, with the reason", q.name);
    v.visit([&](const auto* p, std::size_t n) {
      for (std::size_t i = 0; i < n; ++i) {
        const auto x = static_cast<double>(p[i]);
        if (std::isfinite(x)) continue;
        throw Error("", q.name + " holds " + (std::isnan(x) ? "NaN" : "infinity") + where(i) + ", and an input is a number" +
                            (std::isnan(x) ? ". Without a role it can be missing, with the reason" : ""), q.name);
      }
    });
  } else {
    Why why;
    if (reasons != nullptr) {
      why.shape = v.shape;
      why.codes.assign(reasons, reasons + v.size());
    }
    why.each = reasons == nullptr ? c.each : std::nullopt;
    codes = codes_of(v, q, reasons != nullptr || c.each ? &why : nullptr, where, unstated);
  }
  check_stored(v, codes, c.dtype, q.name, where);
  check_deviations(v, q);
  const std::size_t k = q.columns(), n = v.size() / k;
  for (std::size_t i = 0; i < k; ++i) {
    std::vector<std::uint8_t> own(k == 1 || codes.empty() ? 0 : n);
    for (std::size_t j = 0; j < own.size(); ++j) own[j] = codes[j * k + i];
    append(i == 0 ? *w.columns->pending : c.others[i - 1], c.values, c.dtype, as(v, c.dtype, i, k), k == 1 ? codes : own);
  }
  c.values += n64(n);
  c.rows += rows;
  c.unstated += unstated;
  c.missing = c.missing || !codes.empty();
}

// Ends what was begun.  What it still lacks is said first, and can then be given; any other
// refusal takes it back whole.
void end_column(gamut_writer& w) {
  columns_of(w);
  require(w.column.has_value(), "nothing was begun");
  auto& c = *w.column;
  const bool mesh = c.what == gamut_writer::Column::What::Mesh;
  const std::string name = mesh ? c.mesh.name : c.quantity.name;
  const std::int64_t want = mesh ? n64(c.shape_ids.size()) : w.n_rows(), got = mesh ? c.given : c.rows;
  require(got == want, name + " has " + std::to_string(want) + (mesh ? " shape" : " row") + (want == 1 ? "" : "s") + ", and " +
                           std::to_string(got) + " were given", name);
  // The first shape says which points and cells they all have.
  require(!mesh || c.one != nullptr || c.mesh.varies == "mesh", name + " has no shape; give at least one, also without rows",
          name);
  if (!c.open) {
    c.before.emplace(w.columns->study);
    c.open = true;
  }
  try {
    if (mesh) {
      if (c.mesh.varies.empty()) {
        add_fixed(w.columns, c.mesh, *c.one, c.positions, c.reference);
      } else {
        with(w.columns, [](auto* s, auto* e) { return gamut_exchange_finish_support(s, e); });
        if (c.mesh.varies == "points") set_cells(w.columns, name, *c.one);
      }
      show(w.columns, name, c.mesh.shown);
      place_mesh(w.columns, c.mesh, c.dimensions);
    } else {
      const Quantity& q = c.quantity;
      finish_values(w.columns);
      state(w.columns, q, 0);
      for (std::size_t i = 0; i < c.others.size(); ++i) {
        try {
          c.others[i].add_to(w.columns->study);
        } catch (const Error& e) {
          throw Error(e.rule(), plain(e.what()), e.path());
        }
        state(w.columns, q, i + 1);
      }
      make_with(w.columns, q);
      relate(w.columns, q, targets(w.columns->study, q));
      group_runs(w.columns, q);
      for (const ex::Support& m : w.columns->study.supports) {   // whose points it is, all of them by now
        if (!m.position_vector.empty() && m.position_vector == q.name) ex::position_components(w.columns->study, m);
      }
      if (c.unstated > 0) w.unstated[q.name] += c.unstated;
      if (w.borrowed && c.unstated > 0) {           // the caller closes the study, so it is said now
        tell(w.path, without_reason(w));
        w.unstated.clear();
      }
      if (c.each && *c.each != ex::kPresent && !c.missing && c.rows > 0) tell(w.path, without_missing(*c.each, q.name));
    }
    // While it can still be put right.
    if (!w.borrowed) ex::check_frames_about(w.columns->study, name, ex::Named::Whole);
  } catch (...) {
    w.drop();
    throw;
  }
  w.column.reset();
}

// A frame of a study that is written by column, with the vectors that it gives as numbers.
void add_frame_to(gamut_writer& w, const std::string& name, const Dict& d) {
  need_none(w);
  need_no_vector(w, name);
  need_no_axis(w, name);
  require(!declared(w, name), "\"" + name + "\" is declared already; every name is of one thing", name);   // as a label without its values yet
  const FrameGiven f = frame_in(name, d);
  need_frame(w, f.frame.parent, name);
  const ex::Study& s = w.columns->study;
  require(use_of(f.frame, ex::kSameAsParent).empty() ||
              (!s.find_quantity("same") && !s.find_support("same") && !s.find_axis("same") && !s.find_label("same") &&
               !s.find_mesh_label("same") && !s.find_frame("same") && !declared(w, "same")),
          name + ": \"same\" says that a part is that of the parent, and is also a name here", name);
  const ex::Before before(w.columns->study);
  try {
    add_frame(w.columns, f);
    for (const ConstantGiven& c : f.fixed) add_constant(w.columns, c);
    if (!w.borrowed) ex::check_frames(w.columns->study, ex::Named::Whole);
  } catch (...) {
    before.restore(w.columns->study);
    throw;
  }
}

// Declares one thing.  A gamut/2 study keeps what was said, for whoever finishes it.
void declare(gamut_writer& w, const std::string& k, const std::string& n, const Dict& d) {
  require(!n.empty(), "a declaration needs a name");
  require(!declared(w, n), "\"" + n + "\" is declared twice; every name is of one thing" +
                                (constant_named(w, n) == nullptr || use_of(w, n).empty() ? "" : ". The numbers of " + use_of(w, n) + " are a constant of that name"), n);
  if (k == "input" || k == "result") {
    w.quantities.push_back(quantity_in(w, n, d, k == "input", false));
  } else if (k == "mesh") {
    if (w.gamut1) {
      require(n == kOneMesh, "gamut/1 stores one mesh without a name of its own: call it \"mesh\", or use format "
                             "gamut/2 to keep \"" + n + "\"", n);
    }
    Entries e(d, n);
    const DeclaredMesh m = mesh_declared(w, n, e);
    e.done();
    w.meshes.push_back(m);
  } else if (k == "label" || k == "mesh_label") {
    w.labels.push_back(label_in(w, n, d, k == "mesh_label", false));
  } else if (k == "constant") {
    w.constants.push_back(constant_in(w, n, d));
  } else if (k == "axis") {
    require(!w.gamut1, "gamut/1 has no axes; use format gamut/2", n);
    w.axes.push_back(axis_in(n, d));
  } else if (k == "frame") {
    need_frames(w, "frames", n);
    FrameGiven f = frame_in(n, d);
    for (const ConstantGiven& c : f.fixed) {
      require(!declared(w, c.name) && c.name != n,
              n + ": " + use_of(f.frame, c.name) + " is given as numbers, whose constant is called \"" + c.name + "\", and that name is taken", n);
    }
    for (ConstantGiven& c : f.fixed) w.constants.push_back(std::move(c));
    f.fixed.clear();
    w.frames.push_back(std::move(f));
  } else {
    throw Error("", "a declaration is of an input, result, label, mesh, mesh_label, constant, axis or frame, not \"" + k + "\"");
  }
  if (!w.gamut1) w.said.push_back({k, n, d});
}

// --- Runs added to a gamut/2 study, and runs that a stopped program left -------------------------

// The vectors of the columns `all`, by name, each in the order of its directions; and what is in none.
struct Grouped {
  std::vector<std::vector<const ex::Quantity*>> vectors;
  std::vector<const ex::Quantity*> alone;
};
Grouped grouped(const ex::Study& s, bool constants) {
  Grouped out;
  std::map<std::string, std::size_t> at;
  for (const ex::Quantity& q : s.quantities) {
    if ((q.association == ex::Association::Constant) != constants) continue;
    const std::string& v = q.component.vector;
    if (v.empty() || s.find_quantity(v) != nullptr) {
      out.alone.push_back(&q);
      continue;
    }
    const auto put = at.emplace(v, out.vectors.size());
    if (put.second) out.vectors.emplace_back();
    out.vectors[put.first->second].push_back(&q);
  }
  for (auto& v : out.vectors) {
    std::stable_sort(v.begin(), v.end(), [](const ex::Quantity* a, const ex::Quantity* b) { return ByDirection()(a->component.axis, b->component.axis); });
  }
  return out;
}

// Whether one array with a column for each can be their values.
bool alike(const std::vector<const ex::Quantity*>& all) {
  const ex::Quantity& a = *all.front();
  return std::all_of(all.begin(), all.end(), [&](const ex::Quantity* q) {
    return q->units == a.units && q->association == a.association && q->support == a.support && q->axes == a.axes &&
           q->values.dtype() == a.values.dtype() && q->role == a.role && q->result == a.result && q->lower == a.lower &&
           q->upper == a.upper && q->component.frame == a.component.frame && q->relation.statistic == a.relation.statistic;
  });
}

Quantity known_quantity(const ex::Quantity& a) {
  Quantity q;
  q.name = a.name;
  q.units = a.units;
  q.role = a.result ? "result" : a.role;
  q.place = a.association == ex::Association::Node ? "node" : a.association == ex::Association::Cell ? "cell" : "row";
  q.mesh = a.support;
  q.axes = a.axes;
  q.dtype = a.values.dtype();
  q.lower = a.lower;
  q.upper = a.upper;
  q.statistic = a.relation.statistic;
  q.frame = a.component.frame;
  return q;
}

// Takes the declarations of the study that runs are added to.  What a run cannot give is refused now.
void take_declared(gamut_writer& w) {
  const ex::Study& s = w.base->study();
  for (const ex::Axis& a : s.axes) {
    AxisGiven x;
    x.name = a.name;
    x.units = a.units;
    x.coordinates = a.coordinates;
    x.labels = a.labels;
    if (a.kind == ex::AxisKind::Index) x.length = n64(a.length);
    w.axes.push_back(std::move(x));
  }
  const Grouped fixed = grouped(s, true);
  const auto constant = [&](const std::vector<const ex::Quantity*>& all, const std::string& name) {
    ConstantGiven c;
    c.name = name;
    c.units = all.front()->units;
    c.dtype = all.front()->values.dtype();
    c.frame = all.front()->component.frame;
    for (const ex::Quantity* q : all) {
      if (all.size() > 1 || name != q->name) {
        c.directions.push_back(q->component.axis);
        c.fields.push_back(q->name);
      }
      q->values.visit([&](const auto& v) {
        c.real.push_back(static_cast<double>(v[0]));
        c.whole.push_back(c.dtype == DType::Int64 ? static_cast<std::int64_t>(v[0]) : 0);
      });
    }
    w.constants.push_back(std::move(c));
  };
  for (const ex::Quantity* q : fixed.alone) constant({q}, q->name);
  for (const auto& v : fixed.vectors) constant(v, v.front()->component.vector);
  const Grouped rows = grouped(s, false);
  std::map<std::string, Quantity> by_first;   // in the order of the study
  for (const ex::Quantity* q : rows.alone) by_first.emplace(q->name, known_quantity(*q));
  for (const auto& v : rows.vectors) {
    const std::string& name = v.front()->component.vector;
    if (!alike(v)) {
      for (const ex::Frame& f : s.frames) {
        require(use_of(f, name).empty(), "the columns of " + name + ", " + use_of(f, name) + ", are declared in different ways, so no run can give "
                                         "it as one; write the runs as a study of their own and join them with create_revision", name);
      }
      for (const ex::Quantity* q : v) {
        by_first.emplace(q->name, known_quantity(*q));
        w.vectors[name][q->component.axis] = q->name;
      }
      continue;
    }
    Quantity q = known_quantity(*v.front());
    q.name = name;
    for (const ex::Quantity* c : v) {
      q.directions.push_back(c->component.axis);
      q.fields.push_back(c->name);
    }
    by_first.emplace(v.front()->name, std::move(q));
  }
  for (const ex::Quantity& q : s.quantities) {
    const auto at = by_first.find(q.name);
    if (at != by_first.end()) w.quantities.push_back(at->second);
  }
  for (const ex::Frame& f : s.frames) w.frames.push_back({f, {}, {}});
  for (const ex::RowLabel& l : s.labels) {
    LabelGiven x;
    x.name = l.name;
    x.role = l.role;
    x.categories = l.categories;
    w.labels.push_back(std::move(x));
  }
  for (const ex::MeshLabel& l : s.mesh_labels) {
    LabelGiven x;
    x.name = l.name;
    x.categories = l.categories;
    x.mesh = l.support;
    x.place = l.association == ex::Association::Cell ? "cell" : "node";
    w.labels.push_back(std::move(x));
  }
  for (const ex::Support& m : s.supports) {
    DeclaredMesh d;
    d.name = m.name;
    d.units = m.units;
    d.varies = m.changing() ? "mesh" : m.moving() ? "points" : "";
    d.group = m.group.value_or("");
    d.frame = m.frame;
    d.coordinates = m.directions;
    d.positions = m.position_vector;
    w.meshes.push_back(d);
    w.known[d.name] = shaped_of(s, m, std::nullopt);
    if (!m.selecting()) continue;
    const std::vector<std::int64_t>&ids = m.instance_ids, &rows_of = s.rows, &of_row = m.selectors;
    bool plain = d.group.empty() && ids.size() == rows_of.size();
    for (std::size_t r = 0; plain && r < rows_of.size(); ++r) plain = ids[static_cast<std::size_t>(of_row[r])] == rows_of[r];
    if (plain) w.base->plain.insert(d.name);
    else know_shapes(w, d);
  }
  const std::vector<std::int64_t>& ids = s.rows;
  w.base->rows = n64(ids.size());
  for (std::size_t r = 0; r < ids.size(); ++r) w.base->counted = w.base->counted && ids[r] == n64(r);
  if (!w.base->counted) w.ids.insert(ids.begin(), ids.end());
  w.added = w.base->rows;
}

// What the file of runs says it is for, and its runs.
struct Left {
  bool adding = false;
  std::string version;               // of the study that they were added to
  std::uint64_t original_sum = 0;    // in place of a version ID in a 3.0 study
  std::int64_t rows = 0;
  std::string publishing;            // valid only until another run or note
  std::map<std::string, std::string> texts;
  std::vector<gamut_writer::Said> said;
  Dict notes;
  bool declared = false;
  std::vector<Kept> runs;
  std::vector<std::optional<std::int64_t>> ids;
};

Left read_left(RunLog& log) {
  Left out;
  log.each([&](std::uint64_t kind, const Kept& what) {
    require((kind != kDeclared) == out.declared, "\"" + log.shown() + "\" is not what Gamut writes there");
    out.publishing.clear();
    if (kind == kRun) {
      out.runs.push_back(what);
      const auto head = log.read({what.at, 16, 0}, false);
      Take from{head};
      const bool has = from.number() != 0;
      const std::int64_t id = from.whole();
      out.ids.push_back(has ? std::optional<std::int64_t>(id) : std::nullopt);
      return;
    }
    const auto bytes = log.read(what);
    Take from{bytes};
    if (kind == kPublishing) {
      out.publishing = from.text();
      return;
    }
    if (kind == kNotes) {
      for (auto& [key, v] : from.dict()) out.notes[key] = v;
      return;
    }
    require(kind == kDeclared, "\"" + log.shown() + "\" is not what Gamut writes there");
    out.declared = true;
    out.adding = from.number() != 0;
    if (out.adding) {
      out.version = from.text();
      if (out.version.empty()) out.original_sum = from.number();
      out.rows = from.whole();
    } else {
      for (std::size_t n = from.count(); n > 0; --n) {
        const std::string key = from.text();
        out.texts[key] = from.text();
      }
      for (std::size_t n = from.count(); n > 0; --n) {
        gamut_writer::Said s;
        s.kind = from.text();
        s.name = from.text();
        s.entries = from.dict();
        out.said.push_back(std::move(s));
      }
    }
    out.notes = from.dict();
  });
  return out;
}

// Whether the study at the path has the runs already: its program stopped after it was saved and before
// the file of its runs was removed.
bool has_them(const ex::Study& study, const Left& left) {
  const ex::Metadata& m = study.metadata;
  const auto first = left.adding ? static_cast<std::size_t>(left.rows) : 0;
  if (study.rows.size() < first + left.runs.size()) return false;
  if (left.publishing.empty() || (m.version_id != left.publishing &&
      std::find(m.ancestors.begin(), m.ancestors.end(), left.publishing) == m.ancestors.end())) return false;
  for (std::size_t k = 0; k < left.runs.size(); ++k) {
    if (study.rows[first + k] != left.ids[k].value_or(n64(first + k))) return false;
  }
  return true;
}

// Goes on with the runs that a stopped program left.
void take_runs(gamut_writer& w, const Left& left) {
  for (const Kept& what : left.runs) {
    const auto bytes = w.log->read(what);
    Places places;
    Run r = take_run(w, bytes, what.at, places);
    if (w.base != nullptr && r.id && w.base->counted && w.ids.empty()) {
      for (std::int64_t k = 0; k < w.before(); ++k) w.ids.insert(k);
    }
    settle(w, std::move(r), places);
  }
  w.taken = false;
  w.notes = left.notes;
  if (left.runs.empty()) return;
  const std::size_t n = left.runs.size();
  tell(w.path, "\"" + w.log->shown() + "\" has " + std::to_string(n) + (n == 1 ? " finished run" : " finished runs") +
                   " of a program that stopped before it closed the study. " + (n == 1 ? "It is" : "They are") +
                   " in it once this one is closed");
}

// Opens the gamut/2 study at the path to add runs, or takes up the one that a stopped program was writing there.
void add_to_two(gamut_writer& w) {
  FileState there;
  const std::string problem = state_of(w.target, there);
  require(problem.empty(), problem);
  if (there.exists) {
    std::error_code failed;
    const auto real = std::filesystem::canonical(std::filesystem::u8path(w.target), failed);
    if (!failed) w.target = real.u8string();
  }
  const std::string beside = RunLog::beside(w.target), shown = RunLog::beside(w.path);
  FileState runs;
  const std::string unknown = state_of(beside, runs);
  require(unknown.empty(), unknown);
  if (!there.exists) {
    if (!runs.exists) throw Error("E1", "there is no file \"" + w.path + "\"");
    w.log = RunLog::take(beside, shown);
    w.taken = true;
    const Left left = read_left(*w.log);
    if (!left.declared) {                    // stopped as it was begun
      w.log->remove();
      w.log.reset();
      throw Error("E1", "there is no file \"" + w.path + "\"");
    }
    require(!left.adding, "the runs in \"" + shown + "\" were being added to \"" + w.path + "\", which is gone; put it back to add them");
    w.added_to = false;
    w.texts = left.texts;
    for (const gamut_writer::Said& s : left.said) declare(w, s.kind, s.name, s.entries);
    begin_study(w);
    take_runs(w, left);
    return;
  }
  w.base = std::make_unique<Extended>();
  w.base->session = AppendSession::lock(w.target);
  if (runs.exists) {
    w.log = RunLog::take(beside, shown);
    w.taken = true;
  }
  call([&](gamut_error* e) { return gamut_exchange_open(w.target.c_str(), &w.base->x, e); });
  const ex::Study& study = w.base->study();
  require(!study.attribution, "\"" + w.path + "\" is a prediction, whose rows are those it was made for");
  require(!study.metadata.computed_from, "\"" + w.path + "\" has results for the rows of another study; add runs to that one");
  w.base->session->remember();
  std::optional<Left> left;
  if (runs.exists) {
    left = read_left(*w.log);
    const ex::Metadata& m = study.metadata;
    const bool same = left->adding && (m.version_id ? *m.version_id == left->version
        : left->version.empty() && w.base->session->original_sum() == left->original_sum);
    if (!same) {
      const bool done = !left->declared || left->runs.empty() || has_them(study, *left);
      const std::string n = std::to_string(left->runs.size());
      require(done, "\"" + shown + "\" has " + n + " finished run" + (n == "1" ? "" : "s") + " that a stopped program left, " +
                        (left->adding ? "to be added to another version of \"" + w.path + "\""
                                      : "of a study that was to be saved here, and \"" + w.path + "\" is another one") +
                        ". " + (left->adding ? "Put that version back to add them" : "Move \"" + w.path + "\" away to finish it") +
                        ", or remove \"" + shown + "\" to give them up");
      w.log->remove();
      w.log.reset();
      left.reset();
    }
  }
  take_declared(w);
  w.state = State::Runs;
  if (left) take_runs(w, *left);
}

// Removes the file of the runs once the study has them.  It is saved, so this refuses nothing.
void remove_log(std::unique_ptr<RunLog>& log, std::string& remark) {
  if (!log) return;
  try {
    log->remove();
  } catch (const Error& e) {
    remark += (remark.empty() ? "" : "; ") + std::string("the study is saved, and ") + e.what() + "; remove it yourself";
  }
  log.reset();
}

// A lazy reader refuses a file whose time moved. Only the append session
// can establish that its bytes stayed the same. Reopen before using it.
void refresh_base(gamut_writer& w) {
  if (!w.base || w.base->written || !w.base->session->time_moved()) return;
  Extended fresh;
  call([&](gamut_error* e) { return gamut_exchange_open(w.target.c_str(), &fresh.x, e); });
  require(fresh.study().metadata.version_id == w.base->study().metadata.version_id,
          "the study changed while reopening \"" + w.path + "\" to add runs");
  std::swap(w.base->x, fresh.x);
}

// Writes the next version of the study that runs were added to, and puts it in its place.
void finish_added(gamut_writer& w, std::string& remark) {
  Extended& base = *w.base;
  if (w.runs.empty() && w.notes.empty()) {     // it stays the version that it is
    remove_log(w.log, remark);
    w.base.reset();
    return;
  }
  if (!base.written) {
    refresh_base(w);
    const bool older = base.study().version == ex::Version::V3_0;
    const std::string& beside = base.session->place();
    {
      Builder b;
      call([&](gamut_error* e) { return gamut_exchange_new_at((beside + ".runs").c_str(), nullptr, &b.x, e); });
      if (!w.runs.empty()) assemble(w, b.x, w.runs, w.known, false);
      else take_over(b.x->study, base.study());
      ex::Study next = join(w, b.x->study);
      std::vector<char> note(1024);
      try {
        if (w.log) log_publication(*w.log, next.metadata);
        ex::publish_study(next, beside, note.data(), note.size(), {ex::kLatest, 4});
      } catch (const Error& e) {
        throw Error(e.rule(), plain(e.what()) + ". \"" + w.path + "\" is as it was" +
                                  (w.log == nullptr ? "" : ", and the runs that were added are kept in \"" + w.log->shown() + "\": close it again "
                                                           "once this is mended, or open the study to add runs later"), e.path());
      }
      remark = note.data();
    }
    // The reader has to close before replacement on Windows. A caller
    // may still ask for the IDs if replacement needs a retry.
    if (!base.counted) base.prior_ids = std::move(base.x->study.rows.edit());
    base.release();
    base.written = true;
    if (older) {
      tell(w.path, "it was a file for Gamut 3.0 and is one of version 3.1 now, which Gamut 3.0 does not open. `gamut repack " + w.path +
                       " -o NEW --for-reader 3.0` writes one that it opens");
    }
  }
  try {
    const std::string said = base.session->publish(true);
    if (!said.empty()) remark += (remark.empty() ? "" : "; ") + said;
  } catch (...) {
    if (base.session->ended()) {     // the study with the runs has a name of its own, which the message says
      std::string unused;
      remove_log(w.log, unused);
      w.runs.clear();
      w.base.reset();
      w.state = State::Stopped;
    }
    throw;
  }
  remove_log(w.log, remark);
  w.base.reset();
}

// A writer redirected at close keeps its runs at the original path until
// publication succeeds. Reserve the new path independently, just as for a
// study written by column, so no other writer can start runs there.
struct Reservation {
  std::unique_ptr<RunLog> log;
  ~Reservation() {
    if (log) {
      try {
        log->remove();
      } catch (const Error&) {
        // Preserve the original publication error.
      }
    }
  }
};

void finish(gamut_writer& w, std::string& remark) {
  if (w.state == State::Finished) return;      // as where an interrupt came once it was
  start(w);
  require(!w.borrowed && !w.lent, "the study is the caller's, who finishes it");
  require(!w.run, "a run was begun and not added; add it, or drop it with gamut_writer_drop");
  Reservation reserved;
  if (!w.gamut1 && !w.base && (!w.log || !ex::same_path(w.log->path(), RunLog::beside(w.target)))) {
    need_no_runs(w.target, w.path);
    reserved.log = RunLog::begin(RunLog::beside(w.target), RunLog::beside(w.path));
  }
  if (w.gamut1) {
    require(w.meshes.empty() || w.mesh_stored,
            w.path + " has the mesh declared and no runs, which bring it", kOneMesh);
    call([&](gamut_error* e) { return gamut_close(w.file, e); });
    w.file = nullptr;
  } else if (w.state == State::Columns) {
    need_none(w);
    for (const LabelGiven& l : w.labels) {
      require(w.labeled.count(l.name) != 0, l.name + " is declared and was never given its values", l.name);
    }
    const std::string group = text_of(w, "generalisation_group");
    if (!group.empty()) {
      with(w.columns, [&](auto* s, auto* e) { return gamut_exchange_set_generalisation_group(s, group.c_str(), e); });
    }
    try {
      remark = publish(w, w.columns);
    } catch (const Error& e) {
      need_path(w, e);
      throw;
    }
    w.release_columns();
  } else {
    if (w.base != nullptr) {
      finish_added(w, remark);
    } else {
      try {
        Builder b;
        begin(w, b, true);
        assemble(w, b.x, w.runs, w.known, false);
        remark = publish(w, b.x);
      } catch (const Error& e) {
        need_path(w, e);
        throw Error(e.rule(), std::string(e.what()) + (w.runs.empty() ? "" : ". The runs are kept in \"" + w.log->shown() + "\": close the study again "
                                                                            "once this is mended, or open it to add runs later"), e.path());
      }
      remove_log(w.log, remark);
    }
    w.runs.clear();
    for (const Quantity& q : w.quantities) {
      const auto one = w.stated.find(q.name);
      if (one != w.stated.end() && !one->second.second) tell(w.path, without_missing(one->second.first, q.name));
    }
  }
  remove_log(reserved.log, remark);
  if (!w.unstated.empty()) tell(w.path, without_reason(w));
  w.run.reset();
  w.state = State::Finished;
}

const Dict& entries_in(const gamut_tree* t) {
  static const Dict none;
  return t == nullptr ? none : t->root;
}

void say(gamut_error* err, const std::string& remark) {
  if (err != nullptr) copy_into(err->message, sizeof err->message, remark);
}

}  // namespace

const char* gamut_writer_default_format(void) { return gamut_exchange_format(); }

int gamut_writer_new(const char* path, const char* format, gamut_writer** out, gamut_error* err) {
  return guarded(err, [&] {
    require(out != nullptr, "out is NULL");
    *out = nullptr;
    const std::string f = format == nullptr ? gamut_writer_default_format() : given(format);
    require(f == gamut_format() || f == gamut_exchange_format(),
            "the format is \"gamut/1\" or \"gamut/2\", not \"" + f + "\"");
    auto w = std::make_unique<gamut_writer>();
    w->path = given(path);
    require(!w->path.empty(), "the path is empty");
    w->target = absolute(w->path);
    w->gamut1 = f == gamut_format();
    *out = w.release();
  });
}

int gamut_writer_of(gamut_exchange* s, gamut_writer** out, gamut_error* err) {
  return guarded(err, [&] {
    require(out != nullptr, "out is NULL");
    *out = nullptr;
    ex::capi::buildable(s);
    auto w = std::make_unique<gamut_writer>();
    w->path = "the study";
    w->columns = s;
    w->borrowed = true;
    w->state = State::Columns;
    *out = w.release();
  });
}

int gamut_writer_add_to(gamut_file* f, const char* path, gamut_writer** out, gamut_error* err) {
  const DeliverNotices notices;
  return guarded(err, [&] {
    require(out != nullptr, "out is NULL");
    *out = nullptr;
    auto w = std::make_unique<gamut_writer>();
    w->path = given(path);
    w->target = absolute(w->path);
    w->gamut1 = w->added_to = true;
    if (f == nullptr) {
      int reader = GAMUT_EXCHANGE_STUDY;
      FileState there;
      if (state_of(w->target, there).empty() && there.exists) call([&](gamut_error* e) { return gamut_exchange_identify(path, &reader, e); });
      if (reader == GAMUT_EXCHANGE_CONTRACT) throw Error("", "\"" + w->path + "\" is a model of gamut/2, not a study, and has no runs");
      if (reader == GAMUT_EXCHANGE_STUDY) {
        w->gamut1 = false;
        add_to_two(*w);
        *out = w.release();
        return;
      }
    }
    if (f != nullptr) {
      require(f->writer != nullptr, "the file is open to read; open it with gamut_open_append to add runs");
      w->file = f;
      w->lent = true;
    } else {
      call([&](gamut_error* e) { return gamut_open_append(w->target.c_str(), &w->file, e); });
    }
    take_declared(*w, w->target);
    w->added = w->file->writer->schema().rows;
    w->state = State::Runs;
    *out = w.release();
  });
}

int gamut_writer_names(const gamut_writer* w, const char* kind, gamut_strings** out, gamut_error* err) {
  return guarded(err, [&] {
    require(out != nullptr, "out is NULL");
    *out = nullptr;
    require(w != nullptr, "the study is NULL");
    const std::string k = given(kind);
    Names names;
    const auto all = [&](const auto& items, const auto& wanted) {
      for (const auto& x : items) {
        if (wanted(x)) names.push_back(x.name);
      }
    };
    const auto any = [](const auto&) { return true; };
    if (k == "input") all(w->quantities, [](const Quantity& q) { return q.input(); });
    else if (k == "result") {
      all(w->quantities, [](const Quantity& q) { return !q.input(); });
      for (const auto& v : w->vectors) names.push_back(v.first);
    } else if (k == "label") all(w->labels, [](const LabelGiven& l) { return !l.on_mesh(); });
    else if (k == "mesh_label") all(w->labels, [](const LabelGiven& l) { return l.on_mesh(); });
    else if (k == "mesh") all(w->meshes, any);
    else if (k == "constant") all(w->constants, any);
    else if (k == "axis") all(w->axes, any);
    else if (k == "frame") {
      for (const FrameGiven& f : w->frames) names.push_back(f.frame.name);
    } else {
      throw Error("", "a declaration is of an input, result, label, mesh, mesh_label, constant, axis or frame, not \"" + k + "\"");
    }
    auto strings = std::make_unique<gamut_strings>();
    strings->items = std::move(names);
    *out = strings.release();
  });
}

int gamut_writer_value_layout(const gamut_writer* w, const char* name, int* rank, int* mesh_label, gamut_error* err) {
  return guarded(err, [&] {
    require(w != nullptr, "the study is NULL");
    need_open(*w);
    require(rank != nullptr, "rank is NULL");
    const std::string n = given(name);
    if (mesh_label != nullptr) *mesh_label = 0;
    if (w->column && w->column->what == gamut_writer::Column::What::Quantity && w->column->quantity.name == n) {
      *rank = static_cast<int>(w->column->row.size());
      return;
    }
    if (const LabelGiven* l = label_named(*w, n)) {
      *rank = l->on_mesh() ? 1 : 0;
      if (mesh_label != nullptr) *mesh_label = *rank;
      return;
    }
    // An existing file can also take a vector by the names of its individual components.
    const auto v = w->vectors.find(n);
    const bool components = v != w->vectors.end() && !v->second.empty();
    const Quantity* q = quantity_named(*w, components ? v->second.begin()->second : n);
    *rank = q == nullptr ? -1 : static_cast<int>(q->axes.size()) + (q->place != "row") + (q->length > 0) +
                                   (components || !q->directions.empty());
  });
}

int gamut_writer_row_ids(const gamut_writer* w, std::int64_t* ids, std::int64_t capacity, std::int64_t* n, gamut_error* err) {
  return guarded(err, [&] {
    require(w != nullptr, "the study is NULL");
    need_open(*w);
    if (ids == nullptr) {
      // Counting does not require reading a legacy file's row column.
      if (n != nullptr) {
        if (w->columns != nullptr || w->rows) *n = w->n_rows();
        else if (w->gamut1) *n = w->file == nullptr ? 0 : w->file->writer->schema().rows;
        else *n = w->before() + n64(w->runs.size());
      }
      return;
    }
    std::vector<std::int64_t> all;
    if (w->columns != nullptr || w->rows) {
      all = w->row_ids();
    } else if (w->gamut1) {
      if (w->file != nullptr) all = w->file->writer->row_ids();
    } else {
      if (w->base != nullptr) {
        if (w->base->x != nullptr) all = w->base->study().rows;
        else if (!w->base->counted) all = w->base->prior_ids;
        else {
          for (std::int64_t k = 0; k < w->before(); ++k) all.push_back(k);
        }
      }
      for (const Run& r : w->runs) all.push_back(r.id.value_or(n64(all.size())));
    }
    if (n != nullptr) *n = n64(all.size());
    require(capacity >= n64(all.size()), "the study has " + std::to_string(all.size()) + " rows and room was given for " + std::to_string(capacity));
    std::copy(all.begin(), all.end(), ids);
  });
}

int gamut_writer_count_from(gamut_writer* w, int first, gamut_error* err) {
  return guarded(err, [&] {
    of(w);
    count_from(w->first, first);
  });
}

int gamut_writer_set(gamut_writer* w, const char* key, const char* value, gamut_error* err) {
  return guarded(err, [&] {
    std::string k = given(key);
    need_declaring(of(w), k);
    static const Names known = {"writer", "source", "title", "license", "references", "portion_marking",
                                "generalisation_group", "compression", "file_id", "revision",
                                "parent_revision", "computed_from_version_id", "derived_from_version_ids"};
    require(std::find(known.begin(), known.end(), k) != known.end(), "\"" + k + "\" is none of " + listed(known));
    require(value != nullptr, k + " is NULL");
    if (!w->gamut1 && k == "writer") {
      throw Error("", "gamut/2 keeps the name of your program in source; writer is for gamut/1");
    }
    const std::string v = value;
    const bool origin = k == "revision" || k == "parent_revision" || k == "computed_from_version_id" ||
                        k == "derived_from_version_ids" || k == "file_id";
    require(!w->gamut1 || !origin, "gamut/1 has no " + k + "; use format gamut/2");
    if (k == "revision" || k == "parent_revision") whole_number(v, k);
    require(k != "compression" || (v.size() == 1 && v[0] >= '0' && v[0] <= '9'),
            "compression is a level from 0 to 9, not " + v);
    w->texts[k] = value;
  });
}

int gamut_writer_note(gamut_writer* w, const gamut_tree* notes, gamut_error* err) {
  return guarded(err, [&] {
    need_editable(of(w));
    const Dict& d = entries_in(notes);
    for (const auto& [key, v] : d) {
      require(v.kind() == Value::Kind::Str || v.kind() == Value::Kind::Int || v.kind() == Value::Kind::Float ||
                  v.kind() == Value::Kind::Bool,
              "the note " + key + " is text, a whole number or a number");
    }
    for (const auto& [key, v] : d) {       // all of them before one is stored
      need_note(key, v);
      if (!w->gamut1) continue;
      need_note(key, v.kind() == Value::Kind::Str     ? AttrValue::text(v.as_text())
                     : v.kind() == Value::Kind::Float ? AttrValue::real(v.as_float())
                                                      : AttrValue::integer(v.as_int()));
    }
    if (w->gamut1 && w->state == State::Runs) add_notes_one(*w, d);
    Dict all = w->notes;
    for (const auto& [key, v] : d) all[key] = v;
    if (!w->gamut1) {
      Builder checked;                    // a note that the study refuses is refused now, and not kept
      call([&](gamut_error* e) { return gamut_exchange_new(&checked.x, e); });
      add_notes(all, checked.x);
      if (w->columns != nullptr) {
        // Those that a caller's study has already stay.
        ex::Study& study = ex::capi::buildable(w->columns);
        const ex::KeyedNotes before = study.metadata.keyed_notes;
        add_notes(all, w->columns);
        ex::KeyedNotes& now = study.metadata.keyed_notes;
        now.insert(before.begin(), before.end());
        try {
          ex::check_keyed_notes(now, study.version);
        } catch (...) {
          now = before;
          throw;
        }
      }
    }
    if (w->log != nullptr) {
      w->log->open(kNotes);
      try {
        Put{*w->log}.dict(d);
        w->log->close();
      } catch (...) {
        w->log->drop();
        throw;
      }
    }
    w->notes = std::move(all);
  });
}

int gamut_writer_declare(gamut_writer* w, const char* kind, const char* name, const gamut_tree* entries,
                         gamut_error* err) {
  return guarded(err, [&] {
    const std::string k = given(kind), n = given(name);
    const Dict& d = entries_in(entries);
    if (k == "frame" && of(w).state == State::Columns) {
      add_frame_to(columns_of(*w), n, d);
      return;
    }
    need_declaring(of(w), n);
    declare(*w, k, n, d);
  });
}

int gamut_writer_start(gamut_writer* w, gamut_error* err) {
  return guarded(err, [&] { start(of(w)); });
}

int gamut_writer_run(gamut_writer* w, gamut_error* err) {
  return guarded(err, [&] {
    need_editable(of(w));
    start(of(w));
    require(w->state == State::Runs, "this study is written by column: its rows were given first");
    refresh_base(*w);
    w->run.emplace();
  });
}

int gamut_writer_value(gamut_writer* w, const char* name, int dtype, int rank, const std::int64_t* shape,
                       const void* values, gamut_error* err) {
  return guarded(err, [&] { piece(w, [&](Run& r) {
    const std::string n = given(name);
    if (w->vectors.count(n) != 0) {
      require(rank >= 0 && rank <= 16 && (rank == 0 || shape != nullptr), n + ": its shape is NULL or has no such rank", n);
      for (auto& [field, values_of] : by_field(*w, n, numbers(dtype, Shape(shape, shape + rank), values, n))) {
        require(r.values.count(field) == 0, n + " has " + field + ", which is given twice", n);
        auto v = std::make_shared<Given>();
        v->values = std::move(values_of);
        r.values[field] = std::move(v);
      }
      return;
    }
    if (quantity_named(*w, n) == nullptr) {
      const LabelGiven* l = label_named(*w, n);
      const std::string which = "run " + std::to_string(w->added + w->first) + ": ";
      need_no_constant(*w, n, which);
      require(l == nullptr || l->on_mesh(), which + n + " is a label; give its category as text", n);
      require(l == nullptr, which + n + " is a label of " + (l == nullptr ? "" : l->mesh) +
                                "; give it with the arrays on that mesh", n);
      throw Error("", which + n + " is not declared; " + known_names(*w), n);
    }
    require(rank >= 0 && rank <= 16 && (rank == 0 || shape != nullptr), n + ": its shape is NULL or has no such rank", n);
    require(r.values.count(n) == 0, "run " + std::to_string(w->added + w->first) + ": " + n + " is given twice", n);
    auto v = std::make_shared<Given>();
    v->values = numbers(dtype, Shape(shape, shape + rank), values, n);
    r.values[n] = std::move(v);
  }); });
}

int gamut_writer_text(gamut_writer* w, const char* name, const char* text, gamut_error* err) {
  return guarded(err, [&] { piece(w, [&](Run& r) {
    const std::string n = given(name), t = given(text);
    const std::string which = "run " + std::to_string(w->added + w->first) + ": ";
    const LabelGiven* l = label_named(*w, n);
    require(r.labels.count(n) == 0 && r.values.count(n) == 0, which + n + " is given twice", n);
    if (l != nullptr && !l->on_mesh()) {
      r.labels[n] = t;
      return;
    }
    const Quantity* q = quantity_named(*w, n);
    if (q == nullptr) need_no_constant(*w, n, which);
    require(q != nullptr, which + n + " is not declared; " + known_names(*w), n);
    auto v = std::make_shared<Given>();
    char* end = nullptr;
    const bool number = !t.empty() && std::isfinite(std::strtod(t.c_str(), &end)) && end != t.c_str() &&
                        std::string(end).find_first_not_of(" \t\r\n") == std::string::npos;
    require(!number, which + n + " is given as the text \"" + t + "\"; give the number", n);
    require(!q->input(), which + n + " is an input, a number that is never missing, not \"" + t + "\"" + by_column(*w), n);
    require(!w->gamut1 || t == "unspecified", which + n + " is a number, not \"" + t + "\". Give NaN where the run has none; gamut/1 has "
                                              "no place for why a value is missing, so say it in a label, or use format gamut/2", n);
    v->reason = reason_in(t, which + n + " is a number, or why there is none", n);
    r.values[n] = std::move(v);
  }); });
}

int gamut_writer_reasons(gamut_writer* w, const char* name, int rank, const std::int64_t* shape, const std::uint8_t* reasons,
                         gamut_error* err) {
  return guarded(err, [&] { piece(w, [&](Run& r) {
    const std::string n = given(name);
    require(rank >= 0 && rank <= 16 && (rank == 0 || shape != nullptr), n + ": the shape of its reasons is NULL or has no such rank", n);
    Why why;
    why.shape.assign(shape, shape + rank);
    const std::size_t all = product(why.shape);
    require(all == 0 || reasons != nullptr, n + ": its reasons are NULL", n);
    why.codes.assign(reasons, reasons + all);
    require(r.reasons.emplace(n, std::move(why)).second, n + " has reasons twice", n);
  }); });
}

int gamut_writer_reason(gamut_writer* w, const char* name, const char* reason, gamut_error* err) {
  return guarded(err, [&] {
    const std::string n = given(name);
    if (of(w).column && w->column->what == gamut_writer::Column::What::Quantity) {
      auto& c = *w->column;
      require(n == c.quantity.name, "the quantity that was begun is " + c.quantity.name + ", not " + n, n);
      c.each = reason_beside(given(reason), n);
      return;
    }
    piece(w, [&](Run& r) {
      Why why;
      why.each = reason_beside(given(reason), n);
      require(r.reasons.emplace(n, std::move(why)).second, n + " has reasons twice", n);
    });
  });
}

int gamut_writer_mesh(gamut_writer* w, const char* mesh, const char* units, std::int64_t n_points, int dimensions, int dtype,
                      const void* points, const std::int64_t* point_ids, std::int64_t n_cells,
                      const std::uint8_t* cell_types, const std::int64_t* cell_offsets, std::int64_t n_corners,
                      const std::int64_t* cell_connectivity, const std::int64_t* cell_ids, int has_shape_id,
                      std::int64_t shape_id, gamut_error* err) {
  return guarded(err, [&] { piece(w, [&](Run& r) {
    const std::string which = "run " + std::to_string(w->added + w->first) + ": ";
    try {
      const std::string name = mesh_in(*w, given(mesh), "a mesh of the run");
      require(r.meshes.count(name) == 0, name + " is given twice", name);
      ShapedPtr m = shaped(w->first, *w->mesh(name), units, n_points, dimensions, dtype, points, point_ids, n_cells, cell_types,
                           cell_offsets, n_corners, cell_connectivity, cell_ids);
      require(!w->gamut1 || (point_ids == nullptr && cell_ids == nullptr) ||
                  (std::is_sorted(m->point_ids.begin(), m->point_ids.end()) &&
                   (m->point_ids.empty() || m->point_ids.back() == n_points - 1) &&
                   std::is_sorted(m->cell_ids.begin(), m->cell_ids.end()) &&
                   (m->cell_ids.empty() || m->cell_ids.back() == n_cells - 1)),
              "gamut/1 has no place for the IDs of points and cells; leave them out, or use format gamut/2", name);
      if (has_shape_id != 0) m->shape_id = shape_id;
      r.meshes[name] = std::move(m);
    } catch (const Error& e) {
      throw Error(e.rule(), which + e.what(), e.path());
    }
  }); });
}

int gamut_writer_mesh_frame(gamut_writer* w, const char* mesh, const char* where, const char* name, const char* frame,
                            const char* const* directions, std::int64_t n_directions, gamut_error* err) {
  return guarded(err, [&] {
    const gamut_writer& at = of(w);
    require(n_directions >= 0 && (n_directions == 0 || (directions != nullptr &&
                                                       std::find(directions, directions + n_directions, nullptr) == directions + n_directions)),
            "a direction is NULL");
    const bool column = at.column && at.column->what == gamut_writer::Column::What::Mesh;
    const DeclaredMesh& m = column ? at.column->mesh : *at.mesh(mesh_in(at, given(mesh), "a mesh of the run"));
    const std::string known = given(frame);
    const Names along(directions, directions + n_directions);
    const auto in = [](const std::string& f) { return f.empty() ? std::string("without a frame") : "in the frame " + f; };
    const auto compare = [&](const std::string& what, const std::string& declared, const Names& wanted, const std::string& convert) {
      require(known.empty() || known == declared,
              what + " is " + in(known) + " where it comes from, and is declared " + in(declared) + ". " + convert, what);
      require(along.empty() || wanted.empty() || along == wanted,
              what + " is along " + listed(along) + " where it comes from, and is declared along " + listed(wanted) + ". " + convert, what);
    };
    if (name == nullptr) {
      compare(m.name, m.frame, m.frame.empty() ? Names() : coordinates_of(m, m.coordinates.empty() ? 3 : static_cast<int>(m.coordinates.size())),
              m.frame.empty() ? "If its points are right as they are, say so with mesh.frame, empty; or declare the frame"
                              : "Give its points in the declared one and say so with mesh.frame and mesh.coordinates, or declare the mesh as it is");
      return;
    }
    (void)place_in(given(where));
    const std::string n = name;
    const Quantity* q = quantity_named(at, n);
    if (q == nullptr) return;
    compare(n, q->frame.empty() ? m.frame : q->frame, !q->directions.empty() ? q->directions : q->component.empty() ? Names() : Names{q->component},
            "Convert it and put the new array on the mesh, or declare it as it is");
  });
}

int gamut_writer_no_mesh(gamut_writer* w, const char* mesh, const char* reason, int has_shape_id, std::int64_t shape_id,
                         gamut_error* err) {
  return guarded(err, [&] { piece(w, [&](Run& r) {
    const std::string which = "run " + std::to_string(w->added + w->first) + ": ";
    const std::string name = mesh_in(*w, given(mesh), "a mesh of the run");
    auto m = std::make_shared<Shaped>();
    m->none = reason_in(given(reason), which + name + " is a mesh, or why the run has none", name);
    require(r.meshes.count(name) == 0, which + name + " is given twice", name);
    require(!w->gamut1, which + "gamut/1 has no place for a run without a mesh. Leave the run out and say so in a note, or use "
                                "format gamut/2", name);
    const std::string& varies = w->mesh(name)->varies;
    require(varies == "mesh", which + name + (varies.empty() ? " is the same in every run, so this run has it too; give the reason for "
                                                               "each result on it"
                                                             : " has the same points in every run, which move, so a run cannot be without "
                                                               "them. Declare varies as \"mesh\" for runs that have none"), name);
    m->dimensions = 3;
    m->points = numbers(GAMUT_FLOAT64, {0, 3}, nullptr, name);
    m->offsets = {0};
    if (has_shape_id != 0) m->shape_id = shape_id;
    r.meshes[name] = std::move(m);
  }); });
}

namespace {

OnMesh& new_data(gamut_writer& w, const char* mesh, const char* where, const char* name) {
  Run& r = run_of(w);
  const std::string m = mesh_in(w, given(mesh), "an array on a mesh"), n = given(name);
  const auto at = r.meshes.find(m);
  require(at != r.meshes.end(), "give " + m + " before the arrays on it", n);
  const std::string place = place_in(given(where));
  require(on_mesh(*at->second, place, n) == nullptr, n + " is given twice on " + m, n);
  at->second->data.push_back({place, n, {}, std::nullopt});
  return at->second->data.back();
}

}  // namespace

int gamut_writer_mesh_data(gamut_writer* w, const char* mesh, const char* where, const char* name, const char* units,
                           int dtype, int rank, const std::int64_t* shape, const void* values, gamut_error* err) {
  return guarded(err, [&] { piece(w, [&](Run&) {
    const std::string n = given(name);
    require(rank >= 1 && rank <= 16 && shape != nullptr, n + ": an array on a mesh has a value per node or cell", n);
    const auto same_units = [&](const Quantity* q) {
      require(q == nullptr || given(units).empty() || given(units) == q->units,
              n + " is in " + given(units) + " on the mesh, and is declared in " + (q == nullptr ? "" : q->units) +
                  ". Convert it and put the new array on the mesh, or declare it in " + given(units), n);
    };
    if (w->vectors.count(n) != 0) {
      for (const auto& [direction, field] : w->vectors.at(n)) same_units(quantity_named(*w, field));
      for (auto& [field, values_of] : by_field(*w, n, numbers(dtype, Shape(shape, shape + rank), values, n))) {
        new_data(*w, mesh, where, field.c_str()).values = std::move(values_of);
      }
      return;
    }
    // One that is not declared is only named.
    const Quantity* q = quantity_named(*w, n);
    const bool wanted = q != nullptr || label_named(*w, n) != nullptr;
    same_units(q);
    Numbers v;
    if (wanted) v = numbers(dtype, Shape(shape, shape + rank), values, n);
    new_data(*w, mesh, where, name).values = std::move(v);
  }); });
}

int gamut_writer_mesh_texts(gamut_writer* w, const char* mesh, const char* where, const char* name,
                            const char* const* texts, std::int64_t n, gamut_error* err) {
  return guarded(err, [&] { piece(w, [&](Run&) {
    require(n >= 0 && (n == 0 || (texts != nullptr && std::find(texts, texts + n, nullptr) == texts + n)), "a text is NULL");
    new_data(*w, mesh, where, name).texts = Names(texts, texts + n);
  }); });
}

int gamut_writer_add(gamut_writer* w, int has_row_id, std::int64_t row_id, std::int64_t* id, gamut_error* err) {
  std::string remark;
  const int status = guarded(err, [&] {
    const std::int64_t got = add_run(of(w), has_row_id != 0 ? std::optional<std::int64_t>(row_id) : std::nullopt, remark);
    if (id != nullptr) *id = got;
  });
  if (status == 0) say(err, remark);
  return status;
}

int gamut_writer_rows(gamut_writer* w, const std::int64_t* ids, std::int64_t n, gamut_error* err) {
  return guarded(err, [&] {
    need_declaring(of(w), "the rows");
    require(!w->gamut1, "gamut/1 is written run by run, or with its own calls many runs at a time; use format gamut/2");
    require(n >= 0, "a negative count of rows");
    require(n <= std::int64_t{1} << 31, std::to_string(n) + " rows are more than a study holds");
    std::vector<std::int64_t> rows(static_cast<std::size_t>(n));
    if (ids != nullptr) std::copy(ids, ids + n, rows.begin());
    else std::iota(rows.begin(), rows.end(), std::int64_t{0});
    w->rows = std::move(rows);
  });
}

int gamut_writer_begin_mesh(gamut_writer* w, const char* name, const gamut_tree* entries, int dimensions,
                            std::int64_t n_shapes, const std::int64_t* shape_ids, const std::int64_t* shape_of_row,
                            std::int64_t n_rows, const std::int64_t* n_points, const std::int64_t* n_cells,
                            std::int64_t n_corners, gamut_error* err) {
  return guarded(err, [&] {
    columns_of(of(w));
    need_none(*w);
    gamut_writer::Column c;
    c.what = gamut_writer::Column::What::Mesh;
    const std::string n = given(name);
    Entries e(entries_in(entries), n);
    c.mesh = mesh_declared(*w, n, e);
    need_no_vector(*w, n);
    need_no_axis(*w, n);
    need_frame(*w, c.mesh.frame, n);
    c.positions = e.text("positions");
    if (const Value* v = e.find("reference")) {
      require(v->kind() == Value::Kind::Bool && !c.positions.empty(),
              n + ": reference is true or false, beside positions", n);
      c.reference = v->as_bool();
    }
    e.done();
    c.before.emplace(w->columns->study);
    c.dimensions = dimensions;
    require(dimensions >= 1 && dimensions <= 3, n + ": a point has 1, 2 or 3 coordinates", n);
    coordinates_of(c.mesh, dimensions);
    const std::int64_t rows = w->n_rows();
    require(c.mesh.varies == "mesh" || (n_points == nullptr && n_cells == nullptr && n_corners == 0),
            n + ": the counts of points and cells are for a mesh that varies as \"mesh\"; leave them out", n);
    if (c.mesh.varies.empty()) {
      require(n_shapes == 1 && shape_ids == nullptr && shape_of_row == nullptr,
              n + " is one mesh for every row; say what varies to give it several shapes", n);
      c.shape_ids = {0};
      w->column = std::move(c);
      return;
    }
    require(c.positions.empty(), n + ": its points are the quantity " + c.positions + ", so varies is left out", n);
    if (!c.mesh.group.empty()) {
      // The shapes are those of its categories, by their places.
      require(shape_ids == nullptr && shape_of_row == nullptr,
              n + ": the label " + c.mesh.group + " says which shape each row has; leave the shape IDs and the shape of each "
                  "row out", n);
      const ex::RowLabel* label = w->columns->study.find_label(c.mesh.group);
      require(label != nullptr, n + ": no label \"" + c.mesh.group + "\" was added", n);
      if (n_shapes < 0) n_shapes = n64(label->categories.size());
      require(n_shapes == n64(label->categories.size()),
              n + " has " + std::to_string(n_shapes) + " shapes, and " + c.mesh.group + " has " +
                  std::to_string(label->categories.size()) + " categories", n);
    }
    require(n_shapes >= 0, n + ": a negative count of shapes", n);
    c.shape_ids.resize(static_cast<std::size_t>(n_shapes));
    if (shape_ids != nullptr) std::copy(shape_ids, shape_ids + n_shapes, c.shape_ids.begin());
    else if (shape_of_row == nullptr && c.mesh.group.empty() && n_shapes == rows) c.shape_ids = w->row_ids();   // one each
    else std::iota(c.shape_ids.begin(), c.shape_ids.end(), std::int64_t{0});
    if (shape_of_row != nullptr) {
      require(n_rows == rows, n + ": say the shape of each of the " + std::to_string(rows) + " rows", n);
      for (std::int64_t i = 0; i < rows; ++i) {
        const std::int64_t k = shape_of_row[i] - w->first;
        require(k >= 0 && k < n_shapes, n + ": row " + std::to_string(i + w->first) + " has the shape " +
                                            std::to_string(shape_of_row[i]) + ", and there are " + std::to_string(n_shapes) +
                                            " (counting from " + std::to_string(w->first) + ")", n);
        c.shape_of_row.push_back(k);
      }
    } else if (!c.mesh.group.empty()) {
      c.shape_of_row = w->columns->study.find_label(c.mesh.group)->codes.held();
    } else {
      require(n_shapes == rows, n + " has " + std::to_string(n_shapes) + " shapes for " + std::to_string(rows) +
                                    " rows; say which shape each row has", n);
      c.shape_of_row.resize(static_cast<std::size_t>(rows));
      std::iota(c.shape_of_row.begin(), c.shape_of_row.end(), std::int64_t{0});
    }
    if (c.mesh.varies == "mesh") {
      require(n_shapes == 0 || (n_points != nullptr && n_cells != nullptr),
              n + ": where every shape is a mesh of its own, give the numbers of points and cells of each first", n);
      std::vector<std::int64_t> sites{0}, cells{0};
      for (std::int64_t i = 0; i < n_shapes; ++i) {
        require(n_points[i] >= 0 && n_cells[i] >= 0, n + ": a negative count", n);
        require(n_points[i] <= INT64_MAX - sites.back() && n_cells[i] <= INT64_MAX - cells.back(),
                n + ": the counts add up to more than a file can hold", n);
        c.n_points.push_back(n_points[i]);
        c.n_cells.push_back(n_cells[i]);
        sites.push_back(sites.back() + n_points[i]);
        cells.push_back(cells.back() + n_cells[i]);
      }
      const bool any = cells.back() > 0 || sites.back() == 0;   // of no shape at all, they can still have been meant to have cells
      with(w->columns, [&](auto* s, auto* x) {
        return gamut_exchange_begin_changing_support(s, n.c_str(), c.mesh.units.c_str(), dimensions, c.shape_ids.data(),
                                                     n_shapes, sites.data(), n_shapes + 1, any ? cells.data() : nullptr,
                                                     any ? n_shapes + 1 : 0, n_corners, c.shape_of_row.data(), rows,
                                                     or_null(c.mesh.group), x);
      });
      c.open = true;
    }
    w->column = std::move(c);
  });
}

int gamut_writer_shape(gamut_writer* w, const char* units, std::int64_t n_points, int dimensions, int dtype, const void* points,
                       const std::int64_t* point_ids, std::int64_t n_cells, const std::uint8_t* cell_types,
                       const std::int64_t* cell_offsets, std::int64_t n_corners, const std::int64_t* cell_connectivity,
                       const std::int64_t* cell_ids, gamut_error* err) {
  return guarded(err, [&] {
    const auto& c = column_of(of(w), gamut_writer::Column::What::Mesh, "gamut_writer_begin_mesh");
    add_shape(*w, shaped(w->first, c.mesh, units, n_points, dimensions, dtype, points, point_ids, n_cells, cell_types,
                         cell_offsets, n_corners, cell_connectivity, cell_ids));
  });
}

int gamut_writer_no_shape(gamut_writer* w, const char* reason, gamut_error* err) {
  return guarded(err, [&] {
    auto& c = column_of(of(w), gamut_writer::Column::What::Mesh, "gamut_writer_begin_mesh");
    const std::string& name = c.mesh.name;
    const std::string shape = name + ": shape " + std::to_string(c.given + w->first);
    const std::uint8_t why = reason_in(given(reason), shape + " is a mesh, or why there is none", name);
    require(c.mesh.varies == "mesh", shape + " is \"" + given(reason) + "\", and all its shapes have the same points; only a mesh that varies "
                                             "as \"mesh\" can be without them", name);
    const auto k = static_cast<std::size_t>(c.given);
    require(k < c.shape_ids.size(), name + " has " + std::to_string(c.shape_ids.size()) + " shapes, and another is given", name);
    with(w->columns, [&](auto* s, auto* e) { return gamut_exchange_write_no_instance(s, c.shape_ids[k], why, e); });
    ++c.given;
  });
}

int gamut_writer_begin_quantity(gamut_writer* w, const char* name, const gamut_tree* entries, int dtype,
                                gamut_error* err) {
  return guarded(err, [&] {
    columns_of(of(w));
    need_none(*w);
    const std::string n = given(name);
    gamut_writer::Column c;
    c.quantity = quantity_in(*w, n, entries_in(entries), false, true);
    for (const ex::Quantity& x : w->columns->study.quantities) {
      if (x.component.vector.empty() || x.component.vector != c.quantity.of) continue;
      take_frame(c.quantity, x.component.frame);
      break;
    }
    take_frame(c.quantity, "");
    const Quantity& q = c.quantity;
    DType t = DType::Float64;
    require(dtype_from_int(dtype, &t) && t != DType::String, n + ": dtype " + std::to_string(dtype) +
                                                                 " is not one of the GAMUT_* codes", n);
    // As for runs: whole numbers are int64 where dtype says so.
    c.dtype = q.dtype.value_or(t == DType::Float32 ? t : DType::Float64);
    const ex::Study& study = w->columns->study;
    if (!q.mesh.empty()) {
      const ex::Support* m = study.find_support(q.mesh);
      Names all;
      for (const ex::Support& s : study.supports) all.push_back(s.name);
      require(m != nullptr, n + ": no mesh \"" + q.mesh + "\" was added" +
                                (all.empty() ? std::string("; add it first") : "; the meshes are " + listed(all)), n);
      c.row.push_back(m->changing() ? 0
                      : q.place == "cell" ? n64(m->cells ? m->cells->ids.size() : 0)
                                          : n64(m->site_ids.size()));
      require(q.place != "cell" || m->cells, n + ": " + q.mesh + " has no cells", n);
    }
    for (const std::string& a : q.axes) c.row.push_back(n64(study.find_axis(a)->size()));
    need_no_vector(*w, n);
    need_frame(*w, q.frame, n);
    if (q.directions.empty()) {
      need_no_axis(*w, n);
    } else {
      const ex::Study& s = w->columns->study;
      require(!s.find_quantity(n) && !s.find_support(n) && !s.find_axis(n) && !s.find_label(n) && !s.find_mesh_label(n) &&
                  !s.find_frame(n),
              "\"" + n + "\" is there already; every name is of one thing", n);
    }
    rehearse(w->columns, q, c.dtype);
    c.before.emplace(w->columns->study);
    // The study has one quantity on its way; the other components wait here.
    for (std::size_t i = 1; i < q.columns(); ++i) {
      begin_values(w->columns, q, i, c.dtype);
      c.others.push_back(std::move(*w->columns->pending));
      w->columns->pending.reset();
    }
    begin_values(w->columns, q, 0, c.dtype);
    c.open = true;
    if (!q.directions.empty()) c.row.push_back(n64(q.directions.size()));
    w->column = std::move(c);
  });
}

int gamut_writer_part(gamut_writer* w, int dtype, int rank, const std::int64_t* shape, const void* values,
                      const std::uint8_t* reasons, gamut_error* err) {
  return guarded(err, [&] {
    const auto& c = column_of(of(w), gamut_writer::Column::What::Quantity, "gamut_writer_begin_quantity");
    const std::string& n = c.quantity.name;
    require(rank >= 0 && rank <= 16 && (rank == 0 || shape != nullptr), n + ": its shape is NULL or has no such rank", n);
    add_part(*w, numbers(dtype, Shape(shape, shape + rank), values, n), reasons);
  });
}

int gamut_writer_label(gamut_writer* w, const char* name, const gamut_tree* entries, const char* const* texts,
                       const std::int64_t* codes, std::int64_t n, gamut_error* err) {
  const DeliverNotices notices;
  return guarded(err, [&] {
    columns_of(of(w));
    need_none(*w);
    const std::string called = given(name);
    const Dict& d = entries_in(entries);
    const LabelGiven* declared = label_named(*w, called);
    require(declared == nullptr || d.empty(), called + " is declared already; give only its values", called);
    LabelGiven l = declared != nullptr ? *declared : label_in(*w, called, d, d.count("mesh") != 0 || d.count("at") != 0, true);
    if (l.on_mesh() && l.mesh.empty()) {
      const auto& all = w->columns->study.supports;
      require(all.size() == 1, called + (all.empty() ? " needs a mesh; add it first" : ": say which mesh"), called);
      l.mesh = all.front().name;
    }
    need_no_vector(*w, called);
    need_no_axis(*w, called);
    require(l.name != text_of(*w, "generalisation_group") || l.role == "group",
            called + " is the generalisation_group, so its role is \"group\", not \"" + l.role + "\"", called);
    require((texts != nullptr) != (codes != nullptr) || n == 0, called + ": give texts or numbers", called);
    Names categories = l.categories;
    std::map<std::string, std::int64_t> at;
    std::vector<std::int64_t> own;
    if (l.on_mesh() && !categories.empty() && texts != nullptr) need_listed(l, Names(texts, texts + n));
    std::set<std::string> words;
    for (std::int64_t i = 0; texts != nullptr && !l.on_mesh() && i < n; ++i) words.insert(given(texts[i]));
    for (const std::string& word : words) {
      const std::string said = no_reason(l, word);
      if (!said.empty()) tell(w->path, said);
      else if (!l.categories.empty() && std::find(l.categories.begin(), l.categories.end(), word) == l.categories.end()) {
        tell(w->path, not_listed(l, word));
      }
    }
    for (std::int64_t i = 0; i < n; ++i) own.push_back(texts != nullptr ? code_of(categories, at, given(texts[i])) : codes[i]);
    const ex::Before before(w->columns->study);
    try {
    if (l.on_mesh()) {
      require(codes == nullptr || categories.empty(), called + " has categories, so give each " + l.place +
                                                          " its category as text and not a number", called);
      add_mesh_codes(w->columns, l, categories, own);
    } else {
      require(codes == nullptr, called + " gives each row a category, as text", called);
      require(n == w->n_rows(), called + " needs one category per row, " + std::to_string(w->n_rows()) +
                                             ", and has " + std::to_string(n), called);
      require(!categories.empty(), called + ": a label without rows needs its categories", called);
      add_row_label(w->columns, l, categories, std::vector<std::int32_t>(own.begin(), own.end()));
    }
    if (!w->borrowed) ex::check_frames_about(w->columns->study, called, ex::Named::Whole);
    } catch (...) {
      before.restore(w->columns->study);
      throw;
    }
    w->labeled.insert(called);
  });
}

int gamut_writer_end(gamut_writer* w, gamut_error* err) {
  const DeliverNotices notices;
  return guarded(err, [&] { end_column(of(w)); });
}

int gamut_writer_drop(gamut_writer* w, gamut_error* err) {
  return guarded(err, [&] {
    of(w).drop();
    w->run.reset();
  });
}

int gamut_writer_move(gamut_writer* w, const char* path, gamut_error* err) {
  return guarded(err, [&] {
    need_open(of(w));
    require(!w->borrowed, "the study is the caller's, who writes it");
    require(!w->gamut1, w->path + " has its runs already; a gamut/1 file stays where it was begun");
    require(w->base == nullptr, "the runs are added to " + w->path + "; copy it first to have them in another file");
    const std::string next = given(path);
    require(!next.empty(), "the path is empty");
    const std::string target = absolute(next);
    if (!w->log || !ex::same_path(w->log->path(), RunLog::beside(target))) need_no_runs(target, next);
    w->path = next;
    w->target = target;
    w->reported = false;
  });
}

int gamut_writer_finish(gamut_writer* w, gamut_error* err) {
  const DeliverNotices notices;
  std::string remark;
  const int status = guarded(err, [&] {
    of(w).reported = err != nullptr;
    finish(*w, remark);
  });
  if (status == 0) say(err, remark);
  return status;
}

int gamut_writer_stop(gamut_writer* w, int keep_runs, gamut_error* err) {
  const DeliverNotices notices;
  return guarded(err, [&] {
    if (of(w).state == State::Finished || w->state == State::Stopped) return;
    if (keep_runs != 0 && w->log != nullptr && !w->runs.empty()) {
      std::string remark;
      const auto n = w->added - w->before();
      w->run.reset();
      try {
        finish(*w, remark);
      } catch (const std::exception& e) {
        // A finalizer has no caller to receive an error. It cannot retry close.
        if (err == nullptr && !w->reported) {
          // After a competing replacement the error names the completed copy instead.
          if (!w->log) tell(w->path, e.what());
          else tell(w->path, "could not finish \"" + w->path + "\". Keep \"" + w->log->shown() +
                             "\" and open the original path to add runs after resolving the error. " + e.what());
        }
        throw;
      }
      if (!remark.empty()) tell(w->path, remark);
      tell(w->path, "\"" + w->path + "\" is saved with the " + std::to_string(n) + (n == 1 ? " run that was" : " runs that were") + " added before its program gave it up");
      return;
    }
    if (w->log != nullptr) w->log->remove();
    w->log.reset();
    w->base.reset();
    if (w->file != nullptr && !w->lent && keep_runs != 0 && w->added > 0) {
      call([&](gamut_error* e) { return gamut_close(w->file, e); });
      w->file = nullptr;
    } else if (w->file != nullptr && !w->lent) {
      gamut_abandon(w->file, 1);
      w->file = nullptr;
    }
    w->release_columns();
    w->runs.clear();
    w->run.reset();
    w->column.reset();
    w->state = State::Stopped;
  });
}

void gamut_writer_free(gamut_writer* w) {
  if (w == nullptr) return;
  const Lock lock(hdf5_mutex());
  delete w;
}
