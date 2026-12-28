// What the opaque handles of gamut.h hold, for the parts of the library that
// take one: gamut.h's own calls and those of study.h. Internal.
#ifndef GAMUT_CORE_HANDLES_HPP
#define GAMUT_CORE_HANDLES_HPP

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "gamut/gamut.h"
#include "reader.hpp"
#include "writer.hpp"

struct gamut_file {
  std::unique_ptr<gamut_core::internal::Writer> writer;
  std::unique_ptr<gamut_core::internal::Reader> reader;
  gamut_core::internal::Geometry geometry;
  bool geometry_open = false;
  gamut_core::internal::Batch batch;
  bool batch_open = false;
};

struct gamut_strings {
  std::vector<std::string> items;
};

namespace gamut_core {
namespace internal {

inline gamut_strings* strings(std::vector<std::string> items) {
  auto* s = new gamut_strings;
  s->items = std::move(items);
  return s;
}

}  // namespace internal
}  // namespace gamut_core

#endif  // GAMUT_CORE_HANDLES_HPP
