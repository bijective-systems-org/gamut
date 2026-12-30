// The validation of a gamut/2 study (SPEC.md section 2), shared by
// the builder, the writer and the reader.
#include "study.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <set>
#include <type_traits>
#include <utility>

#include "frames.hpp"
#include "marker.hpp"
#include "names.hpp"
#include "schema.hpp"
#include "spool.hpp"
#include "storage.hpp"
#include "stored.hpp"
#include "types.hpp"
#include "units.hpp"
#include "writer.hpp"

namespace gamut_core {
namespace exchange {

const char kExchangeFormat[] = "gamut/2";

std::string shown(double v) { return internal::format_f64(v); }
std::string shown(float v) { return internal::format_f64(static_cast<double>(v)); }
std::string shown(std::int64_t v) { return internal::format_i64(v); }

namespace {

using internal::format_f64;
using internal::format_i64;

void need(bool ok, const char* rule, const std::string& message, const std::string& path) {
  if (!ok) throw Error(rule, message, path);
}

std::string quoted(const std::string& s) { return "\"" + s + "\""; }

// The first ID that appears more than once, if any.
std::optional<std::int64_t> repeated(std::vector<std::int64_t> ids) {
  std::sort(ids.begin(), ids.end());
  const auto at = std::adjacent_find(ids.begin(), ids.end());
  if (at == ids.end()) return std::nullopt;
  return *at;
}

std::vector<std::int64_t> sorted(std::vector<std::int64_t> ids) {
  std::sort(ids.begin(), ids.end());
  return ids;
}

// Row and site IDs are nonnegative, so none is netCDF's default int64 fill
// value, which is negative.
void check_nonnegative(const std::vector<std::int64_t>& ids, const std::string& what,
                       const std::string& path) {
  for (const std::int64_t id : ids) {
    if (id >= 0) continue;
    throw Error("X7", what + " " + format_i64(id) + " is negative; IDs are nonnegative", path);
  }
}

void check_text(const std::optional<std::string>& value, const char* key, std::size_t most) {
  if (!value) return;
  need(!value->empty() && value->size() <= most && internal::valid_utf8(*value), "X10",
       std::string(key) + " is 1 to " + std::to_string(most) + " bytes of UTF-8 without NUL",
       key);
}

void check_count(std::uint64_t n, std::size_t most, const std::string& what) {
  need(n <= most, "X11",
       "the study holds " + std::to_string(n) + " " + what + "; gamut/2 reads at most " +
           std::to_string(most),
       "");
}

// Room for one more `what` beside the `held` of a study held to the limits
// of an unmarked file.
void check_room_for(const Study& study, std::size_t held, std::size_t most, const char* what) {
  if (study.version == Version::V3_0) check_count(held + 1, most, what);
}

template <class T>
const T* find_named(const std::vector<T>& items, const std::string& name) {
  for (const T& item : items) {
    if (item.name == name) return &item;
  }
  return nullptr;
}

// The nonzero extents of a quantity, the rows among them, multiply to at
// most what the version allows, so an extent of 0 hides no oversized shape
// and a revision cannot grow one.
void check_size(const QuantityShape& shape, const std::string& path, Version version) {
  need(shape.size.fits(version), "X11",
       path + ": its nonzero extents (rows, sites or cells, fixed axes) multiply to more than " +
           (version == Version::V3_0
                ? std::to_string(kMaxValues) + ", the most values of an unmarked gamut/2 file"
                : "2^63 - 1"),
       path);
}

// The bytes of one element of each numeric dataset (SPEC.md section 5): a
// row ID; an axis position, a float64 coordinate or the int64 position of
// a label; a correspondence's pair of IDs. A site's ID and point count
// site_bytes, by the width of its support.
const std::uint64_t kRowBytes = 8;
const std::uint64_t kPositionBytes = 8;
const std::uint64_t kPairBytes = 16;
// An entry of a changing support's instance IDs, geometry, selectors or
// row offsets.
const std::uint64_t kInt64Bytes = 8;
// A row label's code as held, int64, whether it is stored as int32 or int64.
const std::uint64_t kLabelCodeBytes = 8;

// The bytes of a quantity's `values` values of `dtype` (8 for float64 and
// int64, 4 for float32), and of a byte of reason per value when it is
// `masked`.
std::uint64_t quantity_bytes(std::uint64_t values, DType dtype, bool masked) {
  const std::uint64_t code = masked ? std::uint64_t(1) : std::uint64_t(0);
  return (std::uint64_t(dtype_size(dtype)) + code) * values;
}

// The bytes of a changing support of `instances` instances, `sites` sites
// of `dimensions` coordinates and `rows` rows, within their limits: its
// instance IDs and geometry, its sites, its selectors and row offsets.
std::uint64_t catalog_bytes(std::uint64_t instances, std::uint64_t sites, std::uint64_t rows,
                            std::size_t dimensions) {
  return kInt64Bytes * (2 * instances + 1) + site_bytes(dimensions) * sites +
         kInt64Bytes * (2 * rows + 1);
}

// The bytes of a moving support of `instances` instances of `sites` sites
// of `dimensions` coordinates and `rows` rows, within check_moving_counts:
// its instance IDs, site IDs, positions and selectors, 8 bytes each. It has
// no geometry or row offsets to count.
std::uint64_t moving_bytes(std::uint64_t instances, std::uint64_t sites, std::uint64_t rows,
                           std::size_t dimensions) {
  return kInt64Bytes * (instances + sites + rows) +
         kInt64Bytes * instances * sites * std::uint64_t(dimensions);
}

// A cell's uint8 type.
const std::uint64_t kCellTypeBytes = 1;

// The bytes of a cell collection of `cells` cells and `refs` site
// references, within their limits (below 2^32): an int64 ID, a type and an
// int64 offset per cell, one offset more, and an int64 site ID per
// reference.
std::uint64_t cell_bytes(std::uint64_t cells, std::uint64_t refs) {
  return (kInt64Bytes + kCellTypeBytes + kInt64Bytes) * cells + kInt64Bytes + kInt64Bytes * refs;
}

// The same for the cells of a changing support of `instances` instances and
// `rows` rows, within their limits: cell_bytes and its instance offsets
// and row offsets, one more than each.
std::uint64_t changing_cell_bytes(std::uint64_t cells, std::uint64_t refs, std::uint64_t instances,
                                  std::uint64_t rows) {
  return cell_bytes(cells, refs) + kInt64Bytes * (instances + 1) + kInt64Bytes * (rows + 1);
}

// The bytes the cells `c` of a fixed or moving support hold, by the length
// of each vector.
std::uint64_t held_cell_bytes(const Cells& c) {
  return kInt64Bytes * std::uint64_t(c.ids.size()) + kCellTypeBytes * std::uint64_t(c.types.size()) +
         kInt64Bytes * std::uint64_t(c.offsets.size()) +
         kInt64Bytes * std::uint64_t(c.node_ids.size());
}

// The counts of the changing or moving support `s` holding `rows` rows: the
// plan's when it names `s`, otherwise its own, which select for a number of
// rows that must be `rows`. A moving support's are in the plan's form.
ChangingCounts counts_for(const Support& s, std::uint64_t rows, const ChangingPlan* plan) {
  if (plan != nullptr) {
    const auto planned = plan->find(s.name);
    if (planned != plan->end()) return planned->second;
  }
  const ChangingCounts c =
      s.moving() ? ChangingCounts{s.instance_ids.size(), s.site_ids.size(), s.selectors.size(), 0,
                                  s.dimensions}
                 : changing_counts(s);
  if (c.rows != rows) {
    const std::string path = support_path(s.name);
    throw Error("",
                path +
                    (s.moving() ? " is a moving support selecting positions for "
                                : " is a changing support selecting instances for ") +
                    std::to_string(c.rows) + " rows, not " + std::to_string(rows) +
                    (s.moving() ? "; its catalog for other rows is decided from its prospective "
                                  "counts"
                                : "; its sampled sites for other rows are decided from its "
                                  "prospective counts"),
                path);
  }
  return c;
}

// shape_of, with the counts of the changing supports `plan` names in place
// of their own.
QuantityShape shape_with(const Study& study, const Quantity& q, std::uint64_t rows,
                         const ChangingPlan* plan) {
  const std::string path = quantity_path(q.name);
  QuantityShape shape;
  shape.dims.reserve(2 + q.axes.size());
  const Support* s = nullptr;
  const bool cell = q.association == Association::Cell;
  if (q.association == Association::Node || cell) {
    s = study.find_support(q.support);
    need(s != nullptr, "X3",
         path + " is defined on the support " + quoted(q.support) +
             ", which the study does not hold",
         path);
  }
  // A cell quantity's cells are its support's own, never its sites.
  if (cell) {
    need(s->cells.has_value(), "X14",
         path + " is a cell quantity on " + quoted(q.support) + ", which has no cells", path);
  }
  if (q.association == Association::Constant) {
    // One value for the study: neither rows nor sites, whatever the rows.
  } else if (s != nullptr && s->changing()) {
    // Rows and sites, or rows and cells, as one packed dimension, never
    // [row, sites] or [row, cells].
    const ChangingCounts c = counts_for(*s, rows, plan);
    shape.dims.push_back(cell ? Dimension{DimensionRole::CellSamples, q.support, c.cell_samples}
                              : Dimension{DimensionRole::Samples, q.support, c.samples});
  } else {
    shape.dims.push_back({DimensionRole::Row, "row", rows});
    if (cell) {
      shape.dims.push_back({DimensionRole::Cells, q.support, s->cells->ids.size()});
    } else if (s != nullptr) {
      shape.dims.push_back({DimensionRole::Sites, q.support, s->site_ids.size()});
    }
  }
  for (const std::string& name : q.axes) {
    const Axis* a = study.find_axis(name);
    need(a != nullptr, "X3",
         path + " has the axis " + quoted(name) + ", which is not an axis of the study", path);
    shape.dims.push_back({DimensionRole::Axis, name, a->size()});
  }
  for (const Dimension& d : shape.dims) shape.size.multiply(d.extent);
  return shape;
}

// What reading the study back with `rows` rows would allocate, the rows
// counted in place of the study's own, and the counts of the changing
// supports `plan` names in place of theirs; a quantity `masked` holds also
// has a byte of reason per value. The one count of the bytes read in total
// that the builders, a revision and validation decide. Every term is within
// its own limit when this runs, its supports' widths 1 to 3, so the sum,
// with one quantity, support, label or cell collection more, is below 2^42:
// 8 x 2^24 + 65 x 64 x (2^24 + 1) + 64 x 8 x 2^24 + 1024 x 9 x 2^28 + 64 x
// 16 x 2^24 + 65 x 8 x 2^24 + 65 x (17 x 2^24 + 8 + 8 x 2^28 + 16 x
// (2^24 + 1)) + 65 x 8 x 2^24. A support counts each site by its own width
// (site_bytes) and its cells, when it has them, by cell_bytes, a changing
// one with its instance and row offsets (changing_cell_bytes); a moving one
// counts its IDs, selectors and at most kMaxValues positions (moving_bytes),
// at most 7 x 2^24 above the changing term; a plan replaces a changing
// support's counts, cells included, never its width. A quantity counts the
// width of its own element type, at most 8 bytes; a row label 8 per row and
// a mesh label 8 per code, the width they are held in.
template <class Masked>
std::uint64_t total_bytes(const Study& study, std::uint64_t rows, Masked masked,
                          const ChangingPlan* plan = nullptr) {
  std::uint64_t bytes = kRowBytes * rows;
  for (const Support& s : study.supports) {
    if (s.changing()) {
      const ChangingCounts c = counts_for(s, rows, plan);
      bytes += catalog_bytes(c.instances, c.sites, c.rows, s.dimensions);
      if (c.has_cells) bytes += changing_cell_bytes(c.cells, c.cell_refs, c.instances, c.rows);
      continue;
    }
    if (s.moving()) {
      const ChangingCounts c = counts_for(s, rows, plan);
      bytes += moving_bytes(c.instances, c.sites, c.rows, s.dimensions);
    } else {
      bytes += site_bytes(s.dimensions) * std::uint64_t(s.site_ids.size());
    }
    if (s.cells) bytes += held_cell_bytes(*s.cells);
  }
  for (const Axis& a : study.axes) bytes += kPositionBytes * std::uint64_t(a.size());
  for (const Quantity& q : study.quantities) {
    bytes += quantity_bytes(shape_with(study, q, rows, plan).size.values(), q.values.dtype(),
                            masked(q));
  }
  for (const Correspondence& c : study.correspondences) {
    bytes += kPairBytes * std::uint64_t(c.from_sites.size());
  }
  // One code per row, held as int64 whatever the stored width.
  bytes += kLabelCodeBytes * rows * std::uint64_t(study.labels.size());
  // One code per site or cell, held once whatever the rows; on a planned
  // changing support one per planned catalog site or cell.
  for (const MeshLabel& l : study.mesh_labels) {
    std::uint64_t codes = l.codes.size();
    const Support* s = plan != nullptr ? study.find_support(l.support) : nullptr;
    if (s != nullptr && s->changing()) {
      const auto planned = plan->find(s->name);
      if (planned != plan->end()) {
        codes = l.association == Association::Cell ? planned->second.cells
                                                   : planned->second.sites;
      }
    }
    bytes += kLabelCodeBytes * codes;
  }
  return bytes;
}

// The bytes of one element of `piece`, and what its elements are called.
struct PieceBytes {
  std::uint64_t unit;
  const char* elements;
};

// A support's sites by its width `dimensions`, which check_dimensions has
// accepted.
PieceBytes piece_bytes(Piece piece, std::size_t dimensions) {
  switch (piece) {
    case Piece::Support: return {site_bytes(dimensions), "sites"};
    case Piece::Axis: return {kPositionBytes, "axis positions"};
    case Piece::Label: return {kLabelCodeBytes, "label codes"};
    case Piece::Correspondence: break;
  }
  return {kPairBytes, "pairs"};
}

// The cap on the bytes read in total.
void check_bytes(std::uint64_t bytes) {
  need(bytes <= kMaxTotalBytes, "X11",
       "the study holds " + std::to_string(bytes) + " bytes of values; gamut/2 reads at most " +
           std::to_string(kMaxTotalBytes),
       "");
}

template <class Masked>
void check_total_bytes(const Study& study, std::uint64_t rows, Masked masked) {
  check_bytes(total_bytes(study, rows, masked));
}

void check_count_of(std::uint64_t n, std::uint64_t want, const std::string& path) {
  need(n == want, "X5",
       path + " holds " + std::to_string(n) + " values and its axes need " + std::to_string(want),
       path);
}

// Reason codes for n values: none, or one per value.
void check_reason_count(std::size_t n_codes, std::size_t n, const std::string& path) {
  need(n_codes == 0 || n_codes == n, "X5",
       path + ": " + std::to_string(n_codes) + " reason codes are given for " +
           std::to_string(n) + " values; there is one per value",
       path);
}

bool has_reasons(const Quantity& q) { return !q.reasons.empty(); }

// --- present values of each element type -------------------------------------
// A present value of a floating type is finite and not netCDF's default
// fill value of that type; an int64 one is not NC_FILL_INT64. Each compares
// in its own type, so nothing is converted to decide it.

bool storable(double v) { return std::isfinite(v) && v != kNetcdfFillDouble; }
bool storable(float v) { return std::isfinite(v) && v != kNetcdfFillFloat; }
bool storable(std::int64_t v) { return v != kNetcdfFillInt64; }

// What a present value of the type of `v` is, for a message.
std::string present_rule(double) {
  return "every present value is finite and not the netCDF default fill value " +
         format_f64(kNetcdfFillDouble);
}
std::string present_rule(float) {
  return "every present float32 value is finite and not the netCDF default float fill value " +
         format_f64(static_cast<double>(kNetcdfFillFloat));
}
std::string present_rule(std::int64_t) {
  return "no int64 value is the netCDF default int64 fill value " + format_i64(kNetcdfFillInt64);
}

// check_value for every element type: the code first, then the value
// against it, a missing floating value NaN of any payload; an integer type
// has no missing value.
template <class T>
void check_typed_value(T v, std::uint8_t code, std::uint64_t index, const std::string& path) {
  if (code == kPresent) {
    if (storable(v)) return;
    throw Error("X8",
                path + ": value " + std::to_string(index) + " is present and is " + shown(v) +
                    "; " + present_rule(v),
                path);
  }
  if (code > kMaxReason) {
    throw Error("X12",
                path + ": value " + std::to_string(index) + " has the reason code " +
                    std::to_string(code) +
                    "; a code is 0 (present), 1 (not observed), 2 (failed), 3 (withheld), "
                    "4 (unspecified) or 5 (not applicable)",
                path);
  }
  if constexpr (std::is_integral<T>::value) {
    throw Error("X12",
                path + ": value " + std::to_string(index) + " is missing (" + reason_name(code) +
                    "); an int64 quantity misses no value, since no integer stands for a "
                    "missing one",
                path);
  } else {
    if (std::isnan(v)) return;
    throw Error("X12",
                path + ": value " + std::to_string(index) + " is missing (" + reason_name(code) +
                    ") and holds " + shown(v) + "; a missing value is NaN",
                path);
  }
}

// check_typed_value for `n` values from `first` on, present when `codes` is
// null. Whether one is missing.
template <class T>
bool check_typed_block(const T* values, const std::uint8_t* codes, std::size_t first, std::size_t n,
                       const std::string& path) {
  bool missing = false;
  for (std::size_t i = 0; i < n; ++i) {
    const std::uint8_t code = codes == nullptr ? kPresent : codes[i];
    check_typed_value(values[i], code, first + i, path);
    missing = missing || code != kPresent;
  }
  return missing;
}

// Of a standard deviation, no value is negative (X7). Missing floats have
// already been checked against their reason codes. isless compares a NaN
// without raising the floating-point flag that a program may trap.
template <class T>
void check_no_negative(const T* values, std::size_t n, const std::string& path) {
  const bool negative = std::any_of(values, values + n, [](T v) { return std::isless(v, 0); });
  need(!negative, "X7", path + ": a standard deviation cannot be negative", path);
}

// --- changing supports -----------------------------------------------------
// Every check reads a structural entry only after the entries it depends on
// are decided, and builds a message only for the entry refused.

std::string count_text(std::uint64_t n) { return std::to_string(n); }

// Offsets `g` dividing `total` stored sites or cells (`counted`, "site" or
// "cell") among `instances` catalog instances: instances + 1 entries, 0
// first, the total last (X13); strictly increasing when every instance
// holds at least one (`strict`), otherwise nondecreasing. `what` names
// them in messages. The count of entries is decided before any is read.
void check_catalog_offsets(const std::vector<std::int64_t>& g, std::size_t instances,
                           std::size_t total, bool strict, const char* what, const char* counted,
                           const std::string& path) {
  const auto most = static_cast<std::int64_t>(total);
  need(g.size() == instances + 1, "X13",
       path + " has " + count_text(g.size()) + " " + what + " offsets for " +
           count_text(instances) + " instances; it has one more than its instances",
       path);
  need(g[0] == 0, "X13", path + ": " + what + " offset 0 is " + format_i64(g[0]) + ", not 0",
       path);
  for (std::size_t k = 0; k < instances; ++k) {
    if ((strict ? g[k + 1] > g[k] : g[k + 1] >= g[k]) && g[k + 1] <= most) continue;
    throw Error("X13",
                path + ": " + what + " offset " + count_text(k + 1) + " is " +
                    format_i64(g[k + 1]) + " after " + format_i64(g[k]) +
                    (strict ? "; the offsets increase strictly to the "
                            : "; the offsets do not decrease and end at the ") +
                    counted + " count " + format_i64(most) +
                    (strict ? std::string(", each instance holding at least one ") + counted +
                                  " or a reason why it has none"
                            : std::string()),
                path);
  }
  need(g[instances] == most, "X13",
       path + ": the last " + what + " offset is " + format_i64(g[instances]) +
           " and the catalog holds " + format_i64(most) + " " + counted + "s",
       path);
}

// The geometry of the changing support `s`: every instance holds a site, or
// says why it has none (X12).
void check_geometry(const Support& s, const std::string& path) {
  const std::size_t instances = s.instance_ids.size();
  check_catalog_offsets(s.geometry, instances, s.site_ids.size(), s.reasons.empty(), "geometry",
                        "site", path);
  if (s.reasons.empty()) return;
  check_reason_count(s.reasons.size(), instances, path);
  bool any = false;
  for (std::size_t k = 0; k < instances; ++k) {
    const std::uint8_t code = s.reasons[k];
    const bool none = s.geometry[k + 1] == s.geometry[k];
    any = any || none;
    if (none ? code != kPresent && code <= kMaxReason : code == kPresent) continue;
    throw Error("X12",
                path + ": instance ID " + format_i64(s.instance_ids[k]) +
                    (none ? " has no sites and the reason code " : " has sites and the reason code ") +
                    std::to_string(code) +
                    (none ? "; the code says why, from 1 (not observed) to 5 (not applicable)"
                          : "; a code other than 0 says why an instance has none"),
                path);
  }
  need(any, "X12",
       path + " has reasons why instances have no sites, and every instance has sites; it then "
              "has no reasons",
       path);
}

// The IDs [first, last) of one instance, sorted into `out`: nonnegative and
// none twice (X7). `what` names them, "site" or "cell".
void sort_instance_ids(Window<std::int64_t>& ids, std::int64_t first, std::int64_t last,
                       const char* what, std::int64_t instance, const std::string& path,
                       std::vector<std::int64_t>& out) {
  const std::size_t n = static_cast<std::size_t>(last - first);
  const std::int64_t* from = ids.at(static_cast<std::size_t>(first), n);
  out.assign(from, from + n);
  std::sort(out.begin(), out.end());
  if (!out.empty() && out.front() < 0) {
    throw Error("X7", path + ": " + what + " ID " + format_i64(out.front()) +
                          " is negative; IDs are nonnegative", path);
  }
  const auto twice = std::adjacent_find(out.begin(), out.end());
  if (twice == out.end()) return;
  throw Error("X7",
              path + ": " + what + " ID " + format_i64(*twice) +
                  " appears more than once in instance ID " + format_i64(instance),
              path);
}

// Site IDs are unique within each instance, which may repeat another's:
// each instance on its own, no scan across instances.
void check_instance_sites(const Support& s, const std::string& path) {
  Window<std::int64_t> ids(s.site_ids);
  std::vector<std::int64_t> sorted_ids;
  for (std::size_t k = 0; k + 1 < s.geometry.size(); ++k) {
    sort_instance_ids(ids, s.geometry[k], s.geometry[k + 1], "site", s.instance_ids[k], path,
                      sorted_ids);
  }
}

// The site or cell count of the instance row `r` selects, its selector
// decided first: a position in the catalog whose valid offsets are
// `boundaries`, nonempty.
std::uint64_t selected_count(const std::vector<std::int64_t>& boundaries,
                             const std::vector<std::int64_t>& selectors, std::size_t r,
                             const std::string& path) {
  const std::int64_t k = selectors[r];
  const std::uint64_t instances = boundaries.size() - 1;
  if (k < 0 || static_cast<std::uint64_t>(k) >= instances) {
    throw Error("X13",
                path + ": selector " + count_text(r) + " is " + format_i64(k) +
                    "; it is the zero-based position of one of the catalog's " +
                    count_text(instances) + " instances",
                path);
  }
  const auto i = static_cast<std::size_t>(k);
  return static_cast<std::uint64_t>(boundaries[i + 1] - boundaries[i]);
}

// The product of two counts, or kMaxCount + 1 when it is more than any
// count can be.
std::uint64_t product(std::uint64_t a, std::uint64_t b) {
  ExtentProduct p;
  p.multiply(a);
  p.multiply(b);
  return p.values();
}

// One of the two row segmentations of a changing support: its sites, by the
// catalog geometry and the row offsets, or its cells, by their instance
// offsets and row offsets. `counted` and `offsets` name them in messages.
struct Segmentation {
  const Array<std::int64_t>* boundaries;
  const Array<std::int64_t>* row_offsets;
  const char* counted;
  const char* offsets;
};

Segmentation site_segmentation(const Support& s) {
  return {&s.geometry, &s.row_offsets, "sites", "row offset"};
}

// `s` has cells.
Segmentation cell_segmentation(const Support& s) {
  return {&s.cells->instance_offsets, &s.cells->row_offsets, "cells", "cell row offset"};
}

// The offsets `boundaries` derive for `selectors`: 0, then each row's
// instance's count added. Every selector is decided and the total bounded
// (X11) before anything is allocated. `what` and `counted` name the
// boundaries and their entries.
std::vector<std::int64_t> derive_offsets(const std::vector<std::int64_t>& boundaries,
                                         const std::vector<std::int64_t>& selectors,
                                         const std::string& path, const char* what,
                                         const char* counted) {
  need(!boundaries.empty(), "X13",
       path + " has no " + what + " offsets; the first is 0", path);
  std::uint64_t total = 0;
  for (std::size_t r = 0; r < selectors.size(); ++r) {
    const std::uint64_t more = selected_count(boundaries, selectors, r, path);
    need(more <= kMaxCount - total, "X11",
         path + " selects more than 2^63 - 1 " + counted + " over its rows", path);
    total += more;
  }
  std::vector<std::int64_t> offsets;
  offsets.reserve(selectors.size() + 1);
  std::uint64_t at = 0;
  offsets.push_back(0);
  for (std::size_t r = 0; r < selectors.size(); ++r) {
    at += selected_count(boundaries, selectors, r, path);
    offsets.push_back(static_cast<std::int64_t>(at));
  }
  return offsets;
}

// The row offsets of `g` for `rows` rows selecting by `selectors`, whose
// catalog offsets are valid: rows + 1 entries, 0 first, each equal to the
// one the selectors derive (X13), a refusal naming the first that differs;
// their total at most kMaxValues (X11).
void check_row_offsets(const Segmentation& g, const std::vector<std::int64_t>& selectors,
                       std::size_t rows, const std::string& path) {
  const std::vector<std::int64_t>& o = *g.row_offsets;
  need(o.size() == rows + 1, "X13",
       path + " has " + count_text(o.size()) + " " + g.offsets + "s for " + count_text(rows) +
           " rows; it has one more than its rows",
       path);
  need(o[0] == 0, "X13", path + ": " + g.offsets + " 0 is " + format_i64(o[0]) + ", not 0",
       path);
  std::uint64_t at = 0;
  for (std::size_t r = 0; r < rows; ++r) {
    at += selected_count(*g.boundaries, selectors, r, path);
    if (o[r + 1] >= 0 && static_cast<std::uint64_t>(o[r + 1]) == at) continue;
    throw Error("X13",
                path + ": " + g.offsets + " " + count_text(r + 1) + " is " +
                    format_i64(o[r + 1]) + "; the " + g.counted +
                    " of the instances its rows select add up to " + count_text(at),
                path);
  }
}

// The sampled sites or cells of the row at position `r` of the changing
// support `s`, from the row offsets of `g`, which bound every read:
// nonnegative, ordered and within the last.
Segment row_segment(const Support& s, const Segmentation& g, std::size_t r) {
  const std::vector<std::int64_t>& o = *g.row_offsets;
  if (o.empty() || r >= o.size() - 1 || o[r] < 0 || o[r + 1] < o[r] ||
      o[r + 1] > o.back()) {
    const std::string path = support_path(s.name);
    throw Error("X13",
                path + " has no valid " + g.offsets + "s for row position " + count_text(r) +
                    "; they are 0, then the cumulative " + g.counted +
                    " of the selected instances",
                path);
  }
  return {static_cast<std::size_t>(o[r]), static_cast<std::size_t>(o[r + 1] - o[r])};
}

// The counts of a changing support apart from its sampled sites: at least
// one site per instance, unless there are `reasons` why some have none, and
// an empty catalog only without rows.
void check_catalog_size(std::uint64_t instances, std::uint64_t sites, std::uint64_t rows,
                        bool reasons, const std::string& path) {
  need(reasons || instances <= sites, "X13",
       path + " has " + count_text(instances) + " instances and " + count_text(sites) +
           " sites; each instance holds at least one, or a reason why it has none",
       path);
  need(rows == 0 || instances > 0, "X13",
       path + " has an empty catalog and " + count_text(rows) +
           " rows; each row selects an instance",
       path);
}

// Room in `study` for one more changing or moving support of `more` bytes,
// within its own limits, selecting instances for `rows` rows: the study's
// rows (X13) and its bytes within the limit (X11).
void check_selecting_room(const Study& study, std::uint64_t rows, std::uint64_t more,
                          const std::string& path) {
  need(rows == study.rows.size(), "X13",
       path + " selects instances for " + count_text(rows) + " rows and the study has " +
           count_text(study.rows.size()),
       path);
  if (study.version != Version::V3_0) return;
  const std::uint64_t held = total_bytes(study, study.rows.size(), has_reasons);
  check_bytes(held);
  need(more <= kMaxTotalBytes - held, "X11",
       "the study holds " + std::to_string(held) + " bytes of values; " + path + " of " +
           std::to_string(more) + " bytes would take it past the " +
           std::to_string(kMaxTotalBytes) + " gamut/2 reads",
       path);
}

const Support& changing_named(const Study& study, const std::string& name) {
  const Support* s = study.find_support(name);
  need(s != nullptr && s->changing(), "",
       quoted(name) + " is not a changing support of the study", "");
  return *s;
}

// The segmentation of the changing support `name` by its sites (Node) or
// its cells (Cell), selecting one instance for each of the study's rows
// from a catalog of matching offsets (X13 otherwise). Throws, with no rule,
// for another association or cells the support lacks. `support` is set to
// the support.
Segmentation selecting(const Study& study, const std::string& name, Association association,
                       const Support*& support) {
  const Support& s = changing_named(study, name);
  const std::string path = support_path(s.name);
  need(s.selectors.size() == study.rows.size() &&
           s.geometry.size() == s.instance_ids.size() + 1,
       "X13", path + " does not select one instance for each of the study's rows", path);
  support = &s;
  if (association == Association::Node) return site_segmentation(s);
  need(association == Association::Cell, "",
       quoted(name) + " is a changing support; its rows segment its sites or its cells only", "");
  need(s.cells.has_value(), "", quoted(name) + " is a changing support without cells", "");
  need(s.cells->instance_offsets.size() == s.instance_ids.size() + 1, "X13",
       path + " does not divide its cells among its instances", path);
  return cell_segmentation(s);
}

// The sampled sites or cells of the row at position `r` of `s` by `g` (as
// `selecting` returns them), checked against the instance it selects
// (X13), whose catalog position is set in `instance`.
Segment selected_segment(const Support& s, const Segmentation& g, std::size_t r,
                         std::size_t& instance, const std::string& path) {
  const std::uint64_t count = selected_count(*g.boundaries, s.selectors, r, path);
  const Segment segment = row_segment(s, g, r);
  if (segment.count != count) {
    throw Error("X13",
                path + ": the " + g.offsets + "s disagree with the instance selected at row " +
                    "position " + count_text(r),
                path);
  }
  instance = static_cast<std::size_t>(s.selectors[r]);
  return segment;
}

// --- moving supports ---------------------------------------------------------

// The first ID that appears more than once among `ids`, refused (X7).
void check_unique(const std::vector<std::int64_t>& ids, const char* what,
                  const std::string& path) {
  const auto twice = repeated(ids);
  need(!twice, "X7",
       twice ? path + ": " + what + " " + format_i64(*twice) + " appears more than once" : "",
       path);
}

// The catalog position row `r` of the moving or changing support `s` takes:
// one of its instances (X13). Positions, never IDs, index the catalog.
std::size_t selected_instance(const Support& s, std::size_t r, const std::string& path) {
  const std::int64_t k = s.selectors[r];
  const std::uint64_t instances = s.instance_ids.size();
  if (k < 0 || static_cast<std::uint64_t>(k) >= instances) {
    throw Error("X13",
                path + ": selector " + count_text(r) + " is " + format_i64(k) +
                    "; it is the zero-based position of one of the catalog's " +
                    count_text(instances) + " instances",
                path);
  }
  return static_cast<std::size_t>(k);
}

// check_support_rows for a moving support: one selector per row, each a
// catalog position (X13).
void check_moving_rows(const Support& s, std::size_t rows, const std::string& path) {
  need(s.selectors.size() == rows, "X13",
       path + " has " + count_text(s.selectors.size()) + " selectors for " + count_text(rows) +
           " rows; each row selects one instance",
       path);
  for (std::size_t r = 0; r < rows; ++r) selected_instance(s, r, path);
}

// --- cells -------------------------------------------------------------------
// Each check reads an entry only after the entries it depends on are
// decided, and builds a message only for the entry refused.

// At least one site reference per cell (X14).
void check_refs_per_cell(std::uint64_t cells, std::uint64_t refs, const std::string& path) {
  need(refs >= cells, "X14",
       path + " has " + count_text(refs) + " cell site references for " + count_text(cells) +
           " cells; each cell refers to at least one site",
       path);
}

// Cells of a changing catalog of `instances` belong to its instances, so
// an empty catalog has none (X13).
void check_catalog_cells(std::uint64_t instances, std::uint64_t cells, const std::string& path) {
  need(instances > 0 || cells == 0, "X13",
       path + " has an empty catalog and " + count_text(cells) +
           " cells; each cell belongs to an instance",
       path);
}

// One type per cell, one offset more than the cells and at least one
// reference per cell (X14).
void check_cell_lengths(std::uint64_t cells, std::uint64_t types, std::uint64_t offsets,
                        std::uint64_t refs, const std::string& path) {
  need(types == cells, "X14",
       path + " has " + count_text(types) + " cell types for " + count_text(cells) +
           " cells; each cell has one",
       path);
  need(offsets == cells + 1, "X14",
       path + " has " + count_text(offsets) + " cell offsets for " + count_text(cells) +
           " cells; it has one more than its cells",
       path);
  check_refs_per_cell(cells, refs, path);
}

// Reads the cells of one collection in order, whether they are in memory or
// not.
struct CellWindows {
  explicit CellWindows(const Cells& c)
      : ids(c.ids), types(c.types), offsets(c.offsets), node_ids(c.node_ids) {}
  Window<std::int64_t> ids;
  Window<std::uint8_t> types;
  Window<std::int64_t> offsets;
  Window<std::int64_t> node_ids;
};

// The cells [first, last) of `c`, whose lengths are decided: their offsets do
// not decrease and stay within the references, each cell holds the sites its
// type has, and each reference is among the sorted site IDs `known` (X14),
// those of the support or of the instance whose ID is `instance`.
// Connectivity is by site ID. Taken in parts, so many cells need no more
// memory than few.
void check_cell_range(const Cells& c, CellWindows& w, std::size_t first, std::size_t last,
                      const std::vector<std::int64_t>& known, const std::int64_t* instance,
                      const std::string& path) {
  const auto refs = static_cast<std::int64_t>(c.node_ids.size());
  const std::size_t kPart = std::size_t(1) << 16;
  for (std::size_t at = first; at < last; at += kPart) {
    const std::size_t n = std::min(kPart, last - at);
    const std::int64_t* ids = w.ids.at(at, n);
    const std::uint8_t* types = w.types.at(at, n);
    const std::int64_t* o = w.offsets.at(at, n + 1);
    need(o[0] >= 0 && o[0] <= refs, "X14",
         path + ": cell offset " + count_text(at) + " is " + format_i64(o[0]) +
             "; the offsets do not decrease and end at the count of site references, " +
             format_i64(refs),
         path);
    for (std::size_t k = 0; k < n; ++k) {
      // Bounded before the difference, which arbitrary values would overflow.
      if (o[k + 1] < o[k] || o[k + 1] > refs) {
        throw Error("X14",
                    path + ": cell offset " + count_text(at + k + 1) + " is " +
                        format_i64(o[k + 1]) + " after " + format_i64(o[k]) +
                        "; the offsets do not decrease and end at the count of site references, " +
                        format_i64(refs),
                    path);
      }
      const int type = static_cast<int>(types[k]);
      const int want = internal::nodes_of_type(type);
      if (want == 0) {
        throw Error("X14", path + ": cell ID " + format_i64(ids[k]) + " has unknown VTK type " +
                               std::to_string(type),
                    path);
      }
      const std::int64_t have = o[k + 1] - o[k];
      // A positive count is exact; a negative one is the least a cell of a
      // variable-size type holds.
      if (want > 0 ? have != want : have < -want) {
        throw Error("X14",
                    path + ": cell ID " + format_i64(ids[k]) + " of type " +
                        std::to_string(type) + " holds " + format_i64(have) +
                        " sites; its type holds " +
                        (want > 0 ? std::to_string(want) : std::to_string(-want) + " or more"),
                    path);
      }
    }
    for (std::size_t k = 0; k < n; ++k) {
      const auto count = static_cast<std::size_t>(o[k + 1] - o[k]);
      const std::int64_t* refs_of = w.node_ids.at(static_cast<std::size_t>(o[k]), count);
      for (std::size_t j = 0; j < count; ++j) {
        if (std::binary_search(known.begin(), known.end(), refs_of[j])) continue;
        throw Error("X14",
                    path + ": cell ID " + format_i64(ids[k]) + " refers to site ID " +
                        format_i64(refs_of[j]) + ", which is not a site of " +
                        (instance ? "its instance ID " + format_i64(*instance)
                                  : std::string("the support")),
                    path);
      }
    }
  }
}

// The ends of the offsets of the cells `c`, whose lengths are decided: 0
// first and the count of the references last (X14).
void check_cell_ends(const Cells& c, CellWindows& w, const std::string& path) {
  const std::size_t cells = c.ids.size();
  const auto refs = static_cast<std::int64_t>(c.node_ids.size());
  const std::int64_t first = w.offsets.at(0);
  need(first == 0, "X14", path + ": cell offset 0 is " + format_i64(first) + ", not 0", path);
  const std::int64_t last = w.offsets.at(cells);
  need(last == refs, "X14",
       path + ": the last cell offset is " + format_i64(last) + " and the cells hold " +
           format_i64(refs) + " site references",
       path);
}

// The cells of the instance at position `k` of the changing support `s`,
// whose catalog and cell geometry are valid: their IDs unique in it, and
// each cell referring to the sites of its own instance alone.
void check_cells_of(const Support& s, const Cells& c, CellWindows& w,
                    Window<std::int64_t>& sites, std::size_t k, const std::string& path,
                    std::vector<std::int64_t>& scratch) {
  const std::int64_t instance = s.instance_ids[k];
  const std::int64_t first = c.instance_offsets[k], last = c.instance_offsets[k + 1];
  sort_instance_ids(w.ids, first, last, "cell", instance, path, scratch);
  sort_instance_ids(sites, s.geometry[k], s.geometry[k + 1], "site", instance, path, scratch);
  check_cell_range(c, w, static_cast<std::size_t>(first), static_cast<std::size_t>(last), scratch,
                   &instance, path);
}

// An instance without sites has no cells either.
void need_sites_for_cells(const Support& s, const Cells& c, const std::string& path) {
  for (std::size_t k = 0; !s.reasons.empty() && k < s.instance_ids.size(); ++k) {
    need(s.geometry[k] != s.geometry[k + 1] || c.instance_offsets[k] == c.instance_offsets[k + 1], "X14",
         path + ": instance ID " + format_i64(s.instance_ids[k]) + " has cells and no sites", path);
  }
}

// The cells `c` of the changing support `s`, its catalog valid, as
// check_cells describes them.
void check_changing_cells(const Support& s, const Cells& c, const std::string& path) {
  check_changing_cell_counts(s, {c.ids.size(), c.types.size(), c.offsets.size(),
                                 c.node_ids.size(), c.instance_offsets.size()},
                             path);
  const std::size_t instances = s.instance_ids.size();
  check_catalog_offsets(c.instance_offsets, instances, c.ids.size(), false, "cell geometry",
                        "cell", path);
  need_sites_for_cells(s, c, path);
  CellWindows w(c);
  Window<std::int64_t> sites(s.site_ids);
  std::vector<std::int64_t> scratch;
  for (std::size_t k = 0; k < instances; ++k) check_cells_of(s, c, w, sites, k, path, scratch);
  check_cell_ends(c, w, path);
}

}  // namespace

void check_changing_cell_counts(const Support& s, const ChangingCellCounts& c,
                                const std::string& path) {
  need(s.changing(), "", path + " is a " + support_kind_name(s) + " support, not a changing one",
       path);
  check_cell_lengths(c.cells, c.types, c.offsets, c.refs, path);
  const std::uint64_t instances = s.instance_ids.size();
  need(c.instance_offsets == instances + 1, "X13",
       path + " has " + count_text(c.instance_offsets) + " cell geometry offsets for " +
           count_text(instances) + " instances; it has one more than its instances",
       path);
  check_catalog_cells(instances, c.cells, path);
}

void check_cells(const Support& s, const Cells& c, const std::string& path) {
  if (s.changing()) {
    check_changing_cells(s, c, path);
    return;
  }
  check_cell_counts(c.ids.size(), c.types.size(), c.offsets.size(), c.node_ids.size(), path);
  need(c.instance_offsets.empty() && c.row_offsets.empty(), "X14",
       path + " is a " + support_kind_name(s) +
           " support, whose cells are the same in every row; they have no instance or row "
           "offsets",
       path);
  check_nonnegative(c.ids, path + ": cell ID", path);
  check_unique(c.ids, "cell ID", path);
  CellWindows w(c);
  check_cell_range(c, w, 0, c.ids.size(), sorted(s.site_ids), nullptr, path);
  check_cell_ends(c, w, path);
}

void check_cell_geometry(const Support& s) {
  check_catalog_offsets(s.cells->instance_offsets, s.instance_ids.size(), s.cells->ids.size(),
                        false, "cell geometry", "cell", support_path(s.name));
  need_sites_for_cells(s, *s.cells, support_path(s.name));
}

void check_instance(const Support& s, std::size_t k) {
  const std::string path = support_path(s.name);
  Window<std::int64_t> sites(s.site_ids);
  std::vector<std::int64_t> scratch;
  sort_instance_ids(sites, s.geometry[k], s.geometry[k + 1], "site", s.instance_ids[k], path,
                    scratch);
}

void check_instance_cells(const Support& s, std::size_t k) {
  CellWindows w(*s.cells);
  Window<std::int64_t> sites(s.site_ids);
  std::vector<std::int64_t> scratch;
  check_cells_of(s, *s.cells, w, sites, k, support_path(s.name), scratch);
  check_cell_ends(*s.cells, w, support_path(s.name));   // the first instance starts there
}

void check_category(const std::string& text, const std::string& path) {
  need(!text.empty() && text.size() <= kMaxEntryBytes, "X3",
       path + ": a category is 1 to " + std::to_string(kMaxEntryBytes) + " bytes", path);
  need(plain_text(text), "X3",
       path + ": the category " + quoted(text) + " is not UTF-8 text without control characters",
       path);
}

namespace {

// --- labels ------------------------------------------------------------------

// The entries of a label axis or a label's dictionary: each 1 to
// kMaxEntryBytes bytes of UTF-8 without control characters (X3), none twice
// (X7), as a category table holds them. What gamut_labels asks beyond that
// is check_unmarked's.
void check_label_list(const std::vector<std::string>& labels, const std::string& path) {
  for (const std::string& label : labels) check_category(label, path);
  std::vector<std::string> order = labels;
  std::sort(order.begin(), order.end());
  const auto twice = std::adjacent_find(order.begin(), order.end());
  need(twice == order.end(), "X7",
       twice == order.end() ? std::string()
                            : path + ": the label " + quoted(*twice) + " appears more than once",
       path);
}

// The stored width of a label's codes, int32 or int64 (X2); `what` names
// the label, as "a row label".
void check_code_dtype(DType dtype, const std::string& path, const char* what) {
  need(dtype == DType::Int32 || dtype == DType::Int64, "X2",
       path + " stores its codes as " + dtype_name(dtype) + "; " + what +
           "'s codes are int32 or int64",
       path);
}

// The `count` codes from position `first` on, each a zero-based position
// among `n` categories (X7); `position` names what the codes are indexed by:
// "row", "site" or "cell".
void check_codes_in(const std::int64_t* codes, std::size_t first, std::size_t count,
                    std::size_t n, const std::string& path, const char* position) {
  const auto most = static_cast<std::int64_t>(n);
  for (std::size_t k = 0; k < count; ++k) {
    const std::int64_t c = codes[k];
    if (c >= 0 && c < most) continue;
    throw Error("X7",
                path + ": the code at " + position + " position " + std::to_string(first + k) +
                    " is " +
                    format_i64(c) + "; a code is the zero-based position of one of its " +
                    std::to_string(n) + " categories",
                path);
  }
}

// Raw codes, IDs with no dictionary: each representable in `dtype` (X4) and
// not netCDF's default fill value of it (X8). Any other value is legal.
void check_raw_codes(const std::int64_t* codes, std::size_t first, std::size_t count, DType dtype,
                     const std::string& path, const char* position) {
  const bool narrow = dtype == DType::Int32;
  const std::int64_t fill = narrow ? std::int64_t(kNetcdfFillInt32) : kNetcdfFillInt64;
  for (std::size_t k = 0; k < count; ++k) {
    const std::int64_t c = codes[k];
    if (narrow && (c < std::numeric_limits<std::int32_t>::min() ||
                   c > std::numeric_limits<std::int32_t>::max())) {
      throw Error("X4",
                  path + ": the code at " + position + " position " + std::to_string(first + k) +
                      " is " + format_i64(c) + ", which int32 does not hold; declare int64 codes",
                  path);
    }
    if (c != fill) continue;
    throw Error("X8",
                path + ": the code at " + position + " position " + std::to_string(first + k) + " is " +
                    format_i64(c) + ", the netCDF default " + (narrow ? "int" : "int64") +
                    " fill value, which no stored code equals",
                path);
  }
}

// A caller's string in a message: quoted when it is short enough to be a
// name, never echoed whole when it may be long.
std::string named_text(const std::string& s) {
  return s.size() <= kMaxNameBytes ? quoted(s) : "a string of " + std::to_string(s.size()) + " bytes";
}

// `group`, the link `what` at `path`, names a row label of `study` whose
// role is "group" (X3).
void check_group(const Study& study, const std::string& group, const std::string& what,
                 const std::string& path) {
  const RowLabel* l = study.find_label(group);
  need(l != nullptr, "X3",
       what + " names " + named_text(group) + ", which is not a row label of the study", path);
  need(l->role == kGroupRole, "X3",
       what + " names " + quoted(group) + ", a row label of the role " + quoted(l->role) +
           "; it names a label of the role \"group\"",
       path);
}

// A run group stands only on a time input.
void check_run_group_on(const Quantity& q, const std::string& role) {
  const std::string path = quantity_path(q.name);
  need(role == kTimeRole, "X2",
       path + " has a run group and " +
           (role.empty() ? std::string("declares no role") : "the role " + named_text(role)) +
           "; a run group belongs to a time input, a scalar quantity of the role \"time\". Clear "
           "the run group before changing the role",
       path);
}

// `l`, in `study` or joining it, is not a second status label (X2).
void check_second_status(const Study& study, const RowLabel& l) {
  if (l.role != kStatusRole) return;
  for (const RowLabel& other : study.labels) {
    if (&other == &l || other.role != kStatusRole) continue;
    throw Error("X2",
                label_path(l.name) + " and " + label_path(other.name) +
                    " are both status labels; a study holds at most one",
                label_path(l.name));
  }
}

// The group of the moving or changing support `s`, which with its row label
// is valid apart from it: a group label (X3); each instance ID a code of it,
// and each row's instance the one whose ID is the row's code (X13). Only the
// rows are compared: a code no row has needs no instance, an instance no row
// takes is allowed, and the catalog's order is its own. One rule for both
// kinds; a fixed support has no catalog and names no group (check_support).
void check_selecting_group(const Study& study, const Support& s) {
  if (!s.selecting() || !s.group) return;
  const std::string path = support_path(s.name);
  check_group(study, *s.group, path + ": the group", path);
  const RowLabel& l = *study.find_label(*s.group);
  const auto codes = static_cast<std::int64_t>(l.categories.size());
  for (const std::int64_t id : s.instance_ids) {
    if (id >= 0 && id < codes) continue;
    throw Error("X13",
                path + ": instance ID " + format_i64(id) + " is not a code of its group " +
                    quoted(l.name) + ", whose dictionary holds " +
                    std::to_string(l.categories.size()) + " categories",
                path);
  }
  need(l.codes.size() == s.selectors.size(), "X13",
       path + " selects instances for " + count_text(s.selectors.size()) +
           " rows and its group " + quoted(l.name) + " codes " + count_text(l.codes.size()),
       path);
  for (std::size_t r = 0; r < l.codes.size(); ++r) {
    const std::int64_t id = s.instance_ids[selected_instance(s, r, path)];
    if (id == l.codes[r]) continue;
    throw Error("X13",
                path + ": row position " + count_text(r) + " selects instance ID " +
                    format_i64(id) + " and its group " + quoted(l.name) + " gives it the code " +
                    format_i64(l.codes[r]) + "; a grouped row selects the instance of its code",
                path);
  }
}

// The method of an uncertainty: 1 to kMaxMethodBytes bytes of UTF-8 without
// NUL, on one line (X3).
void check_method(const std::string& method, const std::string& path) {
  need(method.size() <= kMaxMethodBytes && internal::valid_utf8(method) &&
           method.find_first_of("\r\n") == std::string::npos,
       "X3",
       path + ": the method is 1 to " + std::to_string(kMaxMethodBytes) +
           " bytes of UTF-8 without NUL, on one line",
       path);
}

// The quantity `name` of `study`, to change.
Quantity& quantity_named(Study& study, const std::string& name) {
  for (Quantity& q : study.quantities) {
    if (q.name == name) return q;
  }
  throw Error("", "the study has no quantity " + named_text(name));
}

}  // namespace

const Support* Study::find_support(const std::string& name) const {
  return find_named(supports, name);
}

const Axis* Study::find_axis(const std::string& name) const { return find_named(axes, name); }

const Quantity* Study::find_quantity(const std::string& name) const {
  return find_named(quantities, name);
}

const Correspondence* Study::find_correspondence(const std::string& name) const {
  return find_named(correspondences, name);
}

const RowLabel* Study::find_label(const std::string& name) const {
  return find_named(labels, name);
}

const MeshLabel* Study::find_mesh_label(const std::string& name) const {
  return find_named(mesh_labels, name);
}

const Frame* Study::find_frame(const std::string& name) const { return find_named(frames, name); }

QuantityValues QuantityValues::none(DType dtype) {
  switch (dtype) {
    case DType::Float64: return QuantityValues(Float64());
    case DType::Float32: return QuantityValues(Float32());
    case DType::Int64: return QuantityValues(Int64());
    default: break;
  }
  throw Error("", std::string("a quantity holds float64, float32 or int64 values, not ") +
                      dtype_name(dtype));
}

DType QuantityValues::dtype() const {
  return visit([](const auto& v) {
    return value_dtype<typename std::decay_t<decltype(v)>::value_type>();
  });
}

bool same_bits(const QuantityValues& a, const QuantityValues& b) {
  return a.visit([&](const auto& x) {
    using T = typename std::decay_t<decltype(x)>::value_type;
    const Array<T>* y = b.as<T>();
    return y != nullptr && same_bits(x, *y);
  });
}

std::size_t QuantityValues::size() const {
  return visit([](const auto& v) { return v.size(); });
}

const Array<double>& float64_values(const Quantity& q, const std::string& call) {
  const Array<double>* v = q.values.as<double>();
  if (v != nullptr) return *v;
  throw Error("", quoted(q.name) + " holds " + dtype_name(q.values.dtype()) + " values; " + call +
                      " reads float64 values only and converts none");
}

std::string support_path(const std::string& name) { return "support/" + name; }
std::string axis_path(const std::string& name) { return "axis/" + name; }
std::string quantity_description(const Quantity& q) {
  if (q.association == Association::Constant) return "a constant";
  std::string out =
      q.association == Association::Node   ? "a node quantity on " + quoted(q.support)
      : q.association == Association::Cell ? "a cell quantity on " + quoted(q.support)
                                           : std::string(q.axes.empty() ? "a scalar quantity"
                                                                        : "an array quantity");
  if (!q.axes.empty()) out += " with the fixed axes " + quoted(join_names(q.axes));
  return out;
}

std::string quantity_path(const std::string& name) { return "quantity/" + name; }
std::string correspondence_path(const std::string& name) { return "correspondence/" + name; }
std::string label_path(const std::string& name) { return "label/" + name; }
std::string mesh_label_path(const std::string& name) { return "mesh_label/" + name; }
std::string frame_path(const std::string& name) { return "frame/" + name; }
const char kGeneralisationGroupPath[] = "generalisation_group";

std::string join_names(const std::vector<std::string>& names) {
  std::string out;
  for (std::size_t k = 0; k < names.size(); ++k) {
    if (k > 0) out += kNameSeparator;
    out += names[k];
  }
  return out;
}

std::vector<std::string> split_names(const std::string& joined) {
  std::vector<std::string> out;
  if (joined.empty()) return out;
  std::size_t from = 0;
  for (;;) {
    const std::size_t at = joined.find(kNameSeparator, from);
    out.push_back(joined.substr(from, at == std::string::npos ? std::string::npos : at - from));
    if (at == std::string::npos) return out;
    from = at + 1;
  }
}

void ExtentProduct::multiply(std::uint64_t extent) {
  if (extent == 0) {
    zero_ = true;
    return;
  }
  const std::uint64_t over = kMaxCount + 1;
  // nonzero_ <= over / extent, so the product is at most over.
  nonzero_ = nonzero_ > over / extent ? over : nonzero_ * extent;
}

ExtentProduct QuantityShape::trailing(std::size_t from) const {
  ExtentProduct p;
  for (std::size_t d = from; d < dims.size(); ++d) p.multiply(dims[d].extent);
  return p;
}

const char* reason_name(std::uint8_t code) {
  switch (code) {
    case kNotObserved: return "not observed";
    case kFailed: return "failed";
    case kWithheld: return "withheld";
    case kUnspecified: return "unspecified";
    case kNotApplicable: return "not applicable";
    default: return "unknown";
  }
}

const char* support_kind_name(const Support& s) {
  switch (s.kind) {
    case SupportKind::Changing: return "changing";
    case SupportKind::Moving: return "moving";
    case SupportKind::PositionFields: return "position-field";
    default: return "fixed";
  }
}

ChangingCounts changing_counts(const Support& s) {
  const std::string path = support_path(s.name);
  need(s.changing(), "", path + " is a " + support_kind_name(s) + " support", path);
  const auto last = [&](const std::optional<std::uint64_t>& declared,
                        const Array<std::int64_t>& offsets, const char* what) {
    if (declared) return *declared;
    need(!offsets.empty() && offsets.back() >= 0, "X13", path + " has no last " + what, path);
    return static_cast<std::uint64_t>(offsets.back());
  };
  ChangingCounts c;
  c.instances = s.instance_ids.size();
  c.sites = s.site_ids.size();
  c.rows = s.selectors.size();
  c.samples = last(s.declared_samples, s.row_offsets,
                   "row offset, the count of the sites its rows select");
  c.dimensions = s.dimensions;
  c.reasons = !s.reasons.empty();
  if (!s.cells) return c;
  c.has_cells = true;
  c.cells = s.cells->ids.size();
  c.cell_refs = s.cells->node_ids.size();
  c.cell_samples = last(s.declared_cell_samples, s.cells->row_offsets,
                        "cell row offset, the count of the cells its rows select");
  return c;
}

void check_changing_counts(const ChangingCounts& c, const std::string& path) {
  check_catalog_size(c.instances, c.sites, c.rows, c.reasons, path);
  check_dimensions(c.dimensions, path);
  // Each row selects one instance, of at least one site and at most the
  // sites the others leave, or with reasons of none to all.
  const std::uint64_t largest =
      c.instances == 0 ? 0 : c.reasons ? c.sites : c.sites - c.instances + 1;
  need((c.reasons || c.samples >= c.rows) && c.samples <= product(c.rows, largest), "X13",
       path + ": " + count_text(c.rows) + " rows cannot select " + count_text(c.samples) +
           " sites from " + count_text(c.instances) + " instances of " + count_text(c.sites) +
           " sites",
       path);
  if (!c.has_cells) {
    need(c.cells == 0 && c.cell_refs == 0 && c.cell_samples == 0, "X14",
         path + " counts cells and has no cell collection", path);
    return;
  }
  check_refs_per_cell(c.cells, c.cell_refs, path);
  check_catalog_cells(c.instances, c.cells, path);
  need(c.cell_samples <= product(c.rows, c.cells), "X13",
       path + ": " + count_text(c.rows) + " rows cannot select " + count_text(c.cell_samples) +
           " cells from a catalog of " + count_text(c.cells),
       path);
}

MovingCounts moving_counts(const Support& s) {
  const std::string path = support_path(s.name);
  need(s.moving(), "", path + " is a " + support_kind_name(s) + " support, not a moving one",
       path);
  return {s.instance_ids.size(), s.site_ids.size(), s.selectors.size(), s.points.size(),
          s.dimensions};
}

void check_moving_counts(const MovingCounts& c, const std::string& path) {
  check_dimensions(c.dimensions, path);
  // The positions as one array, bounded as a quantity's extents are.
  ExtentProduct positions;
  positions.multiply(c.instances);
  positions.multiply(c.sites);
  positions.multiply(c.dimensions);
  need(positions.fits(kLatest), "X11",
       path + ": its positions [instances, sites, dimensions] have nonzero extents multiplying "
              "to more than 2^63 - 1",
       path);
  need(c.sites >= 1, "X13", path + " has no sites; a moving support has at least one", path);
  need(c.rows == 0 || c.instances > 0, "X13",
       path + " has an empty catalog and " + count_text(c.rows) +
           " rows; each row selects an instance",
       path);
  need(c.values == positions.values(), "X5",
       path + " has " + count_text(c.values) + " coordinates for " + count_text(c.instances) +
           " instances of " + count_text(c.sites) + " sites; each site has " +
           count_text(c.dimensions) + " in each instance",
       path);
}

QuantityShape shape_of(const Study& study, const Quantity& q, std::uint64_t rows) {
  return shape_with(study, q, rows, nullptr);
}

QuantityShape shape_of(const Study& study, const Quantity& q, std::uint64_t rows,
                       const ChangingPlan& plan) {
  return shape_with(study, q, rows, &plan);
}

QuantityShape shape_of(const Study& study, const Quantity& q) {
  return shape_of(study, q, study.rows.size());
}

bool on_changing_support(const Study& study, const Quantity& q) {
  if (q.association != Association::Node && q.association != Association::Cell) return false;
  const Support* s = study.find_support(q.support);
  return s != nullptr && s->changing();
}

void check_fixed(const Support& s, const std::string& what) {
  need(!s.changing(), "",
       quoted(s.name) + " is a changing support, each row selecting its own sites; " + what +
           " describes a fixed support only",
       "");
  need(!s.moving(), "",
       quoted(s.name) + " is a moving support, each row selecting its sites' positions; " +
           what + " describes a fixed support only",
       "");
  need(!s.position_fields(), "",
       quoted(s.name) + " is a position-field support, whose sites have other positions in each "
           "row; " + what + " describes a fixed support only",
       "");
}

void check_fixed(const Study& study, const Quantity& q, const std::string& what) {
  if (!on_changing_support(study, q)) return;
  const char* reader = q.association == Association::Cell ? "gamut_exchange_changing_cell_block"
                       : q.values.dtype() == DType::Float64 ? "gamut_exchange_changing_block"
                                                           : "gamut_exchange_typed_block";
  throw Error("", quoted(q.name) + " is on the changing support " + quoted(q.support) + ". " +
                      what + " requires the same sites or cells in every row. Use " + reader +
                      " for the samples and each row's instance ID and offsets",
              "");
}

void check_changing(const Study& study, const Quantity& q, const std::string& support,
                    Association expected) {
  need(on_changing_support(study, q), "",
       quoted(q.name) + " is " + quantity_description(q) +
           ". Use gamut_exchange_quantity_info and gamut_exchange_quantity_dimension "
           "to select a reader", "");
  // Equal counts never make packed cells sites, or sites cells.
  const auto kind = [](Association a) { return a == Association::Cell ? "cell" : "node"; };
  need(q.association == expected, "",
       quoted(q.name) + " is a " + kind(q.association) + " quantity on the changing support " +
           quoted(q.support) + ", packed by its " + kind(q.association) +
           " row offsets; this reader segments " + kind(expected) + " quantities only",
       "");
  need(q.support == support, "",
       quoted(q.name) + " is on the changing support " + quoted(q.support) + ", not " +
           quoted(support) + "; its samples are split only by its own support's rows",
       "");
}

Segment instance_sites(const Support& s, std::size_t k) {
  if (!s.changing() || s.geometry.empty() || k >= s.geometry.size() - 1) {
    throw Error("", quoted(s.name) + " has no instance at position " + count_text(k), "");
  }
  return {static_cast<std::size_t>(s.geometry[k]),
          static_cast<std::size_t>(s.geometry[k + 1] - s.geometry[k])};
}

Segment instance_cells(const Support& s, std::size_t k) {
  const Array<std::int64_t>* g =
      s.changing() && s.cells ? &s.cells->instance_offsets : nullptr;
  if (g == nullptr || g->empty() || k >= g->size() - 1) {
    throw Error("", quoted(s.name) + " has no cells of an instance at position " + count_text(k),
                "");
  }
  return {static_cast<std::size_t>((*g)[k]), static_cast<std::size_t>((*g)[k + 1] - (*g)[k])};
}

std::vector<std::int64_t> derive_row_offsets(const std::vector<std::int64_t>& geometry,
                                             const std::vector<std::int64_t>& selectors,
                                             const std::string& path) {
  return derive_offsets(geometry, selectors, path, "geometry", "sites");
}

std::vector<std::int64_t> derive_cell_row_offsets(
    const std::vector<std::int64_t>& instance_offsets,
    const std::vector<std::int64_t>& selectors, const std::string& path) {
  return derive_offsets(instance_offsets, selectors, path, "cell geometry", "cells");
}

Support changing_support(std::string name, std::string units,
                         std::vector<std::int64_t> instance_ids,
                         std::vector<std::int64_t> geometry, std::vector<std::int64_t> site_ids,
                         std::vector<double> points, std::vector<std::int64_t> selectors,
                         std::size_t dimensions, std::optional<std::string> group) {
  Support s;
  s.name = std::move(name);
  s.units = std::move(units);
  s.kind = SupportKind::Changing;
  s.dimensions = dimensions;
  s.instance_ids = std::move(instance_ids);
  s.geometry = std::move(geometry);
  s.site_ids = std::move(site_ids);
  s.points = std::move(points);
  s.selectors = std::move(selectors);
  // Its spelling is check_support's, what it names check_links'.
  s.group = std::move(group);
  // The catalog is decided before the selectors index it.
  check_support(s);
  s.row_offsets = derive_row_offsets(s.geometry, s.selectors, support_path(s.name));
  check_support_rows(s, s.selectors.size());
  return s;
}

SupportSelection select_support(const Study& study, const std::string& support,
                                const std::vector<std::int64_t>& row_ids,
                                Association association) {
  const Support* found = nullptr;
  const Segmentation g = selecting(study, support, association, found);
  const Support& s = *found;
  const std::string path = support_path(s.name);
  SupportSelection out;
  out.rows = row_positions(study, row_ids, "", "the study");
  out.instances.reserve(out.rows.size());
  out.instance_ids.reserve(out.rows.size());
  out.row_offsets.reserve(out.rows.size() + 1);
  out.row_offsets.push_back(0);
  std::uint64_t at = 0;
  for (const std::size_t r : out.rows) {
    std::size_t k = 0;
    // Within the support's own sampled sites or cells, each row taken once.
    at += selected_segment(s, g, r, k, path).count;
    out.instances.push_back(k);
    out.instance_ids.push_back(s.instance_ids[k]);
    out.row_offsets.push_back(static_cast<std::int64_t>(at));
  }
  return out;
}

std::vector<std::size_t> row_positions(const Study& study, const std::vector<std::int64_t>& ids,
                                       const char* rule, const std::string& whose) {
  // Sort positions into the request. Both scratch and result are flat,
  // proportional to the requested rows, even for a full permutation.
  std::vector<std::size_t> index(ids.size());
  std::iota(index.begin(), index.end(), std::size_t{0});
  std::sort(index.begin(), index.end(),
            [&](std::size_t a, std::size_t b) { return ids[a] < ids[b]; });
  for (std::size_t i = 1; i < index.size(); ++i) {
    if (ids[index[i - 1]] == ids[index[i]]) {
      throw Error(rule, "row ID " + format_i64(ids[index[i]]) + " is requested more than once",
                  "row");
    }
  }
  const std::size_t missing = study.rows.size();
  std::vector<std::size_t> out(ids.size(), missing);
  std::size_t left = ids.size();
  for (std::size_t r = 0; r < study.rows.size() && left != 0; ++r) {
    const auto id = study.rows[r];
    const auto found = std::lower_bound(index.begin(), index.end(), id,
                                        [&](std::size_t i, std::int64_t v) { return ids[i] < v; });
    if (found == index.end() || ids[*found] != id) continue;
    out[*found] = r;
    --left;
  }
  if (left != 0) {
    for (std::size_t i : index) {
      if (out[i] == missing) {
        throw Error(rule, "row ID " + format_i64(ids[i]) + " is not a row of " + whose, "row");
      }
    }
  }
  return out;
}

Block select_block(const Study& study, const Quantity& q, const std::vector<std::int64_t>& row_ids,
                   const std::vector<Span>& spans) {
  // Every other quantity has a first dimension, of rows or samples.
  need(q.association != Association::Constant, "",
       quoted(q.name) + " is a constant, one value without rows; a block selects rows. "
                        "gamut_exchange_quantity_typed_values reads its value",
       "");
  const QuantityShape whole = shape_of(study, q);
  const std::size_t rank = whole.dims.size();
  Block b;
  b.shape.dims = whole.dims;
  b.start.assign(rank, 0);
  // Exact whenever the block holds a value: every extent is then nonzero
  // and their product is the quantity's, within kMaxValues.
  for (std::size_t d = 0; d < rank; ++d) b.stride.push_back(whole.trailing(d + 1).values());
  std::vector<bool> given(rank, false);
  for (const Span& s : spans) {
    std::size_t d = 0;
    while (d < rank && whole.dims[d].name != s.dimension) ++d;
    need(d < rank, "", quoted(q.name) + " has no dimension " + quoted(s.dimension), "");
    const Dimension& dim = whole.dims[d];
    need(dim.role != DimensionRole::Row, "",
         "rows are selected by their IDs, never by a span of positions", "");
    const bool cells = dim.role == DimensionRole::CellSamples;
    need(dim.role != DimensionRole::Samples && !cells, "",
         std::string(cells ? "the cells" : "the sites") + " of the changing support " +
             quoted(dim.name) + " vary by row; rows are selected by their IDs, each with all its " +
             (cells ? "cells, never by a span of cells" : "sites, never by a span of sites"),
         "");
    need(!given[d], "", "the dimension " + quoted(dim.name) + " is spanned more than once", "");
    need(s.start >= 0 && s.count >= 0, "",
         "the span of " + quoted(dim.name) + " has a negative start or count", "");
    const std::uint64_t start = static_cast<std::uint64_t>(s.start);
    const std::uint64_t count = static_cast<std::uint64_t>(s.count);
    need(start <= dim.extent && count <= dim.extent - start, "",
         "the span of " + format_i64(s.count) + " positions from position " +
             format_i64(s.start) + " passes the extent " + std::to_string(dim.extent) + " of " +
             quoted(dim.name),
         "");
    given[d] = true;
    b.start[d] = start;
    b.shape.dims[d].extent = count;
  }
  auto positions = row_positions(study, row_ids, "", "the study");
  const DimensionRole first = whole.dims[0].role;
  if (first == DimensionRole::Samples || first == DimensionRole::CellSamples) {
    // Each row's whole segment, in the caller's order: the selected
    // sampled sites or cells are at most the support's, each row taken
    // once. A row whose instance has no cell has an empty segment.
    const Support* found = nullptr;
    const Segmentation g = selecting(
        study, q.support,
        first == DimensionRole::CellSamples ? Association::Cell : Association::Node, found);
    const Support& s = *found;
    const std::string path = support_path(s.name);
    b.packed = true;
    b.segments.reserve(positions.size());
    b.instance_ids.reserve(positions.size());
    std::uint64_t samples = 0;
    for (const std::size_t r : positions) {
      std::size_t k = 0;
      b.segments.push_back(selected_segment(s, g, r, k, path));
      b.instance_ids.push_back(s.instance_ids[k]);
      samples += b.segments.back().count;
    }
    b.shape.dims[0].extent = samples;
    b.rows = std::move(positions);
  } else {
    b.rows = std::move(positions);
    b.shape.dims[0].extent = b.rows.size();
  }
  b.whole_tail = true;
  for (std::size_t d = 1; d < rank; ++d) {
    b.whole_tail = b.whole_tail && b.shape.dims[d].extent == whole.dims[d].extent;
  }
  for (const Dimension& d : b.shape.dims) b.shape.size.multiply(d.extent);
  return b;
}

bool operator==(const Relation& a, const Relation& b) {
  const bool same_q =
      a.q.has_value() == b.q.has_value() &&
      (!a.q || (*a.q == *b.q && std::signbit(*a.q) == std::signbit(*b.q)));
  return a.of == b.of && a.statistic == b.statistic && a.method == b.method &&
         a.with_respect_to == b.with_respect_to && same_q;
}

bool operator==(const Binding& a, const Binding& b) {
  return a.type == b.type && a.inputs == b.inputs && a.outputs == b.outputs;
}

bool operator==(const Attribution& a, const Attribution& b) {
  return a.model_id == b.model_id && a.model_revision == b.model_revision &&
         a.query_id == b.query_id && a.query_revision == b.query_revision &&
         a.model_version_id == b.model_version_id && a.query_version_id == b.query_version_id &&
         a.operations == b.operations;
}

// The message is built only for the value refused.
void check_numbers(const Array<double>& values, const std::string& what,
                   const std::string& path) {
  values.each_block([&](std::size_t first, const double* block, std::size_t n) {
    check_numbers(block, first, n, what, path);
  });
}

void check_numbers(const double* values, std::size_t first, std::size_t n, const std::string& what,
                   const std::string& path) {
  for (std::size_t i = 0; i < n; ++i) {
    const double v = values[i];
    if (std::isfinite(v) && v != kNetcdfFillDouble) continue;
    throw Error("X8",
                path + ": " + what + " " + std::to_string(first + i) + " is " + format_f64(v) +
                    "; every value is finite and not the netCDF default fill value " +
                    format_f64(kNetcdfFillDouble),
                path);
  }
}

void check_name(const std::string& name, const std::string& path) {
  need(!name.empty() && name.size() <= kMaxNameBytes, "X3",
       "a name is 1 to " + std::to_string(kMaxNameBytes) + " bytes", path);
  need(internal::legal_netcdf_name(name), "X3",
       quoted(name) + " is not a legal name; " + internal::kLegalName, path);
  need(!internal::reserved_name(name) && name != "row", "X3",
       quoted(name) + " is reserved: row and names beginning gamut_ belong to the layout",
       path);
}

void check_units(const std::string& units, const std::string& path) {
  need(!units.empty(), "X9", path + " has no units; every support and quantity has them", path);
  need(units.size() <= kMaxUnitsBytes, "X9",
       path + ": units are at most " + std::to_string(kMaxUnitsBytes) + " bytes", path);
  need(internal::valid_utf8(units), "X9", path + ": the units are not valid UTF-8", path);
  need(units_parse(units), "X9",
       path + ": the units " + quoted(units) +
           " do not parse by the grammar of gamut/1 section 13 (1 for dimensionless)",
       path);
}

void require_model_identity(const Metadata& m) {
  need(m.file_id && m.revision, "M5", "a model requires a file_id and a revision", "file_id");
}

std::optional<std::string> MarkingChoice::resolve(const std::string& first, const std::optional<std::string>& a,
                                                  const std::string& second, const std::optional<std::string>& b,
                                                  const char* rule) const {
  if (!given()) {
    need(a == b, rule, "the inputs have different markings. Give the output marking or choose a marked input",
         "marking");
    return a;
  }
  need(!(value && from), rule, "choose just one way to set the marking. Give it directly or select a marked input", "marking");
  if (from) {
    need(*from == first || *from == second, rule, "take the marking from " + quoted(first) + " or " + quoted(second), "marking");
  }
  const auto& selected = value ? value : (*from == first ? a : b);
  need(selected.has_value(), rule, "the selected file has no marking to take", "marking");
  need(selected->find_first_not_of(" \t\r\n\v\f") != std::string::npos, rule,
       "give a nonblank marking. A marking cannot be removed", "marking");
  check_text(selected, "marking", kMaxTextBytes);
  return selected;
}

void check_metadata(const Metadata& m, Version version) {
  check_text(m.file_id, "file_id", kMaxFileIdBytes);
  check_text(m.note, "note", kMaxTextBytes);
  check_text(m.marking, "marking", kMaxTextBytes);
  check_text(m.title, "title", kMaxTextBytes);
  check_text(m.license, "license", kMaxTextBytes);
  check_text(m.source, "source", kMaxTextBytes);
  // The longer name takes another eight bytes in a compact HDF5 header.
  check_text(m.references, "references", kMaxTextBytes - 8);
  if (m.revision) {
    need(*m.revision >= 1, "X10", "revision " + format_i64(*m.revision) + " is below 1",
         "revision");
    need(m.file_id.has_value(), "X10", "a revision needs the file_id it is a revision of",
         "revision");
  }
  if (m.parent_revision) {
    need(m.revision.has_value(), "X10", "a parent_revision needs the file's own revision",
         "parent_revision");
    need(*m.parent_revision >= 1 && *m.parent_revision < *m.revision, "X10",
         "parent_revision " + format_i64(*m.parent_revision) + " is not in 1 to revision - 1 (" +
             format_i64(*m.revision - 1) + ")",
         "parent_revision");
  }
  // Version ids record where a file comes from (SPEC.md 2.4.1).
  const auto id = [](const std::string& given, const char* key) {
    need(canonical_uuid(given), "X10",
         std::string(key) + " is " + quoted(given) + ", not a UUID in lower case with hyphens",
         key);
  };
  const auto ids = [&](const std::vector<std::string>& given, std::size_t most,
                       const std::string& key) {
    need(given.size() <= most, "X10",
         key + " names more than " + std::to_string(most) + " versions", key);
    std::set<std::string> seen;
    for (const std::string& a : given) {
      id(a, key.c_str());
      need(seen.insert(a).second && a != m.version_id, "X10",
           key + " names " + quoted(a) + " twice or the file itself", key);
    }
  };
  if (m.version_id) id(*m.version_id, "version_id");
  if (m.created) {
    need(utc_time(*m.created), "X10",
         "created is " + quoted(*m.created) + ", not a UTC time such as 2027-01-31T08:15:00Z",
         "created");
  }
  if (m.writer) {
    need(!m.writer->empty(), "X10", "writer is empty; it names the library that wrote the file",
         "written_with");
    check_text(m.writer, "written_with", kMaxLongNameBytes);
  }
  if (!m.ancestors.empty()) {
    need(m.parent_revision.has_value(), "X10",
         "ancestor_version_ids belong to a revision with a parent_revision",
         "ancestor_version_ids");
    ids(m.ancestors, kMaxAncestors, "ancestor_version_ids");
  }
  // A revision adds rows after those it has, so no ancestor had more than a
  // later one (check_ancestor_rows compares the newest with the file).
  need(m.ancestor_rows.size() == m.ancestors.size() &&
           std::is_sorted(m.ancestor_rows.rbegin(), m.ancestor_rows.rend()) &&
           (m.ancestor_rows.empty() || m.ancestor_rows.back() >= 0),
       "X10",
       "ancestor_row_counts gives the rows of each of the ancestor_version_ids, none more than the "
       "one before it",
       "ancestor_row_counts");
  if (!m.added.empty()) {
    need(m.parent_revision.has_value(), "X10",
         "added_version_ids belong to a revision with a parent_revision", "added_version_ids");
    ids(m.added, kMaxAncestors, "added_version_ids");
    for (const std::string& a : m.added) {
      need(std::find(m.ancestors.begin(), m.ancestors.end(), a) == m.ancestors.end(), "X10",
           "added_version_ids names " + quoted(a) + ", one of the ancestor_version_ids",
           "added_version_ids");
    }
  }
  ids(m.trained_on, kMaxTrainedOn, "trained_on_version_ids");
  ids(m.derived_from, kMaxAncestors, "derived_from_version_ids");
  if (m.computed_from) {
    need(m.derived_from.empty(), "X10",
         "a file of results for another study's rows has computed_from_version_id and no "
         "derived_from_version_ids",
         "derived_from_version_ids");
    id(*m.computed_from, "computed_from_version_id");
    need(!m.file_id, "X10",
         "computed_from_version_id marks a file of results for another study's rows, which has "
         "no file_id of its own",
         "computed_from_version_id");
    need(m.computed_from != m.version_id, "X10",
         "computed_from_version_id names the file itself", "computed_from_version_id");
  }
  check_keyed_notes(m.keyed_notes, version);
}

std::string keyed_note_path(const std::string& key) { return "keyed_note/" + key; }

bool same_keyed_notes(const KeyedNotes& a, const KeyedNotes& b) {
  if (a != b) return false;
  // Variant equality already compared keys, kinds and values. It treats
  // opposite signs of zero as equal, but the stored bits distinguish them.
  auto other = b.begin();
  for (const auto& item : a) {
    if (const auto* v = std::get_if<double>(&item.second)) {
      if (std::signbit(*v) != std::signbit(std::get<double>(other->second))) return false;
    }
    ++other;
  }
  return true;
}

AttrValue note_attribute(const NoteValue& value) {
  if (const auto* text = std::get_if<std::string>(&value)) return AttrValue::text(*text);
  if (const auto* number = std::get_if<std::int64_t>(&value)) return AttrValue::integer(*number);
  return AttrValue::real(std::get<double>(value));
}

void count_note_bytes(std::size_t& bytes, const std::string& key, const NoteValue& value) {
  const auto* text = std::get_if<std::string>(&value);
  const auto size = text ? text->size() : kNoteNumberBytes;
  need(key.size() <= kMaxNoteBytes - bytes && size <= kMaxNoteBytes - bytes - key.size(), "X11",
       "public note keys and values together exceed " + std::to_string(kMaxNoteBytes) + " bytes",
       "keyed_notes");
  bytes += key.size() + size;
}

void check_keyed_notes(const KeyedNotes& notes, Version version) {
  const std::string all = "keyed_notes";
  if (version == Version::V3_0) {
    need(notes.size() <= kMaxKeyedNotes, "X11",
         "an unmarked file holds at most " + std::to_string(kMaxKeyedNotes) + " public notes",
         all);
    std::size_t bytes = 0;
    for (const auto& note : notes) count_note_bytes(bytes, note.first, note.second);
  }
  need(notes.size() <= kMaxMarkedNotes, "X11",
       "a file holds at most " + std::to_string(kMaxMarkedNotes) + " public notes", all);
  for (const auto& note : notes) {
    const std::string& key = note.first;
    need(!key.empty() && key.size() <= kMaxNameBytes, "X3",
         "a note key is 1 to " + std::to_string(kMaxNameBytes) + " bytes", all);
    const std::string path = keyed_note_path(key);
    need(internal::legal_netcdf_name(key), "X3",
         quoted(key) + " is not a legal note key; " + internal::kLegalName, path);
    need(!internal::reserved_name(key), "X3",
         quoted(key) + " is reserved: note keys beginning gamut_ belong to the layout", path);
    if (const std::string* text = std::get_if<std::string>(&note.second)) {
      // Empty text is a value; only the attribute's room bounds it.
      const std::size_t most = internal::max_root_text_bytes(kKeyedNotePrefix + key);
      need(text->size() <= most && internal::valid_utf8(*text), "X10",
           path + " is 0 to " + std::to_string(most) + " bytes of UTF-8 without NUL", path);
    } else if (const std::int64_t* i = std::get_if<std::int64_t>(&note.second)) {
      need(storable(*i), "X8", path + " is " + format_i64(*i) + "; " + present_rule(*i), path);
    } else {
      const double d = std::get<double>(note.second);
      need(storable(d), "X8", path + " is " + format_f64(d) + "; " + present_rule(d), path);
    }
  }
}

void check_operator(const std::string& op, const char* rule, const std::string& path) {
  need(!op.empty() && op.size() <= kMaxOperatorBytes && internal::valid_utf8(op), rule,
       "the operator identity is 1 to " + std::to_string(kMaxOperatorBytes) +
           " bytes of UTF-8 without NUL",
       path);
}

void check_distinct_sources(const std::string& model_id, std::int64_t model_revision,
                            const std::string& query_id, std::int64_t query_revision,
                            const std::string& path) {
  need(model_id != query_id || model_revision != query_revision, "P1",
       "the model and the query are both " + quoted(model_id) + " revision " +
           format_i64(model_revision) +
           "; a file_id and revision name one artifact, so a model and its query differ in one "
           "or the other",
       path);
}

// The shape a prediction has: its own identity, no parent, its requested
// rows, what its bindings bind and no missing value. The values are not
// recomputed.
void check_attribution(const Study& study) {
  if (!study.attribution) return;
  const Attribution& a = *study.attribution;
  const std::string path = "attribution";
  const auto identity = [&](const std::string& id, const char* what) {
    need(!id.empty() && id.size() <= kMaxFileIdBytes && internal::valid_utf8(id), "P7",
         std::string(what) + " is 1 to " + std::to_string(kMaxFileIdBytes) +
             " bytes of UTF-8 without NUL",
         path);
  };
  identity(a.model_id, "the model's file_id");
  identity(a.query_id, "the query's file_id");
  need(a.model_revision >= 1 && a.query_revision >= 1, "P7",
       "the model's and the query's revisions are 1 or more", path);
  check_distinct_sources(a.model_id, a.model_revision, a.query_id, a.query_revision, path);
  // One version is one file, so the model, the query and the prediction differ.
  const auto version = [&](const std::optional<std::string>& id, const char* key) {
    if (!id) return;
    need(canonical_uuid(*id), "X10",
         std::string(key) + " is " + quoted(*id) + ", not a UUID in lower case with hyphens", key);
    need(id != study.metadata.version_id, "X10", std::string(key) + " names the file itself", key);
  };
  version(a.model_version_id, "gamut_model_version_id");
  version(a.query_version_id, "gamut_query_version_id");
  need(!a.model_version_id || a.model_version_id != a.query_version_id, "X10",
       "gamut_model_version_id and gamut_query_version_id name one file", "gamut_query_version_id");
  const Metadata& m = study.metadata;
  need(m.file_id && m.revision && !m.parent_revision, "P7",
       "a prediction has its own file_id and revision, and no parent", path);
  need(m.derived_from.empty(), "P7",
       "a prediction names its model and its query and no other files it was made from", path);
  need(!study.rows.empty(), "P7", "a prediction needs at least one requested row", path);
  need(*m.file_id != a.model_id && *m.file_id != a.query_id, "P5",
       "the prediction's file_id " + quoted(*m.file_id) +
           " is the model's or the query's; a prediction is a new study",
       "file_id");
  check_bound_layout(study, "P7");
  for (const Quantity& q : study.quantities) {
    const std::string qp = quantity_path(q.name);
    need(q.reasons.empty(), "P7",
         qp + " misses a value; a prediction is made from present inputs only and holds no "
              "missing value",
         qp);
  }
  BindingCheck check(study, a.operations.size(), "P7", "P7");
  for (const auto& op : a.operations) check.add(op.first, op.second);
  check.finish();
}

void check_bound_layout(const Study& s, const char* rule) {
  std::set<std::string> carried;
  for (const Quantity& q : s.quantities) {
    if (q.association == Association::Node || q.association == Association::Cell) {
      carried.insert(q.support);
    }
  }
  for (const Support& p : s.supports) {
    const std::string sp = support_path(p.name);
    need(!p.selecting(), rule,
         sp + " is a " + support_kind_name(p) +
             " support; an operation has no rule selecting its geometry. Its supports are fixed, or "
             "take their positions from fields that the operations take or give",
         sp);
    need(!p.site_ids.empty(), rule, sp + " has no site; an operation's support holds sites", sp);
    need(carried.count(p.name) != 0, rule,
         sp + " carries no field; only what the operations use is declared", sp);
  }
  if (!s.correspondences.empty()) {
    throw Error(rule, "operations take or give no correspondence",
                correspondence_path(s.correspondences[0].name));
  }
  if (!s.mesh_labels.empty()) {
    throw Error(rule, "operations take or give no mesh label",
                mesh_label_path(s.mesh_labels[0].name));
  }
  need(!s.generalisation_group, rule,
       "operations name no generalisation group: which rows trained them is not their claim",
       kGeneralisationGroupPath);
  std::set<std::string> used_axes;
  for (const Quantity& q : s.quantities) {
    const std::string qp = quantity_path(q.name);
    used_axes.insert(q.axes.begin(), q.axes.end());
    need(!q.round_bits, rule, qp + " declares round_bits, which an operation does not carry", qp);
    // Half a domain is the study's own refusal (X2).
    need(q.role.empty() || q.lower || q.upper, rule,
         qp + " declares the role " + quoted(q.role) +
             " without limits; an operation's input with a role has both bounds",
         qp);
  }
  for (const RowLabel& l : s.labels) {
    need(names_category(l.role) && l.role != kResultRole, rule,
         label_path(l.name) + " has the role " + quoted(l.role) +
             "; an operation's row labels are categorical inputs",
         label_path(l.name));
  }
  for (const Axis& x : s.axes) {
    need(used_axes.count(x.name) != 0, rule,
         axis_path(x.name) + " is used by no quantity; only what the operations use is declared",
         axis_path(x.name));
  }
}

BindingCheck::BindingCheck(const Study& layout, std::size_t operations, const char* rule,
                           const char* type_rule)
    : layout_(layout), rule_(rule), type_rule_(type_rule) {
  need(operations != 0, rule, "no operation is bound; one or more are", "operation");
  need(operations <= kMaxOperations || layout.version != Version::V3_0, "X11",
       std::to_string(operations) + " operations are bound; an unmarked file holds at most " +
           std::to_string(kMaxOperations),
       "operation");
}

void BindingCheck::add(const std::string& name, const Binding& b) {
  const std::string path = "operation/" + name;
  check_name(name, path);
  check_operator(b.type, type_rule_, path + "/type");

  const std::string ip = path + "/inputs";
  need(!b.inputs.empty(), rule_, path + " takes no input; an operation takes one or more", ip);
  need(b.inputs.size() <= kMaxPorts, "X11",
       path + " takes " + std::to_string(b.inputs.size()) + " inputs; gamut/2 reads at most " +
           std::to_string(kMaxPorts),
       ip);
  std::set<std::string> own;
  for (const std::string& in : b.inputs) {
    need(own.insert(in).second, rule_, path + " takes " + quoted(in) + " twice", ip);
    // An input quantity, a field or a row label; never a row result or a
    // constant. Whether a field taken here is also given is decided whole.
    if (const Quantity* q = layout_.find_quantity(in)) {
      need(!q->result, rule_,
           quantity_path(in) + " is declared a result; an operation takes no result as an input",
           ip);
      need(q->association != Association::Row || !q->role.empty(), rule_,
           quantity_path(in) + " is a result; a result is never an input, so operations do not "
                               "chain",
           ip);
      need(q->association != Association::Constant, rule_,
           quantity_path(in) + " is a constant; an operation takes declared inputs only", ip);
    } else {
      need(layout_.find_label(in) != nullptr, rule_,
           "the layout has no input or row label " + quoted(in), ip);
    }
    taken_.insert(in);
  }

  const std::string op = path + "/outputs";
  need(!b.outputs.empty(), rule_, path + " gives no result; an operation gives one or more", op);
  need(b.outputs.size() <= kMaxPorts, "X11",
       path + " gives " + std::to_string(b.outputs.size()) +
           " results; gamut/2 reads at most " + std::to_string(kMaxPorts),
       op);
  for (const auto& out : b.outputs) {
    const std::string& result = out.first;
    const Quantity* q = layout_.find_quantity(result);
    need(q && q->association != Association::Constant && q->role.empty(), rule_,
         path + " gives " + quoted(result) + ", which is not a result of the layout", op);
    check_name(out.second, op);
    const auto owner = owners_.emplace(result, name);
    need(owner.second, rule_,
         quoted(result) + " is given by both " + quoted(owner.first->second) + " and " +
             quoted(name) + "; each result has one operation",
         quantity_path(result));
    // The input a derivative is taken with respect to is one the operation
    // takes, never an implicit one.
    const std::string& wrt = q->relation.with_respect_to;
    need(wrt.empty() || own.count(wrt) != 0, rule_,
         quantity_path(result) + " is a derivative with respect to " + quoted(wrt) + ", which " +
             path + " does not take",
         quantity_path(result));
  }
}

// Only the bindings say which way a field is used. The complete set is
// checked so the order of the operations cannot hide a chain.
void BindingCheck::finish() const {
  for (const Quantity& q : layout_.quantities) {
    if (q.association == Association::Constant) continue;
    const std::string qp = quantity_path(q.name);
    const bool input = taken_.count(q.name) != 0;
    const bool result = owners_.count(q.name) != 0;
    need(input || result, rule_, qp + " is unused by every operation", qp);
    need(!(input && result), rule_,
         qp + " is both an input and a result; operations cannot feed one another", qp);
    if (!q.relation.empty()) {
      need(result && owners_.count(q.relation.of) != 0, rule_,
           qp + " and the quantity it describes must both be results", qp);
    }
  }
  // A shape is known before the operations run or it is not: its position
  // fields are all inputs or all results, and no field is taken on a shape
  // that is still to be computed.
  for (const Support& s : layout_.supports) {
    if (!s.position_fields()) continue;
    const std::string sp = support_path(s.name);
    const auto positions = position_components(layout_, s);
    const std::size_t given = static_cast<std::size_t>(
        std::count_if(positions.begin(), positions.begin() + static_cast<std::ptrdiff_t>(s.dimensions),
                      [&](const Quantity* q) { return taken_.count(q->name) != 0; }));
    need(given == 0 || given == s.dimensions, rule_,
         sp + ": some of its position fields are inputs and some are results; they are all one or "
              "the other",
         sp);
    if (given != 0) continue;
    for (const Quantity& q : layout_.quantities) {
      need(q.support != s.name || taken_.count(q.name) == 0, rule_,
           quantity_path(q.name) + " is an input on " + quoted(s.name) +
               ", whose positions are results. Give an input that is known before the shape on a "
               "fixed support of its own",
           quantity_path(q.name));
    }
  }
  for (const RowLabel& l : layout_.labels) {
    need(taken_.count(l.name) != 0, rule_, label_path(l.name) + " is an input no operation takes",
         label_path(l.name));
  }
}

void check_rows(const std::vector<std::int64_t>& rows) {
  check_nonnegative(rows, "row ID", "row");
  const auto twice = repeated(rows);
  need(!twice, "X7", twice ? "row ID " + format_i64(*twice) + " appears more than once" : "",
       "row");
}

bool plain_text(const std::string& text) {
  if (!internal::valid_utf8(text)) return false;
  for (std::size_t i = 0; i < text.size(); ++i) {
    const auto c = static_cast<unsigned char>(text[i]);
    if (c < 0x20 || c == 0x7F) return false;
    // U+0080 to U+009F are C2 80 to C2 9F.
    if (c == 0xC2 && static_cast<unsigned char>(text[i + 1]) < 0xA0) return false;
  }
  return true;
}

void check_shown(const Shown& shown, const std::string& path) {
  need(shown.name.size() <= kMaxLongNameBytes && plain_text(shown.name), "X3",
       path + ": a long name is 1 to " + std::to_string(kMaxLongNameBytes) +
           " bytes of UTF-8 without control characters",
       path);
  need(shown.description.size() <= kMaxDescriptionBytes &&
           internal::valid_utf8(shown.description) &&
           shown.description.find('\0') == std::string::npos,
       "X3",
       path + ": a description is 1 to " + std::to_string(kMaxDescriptionBytes) +
           " bytes of UTF-8 without NUL",
       path);
}

std::optional<std::int64_t> whole_number(const std::string& text) {
  if (text.empty() || text.size() > 19 || (text[0] == '0' && text.size() > 1)) return std::nullopt;
  std::uint64_t n = 0;   // 19 digits fit
  for (const char c : text) {
    if (c < '0' || c > '9') return std::nullopt;
    n = 10 * n + static_cast<std::uint64_t>(c - '0');
  }
  if (n > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) return std::nullopt;
  return static_cast<std::int64_t>(n);
}

std::string join_counts(const std::vector<std::int64_t>& counts) {
  std::vector<std::string> given;
  for (const std::int64_t n : counts) given.push_back(std::to_string(n));
  return join_names(given);
}

bool canonical_uuid(const std::string& id) {
  if (id.size() != 36) return false;
  bool zero = true;
  for (std::size_t i = 0; i < id.size(); ++i) {
    const char c = id[i];
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (c != '-') return false;
      continue;
    }
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    zero = zero && c == '0';
  }
  return !zero;
}

bool fits_label_list(const std::vector<std::string>& labels) {
  return labels.size() <= kMaxLabels &&
         std::all_of(labels.begin(), labels.end(), [](const std::string& label) {
           return label.size() <= kMaxLabelBytes && internal::legal_netcdf_name(label);
         });
}

void check_dimensions(std::size_t dimensions, const std::string& path) {
  need(dimensions >= kMinDimensions && dimensions <= kMaxDimensions, "X5",
       (path.empty() ? std::string("a support") : path) + " declares points of " +
           std::to_string(dimensions) + " coordinates; a point has " +
           std::to_string(kMinDimensions) + " to " + std::to_string(kMaxDimensions),
       path);
}

std::uint64_t site_bytes(std::size_t dimensions) {
  return kInt64Bytes * (1 + std::uint64_t(dimensions));
}

void check_site_counts(std::size_t sites, std::size_t coordinates, const std::string& path,
                       std::size_t dimensions) {
  // The width first, so the product below cannot overflow.
  check_dimensions(dimensions, path);
  need(sites <= kMaxCount / kMaxDimensions && coordinates == dimensions * sites, "X5",
       path + " has " + std::to_string(sites) + " sites and " + std::to_string(coordinates) +
           " coordinates; each site has " + std::to_string(dimensions),
       path);
}

void check_support(const Support& s) {
  check_support_declared(s);
  check_support_index(s);
  const std::string path = support_path(s.name);
  if (s.changing()) check_instance_sites(s, path);
  s.points.each_block([&](std::size_t first, const double* points, std::size_t n) {
    check_points(s, points, first, n);
  });
  if (s.cells) check_cells(s, *s.cells, path);
}

void check_points(const Support& s, const double* points, std::size_t first, std::size_t n) {
  const std::string path = support_path(s.name);
  check_numbers(points, first, n, "coordinate", path);
  const auto r = std::find(s.directions.begin(), s.directions.end(), "r");
  if (r == s.directions.end()) return;
  const auto at = static_cast<std::size_t>(r - s.directions.begin());
  for (std::size_t k = 0; k < n; ++k) {
    if ((first + k) % s.dimensions == at) check_radii(points + k, 1, path);
  }
}

void check_support_declared(const Support& s) {
  const std::string path = support_path(s.name);
  check_name(s.name, path);
  check_units(s.units, path);
  need(s.changing() || s.reasons.empty(), "X2",
       path + " is a " + support_kind_name(s) + " support, whose shapes all have the same sites; "
              "it has no reasons why they have none",
       path);
  check_placement_declared(s);
  if (s.group) {
    need(s.selecting(), "X2",
         path + " names a group but only a moving or changing support, whose rows select "
                "instances, can do so",
         path);
    check_name(*s.group, path);
  }
  need(s.position_fields() || (s.position_vector.empty() && !s.reference), "X2",
       path + " is a " + support_kind_name(s) + " support and names no position fields", path);
  if (s.position_fields()) {
    check_dimensions(s.dimensions, path);
    check_name(s.position_vector, path);
    need(s.instance_ids.empty() && s.geometry.empty() && s.selectors.empty() &&
             s.row_offsets.empty(),
         "X2", path + " takes its positions from fields; it has no instances, selectors or offsets",
         path);
    if (s.reference) {
      check_site_counts(s.site_ids.size(), s.points.size(), path, s.dimensions);
    } else {
      need(s.points.empty(), "X5", path + " holds points and declares no reference shape", path);
    }
  } else if (s.moving()) {
    need(s.geometry.empty() && s.row_offsets.empty(), "X2",
         path + " has stable sites and cannot have geometry or row offsets", path);
    check_moving_counts(moving_counts(s), path);
  } else {
    check_site_counts(s.site_ids.size(), s.points.size(), path, s.dimensions);
    if (s.fixed()) {
      need(s.instance_ids.empty() && s.geometry.empty() && s.selectors.empty() &&
               s.row_offsets.empty(),
           "X2", path + " is a fixed support; it has no instances, selectors or offsets", path);
    } else {
      need(s.geometry.size() == s.instance_ids.size() + 1, "X13",
           path + " has " + count_text(s.geometry.size()) + " geometry offsets for " +
               count_text(s.instance_ids.size()) +
               " instances; it has one more than its instances",
           path);
    }
  }
}

void check_support_index(const Support& s) {
  const std::string path = support_path(s.name);
  if (s.changing()) check_geometry(s, path);
  if (s.selecting()) {
    check_nonnegative(s.instance_ids, path + ": instance ID", path);
    check_unique(s.instance_ids, "instance ID", path);
  }
  // Fixed and moving supports share one topology across all rows; the sites
  // of a changing one are checked instance by instance.
  if (!s.changing()) {
    check_nonnegative(s.site_ids, path + ": site ID", path);
    check_unique(s.site_ids, "site ID", path);
  }
}

void check_cell_counts(std::size_t cells, std::size_t types, std::size_t offsets,
                       std::size_t refs, const std::string& path) {
  // Only a changing support's catalog may divide no cell among instances.
  need(cells >= 1, "X14",
       path + " has a cell collection without cells; a support without cells has no collection",
       path);
  check_cell_lengths(cells, types, offsets, refs, path);
}

void check_cell_bytes_with(const Study& study, std::size_t cells, std::size_t refs) {
  if (study.version != Version::V3_0) return;
  // Bounded first, so the bytes below are exact and below 2^32.
  need(cells <= kMaxSites && refs <= kMaxValues, "X11",
       "a cell collection of " + count_text(cells) + " cells and " + count_text(refs) +
           " site references is more than gamut/2 reads: at most " + count_text(kMaxSites) +
           " cells and " + count_text(kMaxValues) + " references",
       "");
  const std::uint64_t held = total_bytes(study, study.rows.size(), has_reasons);
  check_bytes(held);
  const std::uint64_t more = cell_bytes(cells, refs);
  need(more <= kMaxTotalBytes - held, "X11",
       "the study holds " + std::to_string(held) + " bytes of values; " + count_text(cells) +
           " cells with " + count_text(refs) + " site references, " + std::to_string(more) +
           " bytes, would take it past the " + std::to_string(kMaxTotalBytes) +
           " gamut/2 reads",
       "");
}

namespace {

// The position in `study` of the support `support` that is to take its one
// cell collection: not a prediction (P7), a support of the study (X3), of
// the kind the caller sets cells on, changing or not (X14), without cells
// yet (X14).
std::size_t cell_target(const Study& study, const std::string& support, bool changing) {
  const std::string path = support_path(support);
  need(!study.attribution, "P7",
       "a prediction holds the supports its attribution fixes; they take no cells",
       "attribution");
  std::size_t k = 0;
  while (k < study.supports.size() && study.supports[k].name != support) ++k;
  need(k < study.supports.size(), "X3", "the study has no support " + named_text(support), path);
  const Support& s = study.supports[k];
  need(s.changing() == changing, "X14",
       changing ? path + " is a " + support_kind_name(s) +
                      " support, whose cells are the same in every row; set_cells gives them"
                : path + " is a changing support, whose cells are divided among its instances; "
                         "set_changing_cells gives them",
       path);
  need(!s.cells, "X14",
       path + " already has cells; a support has at most one cell collection", path);
  return k;
}

static_assert(std::is_nothrow_move_constructible<Cells>::value &&
                  std::is_nothrow_move_assignable<Cells>::value,
              "cells move into their support without throwing");

}  // namespace

void set_cells(Study& study, const std::string& support, Cells cells) {
  const std::string path = support_path(support);
  Support& s = study.supports[cell_target(study, support, false)];
  check_cells(s, cells, path);
  check_cell_bytes_with(study, cells.ids.size(), cells.node_ids.size());
  // Decided whole; moving the vectors in does not throw.
  s.cells = std::move(cells);
}

void check_changing_cell_bytes_with(const Study& study, const std::string& support,
                                    const ChangingCellCounts& c) {
  const std::string path = support_path(support);
  const Support& s = study.supports[cell_target(study, support, true)];
  check_changing_cell_counts(s, c, path);
  // Within their limits the cells' bytes are below 2^32: no overflow.
  check_selecting_room(study, s.selectors.size(),
                       changing_cell_bytes(c.cells, c.refs, s.instance_ids.size(),
                                           s.selectors.size()),
                       path);
}

void set_changing_cells(Study& study, const std::string& support, Cells cells) {
  const std::string path = support_path(support);
  check_changing_cell_bytes_with(study, support,
                                 {cells.ids.size(), cells.types.size(), cells.offsets.size(),
                                  cells.node_ids.size(), cells.instance_offsets.size()});
  Support& s = study.supports[cell_target(study, support, true)];
  need(cells.row_offsets.empty(), "X13",
       path + " is given cell row offsets; they are derived from its selectors, so none is "
              "supplied",
       path);
  check_cells(s, cells, path);
  cells.row_offsets = derive_cell_row_offsets(cells.instance_offsets, s.selectors, path);
  // Decided whole; moving the vectors in does not throw.
  s.cells = std::move(cells);
}

void check_support_rows(const Support& s, std::size_t rows) {
  if (s.moving()) {
    check_moving_rows(s, rows, support_path(s.name));
    return;
  }
  if (!s.changing()) return;
  const std::string path = support_path(s.name);
  // The catalog is check_support's; selectors index nothing without one.
  need(s.geometry.size() == s.instance_ids.size() + 1, "X13",
       path + " has no valid geometry for its selectors to index", path);
  need(s.selectors.size() == rows, "X13",
       path + " has " + count_text(s.selectors.size()) + " selectors for " + count_text(rows) +
           " rows; each row selects one instance",
       path);
  check_row_offsets(site_segmentation(s), s.selectors, rows, path);
  if (!s.cells) return;
  need(s.cells->instance_offsets.size() == s.instance_ids.size() + 1, "X13",
       path + " has no valid cell geometry for its selectors to index", path);
  check_row_offsets(cell_segmentation(s), s.selectors, rows, path);
}

void check_axis(const Axis& a) {
  check_axis_declared(a);
  if (a.kind == AxisKind::Coordinates) check_coordinates(a);
}

void check_positions(const Axis& a, const Array<std::int64_t>& stored) {
  const std::string path = axis_path(a.name);
  stored.each_block([&](std::size_t first, const std::int64_t* at, std::size_t n) {
    for (std::size_t k = 0; k < n; ++k) {
      if (at[k] == static_cast<std::int64_t>(first + k)) continue;
      throw Error("X7",
                  path + ": position " + std::to_string(first + k) + " holds " +
                      format_i64(at[k]) + "; positions must run from 0 in order",
                  path);
    }
  });
}

void check_coordinates(const Axis& a) {
  const std::string path = axis_path(a.name);
  check_numbers(a.coordinates, "coordinate", path);
  // Equal coordinates are one position, however they are spelled: 0 and
  // -0 compare equal.
  std::vector<double> order = a.coordinates;
  std::sort(order.begin(), order.end());
  const auto twice = std::adjacent_find(order.begin(), order.end());
  need(twice == order.end(), "X7",
       twice == order.end()
           ? std::string()
           : path + ": coordinate " + format_f64(*twice) + " appears more than once",
       path);
}

void check_axis_declared(const Axis& a) {
  const std::string path = axis_path(a.name);
  check_name(a.name, path);
  if (a.kind == AxisKind::Index) {
    need(a.units.empty() && a.coordinates.empty() && a.labels.empty(), "X2",
         path + " is an index axis and has only a length", path);
    return;
  }
  need(a.length == 0, "X2", path + " already gives its positions", path);
  if (a.kind == AxisKind::Coordinates) {
    check_units(a.units, path);
    need(a.labels.empty(), "X2", path + " is a coordinate axis and has no labels", path);
    return;
  }
  need(a.units.empty() && a.coordinates.empty(), "X2",
       path + " is a label axis; it has labels, and neither coordinates nor units", path);
  check_label_list(a.labels, path);
}

void check_row_label(const RowLabel& l, std::size_t rows) {
  check_row_label_declared(l, rows);
  check_row_codes(l);
}

void check_row_codes(const RowLabel& l, UsedCategories* used) {
  if (used) used->assign(l.categories.size(), false);
  l.codes.each_block([&](std::size_t first, const std::int64_t* codes, std::size_t n) {
    check_row_codes(l, first, codes, n);
    if (used) {
      for (std::size_t i = 0; i < n; ++i) (*used)[static_cast<std::size_t>(codes[i])] = true;
    }
  });
}

void check_row_codes(const RowLabel& l, std::size_t first, const std::int64_t* codes,
                     std::size_t n) {
  check_codes_in(codes, first, n, l.categories.size(), label_path(l.name), "row");
}

void check_row_label_declared(const RowLabel& l, std::size_t rows) {
  const std::string path = label_path(l.name);
  check_name(l.name, path);
  need(names_category(l.role) || l.role == kGroupRole || l.role == kSplitRole ||
           l.role == kStatusRole,
       "X2",
       path + ": the role " + named_text(l.role) +
           " is not \"group\", \"categorical\", \"design\", \"condition\", \"result\", \"split\" "
           "or \"status\"",
       path);
  check_code_dtype(l.dtype, path, "a row label");
  need(!l.categories.empty(), "X7",
       path + " has no categories; a row label's dictionary holds at least one", path);
  check_label_list(l.categories, path);
  need(l.codes.size() == rows, "X5",
       path + " has " + std::to_string(l.codes.size()) + " codes for " + std::to_string(rows) +
           " rows; it has one per row",
       path);
}

void check_links_declared(const Study& study) {
  for (const RowLabel& l : study.labels) check_second_status(study, l);
  if (study.generalisation_group) {
    check_group(study, *study.generalisation_group, "the generalisation group",
                kGeneralisationGroupPath);
  }
  for (const Quantity& q : study.quantities) {
    if (!q.run_group) continue;
    const std::string path = quantity_path(q.name);
    check_run_group_on(q, q.role);
    check_group(study, *q.run_group, path + ": the run group", path);
  }
  for (const Support& s : study.supports) {
    if (!s.fixed() && s.group) {
      const std::string path = support_path(s.name);
      check_group(study, *s.group, path + ": the group", path);
    }
  }
}

void check_grouped_rows(const Study& study, const Support& s) { check_selecting_group(study, s); }

void check_links(const Study& study) {
  check_links_declared(study);
  for (const Support& s : study.supports) check_selecting_group(study, s);
}

void set_run_group(Study& study, const std::string& quantity,
                   const std::optional<std::string>& group) {
  Quantity* q = nullptr;
  for (Quantity& candidate : study.quantities) {
    if (candidate.name == quantity) q = &candidate;
  }
  need(q != nullptr, "", "the study has no quantity " + named_text(quantity), "");
  if (group) {
    const std::string path = quantity_path(q->name);
    check_run_group_on(*q, q->role);
    check_group(study, *group, path + ": the run group", path);
  }
  // Decided whole; the swap does not throw.
  std::optional<std::string> next = group;
  q->run_group.swap(next);
}

void set_generalisation_group(Study& study, const std::optional<std::string>& group) {
  if (group) {
    check_group(study, *group, "the generalisation group", kGeneralisationGroupPath);
  }
  std::optional<std::string> next = group;
  study.generalisation_group.swap(next);
}

void check_deviations(const double* values, std::size_t n, const std::string& path) {
  check_no_negative(values, n, path);
}
void check_deviations(const float* values, std::size_t n, const std::string& path) {
  check_no_negative(values, n, path);
}
void check_deviations(const std::int64_t* values, std::size_t n, const std::string& path) {
  need(std::none_of(values, values + n, [](std::int64_t v) { return v < 0; }), "X7",
       path + ": a standard deviation cannot be negative", path);
}

void check_relation(const Study& study, const Quantity& q) {
  check_relation_declared(study, q);
  if (q.relation.statistic != kStdStatistic) return;
  q.values.visit([&](const auto& values) {
    values.each_block([&](std::size_t, const auto* block, std::size_t n) {
      check_deviations(block, n, quantity_path(q.name));
    });
  });
}

void check_relation_declared(const Study& study, const Quantity& q) {
  const Relation& r = q.relation;
  if (r.empty()) return;
  const std::string path = quantity_path(q.name);
  // Its form, on its own: one kind of relation, completely given.
  need(!r.of.empty(), "X2",
       path + " declares a relation without of, the result it describes", path);
  need(!r.statistic.empty() || !r.with_respect_to.empty(), "X2",
       path + " names of without a statistic or with_respect_to; a relation is an uncertainty "
              "or a derivative",
       path);
  need(r.statistic.empty() || r.with_respect_to.empty(), "X2",
       path + " declares both a statistic and with_respect_to; a relation is an uncertainty or "
              "a derivative, not both",
       path);
  if (!r.statistic.empty()) {
    need(r.statistic == kStdStatistic || r.statistic == kQuantileStatistic, "X2",
         path + ": the statistic " + named_text(r.statistic) + " is not \"std\" or \"quantile\"",
         path);
    const bool quantile = r.statistic == kQuantileStatistic;
    need(quantile || !r.q, "X2",
         path + " is a standard deviation and gives q; q belongs to a quantile", path);
    need(!quantile || r.q, "X2", path + " is a quantile without q, its probability", path);
    // NaN is refused with the rest: it is neither above 0 nor below 1.
    need(!quantile || (*r.q > 0.0 && *r.q < 1.0), "X7",
         quantile ? path + ": q is " + format_f64(*r.q) + "; a quantile's q is above 0 and below 1"
                  : std::string(),
         path);
    if (!r.method.empty()) check_method(r.method, path);
  } else {
    need(!r.q, "X2", path + " is a derivative and gives q; q belongs to a quantile", path);
    need(r.method.empty(), "X2",
         path + " is a derivative and gives a method; a method says how a statistic was "
                "obtained",
         path);
  }
  // Where it stands: on a result.
  need(q.association != Association::Constant, "X2",
       path + " is a constant and declares a relation; a relation belongs to a result, a "
              "scalar, array, node or cell quantity",
       path);
  need(q.role.empty(), "X2",
       path + " declares an input role and a relation; a relation belongs to a result, which "
              "declares no role",
       path);
  // What it describes: another result of the same shape, named exactly.
  const Quantity* of = study.find_quantity(r.of);
  need(of != nullptr, "X3",
       path + ": of names " + named_text(r.of) + ", which is not a quantity of the study", path);
  need(of->name != q.name, "X3", path + " names itself in of", path);
  need(of->association != Association::Constant, "X3",
       path + ": of names the constant " + quoted(of->name) +
           "; a relation describes a result, a scalar, array, node or cell quantity",
       path);
  need(of->role.empty() || (!r.statistic.empty() && study.version != Version::V3_0), "X3",
       path + ": of names " + quoted(of->name) +
           (r.statistic.empty() ? ", which declares an input role; a derivative is one of a result"
                                : ", which declares an input role; from version 3.1 on gamut/2 "
                                  "describes the uncertainty of an input"),
       path);
  need(of->relation.empty(), "X3",
       path + ": of names " + quoted(of->name) +
           ", which is itself a relation; a relation describes a result that is not one",
       path);
  need(of->association == q.association && of->support == q.support && of->axes == q.axes, "X3",
       path + " is " + quantity_description(q) + " and of names " +
           quantity_description(*of) +
           "; a relation has the association, support and fixed axes of the result it describes",
       path);
  // A statistic or a derivative of a component is that of the component, in
  // the direction which that one has. It can leave it out or say it again.
  const std::string frame = effective_frame(study, q), target = effective_frame(study, *of);
  if (!q.component.empty() && !(frame.empty() && target.empty())) {
    const auto along = [](const Component& c, const std::string& in) {
      return c.empty()    ? std::string("along no direction")
             : in.empty() ? "along " + c.axis + " and in no frame"
                          : "along " + c.axis + " of the frame " + quoted(in);
    };
    need(frame == target && q.component.axis == of->component.axis, "X2",
         path + " is " + along(q.component, frame) + " and describes " + quoted(of->name) + ", which is " +
             along(of->component, target) + "; it has the direction of what it describes, or states none",
         path);
  }
  if (!r.statistic.empty()) {
    need(q.units == of->units, "X9",
         path + " is in " + quoted(q.units) + " and " + quoted(of->name) + " in " +
             quoted(of->units) + "; an uncertainty has the units of the result it describes",
         path);
    return;
  }
  // A derivative's units are the producer's; only what it is taken with
  // respect to is decided.
  const Quantity* x = study.find_quantity(r.with_respect_to);
  need(x != nullptr, "X3",
       path + ": with_respect_to names " + named_text(r.with_respect_to) +
           ", which is not a quantity of the study",
       path);
  need(x->association == Association::Row && x->axes.empty() && !x->role.empty(), "X3",
       path + ": with_respect_to names " + quoted(x->name) +
           ", which is not a scalar input; a derivative is taken with respect to a scalar "
           "quantity that declares an input role",
       path);
}

void check_relations(const Study& study) {
  for (const Quantity& q : study.quantities) check_relation(study, q);
}

void check_relations_declared(const Study& study) {
  for (const Quantity& q : study.quantities) check_relation_declared(study, q);
}

std::optional<Error> repeated_statistic(const Study& study, const Quantity* proposed) {
  const auto check = [&](const Quantity& q) -> std::optional<Error> {
    const Relation& r = q.relation;
    if (r.statistic.empty()) return std::nullopt;
    for (const Quantity& other : study.quantities) {
      if (q.name == other.name || !(other.relation == r)) continue;
      return Error("", quantity_path(q.name) + " and " + quoted(other.name) + " are both the " +
                           (r.q ? "quantile " + format_f64(*r.q) : std::string("standard deviation")) + " of " +
                           quoted(r.of) + "; give each its own method, which says how it was obtained",
                   quantity_path(q.name));
    }
    return std::nullopt;
  };
  if (proposed != nullptr) return check(*proposed);
  for (const Quantity& q : study.quantities) {
    if (auto issue = check(q)) return issue;
  }
  return std::nullopt;
}

void set_relation(Study& study, const std::string& quantity, Relation relation) {
  Quantity& q = quantity_named(study, quantity);
  // Decided whole, with every relation that names this quantity: swapped in
  // and, refused, swapped back. Neither swap throws.
  std::swap(q.relation, relation);
  try {
    check_relations_declared(study);
    check_relation(study, q);
    if (auto issue = repeated_statistic(study, &q)) throw *issue;
  } catch (...) {
    std::swap(q.relation, relation);
    throw;
  }
}

namespace {

// The coordinate of its support that the component of `q`, which names no
// frame, is along. Validate one declaration before comparing it with the other
// fields.
std::size_t component_position(const Study& study, const Quantity& q) {
  const auto& c = q.component;
  const std::string path = quantity_path(q.name);
  need(!c.vector.empty() && !c.axis.empty(), "X2",
       path + " needs both a vector name and a component axis" +
           (study.version == Version::V3_0 ? "" : ", or a frame and a direction of it"),
       path);
  check_name(c.vector, path);
  need(q.association == Association::Node || q.association == Association::Cell, "X2",
       path + " is " + quantity_description(q) + ". Only a node or cell field can be a component" +
           (study.version == Version::V3_0 ? "" : " that names no frame"),
       path);
  const Support* s = study.find_support(q.support);
  const bool named = s != nullptr && !s->directions.empty();
  const bool known = std::find(std::begin(kComponentAxes), std::end(kComponentAxes), c.axis) !=
                     std::end(kComponentAxes);
  need(known || named, "X2",
       path + " needs a component axis of x, y or z" +
           (study.version == Version::V3_0 ? "" : "; other directions are those of a frame"),
       path);
  std::size_t at = 0;
  while (s != nullptr && at < s->dimensions && coordinate_name(*s, at) != c.axis) ++at;
  need(s && at < s->dimensions, "X3",
       path + ": support " + quoted(q.support) + " has no " + quoted(c.axis) + " coordinate" +
           (named ? "; its coordinates are " + quoted(coordinate_names(*s)) +
                        ", and a component along another direction names the frame"
                  : ""),
       path);
  return at;
}

}  // namespace

void check_components(const Study& study, const Quantity* pending) {
  struct Group {
    const Quantity* first;
    std::map<std::string, const Quantity*> by_axis;   // without a minus sign
  };
  std::map<std::string, Group> groups;
  const auto check = [&](const Quantity& q) {
    const auto& c = q.component;
    if (c.empty()) return;
    if (c.frame.empty()) {
      component_position(study, q);
    } else {
      check_framed_direction(study, q);
      if (c.vector.empty()) return;   // one component by itself
      check_name(c.vector, quantity_path(q.name));
    }
    Group& g = groups.try_emplace(c.vector, Group{&q, {}}).first->second;
    const Quantity& first = *g.first;
    const auto differ = [&](const char* rule, const std::string& how) {
      throw Error(rule, quoted(q.name) + " and " + quoted(first.name) + " in vector " + quoted(c.vector) + how,
                  quantity_path(q.name));
    };
    if (first.association != q.association || first.support != q.support || first.axes != q.axes) {
      differ("X3", " must share a support, location and ordered axes");
    }
    if (first.units != q.units) differ("X9", " must have the same units");
    if (first.component.frame != c.frame) {
      const auto frame = [](const std::string& name) { return name.empty() ? std::string("no frame") : quoted(name); };
      differ("X3", " name " + frame(c.frame) + " and " + frame(first.component.frame) +
                       "; the components of a vector are along directions of one frame");
    }
    if (first.reference_values != q.reference_values) {
      differ("X3", " were made with different reference values, " + made_with(q) + " and " + made_with(first) +
                       ", so they are not one vector. Components that were divided by different lengths, for "
                       "one, are quantities of their own: give each its frame, its component and its reference "
                       "values, and no vector");
    }
    const std::string direction = unsigned_direction(c.axis);
    const auto put = g.by_axis.emplace(direction, &q);
    if (!put.second) {
      throw Error("X2", quoted(q.name) + " and " + quoted(put.first->second->name) + " in vector " +
                            quoted(c.vector) + " both declare direction " + quoted(direction),
                  quantity_path(q.name));
    }
    if (c.frame.empty() || (g.by_axis.count("r") == 0 && g.by_axis.count("theta") == 0)) return;
    const std::string& about = study.find_frame(c.frame)->cylindrical_axis;
    for (const auto& along : g.by_axis) {
      need(along.first == "r" || along.first == "theta" || along.first == about, "X3",
           quantity_path(q.name) + ": the vector " + quoted(c.vector) + " is along r or theta and along " +
               along.first + ", and with r and theta goes only " + about + ", the cylindrical axis of " +
               quoted(c.frame),
           quantity_path(q.name));
    }
  };
  for (const Quantity& q : study.quantities) check(q);
  if (pending) check(*pending);
}

std::array<const Quantity*, kMaxDimensions> position_components(const Study& study,
                                                                const Support& s) {
  const std::string path = support_path(s.name);
  std::array<const Quantity*, kMaxDimensions> found = {};
  for (const Quantity& q : study.quantities) {
    if (q.component.vector != s.position_vector) continue;
    const std::string qp = quantity_path(q.name);
    need(q.association == Association::Node && q.support == s.name && q.axes.empty(), "X3",
         qp + " is a component of " + quoted(s.position_vector) + ", the positions of " +
             quoted(s.name) + "; it needs one value per row and site of that support",
         qp);
    need(q.values.dtype() != DType::Int64, "X4",
         qp + " holds int64 values; positions are float32 or float64", qp);
    need(q.relation.empty(), "X2",
         qp + " describes another result, so it is no position of " + quoted(s.name), qp);
    need(q.component.frame.empty(), "X2",
         qp + " names the frame " + quoted(q.component.frame) + " and is a position of " + quoted(s.name) +
             "; positions are in the frame of the support, which names it",
         qp);
    need(q.units == s.units, "X9",
         qp + " is in " + quoted(q.units) + " and " + path + " in " + quoted(s.units) +
             "; positions have the support's units",
         qp);
    // check_components decided that the direction is one of the support's.
    found[component_position(study, q)] = &q;
  }
  for (std::size_t k = 0; k < s.dimensions; ++k) {
    need(found[k] != nullptr, "X3",
         path + " takes its positions from the vector " + quoted(s.position_vector) +
             ", which has no component along " + quoted(coordinate_name(s, k)) +
             "; a direction that never changes is given too",
         path);
  }
  return found;
}

namespace {

// The name of a vector that names a frame is that of no object.
void check_vector_name(const Study& study, const std::string& name, const std::string& path) {
  need(name != "same" && name != kSameAsParent, "X3",
       path + ": a vector in a frame is not called " + quoted(name) + ", which says that an origin or an axis is that of the parent", path);
  need(!names_object(study, name), "X3",
       path + ": " + quoted(name) + " is the name of a vector in a frame and also names a support, axis, "
                                    "quantity, correspondence, label or frame",
       path);
}

// Every position along r is a distance.
void check_radius(const Quantity& q) {
  q.values.visit([&](const auto& values) {
    values.each_block([&](std::size_t, const auto* block, std::size_t n) {
      check_radii(block, n, quantity_path(q.name));
    });
  });
}

}  // namespace

void set_component(Study& study, const std::string& quantity, Component component) {
  need(!study.attribution, "P7",
       "a prediction holds the quantities its attribution fixes; they declare no vector "
       "component",
       "attribution");
  Quantity& q = quantity_named(study, quantity);
  // Decided whole, with the rest of its group: swapped in and, refused,
  // swapped back. Neither swap throws.
  static_assert(std::is_nothrow_swappable<Component>::value,
                "a component swaps without throwing");
  std::swap(q.component, component);
  try {
    if (!q.component.frame.empty() && !q.component.vector.empty()) {
      check_name(q.component.vector, quantity_path(q.name));
      check_vector_name(study, q.component.vector, quantity_path(q.name));
    }
    check_components(study);
    if (!q.component.empty()) check_relations_declared(study);
    check_frames_about(study, q.name, Named::Later);
    if (!q.component.vector.empty()) check_frames_about(study, q.component.vector, Named::Later);
    check_frame_numbers(study, q.component.vector);
    if (is_radius(study, q)) check_radius(q);
  } catch (...) {
    std::swap(q.component, component);
    throw;
  }
}

void add_row_label(Study& study, RowLabel l) {
  const std::string path = label_path(l.name);
  check_unused(study, l.name, path);
  check_room_for(study, study.labels.size(), kMaxRowLabels, "row labels");
  check_row_label(l, study.rows.size());
  if (study.version == Version::V3_0) check_unmarked_labels(l.categories, path);
  check_second_status(study, l);
  check_bytes_with(study, Piece::Label, l.codes.size());
  // Moving a label does not throw, so a push_back that fails to grow the
  // list leaves the study unchanged.
  static_assert(std::is_nothrow_move_constructible<RowLabel>::value,
                "a row label moves into its study without throwing");
  study.labels.push_back(std::move(l));
}

std::size_t check_mesh_label_shape(const Study& study, const MeshLabel& l) {
  const std::string path = mesh_label_path(l.name);
  check_name(l.name, path);
  const bool cell = l.association == Association::Cell;
  need(cell || l.association == Association::Node, "X2",
       path + " labels neither sites nor cells; a mesh label belongs to the sites or the cells "
              "of a support",
       path);
  const Support* s = study.find_support(l.support);
  need(s != nullptr, "X3",
       path + " is on the support " + named_text(l.support) + ", which the study does not hold",
       path);
  // On a changing support one code per stored site or cell of its catalog,
  // in catalog order: static, never a value per row.
  if (!cell) return s->site_ids.size();
  need(s->cells.has_value(), "X14",
       path + " is a cell label on " + quoted(l.support) + ", which has no cells", path);
  return s->cells->ids.size();
}

void check_mesh_label(const Study& study, const MeshLabel& l) {
  check_mesh_label_declared(study, l);
  l.codes.each_block([&](std::size_t first, const std::int64_t* codes, std::size_t count) {
    check_mesh_codes(l, first, codes, count);
  });
}

void check_mesh_label_declared(const Study& study, const MeshLabel& l) {
  const std::string path = mesh_label_path(l.name);
  const std::size_t n = check_mesh_label_shape(study, l);
  check_code_dtype(l.dtype, path, "a mesh label");
  // No dictionary: the codes are raw IDs, never positions.
  const bool dictionary = !l.categories.empty();
  if (dictionary) check_label_list(l.categories, path);
  const char* position = l.association == Association::Cell ? "cell" : "site";
  need(l.codes.size() == n, "X5",
       path + " has " + std::to_string(l.codes.size()) + " codes for " + std::to_string(n) +
           " " + position + "s; it has one per " + position,
       path);
}

void check_mesh_codes(const MeshLabel& l, std::size_t first, const std::int64_t* codes,
                      std::size_t n) {
  const std::string path = mesh_label_path(l.name);
  const char* position = l.association == Association::Cell ? "cell" : "site";
  if (l.categories.empty()) {
    check_raw_codes(codes, first, n, l.dtype, path, position);
  } else {
    check_codes_in(codes, first, n, l.categories.size(), path, position);
  }
}

void add_mesh_label(Study& study, MeshLabel l) {
  need(!study.attribution, "P7",
       "a prediction holds the supports and quantities its attribution fixes; it takes no mesh "
       "label",
       "attribution");
  const std::string path = mesh_label_path(l.name);
  check_unused(study, l.name, path);
  check_room_for(study, study.mesh_labels.size(), kMaxMeshLabels, "mesh labels");
  check_mesh_label(study, l);
  if (study.version == Version::V3_0) check_unmarked_labels(l.categories, path);
  check_bytes_with(study, Piece::Label, l.codes.size());
  // Moving a label does not throw, so a push_back that fails to grow the
  // list leaves the study unchanged.
  static_assert(std::is_nothrow_move_constructible<MeshLabel>::value,
                "a mesh label moves into its study without throwing");
  study.mesh_labels.push_back(std::move(l));
}

QuantityShape check_quantity_shape(const Study& study, const Quantity& q) {
  const std::string path = quantity_path(q.name);
  check_name(q.name, path);
  check_units(q.units, path);
  if (q.association == Association::Row) {
    need(q.support.empty(), "X3", path + " belongs to the rows alone and names no support",
         path);
  }
  if (q.association == Association::Constant) {
    need(q.support.empty(), "X3",
         path + " is a constant, one value for the study, and names no support", path);
    need(q.axes.empty(), "X2",
         path + " is a constant and has fixed axes; a constant is one value, without rows, "
                "sites or axes",
         path);
  }
  need(q.axes.size() <= kMaxQuantityAxes, "X11",
       path + " has " + std::to_string(q.axes.size()) +
           " fixed axes; gamut/2 reads at most " + std::to_string(kMaxQuantityAxes),
       path);
  std::set<std::string> seen;
  for (const std::string& axis : q.axes) {
    need(seen.insert(axis).second, "X3",
         path + " has the axis " + quoted(axis) +
             " more than once; the fixed axes of a quantity are different axes",
         path);
  }
  QuantityShape shape = shape_of(study, q);
  check_size(shape, path, study.version);
  return shape;
}

void check_value_count(const QuantityShape& shape, std::uint64_t n, const std::string& path) {
  check_count_of(n, shape.size.values(), path);
}

void check_reasons_declared(const Quantity& q) {
  const std::string path = quantity_path(q.name);
  need(q.association != Association::Constant || q.reasons.empty(), "X12",
       path + " is a constant and has a reason plane; a constant misses no value", path);
  need(q.values.dtype() != DType::Int64 || q.reasons.empty(), "X12",
       path + " holds int64 values and has a reason plane; an int64 quantity misses no value",
       path);
  need(q.reasons.empty() || q.reasons.size() == q.values.size(), "X5",
       path + " has " + std::to_string(q.reasons.size()) + " reason codes for " +
           std::to_string(q.values.size()) +
           " values; a reason plane has its quantity's shape",
       path);
}

void check_values(const Quantity& q, const std::string& path) {
  // Values with a checksum went to the file one by one as QuantitySupply
  // decided them, and its reasons only once a value was missing.
  if (q.values.visit([](const auto& values) { return values.checksum().has_value(); })) {
    check_reasons_declared(q);
    return;
  }
  if (const Array<double>* f64 = q.values.as<double>(); f64 != nullptr && q.reasons.empty()) {
    check_numbers(*f64, "value", path);
    return;
  }
  check_reasons_declared(q);
  bool missing = false;
  Window<std::uint8_t> codes(q.reasons);
  q.values.visit([&](const auto& values) {
    values.each_block([&](std::size_t first, const auto* block, std::size_t n) {
      // Codes and values may be stored in different blocks.
      const std::size_t kPart = std::size_t(1) << 18;
      for (std::size_t at = 0; at < n; at += kPart) {
        const std::size_t part = std::min(kPart, n - at);
        const std::uint8_t* reasons = q.reasons.empty() ? nullptr : codes.at(first + at, part);
        missing = check_value_block(block + at, reasons, first + at, part, path) || missing;
      }
    });
  });
  need(missing || q.reasons.empty(), "X12",
       path + " has a reason plane in which every value is present; an all-present quantity "
              "has none",
       path);
}

bool check_value_block(const double* values, const std::uint8_t* codes, std::size_t first,
                       std::size_t n, const std::string& path) {
  return check_typed_block(values, codes, first, n, path);
}
bool check_value_block(const float* values, const std::uint8_t* codes, std::size_t first,
                       std::size_t n, const std::string& path) {
  return check_typed_block(values, codes, first, n, path);
}
bool check_value_block(const std::int64_t* values, const std::uint8_t* codes, std::size_t first,
                       std::size_t n, const std::string& path) {
  return check_typed_block(values, codes, first, n, path);
}

void check_value(double v, std::uint8_t code, std::uint64_t index, const std::string& path) {
  check_typed_value(v, code, index, path);
}

void check_value(float v, std::uint8_t code, std::uint64_t index, const std::string& path) {
  check_typed_value(v, code, index, path);
}

void check_value(std::int64_t v, std::uint8_t code, std::uint64_t index,
                 const std::string& path) {
  check_typed_value(v, code, index, path);
}

namespace {

// Check the proposed role and precision together, whichever is set last.
void check_round_bits(const Quantity& q, const std::string& role,
                      const std::optional<std::int64_t>& bits) {
  if (!bits) return;
  const std::string path = quantity_path(q.name);
  need(q.association != Association::Constant && role.empty(), "X2",
       path + " is " + (role.empty() ? quantity_description(q) : std::string("an input")) +
           ". Only results can declare round_bits",
       path);
  const DType dtype = q.values.dtype();
  need(internal::valid_round_bits(dtype, *bits), "X2",
       path + ": round_bits is " + format_i64(*bits) + " on " + dtype_name(dtype) +
           " values. Use 1 to 22 on float32 or 1 to 51 on float64. Omit it on int64",
       path);
}

}  // namespace

void check_declaration(const Quantity& q, const std::string& role,
                       const std::optional<double>& lower, const std::optional<double>& upper) {
  const std::string path = quantity_path(q.name);
  check_round_bits(q, role, q.round_bits);
  need(lower.has_value() == upper.has_value(), "X2",
       path + " has one limit without the other; an input's limits are a lower and an upper "
              "limit together, or neither",
       path);
  // Refused, never applied with the link silently lost.
  if (q.run_group) check_run_group_on(q, role);
  if (role.empty()) {
    need(!lower, "X2", path + " has limits and no role; limits describe an input, which has one",
         path);
    return;
  }
  // A role is compared, never echoed whole: it may be long.
  const std::string named = role.size() <= kMaxNameBytes ? " " + quoted(role) : std::string();
  need(role == kDesignRole || role == kConditionRole || role == kTimeRole, "X2",
       path + ": the role" + named + " is not \"design\", \"condition\" or \"time\"", path);
  need(q.association != Association::Constant, "X2",
       path + " is " + quantity_description(q) + " and declares the role" + named +
           "; an input varies from row to row",
       path);
  need(role != kTimeRole || (q.association == Association::Row && q.axes.empty()), "X2",
       path + (q.association == Association::Row ? " has fixed axes" : " is a field") +
           " and declares the role \"time\"; a time is a scalar quantity, one value per row",
       path);
  need(q.reasons.empty(), "X12",
       path + " misses values and declares the role" + named + "; an input is complete", path);
  if (!lower) return;
  const auto limit = [&](double v, const char* which) {
    need(storable(v), "X8",
         path + ": the " + which + " limit is " + format_f64(v) +
             "; a limit is finite and not the netCDF default fill value " +
             format_f64(kNetcdfFillDouble),
         path);
  };
  limit(*lower, "lower");
  limit(*upper, "upper");
  need(*lower <= *upper, "X7",
       path + ": the lower limit " + format_f64(*lower) + " is above the upper limit " +
           format_f64(*upper),
       path);
}

void declare_input(Quantity& q, const std::optional<std::string>& role,
                   std::optional<double> lower, std::optional<double> upper) {
  const std::string path = quantity_path(q.name);
  need(!role || !role->empty(), "X2",
       path + ": the role is an empty string; a quantity that declares no role leaves it absent",
       path);
  std::string next = role.value_or(std::string());
  check_declaration(q, next, lower, upper);
  // Accepted whole; nothing below throws.
  q.role = std::move(next);
  q.lower = lower;
  q.upper = upper;
}

void declare_input(Study& study, const std::string& quantity,
                   const std::optional<std::string>& role, std::optional<double> lower,
                   std::optional<double> upper) {
  Quantity& q = quantity_named(study, quantity);
  std::string role_before = q.role;
  const std::optional<double> lower_before = q.lower;
  const std::optional<double> upper_before = q.upper;
  declare_input(q, role, lower, upper);
  // Whether an input can be described, or a derivative still taken with
  // respect to it, depends on the study's relations; undone, without
  // throwing, when they refuse it.
  try {
    check_relations_declared(study);
  } catch (...) {
    q.role.swap(role_before);
    q.lower = lower_before;
    q.upper = upper_before;
    throw;
  }
  q.result = false;
}

void declare_result(Study& study, const std::string& quantity, bool result) {
  Quantity& q = quantity_named(study, quantity);
  need(!result || q.association != Association::Constant, "X2",
       quantity_path(q.name) + " is a constant, which is one value for the whole study and no result",
       quantity_path(q.name));
  if (result) declare_input(study, quantity, std::nullopt, std::nullopt, std::nullopt);
  q.result = result;
}

void set_round_bits(Study& study, const std::string& quantity, std::optional<std::int64_t> bits) {
  need(!study.attribution, "P7", "a prediction cannot declare round_bits", "attribution");
  Quantity& q = quantity_named(study, quantity);
  check_round_bits(q, q.role, bits);
  q.round_bits = bits;
}

namespace {

// The same limit: absent on both sides, or present on both, equal and of
// the same sign.
bool same_limit(const std::optional<double>& a, const std::optional<double>& b) {
  if (a.has_value() != b.has_value()) return false;
  return !a || (*a == *b && std::signbit(*a) == std::signbit(*b));
}

}  // namespace

bool same_declaration(const Quantity& a, const Quantity& b) {
  return a.role == b.role && a.result == b.result && same_limit(a.lower, b.lower) && same_limit(a.upper, b.upper) &&
         a.run_group == b.run_group;
}

void check_quantity(const Study& study, const Quantity& q) {
  check_quantity_declared(study, q);
  check_values(q, quantity_path(q.name));
}

void check_quantity_declared(const Study& study, const Quantity& q) {
  const std::string path = quantity_path(q.name);
  check_value_count(check_quantity_shape(study, q), q.values.size(), path);
  check_reasons_declared(q);
  check_declaration(q, q.role, q.lower, q.upper);
}

void check_correspondence(const Study& study, const Correspondence& c) {
  check_correspondence_declared(study, c);
  check_pairs(study, c);
}

void check_correspondence_declared(const Study& study, const Correspondence& c) {
  const std::string path = correspondence_path(c.name);
  check_name(c.name, path);
  const Support* from = study.find_support(c.from);
  const Support* to = study.find_support(c.to);
  need(from != nullptr, "X3", path + " is from " + quoted(c.from) + ", which is not a support",
       path);
  need(to != nullptr, "X3", path + " is to " + quoted(c.to) + ", which is not a support", path);
  // Equal IDs or counts never make a changing support's sites a fixed set.
  for (const Support* s : {from, to}) {
    need(!s->changing(), "X3",
         path + " relates the changing support " + quoted(s->name) +
             "; a correspondence requires stable site IDs on both supports",
         path);
  }
  need(c.from != c.to, "X7", path + " relates " + quoted(c.from) + " to itself", path);
  need(c.from_sites.size() == c.to_sites.size(), "X5",
       path + " has " + std::to_string(c.from_sites.size()) + " sites on one side and " +
           std::to_string(c.to_sites.size()) + " on the other",
       path);
  need(!c.from_sites.empty(), "X7", path + " has no pairs", path);
}

void check_pairs(const Study& study, const Correspondence& c) {
  const std::string path = correspondence_path(c.name);
  const auto check_side = [&](const std::vector<std::int64_t>& ids, const Support& s) {
    const std::vector<std::int64_t> known = sorted(s.site_ids);
    for (const std::int64_t id : ids) {
      if (std::binary_search(known.begin(), known.end(), id)) continue;
      throw Error("X7",
                  path + ": site ID " + format_i64(id) + " is not a site of " + quoted(s.name),
                  path);
    }
    const auto twice = repeated(ids);
    need(!twice, "X7",
         twice ? path + ": site ID " + format_i64(*twice) + " of " + quoted(s.name) +
                     " is paired more than once"
               : "",
         path);
  };
  check_side(c.from_sites, *study.find_support(c.from));
  check_side(c.to_sites, *study.find_support(c.to));
}

bool names_object(const Study& study, const std::string& name) {
  return study.find_support(name) != nullptr || study.find_axis(name) != nullptr ||
         study.find_quantity(name) != nullptr || study.find_correspondence(name) != nullptr ||
         study.find_label(name) != nullptr || study.find_mesh_label(name) != nullptr ||
         study.find_frame(name) != nullptr;
}

void check_unused(const Study& study, const std::string& name, const std::string& path) {
  check_name(name, path);
  need(!names_object(study, name), "X3",
       quoted(name) + " already names a support, axis, quantity, correspondence, label or frame", path);
  need(!names_framed_vector(study, name), "X3",
       quoted(name) + " already names a vector in a frame", path);
}

void check_declarations(const Study& study) {
  check_metadata(study.metadata, study.version);
  need(study.metadata.ancestor_rows.empty() ||
           study.metadata.ancestor_rows.front() <= static_cast<std::int64_t>(study.rows.size()),
       "X10", "ancestor_row_counts names more rows than the file has", "ancestor_row_counts");
  std::set<std::string> names;
  const auto claim = [&](const std::string& name, const Shown& shown, const std::string& path) {
    check_shown(shown, path);
    need(names.insert(name).second, "X3",
         quoted(name) + " names more than one support, axis, quantity, correspondence, label or frame",
         path);
  };
  for (const Support& s : study.supports) {
    check_support_declared(s);
    claim(s.name, s.shown, support_path(s.name));
  }
  for (const Axis& a : study.axes) {
    check_axis_declared(a);
    claim(a.name, a.shown, axis_path(a.name));
  }
  for (const Quantity& q : study.quantities) {
    check_quantity_declared(study, q);
    claim(q.name, q.shown, quantity_path(q.name));
  }
  for (const Correspondence& c : study.correspondences) {
    check_correspondence_declared(study, c);
    claim(c.name, c.shown, correspondence_path(c.name));
  }
  for (const RowLabel& l : study.labels) {
    check_row_label_declared(l, study.rows.size());
    claim(l.name, l.shown, label_path(l.name));
  }
  for (const MeshLabel& l : study.mesh_labels) {
    check_mesh_label_declared(study, l);
    claim(l.name, l.shown, mesh_label_path(l.name));
  }
  for (const Frame& f : study.frames) {
    check_frame_declared(f);
    claim(f.name, f.shown, frame_path(f.name));
  }
  for (const Quantity& q : study.quantities) {
    if (q.component.frame.empty() || names.count(q.component.vector) == 0) continue;
    check_vector_name(study, q.component.vector, quantity_path(q.name));
  }
  check_links_declared(study);
  // Every quantity is in the study, so each relation is decided against all
  // of them, whatever order they were added or read in.
  for (const Quantity& q : study.quantities) check_relation_declared(study, q);
  // Likewise each vector's components, in one pass over the quantities.
  for (const Support& s : study.supports) check_placement(study, s);
  check_components(study);
  check_frames(study);
  for (const Support& s : study.supports) {
    if (s.position_fields()) position_components(study, s);
  }
  check_attribution(study);
}

void validate(const Study& study) {
  // A study in its file is decided there, part by part. What is declared can
  // have changed since, such as the version it is to be written for.
  if (study.stored) study.stored->check_all();
  if (study.stored || study.decided) {
    check_declarations(study);
    if (study.version == Version::V3_0) check_unmarked(study);
    return;
  }
  // The counts of a changing support's quantities come from its row offsets,
  // so the supports are decided whole before anything uses them.
  check_metadata(study.metadata, study.version);
  check_rows(study.rows);
  for (const Support& s : study.supports) {
    check_support(s);
    check_support_rows(s, study.rows.size());
  }
  check_declarations(study);
  for (const Axis& a : study.axes) {
    if (a.kind == AxisKind::Coordinates) check_coordinates(a);
  }
  for (const Quantity& q : study.quantities) check_values(q, quantity_path(q.name));
  for (const Correspondence& c : study.correspondences) check_pairs(study, c);
  for (const RowLabel& l : study.labels) check_row_codes(l);
  for (const MeshLabel& l : study.mesh_labels) check_mesh_label(study, l);
  check_links(study);
  check_relations(study);
  check_frame_numbers(study);
  for (const Quantity& q : study.quantities) {
    if (is_radius(study, q)) check_radius(q);
  }
  if (study.version == Version::V3_0) check_unmarked(study);
}

void check_unmarked_labels(const std::vector<std::string>& labels, const std::string& path) {
  need(labels.size() <= kMaxLabels, "X11",
       path + " has " + std::to_string(labels.size()) +
           " categories; an unmarked gamut/2 file holds at most " + std::to_string(kMaxLabels),
       path);
  for (const std::string& label : labels) {
    need(label.size() <= kMaxLabelBytes && internal::legal_netcdf_name(label), "X3",
         path + ": the category " + quoted(label) + " needs version 3.1 of gamut/2. In a file " +
             "for 3.0 a category has 1 to " + std::to_string(kMaxLabelBytes) + " bytes; " +
             internal::kLegalName,
         path);
  }
}

void check_unmarked_counts(const ChangingCounts& c, const std::string& path) {
  const auto most = [&](std::uint64_t n, std::size_t limit, const char* what) {
    need(n <= limit, "X11",
         path + " has " + count_text(n) + " " + what + "; an unmarked gamut/2 file holds at most " +
             count_text(limit),
         path);
  };
  most(c.instances, kMaxSites, "instances");
  most(c.sites, kMaxSites, "sites");
  most(c.rows, kMaxRows, "rows");
  most(c.samples, kMaxValues, "sites selected over its rows");
  most(c.cells, kMaxSites, "cells");
  most(c.cell_refs, kMaxValues, "cell site references");
  most(c.cell_samples, kMaxValues, "cells selected over its rows");
}

void check_unmarked_counts(const MovingCounts& c, const std::string& path) {
  check_unmarked_counts(ChangingCounts{c.instances, c.sites, c.rows, 0, c.dimensions}, path);
  ExtentProduct positions;
  for (const std::uint64_t n : {c.instances, c.sites, std::uint64_t(c.dimensions)}) {
    positions.multiply(n);
  }
  need(positions.fits(Version::V3_0), "X11",
       path + ": its positions [instances, sites, dimensions] have nonzero extents multiplying "
              "to more than " +
           count_text(kMaxValues) + ", the most values of an unmarked gamut/2 file",
       path);
}

void check_unmarked_kind(const Support& s) {
  need(s.reasons.empty(), "X2",
       support_path(s.name) + " has instances without sites and says why, which gamut/2 has from "
                              "version 3.1 on",
       support_path(s.name));
  need(!s.position_fields(), "X2",
       support_path(s.name) + " takes its positions from fields, which gamut/2 has from version 3.1 "
                              "on",
       support_path(s.name));
}

void check_unmarked(const Study& study) {
  const Metadata& m = study.metadata;
  need(!m.version_id && m.ancestors.empty() && m.added.empty() && !m.computed_from &&
           m.trained_on.empty() && m.derived_from.empty(),
       "X2",
       "an unmarked file has no version ids; gamut/2 has them from version 3.1 on",
       "version_id");
  need(!uses_frames(study), "X2",
       "an unmarked file has no frames and no reference values; gamut/2 has them from version 3.1 on",
       study.frames.empty() ? std::string("the study") : frame_path(study.frames.front().name));
  const auto display = [](const Shown& given, const std::string& path) {
    need(given.name.empty() && given.description.empty(), "X2",
         path + " has a " + (given.name.empty() ? "description" : "long name") +
             ", which gamut/2 has from version 3.1 on",
         path);
  };
  check_count(study.rows.size(), kMaxRows, "rows");
  check_count(study.supports.size(), kMaxSupports, "supports");
  check_count(study.axes.size(), kMaxAxes, "axes");
  check_count(study.quantities.size(), kMaxQuantities, "quantities");
  check_count(study.correspondences.size(), kMaxCorrespondences, "correspondences");
  check_count(study.labels.size(), kMaxRowLabels, "row labels");
  check_count(study.mesh_labels.size(), kMaxMeshLabels, "mesh labels");
  for (const Support& s : study.supports) {
    const std::string path = support_path(s.name);
    display(s.shown, path);
    check_unmarked_kind(s);
    if (s.changing()) {
      check_unmarked_counts(changing_counts(s), path);
      continue;
    }
    if (s.moving()) check_unmarked_counts(moving_counts(s), path);
    ChangingCounts c{0, s.site_ids.size(), 0, 0};
    if (s.cells) {
      c.cells = s.cells->ids.size();
      c.cell_refs = s.cells->node_ids.size();
    }
    check_unmarked_counts(c, path);
  }
  for (const Axis& a : study.axes) {
    const std::string path = axis_path(a.name);
    display(a.shown, path);
    check_count(a.size(), a.kind == AxisKind::Labels ? kMaxLabels : kMaxAxisLength,
                "positions of " + path);
    check_unmarked_labels(a.labels, path);
  }
  for (const RowLabel& l : study.labels) {
    display(l.shown, label_path(l.name));
    need(l.role == kCategoricalRole || !names_category(l.role), "X2",
         label_path(l.name) + " has the role " + quoted(l.role) +
             ", which gamut/2 has from version 3.1 on",
         label_path(l.name));
    check_unmarked_labels(l.categories, label_path(l.name));
  }
  for (const MeshLabel& l : study.mesh_labels) {
    display(l.shown, mesh_label_path(l.name));
    check_unmarked_labels(l.categories, mesh_label_path(l.name));
  }
  for (const Correspondence& c : study.correspondences) {
    display(c.shown, correspondence_path(c.name));
    check_count(c.from_sites.size(), kMaxSites, "pairs of " + correspondence_path(c.name));
  }
  for (const Quantity& q : study.quantities) {
    display(q.shown, quantity_path(q.name));
    check_size(shape_of(study, q), quantity_path(q.name), Version::V3_0);
    need(q.role.empty() || q.association == Association::Row, "X2",
         quantity_path(q.name) + " is a field with an input role, which gamut/2 has from version "
                                 "3.1 on",
         quantity_path(q.name));
    need(q.relation.method.size() <= kMaxUnmarkedMethodBytes, "X3",
         quantity_path(q.name) + ": its method has " + std::to_string(q.relation.method.size()) +
             " bytes. In a file for 3.0 it has at most " + std::to_string(kMaxUnmarkedMethodBytes) +
             "; more needs version 3.1 of gamut/2",
         quantity_path(q.name));
    q.reasons.each_block([&](std::size_t, const std::uint8_t* codes, std::size_t n) {
      need(std::none_of(codes, codes + n, [](std::uint8_t c) { return c > kMaxUnmarkedReason; }), "X12",
           quantity_path(q.name) + " has values that are missing because they are not applicable, a reason that "
                                   "gamut/2 has from version 3.1 on",
           quantity_path(q.name));
    });
  }
  if (study.attribution) {
    need(!study.metadata.note && !study.metadata.has_description() &&
             study.metadata.keyed_notes.empty(),
         "P7", "an unmarked prediction has no note, keyed notes or descriptive text; gamut/2 has "
               "them there from version 3.1 on", "attribution");
    need(!study.attribution->model_version_id && !study.attribution->query_version_id, "X2",
         "an unmarked prediction names no version ids of its sources", "attribution");
  }
  // What reading the study back would allocate.
  check_total_bytes(study, study.rows.size(), has_reasons);
}

void check_replacement_rows(const Study& study, std::uint64_t rows) {
  // A constant holds one value whatever the rows; every other quantity
  // holds values by row position.
  need(std::all_of(study.quantities.begin(), study.quantities.end(),
                   [](const Quantity& q) { return q.association == Association::Constant; }),
       "", "set the rows before adding any quantities other than constants", "row");
  need(study.labels.empty(), "",
       "set the rows before adding any row labels, which give a code for each row", "row");
  for (const Support& s : study.supports) {
    if (s.selecting()) {
      throw Error("", "set the rows before adding " + quoted(s.name) +
                          ", which selects an instance for each row",
                  "row");
    }
  }
  check_row_limits(study, rows);
}

void check_row_limits(const Study& study, std::uint64_t rows) {
  std::set<std::string> masked;
  for (const Quantity& q : study.quantities) {
    if (has_reasons(q)) masked.insert(q.name);
  }
  check_row_limits(study, rows, masked);
}

void check_row_limits(const Study& study, std::uint64_t rows, const std::set<std::string>& masked) {
  check_row_limits(study, rows, masked, ChangingPlan());
}

void check_row_limits(const Study& study, std::uint64_t rows, const std::set<std::string>& masked,
                      const ChangingPlan& plan) {
  if (study.version != Version::V3_0) return;
  check_count(rows, kMaxRows, "rows");
  for (const auto& planned : plan) {
    const std::string path = support_path(planned.first);
    const ChangingCounts& c = planned.second;
    const Support* found = study.find_support(planned.first);
    const Support& s =
        found != nullptr && found->moving() ? *found : changing_named(study, planned.first);
    need(c.rows == rows, "",
         path + " is planned for " + count_text(c.rows) + " rows, not " + count_text(rows), path);
    // A plan changes the counts of a support, never its width.
    need(c.dimensions == s.dimensions, "",
         path + " is planned with points of " + count_text(c.dimensions) +
             " coordinates and has points of " + count_text(s.dimensions),
         path);
    if (!s.moving()) {
      // Nor whether it has cells, only how many.
      need(c.has_cells == s.cells.has_value(), "",
           path + (s.cells ? " has cells and is planned without them"
                           : " has no cells and is planned with them"),
           path);
      check_changing_counts(c, path);
      check_unmarked_counts(c, path);
      continue;
    }
    // A moving support's plan grows its catalog only: the same sites and
    // cells, and values [row, site, ...] that pack no samples.
    need(!c.has_cells && c.cells == 0 && c.cell_refs == 0 && c.cell_samples == 0, "",
         path + " is a moving support planned with cell counts; its cells are the same in "
                "every row and counted as it holds them",
         path);
    need(c.samples == 0, "",
         path + " is a moving support planned with " + count_text(c.samples) +
             " sampled sites; its values are per row and site, so it plans none",
         path);
    need(c.sites == s.site_ids.size(), "",
         path + " is planned with " + count_text(c.sites) + " sites and has " +
             count_text(s.site_ids.size()) + "; a moving support keeps its sites",
         path);
    ExtentProduct positions;
    positions.multiply(c.instances);
    positions.multiply(c.sites);
    positions.multiply(c.dimensions);
    // Past kMaxValues the product is refused (X11) before the count is read.
    const MovingCounts planned_counts{c.instances, c.sites, c.rows, positions.values(),
                                      c.dimensions};
    check_moving_counts(planned_counts, path);
    check_unmarked_counts(planned_counts, path);
  }
  for (const Quantity& q : study.quantities) {
    check_size(shape_with(study, q, rows, &plan), quantity_path(q.name), study.version);
  }
  check_bytes(total_bytes(
      study, rows, [&](const Quantity& q) { return masked.count(q.name) == 1; }, &plan));
}

// Decided by division, never by multiplying the count, so no count
// overflows.
void check_bytes_with(const Study& study, Piece piece, std::uint64_t n, std::size_t dimensions) {
  // A support's width prices its sites, so it is decided before any count.
  if (piece == Piece::Support) check_dimensions(dimensions, "");
  if (study.version != Version::V3_0) return;
  const std::uint64_t held = total_bytes(study, study.rows.size(), has_reasons);
  const PieceBytes each = piece_bytes(piece, dimensions);
  check_bytes(held);
  need(n <= (kMaxTotalBytes - held) / each.unit, "X11",
       "the study holds " + std::to_string(held) + " bytes of values; " + std::to_string(n) +
           " " + each.elements + " of " + std::to_string(each.unit) +
           " bytes each would take it past the " + std::to_string(kMaxTotalBytes) +
           " gamut/2 reads",
       "");
}

void check_bytes_with(const Study& study, const ChangingCounts& c, const std::string& path) {
  check_changing_counts(c, path);
  if (study.version == Version::V3_0) check_unmarked_counts(c, path);
  // Within those limits the support's bytes, cells included, are below 2^32.
  const std::uint64_t cells =
      c.has_cells ? changing_cell_bytes(c.cells, c.cell_refs, c.instances, c.rows) : 0;
  check_selecting_room(study, c.rows,
                       catalog_bytes(c.instances, c.sites, c.rows, c.dimensions) + cells, path);
}

void check_moving_bytes_with(const Study& study, const MovingCounts& c, const std::string& path) {
  check_moving_counts(c, path);
  if (study.version == Version::V3_0) check_unmarked_counts(c, path);
  // Within those limits the support's bytes are below 2^32: no overflow.
  check_selecting_room(study, c.rows, moving_bytes(c.instances, c.sites, c.rows, c.dimensions),
                       path);
}

namespace {

// What adding the moving or changing support `s` first decides: not a
// prediction (P7), of the `kind` that `call` adds (no rule), its name free
// (X3) and room for one more support (X11).
void check_adding(const Study& study, const Support& s, SupportKind kind, const char* call) {
  const std::string path = support_path(s.name);
  need(!study.attribution, "P7",
       "a prediction holds the supports its attribution fixes; it takes no other support",
       "attribution");
  need(s.kind == kind, "",
       path + " is a " + support_kind_name(s) + " support; " + call + " adds a " +
           (kind == SupportKind::Moving ? "moving" : "changing") + " one",
       path);
  check_unused(study, s.name, path);
  check_room_for(study, study.supports.size(), kMaxSupports, "supports");
}

// The support `s`, decided apart from its group, joins `study` once its
// group is decided against it as check_links decides it.
void join_selecting(Study& study, Support s) {
  check_selecting_group(study, s);
  // Moving a support does not throw, so a push_back that fails to grow the
  // list leaves the study unchanged.
  static_assert(std::is_nothrow_move_constructible<Support>::value,
                "a support moves into its study without throwing");
  study.supports.push_back(std::move(s));
}

}  // namespace

void add_moving_support(Study& study, Support s) {
  check_adding(study, s, SupportKind::Moving, "add_moving_support");
  const std::string path = support_path(s.name);
  // The transport checked lengths before copying. Include any cells
  // already attached when charging this support to the study.
  check_support(s);
  const auto c = moving_counts(s);
  const auto cells = s.cells ? held_cell_bytes(*s.cells) : 0;
  check_selecting_room(study, c.rows,
                       moving_bytes(c.instances, c.sites, c.rows, c.dimensions) + cells, path);
  check_support_rows(s, study.rows.size());
  join_selecting(study, std::move(s));
}

void add_changing_support(Study& study, Support s) {
  check_adding(study, s, SupportKind::Changing, "add_changing_support");
  const std::string path = support_path(s.name);
  check_support(s);
  // Its offsets agree with its own selectors before they price it; the
  // room then decides its rows are the study's (X13).
  check_support_rows(s, s.selectors.size());
  const ChangingCounts c = changing_counts(s);
  const std::uint64_t cells =
      c.has_cells ? changing_cell_bytes(c.cells, c.cell_refs, c.instances, c.rows) : 0;
  check_selecting_room(study, c.rows,
                       catalog_bytes(c.instances, c.sites, c.rows, c.dimensions) + cells, path);
  join_selecting(study, std::move(s));
}

void check_catalog_counts(const CatalogCounts& c, const std::string& path) {
  check_catalog_size(c.instances, c.sites, c.selectors, c.reasons, path);
  check_dimensions(c.dimensions, path);
  need(c.geometry == c.instances + 1, "X13",
       path + " has " + count_text(c.geometry) + " geometry offsets for " +
           count_text(c.instances) + " instances; it has one more than its instances",
       path);
}

void check_catalog_bytes_with(const Study& study, const CatalogCounts& c, const std::string& path) {
  check_catalog_counts(c, path);
  check_selecting_room(study, c.selectors,
                       catalog_bytes(c.instances, c.sites, c.selectors, c.dimensions), path);
}

Before::Before(const Study& study)
    : supports_(study.supports.size()), axes_(study.axes.size()), quantities_(study.quantities.size()),
      correspondences_(study.correspondences.size()), labels_(study.labels.size()),
      mesh_labels_(study.mesh_labels.size()), frames_(study.frames.size()), spool_(study.spool),
      kept_(spool_ ? spool_->kept() : 0) {}

void Before::restore(Study& study) const {
  const auto back = [](auto& items, std::size_t n) {
    if (items.size() > n) items.erase(items.begin() + static_cast<std::ptrdiff_t>(n), items.end());
  };
  back(study.supports, supports_);
  back(study.axes, axes_);
  back(study.quantities, quantities_);
  back(study.correspondences, correspondences_);
  back(study.labels, labels_);
  back(study.mesh_labels, mesh_labels_);
  back(study.frames, frames_);
  if (spool_ != nullptr) spool_->take_back(kept_);
}

// The values of a quantity on their way into the study's file.
struct QuantitySupply::Spooled {
  std::shared_ptr<Spool> spool;
  std::vector<hsize_t> shape;
  std::variant<std::unique_ptr<SpoolWriter<double>>, std::unique_ptr<SpoolWriter<float>>,
               std::unique_ptr<SpoolWriter<std::int64_t>>>
      values;
  std::unique_ptr<SpoolWriter<std::uint8_t>> codes;   // from the first missing value on
};

namespace {
// A smaller quantity stays in memory until the study is written.
const std::uint64_t kSpooledBytes = std::uint64_t(1) << 20;
}  // namespace

QuantitySupply::~QuantitySupply() = default;
QuantitySupply::QuantitySupply(QuantitySupply&&) noexcept = default;
QuantitySupply& QuantitySupply::operator=(QuantitySupply&&) noexcept = default;

QuantitySupply::QuantitySupply(const Study& study, Quantity q)
    : q_(std::move(q)), path_(quantity_path(q_.name)), version_(study.version) {
  shape_ = check_joins(study, others_);
  const DType dtype = q_.values.dtype();
  if (!study.spool || shape_.size.values() < kSpooledBytes / dtype_size(dtype)) return;
  spooled_ = std::make_unique<Spooled>();
  spooled_->spool = spool_for(study);
  for (const Dimension& d : shape_.dims) spooled_->shape.push_back(d.extent);
  q_.values.visit([&](const auto& none) {
    using T = typename std::decay_t<decltype(none)>::value_type;
    spooled_->values =
        std::make_unique<SpoolWriter<T>>(spooled_->spool, q_.name, dtype, spooled_->shape);
  });
}

std::size_t QuantitySupply::written() const {
  if (!spooled_) return q_.values.size();
  return std::visit([](const auto& writer) { return writer->written(); }, spooled_->values);
}

QuantityShape QuantitySupply::check_joins(const Study& study, std::uint64_t& others) const {
  check_unused(study, q_.name, path_);
  check_room_for(study, study.quantities.size(), kMaxQuantities, "quantities");
  QuantityShape shape = check_quantity_shape(study, q_);
  // With the reasons supplied so far: none at the declaration, all of them
  // when it joins the study.
  check_declaration(q_, q_.role, q_.lower, q_.upper);
  if (!q_.component.empty()) check_components(study, &q_);
  if (study.version == Version::V3_0) {
    others = total_bytes(study, study.rows.size(), has_reasons);
    check_bytes(others + quantity_bytes(shape.size.values(), q_.values.dtype(), has_reasons(q_)));
  }
  return shape;
}

void QuantitySupply::check_room(std::size_t n) const {
  const std::size_t at = written();
  // at <= expected(), so nothing overflows.
  if (n > expected() - at) {
    throw Error("X5",
                path_ + ": values " + std::to_string(at) + " to " + std::to_string(at + n - 1) +
                    " reach past its " + std::to_string(expected()) + " values",
                path_);
  }
}

void QuantitySupply::check_whole(std::size_t n, std::size_t n_codes) const {
  check_count_of(n, expected(), path_);
  check_reason_count(n_codes, n, path_);
}

void QuantitySupply::check_block(std::int64_t first, std::size_t n, std::size_t n_codes) const {
  const std::size_t at = written();
  if (first < 0 || static_cast<std::uint64_t>(first) != at) {
    throw Error("", "the values of " + quoted(q_.name) +
                        " are written in order; the next block begins at value " +
                        std::to_string(at) + ", not " + std::to_string(first));
  }
  if (n == 0) throw Error("", "a block holds at least one value");
  check_room(n);
  check_reason_count(n_codes, n, path_);
}

void QuantitySupply::append(const double* values, std::size_t n, const std::uint8_t* reasons) {
  append_as(values, n, reasons);
}

void QuantitySupply::append(const float* values, std::size_t n, const std::uint8_t* reasons) {
  append_as(values, n, reasons);
}

void QuantitySupply::append(const std::int64_t* values, std::size_t n,
                            const std::uint8_t* reasons) {
  append_as(values, n, reasons);
}

template <class T>
void QuantitySupply::append_as(const T* values, std::size_t n, const std::uint8_t* reasons) {
  // The declared type, decided before any value is read: a block of another
  // type is never converted into it.
  Array<T>* held = q_.values.as<T>();
  if (held == nullptr) {
    throw Error("", quoted(q_.name) + " is declared with " + dtype_name(q_.values.dtype()) +
                        " values and is given " + dtype_name(value_dtype<T>()) +
                        " values; values are never converted");
  }
  if (n == 0) return;
  check_room(n);
  // Each value is decided at its place in the whole quantity, read where
  // the caller holds it, before anything changes.
  const std::size_t at = written();
  bool missing = false;
  for (std::size_t k = 0; k < n; ++k) {
    const std::uint8_t code = reasons == nullptr ? kPresent : reasons[k];
    check_value(values[k], code, at + k, path_);
    missing = missing || code != kPresent;
  }
  if (spooled_) {
    Spooled& s = *spooled_;
    if (s.codes) s.codes->need_whole();
    if (missing && !s.codes) {
      s.codes = std::make_unique<SpoolWriter<std::uint8_t>>(s.spool, "gamut_reason_" + q_.name,
                                                            DType::UInt8, s.shape);
      s.codes->append_same(kPresent, at);
    }
    std::get<std::unique_ptr<SpoolWriter<T>>>(s.values)->append(values, n);
    if (s.codes && reasons == nullptr) s.codes->append_same(kPresent, n);
    if (s.codes && reasons != nullptr) s.codes->append(reasons, n);
    return;
  }
  // The first missing value starts the plane, a code of 0 for each value
  // before it, once the study can hold it; explicit zeros alone never do.
  // An int64 value is never missing, so an int64 quantity never starts one.
  const bool start = missing && q_.reasons.empty();
  std::vector<std::uint8_t> started;
  if (start) {
    if (version_ == Version::V3_0) {
      check_bytes(others_ + quantity_bytes(expected(), value_dtype<T>(), true));
    }
    started.reserve(expected());
    started.assign(at, kPresent);
  }
  std::vector<T>* out = &held->edit();
  // Delay the reservation until the first block and its counts have
  // passed. After this point neither vector needs to allocate.
  if (at == 0) out->reserve(expected());
  if (start) q_.reasons.edit().swap(started);
  out->insert(out->end(), values, values + n);
  // Starting a plane in the first block has no prefix of present codes.
  if (!start && q_.reasons.empty()) return;
  std::vector<std::uint8_t>& codes = q_.reasons.edit();
  if (reasons == nullptr) {
    codes.insert(codes.end(), n, kPresent);
  } else {
    codes.insert(codes.end(), reasons, reasons + n);
  }
}

void QuantitySupply::add_to(Study& study) {
  if (written() != expected()) {
    throw Error("X5",
                path_ + ": " + std::to_string(written()) + " of its " +
                    std::to_string(expected()) + " values are written; the next is value " +
                    std::to_string(written()),
                path_);
  }
  if (spooled_) {
    std::visit([&](const auto& writer) { q_.values = writer->array(); }, spooled_->values);
    if (spooled_->codes) q_.reasons = spooled_->codes->array();
  }
  // Decided against `study` as it is now, not as it was at the declaration,
  // and as check_quantity decides a quantity: the shape again, then the
  // values against it.
  std::uint64_t others = 0;
  check_count_of(written(), check_joins(study, others).size.values(), path_);
  check_values(q_, path_);
  // Moving a quantity does not throw, so a push_back that fails to grow
  // the list leaves it here, unmoved.
  static_assert(std::is_nothrow_move_constructible<Quantity>::value,
                "a supplied quantity moves into its study without throwing");
  study.quantities.push_back(std::move(q_));
  if (spooled_) {
    std::visit([](const auto& writer) { writer->keep(); }, spooled_->values);
    if (spooled_->codes) spooled_->codes->keep();
  }
}

}  // namespace exchange
}  // namespace gamut_core
