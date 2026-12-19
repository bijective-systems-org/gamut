// The HDF5 mapping of gamut-draft/2 files (SPEC.md sections 3 and 7.1): a
// study or a model, each with its writer, and one reader that checks every
// object of the layout before it hands the study or model to the same
// validation its writer uses.
#include "study.hpp"

#include <hdf5.h>

#include <algorithm>
#include <initializer_list>
#include <map>
#include <set>
#include <utility>

#include "h5.hpp"
#include "model.hpp"
#include "names.hpp"
#include "types.hpp"

namespace gamut_core {
namespace exchange {

namespace {

using internal::DsetInfo;
using internal::File;
using internal::Id;
using internal::RawAttr;

// The names of the layout.
const char kMarkerAttr[] = "gamut_draft";
const char kKindAttr[] = "gamut_kind";
const char kUnitsAttr[] = "units";
const char kSupportAttr[] = "gamut_support";
// A quantity's fixed axes and a label axis's labels, each a list joined by
// kNameSeparator.
const char kAxesAttr[] = "gamut_axes";
const char kLabelsAttr[] = "gamut_labels";
const char kFromAttr[] = "gamut_from";
const char kToAttr[] = "gamut_to";
const char kFileIdAttr[] = "file_id";
const char kRevisionAttr[] = "revision";
const char kParentAttr[] = "parent_revision";
const char kNoteAttr[] = "note";
const char kMarkingAttr[] = "marking";
// What a file holds: absent for a study, kModelContent for a model.
const char kContentAttr[] = "gamut_content";
const char kModelContent[] = "model";
// A prediction's attribution at the root of its study; the operator and
// the two ports also on a model's weights.
const char kOperatorAttr[] = "gamut_operator";
const char kModelIdAttr[] = "gamut_model_id";
const char kModelRevisionAttr[] = "gamut_model_revision";
const char kQueryIdAttr[] = "gamut_query_id";
const char kQueryRevisionAttr[] = "gamut_query_revision";
const char kInputAttr[] = "gamut_input";
const char kOutputAttr[] = "gamut_output";
const char kInputUnitsAttr[] = "gamut_input_units";
const char kInputSupportAttr[] = "gamut_input_support";
const char kOutputUnitsAttr[] = "gamut_output_units";
const char kOutputSupportAttr[] = "gamut_output_support";
const char kWeights[] = "gamut_weights";
const char kBias[] = "gamut_bias";
const char kRow[] = "row";
const char kXyDim[] = "gamut_xy";
const char kEndDim[] = "gamut_end";
const char kPointsPrefix[] = "gamut_points_";
const char kPairsPrefix[] = "gamut_pairs_";
// A quantity's reason plane, present only when a value is missing.
const char kReasonPrefix[] = "gamut_reason_";
// A changing support S (SPEC.md 2.9): its catalog's site IDs, geometry
// offsets, a selector per row and the row offsets its quantities share;
// the dimensions of its stored sites, of its geometry and of the sites its
// rows select; and the row offsets' dimension, rows + 1, which every
// changing support shares.
const char kIdsPrefix[] = "gamut_ids_";
const char kGeometryPrefix[] = "gamut_geometry_";
const char kSelectorPrefix[] = "gamut_selector_";
const char kOffsetsPrefix[] = "gamut_offsets_";
const char kSitesPrefix[] = "gamut_sites_";
const char kBoundaryPrefix[] = "gamut_boundary_";
const char kSamplesPrefix[] = "gamut_samples_";
const char kRowBoundaryDim[] = "gamut_row_boundary";
// How netCDF-C names a dimension that has no coordinate variable.
const char kDimensionPhrase[] = "This is a netCDF dimension but not a netCDF variable.";

// The values of gamut_kind.
const char kSupportKind[] = "support";
const char kPointsKind[] = "points";
const char kChangingKind[] = "changing";
const char kIdsKind[] = "ids";
const char kGeometryKind[] = "geometry";
const char kSelectorKind[] = "selector";
const char kOffsetsKind[] = "offsets";
const char kCoordinatesKind[] = "coordinates";
const char kLabelsKind[] = "labels";
// A row quantity without fixed axes, one with them, a node quantity.
const char kScalarKind[] = "scalar";
const char kArrayKind[] = "array";
const char kNodeKind[] = "node";
const char kCorrespondenceKind[] = "correspondence";
const char kReasonsKind[] = "reasons";
const char kWeightsKind[] = "weights";
const char kBiasKind[] = "bias";

// The paths a model's refusals carry.
const char kWeightsPath[] = "operator/weights";
const char kBiasPath[] = "operator/bias";

// HDF5 and netCDF attributes that carry the layout, not the study.
const std::set<std::string> kMachinery = {"CLASS", "NAME", "REFERENCE_LIST", "DIMENSION_LIST",
                                          "_NCProperties"};

void need(bool ok, const char* rule, const std::string& message, const std::string& path) {
  if (!ok) throw Error(rule, message, path);
}

std::string quoted(const std::string& s) { return "\"" + s + "\""; }
std::string at_root(const std::string& name) { return "/" + name; }
std::string points_of(const std::string& support) { return kPointsPrefix + support; }
std::string pairs_of(const std::string& correspondence) { return kPairsPrefix + correspondence; }
std::string reasons_of(const std::string& quantity) { return kReasonPrefix + quantity; }
std::string ids_of(const std::string& support) { return kIdsPrefix + support; }
std::string geometry_of(const std::string& support) { return kGeometryPrefix + support; }
std::string selector_of(const std::string& support) { return kSelectorPrefix + support; }
std::string offsets_of(const std::string& support) { return kOffsetsPrefix + support; }
std::string sites_of(const std::string& support) { return kSitesPrefix + support; }
std::string boundary_of(const std::string& support) { return kBoundaryPrefix + support; }
std::string samples_of(const std::string& support) { return kSamplesPrefix + support; }
// The dimension scale of a quantity's dimension: its own name, or for the
// sites a changing support's rows select, that support's samples dimension.
std::string scale_of(const Dimension& d) {
  return d.role == DimensionRole::Samples ? samples_of(d.name) : d.name;
}
bool any_changing(const std::vector<Support>& supports) {
  return std::any_of(supports.begin(), supports.end(),
                     [](const Support& s) { return s.changing(); });
}
std::string extents_text(const std::vector<hsize_t>& extents) {
  std::string out;
  for (std::size_t k = 0; k < extents.size(); ++k) {
    out += (k == 0 ? "" : " x ") + std::to_string(extents[k]);
  }
  return out;
}
bool starts_with(const std::string& s, const std::string& prefix) {
  return s.compare(0, prefix.size(), prefix) == 0;
}
hsize_t extent(std::size_t n) { return static_cast<hsize_t>(n); }
std::string layout_name(H5D_layout_t layout) {
  switch (layout) {
    case H5D_COMPACT: return "compact";
    case H5D_CONTIGUOUS: return "contiguous";
    case H5D_CHUNKED: return "chunked";
    case H5D_VIRTUAL: return "virtual";
    default: return "unknown";
  }
}
AttrValue text(const std::string& s) { return AttrValue::text(s); }

// --- writing -------------------------------------------------------------

// A coordinate variable: the dimension `name` and its n values.
void write_coordinate(File& f, const std::string& name, DType dtype, std::size_t n,
                      const void* data) {
  const std::string path = at_root(name);
  f.create_dataset(path, dtype, 0, {extent(n)}, {}, {}, {}, true);
  f.write(path, dtype, {0}, {extent(n)}, data);
  f.mark_coordinate_scale(path, name);
}

void write_coordinate(File& f, const std::string& name, const std::vector<std::int64_t>& ids) {
  write_coordinate(f, name, DType::Int64, ids.size(), ids.data());
}

// 0, 1, ..., n - 1: the coordinate variable of a label axis.
std::vector<std::int64_t> positions(std::size_t n) {
  std::vector<std::int64_t> out(n);
  for (std::size_t k = 0; k < n; ++k) out[k] = static_cast<std::int64_t>(k);
  return out;
}

// A contiguous dataset of `shape`, written whole, axis k attached to the
// dimension scale scales[k].
void write_array(File& f, const std::string& name, DType dtype, const std::vector<hsize_t>& shape,
                 const void* data, const std::vector<std::string>& scales) {
  const std::string path = at_root(name);
  f.create_dataset(path, dtype, 0, shape, {}, {}, {});
  f.write(path, dtype, std::vector<hsize_t>(shape.size(), 0), shape, data);
  for (std::size_t axis = 0; axis < scales.size(); ++axis) {
    f.attach_scale(path, at_root(scales[axis]), static_cast<unsigned>(axis));
  }
}

// The marker and the metadata, which a study and a model share.
void write_root(File& f, const Metadata& m) {
  f.write_attr("/", kMarkerAttr, text(kDraftFormat));
  if (m.file_id) f.write_attr("/", kFileIdAttr, text(*m.file_id));
  if (m.revision) f.write_attr("/", kRevisionAttr, AttrValue::integer(*m.revision));
  if (m.parent_revision) f.write_attr("/", kParentAttr, AttrValue::integer(*m.parent_revision));
  if (m.note) f.write_attr("/", kNoteAttr, text(*m.note));
  if (m.marking) f.write_attr("/", kMarkingAttr, text(*m.marking));
}

// A dataset of the layout of a changing support, marked with its kind.
void write_part(File& f, const std::string& name, const char* kind, DType dtype,
                const std::vector<hsize_t>& shape, const void* data,
                const std::vector<std::string>& scales) {
  write_array(f, name, dtype, shape, data, scales);
  f.write_attr(at_root(name), kKindAttr, text(kind));
}

// A changing support: its instance IDs as its coordinate variable; its
// catalog's site IDs and points on its sites dimension and its geometry on
// its boundary dimension; a selector per row; the row offsets on the shared
// row boundary dimension. Its quantities lie on its samples dimension.
void write_changing(File& f, const Support& s) {
  write_coordinate(f, s.name, s.instance_ids);
  f.write_attr(at_root(s.name), kKindAttr, text(kChangingKind));
  const std::string sites = sites_of(s.name);
  const std::string boundary = boundary_of(s.name);
  const hsize_t n_sites = extent(s.site_ids.size());
  f.make_scale(at_root(sites), n_sites, false);
  f.make_scale(at_root(boundary), extent(s.geometry.size()), false);
  f.make_scale(at_root(samples_of(s.name)), static_cast<hsize_t>(s.row_offsets.back()), false);
  write_part(f, ids_of(s.name), kIdsKind, DType::Int64, {n_sites}, s.site_ids.data(), {sites});
  const std::string points = points_of(s.name);
  write_part(f, points, kPointsKind, DType::Float64, {n_sites, 2}, s.points.data(),
             {sites, kXyDim});
  f.write_attr(at_root(points), kUnitsAttr, text(s.units));
  write_part(f, geometry_of(s.name), kGeometryKind, DType::Int64, {extent(s.geometry.size())},
             s.geometry.data(), {boundary});
  write_part(f, selector_of(s.name), kSelectorKind, DType::Int64, {extent(s.selectors.size())},
             s.selectors.data(), {kRow});
  write_part(f, offsets_of(s.name), kOffsetsKind, DType::Int64, {extent(s.row_offsets.size())},
             s.row_offsets.data(), {kRowBoundaryDim});
}

void write_supports(File& f, const std::vector<Support>& supports) {
  if (!supports.empty()) f.make_scale(at_root(kXyDim), 2, false);
  for (const Support& sup : supports) {
    if (sup.changing()) {
      write_changing(f, sup);
      continue;
    }
    write_coordinate(f, sup.name, sup.site_ids);
    f.write_attr(at_root(sup.name), kKindAttr, text(kSupportKind));
    // The units belong to the coordinates, not to the site IDs.
    const std::string points = points_of(sup.name);
    write_array(f, points, DType::Float64, {extent(sup.site_ids.size()), 2}, sup.points.data(),
                {sup.name, kXyDim});
    f.write_attr(at_root(points), kKindAttr, text(kPointsKind));
    f.write_attr(at_root(points), kUnitsAttr, text(sup.units));
  }
}

// Each axis a coordinate variable: its float64 coordinates with their
// units, or its positions with its labels.
void write_axes(File& f, const std::vector<Axis>& axes) {
  for (const Axis& a : axes) {
    const std::string path = at_root(a.name);
    if (a.kind == AxisKind::Coordinates) {
      write_coordinate(f, a.name, DType::Float64, a.coordinates.size(), a.coordinates.data());
      f.write_attr(path, kKindAttr, text(kCoordinatesKind));
      f.write_attr(path, kUnitsAttr, text(a.units));
    } else {
      write_coordinate(f, a.name, positions(a.labels.size()));
      f.write_attr(path, kKindAttr, text(kLabelsKind));
      f.write_attr(path, kLabelsAttr, text(join_names(a.labels)));
    }
  }
}

void write_attribution(File& f, const Attribution& a) {
  f.write_attr("/", kOperatorAttr, text(a.op));
  f.write_attr("/", kModelIdAttr, text(a.model_id));
  f.write_attr("/", kModelRevisionAttr, AttrValue::integer(a.model_revision));
  f.write_attr("/", kQueryIdAttr, text(a.query_id));
  f.write_attr("/", kQueryRevisionAttr, AttrValue::integer(a.query_revision));
  f.write_attr("/", kInputAttr, text(a.input));
  f.write_attr("/", kOutputAttr, text(a.output));
}

void write_layout(File& f, const Study& s) {
  write_root(f, s.metadata);
  if (s.attribution) write_attribution(f, *s.attribution);

  write_coordinate(f, kRow, s.rows);
  if (any_changing(s.supports)) {
    f.make_scale(at_root(kRowBoundaryDim), extent(s.rows.size() + 1), false);
  }

  write_supports(f, s.supports);
  write_axes(f, s.axes);

  for (const Quantity& q : s.quantities) {
    const std::string path = at_root(q.name);
    std::vector<hsize_t> shape;
    std::vector<std::string> scales;
    for (const Dimension& d : shape_of(s, q).dims) {
      shape.push_back(static_cast<hsize_t>(d.extent));
      scales.push_back(scale_of(d));
    }
    write_array(f, q.name, DType::Float64, shape, q.values.data(), scales);
    if (q.association == Association::Node) {
      f.write_attr(path, kKindAttr, text(kNodeKind));
      f.write_attr(path, kSupportAttr, text(q.support));
    } else {
      f.write_attr(path, kKindAttr, text(q.axes.empty() ? kScalarKind : kArrayKind));
    }
    f.write_attr(path, kUnitsAttr, text(q.units));
    if (!q.axes.empty()) f.write_attr(path, kAxesAttr, text(join_names(q.axes)));
    // The reasons on the same dimensions and scales; none when every value
    // is present.
    if (!q.reasons.empty()) {
      const std::string plane = reasons_of(q.name);
      write_array(f, plane, DType::UInt8, shape, q.reasons.data(), scales);
      f.write_attr(at_root(plane), kKindAttr, text(kReasonsKind));
    }
  }

  if (!s.correspondences.empty()) f.make_scale(at_root(kEndDim), 2, false);
  for (const Correspondence& c : s.correspondences) {
    const std::size_t n = c.from_sites.size();
    std::vector<std::int64_t> pairs(2 * n);
    for (std::size_t k = 0; k < n; ++k) {
      pairs[2 * k] = c.from_sites[k];
      pairs[2 * k + 1] = c.to_sites[k];
    }
    f.make_scale(at_root(pairs_of(c.name)), extent(n), false);
    write_array(f, c.name, DType::Int64, {extent(n), 2}, pairs.data(),
                {pairs_of(c.name), kEndDim});
    const std::string path = at_root(c.name);
    f.write_attr(path, kKindAttr, text(kCorrespondenceKind));
    f.write_attr(path, kFromAttr, text(c.from));
    f.write_attr(path, kToAttr, text(c.to));
  }
}

// A model: no rows; its two supports; the weights, axes [output support,
// input support] by scale, carrying the operator and both ports; the bias
// on the output support.
void write_model_layout(File& f, const Model& m) {
  write_root(f, m.metadata);
  f.write_attr("/", kContentAttr, text(kModelContent));
  write_supports(f, m.supports);

  const hsize_t n_out = extent(m.output_support().site_ids.size());
  const hsize_t n_in = extent(m.input_support().site_ids.size());
  write_array(f, kWeights, DType::Float64, {n_out, n_in}, m.weights.data(),
              {m.output.support, m.input.support});
  const std::string weights = at_root(kWeights);
  f.write_attr(weights, kKindAttr, text(kWeightsKind));
  f.write_attr(weights, kOperatorAttr, text(m.op));
  f.write_attr(weights, kInputAttr, text(m.input.quantity));
  f.write_attr(weights, kInputUnitsAttr, text(m.input.units));
  f.write_attr(weights, kInputSupportAttr, text(m.input.support));
  f.write_attr(weights, kOutputAttr, text(m.output.quantity));
  f.write_attr(weights, kOutputUnitsAttr, text(m.output.units));
  f.write_attr(weights, kOutputSupportAttr, text(m.output.support));

  write_array(f, kBias, DType::Float64, {n_out}, m.bias.data(), {m.output.support});
  f.write_attr(at_root(kBias), kKindAttr, text(kBiasKind));
}

// --- reading -------------------------------------------------------------

enum class AttrKind { Text, Int };
struct AttrRule {
  const char* name;
  AttrKind kind;
};
using Attrs = std::map<std::string, AttrValue>;

enum class Content { Study, Model };

// A root member that is not the layout's, with its gamut_kind.
struct Named {
  std::string name;
  std::string kind;
  std::vector<RawAttr> raw;
};

class Reader {
 public:
  explicit Reader(const std::string& path) : f_(open(path)) {}
  Study read();
  Model read_model();

