// The gamut/2 coupled study (formats/gamut2/SPEC.md): its
// in-memory form, the one validation that decides it, and its HDF5 mapping.
// Internal; the C interface is include/gamut/exchange.h.
#ifndef GAMUT_EXCHANGE_STUDY_HPP
#define GAMUT_EXCHANGE_STUDY_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "array.hpp"
#include "types.hpp"

namespace gamut_core {
namespace internal {
class File;
}
namespace exchange {

// The format the exchange interface reads and writes, the value of the root attribute
// `format`, which a gamut/1 file holds as "gamut/1".
extern const char kExchangeFormat[];

// netCDF's default fill value for double (NC_FILL_DOUBLE), which netCDF
// tools read as missing; no stored number may equal it (SPEC.md 2.2).
const double kNetcdfFillDouble = 0x1.ep+122;
// The same for the other element types a quantity may have: float
// (NC_FILL_FLOAT, the same number, exact in binary32) and int64
// (NC_FILL_INT64). No stored value of that type may equal it.
const float kNetcdfFillFloat = 0x1.ep+122f;
const std::int64_t kNetcdfFillInt64 = -9223372036854775806LL;
// netCDF's default fill value for int (NC_FILL_INT), which no raw int32
// mesh label code may equal.
const std::int32_t kNetcdfFillInt32 = -2147483647;
// netCDF's default fill value for ubyte (NC_FILL_UBYTE), the type of reason
// codes and cell types.
const std::uint8_t kNetcdfFillUByte = 255;

static_assert(std::numeric_limits<double>::is_iec559 && sizeof(double) == 8,
              "float64 quantity values are IEEE binary64");
static_assert(std::numeric_limits<float>::is_iec559 && sizeof(float) == 4,
              "float32 quantity values are IEEE binary32");

// The versions of the format (SPEC.md 1.2). A file of 3.0 is unmarked; a file
// of a later one carries a marker that names it.
enum class Version { V3_0, V3_1 };
const Version kLatest = Version::V3_1;
// The version new files get, and new studies are held to, unless a call says
// otherwise: the latest, or what the program has set for all its files.
Version writing_version();
void set_writing_version(Version version);

// The largest count, offset or total of values of any version (SPEC.md 5.1).
const std::uint64_t kMaxCount = std::uint64_t(std::numeric_limits<std::int64_t>::max());

// The limits of SPEC.md sections 2 and 5. Those of section 5 bound an
// unmarked file alone (check_unmarked).
const std::size_t kMaxNameBytes = 128;
const std::size_t kMaxUnitsBytes = 255;
const std::size_t kMaxFileIdBytes = 255;
// An operation's type, in a contract and in a prediction's bindings.
const std::size_t kMaxOperatorBytes = 255;
// note and marking: the longest that HDF5 1.14 both writes and reopens as
// two root attributes beside the others.
const std::size_t kMaxTextBytes = 65496;
const std::size_t kMaxRows = std::size_t(1) << 24;
const std::size_t kMaxSites = std::size_t(1) << 24;
const std::size_t kMaxSupports = 64;
const std::size_t kMaxQuantities = 1024;
const std::size_t kMaxCorrespondences = 64;
const std::size_t kMaxValues = std::size_t(1) << 28;
const std::size_t kMaxTotalBytes = std::size_t(1) << 31;
// The entries the data of a contract's operations hold together, at any
// depth (DataBudget, operator_data.hpp).
const std::size_t kMaxDataEntries = std::size_t(1) << 16;
const std::size_t kMaxRootLinks = 4096;
const std::size_t kMaxAttributes = 16;
// Fixed axes (SPEC.md 2.5): how many a study holds, the positions of a
// coordinate axis, the labels of a label axis and their lengths, and the
// fixed axes of one quantity.
const std::size_t kMaxAxes = 64;
const std::size_t kMaxAxisLength = std::size_t(1) << 24;
const std::size_t kMaxLabels = 256;
const std::size_t kMaxLabelBytes = 64;
// An entry of a category table (SPEC.md 2.5.7), and a long name or the
// text of a marker (2.1.1, 1.2).
const std::size_t kMaxEntryBytes = 4096;
const std::size_t kMaxLongNameBytes = 1024;
// What an object is, in words (SPEC.md 2.1.2).
const std::size_t kMaxDescriptionBytes = 4096;
// The version ids of its ancestors that a revision names (SPEC.md 2.4.1).
const std::size_t kMaxAncestors = 1024;
// The studies a model says it was trained on.
const std::size_t kMaxTrainedOn = 1024;
const std::size_t kMaxQuantityAxes = 8;
// Categorical row labels a study holds; each has a dictionary of 1 to
// kMaxLabels entries, each as an axis label.
const std::size_t kMaxRowLabels = 64;
// Mesh labels a study holds on stored sites or cells.
const std::size_t kMaxMeshLabels = 64;
// The coordinates of each point of a support, its width: 1, 2 or 3. A
// support declares its own; a study may hold supports of several widths.
const std::size_t kMinDimensions = 1;
const std::size_t kMaxDimensions = 3;

// Joins the names of a list in one attribute. No legal name holds it, so
// the list of nonempty names a string encodes is unique.
const char kNameSeparator = '/';
// The longest joined lists: of labels, and of a quantity's axis names.
const std::size_t kMaxLabelsBytes = kMaxLabels * (kMaxLabelBytes + 1);
const std::size_t kMaxAxesBytes = kMaxQuantityAxes * (kMaxNameBytes + 1);

// Why a quantity's value is missing (SPEC.md 2.6), one code per value, from
// a closed set. 0 is present; every other code is missing, and its value is
// NaN. kUnspecified is missing for certain with no cause given: what a
// gamut/1 result NaN says (legacy SPEC.md 3.8). kNotApplicable says that the
// run has nothing there that could have a value. No code is inferred from a
// row label.
const std::uint8_t kPresent = 0;
const std::uint8_t kNotObserved = 1;
const std::uint8_t kFailed = 2;
const std::uint8_t kWithheld = 3;
const std::uint8_t kUnspecified = 4;
const std::uint8_t kNotApplicable = 5;   // from version 3.1 on
const std::uint8_t kMaxReason = kNotApplicable;
const std::uint8_t kMaxUnmarkedReason = kUnspecified;
// In words, such as "not observed".
const char* reason_name(std::uint8_t code);

// Independent of the file's marking and single free-text note. The
// key belongs to the producer. The stored type is part of the value.
using NoteValue = std::variant<std::string, std::int64_t, double>;
using KeyedNotes = std::map<std::string, NoteValue>;
// Texts about a file by their key: title, license, references and source.
using Texts = std::map<std::string, std::string>;
// Distribution is a caller decision. The inputs keep their markings.
struct MarkingChoice {
  std::optional<std::string> value, from;
  bool given() const { return value.has_value() || from.has_value(); }
  std::optional<std::string> resolve(const std::string& first, const std::optional<std::string>& a,
                                     const std::string& second, const std::optional<std::string>& b,
                                     const char* rule) const;
};
// What the caller says of a file that joins two studies.
struct Stated {
  Texts texts;
  KeyedNotes notes;
  MarkingChoice marking{};
  bool fill_missing_results = false;
};

// Only comparisons can stop a strict join. Keep explicit choices and
// reminders in the report. Check for contradictions before deciding.
class JoinRemarks {
 public:
  void source(std::string prefix) { source_ = std::move(prefix); }
  void compare(std::string text) {
    comparisons_.push_back(lines_.size());
    record(std::move(text));
  }
  void inform(std::string text) { record(std::move(text)); }
  std::vector<std::string> finish(bool strict) && {
    if (strict && !comparisons_.empty()) {
      const auto n = comparisons_.size();
      std::string why = "strict join stopped before writing. Check " + std::to_string(n) +
                        (n == 1 ? " comparison" : " comparisons") + " before joining without strict";
      for (const auto k : comparisons_) why += "\n  " + lines_[k];
      throw Error("R7", why, "strict");
    }
    return std::move(lines_);
  }

 private:
  void record(std::string text) { lines_.push_back(source_.empty() ? std::move(text) : source_ + text); }
  std::string source_;
  std::vector<std::size_t> comparisons_;
  std::vector<std::string> lines_;
};

const std::size_t kMaxKeyedNotes = 1024;
const std::size_t kMaxNoteBytes = std::size_t(1) << 22;
// The attributes of one object of a marked file, notes included, leave room
// for the layout's own (SPEC.md 5.1).
const std::size_t kMaxObjectAttributes = 65535;   // of a marked file
const std::size_t kMaxMarkedNotes = kMaxObjectAttributes - 64;
const std::size_t kNoteNumberBytes = 8;
const char kKeyedNotePrefix[] = "gamut_note_";

struct Metadata {
  std::optional<std::string> file_id;
  std::optional<std::int64_t> revision;
  std::optional<std::int64_t> parent_revision;
  std::optional<std::string> note;
  std::optional<std::string> marking;
  std::optional<std::string> title, license, references, source;
  KeyedNotes keyed_notes;
  // Of a marked file alone (SPEC.md 2.4.1): its own version id and when that
  // version was made, which the writer sets and an unchanged copy keeps; the
  // ids of the versions it grew from, the newest first, and how many rows each
  // had; the ids of the files whose rows or results went into it; that of the study
  // whose rows a results file holds results for; those of the studies
  // that a model was trained on; and those of the files a study was made from.
  std::optional<std::string> version_id;
  std::optional<std::string> created;
  std::vector<std::string> ancestors;
  std::vector<std::int64_t> ancestor_rows;
  std::vector<std::string> added;
  std::optional<std::string> computed_from;
  std::vector<std::string> trained_on;
  std::vector<std::string> derived_from;
  // The library that wrote the file (SPEC.md 2.4.1), of a marked file.
  std::optional<std::string> writer;

