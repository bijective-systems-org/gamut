// The version of gamut/2 a test program writes: the latest, or the one that
// GAMUT_TEST_FOR_READER names, so the same tests hold for both.
#ifndef GAMUT_EXCHANGE_TESTS_FOR_READER_HPP
#define GAMUT_EXCHANGE_TESTS_FOR_READER_HPP

#include <cstdlib>
#include <string>

#include "gamut/exchange.h"

namespace gamut_test {

inline bool for_3_0() {
  static const bool old = [] {
    const char* version = std::getenv("GAMUT_TEST_FOR_READER");
    if (version == nullptr) return false;
    if (gamut_exchange_set_for_reader(version, nullptr) != 0) std::abort();
    return std::string(version) == "3.0";
  }();
  return old;
}

// Before any test runs.
static const bool g_for_3_0 = for_3_0();

// Writes files for `version` while it lives: for a test of what only that
// version does, such as the size limits of 3.0.
class Writing {
 public:
  explicit Writing(const char* version) {
    if (gamut_exchange_set_for_reader(version, nullptr) != 0) std::abort();
  }
  ~Writing() { gamut_exchange_set_for_reader(g_for_3_0 ? "3.0" : "3.1", nullptr); }
  Writing(const Writing&) = delete;
  Writing& operator=(const Writing&) = delete;
};

}  // namespace gamut_test

#endif  // GAMUT_EXCHANGE_TESTS_FOR_READER_HPP