 private:
  static File open(const std::string& path);

  // The marker (X1), then what the file holds (M1), then the root
  // attributes that content allows; lists the root members, each a dataset
  // linked once.
  Attrs read_root(Content want);
  // The members not named by the layout, each with its gamut_kind, claimed.
  std::vector<Named> named_objects();
  // Fixed and changing supports, in the order given; a changing one selects
  // an instance for each of `rows` rows.
  std::vector<Support> read_supports(const std::vector<Named>& supports, std::size_t rows);
  std::optional<Attribution> read_attribution(const Attrs& root) const;
  void read_operator(Model& m);

  std::vector<RawAttr> raw_attributes(const std::string& name, const std::string& subject) const;
  // The draft attributes in `rules`, each of its exact type, and the
  // machinery attributes; anything else is unknown (X2).
  static Attrs checked(const std::vector<RawAttr>& raw, std::initializer_list<AttrRule> rules,
                       const std::string& subject);
  Attrs attributes(const std::string& name, std::initializer_list<AttrRule> rules,
                   const std::string& subject) const {
    return checked(raw_attributes(name, subject), rules, subject);
  }

  void claim(const std::string& name, const std::string& subject);
  // A dataset of values: contiguous in the file, fixed in size, of exactly
  // `type` (an HDF5 standard type), with `rank` axes.
  DsetInfo values(const std::string& name, hid_t type, std::size_t rank,
                  const std::string& subject) const;
  void check_coordinate(const std::string& name, const DsetInfo& info, const Attrs& attrs,
                        const std::string& subject) const;
  void check_dimension(const std::string& name, hsize_t length, const std::string& subject) const;
  // A dimension without variable, as check_dimension decides it, of the
  // length `*length`, or of any length when it is null; returns the length.
  hsize_t dimension(const std::string& name, const hsize_t* length,
                    const std::string& subject) const;
  // A dataset of a changing support's layout: claimed, marked `kind`, with
  // no other attribute but its units when `units` is not null (X9 when
  // absent), of exactly `type`, stored as values() requires, of the extents
  // `want`, each axis attached to the scale `scales` names. Nothing is read.
  DsetInfo layout_part(const std::string& name, const char* kind, hid_t type,
                       const std::vector<std::string>& scales, const std::vector<hsize_t>& want,
                       const std::string& subject, std::string* units = nullptr);
  void check_axes(const DsetInfo& info, const std::vector<std::string>& scales,
                  const std::string& subject) const;
  template <class T>
  std::vector<T> read_all(const std::string& name, const DsetInfo& info, DType dtype,
                          const std::string& subject);

