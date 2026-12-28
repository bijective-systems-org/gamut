// The C++ interface to gamut/2 coupled-study files
// (formats/gamut2/SPEC.md), header-only over gamut/exchange.h and
// gamut/gamut.hpp, linked to the same library.  gamut/gamut.hpp reads and
// writes gamut/1; identify() tells which a file is.
//
// A Study owns an in-memory study, a Contract an open model contract, a
// Request a prepared request and Numbers an operation's data dictionary;
// each releases its handle when it goes out of scope.  A StudyView or
// NumbersView reads what another object owns and is valid while that owner
// lives.  The calls returning a view refuse a temporary owner at compile
// time.
//
// A failure throws gamut::Error with the rule of gamut/2 ("X12", "P9") and
// path.  This header refuses, with no rule, only what C cannot see: a
// string holding a NUL byte, which C would cut short; values whose shape
// is not the one the core plans for them, or a moving support's points
// not arranged [instances, sites, dimensions]; a correspondence's site IDs
// in lists of different lengths, which C reads at one count; a mesh
// label's dictionary of no categories, which C reads as no dictionary; a
// read into another C++ type.  The core decides everything else.
//
// Values keep their element type (double, float or int64_t) and travel in
// C order with their shape, the last dimension fastest.  Nothing is
// converted, reshaped, reordered or filled in.  The library computes no
// prediction: the application reads a request, computes, and returns
// answers for the core to check and publish.
//
// Names follow the Python layer (python/gamut/_exchange.py).
// Calls not covered here are reached through gamut/exchange.h with
// handle(); the handle stays owned by its object.  An object is used by
// one thread at a time.
#ifndef GAMUT_EXCHANGE_HPP
#define GAMUT_EXCHANGE_HPP

#include <gamut/exchange.h>
#include <gamut/gamut.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace gamut {
namespace exchange {

class Study;
class Numbers;

namespace detail {

using gamut::detail::check;
using gamut::detail::dtype;

// Reserve space before publishing. A cleanup notice must not turn a
// successful publication into an allocation failure in the caller.
class Notice {
 public:
  std::string take(const gamut_error& e) noexcept {
    const size_t n = std::char_traits<char>::length(e.message);
    std::char_traits<char>::copy(text_.data(), e.message, n);
    text_.erase(n);
    return std::move(text_);
  }

 private:
  std::string text_ = std::string(sizeof(gamut_error::message), '\0');
};

template <class T>
constexpr bool is_value = std::is_same_v<T, double> || std::is_same_v<T, float> ||
                          std::is_same_v<T, int64_t>;

inline int64_t count(size_t n) { return static_cast<int64_t>(n); }

// C reads a string up to its first NUL, so one holding a NUL would arrive
// cut short.
inline const char* text(const std::string& s, const char* what) {
  if (s.find('\0') != std::string::npos) throw Error("", std::string(what) + " contains a NUL byte");
  return s.c_str();
}
inline const char* text_or_null(const std::optional<std::string>& s, const char* what) {
  return s ? text(*s, what) : nullptr;
}
inline const char* support_or_null(const std::string& s) { return s.empty() ? nullptr : text(s, "the support"); }
// Pointers into `items`, valid while it lives.
inline std::vector<const char*> texts(const std::vector<std::string>& items, const char* what) {
  std::vector<const char*> out;
  out.reserve(items.size());
  for (const std::string& s : items) out.push_back(text(s, what));
  return out;
}
inline std::vector<std::string> copied(const char* const* items, int64_t n) {
  return std::vector<std::string>(items, items + n);
}

// A buffer of no values still has an address: C reads a NULL buffer as a
// missing one even when the count is zero.
template <class T>
const T* address(const std::vector<T>& v) {
  static const T none{};
  return v.empty() ? &none : v.data();
}

inline std::string shown(const std::vector<int64_t>& shape) {
  std::string out = "[";
  for (size_t k = 0; k < shape.size(); ++k) out += (k ? ", " : "") + std::to_string(shape[k]);
  return out + "]";
}
inline const char* role_name(int role) {
  switch (role) {
    case GAMUT_EXCHANGE_ROW_DIMENSION: return "rows";
    case GAMUT_EXCHANGE_SITE_DIMENSION: return "sites";
    case GAMUT_EXCHANGE_AXIS_DIMENSION: return "axis";
    case GAMUT_EXCHANGE_SAMPLE_DIMENSION: return "samples";
    case GAMUT_EXCHANGE_CELL_DIMENSION: return "cells";
    case GAMUT_EXCHANGE_CELL_SAMPLE_DIMENSION: return "cell samples";
    default: return "unknown";
  }
}

}  // namespace detail

// How one call writes or reads a file; what is not set stays at its default.
// for_reader "3.1" or "3.0" is the version to write; compression 0 to 9 and
// shuffle how; check "as_read", the default, checks each value before it is
// returned, and "all" reads and checks a whole file as it opens; memory bounds the bytes
// that values read may take together; model_values takes the contract's
// constants, and the supports and axes of results, where a query states
// others, which is refused without it; strict refuses whatever else a request
// would remark on, such as an input outside its bounds.
struct Options {
  std::optional<std::string> for_reader{};
  std::optional<int> compression{};
  std::optional<bool> shuffle{};
  std::optional<std::string> check{};
  std::optional<int64_t> memory{};
  bool strict = false;
  bool model_values = false;
};

namespace detail {

// The options as C takes them, for the length of a call: NULL when none is
// set.
class Given {
 public:
  explicit Given(const Options& o) {
    try {
      if (o.for_reader) set("for_reader", *o.for_reader);
      if (o.compression) set("compression", std::to_string(*o.compression));
      if (o.shuffle) set("shuffle", *o.shuffle ? "1" : "0");
      if (o.check) set("check", *o.check);
      if (o.memory) set("memory", std::to_string(*o.memory));
      if (o.strict) set("strict", "1");
      if (o.model_values) set("model_values", "1");
    } catch (...) {
      gamut_exchange_options_release(o_);
      throw;
    }
  }
  Given(const Given&) = delete;
  Given& operator=(const Given&) = delete;
  ~Given() { gamut_exchange_options_release(o_); }
  const gamut_exchange_options* get() const { return o_; }

 private:
  void set(const char* key, const std::string& value) {
    gamut_error e{};
    if (!o_) detail::check(gamut_exchange_options_new(&o_, &e), e);
    detail::check(gamut_exchange_options_set(o_, key, text(value, key), &e), e);
  }
  gamut_exchange_options* o_ = nullptr;
};

}  // namespace detail

// --- values ------------------------------------------------------------------

// One dimension of a quantity: a GAMUT_EXCHANGE_*_DIMENSION, its name
// ("row", the support's or the axis's) and its extent.
struct Dimension {
  int role = 0;
  std::string name;
  int64_t extent = 0;
};

inline std::vector<int64_t> shape_of(const std::vector<Dimension>& dimensions) {
  std::vector<int64_t> out;
  for (const Dimension& d : dimensions) out.push_back(d.extent);
  return out;
}

// Any quantity: its support ("" for a constant or row values), element type
// (GAMUT_FLOAT64, GAMUT_FLOAT32 or GAMUT_INT64) and dimensions (none for a
// constant).
struct Description {
  std::string units, support;
  int dtype = 0;
  std::vector<Dimension> dimensions;
  std::vector<int64_t> shape() const { return shape_of(dimensions); }
};

// The shape the core requires of a quantity's values before any is
// supplied: a GAMUT_EXCHANGE_*_DIMENSION and an extent per dimension.
struct Plan {
  std::vector<int> roles;
  std::vector<int64_t> shape;
  int64_t n_values = 0;
};

// Values as stored, in C order, with a GAMUT_EXCHANGE_* reason code for
// each: a missing value is NaN beside its nonzero code.
template <class T>
struct Block {
  std::vector<int64_t> shape;
  std::vector<T> values;
  std::vector<uint8_t> reasons;
  int64_t n_missing = 0;
};

// A block of a changing support: requested row k occupies samples
// [row_offsets[k], row_offsets[k + 1]) of instance instance_ids[k].
template <class T>
struct ChangingBlock : Block<T> {
  std::vector<int64_t> instance_ids, row_offsets;
};

// Positions [start, start + count) of the non-row dimension named
// `dimension`.
struct Span {
  std::string dimension;
  int64_t start = 0, count = 0;
};

// A fixed support: site IDs in stored order, points [sites, dimensions].
struct Support {
  std::string units;
  int64_t dimensions = 0;
  std::vector<int64_t> site_ids;
  std::vector<double> points;
};

// What any support is: GAMUT_EXCHANGE_FIXED_SUPPORT, _MOVING_SUPPORT,
// _CHANGING_SUPPORT or _POSITION_FIELD_SUPPORT, with its units and coordinates
// per site.  Only a moving or changing support has n_instances instances; n_sites
// counts the site IDs stored; n_samples, on a changing support alone, the
// sites its rows select in all.
struct SupportInfo {
  int kind = 0;
  std::string units;
  int64_t dimensions = 0, n_instances = 0, n_sites = 0, n_samples = 0;
};

// A moving support: one set of site IDs and, per instance, a position for
// each, points of shape [instances, sites, dimensions].  Row r takes the
// positions at catalog position selectors[r].  With a group, that
// instance's ID is the row's code in the group's row label.
struct MovingSupport {
  std::string units;
  std::vector<int64_t> shape, instance_ids, site_ids;
  std::vector<double> points;
  std::vector<int64_t> selectors;
  std::optional<std::string> group;
};

// A position-field support: one set of site IDs, whose positions are the
// components of `vector`, fields of the study.  `reference`, points [sites,
// dimensions] or empty for none, is a shape to compare with and no row's.
struct PositionFieldSupport {
  std::string units;
  int64_t dimensions = 0;
  std::string vector;
  std::vector<int64_t> site_ids;
  std::optional<std::vector<double>> reference;
};

// A changing support's catalog: instance k holds the sites
// [geometry[k], geometry[k + 1]) of site_ids, points [sites, dimensions].
// A site ID has meaning within its instance alone.
struct Catalog {
  std::string units;
  int64_t dimensions = 0;
  std::vector<int64_t> instance_ids, geometry, site_ids;
  std::vector<double> points;
  std::optional<std::string> group;
};

// The geometry requested rows select on a changing support: row k takes
// instance instance_ids[k], whose sites are samples [row_offsets[k],
// row_offsets[k + 1]).  A field's block carries its own offsets.
struct Selection {
  std::vector<int64_t> instance_ids, row_offsets;
};

// Cell k, of VTK type types[k], joins the site IDs
// node_ids[offsets[k]..offsets[k + 1]) in order.
struct Cells {
  std::vector<int64_t> ids;
  std::vector<uint8_t> types;
  std::vector<int64_t> offsets, node_ids;
};

// The cells of a changing support in catalog order: instance i owns cells
// [instance_offsets[i], instance_offsets[i + 1]).  Cell and node IDs are
// local to their instance.
struct ChangingCells : Cells {
  std::vector<int64_t> instance_offsets;
};

// One instance of a support alone: its ID (nullopt for a fixed support), its
// sites, their points [sites, dimensions] and its cells with offsets from 0,
// none for a point set.
struct Geometry {
  std::optional<int64_t> instance;
  int64_t dimensions = 0;
  std::vector<int64_t> site_ids;
  std::vector<double> points;
  std::optional<Cells> cells;
};

// What adding results wrote: the values the study did not have, those it had
// and was given again, and the notice after publication.
struct Added {
  int64_t values = 0, repeated = 0;
  // Inputs and row labels that both hold and that agree.  With none, only the
  // row IDs say that a result is in its row.
  int64_t compared = 0;
  std::string notice;
};

// A fixed axis: GAMUT_EXCHANGE_COORDINATES with coordinates and units,
// GAMUT_EXCHANGE_LABELS with labels, or GAMUT_EXCHANGE_INDEX with a length
// alone.
struct Axis {
  int kind = 0;
  std::string units;
  int64_t length = 0;
  std::vector<double> coordinates;
  std::vector<std::string> labels;
};

// An input declaration: "design", "condition" or "time", with optional
// lower and upper bounds.
struct Input {
  std::string role;
  std::optional<std::pair<double, double>> bounds;
};

// A row label: its role, its ordered dictionary and a code per row, in
// the width it is stored with.
struct RowLabel {
  std::string role;
  std::vector<std::string> categories;
  std::variant<std::vector<int32_t>, std::vector<int64_t>> codes;
};

// A mesh label: a code per stored site or cell of its support, in catalog
// order on a changing support, in the width it is stored with.  dimension
// is GAMUT_EXCHANGE_SITE_DIMENSION or _CELL_DIMENSION.  With categories,
// each code is a position in them; without (nullopt), a signed identifier.
struct MeshLabel {
  std::string support;
  int dimension = 0;
  std::optional<std::vector<std::string>> categories;
  std::variant<std::vector<int32_t>, std::vector<int64_t>> codes;
};

// A file_id and revision, by the producers' convention one artifact.
struct Identity {
  std::string file_id;
  int64_t revision = 0;
};

// The value of a keyed note: text, possibly empty, an int64 or a float64,
// each kept exactly.
using Note = std::variant<std::string, int64_t, double>;

namespace detail {

// `notes` as C takes them, valid while it lives.
inline std::vector<gamut_exchange_note> notes_given(const std::map<std::string, Note>& notes) {
  std::vector<gamut_exchange_note> given;
  given.reserve(notes.size());
  for (const auto& [key, value] : notes) {
    gamut_exchange_note n{text(key, "a note's key"), GAMUT_EXCHANGE_NOTE_TEXT, nullptr, 0, 0.0};
    if (const auto* s = std::get_if<std::string>(&value)) {
      n.text = text(*s, "a note's text");
    } else if (const auto* i = std::get_if<int64_t>(&value)) {
      n.kind = GAMUT_EXCHANGE_NOTE_INT64;
      n.integer = *i;
    } else {
      n.kind = GAMUT_EXCHANGE_NOTE_FLOAT64;
      n.real = std::get<double>(value);
    }
    given.push_back(n);
  }
  return given;
}

}  // namespace detail

// The result a quantity describes, `of`, and how: a statistic, "std" or
// "quantile" with q, its probability, and optionally the method that
// obtained it; or with_respect_to, the scalar input of a derivative.  A
// part not declared is nullopt; "" is a part given, which the core
// refuses.
struct Relation {
  std::string of;
  std::optional<std::string> statistic{};
  std::optional<double> q{};
  std::optional<std::string> method{}, with_respect_to{};
};

// A field's place in a vector: the vector's name and the coordinate axis,
// "x", "y" or "z", of its component.
struct Component {
  std::string vector, axis;
};

// The claim that site from_sites[k] of from_support is site to_sites[k] of
// to_support.  Pairs relate sites by ID; supports of equal size are never
// matched by position.
struct Correspondence {
  std::string from_support, to_support;
  std::vector<int64_t> from_sites, to_sites;
};

// --- numbers -----------------------------------------------------------------

// An operation's data dictionary, read by key paths ("a/b" for nested
// dictionaries).  Only the application gives it a meaning.
class NumbersView {
 public:
  explicit NumbersView(const gamut_tree* t) : t_(t) {}
  NumbersView(const NumbersView&) = default;
  NumbersView& operator=(const NumbersView&) = delete;  // never rebind the base of an owner
  NumbersView(const Numbers&&) = delete;   // the view would outlive its dictionary
  const gamut_tree* handle() const& { return t_; }
  const gamut_tree* handle() const&& = delete;

