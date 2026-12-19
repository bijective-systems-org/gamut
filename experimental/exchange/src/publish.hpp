// Publishing a new gamut-draft/2 file (experimental/exchange/SPEC.md
// section 6.3), the one way every C call writes a study or a model.
// Internal; the C interface is include/gamut/exchange.h.
#ifndef GAMUT_EXCHANGE_PUBLISH_HPP
#define GAMUT_EXCHANGE_PUBLISH_HPP

#include <cstddef>
#include <string>

#include "model.hpp"
#include "study.hpp"

namespace gamut_core {
namespace exchange {

// After argument checks, validate the content before checking for an
// occupied destination. Write beside `path`, read back, compare and flush.
// One step takes `path` without replacing an existing file. Before that
// step a failure throws and publishes nothing from this call.
// After it the file is published and nothing throws or allocates: what
// could not be tidied (the staged name, the folder's flush) is written to
// `note`, at most `size` bytes with its NUL, and `note` is empty when there
// is nothing. `note` may be null.
void publish_study(const Study& study, const std::string& path, char* note, std::size_t size);
void publish_model(const Model& model, const std::string& path, char* note, std::size_t size);

// The tidying after publication: removes the staged name and asks the
// system to write `folder` to disk, writing what failed to `note` as the
// publishers do. Never throws or allocates. On Windows the move took the
// staged name and wrote through, and `note` is left empty.
void tidy_published(const char* staged, const char* folder, char* note,
                    std::size_t size) noexcept;

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_PUBLISH_HPP
