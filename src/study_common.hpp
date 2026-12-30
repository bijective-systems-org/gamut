// What reading and writing a study of either format share (gamut/study.h).
// Internal.
#ifndef GAMUT_CORE_STUDY_COMMON_HPP
#define GAMUT_CORE_STUDY_COMMON_HPP

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include "capi_common.hpp"
#include "gamut/study.h"
#include "types.hpp"

namespace gamut_core {
namespace internal {

// What a call of one format says, in the words of these calls: "quantity/p" is
// p, and a support and its sites are a mesh and its points.
inline std::string plain(std::string s) {
  static const std::pair<const char*, const char*> words[] = {
      {"quantity/", ""}, {"support/", ""}, {"node_fields/", ""}, {"cell_fields/", ""}, {"axis/", ""},
      {"frame/", ""},
      {"site IDs", "point IDs"}, {"site ID", "point ID"}, {"supports", "meshes"}, {"support", "mesh"},
      {"sites", "points"}, {"instance ID", "shape ID"}, {"instances", "shapes"}};
  for (const auto& [from, to] : words) {
    const std::size_t n = std::string(from).size();
    for (std::size_t at = s.find(from); at != std::string::npos; at = s.find(from, at)) {
      // Whole words outside quotes and paths, so that nothing a user named is changed.
      const auto letter = [&](std::size_t i) {
        return i < s.size() && (std::isalnum(static_cast<unsigned char>(s[i])) || std::strchr("_\"/\\-.", s[i]) != nullptr);
      };
      const bool path = from[n - 1] == '/';
      const bool quoted = std::count(s.begin(), s.begin() + static_cast<std::ptrdiff_t>(at), '"') % 2 == 1;
      if (quoted || (at > 0 && letter(at - 1)) || (!path && letter(at + n))) {
        at += n;
        continue;
      }
      s.replace(at, n, to);
      at += std::string(to).size();
    }
  }
  return s;
}

// Calls a function of the C interface: call([&](gamut_error* e) { return
// gamut_names(f, "labels", &out, e); }). What it refuses is thrown.
template <class F>
void call(F f) {
  gamut_error e;
  if (f(&e) != 0) throw Error(e.rule, plain(e.message), e.path);
}

inline void require(bool ok, const std::string& message, const std::string& path = {}) {
  if (!ok) throw Error("", message, path);
}

// The same for a check in a loop over values: the message is only made when it is needed.
template <class Message>
auto require(bool ok, Message message, const std::string& path = {}) -> decltype(std::string(message()), void()) {
  if (!ok) throw Error("", message(), path);
}

inline std::string given(const char* s) { return s == nullptr ? std::string() : std::string(s); }

// "a, b and c", or with another last word.
inline std::string listed(const std::vector<std::string>& items, const char* last = "and") {
  std::string out;
  for (std::size_t i = 0; i < items.size(); ++i) {
    if (i > 0) out += i + 1 == items.size() && last[0] != ',' ? std::string(" ") + last + " " : ", ";
    out += items[i];
  }
  return out;
}

// A field of one row that was read from a study, kept by its name and what it holds.  A run whose mesh
// brings the same values under that name has them from there, which add_run says.
void field_was_read(const std::string& name, const void* values, std::size_t bytes, const std::string& from);
// Where such a field came from, "row 0 of a.gamut", or "".
std::string field_read_from(const std::string& name, const std::vector<unsigned char>& values);

// The place that a caller names: "node", "cell", or "point", which is "node".
inline std::string place_in(const std::string& where) {
  if (where == "node" || where == "point") return "node";
  require(where == "cell", "values are at \"node\" or \"cell\", not \"" + where + "\"");
  return where;
}

inline void count_from(std::int64_t& first, int asked) {
  require(asked == 0 || asked == 1, "positions are counted from 0 or 1, not " + std::to_string(asked));
  first = asked;
}

// Runs one call of the interface, under the library's lock.
template <class F>
int guarded(gamut_error* err, F f) {
  try {
    const Lock lock(hdf5_mutex());
    clear(err);
    f();
    return 0;
  } catch (...) {
    return fail(err);
  }
}

// The one mesh of a gamut/1 study, which its file gives no name.
const char kOneMesh[] = "mesh";

}  // namespace internal
}  // namespace gamut_core

#endif  // GAMUT_CORE_STUDY_COMMON_HPP
