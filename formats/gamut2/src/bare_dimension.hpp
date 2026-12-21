// A dimension without a variable carries only a length. Both writers
// recreate that length, so accepting data or a custom fill would lose it.
#ifndef GAMUT_EXCHANGE_BARE_DIMENSION_HPP
#define GAMUT_EXCHANGE_BARE_DIMENSION_HPP

#include <hdf5.h>

#include <algorithm>
#include <string>

#include "h5.hpp"

namespace gamut_core {
namespace exchange {

// H5DSset_scale stores one final NUL. The decoded prefix alone cannot
// establish that a dimension label was written in this form.
inline bool scale_text(const internal::RawAttr& a) {
  const auto& t = a.type;
  const auto& bytes = a.raw_bytes;
  return t.klass == H5T_STRING && t.scalar_dataspace && !t.variable_length &&
         t.cset == H5T_CSET_ASCII && t.strpad == H5T_STR_NULLTERM &&
         bytes.size() == t.size && !bytes.empty() && bytes.back() == '\0' &&
         std::all_of(bytes.begin(), bytes.end() - 1,
                     [](unsigned char c) { return c > 0 && c < 128; });
}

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