  // A GAMUT_TREE_* kind.
  int kind(const std::string& key) const {
    int out = GAMUT_TREE_ABSENT;
    gamut_error e{};
    detail::check(gamut_tree_kind(t_, detail::text(key, "the key"), &out, &e), e);
    return out;
  }
  std::vector<std::string> keys(const std::string& key = "") const {
    gamut_error e{};
    gamut::detail::Strings s;
    detail::check(gamut_tree_keys(t_, detail::text(key, "the key"), &s.s, &e), e);
    return s.take();
  }
  int64_t get_int(const std::string& key) const { return scalar(key, GAMUT_TREE_INT).first; }
  bool get_bool(const std::string& key) const { return scalar(key, GAMUT_TREE_BOOL).first != 0; }
  double get_float(const std::string& key) const { return scalar(key, GAMUT_TREE_FLOAT).second; }
  std::string get_string(const std::string& key) const {
    need(key, GAMUT_TREE_STRING);
    gamut_error e{};
    gamut::detail::Strings s;
    detail::check(gamut_tree_strings(t_, key.c_str(), &s.s, &e), e);
    return s.take().at(0);
  }
  std::vector<std::string> get_strings(const std::string& key) const {
    need(key, GAMUT_TREE_STRINGS);
    gamut_error e{};
    gamut::detail::Strings s;
    detail::check(gamut_tree_strings(t_, key.c_str(), &s.s, &e), e);
    return s.take();
  }
  // An array as stored: T is its element type exactly (double, int64_t,
  // int32_t, int8_t for booleans, uint8_t for raw bytes).
  template <class T>
  Array<T> get_array(const std::string& key) const {
    need(key, GAMUT_TREE_NUMBERS);
    int dtype = 0, rank = 0;
    int64_t shape[32] = {};
    gamut_error e{};
    detail::check(gamut_tree_array_info(t_, key.c_str(), &dtype, &rank, shape, 32, &e), e);
    if (dtype != detail::dtype<T>()) throw Error("", key + " is stored as another element type");
    Array<T> a;
    a.shape.assign(shape, shape + rank);
    int64_t n = 1;
    for (int64_t d : a.shape) n *= d;
    a.values.resize(static_cast<size_t>(n));
    detail::check(gamut_tree_array(t_, key.c_str(), a.values.data(), n * detail::count(sizeof(T)), &e), e);
    return a;
  }

 private:
  friend class Numbers;
  const gamut_tree* t_ = nullptr;

  void need(const std::string& key, int want) const {
    const int held = kind(key);
    if (held == GAMUT_TREE_ABSENT) throw Error("", "there is no \"" + key + "\" here");
    if (held != want) throw Error("", key + " holds another kind of value");
  }
  std::pair<int64_t, double> scalar(const std::string& key, int want) const {
    need(key, want);
    int64_t integer = 0;
    double real = 0;
    gamut_error e{};
    detail::check(gamut_tree_scalar(t_, key.c_str(), &integer, &real, &e), e);
    return {integer, real};
  }
};

// A new, empty data dictionary to give an operation.
class Numbers : public NumbersView {
 public:
  Numbers() : NumbersView(nullptr) {
    gamut_tree* t = nullptr;
    gamut_error e{};
    detail::check(gamut_tree_new(&t, &e), e);
    t_ = t;
  }
  Numbers(Numbers&& other) noexcept : NumbersView(std::exchange(other.t_, nullptr)) {}
  Numbers& operator=(Numbers&& other) noexcept {
    if (this != &other) {
      gamut_tree_free(handle());
      t_ = std::exchange(other.t_, nullptr);
    }
    return *this;
  }
  Numbers(const Numbers&) = delete;
  Numbers& operator=(const Numbers&) = delete;
  ~Numbers() { gamut_tree_free(handle()); }

  gamut_tree* handle() & { return const_cast<gamut_tree*>(t_); }   // created here, never const
  using NumbersView::handle;

  void set_int(const std::string& key, int64_t value) {
    gamut_error e{};
    detail::check(gamut_tree_set_int(handle(), detail::text(key, "the key"), value, &e), e);
  }
  void set_bool(const std::string& key, bool value) {
    gamut_error e{};
    detail::check(gamut_tree_set_bool(handle(), detail::text(key, "the key"), value ? 1 : 0, &e), e);
  }
  void set_float(const std::string& key, double value) {
    gamut_error e{};
    detail::check(gamut_tree_set_float(handle(), detail::text(key, "the key"), value, &e), e);
  }
  void set_string(const std::string& key, const std::string& value) {
    gamut_error e{};
    detail::check(gamut_tree_set_string(handle(), detail::text(key, "the key"),
                                        detail::text(value, key.c_str()), &e), e);
  }
  void set_strings(const std::string& key, const std::vector<std::string>& values) {
    gamut_error e{};
    const std::vector<const char*> items = detail::texts(values, key.c_str());
    detail::check(gamut_tree_set_strings(handle(), detail::text(key, "the key"), items.data(),
                                         detail::count(items.size()), &e), e);
  }
  void set_null(const std::string& key) {
    gamut_error e{};
    detail::check(gamut_tree_set_null(handle(), detail::text(key, "the key"), &e), e);
  }
  void set_dict(const std::string& key) {
    gamut_error e{};
    detail::check(gamut_tree_set_dict(handle(), detail::text(key, "the key"), &e), e);
  }
  // values in C order with their shape; T as for get_array.
  template <class T>
  void set_array(const std::string& key, const std::vector<int64_t>& shape, const std::vector<T>& values) {
    gamut_error e{};
    detail::check(gamut_tree_set_array(handle(), detail::text(key, "the key"), detail::dtype<T>(),
                                       values.data(), detail::count(values.size()),
                                       static_cast<int>(shape.size()), shape.data(), &e), e);
  }
};

// --- contracts ---------------------------------------------------------------

// One operation of a model contract: the inputs it takes, in order, and
// each result it supplies with the application's output key.  numbers,
// when not null, is the operation's data and must outlive the call given
// it; read back, it is null (Contract::numbers reads it).  An attribution
// carries neither numbers nor repr.
struct Operation {
  std::string name, type;
  std::vector<std::string> inputs;
  std::vector<std::pair<std::string, std::string>> results;   // (result, output key)
  const NumbersView* numbers = nullptr;
  std::optional<std::string> repr = std::nullopt;
};

// What a prediction from a contract claims made it, a claim no reader
// verifies: the model's and the query's identities, and each operation's
// binding in name order.
struct Attribution {
  Identity model, query;
  std::vector<Operation> operations;
};

namespace detail {

inline Operation operation(const gamut_exchange_operation& op) {
  Operation out;
  out.name = op.name;
  out.type = op.type;
  if (op.repr) out.repr = op.repr;
  out.inputs = copied(op.inputs, op.n_inputs);
  for (int64_t k = 0; k < op.n_outputs; ++k) out.results.emplace_back(op.results[k], op.outputs[k]);
  return out;
}

}  // namespace detail

// --- studies -----------------------------------------------------------------

// A read-only view of a study: the reads, and the calls that publish it
// unchanged or use it as a base or layout.
class StudyView {
 public:
  // Views a study gamut/exchange.h made; the caller keeps it alive.
  explicit StudyView(const gamut_exchange* s) : s_(s) {}
  StudyView(const StudyView&) = default;
  StudyView& operator=(const StudyView&) = delete;  // never rebind the base of an owner
  StudyView(const Study&&) = delete;   // the view would outlive its study
  const gamut_exchange* handle() const& { return s_; }
  const gamut_exchange* handle() const&& = delete;

  // --- reading ---------------------------------------------------------------

