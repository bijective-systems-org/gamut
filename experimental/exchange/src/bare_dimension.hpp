// A dimension without a variable carries only a length. Both writers
// recreate that length, so accepting data or a custom fill would lose it.
#ifndef GAMUT_EXCHANGE_BARE_DIMENSION_HPP
#define GAMUT_EXCHANGE_BARE_DIMENSION_HPP

#include <hdf5.h>

#include <string>

#include "h5.hpp"

namespace gamut_core {
namespace exchange {

inline std::string dimension_conflict(const internal::File& file, const std::string& path,
                                      const internal::DsetInfo& info, bool growable = false) {
  if (!info.is_scale || info.shape.size() != 1) return "expected a one-dimensional scale";
  if (!growable && info.maxshape != info.shape) return "this dimension must have fixed length";
  if (info.type.klass != H5T_INTEGER && info.type.klass != H5T_FLOAT) {
    return "expected a numeric dimension scale";
  }
  return file.bare_scale_conflict(path);
}

}  // namespace exchange
}  // namespace gamut_core

#endif
