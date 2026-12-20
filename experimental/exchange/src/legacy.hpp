// A read-only inventory of a gamut/1 file and its exact forward mapping to
// a gamut-draft/2 study. Internal. The caller holds the core's HDF5 lock.
//
// A shared mesh with fixed float64 coordinates becomes the fixed support
// kLegacySupport. Its site IDs are the zero-based node positions, in order:
// they claim no correspondence with any other support or file. Its cells, if
// it has any, become the support's cells: each cell's ID is its zero-based
// position, and its type and ordered node numbers are kept exactly, the node
// numbers as site IDs. Node fields follow site order and cell fields follow
// cell order. Both retain their units, type, missing values and relationships.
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
// its mesh's digest, empty without a mesh, which gamut/1 validation found
// equal to the digest of the node count and either the coordinates or, for
// a mesh with cells, the cells. A gamut/1 writer given the study's support
// reproduces it. For each BitRound declaration, `round_widths` records
// the original attribute type (int32 or int64) by quantity name.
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