  bool has_description() const { return title || license || references || source; }
};

// The same notes: the same keys, each with a value of the same kind, text
// byte for byte, numbers bit for bit (0 and -0 differ).
bool same_keyed_notes(const KeyedNotes& a, const KeyedNotes& b);
AttrValue note_attribute(const NoteValue& value);
// Check the running total as a caller's notes are copied.
void count_note_bytes(std::size_t& bytes, const std::string& key, const NoteValue& value);
// The path a note's refusal carries.
std::string keyed_note_path(const std::string& key);

// What an object tells people beside its name, each empty without one: a name
// to show, a description, and its place among the objects of its collection.
struct Shown {
  std::string name;
  std::string description;
  std::optional<std::int64_t> place = std::nullopt;
};
inline bool operator==(const Shown& a, const Shown& b) {
  return a.name == b.name && a.description == b.description && a.place == b.place;
}

// What varies by row: nothing (Fixed); the positions of one stable set of
// sites, chosen from a catalog (Moving) or given by node fields
// (PositionFields); or the set of sites itself (Changing).
enum class SupportKind { Fixed, Changing, Moving, PositionFields };

// The cells of a fixed or moving support, in the producer's order. Cell k has the ID
// ids[k], nonnegative and unique among the support's cells, in a namespace
// of its own apart from site IDs; the VTK type types[k]; and the ordered
// site IDs node_ids[offsets[k]] to node_ids[offsets[k + 1] - 1], each a
// site of the support. `offsets` has one entry more than the cells, 0
// first and node_ids.size() last, and each cell holds exactly the number
// of sites its type has (three or more for a polygon). The order of a
// cell's sites is kept as given: it carries orientation. Connectivity is
// by site ID, never by site position. A collection holds at least one cell;
// a support without cells has none at all. Nothing is inferred from the
// cells: no edges, faces, regions or geometric quality.
//
// On a changing support the same four vectors hold every instance's cells,
// concatenated in catalog order, and `offsets` still spans all of them.
// Instance k owns the cells [instance_offsets[k], instance_offsets[k + 1]):
// M + 1 entries, 0 first, nondecreasing, the cell count last, so an
// instance may hold none, and an empty catalog has {0}. A cell ID is unique
// within its instance and each reference is a site ID of that instance
// alone. `row_offsets` has rows + 1 entries, 0 then the cumulative cell
// counts of the selected instances: the one row segmentation of every cell
// quantity on the support, derived by set_changing_cells. A changing point
// set has no collection. Both vectors are empty on a fixed or moving support.
struct Cells {
  Array<std::int64_t> ids;
  Array<std::uint8_t> types;
  Array<std::int64_t> offsets;
  Array<std::int64_t> node_ids;
  Array<std::int64_t> instance_offsets = {};
  Array<std::int64_t> row_offsets = {};
};

// Sites with int64 IDs and float64 points of `dimensions` coordinates
// each, 1 to 3: site i has site_ids[i] and the point
// points[d i] to points[d i + d - 1], d = dimensions, all in `units`. The
// width belongs to the support, declared even when it holds no site, and is
// never inferred from a count: points holds d values per site exactly. A
// changing support has one width for every instance of its catalog.
//
// A fixed support is one point set, the same for every row; its IDs are
// unique and the four vectors below are empty.
//
// A changing support is a catalog of point sets, its instances, and a
// choice of one per row. Instance k has the ID instance_ids[k], unique and
// nonnegative, and the sites [geometry[k], geometry[k + 1]) of site_ids and
// points in catalog order, their IDs unique within the instance and free to
// recur in another. An instance without sites says why in `reasons`, which
// holds one code per instance, 0 for each that has sites, and is empty where
// all have. `geometry` has instances + 1 entries, 0 first, the site count
// last, and only an instance without sites repeats one. Row r selects
// the instance at the zero-based position selectors[r]; an instance may be
// selected by many rows or by none. `row_offsets` has rows + 1 entries, 0
// then the cumulative site counts of the selected instances: the one row
// segmentation of every node quantity on the support. Sites and cells of
// two instances, like those of two supports, are never related by ID,
// position or count, even when both are equal. Its optional cells and mesh
// labels follow the catalog (Cells, MeshLabel); it has no correspondence.
//
// A moving support has one stable set of sites, site_ids as on a fixed
// support (at least one), and a catalog of their absolute positions:
// instance k has the ID instance_ids[k], unique and nonnegative, and puts
// site i at points[(k S + i) d] to points[(k S + i) d + d - 1], S sites, so
// points is [instances, sites, dimensions] in C order. Row r takes the
// instance at the catalog position selectors[r]. geometry and row_offsets
// are empty. Only positions vary: values are [row, site, ...] as on a fixed
// support, and cells, mesh labels and correspondences name its site IDs as
// on one. Equal positions never make two sites or two instances one.
//
// For a moving or changing catalog alike: without `group` the catalog is
// the producer's, any IDs, unused instances allowed, empty only without
// rows. With `group`, a row label of the role "group", each instance ID is
// a code of that label and each row takes the instance whose ID is its own
// code; a code no row has needs no instance. A row ID, a dictionary code, a
// catalog position and an instance ID stay four different things; only a
// group equates the last with the second, and nothing is inferred from
// names.
struct Support {
  std::string name;
  std::string units;
  Array<std::int64_t> site_ids;
  Array<double> points;
  SupportKind kind = SupportKind::Fixed;
  Array<std::int64_t> instance_ids;  // changing or moving
  Array<std::int64_t> geometry;      // changing only
  Array<std::int64_t> selectors;     // changing or moving
  Array<std::int64_t> row_offsets;   // changing only
  // Coordinates per point. Existing initializers use the default of two.
  std::size_t dimensions = 2;
  // The optional cells, on a changing support segmented by instance.
  std::optional<Cells> cells = std::nullopt;
  // The sites and cells that the rows select on a changing support, as the
  // dimensions of a file give them, while its row offsets are not yet read.
  // The offsets are checked against them.
  std::optional<std::uint64_t> declared_samples = std::nullopt;
  std::optional<std::uint64_t> declared_cell_samples = std::nullopt;
  // The group label a moving or changing support's instance IDs code.
  std::optional<std::string> group = std::nullopt;
  // Here and below: the name shown to people (SPEC.md 2.1.1), or empty.
  Shown shown = {};
  // Of a position-field support (SPEC.md 2.9.2): the vector whose components
  // are the sites' positions, and whether `points` holds a reference shape.
  std::string position_vector = {};
  bool reference = false;
  Array<std::uint8_t> reasons = {};   // changing only: why an instance has no sites
  // The frame that its points are in and the names of its coordinates in that
  // frame, one for each in stored order (SPEC.md 2.11): both or neither.
  std::string frame = {};
  std::vector<std::string> directions = {};

  bool position_fields() const { return kind == SupportKind::PositionFields; }
  // Its rows select instances of a catalog.
  bool selecting() const { return changing() || moving(); }
  // A shape supplied for this row, even when it carries no field.
  bool has_row_shape(std::size_t r) const {
    return moving() || (changing() && row_offsets[r + 1] != row_offsets[r]);
  }
  // `points` holds one position per site, the same for every row.
  bool one_shape() const { return fixed() || (position_fields() && reference); }
  bool changing() const { return kind == SupportKind::Changing; }
  bool moving() const { return kind == SupportKind::Moving; }
  bool fixed() const { return kind == SupportKind::Fixed; }
};

// "fixed", "changing", "moving" or "position-field", for messages.
const char* support_kind_name(const Support& s);

// The word that stands in a frame for an origin or an axis that is the
// parent's. No object can have this name.
const char kSameAsParent[] = "gamut_same";

// A named coordinate frame (SPEC.md 2.11): an origin and three perpendicular
// axes, right-handed. It has no values. Each part is empty where it is not
// stated. `parent` is the frame that the rest is given in. `origin` and
// `axes`, the directions of its x, y and z, are each kSameAsParent or the name
// of a vector of constants or of row quantities whose own frame is the parent.
// `cylindrical_axis` is the one, "x", "y" or "z", that r and theta are about.
struct Frame {
  std::string name;
  std::string parent = {};
  std::string origin = {};
  std::array<std::string, 3> axes = {};
  std::string cylindrical_axis = {};
  Shown shown = {};
};

enum class AxisKind { Coordinates, Labels, Index };

// An index axis has only a length. Other fixed axes have a numeric coordinate
// space (finite, unique float64 coordinates with units) or a labeled
// component space (unique names, no units). Position k is coordinates[k]
// or labels[k], in the producer's order, which is kept.
struct Axis {
  std::string name;
  AxisKind kind = AxisKind::Coordinates;
  std::string units;                  // coordinates only
  Array<double> coordinates;          // coordinates only
  std::vector<std::string> labels;    // labels only

  std::size_t length = 0;             // index only
  Shown shown = {};

  std::size_t size() const {
    if (kind == AxisKind::Index) return length;
    return kind == AxisKind::Coordinates ? coordinates.size() : labels.size();
  }
};

// A row quantity is a "scalar" on the wire, or an "array" if it has
// fixed axes. A "node" or "cell" result uses the site's or cell's order
// within each row. A "constant" belongs to the whole study. It is one
// HDF5 scalar (rank 0) with no support, fixed axes, reasons, input
// declaration, relation or component.
enum class Association { Row, Node, Cell, Constant };

// The element type of the values of type T, one of those a quantity may
// hold: double (float64), float (float32) or std::int64_t (int64).
template <class T>
constexpr DType value_dtype() {
  static_assert(std::is_same<T, double>::value || std::is_same<T, float>::value ||
                    std::is_same<T, std::int64_t>::value,
                "a quantity holds float64, float32 or int64 values");
  return std::is_same<T, double>::value  ? DType::Float64
         : std::is_same<T, float>::value ? DType::Float32
                                         : DType::Int64;
}

// A quantity's values in C order, of exactly one element type: float64 (the
// default, and the only type before typed quantities), float32 or int64.
// The type is that of the array held, the one record of it: nothing is converted
// between types, and no other copy is kept. Code that handles float64 only
// takes the float64 array (as<double>, float64_values) and refuses the
// others; code that handles every type visits the one held.
class QuantityValues {
 public:
  using Float64 = Array<double>;
  using Float32 = Array<float>;
  using Int64 = Array<std::int64_t>;

