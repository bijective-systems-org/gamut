// The validation of a gamut-draft/2 study (SPEC.md section 2), shared by
// the builder, the writer and the reader.
#include "study.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <set>
#include <type_traits>
#include <utility>

#include "names.hpp"
#include "types.hpp"
#include "units.hpp"

namespace gamut_core {
namespace exchange {

const char kDraftFormat[] = "gamut-draft/2";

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
       "the study holds " + std::to_string(n) + " " + what + "; this draft reads at most " +
           std::to_string(most),
       "");
}

template <class T>
const T* find_named(const std::vector<T>& items, const std::string& name) {
  for (const T& item : items) {
    if (item.name == name) return &item;
  }
  return nullptr;
}

// The nonzero extents of a quantity, the rows among them, multiply to at
// most kMaxValues, so an extent of 0 hides no oversized shape and a
// revision cannot grow one.
void check_size(const QuantityShape& shape, const std::string& path) {
  need(shape.size.fits(), "X11",
       path + ": its nonzero extents (rows, sites, fixed axes) multiply to more than " +
           std::to_string(kMaxValues) + ", the most values this draft reads",
       path);
}

// The bytes of one element of each numeric dataset (SPEC.md section 5): a
// row ID; a site's ID and point; an axis position, a float64 coordinate or
// the int64 position of a label; a correspondence's pair of IDs.
const std::uint64_t kRowBytes = 8;
const std::uint64_t kSiteBytes = 24;
const std::uint64_t kPositionBytes = 8;
const std::uint64_t kPairBytes = 16;

// The bytes of a quantity's `values` values, and of a byte of reason per
// value when it is `masked`.
std::uint64_t quantity_bytes(std::uint64_t values, bool masked) {
  return std::uint64_t(masked ? 9 : 8) * values;
}

// What reading the study back with `rows` rows would allocate, the rows
// counted in place of the study's own; a quantity `masked` holds also has a
// byte of reason per value. The one count of the bytes read in total that
// the builders, a revision and validation decide. Every term is within its
// own limit when this runs, so the sum, with one quantity more, is below
// 2^42: 8 x 2^24 + 64 x 24 x 2^24 + 64 x 8 x 2^24 + 1024 x 9 x 2^28
// + 64 x 16 x 2^24.
template <class Masked>
std::uint64_t total_bytes(const Study& study, std::uint64_t rows, Masked masked) {
  std::uint64_t bytes = kRowBytes * rows;
  for (const Support& s : study.supports) bytes += kSiteBytes * std::uint64_t(s.site_ids.size());
  for (const Axis& a : study.axes) bytes += kPositionBytes * std::uint64_t(a.size());
  for (const Quantity& q : study.quantities) {
    bytes += quantity_bytes(shape_of(study, q, rows).size.values(), masked(q));
  }
  for (const Correspondence& c : study.correspondences) {
    bytes += kPairBytes * std::uint64_t(c.from_sites.size());
  }
  return bytes;
}

// The bytes of one element of `piece`, and what its elements are called.
struct PieceBytes {
  std::uint64_t unit;
  const char* elements;
};

PieceBytes piece_bytes(Piece piece) {
  switch (piece) {
    case Piece::Support: return {kSiteBytes, "sites"};
    case Piece::Axis: return {kPositionBytes, "axis positions"};
    case Piece::Correspondence: break;
  }
  return {kPairBytes, "pairs"};
}

