// A new revision of a gamut-draft/2 study (experimental/exchange/SPEC.md
// section 6): an identified base study and a batch of further rows composed
// into the study a new file holds; publish.hpp writes it. Internal; the C
// interface is include/gamut/exchange.h.
#ifndef GAMUT_EXCHANGE_REVISION_HPP
#define GAMUT_EXCHANGE_REVISION_HPP

#include <cstdint>

#include "study.hpp"

namespace gamut_core {
namespace exchange {

// The study revision `revision` holds: base's rows, then batch's, under
// base's identity, note and marking, with base.revision as its parent. A
// changing support's catalog is the base's, then the batch's instances the
// base lacks in the batch's order; an instance in both has the same sites by
// ID, and the batch's selections are translated by instance ID. A fixed
// support keeps the base's site and cell order; the batch's node values
// follow it by site ID and its cell values by cell ID, two maps that never
// stand in for each other, each value with its fixed-axis block and codes.
// A mesh label is kept as the base holds it, never appended to; the batch's
// must give the same code at each site or cell ID, found by the same maps.
// Throws gamut_core::Error (an R or X rule) when the two do not compose;
// the combined counts are checked against the limits before anything is
// sized for them. Neither input changes.
Study compose_revision(const Study& base, const Study& batch, std::int64_t revision);

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_REVISION_HPP
