// The version of gamut/2 a test program writes: the latest, or the one that
// GAMUT_TEST_FOR_READER names, so the same tests hold for both.
#ifndef GAMUT_EXCHANGE_TESTS_FOR_READER_HPP
#define GAMUT_EXCHANGE_TESTS_FOR_READER_HPP

#include <type_traits>
#include <utility>
#include <cstdlib>
#include <string>

#include "study.hpp"

namespace gamut_test {

// The version that new studies are held to, which only tests change.
inline void write_for(const std::string& version) {
  using gamut_core::exchange::Version;
  gamut_core::exchange::set_writing_version(version == "3.0" ? Version::V3_0 : gamut_core::exchange::kLatest);
}

inline bool for_3_0() {
  static const bool old = [] {
    const char* version = std::getenv("GAMUT_TEST_FOR_READER");
    if (version == nullptr) return false;
    write_for(version);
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
    write_for(version);
  }
  ~Writing() { write_for(g_for_3_0 ? "3.0" : "3.1"); }
  Writing(const Writing&) = delete;
  Writing& operator=(const Writing&) = delete;
};

template <class T, class = void>
struct HasLayout : std::false_type {};
template <class T>
struct HasLayout<T, std::void_t<decltype(std::declval<T&>().layout)>> : std::true_type {};

// A study or a contract without the places of its objects, which a file states
// and a study in memory does not.
template <class T>
T without_places(T x) {
  if constexpr (HasLayout<T>::value) {
    x.layout = without_places(std::move(x.layout));
  } else {
    const auto clear = [](auto& items) {
      for (auto& item : items) item.shown.place.reset();
    };
    clear(x.supports);
    clear(x.axes);
    clear(x.quantities);
    clear(x.correspondences);
    clear(x.labels);
    clear(x.mesh_labels);
    clear(x.frames);
  }
  return x;
}

}  // namespace gamut_test

#endif  // GAMUT_EXCHANGE_TESTS_FOR_READER_HPP