// The cap on the bytes read in total.
void check_bytes(std::uint64_t bytes) {
  need(bytes <= kMaxTotalBytes, "X11",
       "the study holds " + std::to_string(bytes) + " bytes of values; this draft reads at most " +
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

const char* reason_name(std::uint8_t code) {
  switch (code) {
    case kNotObserved: return "not observed";
    case kFailed: return "failed";
    case kWithheld: return "withheld";
    default: return "unknown";
  }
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

std::string support_path(const std::string& name) { return "support/" + name; }
std::string axis_path(const std::string& name) { return "axis/" + name; }
std::string quantity_path(const std::string& name) { return "quantity/" + name; }
std::string correspondence_path(const std::string& name) { return "correspondence/" + name; }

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
  const std::uint64_t over = std::uint64_t(kMaxValues) + 1;
  // nonzero_ <= over / extent, so the product is at most over.
  nonzero_ = nonzero_ > over / extent ? over : nonzero_ * extent;
}

ExtentProduct QuantityShape::trailing(std::size_t from) const {
  ExtentProduct p;
  for (std::size_t d = from; d < dims.size(); ++d) p.multiply(dims[d].extent);
  return p;
}

QuantityShape shape_of(const Study& study, const Quantity& q, std::uint64_t rows) {
  const std::string path = quantity_path(q.name);
  QuantityShape shape;
  shape.dims.reserve(2 + q.axes.size());
  shape.dims.push_back({DimensionRole::Row, "row", rows});
  if (q.association == Association::Node) {
    const Support* s = study.find_support(q.support);
    need(s != nullptr, "X3",
         path + " is defined on the support " + quoted(q.support) +
             ", which the study does not hold",
         path);
    shape.dims.push_back({DimensionRole::Sites, q.support, s->site_ids.size()});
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

QuantityShape shape_of(const Study& study, const Quantity& q) {
  return shape_of(study, q, study.rows.size());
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
  b.rows = row_positions(study, row_ids, "", "the study");
  b.shape.dims[0].extent = b.rows.size();
  for (const Dimension& d : b.shape.dims) b.shape.size.multiply(d.extent);
  return b;
}

bool operator==(const Attribution& a, const Attribution& b) {
  return a.op == b.op && a.model_id == b.model_id && a.model_revision == b.model_revision &&
         a.query_id == b.query_id && a.query_revision == b.query_revision &&
         a.input == b.input && a.output == b.output;
}

// The message is built only for the value refused.
void check_numbers(const std::vector<double>& values, const std::string& what,
                   const std::string& path) {
  for (std::size_t i = 0; i < values.size(); ++i) {
    const double v = values[i];
    if (std::isfinite(v) && v != kNetcdfFillDouble) continue;
    throw Error("X8",
                path + ": " + what + " " + std::to_string(i) + " is " + format_f64(v) +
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
  need(units_parse(units), "X9",
       path + ": the units " + quoted(units) +
           " do not parse by the grammar of gamut/1 section 13 (1 for dimensionless)",
       path);
}

void check_metadata(const Metadata& m) {
  check_text(m.file_id, "file_id", kMaxFileIdBytes);
  check_text(m.note, "note", kMaxTextBytes);
  check_text(m.marking, "marking", kMaxTextBytes);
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

// The shape a prediction has: its own identity, no parent, the two supports
// and the two quantities it names, the input on one support and the output
// on the other, and nothing else. The values are not recomputed.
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
  identity(a.op, "the operator");
  identity(a.model_id, "the model's file_id");
  identity(a.query_id, "the query's file_id");
  need(a.model_revision >= 1 && a.query_revision >= 1, "P7",
       "the model's and the query's revisions are 1 or more", path);
  check_distinct_sources(a.model_id, a.model_revision, a.query_id, a.query_revision, path);
  const Metadata& m = study.metadata;
  need(m.file_id && m.revision && !m.parent_revision, "P7",
       "a prediction has a file_id and revision of its own and no parent revision", path);
  need(*m.file_id != a.model_id && *m.file_id != a.query_id, "P5",
       "the prediction's file_id " + quoted(*m.file_id) +
           " is the model's or the query's; a prediction is a new study",
       "file_id");
  need(study.supports.size() == 2 && study.quantities.size() == 2 &&
           study.correspondences.empty() && study.axes.empty(),
       "P7",
       "a prediction holds its two supports and its two quantities and nothing else", path);
  const Quantity* in = study.find_quantity(a.input);
  const Quantity* out = study.find_quantity(a.output);
  need(in != nullptr && out != nullptr && in != out, "P7",
       "the input " + quoted(a.input) + " and the output " + quoted(a.output) +
           " are not two quantities of the prediction",
       path);
  need(in->association == Association::Node && out->association == Association::Node &&
           in->axes.empty() && out->axes.empty() && in->support != out->support,
       "P7",
       "the input and the output are node quantities without fixed axes on two different "
       "supports",
       path);
  need(in->reasons.empty() && out->reasons.empty(), "P7",
       "a prediction is made from present inputs only and holds no missing value", path);
}

void check_rows(const std::vector<std::int64_t>& rows) {
  check_count(rows.size(), kMaxRows, "rows");
  check_nonnegative(rows, "row ID", "row");
  const auto twice = repeated(rows);
  need(!twice, "X7", twice ? "row ID " + format_i64(*twice) + " appears more than once" : "",
       "row");
}

void check_site_counts(std::size_t sites, std::size_t coordinates, const std::string& path) {
  need(sites <= kMaxSites, "X11",
       path + " has " + std::to_string(sites) + " sites; this draft reads at most " +
           std::to_string(kMaxSites),
       path);
  need(coordinates == 2 * sites, "X5",
       path + " has " + std::to_string(sites) + " sites and " +
           std::to_string(coordinates) + " coordinates; each site has 2",
       path);
}

void check_support(const Support& s) {
  const std::string path = support_path(s.name);
  check_name(s.name, path);
  check_units(s.units, path);
  check_site_counts(s.site_ids.size(), s.points.size(), path);
  check_numbers(s.points, "coordinate", path);
  check_nonnegative(s.site_ids, path + ": site ID", path);
  const auto twice = repeated(s.site_ids);
  need(!twice, "X7",
       twice ? path + ": site ID " + format_i64(*twice) + " appears more than once" : "", path);
}

void check_axis(const Axis& a) {
  const std::string path = axis_path(a.name);
  check_name(a.name, path);
  if (a.kind == AxisKind::Coordinates) {
    check_units(a.units, path);
    need(a.labels.empty(), "X2", path + " is a coordinate axis and has no labels", path);
    need(a.coordinates.size() <= kMaxAxisLength, "X11",
         path + " has " + std::to_string(a.coordinates.size()) +
             " coordinates; this draft reads at most " + std::to_string(kMaxAxisLength),
         path);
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
    return;
  }
  need(a.units.empty() && a.coordinates.empty(), "X2",
       path + " is a label axis; it has labels, and neither coordinates nor units", path);
  need(a.labels.size() <= kMaxLabels, "X11",
       path + " has " + std::to_string(a.labels.size()) + " labels; this draft reads at most " +
           std::to_string(kMaxLabels),
       path);
  for (const std::string& label : a.labels) {
    need(!label.empty() && label.size() <= kMaxLabelBytes, "X3",
         path + ": a label is 1 to " + std::to_string(kMaxLabelBytes) + " bytes", path);
    need(internal::legal_netcdf_name(label), "X3",
         path + ": " + quoted(label) + " is not a legal label; " + internal::kLegalName, path);
  }
  std::vector<std::string> order = a.labels;
  std::sort(order.begin(), order.end());
  const auto twice = std::adjacent_find(order.begin(), order.end());
  need(twice == order.end(), "X7",
       twice == order.end() ? std::string()
                            : path + ": the label " + quoted(*twice) + " appears more than once",
       path);
}

QuantityShape check_quantity_shape(const Study& study, const Quantity& q) {
  const std::string path = quantity_path(q.name);
  check_name(q.name, path);
  check_units(q.units, path);
  if (q.association == Association::Row) {
    need(q.support.empty(), "X3", path + " belongs to the rows alone and names no support",
         path);
  }
  need(q.axes.size() <= kMaxQuantityAxes, "X11",
       path + " has " + std::to_string(q.axes.size()) +
           " fixed axes; this draft reads at most " + std::to_string(kMaxQuantityAxes),
       path);
  std::set<std::string> seen;
  for (const std::string& axis : q.axes) {
    need(seen.insert(axis).second, "X3",
         path + " has the axis " + quoted(axis) +
             " more than once; the fixed axes of a quantity are different axes",
         path);
  }
  QuantityShape shape = shape_of(study, q);
  check_size(shape, path);
  return shape;
}

void check_value_count(const QuantityShape& shape, std::uint64_t n, const std::string& path) {
  check_count_of(n, shape.size.values(), path);
}

void check_values(const Quantity& q, const std::string& path) {
  if (q.reasons.empty()) {
    check_numbers(q.values, "value", path);
    return;
  }
  need(q.reasons.size() == q.values.size(), "X5",
       path + " has " + std::to_string(q.reasons.size()) + " reason codes for " +
           std::to_string(q.values.size()) + " values; a reason plane has its quantity's shape",
       path);
  bool missing = false;
  for (std::size_t i = 0; i < q.values.size(); ++i) {
    check_value(q.values[i], q.reasons[i], i, path);
    missing = missing || q.reasons[i] != kPresent;
  }
  need(missing, "X12",
       path + " has a reason plane in which every value is present; an all-present quantity "
              "has none",
       path);
}

void check_value(double v, std::uint8_t code, std::uint64_t index, const std::string& path) {
  if (code == kPresent) {
    if (std::isfinite(v) && v != kNetcdfFillDouble) return;
    throw Error("X8",
                path + ": value " + std::to_string(index) + " is present and is " +
                    format_f64(v) +
                    "; every present value is finite and not the netCDF default fill value " +
                    format_f64(kNetcdfFillDouble),
                path);
  }
  if (code > kMaxReason) {
    throw Error("X12",
                path + ": value " + std::to_string(index) + " has the reason code " +
                    std::to_string(code) +
                    "; a code is 0 (present), 1 (not observed), 2 (failed) or 3 (withheld)",
                path);
  }
  if (!std::isnan(v)) {
    throw Error("X12",
                path + ": value " + std::to_string(index) + " is missing (" + reason_name(code) +
                    ") and holds " + format_f64(v) + "; a missing value is NaN",
                path);
  }
}

void check_quantity(const Study& study, const Quantity& q) {
  const std::string path = quantity_path(q.name);
  check_value_count(check_quantity_shape(study, q), q.values.size(), path);
  check_values(q, path);
}

void check_correspondence(const Study& study, const Correspondence& c) {
  const std::string path = correspondence_path(c.name);
  check_name(c.name, path);
  const Support* from = study.find_support(c.from);
  const Support* to = study.find_support(c.to);
  need(from != nullptr, "X3", path + " is from " + quoted(c.from) + ", which is not a support",
       path);
  need(to != nullptr, "X3", path + " is to " + quoted(c.to) + ", which is not a support", path);
  need(c.from != c.to, "X7", path + " relates " + quoted(c.from) + " to itself", path);
  need(c.from_sites.size() == c.to_sites.size(), "X5",
       path + " has " + std::to_string(c.from_sites.size()) + " sites on one side and " +
           std::to_string(c.to_sites.size()) + " on the other",
       path);
  need(!c.from_sites.empty(), "X7", path + " has no pairs", path);
  need(c.from_sites.size() <= kMaxSites, "X11", path + " has more pairs than this draft reads",
       path);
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
  check_side(c.from_sites, *from);
  check_side(c.to_sites, *to);
}

void check_unused(const Study& study, const std::string& name, const std::string& path) {
  check_name(name, path);
  need(study.find_support(name) == nullptr && study.find_axis(name) == nullptr &&
           study.find_quantity(name) == nullptr && study.find_correspondence(name) == nullptr,
       "X3", quoted(name) + " already names a support, axis, quantity or correspondence", path);
}

void validate(const Study& study) {
  check_metadata(study.metadata);
  check_rows(study.rows);
  check_count(study.supports.size(), kMaxSupports, "supports");
  check_count(study.axes.size(), kMaxAxes, "axes");
  check_count(study.quantities.size(), kMaxQuantities, "quantities");
  check_count(study.correspondences.size(), kMaxCorrespondences, "correspondences");

  std::set<std::string> names;
  const auto claim = [&](const std::string& name, const std::string& path) {
    need(names.insert(name).second, "X3",
         quoted(name) + " names more than one support, axis, quantity or correspondence", path);
  };
  for (const Support& s : study.supports) {
    check_support(s);
    claim(s.name, support_path(s.name));
  }
  for (const Axis& a : study.axes) {
    check_axis(a);
    claim(a.name, axis_path(a.name));
  }
  for (const Quantity& q : study.quantities) {
    check_quantity(study, q);
    claim(q.name, quantity_path(q.name));
  }
  for (const Correspondence& c : study.correspondences) {
    check_correspondence(study, c);
    claim(c.name, correspondence_path(c.name));
  }
  // Each quantity now holds exactly what its axes need, so this counts
  // what reading the study back would allocate.
  check_total_bytes(study, study.rows.size(), has_reasons);
  check_attribution(study);
}

void check_row_limits(const Study& study, std::uint64_t rows) {
  std::set<std::string> masked;
  for (const Quantity& q : study.quantities) {
    if (has_reasons(q)) masked.insert(q.name);
  }
  check_row_limits(study, rows, masked);
}

void check_row_limits(const Study& study, std::uint64_t rows, const std::set<std::string>& masked) {
  check_count(rows, kMaxRows, "rows");
  for (const Quantity& q : study.quantities) {
    check_size(shape_of(study, q, rows), quantity_path(q.name));
  }
  check_total_bytes(study, rows, [&](const Quantity& q) { return masked.count(q.name) == 1; });
}

// Decided by division, never by multiplying the count, so no count
// overflows.
void check_bytes_with(const Study& study, Piece piece, std::uint64_t n) {
  const std::uint64_t held = total_bytes(study, study.rows.size(), has_reasons);
  const PieceBytes each = piece_bytes(piece);
  check_bytes(held);
  need(n <= (kMaxTotalBytes - held) / each.unit, "X11",
       "the study holds " + std::to_string(held) + " bytes of values; " + std::to_string(n) +
           " " + each.elements + " of " + std::to_string(each.unit) +
           " bytes each would take it past the " + std::to_string(kMaxTotalBytes) +
           " this draft reads",
       "");
}

QuantitySupply::QuantitySupply(const Study& study, Quantity q)
    : q_(std::move(q)), path_(quantity_path(q_.name)) {
  // check_quantity_shape bounds it by kMaxValues.
  expected_ = static_cast<std::size_t>(check_joins(study, others_));
}

std::uint64_t QuantitySupply::check_joins(const Study& study, std::uint64_t& others) const {
  check_unused(study, q_.name, path_);
  check_count(study.quantities.size() + 1, kMaxQuantities, "quantities");
  const std::uint64_t values = check_quantity_shape(study, q_).size.values();
  const std::uint64_t held = total_bytes(study, study.rows.size(), has_reasons);
  check_bytes(held + quantity_bytes(values, has_reasons(q_)));
  others = held;
  return values;
}

void QuantitySupply::check_room(std::size_t n) const {
  const std::size_t at = written();
  // at <= expected_, and both are at most kMaxValues.
  if (n > expected_ - at) {
    throw Error("X5",
                path_ + ": values " + std::to_string(at) + " to " + std::to_string(at + n - 1) +
                    " reach past its " + std::to_string(expected_) + " values",
                path_);
  }
}

void QuantitySupply::check_whole(std::size_t n, std::size_t n_codes) const {
  check_count_of(n, expected_, path_);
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
  // The first missing value starts the plane, a code of 0 for each value
  // before it, once the study can hold it; explicit zeros alone never do.
  const bool start = missing && q_.reasons.empty();
  std::vector<std::uint8_t> started;
  if (start) {
    check_bytes(others_ + quantity_bytes(expected_, true));
    started.reserve(expected_);
    started.assign(at, kPresent);
  }
  // Delay the reservation until the first block and its counts have
  // passed. After this point neither vector needs to allocate.
  if (at == 0) q_.values.reserve(expected_);
  if (start) q_.reasons.swap(started);
  q_.values.insert(q_.values.end(), values, values + n);
  // Starting a plane in the first block has no prefix of present codes.
  if (!start && q_.reasons.empty()) return;
  if (reasons == nullptr) {
    q_.reasons.insert(q_.reasons.end(), n, kPresent);
  } else {
    q_.reasons.insert(q_.reasons.end(), reasons, reasons + n);
  }
}

void QuantitySupply::add_to(Study& study) {
  if (written() != expected_) {
    throw Error("X5",
                path_ + ": " + std::to_string(written()) + " of its " +
                    std::to_string(expected_) + " values are written; the next is value " +
                    std::to_string(written()),
                path_);
  }
  // Decided against `study` as it is now, not as it was at the declaration,
  // and as check_quantity decides a quantity: the shape again, then the
  // values against it.
  std::uint64_t others = 0;
  check_count_of(written(), check_joins(study, others), path_);
  check_values(q_, path_);
  // Moving a quantity does not throw, so a push_back that fails to grow
  // the list leaves it here, unmoved.
  static_assert(std::is_nothrow_move_constructible<Quantity>::value,
                "a supplied quantity moves into its study without throwing");
  study.quantities.push_back(std::move(q_));
}

}  // namespace exchange
}  // namespace gamut_core
