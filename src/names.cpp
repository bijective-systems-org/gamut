#include "names.hpp"

#include <cctype>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <locale.h>
#if defined(__APPLE__)
#include <xlocale.h>
#endif

namespace gamut_core {
namespace internal {

const std::set<std::string> kParameterRoles = {"design", "condition", "time"};
const std::set<std::string> kLabelRoles = {"group", "categorical", "status", "split"};
const std::set<std::string> kArrayRoles = {"design", "condition"};

std::string array_role_word(const std::string& role) { return role + "_array"; }

std::string array_role_of(const std::string& word) {
  static const std::string suffix = "_array";
  if (word.size() <= suffix.size() ||
      word.compare(word.size() - suffix.size(), suffix.size(), suffix) != 0) {
    return std::string();
  }
  const std::string role = word.substr(0, word.size() - suffix.size());
  return kArrayRoles.count(role) == 1 ? role : std::string();
}

std::string array_scale(const std::string& name) { return "/gamut_" + name + "_d1"; }

std::string concept_path(const std::string& h5) {
  if (h5.empty() || h5[0] != '/') return h5;
  static const std::string mesh = "/mesh/";
  if (h5.compare(0, mesh.size(), mesh) != 0) return h5.substr(1);
  const std::string inside = h5.substr(mesh.size());
  if (inside == "coordinates") return inside;
  if (inside == "cell_types" || inside == "cell_offsets" || inside == "cell_connectivity") {
    return "cells/" + inside.substr(5);
  }
  for (const char* group : {"node_fields/", "cell_fields/", "node_labels/", "cell_labels/"}) {
    if (inside.compare(0, std::strlen(group), group) == 0) return inside;
  }
  return h5.substr(1);
}
const std::set<std::string> kMachinery = {
    "CLASS", "NAME", "DIMENSION_LIST", "REFERENCE_LIST", "DIMENSION_LABELS",
    "_Netcdf4Dimid", "_Netcdf4Coordinates", "_nc3_strict", "_NCProperties"};

bool reserved_read_name(const std::string& name) { return name == "row" || name == "coordinates"; }

bool reserved_root_name(const std::string& name) {
  static const std::set<std::string> kRoot = {"row",    "coordinates", "categories", "mesh",
                                              "models", "notes",       "private",    "VTKHDF"};
  return kRoot.count(name) == 1 || name.compare(0, 9, "category_") == 0;
}

int nodes_of_type(int code) {
  switch (code) {
    case 1: return 1;
    case 3: return 2;
    case 5: return 3;
    case 7: return -3;
    case 9: return 4;
    case 10: return 4;
    case 12: return 8;
    case 13: return 6;
    case 14: return 5;
    case 21: return 3;
    case 22: return 6;
    case 23: return 8;
    case 24: return 10;
    case 25: return 20;
    case 26: return 15;
    case 27: return 13;
    default: return 0;
  }
}

// ASCII letters and digits, whatever locale the host program set.
static bool ascii_alnum(unsigned char c) {
  return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

bool legal_netcdf_name(const std::string& name) {
  if (name.empty()) return false;
  if (name.front() == ' ' || name.back() == ' ') return false;
  // Section 9.3: the first character is a letter, a digit or an
  // underscore, as netCDF-C requires.
  const unsigned char first = static_cast<unsigned char>(name.front());
  if (!ascii_alnum(first) && first != '_') return false;
  for (const char raw : name) {
    const unsigned char c = static_cast<unsigned char>(raw);
    if (c == '\0' || c == '/') return false;
    if (ascii_alnum(c) || c == '_' || c == '-' || c == '.' || c == '+') {
      continue;
    }
    // Section 9.3 lists the ASCII set a name is built from; anything
    // outside it, including a space in the middle, is not a legal
    // netCDF-4 name for this format's purposes.
    return false;
  }
  return true;
}

bool reserved_name(const std::string& name) {
  return name.rfind("gamut_", 0) == 0;
}

std::string name_problem(const std::string& name) {
  if (!legal_netcdf_name(name)) return " is not a legal name; " + std::string(kLegalName);
  if (reserved_name(name)) return " takes the prefix gamut_, which the format keeps for itself (spec section 9.3)";
  return std::string();
}

bool valid_utf8(const std::string& s) {
  std::size_t i = 0;
  while (i < s.size()) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    std::size_t extra = 0;
    unsigned int code = 0;
    if (c == 0x00) return false;
    if (c < 0x80) {
      ++i;
      continue;
    } else if ((c & 0xE0u) == 0xC0u) {
      extra = 1;
      code = c & 0x1Fu;
    } else if ((c & 0xF0u) == 0xE0u) {
      extra = 2;
      code = c & 0x0Fu;
    } else if ((c & 0xF8u) == 0xF0u) {
      extra = 3;
      code = c & 0x07u;
    } else {
      return false;
    }
    if (i + extra >= s.size()) return false;
    for (std::size_t k = 1; k <= extra; ++k) {
      const unsigned char n = static_cast<unsigned char>(s[i + k]);
      if ((n & 0xC0u) != 0x80u) return false;
      code = (code << 6) | (n & 0x3Fu);
    }
    if (extra == 1 && code < 0x80u) return false;
    if (extra == 2 && code < 0x800u) return false;
    if (extra == 3 && code < 0x10000u) return false;
    if (code > 0x10FFFFu) return false;
    if (code >= 0xD800u && code <= 0xDFFFu) return false;
    i += extra + 1;
  }
  return true;
}

std::string strip_nul(const std::string& s) {
  std::size_t n = s.size();
  while (n > 0 && s[n - 1] == '\0') --n;
  return s.substr(0, n);
}

bool embedded_nul(const std::string& s) {
  const std::string stripped = strip_nul(s);
  return stripped.find('\0') != std::string::npos;
}

bool iso8601_utc(const std::string& s) {
  // YYYY-MM-DDThh:mm:ss, then an optional fractional part, then "Z" or
  // "+00:00".  Anything else, and a date or time that does not exist, is
  // not a UTC timestamp in this format.
  if (s.size() < 20) return false;
  auto digits = [&](std::size_t at, std::size_t n) {
    for (std::size_t k = 0; k < n; ++k) {
      if (at + k >= s.size()) return false;
      if (!std::isdigit(static_cast<unsigned char>(s[at + k]))) return false;
    }
    return true;
  };
  if (!digits(0, 4) || s[4] != '-' || !digits(5, 2) || s[7] != '-' ||
      !digits(8, 2)) {
    return false;
  }
  if (s[10] != 'T') return false;
  if (!digits(11, 2) || s[13] != ':' || !digits(14, 2) || s[16] != ':' ||
      !digits(17, 2)) {
    return false;
  }
  auto two = [&](std::size_t k) { return (s[k] - '0') * 10 + (s[k + 1] - '0'); };
  const int year = two(0) * 100 + two(2), month = two(5), day = two(8);
  if (month < 1 || month > 12) return false;
  const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
  const int days = month == 2 ? (leap ? 29 : 28)
                   : month == 4 || month == 6 || month == 9 || month == 11 ? 30 : 31;
  // 60 is a leap second.
  if (day < 1 || day > days || two(11) > 23 || two(14) > 59 || two(17) > 60) return false;
  std::size_t at = 19;
  if (at < s.size() && s[at] == '.') {
    ++at;
    std::size_t n = 0;
    while (at < s.size() && std::isdigit(static_cast<unsigned char>(s[at]))) {
      ++at;
      ++n;
    }
    if (n == 0) return false;
  }
  const std::string zone = s.substr(at);
  return zone == "Z" || zone == "+00:00" || zone == "-00:00";
}

namespace {

// printf writes the decimal mark of the process's locale, a comma in
// Germany. Every other character it writes of a finite number is one of these.
std::string with_point(const std::string& written) {
  std::string out;
  for (const char c : written) {
    if (std::strchr("0123456789+-e", c) != nullptr) {
      out += c;
    } else if (out.empty() || out.back() != '.') {   // a mark may take several bytes
      out += '.';
    }
  }
  return out;
}

}  // namespace

std::string format_f64(double v) {
  if (std::isnan(v)) return "nan";
  if (std::isinf(v)) return v > 0 ? "inf" : "-inf";
  // 17 significant digits always read back as v; fewer read better when
  // they do (0.3, not 2.99999999999999989e-01).
  char buffer[64];
  for (const int digits : {15, 16, 17}) {
    std::snprintf(buffer, sizeof(buffer), "%.*g", digits, v);
    if (std::strtod(buffer, nullptr) == v) break;
  }
  return with_point(buffer);
}

std::string format_f64_17(double v) {
  char buffer[64];
  std::snprintf(buffer, sizeof(buffer), "%.17g", v);
  return std::isfinite(v) ? with_point(buffer) : std::string(buffer);
}

bool parse_f64(const std::string& text, double* out) {
#if defined(_WIN32)
  static const _locale_t c = _create_locale(LC_ALL, "C");
#else
  static const locale_t c = newlocale(LC_ALL_MASK, "C", static_cast<locale_t>(nullptr));
#endif
  if (text.empty() || c == nullptr) return false;
  char* end = nullptr;
#if defined(_WIN32)
  *out = _strtod_l(text.c_str(), &end, c);
#else
  *out = strtod_l(text.c_str(), &end, c);
#endif
  return end == text.c_str() + text.size();
}

std::string format_i64(std::int64_t v) {
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "%lld",
                static_cast<long long>(v));
  return std::string(buffer);
}

std::string basename(const std::string& path) {
  const std::size_t at = path.find_last_of('/');
  return at == std::string::npos ? path : path.substr(at + 1);
}

std::string with_article(const std::string& kind) {
  const bool vowel = !kind.empty() && std::strchr("aeiou", kind.front()) != nullptr;
  return (vowel ? "an " : "a ") + kind;
}

std::vector<std::string> split_spaces(const std::string& s) {
  std::vector<std::string> out;
  std::size_t at = 0;
  while (at < s.size()) {
    while (at < s.size() && s[at] == ' ') ++at;
    const std::size_t start = at;
    while (at < s.size() && s[at] != ' ') ++at;
    if (at > start) out.push_back(s.substr(start, at - start));
  }
  return out;
}

}  // namespace internal
}  // namespace gamut_core
