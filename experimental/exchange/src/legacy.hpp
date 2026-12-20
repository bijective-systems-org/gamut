// A read-only inventory of a gamut/1 file and its exact forward mapping to
// a gamut-draft/2 study. Internal. The caller holds the core's HDF5 lock.
//
// A shared mesh with fixed float64 coordinates becomes the fixed support
// kLegacySupport. Its site IDs are the zero-based node positions, in order:
// they claim no correspondence with any other support or file. Its cells, if
// it has any, become the support's cells: each cell's ID is its zero-based
// position, and its type and ordered node numbers are kept exactly, the node
// numbers as site IDs.
//
// A shared mesh whose stored float64 coordinates change per run or per
// group becomes the moving support kLegacySupport instead, with the same
// site IDs, cells and mesh labels. Only positions vary. Its catalog holds
// the stored instances in stored order, positions bit for bit; float32 or
// computed coordinates are never mapped. Per run, instance r belongs to row
// r: its ID is that row's ID and its selector r. Per group:<label>, the
// support links that group label; the selectors are /mesh/row_instance
// exactly (mapped, never a quantity), and an instance's ID is the code of
// the category that first takes it. A row ID, a code, a catalog position and
// an instance ID stay distinct even where two of them coincide. Zero rows
// give an empty catalog. Restoration hands each stored instance back to the
// gamut/1 writer once, by row or by category, which numbers them again by
// first appearance.
//
// A changing mesh, per run or per group, becomes the changing support
// kLegacySupport, its instances numbered and selected as a moving mesh's.
// Its catalog keeps the stored instances in stored order: instance_nodes
// as the geometry offsets, float64 positions bit for bit and, with cells,
// instance_cells as the cell geometry offsets and the cell types, offsets
// and connectivity as stored. Each site and cell ID is its zero-based
// position within its own instance, so the stored local node numbers are
// the cells' site IDs; nothing is rebased. No instance relates to another,
// whatever their IDs, nodes or cells. Each row's start in the node or cell
// values, with its value dimension's length last, becomes a row offset and
// must equal the one its selector derives. Fields keep their packed values
// and labels one code per stored site or cell, unused instances included.
// What the gamut/1 writer cannot write again is blocked: an instance per
// run other than one per row, an instance without nodes, cells in some
// instances only, cells of an empty catalog without a cell field or label
// to declare them, or a support_id, which a changing mesh never has.
//
// Node fields follow site order and cell fields follow cell order. Both
// retain their units, type, missing values and relationships.
// A field's `vector` and `axis` become its Component, exactly; each component
// stays its own named quantity, and a vector may hold only some directions.
// A declaration missing either half, holding an empty string, naming an axis
// the mesh lacks or a vector name the draft refuses blocks that field. The
// axis of a derivative with respect to coordinates is never a component's.
// Node and cell labels become site and cell labels of the support: one code
// per position, held once whatever the rows, exact at their stored int32 or
// int64 width, with the label's same-named category table whole and in order
// when it has one. Any other table reference is refused, never dropped.
// Each attribute of /notes becomes the study's keyed note of the same key,
// type and value, apart from its marking and description whatever the key:
// a scalar of exactly little-endian int64 or IEEE float64, or fixed-length
// NUL-padded UTF-8 text of exactly its bytes, one NUL for empty text, as
// the gamut/1 writer stores them. Another encoding, an empty notes group,
// a child object or a set beyond the draft's limits blocks migration.
// A floating result keeps its declared BitRound precision if the count
// fits its type. The migration never rounds the stored values.
#ifndef GAMUT_EXCHANGE_LEGACY_HPP
#define GAMUT_EXCHANGE_LEGACY_HPP

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "study.hpp"

namespace gamut_core {
namespace exchange {

// The name of the support a legacy mesh becomes.
const char kLegacySupport[] = "mesh";

// One link, object or attribute of the file. `path` is the absolute HDF5
// path ("/" for the root); `attribute` names an attribute of that object, or
// is empty for the object itself. `status` is one of:
//   "preserved"  carried into the study exactly (row IDs, values, units,
//                a non-empty portion_marking, a public note);
//   "mapped"     represented by the draft's own layout instead (format and
//                kind, role, dimension-scale machinery, an empty marking);
//   "source"     file_id, writer and created, kept for restoration;
//   "blocked"    not carried; `detail` says why.
// `detail` never quotes a value or an attribute's contents.
struct LegacyItem {
  std::string path;
  std::string attribute;
  std::string status;
  std::string detail;
};

// Every item of a valid file, or the refusals of an invalid one. `study` is
// present only when no item is blocked and the projected study passed the
// draft's validation. The study has no identity. The last members belong to
// the original, verbatim, once it passes gamut/1 validation. `support_id` is
// its mesh's digest, empty without a shared mesh, which gamut/1 validation found
// equal to the digest of the node count, then the cells of a mesh with
// cells or the coordinates of a fixed point cloud. The gamut/1 writer
// reproduces it from the support. For each BitRound declaration,
// `round_widths` records the original attribute type by quantity name.
struct LegacyPlan {
  std::vector<LegacyItem> items;
  std::optional<Study> study;
  std::string file_id, writer, created, support_id;
  std::map<std::string, DType> round_widths;
};

// Inspects the gamut/1 file at `path` without writing anything. Never throws
// for a property of the file: what cannot be read or mapped is a blocked
// item.
LegacyPlan inspect_legacy(const std::string& path);

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_LEGACY_HPP
