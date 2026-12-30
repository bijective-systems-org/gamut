// Copies between files: every row goes through the
// writer, so a copy meets every rule a writer checks.
#ifndef GAMUT_CORE_COPY_HPP
#define GAMUT_CORE_COPY_HPP

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "types.hpp"

namespace gamut_core {
namespace exchange { struct Stated; }
namespace internal {

// The rows of `src` added to `dst`. In gamut/2 one new revision keeps
// each row's ID. In gamut/1, new ids continue
// dst's; tables merge by name. Both need the same declarations (bounds may
// differ), the same mesh and, for members in both, the same geometry.
// If either names a model file in evaluated_from, both must name the same one.
// Everything is checked before the first row is written. Returns the rows
// added.  A marked source whose marking is not dst's is refused (E27)
// unless `marking` states the result's, which dst then carries (spec
// section 11.5).
std::int64_t append_file(const std::string& dst, const std::string& src,
                         const std::optional<std::string>& marking = std::nullopt);

// append_file for several sources in order, all or none, in one session.
// An error about one source names it. A gamut/2 destination defaults
// to requiring identical markings unless the caller chooses one.
std::int64_t append_files(const std::string& dst, const std::vector<std::string>& srcs,
                          const std::optional<std::string>& marking = std::nullopt);
std::int64_t append_files_with(const std::string& dst, const std::vector<std::string>& srcs,
                               const exchange::Stated& choices, bool strict = false,
                               std::vector<std::string>* remarks = nullptr);

// The marking checks of append (spec section 11.5), for rows from a file or
// from elsewhere: with `stated`, that it is a marking the file can carry
// (not empty, UTF-8, within portion_marking's size); without, a refusal
// (E27) of rows marked `rows_marking` (empty: none) for a file marked
// `file_marking`.
void check_marking(const std::string& file_marking, const std::string& rows_marking,
                   const std::optional<std::string>& stated = std::nullopt);

// The selected rows of `src` as a new file `dst`: ids kept, every table
// whole, a changing mesh's instances reduced to those the rows use.
// /private is copied whole or, when it holds anything but private records
// without attributes, refused before dst is made.
void extract_file(const std::string& src, const std::string& dst, const Selection& rows);

// `src` rewritten as `dst` with the default layout (chunks, compression);
// its identity (file_id, created) is kept.
void write_copy_file(const std::string& src, const std::string& dst);

}  // namespace internal
}  // namespace gamut_core

#endif  // GAMUT_CORE_COPY_HPP
