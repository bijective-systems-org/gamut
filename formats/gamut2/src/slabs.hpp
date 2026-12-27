// The order in which an array is written to its dataset: consecutive values
// in blocks of whole chunks, so that each chunk is written once. Internal.
#ifndef GAMUT_EXCHANGE_SLABS_HPP
#define GAMUT_EXCHANGE_SLABS_HPP

#include <hdf5.h>

#include <algorithm>
#include <cstddef>
#include <vector>

#include "h5.hpp"

namespace gamut_core {
namespace exchange {

// The blocks of an array of `shape`, `item` bytes an element, in C order,
// each a hyperslab start() and count() of size() values. An array with an
// extent 0 has none; a single value (no axis) has one.
class Slabs {
 public:
  Slabs(std::size_t item, const std::vector<hsize_t>& shape)
      : shape_(shape), start_(shape.size(), 0), count_(shape) {
    more_ = std::find(shape.begin(), shape.end(), hsize_t(0)) == shape.end();
    if (!more_ || shape.empty()) return;
    // The chunk is one entry on the axes before axis_ and whole on those
    // after it, so any run of chunks along axis_ is consecutive values.
    const std::vector<hsize_t> chunk = internal::marked_chunk(item, shape);
    while (axis_ + 1 < shape.size() && chunk[axis_] == 1) ++axis_;
    for (std::size_t a = axis_ + 1; a < shape.size(); ++a) {
      below_ *= static_cast<std::size_t>(shape[a]);
    }
    const std::size_t bytes = static_cast<std::size_t>(chunk[axis_]) * below_ * item;
    step_ = chunk[axis_] * std::max<hsize_t>(1, kBytes / bytes);
    for (std::size_t a = 0; a < axis_; ++a) count_[a] = 1;
    count_[axis_] = std::min(step_, shape_[axis_]);
  }

  bool more() const { return more_; }
  const std::vector<hsize_t>& start() const { return start_; }
  const std::vector<hsize_t>& count() const { return count_; }
  std::size_t size() const {
    return shape_.empty() ? 1 : static_cast<std::size_t>(count_[axis_]) * below_;
  }
  void next() {
    more_ = false;
    if (shape_.empty()) return;
    start_[axis_] += count_[axis_];
    if (start_[axis_] < shape_[axis_]) {
      more_ = true;
    } else {
      start_[axis_] = 0;
      for (std::size_t a = axis_; a-- > 0;) {
        if (++start_[a] < shape_[a]) {
          more_ = true;
          break;
        }
        start_[a] = 0;
      }
    }
    count_[axis_] = std::min(step_, shape_[axis_] - start_[axis_]);
  }

 private:
  // Written at once, about: enough chunks to compress side by side.
  static constexpr std::size_t kBytes = std::size_t(1) << 24;

  std::vector<hsize_t> shape_, start_, count_;
  std::size_t axis_ = 0;
  std::size_t below_ = 1;
  hsize_t step_ = 1;
  bool more_ = true;
};

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_SLABS_HPP