  // file_id, title, license, source, references, note, marking,
  // computed_from_version_id, derived_from_version_ids or
  // trained_on_version_ids; format_version,
  // version_id, ancestor_version_ids, created and writer; in a prediction
  // model_version_id and query_version_id.
  std::optional<std::string> text(const std::string& key) const {
    std::vector<char> buffer(GAMUT_EXCHANGE_TEXT_SIZE);
    size_t length = 0;
    int present = 0;
    gamut_error e{};
    detail::check(gamut_exchange_get_text(s_, detail::text(key, "the key"), buffer.data(), buffer.size(),
                                          &length, &present, &e), e);
    if (!present) return std::nullopt;
    return std::string(buffer.data(), length);
  }
  // The name for people of a support, axis, quantity, label or
  // correspondence, when it has one.
  std::optional<std::string> display_name(const std::string& name) const {
    char shown[GAMUT_EXCHANGE_DISPLAY_SIZE] = "";
    size_t length = 0;
    int present = 0;
    gamut_error e{};
    detail::check(gamut_exchange_display_name(s_, detail::text(name, "the name"), shown, sizeof shown, &length,
                                              &present, &e), e);
    return present ? std::optional<std::string>(std::string(shown, length)) : std::nullopt;
  }
  // What the object is, in words, if the producer says: a sign convention, a
  // reference, a coordinate frame.
  std::optional<std::string> description(const std::string& name) const {
    char shown[GAMUT_EXCHANGE_DESCRIPTION_SIZE] = "";
    size_t length = 0;
    int present = 0;
    gamut_error e{};
    detail::check(gamut_exchange_description(s_, detail::text(name, "the name"), shown, sizeof shown, &length,
                                              &present, &e), e);
    return present ? std::optional<std::string>(std::string(shown, length)) : std::nullopt;
  }
  // Whether every value has been checked.
  bool checked() const {
    int out = 0;
    gamut_error e{};
    detail::check(gamut_exchange_checked(s_, &out, &e), e);
    return out != 0;
  }
  // The revision and the parent revision, each when declared.
  std::pair<std::optional<int64_t>, std::optional<int64_t>> revision() const {
    int has = 0, has_parent = 0;
    int64_t number = 0, parent = 0;
    gamut_error e{};
    detail::check(gamut_exchange_get_revision(s_, &has, &number, &has_parent, &parent, &e), e);
    return {has ? std::optional<int64_t>(number) : std::nullopt,
            has_parent ? std::optional<int64_t>(parent) : std::nullopt};
  }
  // The keyed notes; the unkeyed note and the marking are read with text().
  std::map<std::string, Note> notes() const {
    int64_t n = 0;
    gamut_error e{};
    detail::check(gamut_exchange_note_count(s_, &n, &e), e);
    std::map<std::string, Note> out;
    std::vector<char> text(GAMUT_EXCHANGE_TEXT_SIZE);
    for (int64_t i = 0; i < n; ++i) {
      char key[GAMUT_EXCHANGE_NAME_SIZE] = "";
      int kind = 0;
      int64_t integer = 0;
      double real = 0;
      detail::check(gamut_exchange_note_at(s_, i, key, sizeof key, &kind, text.data(), text.size(), &integer,
                                           &real, &e), e);
      switch (kind) {
        case GAMUT_EXCHANGE_NOTE_TEXT: out.emplace(key, std::string(text.data())); break;
        case GAMUT_EXCHANGE_NOTE_INT64: out.emplace(key, integer); break;
        case GAMUT_EXCHANGE_NOTE_FLOAT64: out.emplace(key, real); break;
        default: throw Error("", std::string(key) + " is a note of unknown kind " + std::to_string(kind));
      }
    }
    return out;
  }
  int64_t row_count() const {
    int64_t n = 0;
    gamut_error e{};
    detail::check(gamut_exchange_rows(s_, nullptr, 0, &n, &e), e);
    return n;
  }
  std::vector<int64_t> rows() const {
    std::vector<int64_t> ids(static_cast<size_t>(row_count()));
    int64_t n = 0;
    gamut_error e{};
    detail::check(gamut_exchange_rows(s_, ids.data(), detail::count(ids.size()), &n, &e), e);
    return ids;
  }
  // what: a GAMUT_EXCHANGE_* collection (SUPPORTS, QUANTITIES, ...).
  int64_t count(int what) const {
    int64_t n = 0;
    gamut_error e{};
    detail::check(gamut_exchange_count(s_, what, &n, &e), e);
    return n;
  }
  // The index gamut/exchange.h takes for the named member of a collection.
  int64_t find(int what, const std::string& name) const {
    int64_t index = 0;
    gamut_error e{};
    detail::check(gamut_exchange_find(s_, what, detail::text(name, "the name"), &index, &e), e);
    return index;
  }
  std::vector<std::string> names(int what) const {
    std::vector<std::string> out;
    for (int64_t i = 0, n = count(what); i < n; ++i) {
      char name[GAMUT_EXCHANGE_NAME_SIZE] = "";
      const size_t size = sizeof name;
      gamut_error e{};
      int status = 0;
      switch (what) {
        case GAMUT_EXCHANGE_SUPPORTS:
          status = gamut_exchange_support_info(s_, i, name, size, nullptr, 0, nullptr, nullptr, nullptr,
                                               nullptr, &e);
          break;
        case GAMUT_EXCHANGE_QUANTITIES:
          status = gamut_exchange_quantity_info(s_, i, name, size, nullptr, 0, nullptr, 0, nullptr, nullptr, &e);
          break;
        case GAMUT_EXCHANGE_CORRESPONDENCES:
          status = gamut_exchange_correspondence(s_, i, name, size, nullptr, 0, nullptr, 0, nullptr, &e);
          break;
        case GAMUT_EXCHANGE_AXES:
          status = gamut_exchange_axis(s_, i, name, size, nullptr, nullptr, 0, nullptr, &e);
          break;
        case GAMUT_EXCHANGE_ROW_LABELS:
          status = gamut_exchange_row_label(s_, i, name, size, nullptr, 0, nullptr, nullptr, nullptr, &e);
          break;
        default:
          status = gamut_exchange_mesh_label(s_, i, name, size, nullptr, 0, nullptr, nullptr, nullptr,
                                             nullptr, &e);
          break;
      }
      detail::check(status, e);
      out.emplace_back(name);
    }
    return out;
  }

  Description describe(const std::string& name) const {
    const int64_t index = find(GAMUT_EXCHANGE_QUANTITIES, name);
    char units[GAMUT_EXCHANGE_NAME_SIZE] = "", support[GAMUT_EXCHANGE_NAME_SIZE] = "";
    int64_t rank = 0;
    Description out;
    gamut_error e{};
    detail::check(gamut_exchange_quantity_info(s_, index, nullptr, 0, units, sizeof units, support,
                                               sizeof support, &rank, nullptr, &e), e);
    detail::check(gamut_exchange_quantity_dtype(s_, index, &out.dtype, &e), e);
    out.units = units;
    out.support = support;
    for (int64_t d = 0; d < rank; ++d) {
      char dimension[GAMUT_EXCHANGE_NAME_SIZE] = "";
      Dimension dim;
      detail::check(gamut_exchange_quantity_dimension(s_, index, d, &dim.role, dimension, sizeof dimension,
                                                      &dim.extent, &e), e);
      dim.name = dimension;
      out.dimensions.push_back(std::move(dim));
    }
    return out;
  }
  // Every value of a constant, row quantity or node field on a fixed or
  // moving support, as stored: T is its element type.
  template <class T>
  Block<T> typed_values(const std::string& name) const {
    static_assert(detail::is_value<T>, "values are double, float or int64_t");
    const int64_t index = find(GAMUT_EXCHANGE_QUANTITIES, name);
    int64_t n = 0;
    Block<T> b;
    gamut_error e{};
    detail::check(gamut_exchange_quantity_typed_values(s_, index, detail::dtype<T>(), nullptr, 0, nullptr, 0,
                                                       &n, &b.n_missing, &e), e);
    b.shape = describe(name).shape();
    b.values.resize(static_cast<size_t>(n));
    b.reasons.resize(static_cast<size_t>(n));
    detail::check(gamut_exchange_quantity_typed_values(s_, index, detail::dtype<T>(), b.values.data(), n,
                                                       b.reasons.data(), n, &n, &b.n_missing, &e), e);
    return b;
  }
  template <class T>
  T constant(const std::string& name) const {
    if (!describe(name).dimensions.empty()) throw Error("", name + " has dimensions; it is not a constant");
    return typed_values<T>(name).values.at(0);
  }
  // Row values or a node field on a fixed or moving support, for the rows
  // named in `rows`, in that order.  The block keeps every dimension, even
  // an empty or single one.
  template <class T>
  Block<T> block(const std::string& name, const std::vector<int64_t>& rows,
                 const std::vector<Span>& spans = {}) const {
    return read_block<T>(Reader::dense, name, nullptr, rows, spans);
  }
  // A cell field on the expected fixed or moving support.
  template <class T>
  Block<T> cell_block(const std::string& name, const std::string& support, const std::vector<int64_t>& rows,
                      const std::vector<Span>& spans = {}) const {
    return read_block<T>(Reader::cells, name, &support, rows, spans);
  }
  // A node field on the expected changing support: whole rows, so spans
  // select fixed axes only.
  template <class T>
  ChangingBlock<T> changing_block(const std::string& name, const std::string& support,
                                  const std::vector<int64_t>& rows, const std::vector<Span>& spans = {}) const {
    return read_block<T>(Reader::changing, name, &support, rows, spans);
  }
  // A cell field on the expected changing support, with its own offsets.
  template <class T>
  ChangingBlock<T> changing_cell_block(const std::string& name, const std::string& support,
                                       const std::vector<int64_t>& rows,
                                       const std::vector<Span>& spans = {}) const {
    return read_block<T>(Reader::changing_cells, name, &support, rows, spans);
  }

