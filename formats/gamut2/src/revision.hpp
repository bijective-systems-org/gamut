// A new revision of a gamut/2 study (formats/gamut2/SPEC.md
// section 6): an identified base study and a batch of further rows composed
// into the study a new file holds; publish.hpp writes it. Internal; the C
// interface is include/gamut/exchange.h.
#ifndef GAMUT_EXCHANGE_REVISION_HPP
#define GAMUT_EXCHANGE_REVISION_HPP

#include <cstdint>
#include <optional>

#include "study.hpp"

namespace gamut_core {
namespace exchange {

// Both ways of appending rows advance the base by one revision.
std::int64_t next_revision(const Metadata& base);

// The study revision `revision` holds: base's rows, then batch's, under
// base's identity, note and marking, with base.revision as its parent. A
// moving or changing support keeps the base catalog and adds new instances
// in batch order. Match each shared instance by ID and its positions by
// site ID. Translate each selector by instance ID. Fixed and moving
// supports keep the base's site and cell order. The batch's node values
// follow it by site ID and its cell values by cell ID, two maps that never
// stand in for each other, each value with its fixed-axis block and codes.
// Changing supports match both sites and cells within each shared
// instance. Mesh labels must agree under the same maps. Append codes
// only for sites and cells of new instances on changing supports.
// Throws gamut_core::Error (an R or X rule) when the two do not compose;
// the combined counts are checked against the limits before anything is
// sized for them. Neither input changes.
// Held to the limits of `version`, or to the base's where that is later.
// `told` gets what a person should know of a revision that was made. `stated`: the texts about
// the file that the caller gives, needed where the two say different things.
// A number starts a revision. nullopt adds another batch to that same
// unpublished revision, without making an ancestor of an intermediate study.
Study compose_revision(const Study& base, const Study& batch, std::optional<std::int64_t> revision,
                       Version version = Version::V3_0,
                       std::vector<std::string>* told = nullptr, const Stated& stated = {});

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_REVISION_HPP