  // No values, float64.
  QuantityValues() = default;
  // The values given, of their own type.
  QuantityValues(Float64 v) noexcept : data_(std::move(v)) {}
  QuantityValues(Float32 v) noexcept : data_(std::move(v)) {}
  QuantityValues(Int64 v) noexcept : data_(std::move(v)) {}
  // The same from plain vectors.
  QuantityValues(std::vector<double> v) noexcept : data_(Float64(std::move(v))) {}
  QuantityValues(std::vector<float> v) noexcept : data_(Float32(std::move(v))) {}
  QuantityValues(std::vector<std::int64_t> v) noexcept : data_(Int64(std::move(v))) {}
  // No values, of `dtype`: Float64, Float32 or Int64. Any other is refused,
  // with no rule.
  static QuantityValues none(DType dtype);

  DType dtype() const;
  std::size_t size() const;
  bool empty() const { return size() == 0; }

  // The values as an array of T, or null when they are of another type.
  template <class T>
  const Array<T>* as() const {
    return std::get_if<Array<T>>(&data_);
  }
  template <class T>
  Array<T>* as() {
    return std::get_if<Array<T>>(&data_);
  }

  // f(v), v the array held, of its own type.
  template <class F>
  decltype(auto) visit(F&& f) const {
    return std::visit(std::forward<F>(f), data_);
  }
  template <class F>
  decltype(auto) visit(F&& f) {
    return std::visit(std::forward<F>(f), data_);
  }

 private:
  std::variant<Float64, Float32, Int64> data_;
};

// Typed data must survive publication and restoration bit for bit,
// including signed zeros and the payloads of missing values.
bool same_bits(const QuantityValues& a, const QuantityValues& b);

// What a result declares it describes (gamut/1 section 6): the result `of`
// names, by its uncertainty or by its partial derivative. An uncertainty
// gives `statistic`, kStdStatistic or kQuantileStatistic, the latter with
// `q`, 0 < q < 1, and either may give a one-line `method`. A derivative
// gives `with_respect_to`, the scalar input it is taken with respect to; its
// units are the producer's and are not checked. An empty string or absent q
// declares nothing, and a quantity whose relation is empty makes no claim:
// the format never infers one from names. check_relation decides it.
struct Relation {
  std::string of;
  std::string statistic;
  std::string method;
  std::string with_respect_to;
  std::optional<double> q;

  bool empty() const {
    return of.empty() && statistic.empty() && method.empty() && with_respect_to.empty() && !q;
  }
};

// The same relation: every string equal and q absent on both sides, or
// present on both, equal and of the same sign.
bool operator==(const Relation& a, const Relation& b);
inline bool operator!=(const Relation& a, const Relation& b) { return !(a == b); }

// The statistics an uncertainty names, and the longest method.
const char kStdStatistic[] = "std";
const char kQuantileStatistic[] = "quantile";
const std::size_t kMaxMethodBytes = 1024;
const std::size_t kMaxUnmarkedMethodBytes = 255;

// A vector groups fields by name (gamut/1 section 4.4). Its name
// does not refer to a study object. Each field keeps its own values,
// reasons and relationships. Absence requires every string empty.
//
// With a `frame`, `axis` is a direction of that frame, "x", "y", "z", "r" or
// "theta", or one of them after a minus sign, `vector` can be empty, and the
// quantity can be of any association. Without one, `axis` is the name of a
// coordinate of the field's support.
struct Component {
  std::string vector;
  std::string axis;
  std::string frame = {};

  bool empty() const { return vector.empty() && axis.empty() && frame.empty(); }
};

// The same component: every string equal.
inline bool operator==(const Component& a, const Component& b) {
  return a.vector == b.vector && a.axis == b.axis && a.frame == b.frame;
}
inline bool operator!=(const Component& a, const Component& b) { return !(a == b); }

// The axes a component names, by position among a point's coordinates.
const char* const kComponentAxes[kMaxDimensions] = {"x", "y", "z"};

// What a quantity was made with (SPEC.md 2.5.8): the producer's word, such as
// "area", and the name of the constant, row quantity or vector. Both readers
// supply distinct words in order. Moving a Quantity must never allocate,
// even on platforms where moving a map allocates its end node.
using ReferenceValues = std::vector<std::pair<std::string, std::string>>;

// Its axes, in order: row; for a node quantity, the sites of `support`; for
// a cell quantity, the cells of `support`, a support with cells; then
// the fixed axes `axes` names, each a different axis of the study.
// A constant has none of them: one value, rank 0.
// The values in C order, the last axis fastest. With no fixed axes, a row
// quantity holds one value per row, a node one per row and site and a cell
// one per row and cell.
// On a changing support the sites are those its row selects: rows, then
// each row's sites, then the fixed axes, stored packed as
// [sampled sites, A1, ..., Ak], row r's sites at the support's
// [row_offsets[r], row_offsets[r + 1]). A cell quantity there is packed
// the same way by the cells' own row offsets, [sampled cells, A1, ...].
//
// `reasons` is the one authority on which values are missing: empty when
// every value is present, the only form an all-present quantity has;
// otherwise one code per value, in the same order, at least one of them
// missing. A missing value is NaN and a present one finite; neither is ever
// inferred from the other. An int64 quantity misses no value, so it has no
// reasons: no integer stands for a missing one.
//
// `role`, `lower` and `upper` are its input declaration: an empty role
// declares nothing; otherwise the quantity is an explanatory input of the
// role kDesignRole, kConditionRole or kTimeRole, a complete scalar or array
// quantity (a time a scalar), optionally with finite limits lower <= upper,
// both or neither. The limits describe the input; no value is checked
// against them. check_declaration decides it.
//
// `run_group`, only on a time input, names the group label (RowLabel) whose
// categories say which rows belong to one run of that time; absent, it
// claims nothing. check_declaration decides where it may stand and
// check_links what it names.
//
// `relation`, only on a result (a row, node or cell quantity declaring no
// role), says which other result it describes; check_relation decides it
// against the study.
//
// `component` says which vector it is a component of and along which
// direction, only on a node or cell field unless it names a frame;
// check_components decides it against the study. `reference_values`, on any
// quantity, are decided by check_frames.
//
// Optional BitRound declaration on a floating result (gamut/1 section 11.3).
// Its presence never changes the values.
// check_declaration decides where it may stand and its count.
struct Quantity {
  std::string name;
  std::string units;
  Association association = Association::Row;
  std::string support;
  std::vector<std::string> axes;
  QuantityValues values;
  Array<std::uint8_t> reasons;
  std::string role;               // of an input
  bool result = false;            // its producer says that it is a result
  std::optional<double> lower;
  std::optional<double> upper;
  std::optional<std::string> run_group;
  Relation relation;
  Component component;
  std::optional<std::int64_t> round_bits;
  Shown shown = {};
  ReferenceValues reference_values = {};
};

// The roles an input declaration names.
const char kDesignRole[] = "design";
const char kConditionRole[] = "condition";
const char kTimeRole[] = "time";

// A categorical label of the rows: an ordered dictionary of categories and
// one zero-based code per row, codes[r] naming categories[codes[r]] for row
// r. Every row has a code; none is missing. The dictionary holds 1 to
// kMaxLabels unique entries, each 1 to kMaxLabelBytes bytes and a legal name
// as an axis label is, kept in the producer's order. `role` is one of the
// roles below; a study holds at most one status label. `dtype` is the
// stored width, Int32 (the default) or Int64; the codes are held as int64
// whatever it is, each a position in the dictionary, so either width holds
// them exactly. The bytes counted for a label are those held, 8 per code.
// Its name shares the namespace of supports, axes, quantities and
// correspondences. The library assigns, interprets or checks no category's
// meaning.
struct RowLabel {
  std::string name;
  std::string role;
  std::vector<std::string> categories;
  DType dtype = DType::Int32;
  Array<std::int64_t> codes;
  Shown shown = {};
};

// The roles a row label declares.
const char kGroupRole[] = "group";
const char kCategoricalRole[] = "categorical";
const char kSplitRole[] = "split";
// A category that was found, not set (3.1).
const char kResultRole[] = "result";
// Whether a label of `role` is a category: one of which nobody said more, one
// that was set (kDesignRole, kConditionRole) or one that was found.
inline bool names_category(const std::string& role) {
  return role == kCategoricalRole || role == kDesignRole || role == kConditionRole ||
         role == kResultRole;
}
// Whether two labels can be the same category: neither says what the other
// denies.
inline bool agreeing_roles(const std::string& a, const std::string& b) {
  return a == b || ((a == kCategoricalRole || b == kCategoricalRole) && names_category(a) &&
                    names_category(b));
}
const char kStatusRole[] = "status";

// A static label of the sites or cells of one support: one code per site
// (Association::Node), in the support's site order, or per cell
// (Association::Cell), in its cell order, the same for every row and held
// once, however many rows the study has, none included. On a changing
// support the order is the catalog's: one code per stored site or cell of
// every instance, used or not, never one per row. It is not part of
// the support's identity. With a dictionary, `categories` is ordered as a
// row label's (1 to kMaxLabels unique entries, kept in the producer's order
// with unused ones) and each code is a zero-based position in it. Without
// one, each code is a raw signed ID: negative, repeated, sparse and above
// 2^53 are all allowed, only not netCDF's default fill value of `dtype`,
// and always representable in it. `dtype` is the stored width, Int32 (the
// default) or Int64; codes are held as int64, 8 bytes each. Its name shares
// the namespace of supports, axes, quantities, correspondences and row
// labels. It has no role, units, missing value or group link.
struct MeshLabel {
  std::string name;
  Association association = Association::Node;
  std::string support;
  std::vector<std::string> categories;
  DType dtype = DType::Int32;
  Array<std::int64_t> codes;
  Shown shown = {};
};

// The float64 values of `q`. A quantity of another type is refused, with no
// rule: `call`, as messages name it, reads float64 values only and converts
// none.
const Array<double>& float64_values(const Quantity& q, const std::string& call);

// Pair k claims that site from_sites[k] of support `from` is site
// to_sites[k] of support `to`.
struct Correspondence {
  std::string name;
  std::string from;
  std::string to;
  Array<std::int64_t> from_sites;
  Array<std::int64_t> to_sites;
  Shown shown = {};
};

// What one operation of a model computes, as a contract (SPEC.md 7.4) and a
// prediction made from it bind it. `type` is the application's identity
// for it, compared exactly and never resolved. `inputs` names input
// quantities, fields and categorical row labels in the order the operation
// takes them. `outputs` maps each result quantity or field it gives to the
// operation's own key for it; two results may share a key. A field's
// direction is its binding alone. Names only: an operation's description
// and numbers belong to the contract alone.
struct Binding {
  std::string type;
  std::vector<std::string> inputs;
  std::map<std::string, std::string> outputs;
};

// The same type, inputs in the same order and outputs.
bool operator==(const Binding& a, const Binding& b);
inline bool operator!=(const Binding& a, const Binding& b) { return !(a == b); }

// Bindings by an operation's local name, in a namespace of its own.
using Bindings = std::map<std::string, Binding>;

// Operations bound, and the inputs and the results of one operation each.
const std::size_t kMaxOperations = 64;
const std::size_t kMaxPorts = 256;

// What a predicted study declares about its making (SPEC.md section 8):
// the file_id and revision of the model and of the query it names, and the
// bindings of the model's operations by their local names, one or more.
// Claims a reader records, never verifies.
struct Attribution {
  std::string model_id;
  std::int64_t model_revision = 0;
  std::string query_id;
  std::int64_t query_revision = 0;
  Bindings operations;
  // Of a source that has one (SPEC.md 8.3).
  std::optional<std::string> model_version_id = std::nullopt;
  std::optional<std::string> query_version_id = std::nullopt;
};

bool operator==(const Attribution& a, const Attribution& b);

class StoredStudy;   // stored.hpp
class Spool;         // spool.hpp

struct Study {
  // The rules the study is held to. One of 3.0 is refused what an unmarked
  // file cannot hold as it is built, not only when it is written.
  Version version = writing_version();
  Metadata metadata;
  Array<std::int64_t> rows;
  std::vector<Support> supports;
  std::vector<Axis> axes;
  std::vector<Quantity> quantities;
  std::vector<Correspondence> correspondences;
  std::vector<RowLabel> labels;
  std::vector<MeshLabel> mesh_labels;
  std::vector<Frame> frames;
  // The group label naming which rows a model is to generalise across, or
  // absent: a claim only, never used to select rows. check_links decides it.
  std::optional<std::string> generalisation_group;
  // Present only in a prediction; it fixes the study's content.
  std::optional<Attribution> attribution;
  // Where the arrays are when they are read from an open file, each checked
  // as it is read; null for a study in memory. A study with other arrays has
  // none.
  std::shared_ptr<StoredStudy> stored = nullptr;
  // Its values have been decided, so validate looks at its declarations
  // alone: of a study composed from decided ones.
  bool decided = false;
  // Its collections are in the order in which the producer added to them, and
  // a file states that. Of a study read from a file, only the places it stated
  // are known.
  bool ordered = true;
  // The new file that the study is built into, when it is; its large
  // quantities are there and not in memory.
  std::shared_ptr<Spool> spool = nullptr;