  // A fixed support without the cells of a mesh.  geometry gives sites, points
  // and cells together.
  Support support(const std::string& name) const {
    const int64_t index = find(GAMUT_EXCHANGE_SUPPORTS, name);
    char units[GAMUT_EXCHANGE_NAME_SIZE] = "";
    int64_t n = 0;
    Support out;
    gamut_error e{};
    detail::check(gamut_exchange_support(s_, index, nullptr, 0, units, sizeof units, &n, &e), e);
    detail::check(gamut_exchange_support_dimensions(s_, index, &out.dimensions, &e), e);
    out.units = units;
    out.site_ids.resize(static_cast<size_t>(n));
    out.points.resize(static_cast<size_t>(n * out.dimensions));
    detail::check(gamut_exchange_support_sites_nd(s_, index, out.dimensions, out.site_ids.data(), n,
                                                  out.points.data(), detail::count(out.points.size()), &e), e);
    return out;
  }
  // Any support, to choose its reader: support, moving_support, catalog or
  // position_field_support.
  SupportInfo support_info(const std::string& name) const {
    return support_at(find(GAMUT_EXCHANGE_SUPPORTS, name));
  }
  MovingSupport moving_support(const std::string& name) const {
    const int64_t index = find(GAMUT_EXCHANGE_SUPPORTS, name);
    const SupportInfo about = support_at(index);
    gamut_error e{};
    // A changing catalog is no rectangle: the core refuses any other kind
    // before buffers are sized for it.
    detail::check(gamut_exchange_moving_support(s_, index, about.dimensions, nullptr, 0, nullptr, 0, nullptr, 0,
                                                nullptr, 0, nullptr, nullptr, 0, &e), e);
    MovingSupport out;
    out.units = about.units;
    out.shape = {about.n_instances, about.n_sites, about.dimensions};
    out.instance_ids.resize(static_cast<size_t>(about.n_instances));
    out.site_ids.resize(static_cast<size_t>(about.n_sites));
    out.points.resize(static_cast<size_t>(about.n_instances * about.n_sites * about.dimensions));
    out.selectors.resize(static_cast<size_t>(row_count()));
    char group[GAMUT_EXCHANGE_NAME_SIZE] = "";
    int has_group = 0;
    detail::check(gamut_exchange_moving_support(s_, index, about.dimensions, out.instance_ids.data(),
                                                detail::count(out.instance_ids.size()), out.site_ids.data(),
                                                detail::count(out.site_ids.size()), out.points.data(),
                                                detail::count(out.points.size()), out.selectors.data(),
                                                detail::count(out.selectors.size()), &has_group, group,
                                                sizeof group, &e), e);
    if (has_group) out.group = group;
    return out;
  }
  // The vector and reference shape of a position-field support.
  // row_geometry gives the shape of a row.
  PositionFieldSupport position_field_support(const std::string& name) const {
    const int64_t index = find(GAMUT_EXCHANGE_SUPPORTS, name);
    const SupportInfo about = support_at(index);
    char vector[GAMUT_EXCHANGE_NAME_SIZE] = "";
    int has_reference = 0;
    gamut_error e{};
    // Any other kind is refused before buffers are sized for it.
    detail::check(gamut_exchange_position_field_support(s_, index, about.dimensions, vector, sizeof vector,
                                                        nullptr, 0, &has_reference, nullptr, 0, &e), e);
    PositionFieldSupport out;
    out.units = about.units;
    out.dimensions = about.dimensions;
    out.vector = vector;
    out.site_ids.resize(static_cast<size_t>(about.n_sites));
    std::vector<double> points(has_reference ? static_cast<size_t>(about.n_sites * about.dimensions) : 0);
    detail::check(gamut_exchange_position_field_support(
                      s_, index, about.dimensions, nullptr, 0, out.site_ids.data(), about.n_sites, nullptr,
                      has_reference ? points.data() : nullptr, detail::count(points.size()), &e), e);
    if (has_reference) out.reference = std::move(points);
    return out;
  }
  // The sites, points and cells that a row has on any support.  Where the
  // positions are fields, a row with a missing one is refused.
  Geometry row_geometry(const std::string& name, int64_t row) const {
    const int64_t index = find(GAMUT_EXCHANGE_SUPPORTS, name);
    const SupportInfo about = support_at(index);
    if (about.kind == GAMUT_EXCHANGE_FIXED_SUPPORT) return geometry(name);
    if (about.kind != GAMUT_EXCHANGE_POSITION_FIELD_SUPPORT) return geometry(name, row_instances(name, {row}).at(0));
    Geometry out;
    out.dimensions = about.dimensions;
    out.site_ids.resize(static_cast<size_t>(about.n_sites));
    out.points.resize(static_cast<size_t>(about.n_sites * about.dimensions));
    // An empty vector may have no buffer, which the core takes for none given.
    double none = 0;
    gamut_error e{};
    // The site IDs alone: a damaged reference shape is none of the row's.
    detail::check(gamut_exchange_position_field_support(s_, index, about.dimensions, nullptr, 0,
                                                        out.site_ids.data(), about.n_sites, nullptr, nullptr, 0,
                                                        &e), e);
    detail::check(gamut_exchange_row_positions(s_, index, row, about.dimensions,
                                               out.points.empty() ? &none : out.points.data(),
                                               detail::count(out.points.size()), &e), e);
    out.cells = cells(name);
    return out;
  }
  // A changing support's catalog.
  Catalog catalog(const std::string& name) const {
    const int64_t index = find(GAMUT_EXCHANGE_SUPPORTS, name);
    const SupportInfo about = support_at(index);
    Catalog out;
    out.units = about.units;
    out.dimensions = about.dimensions;
    out.instance_ids.resize(static_cast<size_t>(about.n_instances));
    out.geometry.resize(static_cast<size_t>(about.n_instances) + 1);
    out.site_ids.resize(static_cast<size_t>(about.n_sites));
    out.points.resize(static_cast<size_t>(about.n_sites * about.dimensions));
    char group[GAMUT_EXCHANGE_NAME_SIZE] = "";
    int has_group = 0;
    gamut_error e{};
    detail::check(gamut_exchange_support_catalog_nd(s_, index, out.dimensions, out.instance_ids.data(),
                                                    detail::count(out.instance_ids.size()), out.geometry.data(),
                                                    detail::count(out.geometry.size()), out.site_ids.data(),
                                                    detail::count(out.site_ids.size()), out.points.data(),
                                                    detail::count(out.points.size()), &e), e);
    detail::check(gamut_exchange_support_group(s_, index, &has_group, group, sizeof group, &e), e);
    if (has_group) out.group = group;
    return out;
  }
  // One instance of a moving or changing support, read alone.  A fixed
  // support takes no instance.  row_instances gives the instance of a row.
  Geometry geometry(const std::string& name, std::optional<int64_t> chosen = {}) const {
    const int64_t index = find(GAMUT_EXCHANGE_SUPPORTS, name);
    const SupportInfo about = support_at(index);
    if (about.kind == GAMUT_EXCHANGE_POSITION_FIELD_SUPPORT) {
      throw Error("", name + " has no instances; its positions are fields. row_geometry gives those of a row");
    }
    if (chosen.has_value() == (about.kind == GAMUT_EXCHANGE_FIXED_SUPPORT)) {
      throw Error("", name + (chosen ? " is a fixed support, without instances"
                                     : " has instances; name one, such as row_instances gives"));
    }
    const int64_t instance = chosen.value_or(0);
    int64_t n_sites = 0, n_cells = 0, refs = 0;
    gamut_error e{};
    detail::check(gamut_exchange_instance_info(s_, index, instance, &n_sites, &n_cells, &refs, &e), e);
    int has_cells = 0;
    if (about.kind == GAMUT_EXCHANGE_CHANGING_SUPPORT) {
      detail::check(gamut_exchange_changing_cell_info(s_, index, &has_cells, nullptr, nullptr, nullptr, &e), e);
    } else {
      has_cells = n_cells > 0;
    }
    Geometry out;
    if (about.kind != GAMUT_EXCHANGE_FIXED_SUPPORT) out.instance = instance;
    out.dimensions = about.dimensions;
    out.site_ids.resize(static_cast<size_t>(n_sites));
    out.points.resize(static_cast<size_t>(n_sites * about.dimensions));
    Cells c;
    sized(c, n_cells, refs);
    detail::check(gamut_exchange_instance(s_, index, instance, about.dimensions, out.site_ids.data(), n_sites,
                                          out.points.data(), detail::count(out.points.size()), c.ids.data(),
                                          c.types.data(), n_cells, c.offsets.data(),
                                          detail::count(c.offsets.size()), c.node_ids.data(), refs, &e), e);
    if (has_cells) out.cells = std::move(c);
    return out;
  }
  // The instance ID that each row named in `rows` has on a moving or
  // changing support.
  std::vector<int64_t> row_instances(const std::string& support, const std::vector<int64_t>& rows) const {
    std::vector<int64_t> out(rows.size());
    gamut_error e{};
    detail::check(gamut_exchange_row_instances(s_, find(GAMUT_EXCHANGE_SUPPORTS, support), rows.data(),
                                               detail::count(rows.size()), out.data(), detail::count(out.size()),
                                               &e), e);
    return out;
  }
  // The instance each row named in `rows`, in that order, selects on a
  // changing support, even one that holds no field.
  Selection selection(const std::string& support, const std::vector<int64_t>& rows) const {
    const int64_t index = find(GAMUT_EXCHANGE_SUPPORTS, support);
    Selection out;
    out.instance_ids.resize(rows.size());
    out.row_offsets.resize(rows.size() + 1);
    gamut_error e{};
    detail::check(gamut_exchange_support_selection(s_, index, rows.data(), detail::count(rows.size()),
                                                   out.instance_ids.data(), detail::count(out.instance_ids.size()),
                                                   out.row_offsets.data(), detail::count(out.row_offsets.size()),
                                                   nullptr, &e), e);
    return out;
  }
  // The cells of a fixed or moving support; none for a point set.
  std::optional<Cells> cells(const std::string& support) const {
    const int64_t index = find(GAMUT_EXCHANGE_SUPPORTS, support);
    int64_t n = 0, refs = 0;
    gamut_error e{};
    detail::check(gamut_exchange_cell_counts(s_, index, &n, &refs, &e), e);
    if (n == 0) return std::nullopt;
    Cells out;
    sized(out, n, refs);
    detail::check(gamut_exchange_cells(s_, index, out.ids.data(), detail::count(out.ids.size()), out.types.data(),
                                       detail::count(out.types.size()), out.offsets.data(),
                                       detail::count(out.offsets.size()), out.node_ids.data(),
                                       detail::count(out.node_ids.size()), &e), e);
    return out;
  }
  // The cells of a changing support; none when it declares none.
  std::optional<ChangingCells> changing_cells(const std::string& support) const {
    const int64_t index = find(GAMUT_EXCHANGE_SUPPORTS, support);
    int has_cells = 0;
    int64_t n = 0, refs = 0;
    gamut_error e{};
    detail::check(gamut_exchange_changing_cell_info(s_, index, &has_cells, &n, &refs, nullptr, &e), e);
    if (!has_cells) return std::nullopt;
    ChangingCells out;
    sized(out, n, refs);
    out.instance_offsets.resize(static_cast<size_t>(support_at(index).n_instances) + 1);
    detail::check(gamut_exchange_changing_cells(s_, index, out.instance_offsets.data(),
                                                detail::count(out.instance_offsets.size()), out.ids.data(),
                                                detail::count(out.ids.size()), out.types.data(),
                                                detail::count(out.types.size()), out.offsets.data(),
                                                detail::count(out.offsets.size()), out.node_ids.data(),
                                                detail::count(out.node_ids.size()), &e), e);
    return out;
  }
  Axis axis(const std::string& name) const {
    const int64_t index = find(GAMUT_EXCHANGE_AXES, name);
    char units[GAMUT_EXCHANGE_NAME_SIZE] = "";
    Axis out;
    gamut_error e{};
    detail::check(gamut_exchange_axis(s_, index, nullptr, 0, &out.kind, units, sizeof units, &out.length, &e),
                  e);
    out.units = units;
    if (out.kind == GAMUT_EXCHANGE_COORDINATES) {
      out.coordinates.resize(static_cast<size_t>(out.length));
      detail::check(gamut_exchange_axis_coordinates(s_, index, out.coordinates.data(), out.length, &e), e);
    } else if (out.kind == GAMUT_EXCHANGE_LABELS) {
      for (int64_t k = 0; k < out.length; ++k) {
        char label[GAMUT_EXCHANGE_CATEGORY_SIZE] = "";
        size_t length = 0;
        detail::check(gamut_exchange_axis_label(s_, index, k, label, sizeof label, &length, &e), e);
        out.labels.emplace_back(label, length);
      }
    }
    return out;
  }
  // The input declaration of a quantity, when it has one.
  std::optional<Input> input(const std::string& name) const {
    char role[GAMUT_EXCHANGE_NAME_SIZE] = "";
    int declared = 0, has_bounds = 0;
    double lower = 0, upper = 0;
    gamut_error e{};
    detail::check(gamut_exchange_quantity_input(s_, find(GAMUT_EXCHANGE_QUANTITIES, name), &declared, role,
                                                sizeof role, &has_bounds, &lower, &upper, &e), e);
    if (!declared) return std::nullopt;
    Input out{role, std::nullopt};
    if (has_bounds) out.bounds = std::make_pair(lower, upper);
    return out;
  }
  // Whether the file says that the quantity is a result; false where it does
  // not say, and for an input or a constant.
  bool is_result(const std::string& name) const {
    int result = 0;
    gamut_error e{};
    detail::check(gamut_exchange_quantity_is_result(s_, find(GAMUT_EXCHANGE_QUANTITIES, name), &result, &e), e);
    return result != 0;
  }
  // The BitRound mantissa count the producer declared for a result, when
  // declared.  No value is rounded or checked against it.
  std::optional<int64_t> round_bits(const std::string& name) const {
    int present = 0;
    int64_t bits = 0;
    gamut_error e{};
    detail::check(gamut_exchange_quantity_round_bits(s_, find(GAMUT_EXCHANGE_QUANTITIES, name), &present, &bits,
                                                     &e), e);
    return present ? std::optional<int64_t>(bits) : std::nullopt;
  }
  // The result a quantity describes, when it declares one.
  std::optional<Relation> relation(const std::string& name) const {
    char of[GAMUT_EXCHANGE_NAME_SIZE] = "", statistic[GAMUT_EXCHANGE_NAME_SIZE] = "";
    char method[GAMUT_EXCHANGE_DISPLAY_SIZE] = "", with_respect_to[GAMUT_EXCHANGE_NAME_SIZE] = "";
    int present = 0, has_q = 0;
    double q = 0;
    gamut_error e{};
    detail::check(gamut_exchange_quantity_relation(s_, find(GAMUT_EXCHANGE_QUANTITIES, name), &present, of,
                                                   sizeof of, statistic, sizeof statistic, method, sizeof method,
                                                   &has_q, &q, with_respect_to, sizeof with_respect_to, &e), e);
    if (!present) return std::nullopt;
    // C writes "" for a part not declared; the core never holds an empty one.
    const auto part = [](const char* s) { return *s ? std::optional<std::string>(s) : std::nullopt; };
    return Relation{of, part(statistic), has_q ? std::optional<double>(q) : std::nullopt, part(method),
                    part(with_respect_to)};
  }
  // A field's vector component, when it declares one.
  std::optional<Component> component(const std::string& name) const {
    char vector[GAMUT_EXCHANGE_NAME_SIZE] = "", axis[GAMUT_EXCHANGE_NAME_SIZE] = "";
    int present = 0;
    gamut_error e{};
    detail::check(gamut_exchange_quantity_component(s_, find(GAMUT_EXCHANGE_QUANTITIES, name), &present, vector,
                                                    sizeof vector, axis, sizeof axis, &e), e);
    if (!present) return std::nullopt;
    return Component{vector, axis};
  }
  // The group label a time input names as its run group, when it names one.
  std::optional<std::string> run_group(const std::string& name) const {
    char label[GAMUT_EXCHANGE_NAME_SIZE] = "";
    int present = 0;
    gamut_error e{};
    detail::check(gamut_exchange_quantity_run_group(s_, find(GAMUT_EXCHANGE_QUANTITIES, name), &present, label,
                                                    sizeof label, &e), e);
    return present ? std::optional<std::string>(label) : std::nullopt;
  }
  RowLabel row_label(const std::string& name) const {
    const int64_t index = find(GAMUT_EXCHANGE_ROW_LABELS, name);
    char role[GAMUT_EXCHANGE_NAME_SIZE] = "";
    int64_t n_categories = 0, n_codes = 0;
    int dtype = 0;
    RowLabel out;
    gamut_error e{};
    detail::check(gamut_exchange_row_label(s_, index, nullptr, 0, role, sizeof role, &n_categories, &dtype,
                                           &n_codes, &e), e);
    out.role = role;
    out.categories = label_categories(gamut_exchange_row_label_category, index, n_categories);
    label_codes(dtype, n_codes, out.codes, [&](int want, void* codes, gamut_error* f) {
      return gamut_exchange_row_label_codes(s_, index, want, codes, n_codes, nullptr, f);
    });
    return out;
  }
  MeshLabel mesh_label(const std::string& name) const {
    const int64_t index = find(GAMUT_EXCHANGE_MESH_LABELS, name);
    char support[GAMUT_EXCHANGE_NAME_SIZE] = "";
    int64_t n_categories = 0, n_codes = 0;
    int dtype = 0;
    MeshLabel out;
    gamut_error e{};
    detail::check(gamut_exchange_mesh_label(s_, index, nullptr, 0, support, sizeof support, &out.dimension,
                                            &n_categories, &dtype, &n_codes, &e), e);
    out.support = support;
    // C counts no categories for a label without a dictionary.
    if (n_categories > 0)
      out.categories = label_categories(gamut_exchange_mesh_label_category, index, n_categories);
    label_codes(dtype, n_codes, out.codes, [&](int want, void* codes, gamut_error* f) {
      return gamut_exchange_mesh_label_codes(s_, index, support, out.dimension, want, codes, n_codes, nullptr, f);
    });
    return out;
  }
  // The group label the study names as its generalisation group, when it
  // names one.
  std::optional<std::string> generalisation_group() const {
    char label[GAMUT_EXCHANGE_NAME_SIZE] = "";
    int present = 0;
    gamut_error e{};
    detail::check(gamut_exchange_get_generalisation_group(s_, &present, label, sizeof label, &e), e);
    return present ? std::optional<std::string>(label) : std::nullopt;
  }
  // A correspondence, its pairs in stored order.
  Correspondence correspondence(const std::string& name) const {
    const int64_t index = find(GAMUT_EXCHANGE_CORRESPONDENCES, name);
    char from[GAMUT_EXCHANGE_NAME_SIZE] = "", to[GAMUT_EXCHANGE_NAME_SIZE] = "";
    int64_t n = 0;
    gamut_error e{};
    detail::check(gamut_exchange_correspondence(s_, index, nullptr, 0, from, sizeof from, to, sizeof to, &n, &e),
                  e);
    Correspondence out{from, to, std::vector<int64_t>(static_cast<size_t>(n)),
                       std::vector<int64_t>(static_cast<size_t>(n))};
    detail::check(gamut_exchange_correspondence_pairs(s_, index, out.from_sites.data(), out.to_sites.data(), n, &e),
                  e);
    return out;
  }
  // What a prediction from a contract claims made it; none for any other
  // study.
  std::optional<Attribution> attribution() const {
    const gamut_exchange_attribution* a = nullptr;
    gamut_error e{};
    detail::check(gamut_exchange_attribution_view(s_, &a, &e), e);
    if (!a) return std::nullopt;
    Attribution out{{a->model_id, a->model_revision}, {a->query_id, a->query_revision}, {}};
    for (int64_t k = 0; k < a->n_operations; ++k) out.operations.push_back(detail::operation(a->operations[k]));
    return out;
  }