  Metadata read_metadata(const Attrs& root) const;
  std::vector<std::int64_t> read_rows();
  Support read_support(const std::string& name, const std::vector<RawAttr>& raw);
  Support read_changing_support(const std::string& name, const std::vector<RawAttr>& raw,
                                std::size_t rows);
  Axis read_axis(const std::string& name, const std::string& kind,
                 const std::vector<RawAttr>& raw);
  Quantity read_quantity(const std::string& name, const std::string& kind,
                         const std::vector<RawAttr>& raw, const Study& study);
  // The reason plane of the quantity `name`, on its dimensions `scales` of
  // extents `want`.
  std::vector<std::uint8_t> read_reasons(const std::string& name,
                                         const std::vector<std::string>& scales,
                                         const std::vector<hsize_t>& want,
                                         const std::string& subject);
  Correspondence read_correspondence(const std::string& name, const std::vector<RawAttr>& raw);

  File f_;
  std::set<std::string> unclaimed_;   // root members not yet accounted for
  std::size_t bytes_ = 0;             // bytes of values read so far
};

File Reader::open(const std::string& path) {
  try {
    return File::open_read(path);
  } catch (const Error& e) {
    throw Error("X1", e.what());
  }
}

std::vector<RawAttr> Reader::raw_attributes(const std::string& name,
                                            const std::string& subject) const {
  const std::string path = name == "/" ? name : at_root(name);
  H5O_info2_t info;
  const herr_t status =
      H5Oget_info_by_name3(f_.get(), path.c_str(), &info, H5O_INFO_NUM_ATTRS, H5P_DEFAULT);
  need(status >= 0, "X2", "cannot read the attributes of " + subject, subject);
  need(info.num_attrs <= kMaxAttributes, "X11",
       subject + " has " + std::to_string(info.num_attrs) +
           " attributes; this draft reads at most " + std::to_string(kMaxAttributes),
       subject);
  return f_.attributes(path);
}

Attrs Reader::checked(const std::vector<RawAttr>& raw, std::initializer_list<AttrRule> rules,
                      const std::string& subject) {
  Attrs out;
  for (const RawAttr& a : raw) {
    if (kMachinery.count(a.name) == 1) {
      out[a.name] = a.value;
      continue;
    }
    const AttrRule* rule = nullptr;
    for (const AttrRule& r : rules) {
      if (a.name == r.name) rule = &r;
    }
    need(rule != nullptr, "X2",
         subject + " has the attribute " + quoted(a.name) + ", which this draft does not define",
         subject);
    const std::string where = subject + ": the attribute " + quoted(a.name);
    if (rule->kind == AttrKind::Text) {
      const bool fixed_utf8 = !a.too_large && internal::is_spec_string(a.type);
      need(fixed_utf8 && !internal::embedded_nul(a.raw_bytes), "X4",
           where + " is not a scalar fixed-length UTF-8 string", subject);
      need(internal::valid_utf8(a.value.as_text()), "X4", where + " is not valid UTF-8", subject);
    } else {
      need(!a.too_large && internal::is_spec_int64(a.type), "X4",
           where + " is not a scalar little-endian int64", subject);
    }
    out[a.name] = a.value;
  }
  return out;
}

void Reader::claim(const std::string& name, const std::string& subject) {
  need(unclaimed_.erase(name) == 1, "X2",
       subject + " needs the dataset " + quoted(name) + ", which the file does not hold", subject);
}

DsetInfo Reader::values(const std::string& name, hid_t type, std::size_t rank,
                        const std::string& subject) const {
  const std::string path = at_root(name);
  const std::string outside = f_.stored_outside(path);
  need(outside.empty(), "X5", outside, subject);
  H5D_layout_t layout = H5D_LAYOUT_ERROR;
  {
    Id dset(H5Dopen2(f_.get(), path.c_str(), H5P_DEFAULT));
    need(dset.valid(), "X2", "cannot open " + quoted(name), subject);
    Id stored(H5Dget_type(dset.get()));
    const char* want = type == H5T_STD_I64LE  ? "little-endian int64"
                       : type == H5T_STD_U8LE ? "uint8"
                                              : "little-endian IEEE float64";
    need(stored.valid() && H5Tequal(stored.get(), type) > 0, "X4",
         quoted(name) + " is not " + want, subject);
    Id dcpl(H5Dget_create_plist(dset.get()));
    need(dcpl.valid(), "X5", "cannot read how " + quoted(name) + " is stored", subject);
    layout = H5Pget_layout(dcpl.get());
  }
  const DsetInfo info = f_.dataset_info(path);
  need(info.shape.size() == rank, "X5",
       quoted(name) + " has " + std::to_string(info.shape.size()) + " axes and needs " +
           std::to_string(rank),
       subject);
  need(info.maxshape == info.shape, "X5", quoted(name) + " is resizable; datasets are fixed",
       subject);
  // The layout itself, not the absence of chunks: compact storage is
  // neither chunked nor contiguous.
  need(layout == H5D_CONTIGUOUS, "X5",
       quoted(name) + " has " + layout_name(layout) + " storage; datasets are contiguous",
       subject);
  need(info.filters.empty(), "X5", quoted(name) + " is filtered; datasets are unfiltered",
       subject);
  return info;
}

void Reader::check_coordinate(const std::string& name, const DsetInfo& info, const Attrs& attrs,
                              const std::string& subject) const {
  need(info.is_scale, "X6", quoted(name) + " is not a dimension scale", subject);
  const auto label = attrs.find("NAME");
  const std::string given = label == attrs.end() ? std::string() : label->second.as_text();
  need(given == name, "X6",
       "the dimension scale " + quoted(name) + " is labeled " + quoted(given) +
           "; a coordinate variable carries its own name",
       subject);
  need(attrs.count("DIMENSION_LIST") == 0, "X6",
       quoted(name) + " is a dimension scale with scales of its own", subject);
}

void Reader::check_dimension(const std::string& name, hsize_t length,
                             const std::string& subject) const {
  dimension(name, &length, subject);
}

hsize_t Reader::dimension(const std::string& name, const hsize_t* length,
                          const std::string& subject) const {
  const std::string path = at_root(name);
  const std::string outside = f_.stored_outside(path);
  need(outside.empty(), "X5", outside, subject);
  const Attrs attrs = attributes(name, {}, subject);
  const DsetInfo info = f_.dataset_info(path);
  need(info.is_scale, "X6", quoted(name) + " is not a dimension scale", subject);
  const bool one_axis = info.shape.size() == 1;
  if (!one_axis || (length != nullptr && info.shape[0] != *length)) {
    throw Error("X5",
                "the dimension " + quoted(name) +
                    (length == nullptr ? std::string(" is not one-dimensional")
                                       : " is not of length " + std::to_string(*length)),
                subject);
  }
  const auto label = attrs.find("NAME");
  need(label != attrs.end() && starts_with(label->second.as_text(), kDimensionPhrase), "X6",
       "the dimension " + quoted(name) + " is not labeled as a dimension without a variable",
       subject);
  need(attrs.count("DIMENSION_LIST") == 0, "X6",
       quoted(name) + " is a dimension scale with scales of its own", subject);
  return info.shape[0];
}

DsetInfo Reader::layout_part(const std::string& name, const char* kind, hid_t type,
                             const std::vector<std::string>& scales,
                             const std::vector<hsize_t>& want, const std::string& subject,
                             std::string* units) {
  claim(name, subject);
  const Attrs attrs =
      units == nullptr
          ? attributes(name, {{kKindAttr, AttrKind::Text}}, subject)
          : attributes(name, {{kKindAttr, AttrKind::Text}, {kUnitsAttr, AttrKind::Text}}, subject);
  const auto marked = attrs.find(kKindAttr);
  need(marked != attrs.end() && marked->second.as_text() == kind, "X2",
       quoted(name) + " is not marked " + quoted(kind) + " of " + subject, subject);
  if (units != nullptr) {
    const auto at = attrs.find(kUnitsAttr);
    need(at != attrs.end(), "X9", subject + ": " + quoted(name) + " has no units", subject);
    *units = at->second.as_text();
  }
  const DsetInfo info = values(name, type, want.size(), subject);
  need(info.shape == want, "X5",
       quoted(name) + " is " + extents_text(info.shape) + " and its dimensions are " +
           extents_text(want),
       subject);
  check_axes(info, scales, subject);
  return info;
}

void Reader::check_axes(const DsetInfo& info, const std::vector<std::string>& scales,
                        const std::string& subject) const {
  need(!info.is_scale, "X6", subject + " is a dimension scale and should not be", subject);
  need(info.scales.size() == scales.size() && info.scale_keys.size() == scales.size(), "X6",
       subject + " does not have a dimension scale on every axis", subject);
  for (std::size_t axis = 0; axis < scales.size(); ++axis) {
    const std::string where = subject + ": axis " + std::to_string(axis);
    need(info.scales[axis].size() == 1 && info.scale_keys[axis].size() == 1, "X6",
         where + " has " + std::to_string(info.scales[axis].size()) +
             " dimension scales and needs exactly one, " + quoted(scales[axis]),
         subject);
    const std::string want = f_.object_key(at_root(scales[axis]));
    need(!want.empty() && info.scale_keys[axis][0] == want, "X6",
         where + " is attached to " + quoted(info.scales[axis][0]) + " and must be attached to " +
             quoted(scales[axis]),
         subject);
  }
}

template <class T>
std::vector<T> Reader::read_all(const std::string& name, const DsetInfo& info, DType dtype,
                                const std::string& subject) {
  // Bounded as a quantity is: an extent of 0 hides no oversized product.
  ExtentProduct size;
  for (const hsize_t e : info.shape) size.multiply(e);
  need(size.fits(), "X11",
       quoted(name) + ": its nonzero extents multiply to more than " +
           std::to_string(kMaxValues) + ", the most values this draft reads",
       subject);
  const std::size_t n = static_cast<std::size_t>(size.values());
  const std::size_t bytes = n * sizeof(T);
  need(bytes <= kMaxTotalBytes - bytes_, "X11",
       "the file holds more than " + std::to_string(kMaxTotalBytes) +
           " bytes of values, more than this draft reads",
       subject);
  bytes_ += bytes;
  if (n > 0) {
    // HDF5 reads a dataset whose storage was never allocated as its fill
    // value, never as an error: such a dataset holds no values. An
    // allocated one may still hold regions never written; that is not
    // detectable here.
    const std::string path = at_root(name);
    Id dset(H5Dopen2(f_.get(), path.c_str(), H5P_DEFAULT));
    H5D_space_status_t status = H5D_SPACE_STATUS_ERROR;
    need(dset.valid() && H5Dget_space_status(dset.get(), &status) >= 0, "X5",
         "cannot read the storage status of " + quoted(name), subject);
    need(status == H5D_SPACE_STATUS_ALLOCATED, "X5",
         quoted(name) + " has no stored values; its storage was never written", subject);
  }
  std::vector<T> out(n);
  f_.read(at_root(name), dtype, {}, out.data(), bytes);
  return out;
}

Metadata Reader::read_metadata(const Attrs& root) const {
  Metadata m;
  const auto text_of = [&](const char* key) -> std::optional<std::string> {
    const auto at = root.find(key);
    if (at == root.end()) return std::nullopt;
    return at->second.as_text();
  };
  const auto int_of = [&](const char* key) -> std::optional<std::int64_t> {
    const auto at = root.find(key);
    if (at == root.end()) return std::nullopt;
    return at->second.as_int();
  };
  m.file_id = text_of(kFileIdAttr);
  m.revision = int_of(kRevisionAttr);
  m.parent_revision = int_of(kParentAttr);
  m.note = text_of(kNoteAttr);
  m.marking = text_of(kMarkingAttr);
  return m;
}

std::vector<std::int64_t> Reader::read_rows() {
  const std::string subject = kRow;
  claim(kRow, subject);
  const Attrs attrs = attributes(kRow, {}, subject);
  const DsetInfo info = values(kRow, H5T_STD_I64LE, 1, subject);
  check_coordinate(kRow, info, attrs, subject);
  need(info.shape[0] <= kMaxRows, "X11",
       "the file has " + std::to_string(info.shape[0]) + " rows; this draft reads at most " +
           std::to_string(kMaxRows),
       subject);
  return read_all<std::int64_t>(kRow, info, DType::Int64, subject);
}

Support Reader::read_support(const std::string& name, const std::vector<RawAttr>& raw) {
  const std::string subject = support_path(name);
  const Attrs attrs = checked(raw, {{kKindAttr, AttrKind::Text}}, subject);
  Support s;
  s.name = name;

  const DsetInfo info = values(name, H5T_STD_I64LE, 1, subject);
  check_coordinate(name, info, attrs, subject);
  const hsize_t sites = info.shape[0];
  need(sites <= kMaxSites, "X11",
       subject + " has " + std::to_string(sites) + " sites; this draft reads at most " +
           std::to_string(kMaxSites),
       subject);
  s.site_ids = read_all<std::int64_t>(name, info, DType::Int64, subject);

  const std::string points = points_of(name);
  claim(points, subject);
  const Attrs point_attrs =
      attributes(points, {{kKindAttr, AttrKind::Text}, {kUnitsAttr, AttrKind::Text}}, subject);
  const auto kind = point_attrs.find(kKindAttr);
  need(kind != point_attrs.end() && kind->second.as_text() == kPointsKind, "X2",
       quoted(points) + " is not marked as the points of " + quoted(name), subject);
  const auto units = point_attrs.find(kUnitsAttr);
  need(units != point_attrs.end(), "X9", subject + ": " + quoted(points) + " has no units",
       subject);
  s.units = units->second.as_text();
  const DsetInfo point_info = values(points, H5T_IEEE_F64LE, 2, subject);
  need(point_info.shape[0] == sites && point_info.shape[1] == 2, "X5",
       quoted(points) + " is not sites x 2 for the " + std::to_string(sites) + " sites of " +
           quoted(name),
       subject);
  check_axes(point_info, {name, kXyDim}, subject);
  s.points = read_all<double>(points, point_info, DType::Float64, subject);
  return s;
}

Support Reader::read_changing_support(const std::string& name, const std::vector<RawAttr>& raw,
                                      std::size_t rows) {
  const std::string subject = support_path(name);
  const Attrs attrs = checked(raw, {{kKindAttr, AttrKind::Text}}, subject);
  // Every part is claimed and decided by its attributes, type, rank,
  // storage, extents and scales, and the lengths by the core, before any
  // vector is read. Each dataset's length is its dimension's (X5); how the
  // lengths relate is the core's (X11, X13).
  const DsetInfo info = values(name, H5T_STD_I64LE, 1, subject);
  check_coordinate(name, info, attrs, subject);
  const hsize_t instances = info.shape[0];
  need(instances <= kMaxSites, "X11",
       subject + " has " + std::to_string(instances) + " instances; this draft reads at most " +
           std::to_string(kMaxSites),
       subject);
  const std::string sites = sites_of(name);
  const std::string boundary = boundary_of(name);
  const std::string samples = samples_of(name);
  claim(sites, subject);
  claim(boundary, subject);
  claim(samples, subject);
  const hsize_t n_sites = dimension(sites, nullptr, subject);
  const hsize_t n_geometry = dimension(boundary, nullptr, subject);
  const hsize_t n_samples = dimension(samples, nullptr, subject);
  const hsize_t n_rows = extent(rows);

  const std::string ids = ids_of(name);
  const DsetInfo ids_info =
      layout_part(ids, kIdsKind, H5T_STD_I64LE, {sites}, {n_sites}, subject);
  Support s;
  s.name = name;
  s.kind = SupportKind::Changing;
  const std::string points = points_of(name);
  const DsetInfo point_info = layout_part(points, kPointsKind, H5T_IEEE_F64LE, {sites, kXyDim},
                                          {n_sites, 2}, subject, &s.units);
  const std::string geometry = geometry_of(name);
  const DsetInfo geometry_info =
      layout_part(geometry, kGeometryKind, H5T_STD_I64LE, {boundary}, {n_geometry}, subject);
  const std::string selector = selector_of(name);
  const DsetInfo selector_info =
      layout_part(selector, kSelectorKind, H5T_STD_I64LE, {kRow}, {n_rows}, subject);
  const std::string offsets = offsets_of(name);
  const DsetInfo offsets_info = layout_part(offsets, kOffsetsKind, H5T_STD_I64LE,
                                            {kRowBoundaryDim}, {n_rows + 1}, subject);
  check_catalog_counts({instances, n_geometry, n_sites, n_rows}, subject);

  s.instance_ids = read_all<std::int64_t>(name, info, DType::Int64, subject);
  s.site_ids = read_all<std::int64_t>(ids, ids_info, DType::Int64, subject);
  s.points = read_all<double>(points, point_info, DType::Float64, subject);
  s.geometry = read_all<std::int64_t>(geometry, geometry_info, DType::Int64, subject);
  s.selectors = read_all<std::int64_t>(selector, selector_info, DType::Int64, subject);
  s.row_offsets = read_all<std::int64_t>(offsets, offsets_info, DType::Int64, subject);
  // The catalog before the selectors index it; every row offset against
  // the one the selectors derive. Its quantities' shapes depend on them.
  check_support(s);
  check_support_rows(s, rows);
  const auto selected = static_cast<std::uint64_t>(s.row_offsets.back());
  need(n_samples == selected, "X5",
       "the dimension " + quoted(samples) + " is of length " + std::to_string(n_samples) +
           " and the rows of " + subject + " select " + std::to_string(selected) + " sites",
       subject);
  return s;
}

Axis Reader::read_axis(const std::string& name, const std::string& kind,
                       const std::vector<RawAttr>& raw) {
  const std::string subject = axis_path(name);
  Axis a;
  a.name = name;
  if (kind == kCoordinatesKind) {
    const Attrs attrs =
        checked(raw, {{kKindAttr, AttrKind::Text}, {kUnitsAttr, AttrKind::Text}}, subject);
    const auto units = attrs.find(kUnitsAttr);
    need(units != attrs.end(), "X9", subject + " has no units", subject);
    a.units = units->second.as_text();
    const DsetInfo info = values(name, H5T_IEEE_F64LE, 1, subject);
    check_coordinate(name, info, attrs, subject);
    need(info.shape[0] <= kMaxAxisLength, "X11",
         subject + " has " + std::to_string(info.shape[0]) +
             " coordinates; this draft reads at most " + std::to_string(kMaxAxisLength),
         subject);
    a.coordinates = read_all<double>(name, info, DType::Float64, subject);
    return a;
  }
  a.kind = AxisKind::Labels;
  const Attrs attrs =
      checked(raw, {{kKindAttr, AttrKind::Text}, {kLabelsAttr, AttrKind::Text}}, subject);
  const auto labels = attrs.find(kLabelsAttr);
  need(labels != attrs.end(), "X2", subject + " is a label axis and has no " + kLabelsAttr,
       subject);
  const DsetInfo info = values(name, H5T_STD_I64LE, 1, subject);
  check_coordinate(name, info, attrs, subject);
  const hsize_t n = info.shape[0];
  need(n <= kMaxLabels, "X11",
       subject + " has " + std::to_string(n) + " positions; a label axis has at most " +
           std::to_string(kMaxLabels),
       subject);
  const std::string joined = labels->second.as_text();
  need(joined.size() <= kMaxLabelsBytes, "X11",
       subject + ": " + kLabelsAttr + " is longer than " + std::to_string(kMaxLabelsBytes) +
           " bytes",
       subject);
  a.labels = split_names(joined);
  need(a.labels.size() == n, "X5",
       subject + " has " + std::to_string(n) + " positions and " +
           std::to_string(a.labels.size()) + " labels",
       subject);
  const std::vector<std::int64_t> at = read_all<std::int64_t>(name, info, DType::Int64, subject);
  for (std::size_t k = 0; k < at.size(); ++k) {
    if (at[k] == static_cast<std::int64_t>(k)) continue;
    throw Error("X7",
                subject + ": position " + std::to_string(k) + " holds " +
                    internal::format_i64(at[k]) +
                    "; a label axis numbers its positions from 0 in order",
                subject);
  }
  return a;
}

Quantity Reader::read_quantity(const std::string& name, const std::string& kind,
                               const std::vector<RawAttr>& raw, const Study& study) {
  const std::string subject = quantity_path(name);
  Quantity q;
  q.name = name;
  Attrs attrs;
  if (kind == kNodeKind) {
    q.association = Association::Node;
    attrs = checked(raw, {{kKindAttr, AttrKind::Text}, {kUnitsAttr, AttrKind::Text},
                          {kSupportAttr, AttrKind::Text}, {kAxesAttr, AttrKind::Text}},
                    subject);
    const auto support = attrs.find(kSupportAttr);
    need(support != attrs.end(), "X2", subject + " is a node quantity and names no support",
         subject);
    q.support = support->second.as_text();
  } else {
    attrs = checked(raw, {{kKindAttr, AttrKind::Text}, {kUnitsAttr, AttrKind::Text},
                          {kAxesAttr, AttrKind::Text}},
                    subject);
    // The kind says whether a row quantity has fixed axes: a scalar has
    // none, an array one or more.
    const bool declared = attrs.count(kAxesAttr) == 1;
    need(kind != kScalarKind || !declared, "X2",
         subject + " is a scalar quantity and declares " + kAxesAttr +
             "; a row quantity with fixed axes is an array",
         subject);
    need(kind != kArrayKind || declared, "X2",
         subject + " is an array quantity and declares no " + kAxesAttr +
             "; a row quantity without fixed axes is a scalar",
         subject);
  }
  const auto axes = attrs.find(kAxesAttr);
  if (axes != attrs.end()) {
    const std::string joined = axes->second.as_text();
    need(!joined.empty(), "X2",
         subject + ": " + kAxesAttr + " is empty; a quantity without fixed axes has none",
         subject);
    need(joined.size() <= kMaxAxesBytes, "X11",
         subject + ": " + kAxesAttr + " is longer than " + std::to_string(kMaxAxesBytes) +
             " bytes",
         subject);
    q.axes = split_names(joined);
    need(q.axes.size() <= kMaxQuantityAxes, "X11",
         subject + " has " + std::to_string(q.axes.size()) +
             " fixed axes; this draft reads at most " + std::to_string(kMaxQuantityAxes),
         subject);
  }
  // The dimensions the quantity declares, in order, each with its scale and
  // its extent; every one is then decided by the scale attached to it. On a
  // changing support the first is the support's samples dimension, whose
  // extent its verified row offsets give.
  std::vector<std::string> scales;
  std::vector<hsize_t> want;
  for (const Dimension& d : shape_of(study, q).dims) {
    scales.push_back(scale_of(d));
    want.push_back(static_cast<hsize_t>(d.extent));
  }
  const DsetInfo info = values(name, H5T_IEEE_F64LE, want.size(), subject);
  if (info.shape != want) {
    std::string axes_text, extents_text;
    for (std::size_t k = 0; k < want.size(); ++k) {
      axes_text += (k == 0 ? "" : " x ") + scales[k];
      extents_text += (k == 0 ? "" : " x ") + std::to_string(want[k]);
    }
    throw Error("X5", subject + " is not " + axes_text + " (" + extents_text + ")", subject);
  }
  check_axes(info, scales, subject);
  const auto units = attrs.find(kUnitsAttr);
  need(units != attrs.end(), "X9", subject + " has no units", subject);
  q.units = units->second.as_text();
  q.values = read_all<double>(name, info, DType::Float64, subject);
  // A plane is the quantity's only when it is the one its name gives; any
  // other stays unclaimed and is refused as unknown.
  if (unclaimed_.count(reasons_of(name)) == 1) {
    q.reasons = read_reasons(name, scales, want, subject);
  }
  return q;
}

std::vector<std::uint8_t> Reader::read_reasons(const std::string& name,
                                               const std::vector<std::string>& scales,
                                               const std::vector<hsize_t>& want,
                                               const std::string& subject) {
  const std::string plane = reasons_of(name);
  claim(plane, subject);
  const Attrs attrs = attributes(plane, {{kKindAttr, AttrKind::Text}}, subject);
  const auto kind = attrs.find(kKindAttr);
  need(kind != attrs.end() && kind->second.as_text() == kReasonsKind, "X2",
       quoted(plane) + " is not marked as the reasons of " + quoted(name), subject);
  // Decided as the values are, by the shared shape and scale by scale.
  const DsetInfo info = values(plane, H5T_STD_U8LE, want.size(), subject);
  need(info.shape == want, "X5", quoted(plane) + " does not have the shape of " + quoted(name),
       subject);
  check_axes(info, scales, subject);
  // In memory an empty vector means there was no plane. Reject an
  // explicitly empty plane before that distinction disappears.
  auto reasons = read_all<std::uint8_t>(plane, info, DType::UInt8, subject);
  need(!reasons.empty(), "X12", subject + " has an empty reason plane", subject);
  return reasons;
}

Correspondence Reader::read_correspondence(const std::string& name,
                                           const std::vector<RawAttr>& raw) {
  const std::string subject = correspondence_path(name);
  const Attrs attrs = checked(raw, {{kKindAttr, AttrKind::Text}, {kFromAttr, AttrKind::Text},
                                    {kToAttr, AttrKind::Text}},
                              subject);
  const auto from = attrs.find(kFromAttr);
  const auto to = attrs.find(kToAttr);
  need(from != attrs.end() && to != attrs.end(), "X2",
       subject + " does not name both of its supports", subject);
  Correspondence c;
  c.name = name;
  c.from = from->second.as_text();
  c.to = to->second.as_text();

  const DsetInfo info = values(name, H5T_STD_I64LE, 2, subject);
  need(info.shape[1] == 2, "X5", subject + " is not pairs x 2", subject);
  need(info.shape[0] <= kMaxSites, "X11", subject + " has more pairs than this draft reads",
       subject);
  const std::string dim = pairs_of(name);
  claim(dim, subject);
  check_dimension(dim, info.shape[0], subject);
  check_axes(info, {dim, kEndDim}, subject);
  const std::vector<std::int64_t> pairs = read_all<std::int64_t>(name, info, DType::Int64, subject);
  const std::size_t n = pairs.size() / 2;
  c.from_sites.resize(n);
  c.to_sites.resize(n);
  for (std::size_t k = 0; k < n; ++k) {
    c.from_sites[k] = pairs[2 * k];
    c.to_sites[k] = pairs[2 * k + 1];
  }
  return c;
}

Attrs Reader::read_root(Content want) {
  // The marker first: a file without it is not a draft file at all (X1),
  // whatever else it holds.
  need(H5Aexists_by_name(f_.get(), "/", kMarkerAttr, H5P_DEFAULT) > 0, "X1",
       std::string("the file has no ") + kMarkerAttr + " attribute; it is not a " + kDraftFormat +
           " file",
       "");
  const std::vector<RawAttr> root_raw = raw_attributes("/", "the file");
  // What the file holds decides which attributes its root may carry.
  bool is_model = false;
  for (const RawAttr& a : root_raw) {
    if (a.name != kContentAttr) continue;
    need(!a.too_large && internal::is_spec_string(a.type), "X4",
         std::string("the file: the attribute ") + kContentAttr +
             " is not a scalar fixed-length UTF-8 string",
         "the file");
    need(a.value.as_text() == kModelContent, "X2",
         std::string("the file holds ") + quoted(a.value.as_text()) + "; " + kContentAttr +
             " is " + quoted(kModelContent) + " or absent",
         "the file");
    is_model = true;
  }
  const Attrs root = is_model ? checked(root_raw,
                                        {{kMarkerAttr, AttrKind::Text},
                                         {kContentAttr, AttrKind::Text},
                                         {kFileIdAttr, AttrKind::Text},
                                         {kRevisionAttr, AttrKind::Int},
                                         {kParentAttr, AttrKind::Int},
                                         {kNoteAttr, AttrKind::Text},
                                         {kMarkingAttr, AttrKind::Text}},
                                        "the file")
                              : checked(root_raw,
                                        {{kMarkerAttr, AttrKind::Text},
                                         {kFileIdAttr, AttrKind::Text},
                                         {kRevisionAttr, AttrKind::Int},
                                         {kParentAttr, AttrKind::Int},
                                         {kNoteAttr, AttrKind::Text},
                                         {kMarkingAttr, AttrKind::Text},
                                         {kOperatorAttr, AttrKind::Text},
                                         {kModelIdAttr, AttrKind::Text},
                                         {kModelRevisionAttr, AttrKind::Int},
                                         {kQueryIdAttr, AttrKind::Text},
                                         {kQueryRevisionAttr, AttrKind::Int},
                                         {kInputAttr, AttrKind::Text},
                                         {kOutputAttr, AttrKind::Text}},
                                        "the file");
  const std::string format = root.at(kMarkerAttr).as_text();
  need(format == kDraftFormat, "X1",
       "the file is " + quoted(format) + "; this reader reads " + kDraftFormat + " only", "");
  need(!is_model || want == Content::Model, "M1",
       "the file holds a model, not a study; it is opened as a model", "the file");
  need(is_model || want == Content::Study, "M1",
       "the file holds a study, not a model; it is opened as a study", "the file");

  // Every root member is a dataset linked once; each must be accounted for.
  H5G_info_t group;
  need(H5Gget_info(f_.get(), &group) >= 0, "X2", "cannot list the root group", "");
  need(group.nlinks <= kMaxRootLinks, "X11",
       "the root holds " + std::to_string(group.nlinks) + " links; this draft reads at most " +
           std::to_string(kMaxRootLinks),
       "");
  for (const internal::Member& m : f_.members("/")) {
    need(m.kind == internal::LinkKind::Hard, "X2",
         quoted(m.name) + " is " + internal::link_kind_name(m.kind) +
             "; a file holds only hard links",
         "");
    need(m.is_dataset, "X2", quoted(m.name) + " is not a dataset; a file holds no groups", "");
    need(m.links == 1, "X2", quoted(m.name) + " is reached by more than one link", "");
    unclaimed_.insert(m.name);
  }
  return root;
}

std::vector<Named> Reader::named_objects() {
  // Their names come back in byte order.
  std::vector<Named> out;
  const std::set<std::string> members = unclaimed_;
  for (const std::string& name : members) {
    if (internal::reserved_name(name)) continue;   // layout, claimed by its owner
    check_name(name, name);
    Named n;
    n.name = name;
    n.raw = raw_attributes(name, quoted(name));
    for (const RawAttr& a : n.raw) {
      if (a.name != kKindAttr) continue;
      need(!a.too_large && internal::is_spec_string(a.type), "X4",
           quoted(name) + ": the attribute " + kKindAttr + " is not a scalar UTF-8 string", name);
      n.kind = a.value.as_text();
    }
    need(!n.kind.empty(), "X2", quoted(name) + " has no " + kKindAttr, name);
    claim(name, name);
    out.push_back(std::move(n));
  }
  return out;
}

std::vector<Support> Reader::read_supports(const std::vector<Named>& supports, std::size_t rows) {
  std::vector<Support> out;
  if (supports.empty()) return out;
  claim(kXyDim, "the supports");
  check_dimension(kXyDim, 2, "the supports");
  const bool changing = std::any_of(supports.begin(), supports.end(),
                                    [](const Named& s) { return s.kind == kChangingKind; });
  if (changing) {
    claim(kRowBoundaryDim, "the changing supports");
    check_dimension(kRowBoundaryDim, extent(rows + 1), "the changing supports");
  }
  for (const Named& s : supports) {
    out.push_back(s.kind == kChangingKind ? read_changing_support(s.name, s.raw, rows)
                                          : read_support(s.name, s.raw));
  }
  return out;
}

std::optional<Attribution> Reader::read_attribution(const Attrs& root) const {
  const char* const keys[] = {kOperatorAttr,      kModelIdAttr, kModelRevisionAttr, kQueryIdAttr,
                              kQueryRevisionAttr, kInputAttr,   kOutputAttr};
  std::size_t present = 0;
  for (const char* key : keys) present += root.count(key);
  if (present == 0) return std::nullopt;
  need(present == sizeof keys / sizeof keys[0], "X2",
       "the file carries part of a prediction's attribution; it carries all of it or none",
       "attribution");
  Attribution a;
  a.op = root.at(kOperatorAttr).as_text();
  a.model_id = root.at(kModelIdAttr).as_text();
  a.model_revision = root.at(kModelRevisionAttr).as_int();
  a.query_id = root.at(kQueryIdAttr).as_text();
  a.query_revision = root.at(kQueryRevisionAttr).as_int();
  a.input = root.at(kInputAttr).as_text();
  a.output = root.at(kOutputAttr).as_text();
  return a;
}

Study Reader::read() {
  const Attrs root = read_root(Content::Study);
  Study study;
  study.metadata = read_metadata(root);
  study.attribution = read_attribution(root);

  study.rows = read_rows();

  std::vector<Named> supports, axes, quantities, correspondences;
  for (Named& n : named_objects()) {
    if (n.kind == kSupportKind || n.kind == kChangingKind) {
      supports.push_back(std::move(n));
    } else if (n.kind == kCoordinatesKind || n.kind == kLabelsKind) {
      axes.push_back(std::move(n));
    } else if (n.kind == kScalarKind || n.kind == kArrayKind || n.kind == kNodeKind) {
      quantities.push_back(std::move(n));
    } else if (n.kind == kCorrespondenceKind) {
      correspondences.push_back(std::move(n));
    } else {
      throw Error("X2", quoted(n.name) + " is of the kind " + quoted(n.kind) +
                            ", which this draft does not define in a study", n.name);
    }
  }
  need(supports.size() <= kMaxSupports && axes.size() <= kMaxAxes &&
           quantities.size() <= kMaxQuantities && correspondences.size() <= kMaxCorrespondences,
       "X11",
       "the file holds more supports, axes, quantities or correspondences than this draft reads",
       "");

  study.supports = read_supports(supports, study.rows.size());
  for (const Named& a : axes) study.axes.push_back(read_axis(a.name, a.kind, a.raw));
  for (const Named& q : quantities) {
    study.quantities.push_back(read_quantity(q.name, q.kind, q.raw, study));
  }
  if (!correspondences.empty()) {
    claim(kEndDim, "the correspondences");
    check_dimension(kEndDim, 2, "the correspondences");
  }
  for (const Named& c : correspondences) {
    study.correspondences.push_back(read_correspondence(c.name, c.raw));
  }

  need(unclaimed_.empty(), "X2",
       unclaimed_.empty() ? std::string()
                          : "the file holds " + quoted(*unclaimed_.begin()) +
                                ", which this draft does not define",
       "");
  validate(study);
  return study;
}

void Reader::read_operator(Model& m) {
  const std::string subject = kWeightsPath;
  claim(kWeights, subject);
  const Attrs attrs = attributes(kWeights,
                                 {{kKindAttr, AttrKind::Text},
                                  {kOperatorAttr, AttrKind::Text},
                                  {kInputAttr, AttrKind::Text},
                                  {kInputUnitsAttr, AttrKind::Text},
                                  {kInputSupportAttr, AttrKind::Text},
                                  {kOutputAttr, AttrKind::Text},
                                  {kOutputUnitsAttr, AttrKind::Text},
                                  {kOutputSupportAttr, AttrKind::Text}},
                                 subject);
  const auto text_of = [&](const char* key) {
    const auto at = attrs.find(key);
    need(at != attrs.end(), "X2", subject + " has no " + key, subject);
    return at->second.as_text();
  };
  need(text_of(kKindAttr) == kWeightsKind, "X2",
       quoted(kWeights) + " is not marked as the weights of the operator", subject);
  // The operator by name, before any number is interpreted by it.
  m.op = text_of(kOperatorAttr);
  need(m.op == kAffineOperator, "M2",
       "the operator " + quoted(m.op) + " is not one this draft evaluates; it evaluates " +
           quoted(kAffineOperator) + " only",
       "operator");
  m.input = Port{text_of(kInputAttr), text_of(kInputUnitsAttr), text_of(kInputSupportAttr)};
  m.output = Port{text_of(kOutputAttr), text_of(kOutputUnitsAttr), text_of(kOutputSupportAttr)};
  const Support* in = m.find_support(m.input.support);
  const Support* out = m.find_support(m.output.support);
  need(in != nullptr && out != nullptr, "X3",
       "the operator's ports name a support the model does not hold", "operator");
  need(in != out, "M3",
       "the input and the output are both on " + quoted(m.input.support) +
           "; the operator maps between two distinct supports",
       "operator");
  const hsize_t n_out = extent(out->site_ids.size());
  const hsize_t n_in = extent(in->site_ids.size());

  // Each axis is decided by the scale attached to it, never by its length:
  // two supports of equal size are not interchangeable.
  const DsetInfo info = values(kWeights, H5T_IEEE_F64LE, 2, subject);
  need(info.shape[0] == n_out && info.shape[1] == n_in, "X5",
       subject + " is not [output site, input site] (" + std::to_string(n_out) + " x " +
           std::to_string(n_in) + ")",
       subject);
  check_axes(info, {m.output.support, m.input.support}, subject);
  m.weights = read_all<double>(kWeights, info, DType::Float64, subject);

  const std::string bias_subject = kBiasPath;
  claim(kBias, bias_subject);
  const Attrs bias_attrs = attributes(kBias, {{kKindAttr, AttrKind::Text}}, bias_subject);
  const auto kind = bias_attrs.find(kKindAttr);
  need(kind != bias_attrs.end() && kind->second.as_text() == kBiasKind, "X2",
       quoted(kBias) + " is not marked as the bias of the operator", bias_subject);
  const DsetInfo bias_info = values(kBias, H5T_IEEE_F64LE, 1, bias_subject);
  need(bias_info.shape[0] == n_out, "X5",
       bias_subject + " does not have one value per output site (" + std::to_string(n_out) + ")",
       bias_subject);
  check_axes(bias_info, {m.output.support}, bias_subject);
  m.bias = read_all<double>(kBias, bias_info, DType::Float64, bias_subject);
}

Model Reader::read_model() {
  const Attrs root = read_root(Content::Model);
  Model m;
  m.metadata = read_metadata(root);

  // A model names only its supports; its operator is layout. It has no
  // rows, quantities or correspondences.
  std::vector<Named> supports;
  for (Named& n : named_objects()) {
    need(n.kind == kSupportKind, "X2",
         quoted(n.name) + " is of the kind " + quoted(n.kind) +
             "; a model holds its supports and its operator only",
         n.name);
    supports.push_back(std::move(n));
  }
  need(supports.size() <= kMaxSupports, "X11",
       "the file holds more supports than this draft reads", "");
  // A model has no rows, and only fixed supports reach here.
  m.supports = read_supports(supports, 0);
  read_operator(m);

  need(unclaimed_.empty(), "X2",
       unclaimed_.empty() ? std::string()
                          : "the file holds " + quoted(*unclaimed_.begin()) +
                                ", which a model does not hold",
       "");
  validate_model(m);
  return m;
}

// Runs `layout` on a file created exclusively at `path`: an existing file
// is refused and never touched again, and what a failure leaves is removed.
template <class Layout>
void write_new(const std::string& path, Layout layout) {
  std::string rule;
  std::string message;
  std::string where;
  {
    File f = File::create(path);
    try {
      layout(f);
      f.close();
      return;
    } catch (const Error& e) {
      rule = e.rule();
      message = e.what();
      where = e.path();
    } catch (const std::exception& e) {
      message = e.what();
    }
  }
  // The file is released; what is left of it goes.
  throw Error(rule, message + "; " + internal::removed(path), where);
}

}  // namespace

void write_fresh(const Study& study, const std::string& path) {
  validate(study);
  write_new(path, [&](File& f) { write_layout(f, study); });
}

Study read_study(const std::string& path) { return Reader(path).read(); }

void write_fresh(const Model& m, const std::string& path) {
  validate_model(m);
  write_new(path, [&](File& f) { write_model_layout(f, m); });
}

Model read_model(const std::string& path) { return Reader(path).read_model(); }

}  // namespace exchange
}  // namespace gamut_core