  const Support* find_support(const std::string& name) const;
  const Axis* find_axis(const std::string& name) const;
  const Quantity* find_quantity(const std::string& name) const;
  const Correspondence* find_correspondence(const std::string& name) const;
  const RowLabel* find_label(const std::string& name) const;
  const MeshLabel* find_mesh_label(const std::string& name) const;
  const Frame* find_frame(const std::string& name) const;
};

// A category of a label, or an entry of a label axis: 1 to kMaxEntryBytes bytes of
// UTF-8 without control characters (X3).
void check_category(const std::string& text, const std::string& path);

// The paths refusals carry: "support/<name>" and so on.
std::string support_path(const std::string& name);
std::string axis_path(const std::string& name);
std::string quantity_path(const std::string& name);
std::string quantity_description(const Quantity& q);
std::string correspondence_path(const std::string& name);
std::string label_path(const std::string& name);
std::string mesh_label_path(const std::string& name);
std::string frame_path(const std::string& name);
// The path of the study's generalisation group.
extern const char kGeneralisationGroupPath[];

// A list of names as one string, joined by kNameSeparator, and back. An
// empty list is the empty string; split_names keeps empty names, which
// validation refuses.
std::string join_names(const std::vector<std::string>& names);
std::vector<std::string> split_names(const std::string& joined);

// A product of extents as SPEC.md section 5 bounds it: the product of the
// nonzero extents, given as kMaxCount + 1 once it is above kMaxCount, so
// it never overflows whatever their number and order; and the values they
// hold, that product, or 0 when any extent is 0.
class ExtentProduct {
 public:
  void multiply(std::uint64_t extent);
  std::uint64_t nonzero() const { return nonzero_; }
  bool fits(Version version) const {
    return nonzero_ <= (version == Version::V3_0 ? std::uint64_t(kMaxValues) : kMaxCount);
  }
  std::uint64_t values() const { return zero_ ? 0 : nonzero_; }

 private:
  std::uint64_t nonzero_ = 1;
  bool zero_ = false;
};

// Cells: the cells of a fixed or moving support, in its cell order, the second
// dimension of a cell quantity. Samples: the sites of a changing support
// that the rows select, each row's in row order, the packed first dimension
// of a node quantity on it. CellSamples: the same for its cells, the packed
// first dimension of a cell quantity on it; never interchangeable with
// Samples, whatever the extents.
enum class DimensionRole { Row, Sites, Cells, Axis, Samples, CellSamples };

// One dimension of a quantity: what it is, its name ("row", the support's
// or the axis's) and its extent. Sites, Cells, Samples and CellSamples all
// carry the support's name; the role, never the name or extent, tells them
// apart.
struct Dimension {
  DimensionRole role;
  std::string name;
  std::uint64_t extent;
};

// A quantity's dimensions in order, resolved against its study: row, the
// sites of its support for a node quantity or its cells for a cell
// quantity, then its fixed axes; and their
// product. Exact when size.fits(). On a changing support the rows and
// sites are one Samples dimension, so the shape is [samples, A1, ...], and
// rows and cells one CellSamples dimension. A
// constant has no dimension, whatever the rows, and holds the empty
// product, one value: code reading dims[0] decides first that there is one.
struct QuantityShape {
  std::vector<Dimension> dims;
  ExtentProduct size;

