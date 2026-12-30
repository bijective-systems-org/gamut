// The HDF5 mapping of gamut/2 files (SPEC.md sections 3 and 7.1).
// Identification and the full readers share the root checks. The readers
// check the rest of the layout and apply the same validation as the writers.
#include "study.hpp"

#include <hdf5.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <exception>
#include <initializer_list>
#include <map>
#include <new>
#include <optional>
#include <set>
#include <utility>

#include "bare_dimension.hpp"
#include "codec.hpp"
#include "contract.hpp"
#include "frames.hpp"
#include "marker.hpp"
#include "operator_data.hpp"
#include "h5.hpp"
#include "identify.hpp"
#include "names.hpp"
#include "reader.hpp"
#include "slabs.hpp"
#include "spool.hpp"
#include "storage.hpp"
#include "stored.hpp"
#include "types.hpp"

namespace gamut_core {
namespace exchange {

namespace {

using internal::DsetInfo;
using internal::File;
using internal::Id;
using internal::RawAttr;

// The names of the layout.
// The root attribute that names the format by its value: kExchangeFormat, or
// kOriginalFormat in a gamut/1 file. The retired draft's marker is refused
// wherever it appears.
const char kFormatAttr[] = "format";
const char kOriginalFormat[] = "gamut/1";
const char kRetiredMarkerAttr[] = "gamut_draft";
const char kKindAttr[] = "gamut_kind";
const char kUnitsAttr[] = "units";
const char kSupportAttr[] = "gamut_support";
// A quantity's fixed axes and a label axis's labels, each a list joined by
// kNameSeparator.
const char kAxesAttr[] = "gamut_axes";
const char kLabelsAttr[] = "gamut_labels";
// Of a marked file: a long name, and the mark of a label or label axis
// whose categories stand in a table, with the table and its dimension.
const char kLongNameAttr[] = "long_name";
const char kDescriptionAttr[] = "gamut_description";
// Its place in the producer's order of the objects of its kind.
const char kOrderAttr[] = "gamut_order";
const char kTableAttr[] = "gamut_table";
const char kTableForm[] = "1";
const char kTablePrefix[] = "gamut_table_";
const char kEntryPrefix[] = "gamut_entry_";
const char kTableKind[] = "table";
// Its version ids at the root (SPEC.md 2.4.1).
const char kVersionIdAttr[] = "version_id";
const char kAncestorsAttr[] = "ancestor_version_ids";
const char kAncestorRowsAttr[] = "ancestor_row_counts";
const char kAddedAttr[] = "added_version_ids";
const char kComputedFromAttr[] = "computed_from_version_id";
const char kTrainedOnAttr[] = "trained_on_version_ids";
const char kDerivedFromAttr[] = "derived_from_version_ids";
const char kCreatedAttr[] = "created";
const char kWriterAttr[] = "written_with";
const char kModelVersionAttr[] = "gamut_model_version_id";
const char kQueryVersionAttr[] = "gamut_query_version_id";
// A quantity's element type when it is not float64: "float32" or "int64",
// declared beside the stored type, which must be exactly that one. Absent
// for float64, the one form a float64 quantity has.
const char kDtypeAttr[] = "gamut_dtype";
// A row quantity's input declaration: its role, text, absent when it
// declares none, never empty; its limits, float64, both or neither.
const char kRoleAttr[] = "gamut_role";
const char kLowerAttr[] = "gamut_lower";
const char kUpperAttr[] = "gamut_upper";
// A time input's run group: the name of a group label.
const char kRunGroupAttr[] = "gamut_run_group";
// A result's relation (gamut/1 section 6): the result it describes; a
// statistic, its optional method and a quantile's q, float64; or the
// scalar input of a derivative. Each text absent when not declared, never
// empty.
const char kOfAttr[] = "gamut_of";
const char kStatisticAttr[] = "gamut_statistic";
const char kMethodAttr[] = "gamut_method";
const char kQAttr[] = "gamut_q";
const char kWithRespectToAttr[] = "gamut_with_respect_to";
// A field's vector component (gamut/1 section 4.4): the vector it belongs
// to and the axis it is along, both text, both or neither, never empty.
const char kVectorAttr[] = "gamut_vector";
const char kComponentAttr[] = "gamut_component";
const char kRoundBitsAttr[] = "gamut_round_bits";
// A position-field support: the vector whose components are its positions,
// and the directions they have, joined by kNameSeparator.
const char kPositionVectorAttr[] = "gamut_position_vector";
const char kCoordinatesAttr[] = "gamut_coordinates";
// The frame that the points of a support or the direction of a component are
// in. On a support kCoordinatesAttr names the coordinates beside it.
const char kFrameAttr[] = "gamut_frame";
// What a quantity was made with, an attribute for each of the producer's words
// that follows this.
const char kReferenceValueAttr[] = "gamut_reference_value_";
// A frame: the one it is given in, and by a vector's name or kSameAsParent its
// origin and axes; the axis that r and theta are about.
const char kFrameParentAttr[] = "gamut_parent";
const char kOriginAttr[] = "gamut_origin";
const char* const kAxisAttrs[3] = {"gamut_x_axis", "gamut_y_axis", "gamut_z_axis"};
const char kCylindricalAxisAttr[] = "gamut_cylindrical_axis";
// The study's generalisation group, at the root: the name of a group label.
const char kGeneralisationGroupAttr[] = "generalisation_group";
const char kFromAttr[] = "gamut_from";
const char kToAttr[] = "gamut_to";
const char kFileIdAttr[] = "file_id";
const char kRevisionAttr[] = "revision";
const char kParentAttr[] = "parent_revision";
const char kNoteAttr[] = "note";
const char kMarkingAttr[] = "marking";
// Each keyed note is the root attribute kKeyedNotePrefix + its key.
const std::size_t kNotePrefixBytes = sizeof kKeyedNotePrefix - 1;
// What a file holds: absent for a study, kModelContent for a model.
const char kContentAttr[] = "gamut_content";
const char kModelContent[] = "model";
// A contract's operations; in a study, a prediction's bindings alone.
const char kOperations[] = "gamut_operators";
// A prediction's sources at the root of its study, beside its bindings.
const char kModelIdAttr[] = "gamut_model_id";
const char kModelRevisionAttr[] = "gamut_model_revision";
const char kQueryIdAttr[] = "gamut_query_id";
const char kQueryRevisionAttr[] = "gamut_query_revision";
// Refuse these members of an earlier draft model layout by name, without
// reading them.
const char* const kEarlierModelMembers[] = {"gamut_payload", "gamut_payload_bytes"};
const char kRow[] = "row";
// The coordinate dimension of points of each width, 1 to 3, by index
// width - 1: one dimension without variable per width a support of the
// file uses, its length that width, shared by every support of that width.
// A points dataset's width is the one of the dimension attached to its
// second axis, never inferred from its extent.
const char* const kCoordinateDims[kMaxDimensions] = {"gamut_x", "gamut_xy", "gamut_xyz"};
const char kEndDim[] = "gamut_end";
const char kPointsPrefix[] = "gamut_points_";
// The reference shape of a position-field support, stored as points are.
const char kReferencePrefix[] = "gamut_reference_";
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
// A moving support S: its stable site IDs on S itself, as a fixed support's;
// its catalog's instance IDs, a coordinate variable of their own; every
// instance's positions, [gamut_instances_S, S, D], on gamut_points_S; a
// selector per row on gamut_selector_S, as a changing support's; and, when
// its instance IDs are a group label's codes, that label's name on S. None
// of the changing support's dimensions: its values are [row, S, ...].
const char kInstancesPrefix[] = "gamut_instances_";
const char kGroupAttr[] = "gamut_group";
// The cells of a fixed or moving support S: their IDs, a coordinate variable of their
// own; a type per cell on it; the offsets on a dimension of cells + 1
// entries; and the site IDs the cells refer to on a dimension of one entry
// per reference. All six or none.
const char kCellsPrefix[] = "gamut_cells_";
const char kCellTypesPrefix[] = "gamut_cell_types_";
const char kCellOffsetsPrefix[] = "gamut_cell_offsets_";
const char kCellNodesPrefix[] = "gamut_cell_nodes_";
const char kCellBoundaryPrefix[] = "gamut_cell_boundary_";
const char kCellGeometryPrefix[] = "gamut_cell_geometry_";
const char kCellStartsPrefix[] = "gamut_cell_starts_";
const char kCellSamplesPrefix[] = "gamut_cell_samples_";
const char kCellEntryPrefix[] = "gamut_cell_entry_";
// How netCDF-C names a dimension that has no coordinate variable.
const char kDimensionPhrase[] = "This is a netCDF dimension but not a netCDF variable.";

// The values of gamut_kind.
const char kSupportKind[] = "support";
const char kPointsKind[] = "points";
const char kChangingKind[] = "changing";
const char kMovingKind[] = "moving";
const char kPositionFieldsKind[] = "position_fields";
const char kInstancesKind[] = "instances";
const char kIdsKind[] = "ids";
const char kGeometryKind[] = "geometry";
const char kSelectorKind[] = "selector";
const char kOffsetsKind[] = "offsets";
const char kCellsKind[] = "cells";
const char kCellTypesKind[] = "cell_types";
const char kCellOffsetsKind[] = "cell_offsets";
const char kCellGeometryKind[] = "cell_geometry";
const char kCellStartsKind[] = "cell_starts";
const char kCellNodesKind[] = "cell_nodes";
const char kCoordinatesKind[] = "coordinates";
const char kLabelsKind[] = "labels";
const char kIndexKind[] = "index";
// A row quantity without fixed axes, one with them, a node quantity, a cell
// quantity.
const char kScalarKind[] = "scalar";
const char kArrayKind[] = "array";
const char kNodeKind[] = "node";
const char kCellKind[] = "cell";
// One value for the whole study, an HDF5 scalar dataset.
const char kConstantKind[] = "constant";
const char kCorrespondenceKind[] = "correspondence";
// A categorical row label; not a label axis, which is "labels".
const char kRowLabelKind[] = "label";
// A mesh label of a fixed support's sites, or of its cells.
const char kNodeLabelKind[] = "node_label";
const char kCellLabelKind[] = "cell_label";
const char kReasonsKind[] = "reasons";
const char kFrameKind[] = "frame";

// HDF5's dimension-scale attributes, which carry the layout, not the study:
// CLASS and NAME mark a scale and REFERENCE_LIST lists the axes attached to
// it; DIMENSION_LIST lists the scales attached to a variable's axes. Never on
// the root; where each may stand is decided with the object's role.
const std::set<std::string> kScaleAttrs = {"CLASS", "NAME", "REFERENCE_LIST", "DIMENSION_LIST"};
// The CLASS of a dimension scale, as H5DSset_scale writes it.
const char kScaleClass[] = "DIMENSION_SCALE";
// netCDF-C's provenance: text, on the root alone.
const char kNcPropertiesAttr[] = "_NCProperties";
// netCDF-C's dimension IDs: an int32 on each dimension scale, and on each
// variable the IDs of its dimensions in order. A file carries them on every
// such object or on none; they are decided against the scales attached.
const char kDimIdAttr[] = "_Netcdf4Dimid";
const char kDimIdsAttr[] = "_Netcdf4Coordinates";

void need(bool ok, const char* rule, const std::string& message, const std::string& path) {
  if (!ok) throw Error(rule, message, path);
}

std::string quoted(const std::string& s) { return "\"" + s + "\""; }

// A text attribute: a scalar fixed-length string, read whole, either as
// gamut/2 writes it (UTF-8, NUL-padded, no NUL inside) or as NC_CHAR.
// netCDF-C and h5netcdf use different padding tags for the same exact
// bytes, with no stored NUL. Both require valid UTF-8. A variable-length
// string (NC_STRING) is neither. A refusal names `subject` and carries
// `path`.
// The text of a `foreign` file can be a variable-length string.
void check_text(const RawAttr& a, const std::string& subject, const std::string& path,
                bool foreign) {
  const std::string where = subject + ": the attribute " + quoted(a.name);
  const internal::AttrType& t = a.type;
  if (foreign && t.klass == H5T_STRING && t.variable_length && t.points == 1) {
    need(internal::valid_utf8(a.value.as_text()), "X4", where + " is not valid UTF-8", path);
    return;
  }
  const bool whole = !a.too_large && t.klass == H5T_STRING && !t.variable_length &&
                     t.scalar_dataspace && a.raw_bytes.size() == t.size;
  const bool fixed_text = internal::is_spec_string(t) && !internal::embedded_nul(a.raw_bytes);
  const bool nc_char = t.cset == H5T_CSET_ASCII &&
                       (t.strpad == H5T_STR_NULLTERM || t.strpad == H5T_STR_NULLPAD) &&
                       a.raw_bytes.find('\0') == std::string::npos;
  need(whole && (fixed_text || nc_char), "X4", where + " is not a scalar fixed-length UTF-8 string",
       path);
  need(internal::valid_utf8(a.value.as_text()), "X4", where + " is not valid UTF-8", path);
}

std::string at_root(const std::string& name) { return "/" + name; }
std::string points_of(const std::string& support) { return kPointsPrefix + support; }
std::string reference_of(const std::string& support) { return kReferencePrefix + support; }
std::string pairs_of(const std::string& correspondence) { return kPairsPrefix + correspondence; }
std::string reasons_of(const std::string& quantity) { return kReasonPrefix + quantity; }
std::string ids_of(const std::string& support) { return kIdsPrefix + support; }
std::string geometry_of(const std::string& support) { return kGeometryPrefix + support; }
std::string selector_of(const std::string& support) { return kSelectorPrefix + support; }
std::string offsets_of(const std::string& support) { return kOffsetsPrefix + support; }
std::string sites_of(const std::string& support) { return kSitesPrefix + support; }
std::string boundary_of(const std::string& support) { return kBoundaryPrefix + support; }
std::string samples_of(const std::string& support) { return kSamplesPrefix + support; }
std::string instances_of(const std::string& support) { return kInstancesPrefix + support; }
std::string cells_of(const std::string& support) { return kCellsPrefix + support; }
std::string cell_types_of(const std::string& support) { return kCellTypesPrefix + support; }
std::string cell_offsets_of(const std::string& support) { return kCellOffsetsPrefix + support; }
std::string cell_nodes_of(const std::string& support) { return kCellNodesPrefix + support; }
std::string cell_boundary_of(const std::string& support) { return kCellBoundaryPrefix + support; }
std::string cell_geometry_of(const std::string& support) { return kCellGeometryPrefix + support; }
std::string cell_starts_of(const std::string& support) { return kCellStartsPrefix + support; }
std::string cell_samples_of(const std::string& support) { return kCellSamplesPrefix + support; }
std::string cell_entry_of(const std::string& support) { return kCellEntryPrefix + support; }
// The coordinate dimension of a support's points, for a width
// check_dimensions has accepted.
std::string coordinates_of(const Support& s) { return kCoordinateDims[s.dimensions - 1]; }
// All three, for a message.
std::string coordinate_dims_text() {
  return quoted(kCoordinateDims[0]) + ", " + quoted(kCoordinateDims[1]) + " or " +
         quoted(kCoordinateDims[2]);
}
// A changing support has separate sample scales for sites and cells.
// Shared cells have their own IDs. Other dimensions use their names.
std::string scale_of(const Dimension& d) {
  switch (d.role) {
    case DimensionRole::Samples: return samples_of(d.name);
    case DimensionRole::CellSamples: return cell_samples_of(d.name);
    case DimensionRole::Cells: return cells_of(d.name);
    default: return d.name;
  }
}
// "x", "x/y" or "x/y/z".
std::string directions_of(std::size_t dimensions) {
  return join_names({kComponentAxes, kComponentAxes + dimensions});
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

// The exact stored type of a quantity of `dtype`: little-endian, IEEE for
// the floating types. A reader converts nothing, so it is the only one.
hid_t stored_type(DType dtype) {
  switch (dtype) {
    case DType::Float32: return H5T_IEEE_F32LE;
    case DType::Int64: return H5T_STD_I64LE;
    default: return H5T_IEEE_F64LE;
  }
}


// Whether a dataset of exactly `type`, created with `dcpl`, has a fill value
// this format allows: HDF5's default, none, as this library and netCDF-C
// without fill leave it, or netCDF's default fill value for that very type,
// as netCDF-C sets it in fill mode. Any other, zero and NaN included, is a
// value the file never states.
bool netcdf_fill(hid_t dcpl, hid_t type) {
  H5D_fill_value_t state = H5D_FILL_VALUE_ERROR;
  if (H5Pfill_value_defined(dcpl, &state) < 0) return false;
  if (state == H5D_FILL_VALUE_DEFAULT || state == H5D_FILL_VALUE_UNDEFINED) return true;
  if (state != H5D_FILL_VALUE_USER_DEFINED) return false;
  const auto is = [&](hid_t memory, auto fill) {
    decltype(fill) given{};
    return H5Pget_fill_value(dcpl, memory, &given) >= 0 && given == fill;
  };
  if (type == H5T_STD_I64LE) return is(H5T_NATIVE_INT64, kNetcdfFillInt64);
  if (type == H5T_STD_I32LE) return is(H5T_NATIVE_INT32, kNetcdfFillInt32);
  if (type == H5T_STD_U8LE) return is(H5T_NATIVE_UINT8, kNetcdfFillUByte);
  if (type == H5T_IEEE_F32LE) return is(H5T_NATIVE_FLOAT, kNetcdfFillFloat);
  if (type == H5T_IEEE_F64LE) return is(H5T_NATIVE_DOUBLE, kNetcdfFillDouble);
  return false;
}

// --- writing -------------------------------------------------------------

// Writes the values of the dataset at `path` in blocks of whole chunks, each
// chunk once. `values(first, n)` gives a pointer to n consecutive values.
template <class T, class Values>
void write_blocks(File& f, const std::string& path, DType dtype, const std::vector<hsize_t>& shape,
                  Values values) {
  std::size_t first = 0;
  for (Slabs slabs(sizeof(T), shape); slabs.more(); slabs.next()) {
    f.write_chunks(path, dtype, slabs.start(), slabs.count(), values(first, slabs.size()),
                   read_threads(slabs.size() * sizeof(T)));
    first += slabs.size();
  }
}

template <class T>
void write_blocks(File& f, const std::string& path, DType dtype, const std::vector<hsize_t>& shape,
                  const Array<T>& values) {
  Window<T> window(values);
  Checksum sum;
  const bool in_memory = values.in_memory();
  write_blocks<T>(f, path, dtype, shape, [&](std::size_t first, std::size_t n) {
    const T* block = window.at(first, n);
    if (!in_memory) sum.add(block, n * sizeof(T));
    return block;
  });
  // Values from another file are compared with what was written by their
  // checksum, not read again.
  if (!in_memory && !values.checksum()) values.set_checksum(sum.value());
}

// A coordinate variable: the dimension `name` and its values.
template <class T>
void write_coordinate(File& f, const std::string& name, const Array<T>& values) {
  const std::string path = at_root(name);
  const DType dtype = std::is_same<T, double>::value ? DType::Float64 : DType::Int64;
  const std::vector<hsize_t> shape = {extent(values.size())};
  if (!spooled_in(values, f, path)) {
    f.create_dataset(path, dtype, 0, shape, {}, {}, {}, true);
    write_blocks(f, path, dtype, shape, values);
  }
  f.mark_coordinate_scale(path, name);
}

// The positions of an index or label axis.
Array<std::int64_t> positions(std::size_t n) {
  std::vector<std::int64_t> out(n);
  for (std::size_t k = 0; k < n; ++k) out[k] = static_cast<std::int64_t>(k);
  return out;
}

// Axis k of the dataset `name` attached to the dimension scale scales[k].
void attach(File& f, const std::string& name, const std::vector<std::string>& scales) {
  std::vector<std::string> paths;
  for (const std::string& scale : scales) paths.push_back(at_root(scale));
  f.attach_scales(at_root(name), paths);
}

// A dataset of `shape`, stored as the file's version says, axis k attached
// to the dimension scale scales[k].
template <class T>
void write_array(File& f, const std::string& name, DType dtype, const std::vector<hsize_t>& shape,
                 const Array<T>& values, const std::vector<std::string>& scales) {
  const std::string path = at_root(name);
  if (!spooled_in(values, f, path)) {
    f.create_dataset(path, dtype, 0, shape, {}, {}, {});
    write_blocks(f, path, dtype, shape, values);
  }
  attach(f, name, scales);
}

// What an object tells people. A file for 3.0 has none of it.
void write_shown(File& f, const std::string& path, const Shown& shown, Version version) {
  if (!shown.name.empty()) f.write_attr(path, kLongNameAttr, text(shown.name));
  if (!shown.description.empty()) f.write_attr(path, kDescriptionAttr, text(shown.description));
  if (shown.place && version != Version::V3_0) {
    f.write_attr(path, kOrderAttr, AttrValue::integer(*shown.place));
  }
}

// The categories of the label or label axis `name`: as one attribute when
// they fit it, and otherwise in a table.
void write_categories(File& f, const std::string& name, const std::vector<std::string>& labels) {
  const std::string path = at_root(name);
  if (fits_label_list(labels)) {
    f.write_attr(path, kLabelsAttr, text(join_names(labels)));
    return;
  }
  f.write_attr(path, kTableAttr, text(kTableForm));
  const std::string table = kTablePrefix + name, entry = kEntryPrefix + name;
  std::size_t width = 2;
  for (const std::string& label : labels) width = std::max(width, label.size());
  f.make_scale(at_root(entry), extent(labels.size()), false);
  f.create_dataset(at_root(table), DType::String, width, {extent(labels.size())}, {}, {}, {});
  const std::size_t chunk =
      static_cast<std::size_t>(internal::marked_chunk(width, {extent(labels.size())})[0]);
  for (std::size_t first = 0; first < labels.size(); first += chunk) {
    const std::size_t last = std::min(labels.size(), first + chunk);
    f.write_strings(at_root(table), first,
                    {labels.begin() + static_cast<std::ptrdiff_t>(first),
                     labels.begin() + static_cast<std::ptrdiff_t>(last)});
  }
  attach(f, table, {entry});
  f.write_attr(at_root(table), kKindAttr, text(kTableKind));
}

// The format and the metadata, which a study and a model share.
void write_root(File& f, const Metadata& m, Version version) {
  f.write_attr("/", kFormatAttr, text(kExchangeFormat));
  if (version != Version::V3_0) {
    f.write_attr("/", marker_name(version), text(kMarkerText));
    f.write_attr("/", kVersionIdAttr, text(*m.version_id));
    if (!m.ancestors.empty()) {
      f.write_attr("/", kAncestorsAttr, text(join_names(m.ancestors)));
      f.write_attr("/", kAncestorRowsAttr, text(join_counts(m.ancestor_rows)));
    }
    if (!m.added.empty()) f.write_attr("/", kAddedAttr, text(join_names(m.added)));
    if (m.computed_from) f.write_attr("/", kComputedFromAttr, text(*m.computed_from));
    if (!m.derived_from.empty()) {
      f.write_attr("/", kDerivedFromAttr, text(join_names(m.derived_from)));
    }
    if (!m.trained_on.empty()) f.write_attr("/", kTrainedOnAttr, text(join_names(m.trained_on)));
    if (m.created) f.write_attr("/", kCreatedAttr, text(*m.created));
    if (m.writer) f.write_attr("/", kWriterAttr, text(*m.writer));
  }
  if (m.file_id) f.write_attr("/", kFileIdAttr, text(*m.file_id));
  if (m.revision) f.write_attr("/", kRevisionAttr, AttrValue::integer(*m.revision));
  if (m.parent_revision) f.write_attr("/", kParentAttr, AttrValue::integer(*m.parent_revision));
  if (m.note) f.write_attr("/", kNoteAttr, text(*m.note));
  if (m.marking) f.write_attr("/", kMarkingAttr, text(*m.marking));
  if (m.title) f.write_attr("/", "title", text(*m.title));
  if (m.license) f.write_attr("/", "license", text(*m.license));
  if (m.references) f.write_attr("/", "references", text(*m.references));
  if (m.source) f.write_attr("/", "source", text(*m.source));
  // Text as other text (one NUL for empty text), numbers as scalar
  // little-endian int64 or IEEE float64 with their bits; no group.
  for (const auto& note : m.keyed_notes) {
    f.write_attr("/", kKeyedNotePrefix + note.first, note_attribute(note.second));
  }
}

// A dataset of the layout of a changing support, marked with its kind.
template <class T>
void write_part(File& f, const std::string& name, const char* kind, DType dtype,
                const std::vector<hsize_t>& shape, const Array<T>& values,
                const std::vector<std::string>& scales) {
  write_array(f, name, dtype, shape, values, scales);
  f.write_attr(at_root(name), kKindAttr, text(kind));
}

// A changing support: its instance IDs as its coordinate variable; its
// catalog's site IDs and points on its sites dimension and its geometry on
// its boundary dimension; why an instance has no sites beside its ID, where
// some have none; a selector per row; the row offsets on the shared
// row boundary dimension. Its quantities lie on its samples dimension.
void write_changing(File& f, const Support& s) {
  write_coordinate(f, s.name, s.instance_ids);
  f.write_attr(at_root(s.name), kKindAttr, text(kChangingKind));
  if (s.group) f.write_attr(at_root(s.name), kGroupAttr, text(*s.group));
  const std::string sites = sites_of(s.name);
  const std::string boundary = boundary_of(s.name);
  const hsize_t n_sites = extent(s.site_ids.size());
  f.make_scale(at_root(sites), n_sites, false);
  f.make_scale(at_root(boundary), extent(s.geometry.size()), false);
  f.make_scale(at_root(samples_of(s.name)), static_cast<hsize_t>(s.row_offsets.back()), false);
  write_part(f, ids_of(s.name), kIdsKind, DType::Int64, {n_sites}, s.site_ids, {sites});
  const std::string points = points_of(s.name);
  write_part(f, points, kPointsKind, DType::Float64, {n_sites, extent(s.dimensions)},
             s.points, {sites, coordinates_of(s)});
  f.write_attr(at_root(points), kUnitsAttr, text(s.units));
  write_part(f, geometry_of(s.name), kGeometryKind, DType::Int64, {extent(s.geometry.size())},
             s.geometry, {boundary});
  write_part(f, selector_of(s.name), kSelectorKind, DType::Int64, {extent(s.selectors.size())},
             s.selectors, {kRow});
  write_part(f, offsets_of(s.name), kOffsetsKind, DType::Int64, {extent(s.row_offsets.size())},
             s.row_offsets, {kRowBoundaryDim});
  if (s.reasons.empty()) return;
  write_part(f, reasons_of(s.name), kReasonsKind, DType::UInt8, {extent(s.reasons.size())},
             s.reasons, {s.name});
}

// The cells of a support, in the order held: their IDs as their own
// coordinate variable, a type per cell on it, the offsets on the cell
// boundary dimension and the site references on the cell entry dimension.
void write_cells(File& f, const Support& s) {
  const Cells& c = *s.cells;
  const std::string cells = cells_of(s.name);
  const std::string boundary = cell_boundary_of(s.name);
  const std::string entry = cell_entry_of(s.name);
  write_coordinate(f, cells, c.ids);
  f.write_attr(at_root(cells), kKindAttr, text(kCellsKind));
  f.make_scale(at_root(boundary), extent(c.offsets.size()), false);
  f.make_scale(at_root(entry), extent(c.node_ids.size()), false);
  write_part(f, cell_types_of(s.name), kCellTypesKind, DType::UInt8, {extent(c.types.size())},
             c.types, {cells});
  write_part(f, cell_offsets_of(s.name), kCellOffsetsKind, DType::Int64,
             {extent(c.offsets.size())}, c.offsets, {boundary});
  write_part(f, cell_nodes_of(s.name), kCellNodesKind, DType::Int64,
             {extent(c.node_ids.size())}, c.node_ids, {entry});
  if (s.changing()) {
    // These count cells, independently of the offsets into node_ids.
    write_part(f, cell_geometry_of(s.name), kCellGeometryKind, DType::Int64,
               {extent(c.instance_offsets.size())}, c.instance_offsets, {boundary_of(s.name)});
    write_part(f, cell_starts_of(s.name), kCellStartsKind, DType::Int64,
               {extent(c.row_offsets.size())}, c.row_offsets, {kRowBoundaryDim});
    f.make_scale(at_root(cell_samples_of(s.name)), static_cast<hsize_t>(c.row_offsets.back()), false);
  }
}

// A moving support: its stable site IDs as its coordinate variable, the
// scale of its quantities, cells and labels as a fixed support's, with its
// group when it names one; its instance IDs as a coordinate variable of
// their own; the positions exactly as held, [instances, sites, width] in C
// order, an empty catalog included; a selector per row.
void write_moving(File& f, const Support& s) {
  const std::string path = at_root(s.name);
  write_coordinate(f, s.name, s.site_ids);
  f.write_attr(path, kKindAttr, text(kMovingKind));
  if (s.group) f.write_attr(path, kGroupAttr, text(*s.group));
  const std::string instances = instances_of(s.name);
  write_coordinate(f, instances, s.instance_ids);
  f.write_attr(at_root(instances), kKindAttr, text(kInstancesKind));
  const std::string points = points_of(s.name);
  write_part(f, points, kPointsKind, DType::Float64,
             {extent(s.instance_ids.size()), extent(s.site_ids.size()), extent(s.dimensions)},
             s.points, {instances, s.name, coordinates_of(s)});
  f.write_attr(at_root(points), kUnitsAttr, text(s.units));
  write_part(f, selector_of(s.name), kSelectorKind, DType::Int64, {extent(s.selectors.size())},
             s.selectors, {kRow});
  if (s.cells) write_cells(f, s);
}

// The frame of a support's points and the names of their coordinates, which a
// position-field support has already.
void write_placement(File& f, const Support& s) {
  const std::string path = at_root(s.name);
  if (!s.frame.empty()) f.write_attr(path, kFrameAttr, text(s.frame));
  if (!s.directions.empty() && !s.position_fields()) f.write_attr(path, kCoordinatesAttr, text(coordinate_names(s)));
}

// A frame is a number without a meaning, as a constant is stored, that carries
// what is stated.
void write_frame(File& f, const Frame& x, Version version) {
  const std::string path = at_root(x.name);
  const std::int32_t none = 0;
  f.create_dataset(path, DType::Int32, 0, {}, {}, {}, {});
  write_blocks<std::int32_t>(f, path, DType::Int32, {},
                             [&](std::size_t, std::size_t) { return &none; });
  attach(f, x.name, {});
  f.write_attr(path, kKindAttr, text(kFrameKind));
  const auto part = [&](const char* key, const std::string& value) {
    if (!value.empty()) f.write_attr(path, key, text(value));
  };
  part(kFrameParentAttr, x.parent);
  part(kOriginAttr, x.origin);
  for (std::size_t k = 0; k < x.axes.size(); ++k) part(kAxisAttrs[k], x.axes[k]);
  part(kCylindricalAxisAttr, x.cylindrical_axis);
  write_shown(f, path, x.shown, version);
}

void write_support(File& f, const Support& s) {
  if (s.changing()) {
    write_changing(f, s);
    if (s.cells) write_cells(f, s);
    return;
  }
  if (s.moving()) {
    write_moving(f, s);
    return;
  }
  write_coordinate(f, s.name, s.site_ids);
  f.write_attr(at_root(s.name), kKindAttr,
               text(s.position_fields() ? kPositionFieldsKind : kSupportKind));
  if (s.position_fields()) {
    f.write_attr(at_root(s.name), kPositionVectorAttr, text(s.position_vector));
    f.write_attr(at_root(s.name), kCoordinatesAttr, text(coordinate_names(s)));
    if (!s.reference) {
      if (s.cells) write_cells(f, s);
      return;
    }
  }
  // The units belong to the coordinates, not to the site IDs.
  const std::string points = s.position_fields() ? reference_of(s.name) : points_of(s.name);
  write_array(f, points, DType::Float64, {extent(s.site_ids.size()), extent(s.dimensions)},
              s.points, {s.name, coordinates_of(s)});
  f.write_attr(at_root(points), kKindAttr, text(kPointsKind));
  f.write_attr(at_root(points), kUnitsAttr, text(s.units));
  if (s.cells) write_cells(f, s);
}

void write_supports(File& f, const std::vector<Support>& supports, Version version) {
  // One coordinate dimension for each width in use, even by a support
  // without sites, and none for another width; a two-coordinate support
  // keeps gamut_xy exactly as before.
  bool used[kMaxDimensions] = {};
  for (const Support& sup : supports) {
    if (!sup.position_fields() || sup.reference) used[sup.dimensions - 1] = true;
  }
  for (std::size_t w = 0; w < kMaxDimensions; ++w) {
    if (used[w]) f.make_scale(at_root(kCoordinateDims[w]), extent(w + 1), false);
  }
  for (const Support& sup : supports) {
    write_support(f, sup);
    write_placement(f, sup);
    write_shown(f, at_root(sup.name), sup.shown, version);
  }
}

// Each axis a coordinate variable: its float64 coordinates with their
// units, or its positions with its labels.
void write_axes(File& f, const std::vector<Axis>& axes, Version version) {
  for (const Axis& a : axes) {
    const std::string path = at_root(a.name);
    if (a.kind == AxisKind::Coordinates) {
      write_coordinate(f, a.name, a.coordinates);
      f.write_attr(path, kKindAttr, text(kCoordinatesKind));
      f.write_attr(path, kUnitsAttr, text(a.units));
    } else {
      write_coordinate(f, a.name, positions(a.size()));
      if (a.kind == AxisKind::Labels) {
        f.write_attr(path, kKindAttr, text(kLabelsKind));
        write_categories(f, a.name, a.labels);
      } else {
        f.write_attr(path, kKindAttr, text(kIndexKind));
      }
    }
    write_shown(f, path, a.shown, version);
  }
}

// The group of the operation `name` below gamut_operators, with its
// binding; returns its path. Results and their keys are paired by position.
std::string write_binding(File& f, const std::string& name, const Binding& b) {
  const std::string path = at_root(kOperations) + "/" + name;
  f.make_group(path);
  f.write_attr(path, "type", text(b.type));
  f.write_attr(path, "inputs", text(join_names(b.inputs)));
  std::vector<std::string> results, outputs;
  for (const auto& binding : b.outputs) {
    results.push_back(binding.first);
    outputs.push_back(binding.second);
  }
  f.write_attr(path, "results", text(join_names(results)));
  f.write_attr(path, "outputs", text(join_names(outputs)));
  return path;
}

// The sources at the root; then the bindings, an operation group each and
// nothing more.
void write_attribution(File& f, const Attribution& a) {
  f.write_attr("/", kModelIdAttr, text(a.model_id));
  f.write_attr("/", kModelRevisionAttr, AttrValue::integer(a.model_revision));
  f.write_attr("/", kQueryIdAttr, text(a.query_id));
  f.write_attr("/", kQueryRevisionAttr, AttrValue::integer(a.query_revision));
  if (a.model_version_id) f.write_attr("/", kModelVersionAttr, text(*a.model_version_id));
  if (a.query_version_id) f.write_attr("/", kQueryVersionAttr, text(*a.query_version_id));
  f.make_group(at_root(kOperations));
  for (const auto& op : a.operations) write_binding(f, op.first, op.second);
}

std::string mesh_label_scale(const Study& study, const MeshLabel& l) {
  if (l.association == Association::Cell) return cells_of(l.support);
  // A changing support's own scale holds instance IDs. A label on its
  // sites follows the stored catalog, including sites no row selects.
  return study.find_support(l.support)->changing() ? sites_of(l.support) : l.support;
}

// Each label has one dimension and one stored width, regardless of what
// its codes identify. Validation has checked that every code fits.
template <class Label>
void write_codes(File& f, const Label& l, const std::string& scale) {
  const std::vector<hsize_t> shape = {extent(l.codes.size())};
  if (l.dtype == DType::Int64) {
    write_array(f, l.name, DType::Int64, shape, l.codes, {scale});
    f.write_attr(at_root(l.name), kDtypeAttr, text(dtype_name(DType::Int64)));
    return;
  }
  const std::string path = at_root(l.name);
  f.create_dataset(path, DType::Int32, 0, shape, {}, {}, {});
  Window<std::int64_t> codes(l.codes);
  std::vector<std::int32_t> stored;
  write_blocks<std::int32_t>(f, path, DType::Int32, shape, [&](std::size_t first, std::size_t n) {
    const std::int64_t* from = codes.at(first, n);
    stored.resize(n);
    for (std::size_t i = 0; i < n; ++i) stored[i] = static_cast<std::int32_t>(from[i]);
    return static_cast<const std::int32_t*>(stored.data());
  });
  attach(f, l.name, {scale});
}

void write_labels(File& f, const Study& s) {
  for (const RowLabel& l : s.labels) {
    const std::string path = at_root(l.name);
    write_codes(f, l, kRow);
    f.write_attr(path, kKindAttr, text(kRowLabelKind));
    f.write_attr(path, kRoleAttr, text(l.role));
    write_categories(f, l.name, l.categories);
    write_shown(f, path, l.shown, s.version);
  }
  for (const MeshLabel& l : s.mesh_labels) {
    const std::string path = at_root(l.name);
    write_codes(f, l, mesh_label_scale(s, l));
    f.write_attr(path, kKindAttr,
                 text(l.association == Association::Cell ? kCellLabelKind : kNodeLabelKind));
    f.write_attr(path, kSupportAttr, text(l.support));
    if (!l.categories.empty()) write_categories(f, l.name, l.categories);
    write_shown(f, path, l.shown, s.version);
  }
}

void write_layout(File& f, const Study& s, Version version) {
  write_root(f, s.metadata, version);
  if (s.generalisation_group) {
    f.write_attr("/", kGeneralisationGroupAttr, text(*s.generalisation_group));
  }
  if (s.attribution) write_attribution(f, *s.attribution);

  write_coordinate(f, kRow, s.rows);
  if (any_changing(s.supports)) {
    f.make_scale(at_root(kRowBoundaryDim), extent(s.rows.size() + 1), false);
  }

  for (const Frame& x : s.frames) write_frame(f, x, s.version);
  write_supports(f, s.supports, s.version);
  write_axes(f, s.axes, s.version);

  for (const Quantity& q : s.quantities) {
    const std::string path = at_root(q.name);
    std::vector<hsize_t> shape;
    std::vector<std::string> scales;
    for (const Dimension& d : shape_of(s, q).dims) {
      shape.push_back(static_cast<hsize_t>(d.extent));
      scales.push_back(scale_of(d));
    }
    // In the values' own type, written as held. A constant has no
    // dimension: an HDF5 scalar dataset, with no scale and so no netCDF
    // dimension.
    const DType dtype = q.values.dtype();
    q.values.visit(
        [&](const auto& values) { write_array(f, q.name, dtype, shape, values, scales); });
    if (q.association == Association::Constant) {
      f.write_attr(path, kKindAttr, text(kConstantKind));
    } else if (q.association == Association::Node || q.association == Association::Cell) {
      f.write_attr(path, kKindAttr,
                   text(q.association == Association::Cell ? kCellKind : kNodeKind));
      f.write_attr(path, kSupportAttr, text(q.support));
    } else {
      f.write_attr(path, kKindAttr, text(q.axes.empty() ? kScalarKind : kArrayKind));
    }
    f.write_attr(path, kUnitsAttr, text(q.units));
    write_shown(f, path, q.shown, s.version);
    if (!q.axes.empty()) f.write_attr(path, kAxesAttr, text(join_names(q.axes)));
    if (dtype != DType::Float64) f.write_attr(path, kDtypeAttr, text(dtype_name(dtype)));
    // The declaration as held: each limit a scalar little-endian IEEE
    // float64, every bit kept.
    if (!q.role.empty()) f.write_attr(path, kRoleAttr, text(q.role));
    if (q.result) f.write_attr(path, kRoleAttr, text(kResultRole));
    if (q.lower) f.write_attr(path, kLowerAttr, AttrValue::real(*q.lower));
    if (q.upper) f.write_attr(path, kUpperAttr, AttrValue::real(*q.upper));
    if (q.run_group) f.write_attr(path, kRunGroupAttr, text(*q.run_group));
    // The relation as held, each part only when declared; q a scalar
    // little-endian IEEE float64.
    const Relation& r = q.relation;
    if (!r.of.empty()) f.write_attr(path, kOfAttr, text(r.of));
    if (!r.statistic.empty()) f.write_attr(path, kStatisticAttr, text(r.statistic));
    if (!r.method.empty()) f.write_attr(path, kMethodAttr, text(r.method));
    if (r.q) f.write_attr(path, kQAttr, AttrValue::real(*r.q));
    if (!r.with_respect_to.empty()) f.write_attr(path, kWithRespectToAttr, text(r.with_respect_to));
    // The component as held, as validation decided.
    const Component& c = q.component;
    if (!c.vector.empty()) f.write_attr(path, kVectorAttr, text(c.vector));
    if (!c.axis.empty()) f.write_attr(path, kComponentAttr, text(c.axis));
    if (!c.frame.empty()) f.write_attr(path, kFrameAttr, text(c.frame));
    for (const auto& [word, name] : q.reference_values) {
      f.write_attr(path, kReferenceValueAttr + word, text(name));
    }
    if (q.round_bits) f.write_attr(path, kRoundBitsAttr, AttrValue::integer(*q.round_bits));
    // The reasons on the same dimensions and scales; none when every value
    // is present.
    if (!q.reasons.empty()) {
      const std::string plane = reasons_of(q.name);
      write_array(f, plane, DType::UInt8, shape, q.reasons, scales);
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
    write_array(f, c.name, DType::Int64, {extent(n), 2}, Array<std::int64_t>(std::move(pairs)),
                {pairs_of(c.name), kEndDim});
    write_shown(f, at_root(c.name), c.shown, s.version);
    const std::string path = at_root(c.name);
    f.write_attr(path, kKindAttr, text(kCorrespondenceKind));
    f.write_attr(path, kFromAttr, text(c.from));
    f.write_attr(path, kToAttr, text(c.to));
  }
  write_labels(f, s);
}

// The quantity declarations use the study layout. Each operation owns
// its data. Its public inputs need not have the order of any stored array.
void write_contract_layout(File& f, const Contract& c, Version version) {
  write_layout(f, c.layout, version);
  f.write_attr("/", kContentAttr, text(kModelContent));
  f.make_group(at_root(kOperations));
  for (const auto& entry : c.operations) {
    const Operation& op = entry.second;
    const std::string path = write_binding(f, entry.first, op);
    if (op.repr) f.write_attr(path, "repr", text(*op.repr));
    f.make_group(path + "/data", internal::many_short(op.numbers));
    internal::write_dict_group(f, path + "/data", op.numbers, true, 0, internal::Codec::Exchange);
  }
}

// --- reading -------------------------------------------------------------

enum class AttrKind { Text, Int, Float };
struct AttrRule {
  const char* name;
  AttrKind kind;
  bool marked = false;   // of a marked file alone
};
using Attrs = std::map<std::string, AttrValue>;

enum class Content { Study, Contract };

// The element type a quantity declares, float64 when it declares none; the
// stored type must be exactly that one, even with no values (X4). A float32
// or int64 dataset that does not declare its type is refused as it always
// was, never read as the type it happens to have.
DType declared_dtype(const Attrs& attrs, const std::string& subject) {
  const auto declared = attrs.find(kDtypeAttr);
  if (declared == attrs.end()) return DType::Float64;
  const std::string& given = declared->second.as_text();
  if (given == dtype_name(DType::Float32)) return DType::Float32;
  if (given == dtype_name(DType::Int64)) return DType::Int64;
  throw Error("X2",
              subject + ": " + kDtypeAttr + " is " + quoted(given) +
                  "; it is \"float32\" or \"int64\", and absent for float64 values",
              subject);
}

// The stored width a row or mesh label declares: int32 unless it declares
// int64, the one form of each; the dataset must be exactly that type even
// when it holds no code (X4).
DType label_dtype(const Attrs& attrs, const std::string& subject) {
  const auto declared = attrs.find(kDtypeAttr);
  if (declared == attrs.end()) return DType::Int32;
  const std::string& given = declared->second.as_text();
  need(given == dtype_name(DType::Int64), "X2",
       subject + ": " + kDtypeAttr + " is " + quoted(given) +
           "; it is \"int64\", and absent for int32 codes",
       subject);
  return DType::Int64;
}

// What an object tells people, each part empty without one.
Shown shown_of(const Attrs& attrs) {
  const auto part = [&](const char* key) {
    const auto given = attrs.find(key);
    return given == attrs.end() ? std::string() : given->second.as_text();
  };
  const auto place = attrs.find(kOrderAttr);
  return {part(kLongNameAttr), part(kDescriptionAttr),
          place == attrs.end() ? std::nullopt : std::optional<std::int64_t>(place->second.as_int())};
}

// The frame of a support and its coordinates, both or neither.
void read_placement(Support& s, const Attrs& attrs, const std::string& subject);
// The text of a quantity's attribute, or empty without it. An empty one is
// refused before it could look like an absent part (X2).
std::string declared_text(const Attrs& attrs, const std::string& key, const std::string& subject);
// The component of a quantity and its reference values.
void read_directions(Quantity& q, const Attrs& attrs, const std::string& subject);
// That a dataset is one value without a dimension (X5, X6); `what` names it.
void check_scalar(const DsetInfo& info, const Attrs& attrs, const std::string& subject,
                  const std::string& what);

// Labels that stand joined in one attribute, which holds names alone (X3).
void check_joined_labels(const std::vector<std::string>& labels, const std::string& subject) {
  need(fits_label_list(labels), "X3",
       subject + ": " + kLabelsAttr + " holds at most " + std::to_string(kMaxLabels) +
           " labels of 1 to " + std::to_string(kMaxLabelBytes) + " bytes; " + internal::kLegalName +
           ". Other categories stand in a table",
       subject);
}

// A root member that is not the layout's, with its gamut_kind.
struct Named {
  std::string name;
  std::string kind;
  std::vector<RawAttr> raw;
};

// Whether the root carries the attribute `name`, which is neither read nor
// decided here; a root whose attributes cannot be listed is refused (X2).
bool root_has(const File& f, const char* name) {
  const htri_t present = H5Aexists_by_name(f.get(), "/", name, H5P_DEFAULT);
  need(present >= 0, "X2", std::string("cannot look for the root attribute ") + quoted(name),
       "");
  return present > 0;
}

// The value of the root attribute format, read alone before any other
// attribute so that it selects the reader: text in any encoding gamut/1
// accepts, and empty for anything else; the selected reader decides the
// encoding. A root with the retired draft marker, beside a format or not,
// or without format is neither format's (X1).
std::string declared_format(const File& f) {
  need(!root_has(f, kRetiredMarkerAttr), "X1",
       std::string("the file declares ") + kRetiredMarkerAttr +
           ", the marker of a retired draft, which this library does not read",
       "");
  need(root_has(f, kFormatAttr), "X1",
       std::string("the file has no ") + kFormatAttr + " attribute", "");
  const auto attr = f.attributes("/", kFormatAttr);
  need(attr.size() == 1, "X2", "cannot read the root attribute format", "");
  return attr.front().value.as_text();
}

class Reader {
 public:
  explicit Reader(const std::string& path, const ReadOptions& options = {})
      : Reader(open(path), options) {
    path_ = path;
  }
  explicit Reader(File f, const ReadOptions& options = {})
      : file_(std::make_shared<File>(std::move(f))), f_(*file_), memory_(options.memory),
        wants_as_read_(options.as_read), foreign_(options.foreign), opened_(f_.state()) {}
  // The file at `path`; one HDF5 cannot open is not a gamut/2 file (X1).
  static File open(const std::string& path);
  Study read();
  Contract read_contract();
  // The gamut/2 reader the root selects (identify.hpp); nothing is read
  // below the root.
  ReaderKind identify();

 private:
  // The format (X1), then the root attributes that what the file holds
  // allows; `is_model` is set from gamut_content.
  Attrs root_attributes(bool& is_model);
  // Check links and leave root datasets unclaimed for the selected reader.
  // A model holds gamut_operators (M6). No file holds the members of the
  // earlier model layout (M6 in a model, X2 in a study).
  Content root_members(bool is_model);
  Attrs read_root(Content want);
  Study read_layout(const Attrs& root);
  // The members not named by the layout, each with its gamut_kind, claimed.
  std::vector<Named> named_objects();
  // Fixed, changing and moving supports, in the order given, each by its
  // gamut_kind alone; a changing or moving one selects an instance for each
  // of `rows` rows.
  std::vector<Support> read_supports(const std::vector<Named>& supports, std::size_t rows);
  // The four sources and gamut_operators: all or none (X2). The bindings
  // are read_bindings'.
  std::optional<Attribution> read_attribution(const Attrs& root) const;
  // Each group below gamut_operators, which has no attributes (X2), at most
  // kMaxOperations of them (X11), each a group linked once (X2) with a legal
  // name (X3): `each(name, link_name, path)` with its own name, its link
  // below the root and its path.
  template <class Read>
  void each_operation(Read each);
  // The text attributes of the operation group `link_name`: type, inputs,
  // results, outputs and, when `repr`, repr; any other is unknown (X2).
  std::map<std::string, std::string> operation_attributes(const std::string& link_name,
                                                          const std::string& path,
                                                          bool repr) const;
  // A prediction's bindings: each operation group holds its binding and no
  // group (X2) or other attribute (X2), each list complete (P7).
  Bindings read_bindings();

  std::vector<RawAttr> raw_attributes(const std::string& name, const std::string& subject) const;
  // The attribute `a` of `name`: exactly a little-endian IEEE float64 when
  // `real`, otherwise a little-endian int64, scalar or one axis of length 1
  // (X4 otherwise).
  AttrValue number(const std::string& name, const RawAttr& a, bool real,
                   const std::string& subject) const;
  // The gamut/2 attributes in `rules` of the member `name` (the root for
  // "/"), each of its exact type; the dimension-scale attributes below the
  // root (X2 on it), placed by the object's role; _NCProperties on the root
  // alone (X2), as text (X4); at the root also each keyed note, text or a
  // number by its stored class; anything else is unknown (X2).
  Attrs checked(const std::string& name, const std::vector<RawAttr>& raw,
                const std::vector<AttrRule>& rules, const std::string& subject) const;
  Attrs attributes(const std::string& name, const std::vector<AttrRule>& rules,
                   const std::string& subject) const {
    return checked(name, raw_attributes(name, subject), rules, subject);
  }
  // An integer attribute is either a scalar or a fixed vector of the
  // given length. Check both the file type and the shape before reading.
  Id exact_attr(const std::string& name, const char* attr, hid_t type,
                std::optional<hsize_t> length) const;
  std::int32_t dimension_id(const std::string& name, const std::string& subject) const;
  // The attribute `attr` of the dimension scale `name` exactly as
  // H5DSset_scale writes CLASS and NAME, a scalar NUL-terminated ASCII
  // string of `text` and one NUL (X6). HDF5 takes any prefix of CLASS as a
  // scale's.
  void check_scale_mark(const std::string& name, const char* attr, const std::string& text,
                        const std::string& subject) const;
  // Records the dimension scale `name` and the ID it claims; returns its
  // object identity.
  std::string note_scale(const std::string& name, const Attrs& attrs, const std::string& subject);
  // Records a variable on the scales `keys`, one per axis, and the IDs it
  // claims.
  void note_variable(const std::string& name, const Attrs& attrs, std::vector<std::string> keys,
                     const std::string& subject);
  // Once every object is read: dimension IDs on every scale and variable or
  // on none, distinct, 0 to n - 1, each variable's naming its own scales in
  // order (X6).
  void check_dimension_ids() const;

  void claim(const std::string& name, const std::string& subject);
  // A dataset of values: contiguous in the file, fixed in size, of exactly
  // `type` (an HDF5 standard type), with `rank` axes.
  DsetInfo values(const std::string& name, hid_t type, std::size_t rank,
                  const std::string& subject) const;
  void check_coordinate(const std::string& name, const DsetInfo& info, const Attrs& attrs,
                        const std::string& subject);
  void check_dimension(const std::string& name, hsize_t length, const std::string& subject);
  // A dimension without variable, as check_dimension decides it, of the
  // length `*length`, or of any length when it is null; returns the length.
  hsize_t dimension(const std::string& name, const hsize_t* length, const std::string& subject);
  // A dataset of a changing support's layout: claimed, marked `kind`, with
  // no other attribute but its units when `units` is not null (X9 when
  // absent), of exactly `type`, stored as values() requires, of the extents
  // `want`, each axis attached to the scale `scales` names. Nothing is read.
  DsetInfo layout_part(const std::string& name, const char* kind, hid_t type,
                       const std::vector<std::string>& scales, const std::vector<hsize_t>& want,
                       const std::string& subject, std::string* units = nullptr);
  // The points `name` of a support, on the leading scales `scales` of
  // extents `extents` (its stored sites, or a moving support's instances and
  // sites), `leading` describing them in a message: claimed, marked
  // "points" with its units (X2, X9), float64 of one axis more stored as
  // values() requires; its width is that of the one coordinate dimension of
  // read_supports attached to its last axis (X6), set in `dimensions`; it is
  // [extents..., width] (X5) on exactly those scales in that order (X6), so
  // equal extents never stand in for each other. Its extents never choose
  // the width. Nothing is read.
  DsetInfo points_part(const std::string& name, const std::vector<std::string>& scales,
                       const std::vector<hsize_t>& extents, const char* leading,
                       const std::string& subject, std::string& units, std::size_t& dimensions);
  // The variable `name`, of attributes `attrs`: one scale on each axis,
  // the one `scales` names.
  void check_axes(const std::string& name, const DsetInfo& info, const Attrs& attrs,
                  const std::vector<std::string>& scales, const std::string& subject);
  // Its values: read now, or left in the file when `as_read_`.
  template <class T>
  Array<T> array(const std::string& name, const DsetInfo& info, DType dtype,
                 const std::string& subject);
  template <class T>
  std::vector<T> read_all(const std::string& name, const DsetInfo& info, DType dtype,
                          const std::string& subject);
  // That the values read from another program's file were all written (X5):
  // none is netCDF's fill value, and no chunk is missing.
  template <class T>
  void check_written(const std::string& name, const std::vector<T>& values,
                     const std::string& subject) const;
  // The entries of a category table of such a file, in any form of text.
  std::vector<std::string> foreign_table(const std::string& table, const DsetInfo& info,
                                         hsize_t n, const std::string& entry,
                                         const std::string& subject);
  // Refuses the arrays that may be partly written, all of them at once.
  void check_unsure() const;
  // The values of a quantity in the element type it declares.
  QuantityValues read_values(const std::string& name, const DsetInfo& info, DType dtype,
                             const std::string& subject);

  Metadata read_metadata(const Attrs& root) const;
  Array<std::int64_t> read_rows();
  Support read_support(const std::string& name, const std::vector<RawAttr>& raw);
  // A frame: an HDF5 scalar int32 whose value is not read, stored as a
  // constant is.
  Frame read_frame(const std::string& name, const std::vector<RawAttr>& raw);
  // A position-field support. Its units are those of its fields, read later.
  Support read_position_fields(const std::string& name, const std::vector<RawAttr>& raw);
  // The cells of the fixed or moving support `s`, whose cell IDs the file holds: all
  // six parts claimed (X2), each decided by its marking, type, rank,
  // storage, extents and scales, and their lengths by the core (X11, X14),
  // before any is read. Their content is validation's.
  void read_cells(Support& s, const std::string& subject);
  Support read_changing_support(const std::string& name, const std::vector<RawAttr>& raw,
                                std::size_t rows);
  // A moving support selecting for `rows` rows: its site IDs, instance IDs,
  // positions and selectors, each claimed and decided by its marking, type,
  // rank, storage, extents and scales, then their counts by the core (X5,
  // X11, X13), all before any is read; its cells as a fixed support's.
  Support read_moving_support(const std::string& name, const std::vector<RawAttr>& raw,
                              std::size_t rows);
  Axis read_axis(const std::string& name, const std::string& kind,
                 const std::vector<RawAttr>& raw);
  Quantity read_quantity(const std::string& name, const std::string& kind,
                         const std::vector<RawAttr>& raw, const Study& study);
  // A constant: an HDF5 scalar dataset of its declared type with its units,
  // attached to no dimension scale and outside netCDF's dimension IDs,
  // which it never carries (X6); never with a reason plane (X12).
  Quantity read_constant(const std::string& name, const std::vector<RawAttr>& raw);
  // The reason plane of the quantity `name`, on its dimensions `scales` of
  // extents `want`.
  Array<std::uint8_t> read_reasons(const std::string& name,
                                         const std::vector<std::string>& scales,
                                         const std::vector<hsize_t>& want,
                                         const std::string& subject);
  Correspondence read_correspondence(const std::string& name, const std::vector<RawAttr>& raw);
  // One code per position on the declared scale. The storage width
  // must agree even with zero positions.
  Array<std::int64_t> read_codes(const std::string& name, const Attrs& attrs, DType dtype,
                                        std::size_t count, const std::string& scale,
                                        const std::string& subject);
  RowLabel read_label(const std::string& name, const std::vector<RawAttr>& raw, std::size_t rows);
  // A mesh label of the kind `kind` on a support of `study`, whose supports
  // are read: its support decided by the core (X3, X14) before its dataset,
  // of exactly the stored width it declares (X4), one code per site or cell
  // (X5) on that support's own scale (X6), with no row axis.
  MeshLabel read_mesh_label(const std::string& name, const std::string& kind,
                            const std::vector<RawAttr>& raw, const Study& study);
  // Counts `n` more values of `width` bytes held, refused past the limit of
  // an unmarked file (X11) or the memory given for a marked one (V2).
  void charge(std::uint64_t n, std::uint64_t width, const std::string& subject);

  // The dimension IDs claimed so far, against the objects read.
  struct DimensionIds {
    struct Claim {
      std::string subject;
      std::vector<std::int32_t> ids;
      std::vector<std::string> keys;   // the scale attached to each axis
    };
    std::set<std::string> scales;                     // every dimension scale's identity
    std::map<std::int32_t, std::string> scale_of;     // each ID claimed, its scale's identity
    std::size_t variables = 0;                        // coordinate and data variables
    std::vector<Claim> claims;                        // each variable's IDs
  };

  bool is_marked() const { return version_ != Version::V3_0; }
  // The versions and storage of an object of a marked file (SPEC.md 3.2):
  // its header's version, and no long attribute stored outside it.
  void check_header(const std::string& name, const std::vector<RawAttr>& attrs,
                    const std::string& subject) const;
  // The storage of the values of a marked file: `shape` nonempty extents or
  // none.
  void check_marked_values(const std::string& name, hid_t dcpl, hid_t type, const DsetInfo& info,
                           const std::string& subject) const;
  // The categories of the label or label axis `name`, which has gamut_labels
  // or declares a table. `empty_ok`: a list without entries is allowed.
  std::vector<std::string> read_categories(const std::string& name, const Attrs& attrs,
                                           const std::string& subject, bool empty_ok);

  std::shared_ptr<File> file_;
  File& f_;
  Version version_ = Version::V3_0;   // set from the root before anything else
  std::uint64_t memory_;              // what the values read may take
  bool wants_as_read_;
  bool as_read_ = false;              // for a marked file, when asked
  Foreign* foreign_;                  // set for another program's file
  internal::FileState opened_;        // the file as it was opened
  std::shared_ptr<OpenFile> open_;    // the file, for arrays left in it
  std::map<std::string, Array<std::int64_t>> positions_;   // of index and label axes
  std::string path_;                  // as given, for messages
  bool bindings_ = false;             // a study's gamut_operators group
  std::set<std::string> unclaimed_;   // root members not yet accounted for
  std::uint64_t bytes_ = 0;           // bytes of values read so far
  DimensionIds dimension_ids_;
  // The coordinate dimensions the file holds, by object identity, each
  // with its width; and which widths a support's points use.
  std::map<std::string, std::size_t> coordinate_scales_;
  std::set<std::size_t> widths_used_;
};

File Reader::open(const std::string& path) {
  try {
    return File::open_read(path);
  } catch (const Error& e) {
    // Too many open files says nothing about this one.
    const std::string why = e.what();
    for (const int full : {EMFILE, ENFILE}) {
      if (why.find(std::strerror(full)) != std::string::npos) throw Error("", why);
    }
    throw Error("X1", why);
  }
}

// Bound the note collection before File::attributes materializes any
// strings. HDF5 calls this for each name and must never see an exception.
struct RootListing {
  bool marked = false;
  bool foreign = false;
  std::size_t notes = 0;
  std::size_t bytes = 0;
  std::exception_ptr error;
};

herr_t list_root_attribute(hid_t root, const char* name, const H5A_info_t*, void* data) noexcept {
  auto& list = *static_cast<RootListing*>(data);
  try {
    if (std::strncmp(name, kKeyedNotePrefix, kNotePrefixBytes) != 0) return 0;
    need(++list.notes <= (list.marked ? kMaxMarkedNotes : kMaxKeyedNotes), "X11",
         "too many keyed notes", "keyed_notes");
    const auto key = std::strlen(name) - kNotePrefixBytes;
    need(key <= kMaxNameBytes, "X3", "a note key exceeds the name limit", "keyed_notes");
    const auto path = keyed_note_path(name + kNotePrefixBytes);
    Id attr(H5Aopen(root, name, H5P_DEFAULT));
    Id type(attr.valid() ? H5Aget_type(attr.get()) : H5I_INVALID_HID);
    need(type.valid(), "X2", "cannot read the type of " + path, path);
    std::size_t size = kNoteNumberBytes;
    if (H5Tget_class(type.get()) == H5T_STRING) {
      need(list.foreign || H5Tis_variable_str(type.get()) == 0, "X4", path + " needs fixed-length text", path);
      size = H5Tget_size(type.get());
      // One byte may encode the empty value. Validation counts the actual bytes.
      if (size == 1) size = 0;
    }
    need(list.marked || (size <= kMaxNoteBytes && list.bytes + key + size <= kMaxNoteBytes), "X11",
         "the public notes exceed the byte limit", "keyed_notes");
    list.bytes += key + size;
    return 0;
  } catch (...) {
    list.error = std::current_exception();
    return 1;
  }
}

std::vector<RawAttr> Reader::raw_attributes(const std::string& name,
                                            const std::string& subject) const {
  const std::string path = name == "/" ? name : at_root(name);
  H5O_info2_t info;
  const herr_t status =
      H5Oget_info_by_name3(f_.get(), path.c_str(), &info, H5O_INFO_NUM_ATTRS, H5P_DEFAULT);
  need(status >= 0, "X2", "cannot read the attributes of " + subject, subject);
  const auto limit = kMaxAttributes + (name == "/" ? kMaxKeyedNotes : 0);
  need(is_marked() || info.num_attrs <= limit, "X11",
       subject + " has " + std::to_string(info.num_attrs) +
           " attributes and the limit is " + std::to_string(limit), subject);
  if (name == "/") {
    RootListing list;
    list.marked = is_marked();
    list.foreign = foreign_ != nullptr;
    hsize_t at = 0;
    const herr_t result = H5Aiterate_by_name(f_.get(), "/", H5_INDEX_NAME, H5_ITER_INC, &at,
                                             list_root_attribute, &list, H5P_DEFAULT);
    if (list.error) std::rethrow_exception(list.error);
    need(result == 0, "X2", "cannot list the root attributes", subject);
    need(is_marked() || info.num_attrs <= kMaxAttributes + list.notes, "X11",
         "too many root attributes besides the public notes", subject);
  }
  // A partial list could silently drop optional metadata such as the marking.
  auto attrs = f_.attributes(path);
  need(attrs.size() == info.num_attrs, "X2", "cannot read all attributes of " + subject, subject);
  if (is_marked() && !foreign_) check_header(name, attrs, subject);
  return attrs;
}

AttrValue Reader::number(const std::string& name, const RawAttr& a, bool real,
                         const std::string& subject) const {
  // netCDF-C uses a one-element vector for a scalar attribute. The stored
  // type is exactly the one named; nothing is converted.
  const auto size = a.type.scalar_dataspace ? std::nullopt : std::optional<hsize_t>(1);
  const Id one = exact_attr(name, a.name.c_str(), real ? H5T_IEEE_F64LE : H5T_STD_I64LE, size);
  const std::string form =
      std::string(real ? "a little-endian IEEE float64" : "a little-endian int64") +
      ", scalar or one axis of length 1";
  std::int64_t i = 0;
  double d = 0.0;
  const herr_t read = !one.valid() ? -1
                      : real       ? H5Aread(one.get(), H5T_NATIVE_DOUBLE, &d)
                                   : H5Aread(one.get(), H5T_NATIVE_INT64, &i);
  need(read >= 0, "X4", subject + ": the attribute " + quoted(a.name) + " is not " + form,
       subject);
  return real ? AttrValue::real(d) : AttrValue::integer(i);
}

Attrs Reader::checked(const std::string& name, const std::vector<RawAttr>& raw,
                      const std::vector<AttrRule>& rules, const std::string& subject) const {
  Attrs out;
  for (const RawAttr& a : raw) {
    if (a.name == kNcPropertiesAttr) {
      need(name == "/", "X2",
           subject + " carries " + quoted(a.name) + ", which only the root carries", subject);
      check_text(a, subject, subject, foreign_ != nullptr);
      out[a.name] = a.value;
      continue;
    }
    if (kScaleAttrs.count(a.name) == 1) {
      need(name != "/", "X2",
           subject + " carries " + quoted(a.name) +
               "; dimension-scale attributes belong to dimension scales and variables",
           subject);
      need(!is_marked() || foreign_ || a.name != "REFERENCE_LIST", "X2",
           subject + " carries " + quoted(a.name) + ", which a file of version 3.1 does not",
           subject);
      out[a.name] = a.value;
      continue;
    }
    // Decided by the object's role as it is read, and as a whole at the end.
    if (a.name == kDimIdAttr || a.name == kDimIdsAttr) {
      need(name != "/", "X6",
           subject + " carries " + quoted(a.name) +
               "; dimension IDs belong to dimension scales and variables",
           subject);
      out[a.name] = a.value;
      continue;
    }
    if (foreign_ && a.name == "_FillValue" && name != "/") {
      need(names_no_value(a, f_.dataset_shape(at_root(name)).type), "X2",
           subject + " declares the _FillValue " +
               (a.type.klass == H5T_FLOAT ? shown(a.value.as_float())
                : a.type.klass == H5T_INTEGER && a.type.size > 1 ? internal::format_i64(a.value.as_int())
                                                                 : std::string("of its own")) +
               ", which could stand for missing values; reasons say why a value is missing",
           subject);
      continue;
    }
    // Only the root allows notes. The stored type selects the value kind.
    if (name == "/" && starts_with(a.name, kKeyedNotePrefix)) {
      const std::string path = keyed_note_path(a.name.substr(kNotePrefixBytes));
      if (a.type.klass == H5T_STRING) {
        check_text(a, subject, path, foreign_ != nullptr);
        need(foreign_ || a.raw_bytes.size() == std::max<std::size_t>(1, a.value.as_text().size()), "X4",
             path + " must use exactly the stored text length, or one NUL for empty text", path);
        out[a.name] = a.value;
        continue;
      }
      need(a.type.klass == H5T_INTEGER || a.type.klass == H5T_FLOAT, "X4",
           subject + ": the keyed note " + quoted(a.name) +
               " is not text, a little-endian int64 or a little-endian IEEE float64",
           path);
      out[a.name] = number(name, a, a.type.klass == H5T_FLOAT, path);
      continue;
    }
    // What stands on everything the producer names (SPEC.md 2.1.1 to 2.1.3).
    const bool named = is_marked() && name != "/" && name != kRow && !internal::reserved_name(name);
    if (named && (a.name == kLongNameAttr || a.name == kDescriptionAttr)) {
      check_text(a, subject, subject, foreign_ != nullptr);
      need(!a.value.as_text().empty(), "X3",
           subject + " has an empty " +
               (a.name == kLongNameAttr ? "long name" : "description"),
           subject);
      out[a.name] = a.value;
      continue;
    }
    if (named && a.name == kOrderAttr) {
      const AttrValue at = number(name, a, false, subject);
      need(at.as_int() >= 0, "X7", subject + " has a negative " + kOrderAttr, subject);
      out[a.name] = at;
      continue;
    }
    const AttrRule* rule = nullptr;
    for (const AttrRule& r : rules) {
      if (!is_marked() && r.marked) continue;
      const bool of_words = std::strcmp(r.name, kReferenceValueAttr) == 0;
      if (of_words ? starts_with(a.name, r.name) : a.name == r.name) rule = &r;
    }
    need(rule != nullptr, "X2",
         subject + " has the attribute " + quoted(a.name) + ", which gamut/2 does not define",
         subject);
    if (rule->kind == AttrKind::Text) {
      check_text(a, subject, subject, foreign_ != nullptr);
    } else {
      out[a.name] = number(name, a, rule->kind == AttrKind::Float, subject);
      continue;
    }
    out[a.name] = a.value;
  }
  return out;
}

Id Reader::exact_attr(const std::string& name, const char* attr, hid_t type,
                      std::optional<hsize_t> length) const {
  const std::string path = name == "/" ? name : at_root(name);
  Id a(H5Aopen_by_name(f_.get(), path.c_str(), attr, H5P_DEFAULT, H5P_DEFAULT));
  if (!a.valid()) return Id();
  Id stored(H5Aget_type(a.get()));
  Id space(H5Aget_space(a.get()));
  if (!stored.valid() || H5Tequal(stored.get(), type) <= 0 || !space.valid()) return Id();
  const H5S_class_t form = H5Sget_simple_extent_type(space.get());
  if (length) {
    if (form != H5S_SIMPLE || H5Sget_simple_extent_ndims(space.get()) != 1) return Id();
    hsize_t n = 0, limit = 0;
    if (H5Sget_simple_extent_dims(space.get(), &n, &limit) != 1 || n != *length || limit != n) {
      return Id();
    }
  } else if (form != H5S_SCALAR) {
    return Id();
  }
  return a;
}

std::int32_t Reader::dimension_id(const std::string& name, const std::string& subject) const {
  const Id a = exact_attr(name, kDimIdAttr, H5T_STD_I32LE, std::nullopt);
  std::int32_t id = 0;
  need(a.valid() && H5Aread(a.get(), H5T_NATIVE_INT32, &id) >= 0, "X4",
       quoted(name) + " needs a scalar little-endian int32 for " + kDimIdAttr, subject);
  return id;
}

void Reader::check_scale_mark(const std::string& name, const char* attr, const std::string& text,
                              const std::string& subject) const {
  const auto raw = f_.attributes(at_root(name), attr);
  need(raw.size() == 1 && scale_text(raw.front()) && raw.front().value.as_text() == text, "X6",
       "the dimension scale " + quoted(name) + " needs " + attr + " " + quoted(text) +
           " as HDF5 writes it, a scalar NUL-terminated ASCII string",
       subject);
}

std::string Reader::note_scale(const std::string& name, const Attrs& attrs,
                               const std::string& subject) {
  const std::string key = f_.object_key(at_root(name));
  need(!key.empty(), "X6", "cannot identify the dimension scale " + quoted(name), subject);
  dimension_ids_.scales.insert(key);
  if (attrs.count(kDimIdAttr) == 1) {
    const std::int32_t id = dimension_id(name, subject);
    need(id >= 0, "X6", quoted(name) + " claims the negative dimension ID " + std::to_string(id),
         subject);
    const auto placed = dimension_ids_.scale_of.emplace(id, key);
    need(placed.second || placed.first->second == key, "X6",
         quoted(name) + " claims the dimension ID " + std::to_string(id) +
             ", which another dimension scale claims",
         subject);
  }
  return key;
}

void Reader::note_variable(const std::string& name, const Attrs& attrs,
                           std::vector<std::string> keys, const std::string& subject) {
  ++dimension_ids_.variables;
  if (attrs.count(kDimIdsAttr) == 0) {
    need(attrs.count(kDimIdAttr) == 0, "X6",
         quoted(name) + " carries a dimension ID without an ordered list", subject);
    return;
  }
  const Id a = exact_attr(name, kDimIdsAttr, H5T_STD_I32LE, extent(keys.size()));
  std::vector<std::int32_t> ids(keys.size());
  need(a.valid() && !ids.empty() && H5Aread(a.get(), H5T_NATIVE_INT32, ids.data()) >= 0, "X4",
       quoted(name) + " needs one little-endian int32 per axis in " + kDimIdsAttr, subject);
  // When coordinate variables are defined out of order, netCDF-C can
  // repeat the first dimension ID on data variables as well as scales.
  if (attrs.count(kDimIdAttr) != 0) {
    need(ids.front() == dimension_id(name, subject), "X6",
         quoted(name) + " gives two IDs for its first dimension", subject);
  }
  dimension_ids_.claims.push_back({subject, std::move(ids), std::move(keys)});
}

void Reader::check_dimension_ids() const {
  const DimensionIds& d = dimension_ids_;
  if (d.scale_of.empty() && d.claims.empty()) return;
  need(d.scale_of.size() == d.scales.size(), "X6",
       std::to_string(d.scale_of.size()) + " of the file's " + std::to_string(d.scales.size()) +
           " dimension scales carry " + kDimIdAttr + "; every one does or none",
       "");
  need(d.claims.size() == d.variables, "X6",
       std::to_string(d.claims.size()) + " of the file's " + std::to_string(d.variables) +
           " variables carry " + kDimIdsAttr + "; every one does when the scales carry " +
           kDimIdAttr,
       "");
  // Distinct, nonnegative and as many as the scales: dense exactly when
  // the largest is one less than their number.
  if (!d.scale_of.empty()) {
    const std::int32_t last = d.scale_of.rbegin()->first;
    need(static_cast<std::size_t>(last) < d.scales.size(), "X6",
         "the dimension ID " + std::to_string(last) + " is not below " +
             std::to_string(d.scales.size()) + ", the number of dimension scales",
         "");
  }
  for (const DimensionIds::Claim& c : d.claims) {
    for (std::size_t axis = 0; axis < c.ids.size(); ++axis) {
      const auto at = d.scale_of.find(c.ids[axis]);
      need(at != d.scale_of.end() && at->second == c.keys[axis], "X6",
           c.subject + ": " + kDimIdsAttr + " gives axis " + std::to_string(axis) +
               " the dimension ID " + std::to_string(c.ids[axis]) +
               ", which is not that of the dimension scale attached to it",
           c.subject);
    }
  }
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
  bool unsure = false;
  {
    Id dset(H5Dopen2(f_.get(), path.c_str(), H5P_DEFAULT));
    need(dset.valid(), "X2", "cannot open " + quoted(name), subject);
    Id stored(H5Dget_type(dset.get()));
    const char* want = type == H5T_STD_I64LE    ? "little-endian int64"
                       : type == H5T_STD_I32LE  ? "little-endian int32"
                       : type == H5T_STD_U8LE   ? "uint8"
                       : type == H5T_IEEE_F32LE ? "little-endian IEEE float32"
                                                : "little-endian IEEE float64";
    need(stored.valid() && H5Tequal(stored.get(), type) > 0, "X4",
         quoted(name) + " is not " + want, subject);
    Id dcpl(H5Dget_create_plist(dset.get()));
    need(dcpl.valid(), "X5", "cannot read how " + quoted(name) + " is stored", subject);
    layout = H5Pget_layout(dcpl.get());
    unsure = foreign_ && foreign_->complete.count(name) == 0 && !shows_unwritten(dcpl.get(), type);
    need(foreign_ || netcdf_fill(dcpl.get(), type), "X5",
         quoted(name) + " sets a fill value other than netCDF's default for its type; a value " +
             "dataset sets none or that one",
         subject);
  }
  const DsetInfo info = f_.dataset_info(path);
  need(info.shape.size() == rank, "X5",
       quoted(name) + " has " + std::to_string(info.shape.size()) + " axes and needs " +
           std::to_string(rank),
       subject);
  if (foreign_) {
    // An array without values has none that could be missing.
    if (unsure && std::find(info.shape.begin(), info.shape.end(), hsize_t(0)) == info.shape.end()) {
      foreign_->unsure.push_back(name);
    }
    return info;
  }
  need(info.maxshape == info.shape, "X5", quoted(name) + " is resizable; datasets are fixed",
       subject);
  if (is_marked() && std::find(info.shape.begin(), info.shape.end(), hsize_t(0)) == info.shape.end()) {
    Id dset(H5Dopen2(f_.get(), path.c_str(), H5P_DEFAULT));
    Id dcpl(dset.valid() ? H5Dget_create_plist(dset.get()) : H5I_INVALID_HID);
    need(dcpl.valid(), "X5", "cannot read how " + quoted(name) + " is stored", subject);
    // A null dataspace has no axes either; the caller refuses it.
    if (!info.shape.empty() || info.type.scalar_dataspace) {
      check_marked_values(name, dcpl.get(), type, info, subject);
    }
    return info;
  }
  // The layout itself, not the absence of chunks: compact storage is
  // neither chunked nor contiguous.
  need(layout == H5D_CONTIGUOUS, "X5",
       quoted(name) + " has " + layout_name(layout) + " storage; datasets are contiguous",
       subject);
  need(info.filters.empty(), "X5", quoted(name) + " is filtered; datasets are unfiltered",
       subject);
  return info;
}

void Reader::check_marked_values(const std::string& name, hid_t dcpl, hid_t type,
                                 const DsetInfo& info, const std::string& subject) const {
  const std::string problem = marked_storage_problem(dcpl, type, info);
  need(problem.empty(), "X5", quoted(name) + " " + problem, subject);
}

void Reader::check_header(const std::string& name, const std::vector<RawAttr>& attrs,
                          const std::string& subject) const {
  const std::string problem = marked_header_problem(f_, name == "/" ? name : at_root(name), attrs);
  need(problem.empty(), "X5", (name == "/" ? std::string("the root") : quoted(name)) + " " + problem,
       subject);
}

void Reader::check_coordinate(const std::string& name, const DsetInfo& info, const Attrs& attrs,
                              const std::string& subject) {
  need(info.is_scale, "X6", quoted(name) + " is not a dimension scale", subject);
  const auto label = attrs.find("NAME");
  const std::string given = label == attrs.end() ? std::string() : label->second.as_text();
  need(given == name, "X6",
       "the dimension scale " + quoted(name) + " is labeled " + quoted(given) +
           "; a coordinate variable carries its own name",
       subject);
  check_scale_mark(name, "CLASS", kScaleClass, subject);
  check_scale_mark(name, "NAME", given, subject);
  need(attrs.count("DIMENSION_LIST") == 0, "X6",
       quoted(name) + " is a dimension scale with scales of its own", subject);
  // Both a scale and a variable on that scale alone.
  note_variable(name, attrs, {note_scale(name, attrs, subject)}, subject);
}

void Reader::check_dimension(const std::string& name, hsize_t length,
                             const std::string& subject) {
  dimension(name, &length, subject);
}

hsize_t Reader::dimension(const std::string& name, const hsize_t* length,
                          const std::string& subject) {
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
  check_scale_mark(name, "CLASS", kScaleClass, subject);
  check_scale_mark(name, "NAME", label->second.as_text(), subject);
  need(attrs.count("DIMENSION_LIST") == 0, "X6",
       quoted(name) + " is a dimension scale with scales of its own", subject);
  need(attrs.count(kDimIdsAttr) == 0, "X6",
       "the dimension " + quoted(name) + " is not a variable and carries " + kDimIdsAttr,
       subject);
  const auto conflict = dimension_conflict(f_, path, info, foreign_ != nullptr);
  need(conflict.empty(), "X6", quoted(name) + ": " + conflict, subject);
  note_scale(name, attrs, subject);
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
  check_axes(name, info, attrs, scales, subject);
  return info;
}

DsetInfo Reader::points_part(const std::string& name, const std::vector<std::string>& scales,
                             const std::vector<hsize_t>& extents, const char* leading,
                             const std::string& subject, std::string& units,
                             std::size_t& dimensions) {
  claim(name, subject);
  const Attrs attrs =
      attributes(name, {{kKindAttr, AttrKind::Text}, {kUnitsAttr, AttrKind::Text}}, subject);
  const auto marked = attrs.find(kKindAttr);
  need(marked != attrs.end() && marked->second.as_text() == kPointsKind, "X2",
       quoted(name) + " is not marked as the points of " + subject, subject);
  const auto given = attrs.find(kUnitsAttr);
  need(given != attrs.end(), "X9", subject + ": " + quoted(name) + " has no units", subject);
  units = given->second.as_text();
  // The coordinates are always the last axis: [sites, width] for a fixed or
  // changing support, [instances, sites, width] for a moving one.
  const std::size_t last = scales.size();
  const DsetInfo info = values(name, H5T_IEEE_F64LE, last + 1, subject);
  // The width is declared by the scale on the last axis, identified by
  // object identity; a dataset with no such scale, or another, declares
  // none, whatever its extents.
  const std::string axis = "axis " + std::to_string(last);
  need(!info.is_scale, "X6", subject + ": " + quoted(name) + " is a dimension scale and should not be",
       subject);
  need(info.scale_keys.size() == last + 1 && info.scale_keys[last].size() == 1, "X6",
       subject + ": " + axis + " of " + quoted(name) + " needs exactly one dimension scale, the " +
           "coordinate dimension " + coordinate_dims_text() + " of its width",
       subject);
  const auto width = coordinate_scales_.find(info.scale_keys[last][0]);
  need(width != coordinate_scales_.end(), "X6",
       subject + ": " + axis + " of " + quoted(name) + " is attached to " +
           quoted(info.scales.size() == last + 1 && info.scales[last].size() == 1
                      ? info.scales[last][0]
                      : std::string()) +
           ", which is not a coordinate dimension " + coordinate_dims_text() + " of the file",
       subject);
  dimensions = width->second;
  widths_used_.insert(dimensions);
  std::vector<hsize_t> want = extents;
  want.push_back(extent(dimensions));
  need(info.shape == want, "X5",
       quoted(name) + " is " + extents_text(info.shape) + " and its dimensions are " +
           extents_text(want) + ", " + leading + " x " + std::to_string(dimensions) +
           " coordinates",
       subject);
  std::vector<std::string> attached = scales;
  attached.push_back(kCoordinateDims[dimensions - 1]);
  check_axes(name, info, attrs, attached, subject);
  return info;
}

void Reader::check_axes(const std::string& name, const DsetInfo& info, const Attrs& attrs,
                        const std::vector<std::string>& scales, const std::string& subject) {
  need(!info.is_scale, "X6", subject + " is a dimension scale and should not be", subject);
  for (const char* mark : {"CLASS", "NAME", "REFERENCE_LIST"}) {
    need(attrs.count(mark) == 0, "X2",
         subject + ": " + quoted(name) + " carries " + quoted(mark) +
             ", which only a dimension scale carries",
         subject);
  }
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
  std::vector<std::string> keys;
  for (const auto& axis : info.scale_keys) keys.push_back(axis.front());
  note_variable(name, attrs, std::move(keys), subject);
}

template <class T>
void Reader::check_written(const std::string& name, const std::vector<T>& values,
                           const std::string& subject) const {
  const auto refuse = [&](const std::string& what) {
    throw Error("X5",
                quoted(name) + " " + what +
                    ", which HDF5 gives where nothing was written; the file is incomplete",
                subject);
  };
  if (!values.empty() && f_.has_unwritten_part(at_root(name))) refuse("has a part that is not stored");
  const T fill = std::is_same<T, double>::value         ? static_cast<T>(kNetcdfFillDouble)
                 : std::is_same<T, float>::value        ? static_cast<T>(kNetcdfFillFloat)
                 : std::is_same<T, std::int64_t>::value ? static_cast<T>(kNetcdfFillInt64)
                 : std::is_same<T, std::int32_t>::value ? static_cast<T>(kNetcdfFillInt32)
                                                        : static_cast<T>(kNetcdfFillUByte);
  const auto at = std::find(values.begin(), values.end(), fill);
  if (at != values.end()) {
    refuse("holds netCDF's fill value at position " + std::to_string(at - values.begin()));
  }
}

template <class T>
std::vector<T> Reader::read_all(const std::string& name, const DsetInfo& info, DType dtype,
                                const std::string& subject) {
  // Bounded as a quantity is: an extent of 0 hides no oversized product.
  ExtentProduct size;
  for (const hsize_t e : info.shape) size.multiply(e);
  need(size.fits(version_), "X11",
       quoted(name) + ": its nonzero extents multiply to more than " +
           (is_marked() ? std::string("2^63 - 1")
                     : std::to_string(kMaxValues) + ", the most values of an unmarked file"),
       subject);
  charge(size.values(), sizeof(T), subject);
  const std::size_t n = static_cast<std::size_t>(size.values());
  const std::size_t bytes = n * sizeof(T);
  if (n > 0 && !is_marked()) {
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
  f_.read(at_root(name), dtype, {}, out.data(), bytes, is_marked() ? read_threads(bytes) : 1);
  if (foreign_) check_written(name, out, subject);
  return out;
}

template <class T>
Array<T> Reader::array(const std::string& name, const DsetInfo& info, DType dtype,
                       const std::string& subject) {
  if (!as_read_) return read_all<T>(name, info, dtype, subject);
  ExtentProduct size;
  for (const hsize_t e : info.shape) size.multiply(e);
  need(size.fits(version_), "X11",
       quoted(name) + ": its nonzero extents multiply to more than 2^63 - 1", subject);
  return Array<T>(
      std::make_shared<StoredArray<T>>(open_, at_root(name), dtype, info.shape, info.chunk));
}

QuantityValues Reader::read_values(const std::string& name, const DsetInfo& info, DType dtype,
                                   const std::string& subject) {
  switch (dtype) {
    case DType::Float32: return array<float>(name, info, dtype, subject);
    case DType::Int64: return array<std::int64_t>(name, info, dtype, subject);
    default: return array<double>(name, info, DType::Float64, subject);
  }
}

void Reader::charge(std::uint64_t n, std::uint64_t width, const std::string& subject) {
  if (!is_marked()) {
    need(n <= (kMaxTotalBytes - bytes_) / width, "X11",
         "the file holds more than " + std::to_string(kMaxTotalBytes) +
             " bytes of values, more than an unmarked gamut/2 file does",
         subject);
  } else {
    need(bytes_ <= memory_ && n <= (memory_ - bytes_) / width, "V2",
         "reading the whole file into memory takes more than the budget of " +
             bytes_text(memory_) + "; open it to be checked as it is read, or raise the budget",
         subject);
  }
  bytes_ += n * width;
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
  m.title = text_of("title");
  m.license = text_of("license");
  m.references = text_of("references");
  m.source = text_of("source");
  m.version_id = text_of(kVersionIdAttr);
  m.computed_from = text_of(kComputedFromAttr);
  m.created = text_of(kCreatedAttr);
  m.writer = text_of(kWriterAttr);
  const auto list_of = [&](const char* key) -> std::vector<std::string> {
    const auto list = text_of(key);
    if (!list) return {};
    // An empty list is not a list of one empty id.
    need(!list->empty(), "X10", std::string(key) + " is empty", key);
    return split_names(*list);
  };
  m.ancestors = list_of(kAncestorsAttr);
  for (const std::string& n : list_of(kAncestorRowsAttr)) {
    const auto count = whole_number(n);
    need(count.has_value(), "X10",
         std::string(kAncestorRowsAttr) + ": " + quoted(n) + " is no count of rows", kAncestorRowsAttr);
    m.ancestor_rows.push_back(*count);
  }
  m.added = list_of(kAddedAttr);
  m.trained_on = list_of(kTrainedOnAttr);
  m.derived_from = list_of(kDerivedFromAttr);
  // Each as checked() kept it: text, an int64 or a float64 with its bits.
  for (auto at = root.lower_bound(kKeyedNotePrefix);
       at != root.end() && starts_with(at->first, kKeyedNotePrefix); ++at) {
    const AttrValue& v = at->second;
    m.keyed_notes.emplace(at->first.substr(kNotePrefixBytes),
                          v.kind() == AttrValue::Kind::Str     ? NoteValue(v.as_text())
                          : v.kind() == AttrValue::Kind::Float ? NoteValue(v.as_float())
                                                               : NoteValue(v.as_int()));
  }
  return m;
}

Array<std::int64_t> Reader::read_rows() {
  const std::string subject = kRow;
  claim(kRow, subject);
  const Attrs attrs = attributes(kRow, {}, subject);
  const DsetInfo info = values(kRow, H5T_STD_I64LE, 1, subject);
  check_coordinate(kRow, info, attrs, subject);
  need(is_marked() || info.shape[0] <= kMaxRows, "X11",
       "the file has " + std::to_string(info.shape[0]) + " rows; gamut/2 reads at most " +
           std::to_string(kMaxRows),
       subject);
  return array<std::int64_t>(kRow, info, DType::Int64, subject);
}

void read_placement(Support& s, const Attrs& attrs, const std::string& subject) {
  const auto frame = attrs.find(kFrameAttr), directions = attrs.find(kCoordinatesAttr);
  need((frame == attrs.end()) == (directions == attrs.end()), "X2",
       subject + " has one of " + kFrameAttr + " and " + kCoordinatesAttr + "; it has both or neither", subject);
  if (frame == attrs.end()) return;
  s.frame = frame->second.as_text();
  s.directions = split_names(directions->second.as_text());
  // Refused before an empty text looks like an absent one.
  need(!s.frame.empty() && !s.directions.empty(), "X2",
       subject + ": " + (s.frame.empty() ? kFrameAttr : kCoordinatesAttr) + " is empty", subject);
}

Frame Reader::read_frame(const std::string& name, const std::vector<RawAttr>& raw) {
  const std::string subject = frame_path(name);
  const Attrs attrs = checked(
      name, raw,
      {{kKindAttr, AttrKind::Text}, {kFrameParentAttr, AttrKind::Text}, {kOriginAttr, AttrKind::Text},
       {kAxisAttrs[0], AttrKind::Text}, {kAxisAttrs[1], AttrKind::Text},
       {kAxisAttrs[2], AttrKind::Text}, {kCylindricalAxisAttr, AttrKind::Text}},
      subject);
  // Its number is never read, so nothing about it can be unwritten.
  const std::size_t unsure = foreign_ != nullptr ? foreign_->unsure.size() : 0;
  const DsetInfo info = values(name, H5T_STD_I32LE, 0, subject);
  if (foreign_ != nullptr) foreign_->unsure.resize(unsure);
  check_scalar(info, attrs, subject, "a frame");
  Frame f;
  f.name = name;
  const auto part = [&](const char* key) {
    const auto at = attrs.find(key);
    if (at == attrs.end()) return std::string();
    need(!at->second.as_text().empty(), "X2",
         subject + ": " + key + " is empty; a frame that does not state it has none", subject);
    return at->second.as_text();
  };
  f.parent = part(kFrameParentAttr);
  f.origin = part(kOriginAttr);
  for (std::size_t k = 0; k < f.axes.size(); ++k) f.axes[k] = part(kAxisAttrs[k]);
  f.cylindrical_axis = part(kCylindricalAxisAttr);
  f.shown = shown_of(attrs);
  return f;
}

void check_scalar(const DsetInfo& info, const Attrs& attrs, const std::string& subject,
                  const std::string& what) {
  // A null dataspace also has no axes, and holds no value.
  need(info.type.scalar_dataspace, "X5",
       subject + " is not an HDF5 scalar dataset; " + what + " is one value", subject);
  // No dimension: neither a scale nor attached to one, and so no netCDF
  // variable with dimension IDs. It is not counted among the variables
  // that carry them.
  need(!info.is_scale, "X6", subject + " is a dimension scale; " + what + " has no dimension", subject);
  for (const char* machinery : {"CLASS", "NAME", "REFERENCE_LIST", "DIMENSION_LIST", kDimIdAttr,
                                kDimIdsAttr}) {
    need(attrs.count(machinery) == 0, "X6",
         subject + " carries " + quoted(machinery) + "; " + what + " has no dimension", subject);
  }
}

Support Reader::read_support(const std::string& name, const std::vector<RawAttr>& raw) {
  const std::string subject = support_path(name);
  const Attrs attrs = checked(name, raw,
                              {{kKindAttr, AttrKind::Text}, {kFrameAttr, AttrKind::Text, true},
                               {kCoordinatesAttr, AttrKind::Text, true}},
                              subject);
  Support s;
  s.name = name;
  s.shown = shown_of(attrs);
  read_placement(s, attrs, subject);

  const DsetInfo info = values(name, H5T_STD_I64LE, 1, subject);
  check_coordinate(name, info, attrs, subject);
  const hsize_t sites = info.shape[0];
  need(is_marked() || sites <= kMaxSites, "X11",
       subject + " has " + std::to_string(sites) + " sites; gamut/2 reads at most " +
           std::to_string(kMaxSites),
       subject);
  s.site_ids = array<std::int64_t>(name, info, DType::Int64, subject);

  const std::string points = points_of(name);
  const DsetInfo point_info =
      points_part(points, {name}, {sites}, "sites", subject, s.units, s.dimensions);
  s.points = array<double>(points, point_info, DType::Float64, subject);
  // The cell IDs mark a collection; any other part without them stays
  // unclaimed and is refused as unknown (X2).
  if (unclaimed_.count(cells_of(name)) == 1) read_cells(s, subject);
  return s;
}

Support Reader::read_position_fields(const std::string& name, const std::vector<RawAttr>& raw) {
  const std::string subject = support_path(name);
  need(is_marked(), "X2",
       subject + " takes its positions from fields, which an unmarked gamut/2 file does not", subject);
  const Attrs attrs = checked(name, raw,
                              {{kKindAttr, AttrKind::Text}, {kPositionVectorAttr, AttrKind::Text},
                               {kCoordinatesAttr, AttrKind::Text}, {kFrameAttr, AttrKind::Text}},
                              subject);
  Support s;
  s.name = name;
  s.kind = SupportKind::PositionFields;
  s.shown = shown_of(attrs);
  const auto vector = attrs.find(kPositionVectorAttr), directions = attrs.find(kCoordinatesAttr);
  need(vector != attrs.end() && directions != attrs.end(), "X2",
       subject + " needs both " + kPositionVectorAttr + " and " + kCoordinatesAttr, subject);
  s.position_vector = vector->second.as_text();
  if (attrs.count(kFrameAttr) == 1) {
    read_placement(s, attrs, subject);
    s.dimensions = s.directions.size();
    check_dimensions(s.dimensions, subject);
  } else {
    // Without a frame they are the first coordinates, which need no names.
    s.dimensions = 1;
    while (s.dimensions < kMaxDimensions && directions_of(s.dimensions) != directions->second.as_text()) {
      ++s.dimensions;
    }
    need(directions_of(s.dimensions) == directions->second.as_text(), "X2",
         subject + ": " + kCoordinatesAttr + " is " + quoted(directions->second.as_text()) +
             "; without a frame it is \"x\", \"x/y\" or \"x/y/z\"",
         subject);
  }
  const DsetInfo info = values(name, H5T_STD_I64LE, 1, subject);
  check_coordinate(name, info, attrs, subject);
  s.site_ids = array<std::int64_t>(name, info, DType::Int64, subject);
  const std::string points = reference_of(name);
  if (unclaimed_.count(points) == 1) {
    std::size_t width = 0;
    const DsetInfo point_info =
        points_part(points, {name}, {info.shape[0]}, "sites", subject, s.units, width);
    need(width == s.dimensions, "X5",
         subject + " has the directions " + directions->second.as_text() +
             " and a reference shape with " + std::to_string(width) + " coordinates per site",
         subject);
    s.points = array<double>(points, point_info, DType::Float64, subject);
    s.reference = true;
  }
  if (unclaimed_.count(cells_of(name)) == 1) read_cells(s, subject);
  return s;
}

void Reader::read_cells(Support& s, const std::string& subject) {
  const std::string cells = cells_of(s.name);
  const std::string boundary = cell_boundary_of(s.name);
  const std::string entry = cell_entry_of(s.name);
  const std::string types = cell_types_of(s.name);
  const std::string offsets = cell_offsets_of(s.name);
  const std::string nodes = cell_nodes_of(s.name);
  // The whole collection or none: a missing part is refused here (X2).
  claim(cells, subject);
  claim(boundary, subject);
  claim(entry, subject);
  const Attrs attrs = attributes(cells, {{kKindAttr, AttrKind::Text}}, subject);
  const auto marked = attrs.find(kKindAttr);
  need(marked != attrs.end() && marked->second.as_text() == kCellsKind, "X2",
       quoted(cells) + " is not marked " + quoted(kCellsKind) + " of " + subject, subject);
  const DsetInfo info = values(cells, H5T_STD_I64LE, 1, subject);
  check_coordinate(cells, info, attrs, subject);
  const hsize_t n_cells = info.shape[0];
  const hsize_t n_boundary = dimension(boundary, nullptr, subject);
  const hsize_t n_entry = dimension(entry, nullptr, subject);
  const DsetInfo types_info =
      layout_part(types, kCellTypesKind, H5T_STD_U8LE, {cells}, {n_cells}, subject);
  const DsetInfo offsets_info =
      layout_part(offsets, kCellOffsetsKind, H5T_STD_I64LE, {boundary}, {n_boundary}, subject);
  const DsetInfo nodes_info =
      layout_part(nodes, kCellNodesKind, H5T_STD_I64LE, {entry}, {n_entry}, subject);
  // Bounded before any length is held as a size, then related by the core.
  need(is_marked() || (n_cells <= kMaxSites && n_boundary <= kMaxSites + 1 && n_entry <= kMaxValues),
       "X11",
       subject + " has " + std::to_string(n_cells) + " cells, " + std::to_string(n_boundary) +
           " cell offsets and " + std::to_string(n_entry) +
           " cell site references; gamut/2 reads at most " + std::to_string(kMaxSites) +
           " cells and " + std::to_string(kMaxValues) + " references",
       subject);
  Cells c;
  hsize_t samples = 0;
  if (s.changing()) {
    const std::string geometry = cell_geometry_of(s.name);
    const std::string starts = cell_starts_of(s.name);
    const std::string dim = cell_samples_of(s.name);
    claim(dim, subject);
    samples = dimension(dim, nullptr, subject);
    const DsetInfo g = layout_part(geometry, kCellGeometryKind, H5T_STD_I64LE,
                                  {boundary_of(s.name)}, {extent(s.geometry.size())}, subject);
    const DsetInfo r = layout_part(starts, kCellStartsKind, H5T_STD_I64LE, {kRowBoundaryDim},
                                  {extent(s.row_offsets.size())}, subject);
    check_changing_cell_counts(s, {n_cells, n_cells, n_boundary, n_entry, g.shape[0]}, subject);
    c.instance_offsets = array<std::int64_t>(geometry, g, DType::Int64, subject);
    c.row_offsets = array<std::int64_t>(starts, r, DType::Int64, subject);
  } else {
    check_cell_counts(static_cast<std::size_t>(n_cells), static_cast<std::size_t>(n_cells),
                      static_cast<std::size_t>(n_boundary), static_cast<std::size_t>(n_entry),
                      subject);
  }
  c.ids = array<std::int64_t>(cells, info, DType::Int64, subject);
  c.types = array<std::uint8_t>(types, types_info, DType::UInt8, subject);
  c.offsets = array<std::int64_t>(offsets, offsets_info, DType::Int64, subject);
  c.node_ids = array<std::int64_t>(nodes, nodes_info, DType::Int64, subject);
  s.cells = std::move(c);
  if (s.changing() && as_read_) s.declared_cell_samples = samples;
  if (s.changing() && !as_read_) {
    check_cells(s, *s.cells, subject);
    check_support_rows(s, s.selectors.size());
    need(samples == static_cast<hsize_t>(s.cells->row_offsets.back()), "X5",
         subject + " selects a different number of cells than its cell sample dimension", subject);
  }
}

Support Reader::read_changing_support(const std::string& name, const std::vector<RawAttr>& raw,
                                      std::size_t rows) {
  const std::string subject = support_path(name);
  const Attrs attrs =
      checked(name, raw,
              {{kKindAttr, AttrKind::Text}, {kGroupAttr, AttrKind::Text},
               {kFrameAttr, AttrKind::Text, true}, {kCoordinatesAttr, AttrKind::Text, true}},
              subject);
  // Every part is claimed and decided by its attributes, type, rank,
  // storage, extents and scales, and the lengths by the core, before any
  // vector is read. Each dataset's length is its dimension's (X5); how the
  // lengths relate is the core's (X11, X13).
  const DsetInfo info = values(name, H5T_STD_I64LE, 1, subject);
  check_coordinate(name, info, attrs, subject);
  const hsize_t instances = info.shape[0];
  need(is_marked() || instances <= kMaxSites, "X11",
       subject + " has " + std::to_string(instances) + " instances; gamut/2 reads at most " +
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
  s.shown = shown_of(attrs);
  read_placement(s, attrs, subject);
  const auto group = attrs.find(kGroupAttr);
  if (group != attrs.end()) s.group = group->second.as_text();
  s.kind = SupportKind::Changing;
  const std::string points = points_of(name);
  const DsetInfo point_info =
      points_part(points, {sites}, {n_sites}, "sites", subject, s.units, s.dimensions);
  const std::string geometry = geometry_of(name);
  const DsetInfo geometry_info =
      layout_part(geometry, kGeometryKind, H5T_STD_I64LE, {boundary}, {n_geometry}, subject);
  const std::string selector = selector_of(name);
  const DsetInfo selector_info =
      layout_part(selector, kSelectorKind, H5T_STD_I64LE, {kRow}, {n_rows}, subject);
  const std::string offsets = offsets_of(name);
  const DsetInfo offsets_info = layout_part(offsets, kOffsetsKind, H5T_STD_I64LE,
                                            {kRowBoundaryDim}, {n_rows + 1}, subject);
  // An unmarked file has no such part, and then it is refused as unknown.
  const bool reasons = is_marked() && unclaimed_.count(reasons_of(name)) == 1;
  check_catalog_counts({instances, n_geometry, n_sites, n_rows, s.dimensions, reasons}, subject);
  if (reasons) s.reasons = read_reasons(name, {name}, {instances}, subject);

  s.instance_ids = array<std::int64_t>(name, info, DType::Int64, subject);
  s.site_ids = array<std::int64_t>(ids, ids_info, DType::Int64, subject);
  s.points = array<double>(points, point_info, DType::Float64, subject);
  s.geometry = array<std::int64_t>(geometry, geometry_info, DType::Int64, subject);
  s.selectors = array<std::int64_t>(selector, selector_info, DType::Int64, subject);
  s.row_offsets = array<std::int64_t>(offsets, offsets_info, DType::Int64, subject);
  if (as_read_) {
    s.declared_samples = n_samples;
  } else {
    // The catalog before the selectors index it; every row offset against
    // the one the selectors derive.
    check_support(s);
    check_support_rows(s, rows);
    const auto selected = static_cast<std::uint64_t>(s.row_offsets.back());
    need(n_samples == selected, "X5",
         "the dimension " + quoted(samples) + " is of length " + std::to_string(n_samples) +
             " and the rows of " + subject + " select " + std::to_string(selected) + " sites",
         subject);
  }
  if (unclaimed_.count(cells_of(name)) == 1) read_cells(s, subject);
  return s;
}

Support Reader::read_moving_support(const std::string& name, const std::vector<RawAttr>& raw,
                                    std::size_t rows) {
  const std::string subject = support_path(name);
  const Attrs attrs =
      checked(name, raw,
              {{kKindAttr, AttrKind::Text}, {kGroupAttr, AttrKind::Text},
               {kFrameAttr, AttrKind::Text, true}, {kCoordinatesAttr, AttrKind::Text, true}},
              subject);
  Support s;
  s.name = name;
  s.shown = shown_of(attrs);
  read_placement(s, attrs, subject);
  s.kind = SupportKind::Moving;
  // As stored, an empty one included: its spelling is check_support's (X3),
  // what it names check_links' once the row labels are read (X3, X13).
  const auto group = attrs.find(kGroupAttr);
  if (group != attrs.end()) s.group = group->second.as_text();
  // The stable sites, the scale of its quantities, cells and labels.
  const DsetInfo info = values(name, H5T_STD_I64LE, 1, subject);
  check_coordinate(name, info, attrs, subject);
  const hsize_t sites = info.shape[0];
  // The catalog's own scale, decided by its marking: a row ID, a code and a
  // catalog position are never read from it.
  const std::string instances = instances_of(name);
  claim(instances, subject);
  const Attrs instance_attrs = attributes(instances, {{kKindAttr, AttrKind::Text}}, subject);
  const auto marked = instance_attrs.find(kKindAttr);
  need(marked != instance_attrs.end() && marked->second.as_text() == kInstancesKind, "X2",
       quoted(instances) + " is not marked " + quoted(kInstancesKind) + " of " + subject,
       subject);
  const DsetInfo instance_info = values(instances, H5T_STD_I64LE, 1, subject);
  check_coordinate(instances, instance_info, instance_attrs, subject);
  const hsize_t n_instances = instance_info.shape[0];
  // [instances, sites, width] on exactly those scales: equal counts of
  // instances and sites never stand in for each other (X6).
  const std::string points = points_of(name);
  const DsetInfo point_info = points_part(points, {instances, name}, {n_instances, sites},
                                          "instances x sites", subject, s.units, s.dimensions);
  const std::string selector = selector_of(name);
  const DsetInfo selector_info = layout_part(selector, kSelectorKind, H5T_STD_I64LE, {kRow},
                                             {extent(rows)}, subject);
  // Every count the core bounds, from the extents alone, before anything
  // is sized: past the limits the positions' product is refused (X11)
  // before their number is compared.
  ExtentProduct positions;
  for (const hsize_t e : point_info.shape) positions.multiply(e);
  check_moving_counts({n_instances, sites, extent(rows), positions.values(), s.dimensions},
                      subject);

  // Each read is charged against the total before it is allocated.
  s.site_ids = array<std::int64_t>(name, info, DType::Int64, subject);
  s.instance_ids = array<std::int64_t>(instances, instance_info, DType::Int64, subject);
  s.points = array<double>(points, point_info, DType::Float64, subject);
  s.selectors = array<std::int64_t>(selector, selector_info, DType::Int64, subject);
  // Cells name stable site IDs, as on a fixed support.
  if (unclaimed_.count(cells_of(name)) == 1) read_cells(s, subject);
  if (!as_read_) {
    check_support(s);
    check_support_rows(s, rows);
  }
  return s;
}

Axis Reader::read_axis(const std::string& name, const std::string& kind,
                       const std::vector<RawAttr>& raw) {
  const std::string subject = axis_path(name);
  Axis a;
  a.name = name;
  if (kind == kCoordinatesKind) {
    const Attrs attrs =
        checked(name, raw, {{kKindAttr, AttrKind::Text}, {kUnitsAttr, AttrKind::Text}}, subject);
    const auto units = attrs.find(kUnitsAttr);
    need(units != attrs.end(), "X9", subject + " has no units", subject);
    a.units = units->second.as_text();
    a.shown = shown_of(attrs);
    const DsetInfo info = values(name, H5T_IEEE_F64LE, 1, subject);
    check_coordinate(name, info, attrs, subject);
    need(is_marked() || info.shape[0] <= kMaxAxisLength, "X11",
         subject + " has " + std::to_string(info.shape[0]) +
             " coordinates; gamut/2 reads at most " + std::to_string(kMaxAxisLength),
         subject);
    a.coordinates = array<double>(name, info, DType::Float64, subject);
    return a;
  }
  const Attrs attrs =
      checked(name, raw,
              {{kKindAttr, AttrKind::Text}, {kLabelsAttr, AttrKind::Text},
               {kTableAttr, AttrKind::Text, true}},
              subject);
  a.shown = shown_of(attrs);
  const DsetInfo info = values(name, H5T_STD_I64LE, 1, subject);
  check_coordinate(name, info, attrs, subject);
  const hsize_t n = info.shape[0];
  if (kind == kIndexKind) {
    need(attrs.count(kLabelsAttr) + attrs.count(kTableAttr) == 0, "X2",
         subject + " is an index axis and has no labels", subject);
    need(is_marked() || n <= kMaxAxisLength, "X11", subject + " has too many positions", subject);
    a.kind = AxisKind::Index;
    a.length = static_cast<std::size_t>(n);
  } else {
    a.kind = AxisKind::Labels;
    need(attrs.count(kLabelsAttr) + attrs.count(kTableAttr) > 0, "X2",
         subject + " is missing its labels", subject);
    need(is_marked() || n <= kMaxLabels, "X11", subject + " has too many labels", subject);
    a.labels = read_categories(name, attrs, subject, true);
    need(a.labels.size() == n, "X5", subject + " needs one label per position", subject);
  }
  const Array<std::int64_t> at = array<std::int64_t>(name, info, DType::Int64, subject);
  if (as_read_) {
    positions_.emplace(name, at);
  } else {
    check_positions(a, at);
  }
  return a;
}

Quantity Reader::read_quantity(const std::string& name, const std::string& kind,
                               const std::vector<RawAttr>& raw, const Study& study) {
  if (kind == kConstantKind) return read_constant(name, raw);
  const std::string subject = quantity_path(name);
  Quantity q;
  q.name = name;
  Attrs attrs;
  if (kind == kNodeKind || kind == kCellKind) {
    q.association = kind == kCellKind ? Association::Cell : Association::Node;
    attrs = checked(name, raw,
                    {{kKindAttr, AttrKind::Text}, {kUnitsAttr, AttrKind::Text},
                     {kSupportAttr, AttrKind::Text}, {kAxesAttr, AttrKind::Text},
                     {kDtypeAttr, AttrKind::Text}, {kRoleAttr, AttrKind::Text},
                     {kLowerAttr, AttrKind::Float}, {kUpperAttr, AttrKind::Float},
                     {kRunGroupAttr, AttrKind::Text}, {kOfAttr, AttrKind::Text},
                     {kStatisticAttr, AttrKind::Text}, {kMethodAttr, AttrKind::Text},
                     {kQAttr, AttrKind::Float}, {kWithRespectToAttr, AttrKind::Text},
                     {kVectorAttr, AttrKind::Text}, {kComponentAttr, AttrKind::Text},
                     {kRoundBitsAttr, AttrKind::Int}, {kFrameAttr, AttrKind::Text, true},
                     {kReferenceValueAttr, AttrKind::Text, true}},
                    subject);
    const auto support = attrs.find(kSupportAttr);
    need(support != attrs.end(), "X2",
         subject + " is a " + kind + " quantity and names no support", subject);
    q.support = support->second.as_text();
  } else {
    attrs = checked(name, raw,
                    {{kKindAttr, AttrKind::Text}, {kUnitsAttr, AttrKind::Text},
                     {kAxesAttr, AttrKind::Text}, {kDtypeAttr, AttrKind::Text},
                     {kRoleAttr, AttrKind::Text}, {kLowerAttr, AttrKind::Float},
                     {kUpperAttr, AttrKind::Float}, {kRunGroupAttr, AttrKind::Text},
                     {kOfAttr, AttrKind::Text}, {kStatisticAttr, AttrKind::Text},
                     {kMethodAttr, AttrKind::Text}, {kQAttr, AttrKind::Float},
                     {kWithRespectToAttr, AttrKind::Text}, {kRoundBitsAttr, AttrKind::Int},
                     {kVectorAttr, AttrKind::Text, true}, {kComponentAttr, AttrKind::Text, true},
                     {kFrameAttr, AttrKind::Text, true}, {kReferenceValueAttr, AttrKind::Text, true}},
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
             " fixed axes; gamut/2 reads at most " + std::to_string(kMaxQuantityAxes),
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
  const DType dtype = declared_dtype(attrs, subject);
  const DsetInfo info = values(name, stored_type(dtype), want.size(), subject);
  if (info.shape != want) {
    std::string axes_text, extents_text;
    for (std::size_t k = 0; k < want.size(); ++k) {
      axes_text += (k == 0 ? "" : " x ") + scales[k];
      extents_text += (k == 0 ? "" : " x ") + std::to_string(want[k]);
    }
    throw Error("X5", subject + " is not " + axes_text + " (" + extents_text + ")", subject);
  }
  check_axes(name, info, attrs, scales, subject);
  const auto units = attrs.find(kUnitsAttr);
  need(units != attrs.end(), "X9", subject + " has no units", subject);
  q.units = units->second.as_text();
  q.shown = shown_of(attrs);
  q.values = read_values(name, info, dtype, subject);
  // A plane is the quantity's only when it is the one its name gives; any
  // other stays unclaimed and is refused as unknown.
  if (unclaimed_.count(reasons_of(name)) == 1) {
    q.reasons = read_reasons(name, scales, want, subject);
  }
  // The run group as stored, an empty one included: where it may stand is
  // decided with the declaration, what it names by validation (X2, X3).
  const auto run_group = attrs.find(kRunGroupAttr);
  if (run_group != attrs.end()) q.run_group = run_group->second.as_text();
  const auto round_bits = attrs.find(kRoundBitsAttr);
  if (round_bits != attrs.end()) q.round_bits = round_bits->second.as_int();
  // The declaration as stored, decided by the core's one check once the
  // reasons are known: an empty gamut_role is refused, never read as absent.
  const auto role = attrs.find(kRoleAttr);
  const auto real = [&](const char* key) -> std::optional<double> {
    const auto at = attrs.find(key);
    if (at == attrs.end()) return std::nullopt;
    return at->second.as_float();
  };
  q.result = is_marked() && role != attrs.end() && role->second.as_text() == kResultRole;
  declare_input(q,
                role == attrs.end() || q.result ? std::nullopt
                                    : std::optional<std::string>(role->second.as_text()),
                real(kLowerAttr), real(kUpperAttr));
  // Resolve relations and vector groups once all quantities are available.
  const auto declaration_text = [&](const char* key) { return declared_text(attrs, key, subject); };
  q.relation.of = declaration_text(kOfAttr);
  q.relation.statistic = declaration_text(kStatisticAttr);
  q.relation.method = declaration_text(kMethodAttr);
  q.relation.with_respect_to = declaration_text(kWithRespectToAttr);
  q.relation.q = real(kQAttr);
  read_directions(q, attrs, subject);
  return q;
}

std::string declared_text(const Attrs& attrs, const std::string& key, const std::string& subject) {
  const auto at = attrs.find(key);
  if (at == attrs.end()) return std::string();
  const std::string& given = at->second.as_text();
  need(!given.empty(), "X2",
       subject + ": " + key + " is empty; a quantity that does not declare it has none", subject);
  return given;
}

void read_directions(Quantity& q, const Attrs& attrs, const std::string& subject) {
  q.component = {declared_text(attrs, kVectorAttr, subject), declared_text(attrs, kComponentAttr, subject),
                 declared_text(attrs, kFrameAttr, subject)};
  for (auto at = attrs.lower_bound(kReferenceValueAttr);
       at != attrs.end() && starts_with(at->first, kReferenceValueAttr); ++at) {
    q.reference_values.emplace_back(at->first.substr(sizeof kReferenceValueAttr - 1),
                                    declared_text(attrs, at->first, subject));
  }
}

Quantity Reader::read_constant(const std::string& name, const std::vector<RawAttr>& raw) {
  const std::string subject = quantity_path(name);
  const Attrs attrs = checked(
      name, raw,
      {{kKindAttr, AttrKind::Text}, {kUnitsAttr, AttrKind::Text}, {kDtypeAttr, AttrKind::Text},
       {kVectorAttr, AttrKind::Text, true}, {kComponentAttr, AttrKind::Text, true},
       {kFrameAttr, AttrKind::Text, true}, {kReferenceValueAttr, AttrKind::Text, true}},
      subject);
  Quantity q;
  q.name = name;
  q.association = Association::Constant;
  const DType dtype = declared_dtype(attrs, subject);
  const DsetInfo info = values(name, stored_type(dtype), 0, subject);
  check_scalar(info, attrs, subject, "a constant");
  const auto units = attrs.find(kUnitsAttr);
  need(units != attrs.end(), "X9", subject + " has no units", subject);
  q.units = units->second.as_text();
  q.shown = shown_of(attrs);
  need(unclaimed_.count(reasons_of(name)) == 0, "X12",
       subject + " is a constant and has a reason plane; a constant misses no value", subject);
  q.values = read_values(name, info, dtype, subject);
  read_directions(q, attrs, subject);
  return q;
}

Array<std::uint8_t> Reader::read_reasons(const std::string& name,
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
  check_axes(plane, info, attrs, scales, subject);
  // In memory an empty vector means there was no plane. Reject an
  // explicitly empty plane before that distinction disappears.
  auto reasons = array<std::uint8_t>(plane, info, DType::UInt8, subject);
  need(!reasons.empty(), "X12", subject + " has an empty reason plane", subject);
  return reasons;
}

// One side of the pairs of a correspondence, which are stored together.
class PairSide : public Source<std::int64_t> {
 public:
  PairSide(Array<std::int64_t> pairs, std::size_t side) : pairs_(std::move(pairs)), side_(side) {}
  std::size_t size() const override { return pairs_.size() / 2; }
  void read(std::size_t first, std::size_t n, std::int64_t* out) const override {
    std::vector<std::int64_t> both(2 * n);
    pairs_.read(2 * first, 2 * n, both.data());
    for (std::size_t k = 0; k < n; ++k) out[k] = both[2 * k + side_];
  }

 private:
  Array<std::int64_t> pairs_;
  std::size_t side_;
};

Correspondence Reader::read_correspondence(const std::string& name,
                                           const std::vector<RawAttr>& raw) {
  const std::string subject = correspondence_path(name);
  const Attrs attrs = checked(name, raw,
                              {{kKindAttr, AttrKind::Text}, {kFromAttr, AttrKind::Text},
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
  c.shown = shown_of(attrs);

  const DsetInfo info = values(name, H5T_STD_I64LE, 2, subject);
  need(info.shape[1] == 2, "X5", subject + " is not pairs x 2", subject);
  need(is_marked() || info.shape[0] <= kMaxSites, "X11", subject + " has more pairs than gamut/2 reads",
       subject);
  const std::string dim = pairs_of(name);
  claim(dim, subject);
  check_dimension(dim, info.shape[0], subject);
  check_axes(name, info, attrs, {dim, kEndDim}, subject);
  const Array<std::int64_t> pairs = array<std::int64_t>(name, info, DType::Int64, subject);
  c.from_sites = Array<std::int64_t>(std::make_shared<PairSide>(pairs, 0));
  c.to_sites = Array<std::int64_t>(std::make_shared<PairSide>(pairs, 1));
  if (!as_read_) {
    c.from_sites = Array<std::int64_t>(c.from_sites.held());
    c.to_sites = Array<std::int64_t>(c.to_sites.held());
  }
  return c;
}

std::vector<std::string> Reader::read_categories(const std::string& name, const Attrs& attrs,
                                                 const std::string& subject, bool empty_ok) {
  const auto labels = attrs.find(kLabelsAttr);
  const auto declared = attrs.find(kTableAttr);
  if (declared == attrs.end()) {
    const std::string& joined = labels->second.as_text();
    need(joined.size() <= kMaxLabelsBytes, "X11",
         subject + ": " + kLabelsAttr + " is longer than " + std::to_string(kMaxLabelsBytes) +
             " bytes",
         subject);
    // Absent means raw IDs. An empty dictionary cannot round-trip as absent.
    need(empty_ok || !joined.empty(), "X7", subject + " declares an empty dictionary", subject);
    std::vector<std::string> out = split_names(joined);
    // What only a table can hold is refused here in every version.
    if (is_marked()) check_joined_labels(out, subject);
    return out;
  }
  need(labels == attrs.end(), "X2",
       subject + " has both " + kLabelsAttr + " and a category table; it has one", subject);
  need(declared->second.as_text() == kTableForm, "X2",
       subject + ": " + kTableAttr + " is " + quoted(declared->second.as_text()) + ", not \"1\"",
       subject);
  const std::string table = kTablePrefix + name, entry = kEntryPrefix + name;
  claim(table, subject);
  claim(entry, subject);
  const hsize_t n = dimension(entry, nullptr, subject);
  need(n > 0, "X7", subject + " has a category table without entries", subject);
  const Attrs given = attributes(table, {{kKindAttr, AttrKind::Text}}, subject);
  const auto kind = given.find(kKindAttr);
  need(kind != given.end() && kind->second.as_text() == kTableKind, "X2",
       quoted(table) + " is not marked as the categories of " + subject, subject);
  const std::string path = at_root(table);
  const DsetInfo info = f_.dataset_info(path);
  if (foreign_) return foreign_table(table, info, n, entry, subject);
  need(info.type.klass == H5T_STRING && !info.type.variable_length &&
           info.type.cset == H5T_CSET_UTF8 && info.type.strpad == H5T_STR_NULLPAD &&
           info.type.size >= 2 && info.type.size <= kMaxEntryBytes,
       "X4",
       quoted(table) + " is not fixed-length, NUL-padded UTF-8 text of 2 to " +
           std::to_string(kMaxEntryBytes) + " bytes",
       subject);
  need(info.shape == std::vector<hsize_t>{n} && info.maxshape == info.shape, "X5",
       quoted(table) + " does not have the fixed length of " + quoted(entry), subject);
  {
    Id dset(H5Dopen2(f_.get(), path.c_str(), H5P_DEFAULT));
    Id dcpl(dset.valid() ? H5Dget_create_plist(dset.get()) : H5I_INVALID_HID);
    need(dcpl.valid(), "X5", "cannot read how " + quoted(table) + " is stored", subject);
    const std::string problem = marked_storage_problem(dcpl.get(), H5I_INVALID_HID, info, true);
    need(problem.empty(), "X5", quoted(table) + " " + problem, subject);
  }
  check_axes(table, info, given, {entry}, subject);
  charge(n, info.type.size, subject);
  std::vector<std::string> out = f_.read_strings(path, static_cast<std::size_t>(n),
                                                 std::numeric_limits<std::size_t>::max());
  // An entry that was never written reads as empty text.
  for (std::size_t k = 0; k < out.size(); ++k) {
    need(!out[k].empty(), "X7",
         subject + ": category " + std::to_string(k) + " is empty in " + quoted(table), subject);
  }
  return out;
}

std::vector<std::string> Reader::foreign_table(const std::string& table, const DsetInfo& info,
                                               hsize_t n, const std::string& entry,
                                               const std::string& subject) {
  const std::string path = at_root(table);
  const bool characters = info.shape.size() == 2 && info.type.size == 1;
  need(info.type.klass == H5T_STRING && (info.shape.size() == 1 || characters) &&
           info.shape[0] == n,
       "X5", quoted(table) + " is not one text for each of the " + std::to_string(n) + " entries",
       subject);
  const std::string outside = f_.stored_outside(path);
  need(outside.empty(), "X5", outside, subject);
  const auto on = [&](std::size_t axis, const std::string& scale) {
    const std::string want = f_.object_key(at_root(scale));
    need(info.scale_keys.size() == info.shape.size() && info.scale_keys[axis].size() == 1 &&
             !want.empty() && info.scale_keys[axis][0] == want,
         "X6", quoted(table) + ": axis " + std::to_string(axis) + " is not attached to " +
                   quoted(scale), subject);
  };
  on(0, entry);
  need(n == 0 || !f_.has_unwritten_part(path), "X5",
       quoted(table) + " has a part that is not stored; the file is incomplete", subject);
  const hsize_t width = characters ? info.shape[1] : info.type.size;
  std::vector<std::string> out(static_cast<std::size_t>(n));
  Id dset(H5Dopen2(f_.get(), path.c_str(), H5P_DEFAULT));
  Id type(dset.valid() ? H5Dget_type(dset.get()) : H5I_INVALID_HID);
  Id space(dset.valid() ? H5Dget_space(dset.get()) : H5I_INVALID_HID);
  need(type.valid() && space.valid(), "X4", "cannot read " + quoted(table), subject);
  if (info.type.variable_length) {
    charge(n, sizeof(char*), subject);
    std::vector<char*> texts(out.size(), nullptr);
    const herr_t read =
        H5Dread(dset.get(), type.get(), H5S_ALL, H5S_ALL, H5P_DEFAULT, texts.data());
    for (std::size_t k = 0; read >= 0 && k < texts.size(); ++k) {
      if (texts[k] != nullptr) out[k] = texts[k];
    }
    H5Treclaim(type.get(), space.get(), H5P_DEFAULT, texts.data());
    need(read >= 0, "X4", "cannot read " + quoted(table), subject);
  } else {
    need(width > 0 && width <= kMaxEntryBytes, "X4",
         quoted(table) + " has entries of more than " + std::to_string(kMaxEntryBytes) + " bytes",
         subject);
    charge(n, width, subject);
    std::string bytes(static_cast<std::size_t>(n * width), '\0');
    need(H5Dread(dset.get(), type.get(), H5S_ALL, H5S_ALL, H5P_DEFAULT, &bytes[0]) >= 0, "X4",
         "cannot read " + quoted(table), subject);
    for (std::size_t k = 0; k < out.size(); ++k) {
      out[k] = bytes.substr(k * width, width);
      if (info.type.strpad == H5T_STR_SPACEPAD) out[k].resize(out[k].find_last_not_of(' ') + 1);
      const std::size_t end = out[k].find('\0');
      if (end == std::string::npos) continue;
      need(out[k].find_first_not_of('\0', end) == std::string::npos, "X4",
           subject + ": category " + std::to_string(k) + " has a NUL inside", subject);
      out[k].resize(end);
    }
  }
  for (std::size_t k = 0; k < out.size(); ++k) {
    need(!out[k].empty(), "X7",
         subject + ": category " + std::to_string(k) + " is empty in " + quoted(table), subject);
  }
  return out;
}

void Reader::check_unsure() const {
  if (foreign_ == nullptr || foreign_->unsure.empty()) return;
  std::string names;
  for (const std::string& name : foreign_->unsure) names += (names.empty() ? "" : ", ") + name;
  throw Error("X5",
              "nothing in the file shows whether every value was written in " + names +
                  ": a value that was not would read as an ordinary number. Name the arrays that "
                  "are complete, if you know that they are",
              "");
}

Array<std::int64_t> Reader::read_codes(const std::string& name, const Attrs& attrs,
                                              DType dtype, std::size_t count,
                                              const std::string& scale,
                                              const std::string& subject) {
  const bool wide = dtype == DType::Int64;
  const DsetInfo info = values(name, wide ? H5T_STD_I64LE : H5T_STD_I32LE, 1, subject);
  need(info.shape[0] == extent(count), "X5",
       subject + " holds " + std::to_string(info.shape[0]) + " codes for " +
           std::to_string(count) + " positions on " + quoted(scale), subject);
  check_axes(name, info, attrs, {scale}, subject);
  // Left in the file, narrow codes are widened as they are read.
  if (wide || as_read_) return array<std::int64_t>(name, info, DType::Int64, subject);

  // The core holds int64 codes. Account for the difference before read_all
  // charges the stored width and allocates the buffer.
  charge(count, sizeof(std::int64_t) - sizeof(std::int32_t), subject);
  const auto stored = read_all<std::int32_t>(name, info, dtype, subject);
  return std::vector<std::int64_t>(stored.begin(), stored.end());
}

RowLabel Reader::read_label(const std::string& name, const std::vector<RawAttr>& raw,
                            std::size_t rows) {
  const std::string subject = label_path(name);
  const Attrs attrs = checked(name, raw,
                              {{kKindAttr, AttrKind::Text}, {kRoleAttr, AttrKind::Text},
                               {kLabelsAttr, AttrKind::Text}, {kTableAttr, AttrKind::Text, true},
                               {kDtypeAttr, AttrKind::Text}},
                              subject);
  RowLabel l;
  l.name = name;
  const auto role = attrs.find(kRoleAttr);
  need(role != attrs.end(), "X2", subject + " has no " + kRoleAttr + "; a row label has a role",
       subject);
  l.role = role->second.as_text();
  need(attrs.count(kLabelsAttr) + attrs.count(kTableAttr) > 0, "X2",
       subject + " is missing its " + kLabelsAttr, subject);
  l.categories = read_categories(name, attrs, subject, false);
  l.shown = shown_of(attrs);
  l.dtype = label_dtype(attrs, subject);
  l.codes = read_codes(name, attrs, l.dtype, rows, kRow, subject);
  return l;
}

MeshLabel Reader::read_mesh_label(const std::string& name, const std::string& kind,
                                  const std::vector<RawAttr>& raw, const Study& study) {
  const std::string subject = mesh_label_path(name);
  const Attrs attrs = checked(name, raw,
                              {{kKindAttr, AttrKind::Text}, {kSupportAttr, AttrKind::Text},
                               {kLabelsAttr, AttrKind::Text}, {kTableAttr, AttrKind::Text, true},
                               {kDtypeAttr, AttrKind::Text}},
                              subject);
  MeshLabel l;
  l.name = name;
  l.association = kind == kCellLabelKind ? Association::Cell : Association::Node;
  const auto support = attrs.find(kSupportAttr);
  need(support != attrs.end(), "X2",
       subject + " names no " + kSupportAttr + "; a mesh label names the support it labels",
       subject);
  l.support = support->second.as_text();
  if (attrs.count(kLabelsAttr) + attrs.count(kTableAttr) > 0) {
    l.categories = read_categories(name, attrs, subject, false);
  }
  l.shown = shown_of(attrs);
  l.dtype = label_dtype(attrs, subject);
  const std::size_t count = check_mesh_label_shape(study, l);
  l.codes = read_codes(name, attrs, l.dtype, count, mesh_label_scale(study, l), subject);
  return l;
}

Attrs Reader::root_attributes(bool& is_model) {
  // The format first: a file of another format or of none is not this
  // reader's at all (X1), whatever else it holds. Its encoding is decided
  // with the other root attributes.
  const std::string format = declared_format(f_);
  need(format == kExchangeFormat, "X1",
       "\"" + path_ + "\" is " + format + ", and the exchange interface reads " + kExchangeFormat + " only" +
           (format == kOriginalFormat ? ". Use the ordinary reader, which opens gamut/1 files" : ""),
       "");
  // The version next, before anything else is judged.
  version_ = version_of(f_);
  // What another program saved is read by the rules of the latest version,
  // whose files it becomes one of.
  const std::string marker = is_marked() ? marker_name(version_) : std::string();
  if (foreign_) {
    version_ = kLatest;
    f_.allow_checksums();
  }
  if (is_marked() && !foreign_) {
    f_.read_marked();
    need(f_.superblock_version() == 3, "X5",
         "the file has HDF5's older structures, which carry no checksums; gamut repack rewrites "
         "such a file",
         "the file");
  }
  const std::vector<RawAttr> root_raw = raw_attributes("/", "the file");
  // What the file holds decides which attributes its root may carry.
  is_model = false;
  for (const RawAttr& a : root_raw) {
    if (a.name != kContentAttr) continue;
    check_text(a, "the file", "the file", foreign_ != nullptr);
    need(a.value.as_text() == kModelContent, "X2",
         std::string("the file holds ") + quoted(a.value.as_text()) + "; " + kContentAttr +
             " is " + quoted(kModelContent) + " or absent",
         "the file");
    is_model = true;
  }
  std::vector<AttrRule> rules = {
      {kFormatAttr, AttrKind::Text},  {kFileIdAttr, AttrKind::Text},
      {kRevisionAttr, AttrKind::Int}, {kParentAttr, AttrKind::Int},
      {kNoteAttr, AttrKind::Text},    {"title", AttrKind::Text},
      {"license", AttrKind::Text},    {"references", AttrKind::Text},
      {"source", AttrKind::Text},     {kMarkingAttr, AttrKind::Text}};
  const auto allow = [&](std::initializer_list<AttrRule> more) {
    rules.insert(rules.end(), more);
  };
  if (is_model) {
    allow({{kContentAttr, AttrKind::Text}});
  } else {
    allow({{kGeneralisationGroupAttr, AttrKind::Text},
           {kModelIdAttr, AttrKind::Text},
           {kModelRevisionAttr, AttrKind::Int},
           {kQueryIdAttr, AttrKind::Text},
           {kQueryRevisionAttr, AttrKind::Int}});
  }
  if (!marker.empty()) allow({{marker.c_str(), AttrKind::Text}});
  if (is_marked()) {
    allow({{kVersionIdAttr, AttrKind::Text},
           {kCreatedAttr, AttrKind::Text},
           {kWriterAttr, AttrKind::Text}});
    if (is_model) {
      allow({{kTrainedOnAttr, AttrKind::Text}});
    } else {
      allow({{kAncestorsAttr, AttrKind::Text},
             {kAncestorRowsAttr, AttrKind::Text},
             {kAddedAttr, AttrKind::Text},
             {kDerivedFromAttr, AttrKind::Text},
             {kComputedFromAttr, AttrKind::Text},
             {kModelVersionAttr, AttrKind::Text},
             {kQueryVersionAttr, AttrKind::Text}});
    }
  }
  const Attrs root = checked("/", root_raw, rules, "the file");
  if (!marker.empty()) {
    const std::string& why = root.at(marker).as_text();
    need(!why.empty() && why.size() <= kMaxLongNameBytes, "X10",
         marker + " says why in 1 to " + std::to_string(kMaxLongNameBytes) + " bytes", "the file");
    need(foreign_ || root.count(kVersionIdAttr) == 1, "X2",
         std::string("the file has no ") + kVersionIdAttr, "the file");
  }
  return root;
}

Content Reader::root_members(bool is_model) {
  // Only a typed model and a prediction have an operation group. Their
  // other root members are the declarations that any study holds.
  bool operations = false;
  H5G_info_t group;
  need(H5Gget_info(f_.get(), &group) >= 0, "X2", "cannot list the root group", "");
  need(is_marked() || group.nlinks <= kMaxRootLinks, "X11",
       "the root holds " + std::to_string(group.nlinks) + " links; gamut/2 reads at most " +
           std::to_string(kMaxRootLinks),
       "");
  const auto members = f_.members("/");
  need(members.size() == group.nlinks, "X2", "cannot list all root members", "");
  for (const internal::Member& m : members) {
    need(m.kind == internal::LinkKind::Hard, "X2",
         quoted(m.name) + " is " + internal::link_kind_name(m.kind) +
             "; a file holds only hard links",
         "");
    need(m.links == 1, "X2", quoted(m.name) + " is reached by more than one link", "");
    if (m.name == kOperations) {
      need(m.is_group, "X2", quoted(m.name) + " must be a group", m.name);
      operations = true;
      continue;
    }
    need(m.is_dataset, "X2", quoted(m.name) + " must be a dataset", m.name);
    unclaimed_.insert(m.name);
  }
  // Decided here, before any member is read, so that identification and
  // every open refuse the earlier layout, alone or beside this one, alike.
  for (const char* name : kEarlierModelMembers) {
    need(!unclaimed_.count(name), is_model ? "M6" : "X2",
         quoted(name) + " belongs to an earlier model layout, which gamut/2 does not read",
         name);
  }
  if (!is_model) {
    bindings_ = operations;
    return Content::Study;
  }
  need(operations, "M6",
       std::string("a model holds its operations in ") + kOperations +
           "; an earlier model layout without them is not read",
       kOperations);
  return Content::Contract;
}

Attrs Reader::read_root(Content want) {
  bool is_model = false;
  const Attrs root = root_attributes(is_model);
  need(!is_model || want != Content::Study, "M1",
       "the file holds a model, not a study; it is opened as a model", "the file");
  need(is_model || want == Content::Study, "M1",
       "the file holds a study, not a model; it is opened as a study", "the file");
  root_members(is_model);
  return root;
}

ReaderKind Reader::identify() {
  bool is_model = false;
  const Attrs root = root_attributes(is_model);
  const Content held = root_members(is_model);
  const Metadata metadata = read_metadata(root);
  check_metadata(metadata, version_);
  if (is_model) require_model_identity(metadata);
  // The members that distinguish the layouts by name. Their dimensions,
  // storage and values are for the selected reader.
  if (held == Content::Study) read_attribution(root);
  claim(kRow, kRow);
  return held == Content::Contract ? ReaderKind::Contract : ReaderKind::Study;
}

std::vector<Named> Reader::named_objects() {
  // Their names come back in byte order.
  std::vector<Named> out;
  if (foreign_) {
    // The dimensions of the characters of tables stored as characters, which
    // several can share.
    std::set<std::string> widths;
    for (const std::string& name : unclaimed_) {
      if (!starts_with(name, kTablePrefix)) continue;
      const DsetInfo info = f_.dataset_info(at_root(name));
      if (info.type.klass != H5T_STRING || info.scales.size() != 2 || info.scales[1].size() != 1) {
        continue;
      }
      // Never a dimension of the study, which says what it is.
      const std::string& width = info.scales[1][0];
      bool declared = false;
      for (const RawAttr& a : raw_attributes(width, width)) declared |= a.name == kKindAttr;
      if (!declared) widths.insert(width);
    }
    for (const std::string& name : widths) unclaimed_.erase(name);
  }
  const std::set<std::string> members = unclaimed_;
  for (const std::string& name : members) {
    if (internal::reserved_name(name)) continue;   // layout, claimed by its owner
    check_name(name, name);
    Named n;
    n.name = name;
    n.raw = raw_attributes(name, quoted(name));
    for (const RawAttr& a : n.raw) {
      if (a.name != kKindAttr) continue;
      check_text(a, quoted(name), name, foreign_ != nullptr);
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
  // Without supports a coordinate dimension stays unclaimed, and is refused
  // as content the file does not define (X2).
  if (supports.empty()) return out;
  // Each coordinate dimension the file holds is decided by its own name and
  // length; its identity, not its length, then gives a points dataset's
  // width.
  coordinate_scales_.clear();
  widths_used_.clear();
  for (std::size_t w = kMinDimensions; w <= kMaxDimensions; ++w) {
    const std::string dim = kCoordinateDims[w - 1];
    if (unclaimed_.count(dim) == 0) continue;
    claim(dim, "the supports");
    check_dimension(dim, extent(w), "the supports");
    const std::string key = f_.object_key(at_root(dim));
    need(!key.empty(), "X6", "cannot identify the dimension scale " + quoted(dim),
         "the supports");
    coordinate_scales_[key] = w;
  }
  const bool shapes = std::any_of(supports.begin(), supports.end(), [&](const Named& s) {
    return s.kind != kPositionFieldsKind || unclaimed_.count(reference_of(s.name)) == 1;
  });
  need(!shapes || !coordinate_scales_.empty(), "X2",
       "the supports need the coordinate dimension of their width, " + coordinate_dims_text() +
           ", which the file does not hold",
       "the supports");
  const bool changing = std::any_of(supports.begin(), supports.end(),
                                    [](const Named& s) { return s.kind == kChangingKind; });
  if (changing) {
    claim(kRowBoundaryDim, "the changing supports");
    check_dimension(kRowBoundaryDim, extent(rows + 1), "the changing supports");
  }
  // The kind alone decides how a support is read; a moving support needs
  // none of the changing supports' dimensions, gamut_row_boundary included.
  for (const Named& s : supports) {
    out.push_back(s.kind == kChangingKind ? read_changing_support(s.name, s.raw, rows)
                  : s.kind == kMovingKind ? read_moving_support(s.name, s.raw, rows)
                  : s.kind == kPositionFieldsKind ? read_position_fields(s.name, s.raw)
                                          : read_support(s.name, s.raw));
  }
  // One coordinate dimension per width in use, and none for a width no
  // support has: a spare one is an extra dimension scale.
  for (const auto& scale : coordinate_scales_) {
    need(widths_used_.count(scale.second) == 1, "X6",
         "the coordinate dimension " + quoted(kCoordinateDims[scale.second - 1]) +
             " is attached to no support's points; a file holds the coordinate dimension of "
             "each width its supports use, and no other",
         "the supports");
  }
  return out;
}

std::optional<Attribution> Reader::read_attribution(const Attrs& root) const {
  std::size_t sources = 0;
  for (const char* key : {kModelIdAttr, kModelRevisionAttr, kQueryIdAttr, kQueryRevisionAttr}) {
    sources += root.count(key);
  }
  if (sources == 0 && !bindings_) {
    need(root.count(kModelVersionAttr) + root.count(kQueryVersionAttr) == 0, "X2",
         "the file names the version of a model or query and is no prediction", "attribution");
    return std::nullopt;
  }
  need(sources == 4 && bindings_, "X2",
       "the file carries part of a prediction's attribution; it carries both sources and the "
       "bindings, or none",
       "attribution");
  Attribution a;
  a.model_id = root.at(kModelIdAttr).as_text();
  a.model_revision = root.at(kModelRevisionAttr).as_int();
  a.query_id = root.at(kQueryIdAttr).as_text();
  a.query_revision = root.at(kQueryRevisionAttr).as_int();
  if (root.count(kModelVersionAttr) == 1) a.model_version_id = root.at(kModelVersionAttr).as_text();
  if (root.count(kQueryVersionAttr) == 1) a.query_version_id = root.at(kQueryVersionAttr).as_text();
  return a;
}

Study Reader::read() {
  const Attrs root = read_root(Content::Study);
  as_read_ = wants_as_read_ && is_marked() && !foreign_;
  if (!as_read_) {
    Study s = read_layout(root);
    check_unsure();
    validate(s);
    return s;
  }
  open_ = std::make_shared<OpenFile>(file_, memory_);
  open_->settle(opened_);   // as it was before anything was read
  Study raw = read_layout(root);
  check_declarations(raw);
  return StoredStudy::make(std::move(raw), std::move(positions_))->study();
}

Study Reader::read_layout(const Attrs& root) {
  Study study;
  study.version = version_;
  study.metadata = read_metadata(root);
  study.attribution = read_attribution(root);
  if (study.attribution) study.attribution->operations = read_bindings();
  // As stored, an empty one included; validation decides what it names.
  const auto group = root.find(kGeneralisationGroupAttr);
  if (group != root.end()) study.generalisation_group = group->second.as_text();

  study.rows = read_rows();

  std::vector<Named> supports, axes, quantities, correspondences, labels, mesh_labels, frames;
  for (Named& n : named_objects()) {
    if (n.kind == kSupportKind || n.kind == kChangingKind || n.kind == kMovingKind ||
        n.kind == kPositionFieldsKind) {
      supports.push_back(std::move(n));
    } else if (n.kind == kCoordinatesKind || n.kind == kLabelsKind ||
               n.kind == kIndexKind) {
      axes.push_back(std::move(n));
    } else if (n.kind == kScalarKind || n.kind == kArrayKind || n.kind == kNodeKind ||
               n.kind == kCellKind || n.kind == kConstantKind) {
      quantities.push_back(std::move(n));
    } else if (n.kind == kCorrespondenceKind) {
      correspondences.push_back(std::move(n));
    } else if (n.kind == kRowLabelKind) {
      labels.push_back(std::move(n));
    } else if (n.kind == kNodeLabelKind || n.kind == kCellLabelKind) {
      mesh_labels.push_back(std::move(n));
    } else if (n.kind == kFrameKind && is_marked()) {
      frames.push_back(std::move(n));
    } else {
      throw Error("X2", quoted(n.name) + " is of the kind " + quoted(n.kind) +
                            ", which gamut/2 does not define in a study", n.name);
    }
  }
  need(is_marked() ||
           (supports.size() <= kMaxSupports && axes.size() <= kMaxAxes &&
            quantities.size() <= kMaxQuantities && correspondences.size() <= kMaxCorrespondences &&
            labels.size() <= kMaxRowLabels),
       "X11",
       "the file holds more supports, axes, quantities, correspondences or row labels than this "
       "format permits",
       "");
  need(is_marked() || mesh_labels.size() <= kMaxMeshLabels, "X11",
       "the file holds " + std::to_string(mesh_labels.size()) +
           " mesh labels; gamut/2 reads at most " + std::to_string(kMaxMeshLabels),
       "");

  for (const Named& f : frames) study.frames.push_back(read_frame(f.name, f.raw));
  study.supports = read_supports(supports, study.rows.size());
  for (const Named& a : axes) study.axes.push_back(read_axis(a.name, a.kind, a.raw));
  for (const Named& q : quantities) {
    study.quantities.push_back(read_quantity(q.name, q.kind, q.raw, study));
  }
  // Without a reference shape, a position-field support is in the units of
  // its fields. Validation finds a missing one, and units that differ.
  for (Support& s : study.supports) {
    if (!s.position_fields() || s.reference) continue;
    for (const Quantity& q : study.quantities) {
      if (q.component.vector == s.position_vector && q.support == s.name) s.units = q.units;
    }
    need(!s.units.empty(), "X3",
         support_path(s.name) + " takes its positions from the vector " + quoted(s.position_vector) +
             ", and no field on it is a component of that vector",
         support_path(s.name));
  }
  if (!correspondences.empty()) {
    claim(kEndDim, "the correspondences");
    check_dimension(kEndDim, 2, "the correspondences");
  }
  for (const Named& c : correspondences) {
    study.correspondences.push_back(read_correspondence(c.name, c.raw));
  }
  for (const Named& l : labels) {
    study.labels.push_back(read_label(l.name, l.raw, study.rows.size()));
  }
  for (const Named& l : mesh_labels) {
    study.mesh_labels.push_back(read_mesh_label(l.name, l.kind, l.raw, study));
  }

  need(unclaimed_.empty(), "X2",
       unclaimed_.empty() ? std::string()
                          : "the file holds " + quoted(*unclaimed_.begin()) +
                                ", which gamut/2 does not define",
       "");
  check_dimension_ids();
  // As the producer listed them. What has no place follows, in byte order of
  // the names, which is also that of equal places.
  const auto arrange = [&](auto& items) {
    std::stable_sort(items.begin(), items.end(), [](const auto& a, const auto& b) {
      const auto &x = a.shown.place, &y = b.shown.place;
      return x && (!y || *x < *y);
    });
  };
  study.ordered = false;
  arrange(study.supports);
  arrange(study.axes);
  arrange(study.quantities);
  arrange(study.correspondences);
  arrange(study.labels);
  arrange(study.mesh_labels);
  arrange(study.frames);
  return study;
}

// The member count is checked before materializing a list. Only these
// groups may occur above the dictionary of each operation.
std::vector<internal::Member> operation_groups(const File& f, const std::string& path,
                                                std::size_t limit) {
  H5G_info_t info;
  need(H5Gget_info_by_name(f.get(), path.c_str(), &info, H5P_DEFAULT) >= 0, "X2",
       "cannot list " + path, path);
  need(info.nlinks <= limit, "X11", "too many groups in " + path, path);
  auto members = f.members(path);
  need(members.size() == info.nlinks, "X2", "cannot list all members of " + path, path);
  for (const internal::Member& m : members) {
    need(m.kind == internal::LinkKind::Hard && m.is_group && m.links == 1, "X2",
         path + "/" + m.name + " must be a group linked once", path);
  }
  return members;
}

// An operation's binding from its attributes `attrs`: the type as given,
// empty when absent, for validation to decide; each list present and
// nonempty (`rule`), within the limits (X11); one output key per result and
// each result once (`rule`).
Binding read_binding(const std::map<std::string, std::string>& attrs, const std::string& path,
                     const char* rule) {
  const auto names = [&](const char* key) {
    const auto it = attrs.find(key);
    need(it != attrs.end() && !it->second.empty(), rule, path + " needs " + key, path);
    need(it->second.size() <= kMaxPorts * (kMaxNameBytes + 1), "X11",
         path + " has too long a list of " + key, path);
    return split_names(it->second);
  };
  Binding b;
  const auto type = attrs.find("type");
  if (type != attrs.end()) b.type = type->second;
  b.inputs = names("inputs");
  const auto results = names("results"), outputs = names("outputs");
  need(results.size() == outputs.size(), rule, path + " needs one output key per result", path);
  for (std::size_t k = 0; k < results.size(); ++k) {
    need(b.outputs.emplace(results[k], outputs[k]).second, rule,
         path + " binds " + quoted(results[k]) + " more than once", path);
  }
  return b;
}

template <class Read>
void Reader::each_operation(Read each) {
  const std::string parent = at_root(kOperations);
  need(raw_attributes(kOperations, parent).empty(), "X2",
       parent + " must have no attributes", parent);
  for (const auto& member :
       operation_groups(f_, parent, is_marked() ? std::numeric_limits<std::size_t>::max()
                                             : kMaxOperations)) {
    const std::string link_name = std::string(kOperations) + "/" + member.name;
    const std::string path = at_root(link_name);
    check_name(member.name, path);
    each(member.name, link_name, path);
  }
}

std::map<std::string, std::string> Reader::operation_attributes(const std::string& link_name,
                                                                const std::string& path,
                                                                bool repr) const {
  std::map<std::string, std::string> attrs;
  for (const RawAttr& a : raw_attributes(link_name, path)) {
    need(a.name == "type" || (repr && a.name == "repr") || a.name == "inputs" ||
             a.name == "results" || a.name == "outputs",
         "X2", path + " has an unexpected attribute " + quoted(a.name), path);
    check_text(a, path, path, foreign_ != nullptr);
    attrs.emplace(a.name, a.value.as_text());
  }
  return attrs;
}

Bindings Reader::read_bindings() {
  Bindings out;
  each_operation([&](const std::string& name, const std::string& link_name,
                     const std::string& path) {
    need(operation_groups(f_, path, 1).empty(), "X2",
         path + " holds a group; a prediction keeps no operation's numbers", path);
    out.emplace(name, read_binding(operation_attributes(link_name, path, false), path, "P7"));
  });
  return out;
}

Contract Reader::read_contract() {
  const Attrs root = read_root(Content::Contract);
  Contract c;
  c.layout = read_layout(root);
  DataBudget data(version_, memory_, foreign_);
  each_operation([&](const std::string& name, const std::string& link_name,
                     const std::string& path) {
    const auto children = operation_groups(f_, path, 1);
    need(children.size() == 1 && children.front().name == "data", "M6",
         path + " requires a data group, even for an empty dictionary", path);
    const auto attrs = operation_attributes(link_name, path, true);
    Operation& op = c.operations[name];
    static_cast<Binding&>(op) = read_binding(attrs, path, "M6");
    const auto repr = attrs.find("repr");
    if (repr != attrs.end()) op.repr = repr->second;
    op.numbers = read_operation_data(f_, path + "/data", data);
  });
  check_unsure();
  validate_contract(c);
  return c;
}

// Runs `layout` on a file created exclusively at `path`: an existing file
// is refused and never touched again, and what a failure leaves is removed.
template <class Layout>
void write_new(const std::string& path, const WriteOptions& options, Layout layout) {
  std::string rule;
  std::string message;
  std::string where;
  File f = options.version == Version::V3_0
               ? File::create(path)
               : File::create_marked(path, options.level, true);
  try {
    layout(f);
    f.close();
    return;
  } catch (const Error& e) {
    rule = e.rule();
    message = e.what();
    where = e.path();
  } catch (const std::bad_alloc&) {
    message = "out of memory";
  } catch (const std::exception& e) {
    message = e.what();
  }
  if (f.failed()) message += " (no space left on the device?)";
  throw Error(rule, message + "; " + f.discard(path), where);
}

// What `read` gives; damage that the shared HDF5 layer finds is gamut/1's E23
// and X2 here, and values it finds stored outside the file are E22 and X5.
template <class Read>
auto exchange_rules(Read read) {
  try {
    return read();
  } catch (const Error& e) {
    if (e.rule() == "E23") throw Error("X2", e.what(), e.path());
    if (e.rule() == "E22") throw Error("X5", e.what(), e.path());
    throw;
  }
}

}  // namespace

ReaderKind identify(const std::string& path) { return identify(path, ReadOptions()); }

ReaderKind identify(const std::string& path, const ReadOptions& options) {
  File f = Reader::open(path);
  const std::string format = exchange_rules([&] { return declared_format(f); });
  if (format == kExchangeFormat) {
    return exchange_rules([&] { return Reader(std::move(f), options).identify(); });
  }
  need(format == kOriginalFormat, "X1",
       "the file is " + quoted(format) + "; this library reads " + kOriginalFormat + " and " +
           kExchangeFormat,
       "");
  // The root alone, as every gamut/1 open loads it: the format (E1) and the
  // marking notice; then the kind, as gamut/1 validation decides it (E1).
  const internal::Schema root = internal::load_root(f, path);
  need(root.kind == "data" || root.kind == "model", "E1",
       "kind must be data or model, and is \"" + root.kind + "\"", "");
  return root.kind == "data" ? ReaderKind::LegacyData : ReaderKind::LegacyModel;
}

bool declares_exchange(const std::string& path) {
  try {
    const File f = Reader::open(path);
    return declared_format(f) == kExchangeFormat;
  } catch (const Error&) {
    return false;
  }
}

std::optional<Error> first_error(const std::string& path, std::optional<Error>& warning, std::uint64_t memory) {
  try {
    ReadOptions options;
    options.memory = memory;
    if (identify(path, options) == ReaderKind::Contract) {
      warning = repeated_statistic(read_contract(path, options).layout);
    } else {
      // A full check needs every block, but only unmarked studies need them all in memory at once.
      options.as_read = true;
      const Study study = read_study(path, options);
      if (study.stored) study.stored->check_all();
      warning = repeated_statistic(study);
    }
  } catch (const Error& e) {
    return e;
  }
  return std::nullopt;
}

void write_fresh(const Study& study, const std::string& path, const WriteOptions& options) {
  write_new(path, options, [&](File& f) { write_layout(f, study, options.version); });
}

void finish_spooled(const Study& study, File& f) { write_layout(f, study, kLatest); }

bool holds_part_of(const std::string& dataset, const std::string& name) {
  if (dataset == name) return true;
  for (const char* part :
       {kPointsPrefix, kReferencePrefix, kPairsPrefix, kReasonPrefix, kIdsPrefix, kGeometryPrefix,
        kSelectorPrefix, kOffsetsPrefix, kInstancesPrefix, kCellsPrefix, kCellTypesPrefix,
        kCellOffsetsPrefix, kCellNodesPrefix, kCellGeometryPrefix, kCellStartsPrefix, kTablePrefix}) {
    if (dataset == part + name) return true;
  }
  return false;
}

Study read_study(const std::string& path, const ReadOptions& options) {
  return exchange_rules([&] { return Reader(path, options).read(); });
}

void write_fresh(const Contract& c, const std::string& path, const WriteOptions& options) {
  write_new(path, options, [&](File& f) { write_contract_layout(f, c, options.version); });
}

Contract read_contract(const std::string& path, const ReadOptions& options) {
  return exchange_rules([&] { return Reader(path, options).read_contract(); });
}

Study read_study(const std::string& path) { return read_study(path, ReadOptions()); }
Contract read_contract(const std::string& path) { return read_contract(path, ReadOptions()); }

}  // namespace exchange
}  // namespace gamut_core