  // --- new files -------------------------------------------------------------
  // Each publishes a new file and never replaces one.  It returns the
  // library's notice after publication: "" or a cleanup notice beginning
  // "published; ".  A failure throws and publishes nothing.

  std::string create(const std::string& path, const Options& options = {}) const {
    const detail::Given given(options);
    detail::Notice notice;
    gamut_error e{};
    detail::check(gamut_exchange_create_with(s_, detail::text(path, "the path"), given.get(), &e), e);
    return notice.take(e);
  }
  // Revision `revision` of this study with batch's rows: the rows added
  // and the notice.
  std::pair<int64_t, std::string> create_revision(const StudyView& batch, int64_t revision,
                                                  const std::string& path, const Options& options = {}) const {
    const detail::Given given(options);
    int64_t appended = 0;
    detail::Notice notice;
    gamut_error e{};
    detail::check(gamut_exchange_create_revision_with(s_, batch.s_, revision, detail::text(path, "the path"),
                                                      given.get(), &appended, &e), e);
    return {appended, notice.take(e)};
  }
  // Revision `revision` of this study with what `results`, a study without
  // file_id, holds for some of its rows: quantities this study lacks and
  // values it is missing.  Nothing it holds changes.  `belong` states that
  // the two belong together where results do not name this study
  // (computed_from_version_id).  missing_reason, a reason code, says why a
  // new quantity misses the rows results lack.  `status` gives rows of
  // results another category of the status label: look at the status of the
  // rows filled in, which can still say that a run failed.
  Added add_results(const StudyView& results, int64_t revision, const std::string& path, bool belong = false,
                    int missing_reason = 0, const std::map<int64_t, std::string>& status = {},
                    const Options& options = {}) const {
    const detail::Given given(options);
    std::vector<int64_t> rows;
    std::vector<const char*> categories;
    for (const auto& [row, category] : status) {
      rows.push_back(row);
      categories.push_back(detail::text(category, "a status"));
    }
    Added out;
    detail::Notice notice;
    gamut_error e{};
    detail::check(gamut_exchange_add_results(s_, results.s_, revision, detail::text(path, "the path"),
                                             belong ? 1 : 0, missing_reason, rows.data(), categories.data(),
                                             detail::count(rows.size()), given.get(), &out.values, &out.repeated,
                                             &out.compared, &e), e);
    out.notice = notice.take(e);
    return out;
  }
  // A model contract whose layout is this study, of no rows and no
  // identity of its own.
  std::string create_contract(const std::string& model_id, int64_t revision,
                              const std::vector<Operation>& operations, const std::string& path,
                              std::optional<int64_t> parent = std::nullopt, const Options& options = {}) const {
    const detail::Given given(options);
    std::vector<std::vector<const char*>> inputs, results, outputs;
    std::vector<gamut_exchange_operation> ops;
    inputs.reserve(operations.size());
    results.reserve(operations.size());
    outputs.reserve(operations.size());
    for (const Operation& op : operations) {
      const auto* numbers = op.numbers ? op.numbers->handle() : nullptr;
      if (op.numbers && !numbers) throw Error("", op.name + " references an empty dictionary handle");
      inputs.push_back(detail::texts(op.inputs, "an input"));
      results.emplace_back();
      outputs.emplace_back();
      for (const auto& [result, key] : op.results) {
        results.back().push_back(detail::text(result, "a result"));
        outputs.back().push_back(detail::text(key, "an output key"));
      }
      ops.push_back({detail::text(op.name, "the operation's name"), detail::text(op.type, "the operation's type"),
                     detail::text_or_null(op.repr, "the operation's repr"), inputs.back().data(),
                     detail::count(op.inputs.size()), results.back().data(), outputs.back().data(),
                     detail::count(op.results.size()), numbers});
    }
    const gamut_exchange_contract_spec spec = {s_, detail::text(model_id, "the model_id"), revision,
                                               parent ? 1 : 0, parent.value_or(0), ops.data(),
                                               detail::count(ops.size())};
    detail::Notice notice;
    gamut_error e{};
    detail::check(gamut_exchange_create_contract_with(&spec, detail::text(path, "the path"), given.get(), &e), e);
    return notice.take(e);
  }

 private:
  friend class Study;
  const gamut_exchange* s_ = nullptr;

  enum class Reader { dense, cells, changing, changing_cells };

  SupportInfo support_at(int64_t index) const {
    char units[GAMUT_EXCHANGE_NAME_SIZE] = "";
    SupportInfo out;
    gamut_error e{};
    detail::check(gamut_exchange_support_info(s_, index, nullptr, 0, units, sizeof units, &out.kind,
                                              &out.n_instances, &out.n_sites, &out.n_samples, &e), e);
    detail::check(gamut_exchange_support_dimensions(s_, index, &out.dimensions, &e), e);
    out.units = units;
    return out;
  }
  using CategoryReader = int (*)(const gamut_exchange*, int64_t, int64_t, char*, size_t, size_t*, gamut_error*);
  std::vector<std::string> label_categories(CategoryReader read, int64_t index, int64_t n) const {
    std::vector<std::string> out;
    for (int64_t k = 0; k < n; ++k) {
      char category[GAMUT_EXCHANGE_CATEGORY_SIZE] = "";
      size_t length = 0;
      gamut_error e{};
      detail::check(read(s_, index, k, category, sizeof category, &length, &e), e);
      out.emplace_back(category, length);
    }
    return out;
  }
  // n codes in the width the label stores; read(dtype, buffer, error) asks C
  // for them in that width.
  template <class Read>
  static void label_codes(int dtype, int64_t n, std::variant<std::vector<int32_t>, std::vector<int64_t>>& out,
                          Read read) {
    if (dtype == GAMUT_INT32) {
      out = std::vector<int32_t>();
    } else {
      out = std::vector<int64_t>();
    }
    std::visit([&](auto& v) {
      using C = typename std::decay_t<decltype(v)>::value_type;
      v.resize(static_cast<size_t>(n));
      gamut_error e{};
      detail::check(read(detail::dtype<C>(), v.data(), &e), e);
    }, out);
  }
  static void sized(Cells& c, int64_t n, int64_t refs) {
    c.ids.resize(static_cast<size_t>(n));
    c.types.resize(static_cast<size_t>(n));
    c.offsets.resize(static_cast<size_t>(n) + 1);
    c.node_ids.resize(static_cast<size_t>(refs));
  }

  // Asks for the shape, then copies into buffers of exactly that size.
  template <class T>
  ChangingBlock<T> read_block(Reader how, const std::string& name, const std::string* support,
                              const std::vector<int64_t>& rows, const std::vector<Span>& spans) const {
    static_assert(detail::is_value<T>, "values are double, float or int64_t");
    const int64_t index = find(GAMUT_EXCHANGE_QUANTITIES, name);
    int64_t rank = 0;
    gamut_error e{};
    detail::check(gamut_exchange_quantity_info(s_, index, nullptr, 0, nullptr, 0, nullptr, 0, &rank, nullptr, &e),
                  e);
    std::vector<gamut_exchange_span> selected;
    for (const Span& s : spans) selected.push_back({detail::text(s.dimension, "a span's dimension"), s.start, s.count});
    const char* on = support ? detail::text(*support, "the support") : nullptr;
    const int64_t n_rows = detail::count(rows.size());
    const bool packed = how == Reader::changing || how == Reader::changing_cells;
    ChangingBlock<T> b;
    b.shape.resize(static_cast<size_t>(rank));
    int64_t n = 0;
    const auto call = [&](T* values, uint8_t* reasons, int64_t* ids, int64_t* offsets) {
      gamut_error f{};
      int status = 0;
      if (how == Reader::cells) {
        status = gamut_exchange_cell_block(s_, index, on, rows.data(), n_rows, selected.data(),
                                           detail::count(selected.size()), b.shape.data(), rank,
                                           detail::dtype<T>(), values, n, reasons, n, &n, &b.n_missing, &f);
      } else {
        const auto reader = how == Reader::changing_cells ? gamut_exchange_changing_cell_block
                                                          : gamut_exchange_typed_block;
        status = reader(s_, index, on, rows.data(), n_rows, selected.data(), detail::count(selected.size()),
                        b.shape.data(), rank, detail::dtype<T>(), values, n, reasons, n, ids,
                        ids ? n_rows : 0, offsets, offsets ? n_rows + 1 : 0, &n, &b.n_missing, &f);
      }
      detail::check(status, f);
    };
    call(nullptr, nullptr, nullptr, nullptr);
    b.values.resize(static_cast<size_t>(n));
    b.reasons.resize(static_cast<size_t>(n));
    if (packed) {
      b.instance_ids.resize(rows.size());
      b.row_offsets.resize(rows.size() + 1);
    }
    call(b.values.data(), b.reasons.data(), packed ? b.instance_ids.data() : nullptr,
         packed ? b.row_offsets.data() : nullptr);
    return b;
  }
};

// A study this object owns: a new one to build, or one read from a file,
// which the builders refuse.
class Study : public StudyView {
 public:
  // An empty study: no rows, supports, quantities or metadata.
  Study() : StudyView(nullptr) {
    gamut_exchange* s = nullptr;
    gamut_error e{};
    detail::check(gamut_exchange_new(&s, &e), e);
    s_ = s;
  }
  // An empty study built straight into the new file at `path`, for one larger
  // than memory: values supplied in parts go to the disk as they come, and
  // create(path) finishes and publishes it.
  static Study at(const std::string& path, const Options& options = {}) {
    const detail::Given given(options);
    gamut_exchange* s = nullptr;
    gamut_error e{};
    detail::check(gamut_exchange_new_at(detail::text(path, "the path"), given.get(), &s, &e), e);
    return Study(s);
  }
  // Takes ownership of a study gamut/exchange.h made.
  explicit Study(gamut_exchange* owned) noexcept : StudyView(owned) {}
  Study(Study&& other) noexcept : StudyView(std::exchange(other.s_, nullptr)) {}
  Study& operator=(Study&& other) noexcept {
    if (this != &other) {
      gamut_exchange_release(handle());
      s_ = std::exchange(other.s_, nullptr);
    }
    return *this;
  }
  Study(const Study&) = delete;
  Study& operator=(const Study&) = delete;
  ~Study() { gamut_exchange_release(handle()); }