  // The product of the extents of dims[from] onward: what one position of
  // the dimensions before `from` holds.
  ExtentProduct trailing(std::size_t from) const;
};

// The counts of a changing support, from which its bytes and its
// quantities' shapes are decided before any of its vectors is copied:
// catalog instances and flattened sites, rows, and sampled sites (the last
// row offset); and the coordinates per point, the support's width, which
// prices each stored site. Last, so that four counts alone mean width two.
// Then its cells, when has_cells: stored cells and their site references
// across the catalog, and sampled cells (the last cell row offset); all 0
// without. A changing support's mesh labels hold one code per stored site
// or cell, so these counts also price them.
struct ChangingCounts {
  std::uint64_t instances = 0;
  std::uint64_t sites = 0;
  std::uint64_t rows = 0;
  std::uint64_t samples = 0;
  std::size_t dimensions = 2;
  bool has_cells = false;
  std::uint64_t cells = 0;
  std::uint64_t cell_refs = 0;
  std::uint64_t cell_samples = 0;
  bool reasons = false;   // some instances have no sites
};

// Prospective counts of changing or moving supports by name, in place of
// what the study's own supports hold: what a builder or a revision would
// make. A moving support's entry gives instances = the prospective catalog
// size, sites = its own site count, rows = the prospective rows, samples =
// 0 and its width, and no cell counts: its values are [row, site, ...],
// never packed, and its cells are the same in every row.
using ChangingPlan = std::map<std::string, ChangingCounts>;

// The counts of a moving support, decided before any of its vectors is
// copied: catalog instances, stable sites, rows (one selector each), the
// position values supplied and the width. Last, as in ChangingCounts.
struct MovingCounts {
  std::uint64_t instances = 0;
  std::uint64_t sites = 0;
  std::uint64_t rows = 0;
  std::uint64_t values = 0;
  std::size_t dimensions = 2;
};

// The counts `s`, a moving support, holds (no rule for another kind).
MovingCounts moving_counts(const Support& s);
// Counts any valid moving support can have, from the counts alone: at most
// kMaxSites instances and sites and kMaxRows rows (X11); a width of 1 to 3
// (X5); the nonzero extents of [instances, sites, dimensions] multiplying
// to at most kMaxValues (X11); at least one site and an empty catalog only
// without rows (X13); exactly instances x sites x dimensions values (X5).
void check_moving_counts(const MovingCounts& c, const std::string& path);

// The counts `s`, a changing support, holds, with its width and cells. Its
// last row offset, and with cells its last cell row offset, is read only
// when present and nonnegative (X13 otherwise).
ChangingCounts changing_counts(const Support& s);
// Counts any valid changing support can have, decided from the counts
// alone: at most kMaxSites sites and so instances, at least one site per
// instance unless reasons say why some have none, at most kMaxRows rows and kMaxValues sampled sites (X11); a
// width of 1 to 3 (X5); an empty catalog only without rows, no sampled site
// without rows, and per row from one sampled site to the most one instance
// can hold (X13). With cells: at most kMaxSites cells, kMaxValues site
// references and kMaxValues sampled cells, each bounded on its own (X11);
// a reference per cell (X14); no cell in an empty catalog and per row at
// most every cell (X13). Without cells, no cell count (X14).
void check_changing_counts(const ChangingCounts& c, const std::string& path);

// The lengths of a changing support's vectors as a builder's caller or a
// file states them, before any is read: instance IDs, geometry offsets,
// sites (an ID and a point of `dimensions` coordinates each) and
// selectors, one per row. The sampled sites follow from the vectors, so
// they are decided once these are read (check_support_rows); nothing here
// stands in for them. `dimensions` is last, so that four lengths alone mean
// width two.
struct CatalogCounts {
  std::uint64_t instances = 0;
  std::uint64_t geometry = 0;
  std::uint64_t sites = 0;
  std::uint64_t selectors = 0;
  std::size_t dimensions = 2;
  bool reasons = false;   // some instances have no sites
};

// Lengths any valid changing support can have, decided from the lengths
// alone: at most kMaxSites sites and so instances, at most kMaxRows
// selectors (X11); a width of 1 to 3 (X5); one geometry offset more than
// instances, at least one site per instance, an empty catalog only without
// selectors (X13).
void check_catalog_counts(const CatalogCounts& c, const std::string& path);

// The lengths of a changing support's cells as a builder's caller or a
// file states them, before any vector is read: cell IDs, types, offsets,
// site references and instance offsets. The sampled cells follow from the
// instance offsets and selectors, so they are decided once those are read.
struct ChangingCellCounts {
  std::uint64_t cells = 0;
  std::uint64_t types = 0;
  std::uint64_t offsets = 0;
  std::uint64_t refs = 0;
  std::uint64_t instance_offsets = 0;
};

// Lengths any valid cells of the changing support `s`, its catalog valid,
// can have, decided from the lengths alone: at most kMaxSites cells and
// kMaxValues references (X11); one type per cell, one offset more than the
// cells and a reference per cell (X14); one instance offset more than its
// instances and no cell in an empty catalog (X13). No cell at all is
// allowed. Throws, with no rule, for another kind of support.
void check_changing_cell_counts(const Support& s, const ChangingCellCounts& c,
                                const std::string& path);

// The shape of `q` in `study`, with `rows` rows, a count that may be
// prospective. Throws X3 for a support or axis the study does not hold, and
// X14 for a cell quantity on a support without cells; nothing else is
// checked. On a changing support the sampled sites and cells are
// decided by the support's own selectors, so `rows` is the number it
// selects for, or the call is refused with no rule: a prospective count
// needs the support's prospective counts (`plan`).
QuantityShape shape_of(const Study& study, const Quantity& q, std::uint64_t rows);
QuantityShape shape_of(const Study& study, const Quantity& q, std::uint64_t rows,
                       const ChangingPlan& plan);
// With the study's own rows.
QuantityShape shape_of(const Study& study, const Quantity& q);

// Whether `q` is a node or cell quantity on a changing support of `study`,
// so its values are packed by row segments.
bool on_changing_support(const Study& study, const Quantity& q);
// Refuses, with no rule, a description that holds for fixed supports only
// (`what`, as messages call it) of a changing or moving support: its sites
// are not one set at one position each. For a quantity only a changing
// support is refused, since its values are not [rows, sites, ...]; a
// moving support's are, so its dense and cell readers apply.
void check_fixed(const Support& s, const std::string& what);
void check_fixed(const Study& study, const Quantity& q, const std::string& what);
// The field must belong to the requested changing support, even if
// another support has the same sample count, and be of the association
// `expected` the reader segments, Node or Cell, even if both counts agree.
// Throws with no rule otherwise.
void check_changing(const Study& study, const Quantity& q, const std::string& support,
                    Association expected = Association::Node);

// --- changing supports ---------------------------------------------------
// The sites [first, first + count) of a catalog, or the sampled sites of a
// row.
struct Segment {
  std::size_t first = 0;
  std::size_t count = 0;
};

// The catalog sites of instance `k` of the changing support `s`, valid.
Segment instance_sites(const Support& s, std::size_t k);
// The catalog cells of instance `k` of the changing support `s` with
// cells, valid; possibly none.
Segment instance_cells(const Support& s, std::size_t k);

// The row offsets of `selectors`, positions in the catalog `geometry`
// (valid, as check_support decides): 0, then each row's instance's site
// count added. Refused before allocating: more than kMaxRows rows or
// kMaxValues sampled sites (X11), a selector outside the catalog (X13).
std::vector<std::int64_t> derive_row_offsets(const std::vector<std::int64_t>& geometry,
                                             const std::vector<std::int64_t>& selectors,
                                             const std::string& path);
// The same for cells, from their valid instance offsets: 0, then each row's
// instance's cell count added, which may be 0; kMaxValues sampled cells.
std::vector<std::int64_t> derive_cell_row_offsets(
    const std::vector<std::int64_t>& instance_offsets,
    const std::vector<std::int64_t>& selectors, const std::string& path);

// A changing support of the catalog `instance_ids`, `geometry`, `site_ids`
// and `points` of `dimensions` coordinates per site, rows selecting from it
// by `selectors`, its row offsets derived; decided whole as check_support
// and check_support_rows decide. `group`, when given, is a legal name (X3);
// what it names is check_links' (add_changing_support). No cells: they are
// set_changing_cells'.
Support changing_support(std::string name, std::string units,
                         std::vector<std::int64_t> instance_ids,
                         std::vector<std::int64_t> geometry, std::vector<std::int64_t> site_ids,
                         std::vector<double> points, std::vector<std::int64_t> selectors,
                         std::size_t dimensions = 2,
                         std::optional<std::string> group = std::nullopt);

// The rows `row_ids`, in the caller's order and each once, of the changing
// support `support`: their positions, the catalog position and ID of each
// one's instance, and the offsets of their sites, or with Association::Cell
// their cells, in a block of any of the support's node or cell quantities
// over the same rows (rows + 1 entries, 0 first). Its sites are
// instance_sites(s, instances[k]) and its cells instance_cells(s,
// instances[k]). Throws, with no rule, for a support that is not a
// changing support of `study`, cells it lacks, another association, and as
// select_block does for the rows.
struct SupportSelection {
  std::vector<std::size_t> rows;
  std::vector<std::size_t> instances;
  std::vector<std::int64_t> instance_ids;
  std::vector<std::int64_t> row_offsets;
};
SupportSelection select_support(const Study& study, const std::string& support,
                                const std::vector<std::int64_t>& row_ids,
                                Association association = Association::Node);

// --- selection ---------------------------------------------------------
// For each row ID, in the caller's order, its position among the rows of
// `study`. Throws `rule`, with the path "row", for an ID given twice or not
// a row of the study, which messages call `whose`. Rows are never taken by
// position.
std::vector<std::size_t> row_positions(const Study& study, const std::vector<std::int64_t>& ids,
                                       const char* rule, const std::string& whose);

// The positions [start, start + count) of the dimension `dimension`, named
// as a quantity's shape names it.
struct Span {
  std::string dimension;
  std::int64_t start = 0;
  std::int64_t count = 0;
};

// An ordered block of a quantity, read from its values in memory: the
// quantity's dimensions in order with their selected extents; on the row
// dimension the positions `rows`, on any other `start` onward. `stride` is
// the source's, in values.
//
// On a changing support (`packed`) the first dimension is Samples or
// CellSamples: the whole site or cell segment of each selected row, which
// may be empty for cells, `segments` in the rows' order,
// its extent their total. A segment is never split: no span selects
// within it. `whole_tail` says every fixed axis is taken whole, so a
// segment is one contiguous run. `rows` holds the rows' positions here too.
// `instance_ids` holds the ID of the
// instance each selected row selects, beside its segment: the one
// selection from which a block's row offsets and geometry are reported.
struct Block {
  QuantityShape shape;
  std::vector<std::size_t> rows;
  std::vector<std::uint64_t> start;
  std::vector<std::uint64_t> stride;
  bool packed = false;
  bool whole_tail = false;
  std::vector<Segment> segments;
  std::vector<std::int64_t> instance_ids;

