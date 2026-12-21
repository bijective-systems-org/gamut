// The HDF5 mapping of gamut-draft/2 files (SPEC.md sections 3 and 7.1).
// Identification and the full readers share the root checks. The readers
// check the rest of the layout and apply the same validation as the writers.
#include "study.hpp"

#include <hdf5.h>

#include <algorithm>
#include <cstring>
#include <exception>
#include <initializer_list>
#include <map>
#include <optional>
#include <set>
#include <utility>

#include "bare_dimension.hpp"
#include "codec.hpp"
#include "contract.hpp"
#include "operator_data.hpp"
#include "h5.hpp"
#include "identify.hpp"
#include "model.hpp"
#include "names.hpp"
#include "reader.hpp"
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
const char kOriginalFormatAttr[] = "format";
const char kKindAttr[] = "gamut_kind";
const char kUnitsAttr[] = "units";
const char kSupportAttr[] = "gamut_support";
// A quantity's fixed axes and a label axis's labels, each a list joined by
// kNameSeparator.
const char kAxesAttr[] = "gamut_axes";
const char kLabelsAttr[] = "gamut_labels";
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
// A prediction's attribution at the root of its study; the operator and
// the two ports, only in the one-field form, also on a model's payload.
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
// A model's payload and its own dimension, one entry per byte.
const char kPayload[] = "gamut_payload";
const char kPayloadDim[] = "gamut_payload_bytes";
const char kRow[] = "row";
// The coordinate dimension of points of each width, 1 to 3, by index
// width - 1: one dimension without variable per width a support of the
// file uses, its length that width, shared by every support of that width.
// A points dataset's width is the one of the dimension attached to its
// second axis, never inferred from its extent.
const char* const kCoordinateDims[kMaxDimensions] = {"gamut_x", "gamut_xy", "gamut_xyz"};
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
const char kPayloadKind[] = "payload";

// The paths a model's refusals carry.
const char kOperatorPath[] = "operator";
const char kPayloadPath[] = "operator/payload";

// HDF5 and netCDF attributes that carry the layout, not the study.
const std::set<std::string> kMachinery = {"CLASS", "NAME", "REFERENCE_LIST", "DIMENSION_LIST",
                                          "_NCProperties"};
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
// this draft writes it (UTF-8, NUL-padded, no NUL inside) or as netCDF-C
// writes NC_CHAR (ASCII-tagged, NUL-terminated, exactly its bytes and no
// NUL at all); its bytes are valid UTF-8 either way. A variable-length
// string (NC_STRING) is neither. A refusal names `subject` and carries
// `path`.
void check_text(const RawAttr& a, const std::string& subject, const std::string& path) {
  const std::string where = subject + ": the attribute " + quoted(a.name);
  const internal::AttrType& t = a.type;
  const bool whole = !a.too_large && t.klass == H5T_STRING && !t.variable_length &&
                     t.scalar_dataspace && a.raw_bytes.size() == t.size;
  const bool draft = internal::is_spec_string(t) && !internal::embedded_nul(a.raw_bytes);
  const bool nc_char = t.cset == H5T_CSET_ASCII && t.strpad == H5T_STR_NULLTERM &&
                       a.raw_bytes.find('\0') == std::string::npos;
  need(whole && (draft || nc_char), "X4", where + " is not a scalar fixed-length UTF-8 string",
       path);
  need(internal::valid_utf8(a.value.as_text()), "X4", where + " is not valid UTF-8", path);
}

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

// The positions of an index or label axis.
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
  if (m.title) f.write_attr("/", "title", text(*m.title));
  if (m.license) f.write_attr("/", "license", text(*m.license));
  if (m.references) f.write_attr("/", "references", text(*m.references));
  if (m.source) f.write_attr("/", "source", text(*m.source));
  // Text as every draft text (one NUL for empty text), numbers as scalar
  // little-endian int64 or IEEE float64 with their bits; no group.
  for (const auto& note : m.keyed_notes) {
    f.write_attr("/", kKeyedNotePrefix + note.first, note_attribute(note.second));
  }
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
  if (s.group) f.write_attr(at_root(s.name), kGroupAttr, text(*s.group));
  const std::string sites = sites_of(s.name);
  const std::string boundary = boundary_of(s.name);
  const hsize_t n_sites = extent(s.site_ids.size());
  f.make_scale(at_root(sites), n_sites, false);
  f.make_scale(at_root(boundary), extent(s.geometry.size()), false);
  f.make_scale(at_root(samples_of(s.name)), static_cast<hsize_t>(s.row_offsets.back()), false);
  write_part(f, ids_of(s.name), kIdsKind, DType::Int64, {n_sites}, s.site_ids.data(), {sites});
  const std::string points = points_of(s.name);
  write_part(f, points, kPointsKind, DType::Float64, {n_sites, extent(s.dimensions)},
             s.points.data(), {sites, coordinates_of(s)});
  f.write_attr(at_root(points), kUnitsAttr, text(s.units));
  write_part(f, geometry_of(s.name), kGeometryKind, DType::Int64, {extent(s.geometry.size())},
             s.geometry.data(), {boundary});
  write_part(f, selector_of(s.name), kSelectorKind, DType::Int64, {extent(s.selectors.size())},
             s.selectors.data(), {kRow});
  write_part(f, offsets_of(s.name), kOffsetsKind, DType::Int64, {extent(s.row_offsets.size())},
             s.row_offsets.data(), {kRowBoundaryDim});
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
             c.types.data(), {cells});
  write_part(f, cell_offsets_of(s.name), kCellOffsetsKind, DType::Int64,
             {extent(c.offsets.size())}, c.offsets.data(), {boundary});
  write_part(f, cell_nodes_of(s.name), kCellNodesKind, DType::Int64,
             {extent(c.node_ids.size())}, c.node_ids.data(), {entry});
  if (s.changing()) {
    // These count cells, independently of the offsets into node_ids.
    write_part(f, cell_geometry_of(s.name), kCellGeometryKind, DType::Int64,
               {extent(c.instance_offsets.size())}, c.instance_offsets.data(), {boundary_of(s.name)});
    write_part(f, cell_starts_of(s.name), kCellStartsKind, DType::Int64,
               {extent(c.row_offsets.size())}, c.row_offsets.data(), {kRowBoundaryDim});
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
             s.points.data(), {instances, s.name, coordinates_of(s)});
  f.write_attr(at_root(points), kUnitsAttr, text(s.units));
  write_part(f, selector_of(s.name), kSelectorKind, DType::Int64, {extent(s.selectors.size())},
             s.selectors.data(), {kRow});
  if (s.cells) write_cells(f, s);
}

