// The version marker of a gamut/2 file (SPEC.md 1.2). Internal.
#ifndef GAMUT_EXCHANGE_MARKER_HPP
#define GAMUT_EXCHANGE_MARKER_HPP

#include <string>

#include "h5.hpp"
#include "study.hpp"

namespace gamut_core {
namespace exchange {

// Every marker begins so. What follows it in this version is
// "<major>.<minor>_OR_LATER".
const char kMarkerPrefix[] = "NEEDS_GAMUT_";
// Why a file that this library writes is marked.
const char kMarkerText[] = "compressed and checksummed storage";

// The version as people write it, "3.1".
std::string version_text(Version version);
// The root attribute that marks a file of `version`, not 3.0.
std::string marker_name(Version version);

// The version whose rules the file at hand follows, from its marker alone:
// 3.0 without one. Refuses a file that needs a later version than this
// library knows, with what it says about itself (V1), and a version that
// never was (X2). The marker's own text is checked with the root's other
// attributes.
Version version_of(const internal::File& f);

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_MARKER_HPP