  // Calls run(from, n) for each contiguous run of n >= 1 source values
  // starting at value `from`, in the block's C order; never for an empty
  // block.
  template <class Run>
  void each_run(Run run) const;
};

// The block of `q` in `study` holding the rows `row_ids` in that order, and
// on each other dimension the span `spans` names for it, or all of it. An
// empty list of rows is an empty block of the same rank. Throws, with no
// rule, for a repeated or unknown row ID, a span of the row dimension, of a
// dimension `q` lacks or of one named twice, and a span reaching outside its
// dimension. On a changing support the rows are still chosen by ID, each
// with its whole site or cell segment, checked against the instance it
// selects (X13): a span of the Samples or CellSamples dimension is refused.
// A constant has no rows and is refused, with no rule.
Block select_block(const Study& study, const Quantity& q, const std::vector<std::int64_t>& row_ids,
                   const std::vector<Span>& spans);

template <class Run>
void Block::each_run(Run run) const {
  if (shape.size.values() == 0) return;
  // The first dimension holds one position per dense row, or a range
  // per row on a changing support. Both take the same trailing spans.
  const std::size_t n = packed ? segments.size() : rows.size();
  const std::uint64_t width = stride[0];
  const std::size_t last = shape.dims.size() - 1;
  const std::uint64_t length = shape.dims[last].extent;
  std::array<std::uint64_t, 2 + kMaxQuantityAxes> at{};
  for (std::size_t r = 0; r < n; ++r) {
    const Segment g = packed ? segments[r] : Segment{rows[r], 1};
    // A row whose instance holds no cell contributes no run.
    if (g.count == 0) continue;
    if (whole_tail) {
      run(static_cast<std::size_t>(g.first * width), static_cast<std::size_t>(g.count * width));
      continue;
    }
    // At least one trailing dimension is sliced, so last >= 1.
    for (std::uint64_t i = g.first; i < g.first + g.count; ++i) {
      // The axes between the sites and the last count like an odometer
      // and are all back at 0 when it rolls over.
      bool more = true;
      while (more) {
        std::uint64_t from = i * width + start[last];
        for (std::size_t d = 1; d < last; ++d) from += (start[d] + at[d]) * stride[d];
        run(static_cast<std::size_t>(from), static_cast<std::size_t>(length));
        more = false;
        for (std::size_t d = last - 1; d >= 1; --d) {
          if (++at[d] < shape.dims[d].extent) {
            more = true;
            break;
          }
          at[d] = 0;
        }
      }
    }
  }
}

// A value in a message; a float32 is shown by the double it equals exactly.
std::string shown(double v);
std::string shown(float v);
std::string shown(std::int64_t v);

// --- validation (SPEC.md section 2) ----------------------------------
// Each throws gamut_core::Error with an X rule. The parts check one piece
// against the study it joins, so a builder refuses a piece as it is added;
// validate decides a whole study, before every write and after every read.
void check_name(const std::string& name, const std::string& path);
// A long name, when there is one: 1 to kMaxLongNameBytes bytes of UTF-8
// without control characters (X3); a description, 1 to kMaxDescriptionBytes
// bytes of UTF-8 without NUL (X3).
void check_shown(const Shown& shown, const std::string& path);
// Whether `text` is UTF-8 without a control character (U+0000 to U+001F and
// U+007F to U+009F).
bool plain_text(const std::string& text);
// A version id in its canonical form (SPEC.md 2.4.1).
bool canonical_uuid(const std::string& id);
// A count as a list attribute spells it: decimal digits without a sign or a
// leading zero, at most 2^63 - 1; and a list of them joined as names are.
std::optional<std::int64_t> whole_number(const std::string& text);
std::string join_counts(const std::vector<std::int64_t>& counts);
void check_units(const std::string& units, const std::string& path);
// Every number is finite and not netCDF's default fill value (X8).
void check_numbers(const Array<double>& values, const std::string& what, const std::string& path);
// The `n` values from position `first` on.
void check_numbers(const double* values, std::size_t first, std::size_t n, const std::string& what,
                   const std::string& path);
// Includes check_keyed_notes.
void check_metadata(const Metadata& m, Version version = kLatest);
// A model requires an identity (M5).
void require_model_identity(const Metadata& m);
// At most kMaxKeyedNotes notes (X11) of at most kMaxNoteBytes together
// (X11), both decided before any key or value is judged; each key legal
// (X3); each text UTF-8 without NUL within its root attribute's length
// (X10); each number finite and not netCDF's default fill value of its
// type (X8).
void check_keyed_notes(const KeyedNotes& notes, Version version = kLatest);
// An operator identity is 1 to kMaxOperatorBytes bytes of UTF-8 without
// NUL; nothing else about it is checked or recognized. Throws `rule` with
// `path` otherwise.
void check_operator(const std::string& op, const char* rule, const std::string& path);
// A model and a query are two artifacts: a file_id and revision name one,
// so the pairs differ. The same file_id at another revision is another
// artifact and is allowed. Throws P1 with `path` otherwise.
void check_distinct_sources(const std::string& model_id, std::int64_t model_revision,
                            const std::string& query_id, std::int64_t query_revision,
                            const std::string& path);
// A prediction's attribution fits its study (P1, P5, P7); nothing without
// one. A prediction holds only what its bindings bind, as
// check_bound_layout and BindingCheck decide it, and no reason plane.
void check_attribution(const Study& study);
// A study declaring only what operations bind: fixed supports, each with
// sites and carrying a field; no correspondence, mesh label, generalisation
// group or round_bits; each input role with its limits; categorical row
// labels; every axis used. Throws `rule`. Names and declarations alone are
// read, so it may precede validate.
void check_bound_layout(const Study& s, const char* rule);

// The bindings of a set of operations against their layout, valid: added
// one at a time, then decided whole. Each operation: its name (X3), its type
// (`type_rule`), one to kMaxPorts distinct inputs, each an input, a field or
// a row label of the layout and never a row result or a constant; one to
// kMaxPorts results, each a result of the layout that no other operation
// gives, with a legal output key (X3); a derivative's with_respect_to among
// its own inputs. Whole: one to kMaxOperations operations; each quantity but
// a constant taken or given, never both; a relation given beside what it
// describes; each row label taken. Counts above a limit are X11; every other
// refusal is `rule`.
class BindingCheck {
 public:
  BindingCheck(const Study& layout, std::size_t operations, const char* rule,
               const char* type_rule);
  void add(const std::string& name, const Binding& b);
  void finish() const;