void write_supports(File& f, const std::vector<Support>& supports) {
  // One coordinate dimension for each width in use, even by a support
  // without sites, and none for another width; a two-coordinate support
  // keeps gamut_xy exactly as before.
  bool used[kMaxDimensions] = {};
  for (const Support& sup : supports) used[sup.dimensions - 1] = true;
  for (std::size_t w = 0; w < kMaxDimensions; ++w) {
    if (used[w]) f.make_scale(at_root(kCoordinateDims[w]), extent(w + 1), false);
  }
  for (const Support& sup : supports) {
    if (sup.changing()) {
      write_changing(f, sup);
      if (sup.cells) write_cells(f, sup);
      continue;
    }
    if (sup.moving()) {
      write_moving(f, sup);
      continue;
    }
    write_coordinate(f, sup.name, sup.site_ids);
    f.write_attr(at_root(sup.name), kKindAttr, text(kSupportKind));
    // The units belong to the coordinates, not to the site IDs.
    const std::string points = points_of(sup.name);
    write_array(f, points, DType::Float64,
                {extent(sup.site_ids.size()), extent(sup.dimensions)}, sup.points.data(),
                {sup.name, coordinates_of(sup)});
    f.write_attr(at_root(points), kKindAttr, text(kPointsKind));
    f.write_attr(at_root(points), kUnitsAttr, text(sup.units));
    // Without cells the layout is exactly as before.
    if (sup.cells) write_cells(f, sup);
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
      write_coordinate(f, a.name, positions(a.size()));
      if (a.kind == AxisKind::Labels) {
        f.write_attr(path, kKindAttr, text(kLabelsKind));
        f.write_attr(path, kLabelsAttr, text(join_names(a.labels)));
      } else {
        f.write_attr(path, kKindAttr, text(kIndexKind));
      }
    }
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
// nothing more, or in the one-field form the operator and both quantities.
void write_attribution(File& f, const Attribution& a) {
  f.write_attr("/", kModelIdAttr, text(a.model_id));
  f.write_attr("/", kModelRevisionAttr, AttrValue::integer(a.model_revision));
  f.write_attr("/", kQueryIdAttr, text(a.query_id));
  f.write_attr("/", kQueryRevisionAttr, AttrValue::integer(a.query_revision));
  if (a.operations) {
    f.make_group(at_root(kOperations));
    for (const auto& op : *a.operations) write_binding(f, op.first, op.second);
    return;
  }
  f.write_attr("/", kOperatorAttr, text(a.op));
  f.write_attr("/", kInputAttr, text(a.input));
  f.write_attr("/", kOutputAttr, text(a.output));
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
  const hsize_t n = extent(l.codes.size());
  if (l.dtype == DType::Int64) {
    write_array(f, l.name, DType::Int64, {n}, l.codes.data(), {scale});
    f.write_attr(at_root(l.name), kDtypeAttr, text(dtype_name(DType::Int64)));
  } else {
    std::vector<std::int32_t> stored(l.codes.size());
    for (std::size_t i = 0; i < stored.size(); ++i) {
      stored[i] = static_cast<std::int32_t>(l.codes[i]);
    }
    write_array(f, l.name, DType::Int32, {n}, stored.data(), {scale});
  }
}

void write_labels(File& f, const Study& s) {
  for (const RowLabel& l : s.labels) {
    const std::string path = at_root(l.name);
    write_codes(f, l, kRow);
    f.write_attr(path, kKindAttr, text(kRowLabelKind));
    f.write_attr(path, kRoleAttr, text(l.role));
    f.write_attr(path, kLabelsAttr, text(join_names(l.categories)));
  }
  for (const MeshLabel& l : s.mesh_labels) {
    const std::string path = at_root(l.name);
    write_codes(f, l, mesh_label_scale(s, l));
    f.write_attr(path, kKindAttr,
                 text(l.association == Association::Cell ? kCellLabelKind : kNodeLabelKind));
    f.write_attr(path, kSupportAttr, text(l.support));
    if (!l.categories.empty()) f.write_attr(path, kLabelsAttr, text(join_names(l.categories)));
  }
}

void write_layout(File& f, const Study& s) {
  write_root(f, s.metadata);
  if (s.generalisation_group) {
    f.write_attr("/", kGeneralisationGroupAttr, text(*s.generalisation_group));
  }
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
    // In the values' own type, written as held. A constant has no
    // dimension: an HDF5 scalar dataset, with no scale and so no netCDF
    // dimension.
    const DType dtype = q.values.dtype();
    q.values.visit(
        [&](const auto& values) { write_array(f, q.name, dtype, shape, values.data(), scales); });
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
    if (!q.axes.empty()) f.write_attr(path, kAxesAttr, text(join_names(q.axes)));
    if (dtype != DType::Float64) f.write_attr(path, kDtypeAttr, text(dtype_name(dtype)));
    // The declaration as held: each limit a scalar little-endian IEEE
    // float64, every bit kept.
    if (!q.role.empty()) f.write_attr(path, kRoleAttr, text(q.role));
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
    // The component as held, on a field only, as validation decided.
    const Component& c = q.component;
    if (!c.vector.empty()) f.write_attr(path, kVectorAttr, text(c.vector));
    if (!c.axis.empty()) f.write_attr(path, kComponentAttr, text(c.axis));
    if (q.round_bits) f.write_attr(path, kRoundBitsAttr, AttrValue::integer(*q.round_bits));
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
  write_labels(f, s);
}

// A model: no rows; its two supports; the payload bytes on their own
// dimension, carrying the operator and both ports.
void write_model_layout(File& f, const Model& m) {
  write_root(f, m.metadata);
  f.write_attr("/", kContentAttr, text(kModelContent));
  write_supports(f, m.supports);

  const hsize_t n = extent(m.payload.size());
  f.make_scale(at_root(kPayloadDim), n, false);
  write_array(f, kPayload, DType::UInt8, {n}, m.payload.data(), {kPayloadDim});
  const std::string payload = at_root(kPayload);
  f.write_attr(payload, kKindAttr, text(kPayloadKind));
  f.write_attr(payload, kOperatorAttr, text(m.op));
  f.write_attr(payload, kInputAttr, text(m.input.quantity));
  f.write_attr(payload, kInputUnitsAttr, text(m.input.units));
  f.write_attr(payload, kInputSupportAttr, text(m.input.support));
  f.write_attr(payload, kOutputAttr, text(m.output.quantity));
  f.write_attr(payload, kOutputUnitsAttr, text(m.output.units));
  f.write_attr(payload, kOutputSupportAttr, text(m.output.support));
}

// The quantity declarations use the study layout. Each operation owns
// its data. Its public inputs need not have the order of any stored array.
void write_contract_layout(File& f, const Contract& c) {
  write_layout(f, c.layout);
  f.write_attr("/", kContentAttr, text(kModelContent));
  f.make_group(at_root(kOperations));
  for (const auto& entry : c.operations) {
    const Operation& op = entry.second;
    const std::string path = write_binding(f, entry.first, op);
    if (op.repr) f.write_attr(path, "repr", text(*op.repr));
    f.make_group(path + "/data");
    internal::write_dict_group(f, path + "/data", op.numbers, true, 0, internal::Codec::Draft);
  }
}

// --- reading -------------------------------------------------------------

enum class AttrKind { Text, Int, Float };
struct AttrRule {
  const char* name;
  AttrKind kind;
};
using Attrs = std::map<std::string, AttrValue>;

enum class Content { Study, Model, Contract };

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

// A root member that is not the layout's, with its gamut_kind.
struct Named {
  std::string name;
  std::string kind;
  std::vector<RawAttr> raw;
};

class Reader {
 public:
  explicit Reader(const std::string& path) : Reader(open(path)) {}
  explicit Reader(File f) : f_(std::move(f)) {}
  // The file at `path`; one HDF5 cannot open is not a draft file (X1).
  static File open(const std::string& path);
  Study read();
  Model read_model();
  Contract read_contract();
  // The draft reader the root selects (identify.hpp); nothing is read
  // below the root.
  ReaderKind identify();

 private:
  // The marker (X1), the root attributes that what the file holds allows,
  // and the format (X1); `is_model` is set from gamut_content.
  Attrs root_attributes(bool& is_model);
  // Check links and leave root datasets unclaimed for the selected reader.
  Content root_members(bool is_model);
  Attrs read_root(Content want);
  Study read_layout(const Attrs& root);
  // The members not named by the layout, each with its gamut_kind, claimed.
  std::vector<Named> named_objects();
  // Fixed, changing and moving supports, in the order given, each by its
  // gamut_kind alone; a changing or moving one selects an instance for each
  // of `rows` rows.
  std::vector<Support> read_supports(const std::vector<Named>& supports, std::size_t rows);
  // The sources complete with, in a study holding gamut_operators, nothing
  // else at the root, or otherwise the operator and both quantities: all or
  // none (X2). The bindings are read_bindings'.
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
  void read_operator(Model& m);

  std::vector<RawAttr> raw_attributes(const std::string& name, const std::string& subject) const;
  // The attribute `a` of `name`: exactly a little-endian IEEE float64 when
  // `real`, otherwise a little-endian int64, scalar or one axis of length 1
  // (X4 otherwise).
  AttrValue number(const std::string& name, const RawAttr& a, bool real,
                   const std::string& subject) const;
  // The draft attributes in `rules` of the member `name` (the root for
  // "/"), each of its exact type, and the machinery attributes; at the root
  // also each keyed note, text or a number by its stored class; anything
  // else is unknown (X2).
  Attrs checked(const std::string& name, const std::vector<RawAttr>& raw,
                std::initializer_list<AttrRule> rules, const std::string& subject) const;
  Attrs attributes(const std::string& name, std::initializer_list<AttrRule> rules,
                   const std::string& subject) const {
    return checked(name, raw_attributes(name, subject), rules, subject);
  }
  // An integer attribute is either a scalar or a fixed vector of the
  // given length. Check both the file type and the shape before reading.
  Id exact_attr(const std::string& name, const char* attr, hid_t type,
                std::optional<hsize_t> length) const;
  std::int32_t dimension_id(const std::string& name, const std::string& subject) const;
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
  template <class T>
  std::vector<T> read_all(const std::string& name, const DsetInfo& info, DType dtype,
                          const std::string& subject);

  Metadata read_metadata(const Attrs& root) const;
  std::vector<std::int64_t> read_rows();
  Support read_support(const std::string& name, const std::vector<RawAttr>& raw);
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
  std::vector<std::uint8_t> read_reasons(const std::string& name,
                                         const std::vector<std::string>& scales,
                                         const std::vector<hsize_t>& want,
                                         const std::string& subject);
  Correspondence read_correspondence(const std::string& name, const std::vector<RawAttr>& raw);
  // One code per position on the declared scale. The storage width
  // must agree even with zero positions.
  std::vector<std::int64_t> read_codes(const std::string& name, const Attrs& attrs, DType dtype,
                                        std::size_t count, const std::string& scale,
                                        const std::string& subject);
  RowLabel read_label(const std::string& name, const std::vector<RawAttr>& raw, std::size_t rows);
  // A mesh label of the kind `kind` on a support of `study`, whose supports
  // are read: its support decided by the core (X3, X14) before its dataset,
  // of exactly the stored width it declares (X4), one code per site or cell
  // (X5) on that support's own scale (X6), with no row axis.
  MeshLabel read_mesh_label(const std::string& name, const std::string& kind,
                            const std::vector<RawAttr>& raw, const Study& study);
  // Counts `bytes` more of values held, refused (X11) past the limit.
  void charge(std::size_t bytes, const std::string& subject);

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

  File f_;
  bool bindings_ = false;             // a study's gamut_operators group
  std::set<std::string> unclaimed_;   // root members not yet accounted for
  std::size_t bytes_ = 0;             // bytes of values read so far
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
    throw Error("X1", e.what());
  }
}

