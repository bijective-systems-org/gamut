// A new revision of a gamut-draft/2 study (experimental/exchange/SPEC.md
// section 6): an identified base study and a batch of further rows composed
// into a new file. Internal; the C interface is include/gamut/exchange.h.
#ifndef GAMUT_EXCHANGE_REVISION_HPP
#define GAMUT_EXCHANGE_REVISION_HPP

#include <cstddef>
#include <cstdint>
#include <string>

#include "study.hpp"

namespace gamut_core {
namespace exchange {

// The study revision `revision` holds: base's rows, then batch's, under
// base's identity, note and marking, with base.revision as its parent.
// Throws gamut_core::Error (an R or X rule) when the two do not compose;
// the combined counts are checked against the limits before anything is
// sized for them. Neither input changes.
Study compose_revision(const Study& base, const Study& batch, std::int64_t revision);

// Writes `next` to a new file at `path`: staged under a fresh name beside
// it, read back and compared, flushed, then given `path` in one step that
// never replaces an existing file. Before that step a failure throws and
// leaves nothing at `path`. After it the revision is published and nothing
// throws or allocates: what could not be tidied (the staged name, the
// folder's flush) is written to `note`, at most `size` bytes with its NUL,
// and `note` is empty when there is nothing. `note` may be null.
void publish_revision(const Study& next, const std::string& path, char* note, std::size_t size);

// The tidying after publication: removes the staged name and asks the
// system to write `folder` to disk, writing what failed to `note` as
// publish_revision does. Never throws or allocates. On Windows the move
// took the staged name and wrote through, and `note` is left empty.
void tidy_published(const char* staged, const char* folder, char* note,
                    std::size_t size) noexcept;

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_REVISION_HPP
