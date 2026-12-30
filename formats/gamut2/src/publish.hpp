// Publishing a new gamut/2 file (formats/gamut2/SPEC.md
// section 6.3), the one way every C call writes a study or a model.
// Internal; the C interface is include/gamut/exchange.h.
#ifndef GAMUT_EXCHANGE_PUBLISH_HPP
#define GAMUT_EXCHANGE_PUBLISH_HPP

#include <cstddef>
#include <functional>
#include <string>

#include "storage.hpp"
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
void publish_study(const Study& study, const std::string& path, char* note, std::size_t size,
                   const WriteOptions& options = {});

// `study` as a new file of `version` holds it: with a new version id in a
// marked file, and without version ids in an unmarked one, which has none.
// Refuses what the version cannot hold, naming it.
Study prepared(Study study, Version version);

// Allocate the identity of a new version before publication, so a writer
// can record exactly which version it is about to make visible.
void assign_new_version(Metadata& m);

// The same publication sequence for a different file encoding. The
// writer must create exclusively and remove its own incomplete file on
// failure. The reader compares the closed file with the requested data.
// `begun`: the staged file when it exists already; write then finishes it.
void publish_checked(const std::string& path, char* note, std::size_t size,
                     const std::function<void(const std::string&)>& write,
                     const std::function<bool(const std::string&)>& matches,
                     const std::string& begun = std::string());
// The same content, whatever file it is in: version ids are not compared.
bool same_study(const Study& a, const Study& b);

// Publishes the study that `spool` was begun for at the spool's path: writes
// what is not in its file yet, and otherwise as publish_study. Until then an
// occupied path leaves the study as it is; another failure removes the staged
// file with the values in it.
class Spool;   // spool.hpp
void publish_spooled(const Study& study, Spool& spool, char* note, std::size_t size);
// A free name beside `path`, which nothing occupies, for a file on its way
// there.
std::string new_staging_name(const std::string& path);
// The same without asking whether `path` is free.
std::string further_staging_name(const std::string& path);
// Whether two paths of files that need not exist name the same place.
bool same_path(const std::string& a, const std::string& b);

// The tidying after publication: removes the staged name, unless it is null
// because the file moved and left none, and asks the
// system to write `folder` to disk, writing what failed to `note` as the
// publishers do. Never throws or allocates. On Windows the move took the
// staged name and wrote through, and `note` is left empty.
void tidy_published(const char* staged, const char* folder, char* note,
                    std::size_t size) noexcept;

// What a file for Gamut 3.0 leaves out of `study` that it says, one line for
// a person, or "" when nothing. `model`: it is the layout of one, whose
// operations say what a result is, as those of a prediction do.
std::string left_out(const Study& study, Version version, bool model = false);

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_PUBLISH_HPP
