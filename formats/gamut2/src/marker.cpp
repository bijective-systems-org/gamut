#include "marker.hpp"

#include <hdf5.h>

#include <cstring>
#include <exception>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "names.hpp"

namespace gamut_core {
namespace exchange {

namespace {

const char kMarkerSuffix[] = "_OR_LATER";
const std::size_t kPrefixBytes = sizeof kMarkerPrefix - 1;

// The names that begin as a marker does. HDF5 calls this and must never see
// an exception.
struct Markers {
  std::vector<std::string> names;
  std::exception_ptr error;
};

herr_t collect(hid_t, const char* name, const H5A_info_t*, void* data) noexcept {
  auto& found = *static_cast<Markers*>(data);
  try {
    if (std::strncmp(name, kMarkerPrefix, kPrefixBytes) == 0) found.names.emplace_back(name);
    // Two already say what a reader needs to know.
    return found.names.size() > 1 ? 1 : 0;
  } catch (...) {
    found.error = std::current_exception();
    return 1;
  }
}

// 1 to 4 decimal digits from `at` on, without a leading zero; `at` moves
// past them.
std::optional<int> number(const std::string& s, std::size_t& at) {
  const std::size_t first = at;
  int n = 0;
  while (at < s.size() && s[at] >= '0' && s[at] <= '9' && at - first < 5) n = 10 * n + (s[at++] - '0');
  const std::size_t digits = at - first;
  if (digits == 0 || digits > 4 || (digits > 1 && s[first] == '0')) return std::nullopt;
  return n;
}

// The version a marker names, or none for a name of any other form.
std::optional<std::pair<int, int>> parsed(const std::string& name) {
  std::size_t at = kPrefixBytes;
  const std::optional<int> major = number(name, at);
  if (!major || at >= name.size() || name[at] != '.') return std::nullopt;
  ++at;
  const std::optional<int> minor = number(name, at);
  if (!minor || name.compare(at, std::string::npos, kMarkerSuffix) != 0) return std::nullopt;
  return std::make_pair(*major, *minor);
}

std::pair<int, int> numbers(Version version) {
  return std::make_pair(3, version == Version::V3_0 ? 0 : 1);
}

// What the file says about itself, fit to show: its control characters
// escaped, and cut when long.
std::string shown(const std::string& given) {
  const std::size_t most = 200;
  std::string out;
  for (const char raw : given) {
    const auto c = static_cast<unsigned char>(raw);
    if (c >= 0x20 && c < 0x7F) {
      out += raw;
    } else {
      static const char kHex[] = "0123456789abcdef";
      out += "\\x";
      out += kHex[c >> 4];
      out += kHex[c & 15];
    }
    if (out.size() >= most) return out + "...";
  }
  return out;
}

// The marker's text, or nothing when it cannot be read as short text. A
// later version may have another form for it.
std::string text_of(const internal::File& f, const std::string& name) {
  try {
    const auto attr = f.attributes("/", name.c_str());
    if (attr.size() != 1 || attr.front().too_large || attr.front().type.klass != H5T_STRING) {
      return "";
    }
    return attr.front().value.as_text();
  } catch (const Error&) {
    return "";
  }
}

}  // namespace

std::string marker_name(Version version) {
  return kMarkerPrefix + version_text(version) + kMarkerSuffix;
}

Version version_of(const internal::File& f) {
  Markers found;
  hsize_t at = 0;
  const herr_t status = H5Aiterate_by_name(f.get(), "/", H5_INDEX_NAME, H5_ITER_INC, &at, collect,
                                           &found, H5P_DEFAULT);
  if (found.error) std::rethrow_exception(found.error);
  if (status < 0) throw Error("X2", "cannot list the root attributes", "the file");
  if (found.names.empty()) return Version::V3_0;
  const std::string& name = found.names.front();
  if (found.names.size() > 1) {
    throw Error("V1", "the file is marked for more than one version of Gamut (" + shown(name) +
                          " and " + shown(found.names[1]) + "), as no version up to " + version_text(kLatest) + " does; it "
                          "needs a later Gamut",
                "the file");
  }
  const auto version = parsed(name);
  if (!version || *version > numbers(kLatest)) {
    std::string message = "the file needs ";
    message += version ? "Gamut " + std::to_string(version->first) + "." +
                             std::to_string(version->second) + " or later"
                       : "a later Gamut: it is marked " + shown(name);
    const std::string why = shown(text_of(f, name));
    if (!why.empty()) message += " (" + why + ")";
    throw Error("V1", message, "the file");
  }
  if (*version == numbers(Version::V3_1)) return Version::V3_1;
  throw Error("X2", "the file is marked " + name + ", and gamut/2 has no such version", "the file");
}

std::string version_text(Version version) {
  const auto n = numbers(version);
  return std::to_string(n.first) + "." + std::to_string(n.second);
}

}  // namespace exchange
}  // namespace gamut_core