 private:
  const Study& layout_;
  const char* rule_;
  const char* type_rule_;
  std::map<std::string, std::string> owners_;  // each result, the operation giving it
  std::set<std::string> taken_;
};
// Whether a support, axis, quantity, correspondence, label or frame has the name.
bool names_object(const Study& study, const std::string& name);
void check_rows(const std::vector<std::int64_t>& rows);
// A support's width, the coordinates of each point, is 1 to 3 (X5).
void check_dimensions(std::size_t dimensions, const std::string& path);
// The bytes one stored site counts (SPEC.md section 5): its int64 ID and
// its float64 point, 8 * (1 + dimensions), for a width check_dimensions
// accepts.
std::uint64_t site_bytes(std::size_t dimensions);
// At most kMaxSites sites (X11), a width check_dimensions accepts (X5), and
// exactly `dimensions` coordinates per site (X5); decided from the counts
// alone, so nothing overflows and no width is inferred from them.
void check_site_counts(std::size_t sites, std::size_t coordinates, const std::string& path,
                       std::size_t dimensions = 2);
// A support apart from its rows: name, units, width, points and site IDs; for a
// changing one also its counts, instance IDs and geometry, checked before
// anything is indexed by them (X13 for the geometry). A fixed support holds
// none of the changing vectors (X2). A moving one holds no geometry or row
// offsets (X2), counts as check_moving_counts decides them with its
// selectors as rows, unique nonnegative instance and site IDs (X7), and
// cells as a fixed one. Only a moving or changing support names a group
// (X2), a legal name (X3). A frame and the names of its coordinates go
// together and have one of the forms of SPEC.md 2.11 (X2, X5), and no
// coordinate r is negative (X7). Its cells, when present: their lengths
// as check_cell_counts decides them; each cell ID nonnegative and unique
// (X7); offsets 0 first, nondecreasing within the references, the last
// their count (X14); each type one that internal::nodes_of_type knows,
// holding that many sites, or three or more for a polygon (X14); each
// reference a site ID of the support (X14). A changing support's cells as
// check_cells decides them. The order of a cell's sites is not judged, nor a
// site repeated within a cell: geometric quality is not the format's.
void check_support(const Support& s);
// Validate a cell collection against a fixed or moving support's stable
// site IDs, with no instance or row offsets (X14). On a changing support,
// its catalog valid: lengths as check_changing_cell_counts decides them,
// instance offsets as Cells describes (X13), each cell ID nonnegative (X7)
// and unique within its instance (X7), offsets, types and site counts as on
// a fixed support (X14) and each reference a site ID of the cell's own
// instance (X14); the row offsets are check_support_rows'. A reader can
// fill and check it in place after accounting for its storage.
void check_cells(const Support& s, const Cells& c, const std::string& path);
// The lengths of a cell collection as a builder's caller or a file states
// them, before any vector is read: cell IDs, types, offsets and site
// references. At most kMaxSites cells and kMaxValues references (X11); at
// least one cell, one type per cell, one offset more than the cells and at
// least one reference per cell (X14). Decided from the counts alone.
void check_cell_counts(std::size_t cells, std::size_t types, std::size_t offsets,
                       std::size_t refs, const std::string& path);
// The bytes read in total (SPEC.md section 5) once `study` holds one more
// cell collection of `cells` cells and `refs` site references: 8 per cell
// ID, 1 per type, 8 per offset (cells + 1) and 8 per reference. Refused
// (X11) above the limit, and for counts above kMaxSites cells or kMaxValues
// references, so nothing overflows. Only counts are read.
void check_cell_bytes_with(const Study& study, std::size_t cells, std::size_t refs);
// Gives the fixed or moving support `support` of `study` the cells `cells`
// once they are decided against it: the support exists (X3) and is not
// changing (X14, set_changing_cells), it has
// no cells yet (X14), the cells are valid as check_support decides them and
// the study's bytes with them fit (X11). A prediction takes none (P7).
// A refusal leaves the study unchanged.
void set_cells(Study& study, const std::string& support, Cells cells);
// The preflight of set_changing_cells from lengths alone, before any vector
// is copied: not a prediction (P7), the support exists (X3), is changing
// (X14, set_cells otherwise) and has no cells yet (X14), the lengths pass
// check_changing_cell_counts, and the study's bytes fit (X11) with the
// cells' IDs, types, offsets, references, instance offsets and the
// rows + 1 row offsets set_changing_cells derives.
void check_changing_cell_bytes_with(const Study& study, const std::string& support,
                                    const ChangingCellCounts& c);
// Gives the changing support `support` of `study` the cells `cells`, whose
// row offsets are empty (X13) and derived here from its selectors, once
// check_changing_cell_bytes_with passes, the cells are valid as check_cells
// decides them and their sampled cells within kMaxValues (X11). A refusal
// leaves the study unchanged.
void set_changing_cells(Study& study, const std::string& support, Cells cells);
// The parts of a changing support that depend on the rows, for a study of
// `rows` rows: one selector per row, each a position in the catalog, and
// row offsets equal entry by entry to those the selectors derive (X13),
// at most kMaxValues sampled sites (X11); with cells the same for the cell
// row offsets and sampled cells. For a moving support one selector per
// row, each a catalog position (X13). A group is check_links'. Nothing for
// a fixed support.
void check_support_rows(const Support& s, std::size_t rows);
void check_axis(const Axis& a);
// Everything of `q` but its values, which are not read: its name, units,
// support and fixed axes, and its shape within the limits (X11). A row
// quantity or constant names no support (X3); a constant has no fixed axes
// (X2) and so holds one value. A node or cell quantity names a support of
// the study (X3); a cell quantity's has cells (X14), as shape_of decides. Returns the shape, so a builder decides the
// values it takes before it reads them.
QuantityShape check_quantity_shape(const Study& study, const Quantity& q);
// `n` values are what `shape` holds (X5).
void check_value_count(const QuantityShape& shape, std::uint64_t n, const std::string& path);
// The values of `q` against its reasons (SPEC.md 2.6): without reasons every
// value is present (X8); with them, one code of 0 to 4 per value, each
// present value finite and not the fill value (X8), each missing one NaN
// and at least one missing (X12). The fill value is that of the values'
// own type; an int64 quantity or a constant has no reasons (X12), and an
// int64 one no finiteness to check.
void check_values(const Quantity& q, const std::string& path);
// Value `index` of a quantity, `v`, against its reason code, the rule
// check_values applies to each value of a quantity with reasons: present
// (0) and finite and not the fill value of its type (X8), or missing (1 to
// 4) and NaN; any other code is refused (X12). An int64 value is present
// and not NC_FILL_INT64 (X8); a missing one is refused (X12).
void check_value(double v, std::uint8_t code, std::uint64_t index, const std::string& path);
void check_value(float v, std::uint8_t code, std::uint64_t index, const std::string& path);
void check_value(std::int64_t v, std::uint8_t code, std::uint64_t index, const std::string& path);
// The input declaration `role`, `lower`, `upper` for `q`, in place of its
// own, decided whole: limits both or neither (X2) and only beside a role
// (X2); the role "design", "condition" or "time" (X2); declared only on a
// row quantity, never a node or cell quantity or a constant (X2), a time without
// fixed axes (X2), missing no value (X12);
// each limit finite and not netCDF's default double fill value (X8), lower
// <= upper (X7). An empty role with no limits declares nothing. A quantity
// with a run group keeps the role "time" (X2): a declaration that would
// drop it is refused, never applied with the link lost. A quantity
// declaring round_bits stays a result (X2), so a role is refused beside it.
// round_bits stands only on a row, node or cell quantity declaring no role,
// with a count internal::valid_round_bits accepts for its element type,
// none for int64 (X2).
void check_declaration(const Quantity& q, const std::string& role,
                       const std::optional<double>& lower, const std::optional<double>& upper);
// Gives `q` that declaration once check_declaration accepts it. An absent
// role declares nothing; a role given as the empty string is refused (X2),
// never read as absent. A refusal leaves `q` unchanged.
void declare_input(Quantity& q, const std::optional<std::string>& role,
                   std::optional<double> lower, std::optional<double> upper);
// The same for the quantity `quantity` of `study`, decided also against the
// study's relations (check_relations): an input neither declares nor is
// described by a relation, and a derivative's with_respect_to stays an
// input. A refusal leaves the study unchanged. Throws, with no rule, for a
// quantity the study does not hold.
void declare_input(Study& study, const std::string& quantity,
                   const std::optional<std::string>& role, std::optional<double> lower,
                   std::optional<double> upper);
// States that `quantity` of `study` is a result, in place of its input
// declaration, or states nothing. A constant is neither (X2).
void declare_result(Study& study, const std::string& quantity, bool result);
// The same declaration: the same role and the same limits, present on both
// or neither, each equal with the same sign, so 0 and -0 differ; and the
// same run group, or none on both.
bool same_declaration(const Quantity& a, const Quantity& b);
// A row label against a study of `rows` rows: its name (X3); its role one of
// group, categorical, split, status (X2); its dtype Int32 or Int64 (X2); its
// dictionary 1 to kMaxLabels entries (X11 above, X7 for none), each a legal
// label as an axis's (X3), none twice (X7); one code per row (X5), each a
// position in the dictionary (X7). Decided the same with no rows.
void check_row_label(const RowLabel& l, std::size_t rows);
// The study's group links: the generalisation group and each quantity's run
// group, when present, name a row label of the study (X3) whose role is
// "group" (X3); a run group stands on a time input only (X2, as
// check_declaration decides). Also at most one status label (X2). Each
// moving or changing support's group, when present, names such a label
// (X3), each of its instance IDs is a code of that label and each row takes
// the instance whose ID is the row's code (X13); its supports and labels
// valid first.
void check_links(const Study& study);
// Sets the run group of the quantity `quantity` of `study` to `group`, or
// clears it when absent, decided whole against the study first (X2, X3); a
// refusal leaves the study unchanged. Throws, with no rule, for a quantity
// the study does not hold.
void set_run_group(Study& study, const std::string& quantity,
                   const std::optional<std::string>& group);
// Sets or clears the study's generalisation group the same way.
void set_generalisation_group(Study& study, const std::optional<std::string>& group);
// Check the relation of `q` in `study` without computing it. An empty
// relation needs no checks. Otherwise:
// - its form: `of` given (X2); exactly one of a statistic and
//   with_respect_to (X2); the statistic "std" or "quantile" (X2); q given
//   for a quantile and only for one (X2), above 0 and below 1 (X7); a
//   method only beside a statistic (X2), 1 to kMaxMethodBytes bytes of
//   UTF-8 on one line (X3);
// - where it stands: on a result, never a constant or a quantity declaring
//   an input role (X2);
// - what `of` names: another quantity of the study (X3), not a constant,
//   an input or itself a relation (X3), of the same association, support
//   and fixed axes in the same order (X3); an uncertainty is in its units
//   (X9). Every present standard deviation is nonnegative (X7);
// - what with_respect_to names: a quantity of the study (X3) that is a
//   scalar input, a row quantity without fixed axes declaring a role (X3).
void check_relation(const Study& study, const Quantity& q);
// check_relation for every quantity, once all are in the study, whatever
// their order.
void check_relations(const Study& study);
// The same without reading the values: a relation decided before stays valid
// while only declarations change.
void check_relations_declared(const Study& study);
// A reader reports the first ambiguous pair in an existing file. A writer
// checks only the proposed statistic, so earlier files can still be copied.
std::optional<Error> repeated_statistic(const Study& study, const Quantity* proposed = nullptr);
// Sets the relation of the quantity `quantity` of `study` to `relation`, or
// clears it when `relation` is empty, decided whole against the study
// (check_relations): it neither chains onto a relation nor makes one
// describe a relation. A refusal leaves the study unchanged. Throws, with
// no rule, for a quantity the study does not hold.
void set_relation(Study& study, const std::string& quantity, Relation relation);
// Match vector fields by support, location, axes, units, frame and reference
// values. Include a
// pending field when checking a block writer before it commits a quantity.
void check_components(const Study& study, const Quantity* pending = nullptr);
// The position fields of the position-field support `s`, by direction: every
// direction it has, each a plain node field on `s` in its units (X2, X3, X4,
// X9). Any beyond its width are null.
std::array<const Quantity*, kMaxDimensions> position_components(const Study& study,
                                                                const Support& s);
// An empty component clears it. Validate the whole group, and the frames that
// name its vector, and leave the old declaration intact on failure.
void set_component(Study& study, const std::string& quantity, Component component);
// Replace or clear the declaration. Check against the existing role first.
// A refusal leaves the quantity unchanged.
void set_round_bits(Study& study, const std::string& quantity, std::optional<std::int64_t> bits);
// Adds `l` to `study` once it is decided against it: its name free (X3),
// room for one more label (X11), check_row_label for the study's rows, not a
// second status label (X2), and its bytes within the limit (X11). A
// refusal leaves the study unchanged.
void add_row_label(Study& study, RowLabel l);
// The code count a mesh label `l` needs in `study`, decided from its
// declaration alone, before any code is read: its name (X3); its
// association Node or Cell (X2); its support a support of the study (X3);
// for a cell label, a support with cells (X14). Returns the support's
// stored sites or cells, on a changing support those of its whole catalog,
// never multiplied by the rows.
std::size_t check_mesh_label_shape(const Study& study, const MeshLabel& l);
// A mesh label against `study`: check_mesh_label_shape; its dtype Int32 or
// Int64 (X2); a dictionary, when it has one, of at most kMaxLabels entries
// (X11), each a legal label as an axis's (X3), none twice (X7); one code per
// site or cell (X5); with a dictionary each code a position in it (X7);
// without one each code representable in its dtype (X4) and not netCDF's
// default fill value of that dtype (X8).
void check_mesh_label(const Study& study, const MeshLabel& l);
// Adds `l` to `study` once it is decided against it: not a prediction (P7),
// its name free (X3), room for one more mesh label (X11), check_mesh_label,
// and its codes' bytes within the limit (X11). A refusal leaves the study
// unchanged.
void add_mesh_label(Study& study, MeshLabel l);
// Everything of `q` but its declaration as check_quantity_shape and
// check_values decide it, then the declaration (check_declaration).
void check_quantity(const Study& study, const Quantity& q);
// Its supports are fixed or moving, never changing (X3): it pairs stable
// site IDs, never positions.
void check_correspondence(const Study& study, const Correspondence& c);
// `name` is legal and names nothing in `study` yet.
void check_unused(const Study& study, const std::string& name, const std::string& path);
// Replacing row IDs is safe only before anything refers to their positions:
// a quantity other than a constant, a changing or moving support or a row
// label.
void check_replacement_rows(const Study& study, std::uint64_t rows);
// The limits of section 5 that grow with the rows (rows, values per
// quantity, bytes read in total) for `study`'s supports, axes, quantities
// and correspondences holding `rows` rows, decided from counts alone: what
// a study not yet built would hold, refused before anything is sized for
// it. Each quantity's nonzero extents, the rows among them, are bounded
// even where another extent is 0. `study` is valid apart from its rows and
// values, which are not read. A reason plane adds a byte per value: the
// quantities `masked` names will carry one, and in the first form those
// that carry one in `study`.
// A changing support's quantities take their sampled sites from its own
// selectors, so `rows` other than what it selects for is refused (no rule)
// unless `plan` gives its prospective counts, which then replace its own:
// each names a changing support of `study`, holds `rows` rows, has that
// support's width and cell presence and passes check_changing_counts; it
// also prices the cells and the mesh labels on that support, one code per
// planned site or cell. A moving support's catalog selects for its rows the
// same way; its entry (see ChangingPlan) also keeps the support's sites,
// plans no samples or cells and passes check_moving_counts.
void check_row_limits(const Study& study, std::uint64_t rows);
void check_row_limits(const Study& study, std::uint64_t rows, const std::set<std::string>& masked);
void check_row_limits(const Study& study, std::uint64_t rows, const std::set<std::string>& masked,
                      const ChangingPlan& plan);

// The numeric datasets a builder adds beside rows and quantities, by the
// elements they count: a support's sites (an ID and a point each, priced by
// site_bytes), an axis's positions (a coordinate, or the position of a
// label), a correspondence's pairs (two IDs) and a row or mesh label's codes
// (8 bytes each as held, whatever their stored width).
enum class Piece { Support, Axis, Correspondence, Label };

// The bytes read in total (SPEC.md section 5) once `study` holds one more
// `piece` of `n` elements: refused (X11) above the limit. Only counts are
// read and any count is safe, so a builder decides before it copies the
// piece's arrays. With check_row_limits for replacing the rows and
// QuantitySupply for a quantity, every builder keeps a study within the
// limit. `dimensions` is the width of a Piece::Support, decided first
// (check_dimensions, X5); other pieces ignore it.
void check_bytes_with(const Study& study, Piece piece, std::uint64_t n,
                      std::size_t dimensions = 2);
// The same for one more changing support of the counts `c`, which pass
// check_changing_counts first: its instance IDs, sites (an ID and a point
// each, of its width), geometry, selectors and row offsets, 8 bytes per
// int64, and with cells their IDs, offsets, references, instance and row
// offsets, 8 bytes each, and a byte per type.
void check_bytes_with(const Study& study, const ChangingCounts& c, const std::string& path);
// The same for one more moving support of the counts `c`, which pass
// check_moving_counts first and select for the study's rows (X13): its
// instance IDs, site IDs, positions and selectors, 8 bytes each (X11).
void check_moving_bytes_with(const Study& study, const MovingCounts& c, const std::string& path);
// Adds the moving support `s` to `study`, which already holds its rows and
// any group label, once it is decided against it: not a prediction (P7),
// a moving support (no rule), its name free (X3), room for one more support
// (X11), its counts and bytes (check_moving_bytes_with), check_support,
// check_support_rows and its group as check_links decides it. A refusal
// leaves the study unchanged.
void add_moving_support(Study& study, Support s);
// The same for the changing support `s`, as changing_support makes it, with
// any cells it holds priced: a changing support (no rule), and its bytes
// with its derived row offsets within the limit (X11).
void add_changing_support(Study& study, Support s);
// The same from the lengths `c` alone, before any vector is copied: they
// pass check_catalog_counts and select for the study's rows (X13), and the
// support's instance IDs, geometry, sites of its width, selectors and the
// row offsets they derive fit the limit (X11).
void check_catalog_bytes_with(const Study& study, const CatalogCounts& c, const std::string& path);
void validate(const Study& study);

// The same in parts, for a study whose values are not in memory (SPEC.md
// 4.1). check_declarations decides everything that is declared, and the
// lengths of every array against it, reading no array; a changing support
// then gives its samples in Support::declared_samples. The others decide the
// values of the arrays they name, their declarations decided.
void check_declarations(const Study& study);
void check_support_declared(const Support& s);
void check_support_index(const Support& s);
// `n` coordinates of the points of `s` from position `first` on: numbers
// (X8), an r not negative (X7).
void check_points(const Support& s, const double* points, std::size_t first, std::size_t n);
void check_axis_declared(const Axis& a);
void check_coordinates(const Axis& a);
void check_row_label_declared(const RowLabel& l, std::size_t rows);
void check_row_codes(const RowLabel& l);
// `n` of them from position `first` on.
void check_row_codes(const RowLabel& l, std::size_t first, const std::int64_t* codes,
                     std::size_t n);
void check_mesh_label_declared(const Study& study, const MeshLabel& l);
void check_quantity_declared(const Study& study, const Quantity& q);
void check_reasons_declared(const Quantity& q);
void check_correspondence_declared(const Study& study, const Correspondence& c);
void check_pairs(const Study& study, const Correspondence& c);
void check_links_declared(const Study& study);
void check_relation_declared(const Study& study, const Quantity& q);
// The stored positions of an index or label axis run from 0 in order (X7).
void check_positions(const Axis& a, const Array<std::int64_t>& stored);
// The offsets that divide the cells of a changing support among its
// instances (X13).
void check_cell_geometry(const Support& s);
// Each row takes the instance its group gives it (X13).
void check_grouped_rows(const Study& study, const Support& s);
// The site IDs of the instance at catalog position `k`, unique in it (X7),
// and its cells with the sites they refer to (X7, X14). The support's index
// is decided, with cells their instance offsets too.
void check_instance(const Support& s, std::size_t k);
void check_instance_cells(const Support& s, std::size_t k);
// `n` codes of `l` from position `first` on.
void check_mesh_codes(const MeshLabel& l, std::size_t first, const std::int64_t* codes,
                      std::size_t n);
// `n` values of a quantity from position `first` on, each against its code or
// present when `codes` is null, as check_value decides one. Whether one is
// missing.
bool check_value_block(const double* values, const std::uint8_t* codes, std::size_t first,
                       std::size_t n, const std::string& path);
bool check_value_block(const float* values, const std::uint8_t* codes, std::size_t first,
                       std::size_t n, const std::string& path);
bool check_value_block(const std::int64_t* values, const std::uint8_t* codes, std::size_t first,
                       std::size_t n, const std::string& path);
// No value of a standard deviation is negative (X7).
void check_deviations(const double* values, std::size_t n, const std::string& path);
void check_deviations(const float* values, std::size_t n, const std::string& path);
void check_deviations(const std::int64_t* values, std::size_t n, const std::string& path);
// What only a marked file can hold (SPEC.md section 5 and the parts of 3.1):
// refuses a study that no unmarked file can hold, naming the first thing that
// does not fit. The counts are read first, so nothing overflows.
void check_unmarked(const Study& study);
// Version 3.0 has no position-field supports (X2).
void check_unmarked_kind(const Support& s);
// The same for one label's or label axis's categories, and for the counts of
// one changing or moving support, for a study held to version 3.0 as it is
// built.
void check_unmarked_labels(const std::vector<std::string>& labels, const std::string& path);
void check_unmarked_counts(const ChangingCounts& c, const std::string& path);
void check_unmarked_counts(const MovingCounts& c, const std::string& path);
// Whether an unmarked file can hold the names as one list, in gamut_labels.
bool fits_label_list(const std::vector<std::string>& labels);

// --- supplying a quantity (SPEC.md 2.8) ------------------------------
// A new quantity filled in C order, whole or in consecutive blocks: the one
// path by which a builder adds a quantity's values. Declaring it checks all
// but its values against the study it joins, then the numeric bytes the
// study would hold with it (X11). The first accepted block reserves
// space for the declared values. Reasons stay empty while every value
// appended is present. The first
// missing value checks those bytes again with a plane (X11) before the
// plane is allocated. Every refusal leaves it as it was. The study it was
// declared against does not change until add_to, which decides the
// quantity again against the study it joins: another supply completed
// since may have taken its name, the last place for a quantity or the
// bytes it counted on.
//
// The element type is the declaration's: `q.values` holds no values, of the
// type every block supplies (float64 unless declared otherwise). The bytes
// count that type's width.
class QuantitySupply {
 public:
  // `q` is declared and holds no values or reasons.
  QuantitySupply(const Study& study, Quantity q);