  gamut_exchange* handle() & { return const_cast<gamut_exchange*>(s_); }   // owned here, never const
  using StudyView::handle;

  // Checks every value of the study.
  void validate() {
    gamut_error e{};
    detail::check(gamut_exchange_validate(handle(), &e), e);
  }

  // --- building --------------------------------------------------------------
  // Each piece is checked as it is added; a refused piece leaves the study
  // as it was.

  // value nullopt removes the key.
  void set_text(const std::string& key, const std::optional<std::string>& value) {
    gamut_error e{};
    detail::check(gamut_exchange_set_text(handle(), detail::text(key, "the key"),
                                          detail::text_or_null(value, key.c_str()), &e), e);
  }
  // A name for people, such as "L/D"; nullopt removes it.
  void set_display_name(const std::string& name, const std::optional<std::string>& display) {
    gamut_error e{};
    detail::check(gamut_exchange_set_display_name(handle(), detail::text(name, "the name"),
                                                  detail::text_or_null(display, "the display name"), &e), e);
  }
  // In words, 1 to 4096 bytes: what a name and units leave open, such as a sign
  // convention, a reference or a coordinate frame.
  void set_description(const std::string& name, const std::optional<std::string>& description) {
    gamut_error e{};
    detail::check(gamut_exchange_set_description(handle(), detail::text(name, "the name"),
                                                  detail::text_or_null(description, "the description"), &e), e);
  }
  // Replaces every keyed note; an empty map clears them.  A key never
  // sets the marking or other text().
  void set_notes(const std::map<std::string, Note>& notes) {
    const std::vector<gamut_exchange_note> given = detail::notes_given(notes);
    gamut_error e{};
    detail::check(gamut_exchange_set_notes(handle(), given.data(), detail::count(given.size()), &e), e);
  }
  void set_revision(int64_t revision, std::optional<int64_t> parent = std::nullopt) {
    gamut_error e{};
    detail::check(gamut_exchange_set_revision(handle(), revision, parent ? 1 : 0, parent.value_or(0), &e), e);
  }
  void set_rows(const std::vector<int64_t>& ids) {
    gamut_error e{};
    detail::check(gamut_exchange_set_rows(handle(), ids.data(), detail::count(ids.size()), &e), e);
  }
  // A fixed support: site IDs and points [sites, dimensions] in C order.
  void add_support(const std::string& name, const std::string& units, int64_t dimensions,
                   const std::vector<int64_t>& site_ids, const std::vector<double>& points) {
    gamut_error e{};
    detail::check(gamut_exchange_add_support_nd(handle(), detail::text(name, "the name"),
                                                detail::text(units, "the units"), dimensions, site_ids.data(),
                                                detail::count(site_ids.size()), points.data(),
                                                detail::count(points.size()), &e), e);
  }
  // A support whose positions differ from row to row and are fields: for a
  // shape that a model computes or takes, or one measured with an
  // uncertainty.  Then add one field per direction and name each with
  // set_component(field, vector, "x").  `reference`, points [sites,
  // dimensions], is a shape to compare with, such as the design.
  void add_position_field_support(const std::string& name, const std::string& units, int64_t dimensions,
                                  const std::vector<int64_t>& site_ids, const std::string& vector,
                                  const std::optional<std::vector<double>>& reference = std::nullopt) {
    gamut_error e{};
    // An empty reference is one of no sites, not none.
    const double none = 0;
    const double* points = !reference ? nullptr : reference->empty() ? &none : reference->data();
    detail::check(gamut_exchange_add_position_field_support(
                      handle(), detail::text(name, "the name"), detail::text(units, "the units"), dimensions,
                      site_ids.data(), detail::count(site_ids.size()), points,
                      reference ? detail::count(reference->size()) : 0, detail::text(vector, "the vector"), &e), e);
  }
  // Cells on any support that is not changing: cell i joins the site IDs
  // node_ids[offsets[i]..offsets[i + 1]) in order.
  void set_cells(const std::string& support, const std::vector<int64_t>& cell_ids,
                 const std::vector<uint8_t>& types, const std::vector<int64_t>& offsets,
                 const std::vector<int64_t>& node_ids) {
    gamut_error e{};
    detail::check(gamut_exchange_set_cells(handle(), detail::text(support, "the support"), cell_ids.data(),
                                           detail::count(cell_ids.size()), types.data(),
                                           detail::count(types.size()), offsets.data(),
                                           detail::count(offsets.size()), node_ids.data(),
                                           detail::count(node_ids.size()), &e), e);
  }
  // A moving support, once the rows are set: one set of site IDs and, per
  // instance, a position for each, points of shape [instances, sites,
  // dimensions] in C order, and a catalog position per row in selectors.
  // A group names a row label whose code for each row is the ID of the
  // instance the row selects.
  void add_moving_support(const std::string& name, const std::string& units, const std::vector<int64_t>& shape,
                          const std::vector<int64_t>& instance_ids, const std::vector<int64_t>& site_ids,
                          const std::vector<double>& points, const std::vector<int64_t>& selectors,
                          const std::optional<std::string>& group = std::nullopt) {
    // The flat points cannot show whether instances or sites come first.
    if (shape.size() != 3 || shape[0] != detail::count(instance_ids.size()) ||
        shape[1] != detail::count(site_ids.size()))
      throw Error("", name + ": points of shape " + detail::shown(shape) + " given, [" +
                          std::to_string(instance_ids.size()) + ", " + std::to_string(site_ids.size()) +
                          ", dimensions] required for instances, sites, coordinates; nothing is reshaped");
    gamut_error e{};
    detail::check(gamut_exchange_add_moving_support(handle(), detail::text(name, "the name"),
                                                    detail::text(units, "the units"), shape[2], instance_ids.data(),
                                                    detail::count(instance_ids.size()), site_ids.data(),
                                                    detail::count(site_ids.size()), points.data(),
                                                    detail::count(points.size()), selectors.data(),
                                                    detail::count(selectors.size()),
                                                    detail::text_or_null(group, "the group"), &e), e);
  }
  // A changing support, once the rows are set: a catalog whose instance k
  // holds the sites [geometry[k], geometry[k + 1]) of site_ids, points
  // [sites, dimensions] in C order, and a catalog position per row in
  // selectors.  A group as for add_moving_support.
  void add_changing_support(const std::string& name, const std::string& units, int64_t dimensions,
                            const std::vector<int64_t>& instance_ids, const std::vector<int64_t>& geometry,
                            const std::vector<int64_t>& site_ids, const std::vector<double>& points,
                            const std::vector<int64_t>& selectors,
                            const std::optional<std::string>& group = std::nullopt) {
    gamut_error e{};
    detail::check(gamut_exchange_add_changing_support_with_group(
                      handle(), detail::text(name, "the name"), detail::text(units, "the units"), dimensions,
                      instance_ids.data(), detail::count(instance_ids.size()), geometry.data(),
                      detail::count(geometry.size()), site_ids.data(), detail::count(site_ids.size()),
                      points.data(), detail::count(points.size()), selectors.data(),
                      detail::count(selectors.size()), detail::text_or_null(group, "the group"), &e), e);
  }
  // Cells on a changing support: instance i owns cells
  // [instance_offsets[i], instance_offsets[i + 1]), and cell k joins the
  // site IDs node_ids[offsets[k]..offsets[k + 1]) of its own instance.
  // Cell and node IDs are local to their instance.
  void set_changing_cells(const std::string& support, const std::vector<int64_t>& instance_offsets,
                          const std::vector<int64_t>& cell_ids, const std::vector<uint8_t>& types,
                          const std::vector<int64_t>& offsets, const std::vector<int64_t>& node_ids) {
    gamut_error e{};
    detail::check(gamut_exchange_set_changing_cells(handle(), detail::text(support, "the support"),
                                                    instance_offsets.data(), detail::count(instance_offsets.size()),
                                                    cell_ids.data(), detail::count(cell_ids.size()), types.data(),
                                                    detail::count(types.size()), offsets.data(),
                                                    detail::count(offsets.size()), node_ids.data(),
                                                    detail::count(node_ids.size()), &e), e);
  }
  void add_coordinate_axis(const std::string& name, const std::string& units,
                           const std::vector<double>& coordinates) {
    gamut_error e{};
    detail::check(gamut_exchange_add_coordinate_axis(handle(), detail::text(name, "the name"),
                                                     detail::text(units, "the units"), coordinates.data(),
                                                     detail::count(coordinates.size()), &e), e);
  }
  void add_label_axis(const std::string& name, const std::vector<std::string>& labels) {
    const std::vector<const char*> l = detail::texts(labels, "a label");
    gamut_error e{};
    detail::check(gamut_exchange_add_label_axis(handle(), detail::text(name, "the name"), l.data(),
                                                detail::count(l.size()), &e), e);
  }
  void add_index_axis(const std::string& name, int64_t length) {
    gamut_error e{};
    detail::check(gamut_exchange_add_index_axis(handle(), detail::text(name, "the name"), length, &e), e);
  }
  // Pair k claims that site from_sites[k] of from_support is site
  // to_sites[k] of to_support.
  void add_correspondence(const std::string& name, const std::string& from_support, const std::string& to_support,
                          const std::vector<int64_t>& from_sites, const std::vector<int64_t>& to_sites) {
    if (from_sites.size() != to_sites.size())
      throw Error("", name + ": " + std::to_string(from_sites.size()) + " from site IDs and " +
                          std::to_string(to_sites.size()) + " to site IDs given; each pair holds one of each");
    gamut_error e{};
    detail::check(gamut_exchange_add_correspondence(handle(), detail::text(name, "the name"),
                                                    detail::text(from_support, "the from support"),
                                                    detail::text(to_support, "the to support"), from_sites.data(),
                                                    to_sites.data(), detail::count(from_sites.size()), &e), e);
  }

