// A read-only inventory of a gamut/1 file and its exact forward mapping to
// a gamut-draft/2 study, for the one shape mapped so far: a plain table of
// float32 or float64 scalar results. Internal; the caller holds the core's HDF5 lock.
#ifndef GAMUT_EXCHANGE_LEGACY_HPP
#define GAMUT_EXCHANGE_LEGACY_HPP

#include <optional>
#include <string>
#include <vector>

#include "study.hpp"

namespace gamut_core {
namespace exchange {

// One link, object or attribute of the file. `path` is the absolute HDF5
// path ("/" for the root); `attribute` names an attribute of that object, or
// is empty for the object itself. `status` is one of:
//   "preserved"  carried into the study exactly (row IDs, values, units,
//                a non-empty portion_marking);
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
// draft's validation. The study has no identity. The last three members
// belong to the original, verbatim, once it passes gamut/1 validation.
struct LegacyPlan {
  std::vector<LegacyItem> items;
  std::optional<Study> study;
  std::string file_id, writer, created;
};

// Inspects the gamut/1 file at `path` without writing anything. Never throws
// for a property of the file: what cannot be read or mapped is a blocked
// item.
LegacyPlan inspect_legacy(const std::string& path);

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_LEGACY_HPP
