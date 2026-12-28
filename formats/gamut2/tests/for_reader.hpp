// The version of gamut/2 a test program writes: the latest, or the one that
// GAMUT_TEST_FOR_READER names, so the same tests hold for both.
#ifndef GAMUT_EXCHANGE_TESTS_FOR_READER_HPP
#define GAMUT_EXCHANGE_TESTS_FOR_READER_HPP

#include <type_traits>
#include <utility>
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

// A study or a contract without the places of its objects, which a file states
// and a study in memory does not.
template <class Study>
auto without_places(Study s) -> std::enable_if_t<sizeof(s.quantities) != 0, Study> {
  const auto clear = [](auto& items) {
    for (auto& item : items) item.shown.place.reset();
  };
  clear(s.supports);
  clear(s.axes);
  clear(s.quantities);
  clear(s.correspondences);
  clear(s.labels);
  clear(s.mesh_labels);
  return s;
}
template <class Contract>
auto without_places(Contract c) -> std::enable_if_t<sizeof(c.layout) != 0, Contract> {
  c.layout = without_places(std::move(c.layout));
  return c;
}

}  // namespace gamut_test

#endif  // GAMUT_EXCHANGE_TESTS_FOR_READER_HPP