  // The shape the core requires of a quantity's values, checked as adding
  // it would check the declaration, without changing the study.
  // association: GAMUT_EXCHANGE_ROW_VALUES, _SITE_VALUES, _CELL_VALUES or
  // _CONSTANT; dtype: GAMUT_FLOAT64, GAMUT_FLOAT32 or GAMUT_INT64.
  Plan plan(const std::string& name, const std::string& units, const std::string& support,
            const std::vector<std::string>& axes, int dtype, int association) {
    const std::vector<const char*> a = detail::texts(axes, "an axis");
    const int64_t capacity = detail::count(axes.size()) + 2;
    Plan out;
    out.roles.resize(static_cast<size_t>(capacity));
    out.shape.resize(static_cast<size_t>(capacity));
    int64_t rank = 0;
    gamut_error e{};
    detail::check(gamut_exchange_plan_quantity(handle(), detail::text(name, "the name"),
                                               detail::text(units, "the units"), detail::support_or_null(support),
                                               a.data(), detail::count(a.size()), dtype, association,
                                               out.roles.data(), out.shape.data(), capacity, &rank,
                                               &out.n_values, &e), e);
    out.roles.resize(static_cast<size_t>(rank));
    out.shape.resize(static_cast<size_t>(rank));
    return out;
  }
  // Row values (support "") or a node field on `support`, then `axes`.
  // shape must be the plan's: [rows, axes...], [rows, sites, axes...] or,
  // on a changing support, [samples, axes...].  reasons is empty when
  // every value is present, or holds a code per value.
  template <class T>
  void add_typed_quantity(const std::string& name, const std::string& units, const std::vector<int64_t>& shape,
                          const std::vector<T>& values, const std::vector<std::string>& axes = {},
                          const std::string& support = "", const std::vector<uint8_t>& reasons = {}) {
    supply(name, units, shape, values, axes, support, reasons,
           support.empty() ? GAMUT_EXCHANGE_ROW_VALUES : GAMUT_EXCHANGE_SITE_VALUES);
  }
  // A cell field: [rows, cells, axes...], or [cell samples, axes...] on a
  // changing support.
  template <class T>
  void add_cell_quantity(const std::string& name, const std::string& units, const std::vector<int64_t>& shape,
                         const std::vector<T>& values, const std::string& support,
                         const std::vector<std::string>& axes = {}, const std::vector<uint8_t>& reasons = {}) {
    supply(name, units, shape, values, axes, support, reasons, GAMUT_EXCHANGE_CELL_VALUES);
  }
  // A quantity supplied a part at a time: next(values, reasons) puts the next
  // values, in the order of add_typed_quantity, into the vectors it is given
  // empty and returns true, or returns false after the last.  reasons left
  // empty means all are present.  association: GAMUT_EXCHANGE_ROW_VALUES,
  // _SITE_VALUES or _CELL_VALUES.  A failure drops the whole quantity.
  template <class T, class Next>
  void add_quantity_in_parts(const std::string& name, const std::string& units, Next next,
                             const std::vector<std::string>& axes = {}, const std::string& support = "",
                             int association = GAMUT_EXCHANGE_ROW_VALUES) {
    static_assert(detail::is_value<T>, "values are double, float or int64_t");
    const std::vector<const char*> a = detail::texts(axes, "an axis");
    int64_t n = 0;
    gamut_error e{};
    detail::check(gamut_exchange_begin_typed_quantity(handle(), detail::text(name, "the name"),
                                                      detail::text(units, "the units"),
                                                      detail::support_or_null(support), a.data(),
                                                      detail::count(a.size()), detail::dtype<T>(), association, &n,
                                                      &e), e);
    try {
      std::vector<T> values;
      std::vector<uint8_t> reasons;
      for (int64_t first = 0; next(values, reasons);) {
        if (!values.empty()) {
          detail::check(gamut_exchange_write_typed_values(handle(), first, detail::dtype<T>(), values.data(),
                                                          detail::count(values.size()),
                                                          reasons.empty() ? nullptr : reasons.data(),
                                                          detail::count(reasons.size()), &e), e);
        }
        first += detail::count(values.size());
        values.clear();
        reasons.clear();
      }
      detail::check(gamut_exchange_finish_quantity(handle(), &e), e);
    } catch (...) {
      gamut_exchange_discard_quantity(handle(), nullptr);
      throw;
    }
  }
  // A moving support whose positions are supplied an instance at a time, in
  // the order of instance_ids: points(k) gives the points [sites, dimensions]
  // of instance k as a std::vector<double>.
  template <class Points>
  void add_moving_support_in_parts(const std::string& name, const std::string& units, int64_t dimensions,
                                   const std::vector<int64_t>& instance_ids, const std::vector<int64_t>& site_ids,
                                   Points points, const std::vector<int64_t>& selectors,
                                   const std::optional<std::string>& group = std::nullopt) {
    gamut_error e{};
    detail::check(gamut_exchange_begin_moving_support(
                      handle(), detail::text(name, "the name"), detail::text(units, "the units"), dimensions,
                      instance_ids.data(), detail::count(instance_ids.size()), site_ids.data(),
                      detail::count(site_ids.size()), selectors.data(), detail::count(selectors.size()),
                      detail::text_or_null(group, "the group"), &e), e);
    by_instance(instance_ids, [&](size_t k) {
      Geometry g;
      g.points = points(k);
      return g;
    });
  }
  // A changing support supplied an instance at a time: instance(k) gives the
  // Geometry of instance k, its cell offsets from 0.  site_counts holds the
  // sites of each instance, cell_counts its cells, or nothing for a support
  // without cells, and n_node_ids the node IDs of all cells together.
  template <class Instance>
  void add_changing_support_in_parts(const std::string& name, const std::string& units, int64_t dimensions,
                                     const std::vector<int64_t>& instance_ids,
                                     const std::vector<int64_t>& site_counts, Instance instance,
                                     const std::vector<int64_t>& selectors,
                                     const std::vector<int64_t>& cell_counts = {}, int64_t n_node_ids = 0,
                                     const std::optional<std::string>& group = std::nullopt) {
    const auto offsets = [](const std::vector<int64_t>& counts) {
      std::vector<int64_t> out{0};
      for (int64_t n : counts) out.push_back(out.back() + n);
      return out;
    };
    const std::vector<int64_t> sites = offsets(site_counts), cells = offsets(cell_counts);
    const bool has_cells = !cell_counts.empty();
    gamut_error e{};
    detail::check(gamut_exchange_begin_changing_support(
                      handle(), detail::text(name, "the name"), detail::text(units, "the units"), dimensions,
                      instance_ids.data(), detail::count(instance_ids.size()), sites.data(),
                      detail::count(sites.size()), has_cells ? cells.data() : nullptr,
                      has_cells ? detail::count(cells.size()) : 0, n_node_ids, selectors.data(),
                      detail::count(selectors.size()), detail::text_or_null(group, "the group"), &e), e);
    by_instance(instance_ids, instance);
  }
  // One value for the whole study, kept bit for bit.
  template <class T>
  void add_constant(const std::string& name, const std::string& units, T value) {
    static_assert(detail::is_value<T>, "a constant is double, float or int64_t");
    gamut_error e{};
    detail::check(gamut_exchange_add_constant(handle(), detail::text(name, "the name"),
                                              detail::text(units, "the units"), detail::dtype<T>(), &value, &e),
                  e);
  }
  // role "design", "condition" or "time"; nullopt clears the declaration.
  void declare_input(const std::string& name, const std::optional<std::string>& role) {
    gamut_error e{};
    detail::check(gamut_exchange_declare_input(handle(), detail::text(name, "the name"),
                                               detail::text_or_null(role, "the role"), 0, 0.0, 0.0, &e), e);
  }
  // With the bounds the input lies in; no value is checked against them.
  void declare_input(const std::string& name, const std::string& role, double lower, double upper) {
    gamut_error e{};
    detail::check(gamut_exchange_declare_input(handle(), detail::text(name, "the name"),
                                               detail::text(role, "the role"), 1, lower, upper, &e), e);
  }
  // States that a quantity is a result, in place of an input declaration.
  void declare_result(const std::string& name, bool result = true) {
    gamut_error e{};
    detail::check(gamut_exchange_declare_result(handle(), detail::text(name, "the name"), result ? 1 : 0, &e), e);
  }
  // Records a result's BitRound mantissa count; nullopt clears it.  No
  // value is rounded.
  void set_round_bits(const std::string& name, std::optional<int64_t> bits) {
    gamut_error e{};
    detail::check(gamut_exchange_set_round_bits(handle(), detail::text(name, "the name"), bits ? 1 : 0,
                                                bits.value_or(0), &e), e);
  }
  // Declares the result a quantity describes, replacing any relation it
  // had; nullopt clears it.
  void set_relation(const std::string& name, const std::optional<Relation>& relation) {
    const Relation r = relation.value_or(Relation{});
    gamut_error e{};
    detail::check(gamut_exchange_set_relation(handle(), detail::text(name, "the name"),
                                              relation ? detail::text(r.of, "of") : nullptr,
                                              detail::text_or_null(r.statistic, "the statistic"),
                                              detail::text_or_null(r.method, "the method"), r.q ? 1 : 0,
                                              r.q.value_or(0.0),
                                              detail::text_or_null(r.with_respect_to, "with_respect_to"), &e), e);
  }
  // Names a field's vector and component axis; nullopt clears both.
  void set_component(const std::string& name, const std::optional<Component>& component) {
    gamut_error e{};
    detail::check(gamut_exchange_set_component(handle(), detail::text(name, "the name"),
                                               component ? detail::text(component->vector, "the vector") : nullptr,
                                               component ? detail::text(component->axis, "the axis") : nullptr, &e),
                  e);
  }
  // Names a group label as a time input's run group; nullopt clears it.
  void set_run_group(const std::string& name, const std::optional<std::string>& label) {
    gamut_error e{};
    detail::check(gamut_exchange_set_run_group(handle(), detail::text(name, "the name"),
                                               detail::text_or_null(label, "the label"), &e), e);
  }
  // codes: a position in categories per row, int32_t or int64_t, the
  // width stored.  role "group", "categorical", "design",
  // "condition", "result", "split" or "status".
  template <class C>
  void add_row_label(const std::string& name, const std::string& role, const std::vector<std::string>& categories,
                     const std::vector<C>& codes) {
    static_assert(std::is_same_v<C, int32_t> || std::is_same_v<C, int64_t>, "codes are int32_t or int64_t");
    const std::vector<const char*> c = detail::texts(categories, "a category");
    gamut_error e{};
    detail::check(gamut_exchange_add_row_label(handle(), detail::text(name, "the name"),
                                               detail::text(role, "the role"), c.data(), detail::count(c.size()),
                                               detail::dtype<C>(), codes.data(), detail::count(codes.size()), &e),
                  e);
  }
  // codes: one per stored site or cell of `support`, in catalog order on a
  // changing support, int32_t or int64_t, the width stored.  dimension:
  // GAMUT_EXCHANGE_SITE_DIMENSION or _CELL_DIMENSION.  With categories,
  // each code is a position in them; without, a signed identifier.
  template <class C>
  void add_mesh_label(const std::string& name, const std::string& support, int dimension,
                      const std::vector<C>& codes,
                      const std::optional<std::vector<std::string>>& categories = std::nullopt) {
    static_assert(std::is_same_v<C, int32_t> || std::is_same_v<C, int64_t>, "codes are int32_t or int64_t");
    if (categories && categories->empty())
      throw Error("", name + ": a dictionary of no categories given; give at least one, or none for signed "
                             "identifiers");
    const std::vector<const char*> c =
        categories ? detail::texts(*categories, "a category") : std::vector<const char*>();
    gamut_error e{};
    detail::check(gamut_exchange_add_mesh_label(handle(), detail::text(name, "the name"),
                                                detail::text(support, "the support"), dimension, c.data(),
                                                detail::count(c.size()), detail::dtype<C>(), codes.data(),
                                                detail::count(codes.size()), &e), e);
  }
  // Names a group label as the study's generalisation group; nullopt
  // clears it.
  void set_generalisation_group(const std::optional<std::string>& label) {
    gamut_error e{};
    detail::check(gamut_exchange_set_generalisation_group(handle(), detail::text_or_null(label, "the label"), &e),
                  e);
  }

 private:
  // Supplies each instance of the support just begun; a failure drops it.
  template <class Instance>
  void by_instance(const std::vector<int64_t>& ids, Instance instance) {
    try {
      gamut_error e{};
      for (size_t k = 0; k < ids.size(); ++k) {
        const Geometry g = instance(k);
        const Cells none, &c = g.cells ? *g.cells : none;
        if (c.ids.size() != c.types.size())
          throw Error("", "instance " + std::to_string(ids[k]) + " has another number of cell IDs than of types");
        detail::check(gamut_exchange_write_instance(
                          handle(), ids[k], g.site_ids.data(), detail::count(g.site_ids.size()), g.points.data(),
                          detail::count(g.points.size()), c.ids.data(), c.types.data(),
                          detail::count(c.ids.size()), c.offsets.data(), detail::count(c.offsets.size()),
                          c.node_ids.data(), detail::count(c.node_ids.size()), &e), e);
      }
      detail::check(gamut_exchange_finish_support(handle(), &e), e);
    } catch (...) {
      gamut_exchange_discard_support(handle(), nullptr);
      throw;
    }
  }
  // The flat vector alone cannot show which value belongs where: its shape
  // must be the plan's before C reads it.
  template <class T>
  void supply(const std::string& name, const std::string& units, const std::vector<int64_t>& shape,
              const std::vector<T>& values, const std::vector<std::string>& axes, const std::string& support,
              const std::vector<uint8_t>& reasons, int association) {
    static_assert(detail::is_value<T>, "values are double, float or int64_t");
    const Plan p = plan(name, units, support, axes, detail::dtype<T>(), association);
    if (shape != p.shape) {
      std::string roles;
      for (int r : p.roles) roles += (roles.empty() ? "" : ", ") + std::string(detail::role_name(r));
      throw Error("", name + ": shape " + detail::shown(shape) + " given, " + detail::shown(p.shape) +
                          " required for " + roles + "; nothing is reshaped");
    }
    const std::vector<const char*> a = detail::texts(axes, "an axis");
    const auto add = association == GAMUT_EXCHANGE_CELL_VALUES ? gamut_exchange_add_cell_quantity
                                                               : gamut_exchange_add_typed_quantity;
    gamut_error e{};
    detail::check(add(handle(), detail::text(name, "the name"), detail::text(units, "the units"),
                      detail::support_or_null(support), a.data(),
                      detail::count(a.size()), detail::dtype<T>(), values.data(), detail::count(values.size()),
                      reasons.empty() ? nullptr : reasons.data(), detail::count(reasons.size()), &e), e);
  }
};

// Opens a study file as a study the builders refuse.  The values stay in the
// file, open until the study is released, and each is checked before it is
// returned; validate() checks the rest.  With the options' check "all" the
// whole file is checked and read into memory first.
inline Study open(const std::string& path, const Options& options = {}) {
  const detail::Given given(options);
  gamut_exchange* s = nullptr;
  gamut_error e{};
  detail::check(gamut_exchange_open_with(detail::text(path, "the path"), given.get(), &s, &e), e);
  return Study(s);
}

// --- predictions -------------------------------------------------------------

// One result a request expects: its units, element type and dimensions,
// rows first, and its site or cell IDs in the support's order (none for
// a row result).
struct Expected {
  std::string result, units;
  int dtype = 0;
  std::vector<Dimension> dimensions;
  std::vector<int64_t> entities;
  int64_t n_values = 0;
  std::vector<int64_t> shape() const { return shape_of(dimensions); }
};

// The application's answer for one result: what it computed and the
// declaration it claims for it.  The core compares every part with the
// request before reading a value; nothing is converted or reordered.
struct Answer {
  std::string result, units;
  std::vector<Dimension> dimensions;
  std::vector<int64_t> entities;
  std::variant<std::vector<double>, std::vector<float>, std::vector<int64_t>> values;
};

// A checked request to apply a contract to chosen rows of a query: a
// snapshot that owns everything it holds, valid after the contract and the
// query are released.
class Request {
 public:
  // Takes ownership of a request gamut/exchange.h made.
  explicit Request(gamut_exchange_request* owned) : r_(owned) {
    gamut_error e{};
    if (gamut_exchange_request_view(r_, &info_, &e) != 0) {
      gamut_exchange_request_release(r_);
      throw Error(e);
    }
  }
  Request(Request&& other) noexcept
      : r_(std::exchange(other.r_, nullptr)), info_(std::exchange(other.info_, nullptr)) {}
  Request& operator=(Request&& other) noexcept {
    if (this != &other) {
      gamut_exchange_request_release(r_);
      r_ = std::exchange(other.r_, nullptr);
      info_ = std::exchange(other.info_, nullptr);
    }
    return *this;
  }
  Request(const Request&) = delete;
  Request& operator=(const Request&) = delete;
  ~Request() { gamut_exchange_request_release(r_); }

