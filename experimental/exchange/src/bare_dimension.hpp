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
  internal::Id dset(H5Dopen2(file.get(), path.c_str(), H5P_DEFAULT));
  if (!dset.valid()) return "cannot open the dimension scale";
  H5D_space_status_t status = H5D_SPACE_STATUS_ERROR;
  if (H5Dget_space_status(dset.get(), &status) < 0 ||
      status != H5D_SPACE_STATUS_NOT_ALLOCATED) {
    return "a dimension without a variable must have no stored values";
  }
  internal::Id layout(H5Dget_create_plist(dset.get()));
  H5D_fill_value_t fill = H5D_FILL_VALUE_ERROR;
  if (!layout.valid() || H5Pfill_value_defined(layout.get(), &fill) < 0 ||
      fill == H5D_FILL_VALUE_USER_DEFINED) {
    return "a dimension without a variable cannot carry a custom fill value";
  }
  return {};
}

}  // namespace exchange
}  // namespace gamut_core

#endif