// Bound the note collection before File::attributes materializes any
// strings. HDF5 calls this for each name and must never see an exception.
struct RootListing {
  std::size_t notes = 0;
  std::size_t bytes = 0;
  std::exception_ptr error;
};

herr_t list_root_attribute(hid_t root, const char* name, const H5A_info_t*, void* data) noexcept {
  auto& list = *static_cast<RootListing*>(data);
  try {
    if (std::strncmp(name, kKeyedNotePrefix, kNotePrefixBytes) != 0) return 0;
    need(++list.notes <= kMaxKeyedNotes, "X11", "too many keyed notes", "keyed_notes");
    const auto key = std::strlen(name) - kNotePrefixBytes;
    need(key <= kMaxNameBytes, "X3", "a note key exceeds the name limit", "keyed_notes");
    const auto path = keyed_note_path(name + kNotePrefixBytes);
    Id attr(H5Aopen(root, name, H5P_DEFAULT));
    Id type(attr.valid() ? H5Aget_type(attr.get()) : H5I_INVALID_HID);
    need(type.valid(), "X2", "cannot read the type of " + path, path);
    std::size_t size = kNoteNumberBytes;
    if (H5Tget_class(type.get()) == H5T_STRING) {
      need(H5Tis_variable_str(type.get()) == 0, "X4", path + " needs fixed-length text", path);
      size = H5Tget_size(type.get());
      // One byte may encode the empty value. Validation counts the actual bytes.
      if (size == 1) size = 0;
    }
    need(size <= kMaxNoteBytes && list.bytes + key + size <= kMaxNoteBytes, "X11",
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
  need(info.num_attrs <= limit, "X11",
       subject + " has " + std::to_string(info.num_attrs) +
           " attributes and the limit is " + std::to_string(limit), subject);
  if (name == "/") {
    RootListing list;
    hsize_t at = 0;
    const herr_t result = H5Aiterate_by_name(f_.get(), "/", H5_INDEX_NAME, H5_ITER_INC, &at,
                                             list_root_attribute, &list, H5P_DEFAULT);
    if (list.error) std::rethrow_exception(list.error);
    need(result == 0, "X2", "cannot list the root attributes", subject);
    need(info.num_attrs <= kMaxAttributes + list.notes, "X11",
         "too many root attributes besides the public notes", subject);
  }
  // A partial list could silently drop optional metadata such as the marking.
  auto attrs = f_.attributes(path);
  need(attrs.size() == info.num_attrs, "X2", "cannot read all attributes of " + subject, subject);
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
                      std::initializer_list<AttrRule> rules, const std::string& subject) const {
  Attrs out;
  for (const RawAttr& a : raw) {
    if (kMachinery.count(a.name) == 1) {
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
    // Only the root allows notes. The stored type selects the value kind.
    if (name == "/" && starts_with(a.name, kKeyedNotePrefix)) {
      const std::string path = keyed_note_path(a.name.substr(kNotePrefixBytes));
      if (a.type.klass == H5T_STRING) {
        check_text(a, subject, path);
        need(a.raw_bytes.size() == std::max<std::size_t>(1, a.value.as_text().size()), "X4",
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
    const AttrRule* rule = nullptr;
    for (const AttrRule& r : rules) {
      if (a.name == r.name) rule = &r;
    }
    need(rule != nullptr, "X2",
         subject + " has the attribute " + quoted(a.name) + ", which this draft does not define",
         subject);
    if (rule->kind == AttrKind::Text) {
      check_text(a, subject, subject);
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
                              const std::string& subject) {
  need(info.is_scale, "X6", quoted(name) + " is not a dimension scale", subject);
  const auto label = attrs.find("NAME");
  const std::string given = label == attrs.end() ? std::string() : label->second.as_text();
  need(given == name, "X6",
       "the dimension scale " + quoted(name) + " is labeled " + quoted(given) +
           "; a coordinate variable carries its own name",
       subject);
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
  need(attrs.count("DIMENSION_LIST") == 0, "X6",
       quoted(name) + " is a dimension scale with scales of its own", subject);
  need(attrs.count(kDimIdsAttr) == 0, "X6",
       "the dimension " + quoted(name) + " is not a variable and carries " + kDimIdsAttr,
       subject);
  const auto conflict = dimension_conflict(f_, path, info);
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
  charge(bytes, subject);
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

void Reader::charge(std::size_t bytes, const std::string& subject) {
  need(bytes <= kMaxTotalBytes - bytes_, "X11",
       "the file holds more than " + std::to_string(kMaxTotalBytes) +
           " bytes of values, more than this draft reads",
       subject);
  bytes_ += bytes;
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
  const Attrs attrs = checked(name, raw, {{kKindAttr, AttrKind::Text}}, subject);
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
  const DsetInfo point_info =
      points_part(points, {name}, {sites}, "sites", subject, s.units, s.dimensions);
  s.points = read_all<double>(points, point_info, DType::Float64, subject);
  // The cell IDs mark a collection; any other part without them stays
  // unclaimed and is refused as unknown (X2).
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
  need(n_cells <= kMaxSites && n_boundary <= kMaxSites + 1 && n_entry <= kMaxValues, "X11",
       subject + " has " + std::to_string(n_cells) + " cells, " + std::to_string(n_boundary) +
           " cell offsets and " + std::to_string(n_entry) +
           " cell site references; this draft reads at most " + std::to_string(kMaxSites) +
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
    c.instance_offsets = read_all<std::int64_t>(geometry, g, DType::Int64, subject);
    c.row_offsets = read_all<std::int64_t>(starts, r, DType::Int64, subject);
  } else {
    check_cell_counts(static_cast<std::size_t>(n_cells), static_cast<std::size_t>(n_cells),
                      static_cast<std::size_t>(n_boundary), static_cast<std::size_t>(n_entry),
                      subject);
  }
  c.ids = read_all<std::int64_t>(cells, info, DType::Int64, subject);
  c.types = read_all<std::uint8_t>(types, types_info, DType::UInt8, subject);
  c.offsets = read_all<std::int64_t>(offsets, offsets_info, DType::Int64, subject);
  c.node_ids = read_all<std::int64_t>(nodes, nodes_info, DType::Int64, subject);
  s.cells = std::move(c);
  if (s.changing()) {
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
      checked(name, raw, {{kKindAttr, AttrKind::Text}, {kGroupAttr, AttrKind::Text}}, subject);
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
  check_catalog_counts({instances, n_geometry, n_sites, n_rows, s.dimensions}, subject);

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
  if (unclaimed_.count(cells_of(name)) == 1) read_cells(s, subject);
  return s;
}

Support Reader::read_moving_support(const std::string& name, const std::vector<RawAttr>& raw,
                                    std::size_t rows) {
  const std::string subject = support_path(name);
  const Attrs attrs =
      checked(name, raw, {{kKindAttr, AttrKind::Text}, {kGroupAttr, AttrKind::Text}}, subject);
  Support s;
  s.name = name;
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
  s.site_ids = read_all<std::int64_t>(name, info, DType::Int64, subject);
  s.instance_ids = read_all<std::int64_t>(instances, instance_info, DType::Int64, subject);
  s.points = read_all<double>(points, point_info, DType::Float64, subject);
  s.selectors = read_all<std::int64_t>(selector, selector_info, DType::Int64, subject);
  // Cells name stable site IDs, as on a fixed support.
  if (unclaimed_.count(cells_of(name)) == 1) read_cells(s, subject);
  check_support(s);
  check_support_rows(s, rows);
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
    const DsetInfo info = values(name, H5T_IEEE_F64LE, 1, subject);
    check_coordinate(name, info, attrs, subject);
    need(info.shape[0] <= kMaxAxisLength, "X11",
         subject + " has " + std::to_string(info.shape[0]) +
             " coordinates; this draft reads at most " + std::to_string(kMaxAxisLength),
         subject);
    a.coordinates = read_all<double>(name, info, DType::Float64, subject);
    return a;
  }
  const Attrs attrs =
      checked(name, raw, {{kKindAttr, AttrKind::Text}, {kLabelsAttr, AttrKind::Text}}, subject);
  const auto labels = attrs.find(kLabelsAttr);
  const DsetInfo info = values(name, H5T_STD_I64LE, 1, subject);
  check_coordinate(name, info, attrs, subject);
  const hsize_t n = info.shape[0];
  if (kind == kIndexKind) {
    need(labels == attrs.end(), "X2", subject + " is an index axis and has no labels", subject);
    need(n <= kMaxAxisLength, "X11", subject + " has too many positions", subject);
    a.kind = AxisKind::Index;
    a.length = static_cast<std::size_t>(n);
  } else {
    a.kind = AxisKind::Labels;
    need(labels != attrs.end(), "X2", subject + " is missing its labels", subject);
    need(n <= kMaxLabels, "X11", subject + " has too many labels", subject);
    const std::string joined = labels->second.as_text();
    need(joined.size() <= kMaxLabelsBytes, "X11", subject + " label list is too long", subject);
    a.labels = split_names(joined);
    need(a.labels.size() == n, "X5", subject + " needs one label per position", subject);
  }
  const std::vector<std::int64_t> at = read_all<std::int64_t>(name, info, DType::Int64, subject);
  for (std::size_t k = 0; k < at.size(); ++k) {
    if (at[k] == static_cast<std::int64_t>(k)) continue;
    throw Error("X7",
                subject + ": position " + std::to_string(k) + " holds " +
                    internal::format_i64(at[k]) +
                    "; positions must run from 0 in order",
                subject);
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
                     {kRoundBitsAttr, AttrKind::Int}},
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
                     {kWithRespectToAttr, AttrKind::Text}, {kRoundBitsAttr, AttrKind::Int}},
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
  switch (dtype) {
    case DType::Float32: q.values = read_all<float>(name, info, dtype, subject); break;
    case DType::Int64: q.values = read_all<std::int64_t>(name, info, dtype, subject); break;
    default: q.values = read_all<double>(name, info, DType::Float64, subject); break;
  }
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
  declare_input(q,
                role == attrs.end() ? std::nullopt
                                    : std::optional<std::string>(role->second.as_text()),
                real(kLowerAttr), real(kUpperAttr));
  // Refuse explicit empty text before it could look like an absent part.
  // Resolve relations and vector groups once all quantities are available.
  const auto declaration_text = [&](const char* key) {
    const auto at = attrs.find(key);
    if (at == attrs.end()) return std::string();
    const std::string& given = at->second.as_text();
    need(!given.empty(), "X2",
         subject + ": " + key + " is empty; a quantity that does not declare it has none",
         subject);
    return given;
  };
  q.relation.of = declaration_text(kOfAttr);
  q.relation.statistic = declaration_text(kStatisticAttr);
  q.relation.method = declaration_text(kMethodAttr);
  q.relation.with_respect_to = declaration_text(kWithRespectToAttr);
  q.relation.q = real(kQAttr);
  q.component.vector = declaration_text(kVectorAttr);
  q.component.axis = declaration_text(kComponentAttr);
  return q;
}

Quantity Reader::read_constant(const std::string& name, const std::vector<RawAttr>& raw) {
  const std::string subject = quantity_path(name);
  const Attrs attrs = checked(
      name, raw,
      {{kKindAttr, AttrKind::Text}, {kUnitsAttr, AttrKind::Text}, {kDtypeAttr, AttrKind::Text}},
      subject);
  Quantity q;
  q.name = name;
  q.association = Association::Constant;
  const DType dtype = declared_dtype(attrs, subject);
  const DsetInfo info = values(name, stored_type(dtype), 0, subject);
  // A null dataspace also has no axes, and holds no value.
  need(info.type.scalar_dataspace, "X5",
       subject + " is not an HDF5 scalar dataset; a constant is one value", subject);
  // No dimension: neither a scale nor attached to one, and so no netCDF
  // variable with dimension IDs. It is not counted among the variables
  // that carry them.
  need(!info.is_scale, "X6", subject + " is a dimension scale; a constant has no dimension",
       subject);
  for (const char* machinery : {"CLASS", "NAME", "REFERENCE_LIST", "DIMENSION_LIST", kDimIdAttr,
                                kDimIdsAttr}) {
    need(attrs.count(machinery) == 0, "X6",
         subject + " carries " + quoted(machinery) + "; a constant has no dimension", subject);
  }
  const auto units = attrs.find(kUnitsAttr);
  need(units != attrs.end(), "X9", subject + " has no units", subject);
  q.units = units->second.as_text();
  need(unclaimed_.count(reasons_of(name)) == 0, "X12",
       subject + " is a constant and has a reason plane; a constant misses no value", subject);
  switch (dtype) {
    case DType::Float32: q.values = read_all<float>(name, info, dtype, subject); break;
    case DType::Int64: q.values = read_all<std::int64_t>(name, info, dtype, subject); break;
    default: q.values = read_all<double>(name, info, DType::Float64, subject); break;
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
  check_axes(plane, info, attrs, scales, subject);
  // In memory an empty vector means there was no plane. Reject an
  // explicitly empty plane before that distinction disappears.
  auto reasons = read_all<std::uint8_t>(plane, info, DType::UInt8, subject);
  need(!reasons.empty(), "X12", subject + " has an empty reason plane", subject);
  return reasons;
}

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

  const DsetInfo info = values(name, H5T_STD_I64LE, 2, subject);
  need(info.shape[1] == 2, "X5", subject + " is not pairs x 2", subject);
  need(info.shape[0] <= kMaxSites, "X11", subject + " has more pairs than this draft reads",
       subject);
  const std::string dim = pairs_of(name);
  claim(dim, subject);
  check_dimension(dim, info.shape[0], subject);
  check_axes(name, info, attrs, {dim, kEndDim}, subject);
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

std::vector<std::string> label_categories(const Attrs& attrs, const std::string& subject,
                                          bool required) {
  const auto labels = attrs.find(kLabelsAttr);
  if (labels == attrs.end()) {
    need(!required, "X2", subject + " is missing its " + kLabelsAttr, subject);
    return {};
  }
  const std::string& joined = labels->second.as_text();
  need(joined.size() <= kMaxLabelsBytes, "X11",
       subject + ": " + kLabelsAttr + " is longer than " + std::to_string(kMaxLabelsBytes) +
           " bytes", subject);
  // Absent means raw IDs. An empty dictionary cannot round-trip as absent.
  need(!joined.empty(), "X7", subject + " declares an empty dictionary", subject);
  return split_names(joined);
}

std::vector<std::int64_t> Reader::read_codes(const std::string& name, const Attrs& attrs,
                                              DType dtype, std::size_t count,
                                              const std::string& scale,
                                              const std::string& subject) {
  const bool wide = dtype == DType::Int64;
  const DsetInfo info = values(name, wide ? H5T_STD_I64LE : H5T_STD_I32LE, 1, subject);
  need(info.shape[0] == extent(count), "X5",
       subject + " holds " + std::to_string(info.shape[0]) + " codes for " +
           std::to_string(count) + " positions on " + quoted(scale), subject);
  check_axes(name, info, attrs, {scale}, subject);
  if (wide) return read_all<std::int64_t>(name, info, dtype, subject);

  // The core holds int64 codes. Account for the difference before read_all
  // charges the stored width and allocates the buffer.
  charge(count * (sizeof(std::int64_t) - sizeof(std::int32_t)), subject);
  const auto stored = read_all<std::int32_t>(name, info, dtype, subject);
  return std::vector<std::int64_t>(stored.begin(), stored.end());
}

RowLabel Reader::read_label(const std::string& name, const std::vector<RawAttr>& raw,
                            std::size_t rows) {
  const std::string subject = label_path(name);
  const Attrs attrs = checked(name, raw,
                              {{kKindAttr, AttrKind::Text}, {kRoleAttr, AttrKind::Text},
                               {kLabelsAttr, AttrKind::Text}, {kDtypeAttr, AttrKind::Text}},
                              subject);
  RowLabel l;
  l.name = name;
  const auto role = attrs.find(kRoleAttr);
  need(role != attrs.end(), "X2", subject + " has no " + kRoleAttr + "; a row label has a role",
       subject);
  l.role = role->second.as_text();
  l.categories = label_categories(attrs, subject, true);
  l.dtype = label_dtype(attrs, subject);
  l.codes = read_codes(name, attrs, l.dtype, rows, kRow, subject);
  return l;
}

MeshLabel Reader::read_mesh_label(const std::string& name, const std::string& kind,
                                  const std::vector<RawAttr>& raw, const Study& study) {
  const std::string subject = mesh_label_path(name);
  const Attrs attrs = checked(name, raw,
                              {{kKindAttr, AttrKind::Text}, {kSupportAttr, AttrKind::Text},
                               {kLabelsAttr, AttrKind::Text}, {kDtypeAttr, AttrKind::Text}},
                              subject);
  MeshLabel l;
  l.name = name;
  l.association = kind == kCellLabelKind ? Association::Cell : Association::Node;
  const auto support = attrs.find(kSupportAttr);
  need(support != attrs.end(), "X2",
       subject + " names no " + kSupportAttr + "; a mesh label names the support it labels",
       subject);
  l.support = support->second.as_text();
  l.categories = label_categories(attrs, subject, false);
  l.dtype = label_dtype(attrs, subject);
  const std::size_t count = check_mesh_label_shape(study, l);
  l.codes = read_codes(name, attrs, l.dtype, count, mesh_label_scale(study, l), subject);
  return l;
}

Attrs Reader::root_attributes(bool& is_model) {
  // The marker first: a file without it is not a draft file at all (X1),
  // whatever else it holds.
  need(H5Aexists_by_name(f_.get(), "/", kMarkerAttr, H5P_DEFAULT) > 0, "X1",
       std::string("the file has no ") + kMarkerAttr + " attribute; it is not a " + kDraftFormat +
           " file",
       "");
  const std::vector<RawAttr> root_raw = raw_attributes("/", "the file");
  // What the file holds decides which attributes its root may carry.
  is_model = false;
  for (const RawAttr& a : root_raw) {
    if (a.name != kContentAttr) continue;
    check_text(a, "the file", "the file");
    need(a.value.as_text() == kModelContent, "X2",
         std::string("the file holds ") + quoted(a.value.as_text()) + "; " + kContentAttr +
             " is " + quoted(kModelContent) + " or absent",
         "the file");
    is_model = true;
  }
  const Attrs root = is_model ? checked("/", root_raw,
                                        {{kMarkerAttr, AttrKind::Text},
                                         {kContentAttr, AttrKind::Text},
                                         {kFileIdAttr, AttrKind::Text},
                                         {kRevisionAttr, AttrKind::Int},
                                         {kParentAttr, AttrKind::Int},
                                         {kNoteAttr, AttrKind::Text},
                                         {"title", AttrKind::Text},
                                         {"license", AttrKind::Text},
                                         {"references", AttrKind::Text},
                                         {"source", AttrKind::Text},
                                         {kMarkingAttr, AttrKind::Text}},
                                        "the file")
                              : checked("/", root_raw,
                                        {{kMarkerAttr, AttrKind::Text},
                                         {kFileIdAttr, AttrKind::Text},
                                         {kRevisionAttr, AttrKind::Int},
                                         {kParentAttr, AttrKind::Int},
                                         {kNoteAttr, AttrKind::Text},
                                         {"title", AttrKind::Text},
                                         {"license", AttrKind::Text},
                                         {"references", AttrKind::Text},
                                         {"source", AttrKind::Text},
                                         {kMarkingAttr, AttrKind::Text},
                                         {kGeneralisationGroupAttr, AttrKind::Text},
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
  return root;
}

Content Reader::root_members(bool is_model) {
  // Only a typed model and a prediction have an operation group. Their
  // other root members are the declarations that any study holds.
  bool operations = false;
  H5G_info_t group;
  need(H5Gget_info(f_.get(), &group) >= 0, "X2", "cannot list the root group", "");
  need(group.nlinks <= kMaxRootLinks, "X11",
       "the root holds " + std::to_string(group.nlinks) + " links; this draft reads at most " +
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
  if (!is_model) {
    bindings_ = operations;
    return Content::Study;
  }
  return operations ? Content::Contract : Content::Model;
}

Attrs Reader::read_root(Content want) {
  bool is_model = false;
  const Attrs root = root_attributes(is_model);
  need(!is_model || want != Content::Study, "M1",
       "the file holds a model, not a study; it is opened as a model", "the file");
  need(is_model || want == Content::Study, "M1",
       "the file holds a study, not a model; it is opened as a study", "the file");
  const Content held = root_members(is_model);
  need(held != Content::Contract || want == Content::Contract, "M6",
       "a model with named operations needs the model contract reader", kOperations);
  need(held == Content::Contract || want != Content::Contract, "M6",
       "a field model with a byte payload needs the field model reader", kOperations);
  return root;
}

ReaderKind Reader::identify() {
  bool is_model = false;
  const Attrs root = root_attributes(is_model);
  const Content held = root_members(is_model);
  const Metadata metadata = read_metadata(root);
  check_metadata(metadata);
  if (is_model) require_model_identity(metadata);

  // Check the members that distinguish the layouts by name. Their
  // dimensions, storage and values are for the selected reader.
  if (held == Content::Model) {
    need(!unclaimed_.count(kRow), "M6",
         "a field model has no row dataset and a contract needs gamut_operators", kOperations);
    claim(kPayload, kPayloadPath);
    claim(kPayloadDim, kPayloadPath);
    return ReaderKind::FieldModel;
  }
  const bool payload = unclaimed_.count(kPayload) || unclaimed_.count(kPayloadDim);
  if (held == Content::Contract) {
    need(!payload, "M6", "a contract cannot also hold a field model payload", kPayloadPath);
    claim(kRow, kRow);
    return ReaderKind::Contract;
  }
  need(!payload, "X2", "a study cannot hold a model payload", "the file");
  read_attribution(root);
  claim(kRow, kRow);
  return ReaderKind::Study;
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
      check_text(a, quoted(name), name);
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
  need(!coordinate_scales_.empty(), "X2",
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
  std::size_t sources = 0, ports = 0;
  for (const char* key : {kModelIdAttr, kModelRevisionAttr, kQueryIdAttr, kQueryRevisionAttr}) {
    sources += root.count(key);
  }
  for (const char* key : {kOperatorAttr, kInputAttr, kOutputAttr}) ports += root.count(key);
  if (sources + ports == 0 && !bindings_) return std::nullopt;
  // Bindings stand only beside both sources, and never beside the
  // one-field form's operator and quantities.
  need(sources == 4 && ports == (bindings_ ? 0u : 3u), "X2",
       "the file carries part of a prediction's attribution; it carries all of it or none",
       "attribution");
  Attribution a;
  a.model_id = root.at(kModelIdAttr).as_text();
  a.model_revision = root.at(kModelRevisionAttr).as_int();
  a.query_id = root.at(kQueryIdAttr).as_text();
  a.query_revision = root.at(kQueryRevisionAttr).as_int();
  if (bindings_) return a;
  a.op = root.at(kOperatorAttr).as_text();
  a.input = root.at(kInputAttr).as_text();
  a.output = root.at(kOutputAttr).as_text();
  return a;
}

Study Reader::read() {
  Study s = read_layout(read_root(Content::Study));
  validate(s);
  return s;
}

Study Reader::read_layout(const Attrs& root) {
  Study study;
  study.metadata = read_metadata(root);
  study.attribution = read_attribution(root);
  if (bindings_) study.attribution->operations = read_bindings();
  // As stored, an empty one included; validation decides what it names.
  const auto group = root.find(kGeneralisationGroupAttr);
  if (group != root.end()) study.generalisation_group = group->second.as_text();

  study.rows = read_rows();

  std::vector<Named> supports, axes, quantities, correspondences, labels, mesh_labels;
  for (Named& n : named_objects()) {
    if (n.kind == kSupportKind || n.kind == kChangingKind || n.kind == kMovingKind) {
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
    } else {
      throw Error("X2", quoted(n.name) + " is of the kind " + quoted(n.kind) +
                            ", which this draft does not define in a study", n.name);
    }
  }
  need(supports.size() <= kMaxSupports && axes.size() <= kMaxAxes &&
           quantities.size() <= kMaxQuantities && correspondences.size() <= kMaxCorrespondences &&
           labels.size() <= kMaxRowLabels,
       "X11",
       "the file holds more supports, axes, quantities, correspondences or row labels than this "
       "draft reads",
       "");
  need(mesh_labels.size() <= kMaxMeshLabels, "X11",
       "the file holds " + std::to_string(mesh_labels.size()) +
           " mesh labels; this draft reads at most " + std::to_string(kMaxMeshLabels),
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
  for (const Named& l : labels) {
    study.labels.push_back(read_label(l.name, l.raw, study.rows.size()));
  }
  for (const Named& l : mesh_labels) {
    study.mesh_labels.push_back(read_mesh_label(l.name, l.kind, l.raw, study));
  }

  need(unclaimed_.empty(), "X2",
       unclaimed_.empty() ? std::string()
                          : "the file holds " + quoted(*unclaimed_.begin()) +
                                ", which this draft does not define",
       "");
  check_dimension_ids();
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
  for (const auto& member : operation_groups(f_, parent, kMaxOperations)) {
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
    check_text(a, path, path);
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
  std::size_t data_bytes = 0;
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
    op.numbers = read_operation_data(f_, path + "/data", data_bytes);
  });
  validate_contract(c);
  return c;
}

void Reader::read_operator(Model& m) {
  const std::string subject = kPayloadPath;
  claim(kPayload, subject);
  const Attrs attrs = attributes(kPayload,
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
  need(text_of(kKindAttr) == kPayloadKind, "X2",
       quoted(kPayload) + " is not marked as the payload of the model", subject);
  // The identity's form only: no identity is recognized or refused for
  // what it names.
  m.op = text_of(kOperatorAttr);
  check_operator(m.op, "M2", kOperatorPath);
  m.input = Port{text_of(kInputAttr), text_of(kInputUnitsAttr), text_of(kInputSupportAttr)};
  m.output = Port{text_of(kOutputAttr), text_of(kOutputUnitsAttr), text_of(kOutputSupportAttr)};
  const Support* in = m.find_support(m.input.support);
  const Support* out = m.find_support(m.output.support);
  need(in != nullptr && out != nullptr, "X3",
       "the model's ports name a support the model does not hold", kOperatorPath);
  need(in != out, "M3",
       "the input and the output are both on " + quoted(m.input.support) +
           "; a model's ports are on two distinct supports",
       kOperatorPath);

  // The length is the payload's own dimension, decided before anything is
  // sized or read; the bytes are never interpreted.
  claim(kPayloadDim, subject);
  const hsize_t n = dimension(kPayloadDim, nullptr, subject);
  need(n >= 1, "M4", subject + " holds no bytes; a model's payload holds one or more", subject);
  need(n <= kMaxPayloadBytes, "X11",
       subject + " holds " + std::to_string(n) + " bytes; this draft reads at most " +
           std::to_string(kMaxPayloadBytes),
       subject);
  const DsetInfo info = values(kPayload, H5T_STD_U8LE, 1, subject);
  need(info.shape[0] == n, "X5",
       quoted(kPayload) + " holds " + std::to_string(info.shape[0]) + " bytes and its dimension " +
           quoted(kPayloadDim) + " is of length " + std::to_string(n),
       subject);
  check_axes(kPayload, info, attrs, {kPayloadDim}, subject);
  m.payload = read_all<std::uint8_t>(kPayload, info, DType::UInt8, subject);
}

Model Reader::read_model() {
  const Attrs root = read_root(Content::Model);
  Model m;
  m.metadata = read_metadata(root);

  // A model names only its supports; its payload is layout. It has no
  // rows, quantities or correspondences.
  std::vector<Named> supports;
  for (Named& n : named_objects()) {
    // Refused as validate_model refuses it, before any of it is read: a
    // port's sites have one position each.
    need(n.kind != kMovingKind, "M3",
         quoted(n.name) + " is a moving support; a model's ports are on fixed supports",
         n.name);
    need(n.kind == kSupportKind, "X2",
         quoted(n.name) + " is of the kind " + quoted(n.kind) +
             "; a model holds its supports and its payload only",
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
  check_dimension_ids();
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

// Whether the root carries the attribute `name`, which is neither read nor
// decided here; a root whose attributes cannot be listed is refused (X2).
bool root_has(const File& f, const char* name) {
  const htri_t present = H5Aexists_by_name(f.get(), "/", name, H5P_DEFAULT);
  need(present >= 0, "X2", std::string("cannot look for the root attribute ") + quoted(name),
       "");
  return present > 0;
}

}  // namespace

ReaderKind identify(const std::string& path) {
  File f = Reader::open(path);
  const bool original = root_has(f, kOriginalFormatAttr);
  const bool draft = root_has(f, kMarkerAttr);
  need(!(original && draft), "X1", "the file declares both format and gamut_draft", "");
  need(original || draft, "X1", "the file declares neither format nor gamut_draft", "");
  if (draft) return Reader(std::move(f)).identify();
  // The root alone, as every gamut/1 open loads it: the format (E1) and the
  // marking notice; then the kind, as gamut/1 validation decides it (E1).
  const internal::Schema root = internal::load_root(f, path);
  need(root.kind == "data" || root.kind == "model", "E1",
       "kind must be data or model, and is \"" + root.kind + "\"", "");
  return root.kind == "data" ? ReaderKind::LegacyData : ReaderKind::LegacyModel;
}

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

void write_fresh(const Contract& c, const std::string& path) {
  validate_contract(c);
  write_new(path, [&](File& f) { write_contract_layout(f, c); });
}

Contract read_contract(const std::string& path) { return Reader(path).read_contract(); }

}  // namespace exchange
}  // namespace gamut_core