  // What you say of the prediction in words: key "source" for the program
  // that computed it, "title", "license", "references" or "note"; nullopt
  // removes it.  The predictions published from here on have it.
  void set_text(const std::string& key, const std::optional<std::string>& value) {
    gamut_error e{};
    detail::check(gamut_exchange_request_set_text(r_, detail::text(key, "the key"),
                                                  detail::text_or_null(value, "the value"), &e), e);
  }
  // Replaces every keyed note of the prediction, as Study::set_notes does.
  void set_notes(const std::map<std::string, Note>& notes) {
    const std::vector<gamut_exchange_note> given = detail::notes_given(notes);
    gamut_error e{};
    detail::check(gamut_exchange_request_set_notes(r_, given.data(), detail::count(given.size()), &e), e);
  }

  const gamut_exchange_request* handle() const& { return r_; }
  const gamut_exchange_request* handle() const&& = delete;
  // gamut_exchange_request_view's view, valid while this request lives.
  const gamut_exchange_request_info& view() const& { return info(); }
  const gamut_exchange_request_info& view() const&& = delete;
  // The selected study: the requested rows in order, each input with the
  // contract's declaration and the query's values, and the contract's
  // constants.  It has no identity and is read-only.
  StudyView inputs() const& { return StudyView(info().inputs); }
  StudyView inputs() const&& = delete;
  // What the query says that the request does not use: where a constant, or
  // a support or axis of results alone, differs from the contract's; then how
  // many of the requested rows have each status.
  std::vector<std::string> remarks() const {
    std::vector<std::string> out;
    while (const char* text = gamut_exchange_request_remark(r_, detail::count(out.size()))) out.emplace_back(text);
    return out;
  }
  std::vector<int64_t> rows() const { return std::vector<int64_t>(info().rows, info().rows + info().n_rows); }
  std::vector<Expected> expected() const {
    std::vector<Expected> out;
    for (int64_t k = 0; k < info().n_answers; ++k) {
      const gamut_exchange_answer& a = info().answers[k];
      Expected x{a.result, a.units, a.dtype, {}, {}, a.n_values};
      for (int64_t d = 0; d < a.rank; ++d)
        x.dimensions.push_back({a.dimensions[d].role, a.dimensions[d].name, a.dimensions[d].extent});
      if (a.n_entities > 0) x.entities.assign(a.entities, a.entities + a.n_entities);
      out.push_back(std::move(x));
    }
    return out;
  }
  Identity model() const { return {info().model_id, info().model_revision}; }
  Identity query() const { return {info().query_id, info().query_revision}; }
  Identity result() const { return {info().result_id, info().result_revision}; }

  // Publishes the answers, one per result in any order, for the request's
  // rows in its order, with an attribution naming both sources and every
  // binding.  Returns the notice, as StudyView::create.  A refusal leaves
  // the request as it was, to answer again.
  std::string publish(const std::vector<int64_t>& rows, const std::vector<Answer>& answers,
                      const std::string& path, const Options& options = {}) const {
    const detail::Given how(options);
    std::vector<std::vector<gamut_exchange_dimension>> dimensions;
    std::vector<gamut_exchange_answer> given;
    dimensions.reserve(answers.size());
    for (const Answer& a : answers) {
      dimensions.emplace_back();
      for (const Dimension& d : a.dimensions)
        dimensions.back().push_back({d.role, detail::text(d.name, "a dimension's name"), d.extent});
      gamut_exchange_answer c{};
      c.result = detail::text(a.result, "the result");
      c.units = detail::text(a.units, "the units");
      c.dimensions = dimensions.back().data();
      c.rank = detail::count(a.dimensions.size());
      c.entities = a.entities.empty() ? nullptr : a.entities.data();
      c.n_entities = detail::count(a.entities.size());
      std::visit([&](const auto& v) {
        using T = typename std::decay_t<decltype(v)>::value_type;
        c.dtype = detail::dtype<T>();
        c.n_values = detail::count(v.size());
        c.values = detail::address(v);
      }, a.values);
      given.push_back(c);
    }
    detail::Notice notice;
    gamut_error e{};
    detail::check(gamut_exchange_publish_prediction_with(r_, rows.data(), detail::count(rows.size()), given.data(),
                                                         detail::count(given.size()),
                                                         detail::text(path, "the path"), how.get(), &e), e);
    return notice.take(e);
  }

 private:
  const gamut_exchange_request_info& info() const {
    if (!info_) throw Error("", "the request was moved");
    return *info_;
  }
  gamut_exchange_request* r_ = nullptr;
  const gamut_exchange_request_info* info_ = nullptr;
};

// An open model contract.  Opening or copying it runs nothing.
class Contract {
 public:
  // Takes ownership of a contract gamut/exchange.h opened.
  explicit Contract(gamut_exchange_contract* owned) : c_(owned) {
    gamut_error e{};
    if (gamut_exchange_contract_view(c_, &spec_, &e) != 0) {
      gamut_exchange_contract_release(c_);
      throw Error(e);
    }
  }
  Contract(Contract&& other) noexcept
      : c_(std::exchange(other.c_, nullptr)), spec_(std::exchange(other.spec_, nullptr)) {}
  Contract& operator=(Contract&& other) noexcept {
    if (this != &other) {
      gamut_exchange_contract_release(c_);
      c_ = std::exchange(other.c_, nullptr);
      spec_ = std::exchange(other.spec_, nullptr);
    }
    return *this;
  }
  Contract(const Contract&) = delete;
  Contract& operator=(const Contract&) = delete;
  ~Contract() { gamut_exchange_contract_release(c_); }

  const gamut_exchange_contract* handle() const& { return c_; }
  const gamut_exchange_contract* handle() const&& = delete;
  // gamut_exchange_contract_view's view, valid while this contract lives.
  const gamut_exchange_contract_spec& view() const& { return spec(); }
  const gamut_exchange_contract_spec& view() const&& = delete;
  Identity identity() const { return {spec().file_id, spec().revision}; }
  std::optional<int64_t> parent_revision() const {
    return spec().has_parent ? std::optional<int64_t>(spec().parent_revision) : std::nullopt;
  }
  // The declarations, of no rows: quantities, supports, axes, labels and
  // constants, with the model's marking and notes.
  StudyView layout() const& { return StudyView(spec().layout); }
  StudyView layout() const&& = delete;
  // Each operation's binding in name order, numbers null.
  std::vector<Operation> operations() const {
    std::vector<Operation> out;
    for (int64_t k = 0; k < spec().n_operations; ++k) out.push_back(detail::operation(spec().operations[k]));
    return out;
  }
  // The named operation's data.
  NumbersView numbers(const std::string& operation) const& {
    for (int64_t k = 0; k < spec().n_operations; ++k)
      if (operation == spec().operations[k].name) return NumbersView(spec().operations[k].numbers);
    throw Error("", "the contract has no operation " + operation);
  }
  NumbersView numbers(const std::string&) const&& = delete;
  // The whole contract at a new path; returns the notice.
  std::string copy(const std::string& path, const Options& options = {}) const {
    const detail::Given given(options);
    detail::Notice notice;
    gamut_error e{};
    detail::check(gamut_exchange_create_contract_with(&spec(), detail::text(path, "the path"), given.get(), &e),
                  e);
    return notice.take(e);
  }
  // Checks a request to apply every operation to the rows of query named
  // in `rows`, in that order, for a result identified as result_id,
  // result_revision.  Nothing is computed.  A query that states another value
  // of a constant than the contract is refused, unless the option model_values
  // asks for the contract's.  Request::remarks says what else to look at, such
  // as inputs outside their bounds; it is also shown as the request is made,
  // and the option strict refuses it.
  Request prepare_request(const StudyView& query, const std::vector<int64_t>& rows, const std::string& result_id,
                          int64_t result_revision, const Options& options = {}) const {
    const detail::Given given(options);
    gamut_exchange_request* r = nullptr;
    gamut_error e{};
    detail::check(gamut_exchange_prepare_request_with(c_, query.handle(), rows.data(), detail::count(rows.size()),
                                                      detail::text(result_id, "the result_id"), result_revision,
                                                      given.get(), &r, &e), e);
    return Request(r);
  }

 private:
  const gamut_exchange_contract_spec& spec() const {
    if (!spec_) throw Error("", "the contract was moved");
    return *spec_;
  }
  gamut_exchange_contract* c_ = nullptr;
  const gamut_exchange_contract_spec* spec_ = nullptr;
};

inline Contract open_contract(const std::string& path, const Options& options = {}) {
  const detail::Given given(options);
  gamut_exchange_contract* c = nullptr;
  gamut_error e{};
  detail::check(gamut_exchange_open_contract_with(detail::text(path, "the path"), given.get(), &c, &e), e);
  return Contract(c);
}

// The reader a file declares (GAMUT_EXCHANGE_STUDY, _CONTRACT, ...), from
// its root declarations, as gamut_exchange_identify selects it; open it
// with that reader to check its contents.
inline int identify(const std::string& path) {
  int reader = 0;
  gamut_error e{};
  detail::check(gamut_exchange_identify(detail::text(path, "the path"), &reader, &e), e);
  return reader;
}

// Writes the study or model at `from` again to a new file at `to` as Gamut
// stores it, every value checked: a file that netCDF, xarray, h5py or
// h5repack saved, one of version 3.0 to compress, or one for a reader that
// has Gamut 3.0 (options.for_reader).  `complete` names arrays you know to be
// wholly written where the file does not show it; a refusal lists them.
// Returns the notice.
inline std::string repack(const std::string& from, const std::string& to,
                          const std::vector<std::string>& complete = {}, const Options& options = {}) {
  const detail::Given given(options);
  const std::vector<const char*> names = detail::texts(complete, "an array");
  detail::Notice notice;
  gamut_error e{};
  detail::check(gamut_exchange_repack(detail::text(from, "the path"), detail::text(to, "the new path"),
                                      names.data(), detail::count(names.size()), given.get(), &e), e);
  return notice.take(e);
}

// The version this process writes from now on where a call's options do not
// say: "3.1", or "3.0" for receivers that have Gamut 3.0.
inline void set_for_reader(const std::string& version) {
  gamut_error e{};
  detail::check(gamut_exchange_set_for_reader(detail::text(version, "the version"), &e), e);
}

// The format this header writes, "gamut/2"; gamut::format() gives gamut/1's.
inline std::string format() { return gamut_exchange_format(); }

}  // namespace exchange
}  // namespace gamut

#endif  // GAMUT_EXCHANGE_HPP