  ~QuantitySupply();
  QuantitySupply(QuantitySupply&&) noexcept;
  QuantitySupply& operator=(QuantitySupply&&) noexcept;

  const Quantity& quantity() const { return q_; }
  const QuantityShape& shape() const { return shape_; }
  std::size_t expected() const { return static_cast<std::size_t>(shape_.size.values()); }
  std::size_t written() const;

  // Every value at once, `n` of them with `n_codes` codes, decided before
  // either is read: n is what the shape holds, n_codes 0 or n (X5).
  void check_whole(std::size_t n, std::size_t n_codes) const;
  // A block of `n` values at `first` with `n_codes` codes, decided before
  // either is read: `first` is the count written and n is at least 1 (no
  // rule), the block ends within the count declared and n_codes is 0 or n
  // (X5).
  void check_block(std::int64_t first, std::size_t n, std::size_t n_codes) const;
  // Appends `n` values, each with its code in `reasons`, or present when
  // `reasons` is null, each decided at its place in the whole (X8, X12).
  // Only a count check_whole or check_block accepted is appended (X5).
  // Values of another type than the declaration's are refused, with no
  // rule, before any is read: none is converted.
  void append(const double* values, std::size_t n, const std::uint8_t* reasons);
  void append(const float* values, std::size_t n, const std::uint8_t* reasons);
  void append(const std::int64_t* values, std::size_t n, const std::uint8_t* reasons);
  // Adds the quantity to `study` once every value is written (X5), decided
  // whole as validation decides every quantity, with its name still free
  // (X3), room for one more quantity and for its bytes, a plane included
  // (X11), in `study` as it is now; a component, when it declares one, is
  // decided with its group (check_components). A refusal, or a list that
  // cannot grow, leaves the quantity here and `study` unchanged.
  void add_to(Study& study);

 private:
  template <class T>
  void append_as(const T* values, std::size_t n, const std::uint8_t* reasons);
  void check_room(std::size_t n) const;
  // q_ against `study` as it is now: its name free, its declaration and its
  // input declaration with the reasons supplied so far, room
  // for one more quantity and the bytes with its values, a plane when it has
  // one. Returns the checked shape; `others` is set to the bytes
  // the study holds without it.
  QuantityShape check_joins(const Study& study, std::uint64_t& others) const;

  Quantity q_;
  // Where the values go instead when the study is built into its file.
  struct Spooled;
  std::unique_ptr<Spooled> spooled_;
  std::string path_;
  Version version_;
  QuantityShape shape_;
  // The numeric bytes the study holds without this quantity.
  std::uint64_t others_ = 0;
};

// What a study being built has before something is added to it in several
// steps, to go back to when one of them is refused.
class Before {
 public:
  explicit Before(const Study& study);
  void restore(Study& study) const;

 private:
  std::size_t supports_, axes_, quantities_, correspondences_, labels_, mesh_labels_, frames_;
  std::shared_ptr<Spool> spool_;
  std::size_t kept_ = 0;
};

// --- the file (SPEC.md section 3) ------------------------------------
// Writes a study that publish.cpp has validated and made ready for the
// version of `options` to a file created exclusively at `path`; a file left
// incomplete by a failure is removed. The staging step of publication only:
// a public write goes through publish.hpp.
struct WriteOptions;   // storage.hpp
struct ReadOptions;
void write_fresh(const Study& study, const std::string& path, const WriteOptions& options);
// The same into the open file that holds the study's spooled values already.
void finish_spooled(const Study& study, internal::File& file);
// Reads a whole file into memory, checking its layout, then validates the
// study.
Study read_study(const std::string& path, const ReadOptions& options);
Study read_study(const std::string& path);
// Whether the dataset `dataset` holds the object `name` or a part of it.
bool holds_part_of(const std::string& dataset, const std::string& name);

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_STUDY_HPP
