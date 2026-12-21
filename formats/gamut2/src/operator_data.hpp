// The numbers of an operation, or of a stored gamut/1 model, read by the
// codec of gamut/1 section 12 once their storage shows they hold nothing the
// codec would drop, convert or merge. Read only and never interpreted.
// Internal.
#ifndef GAMUT_EXCHANGE_OPERATOR_DATA_HPP
#define GAMUT_EXCHANGE_OPERATOR_DATA_HPP

#include <cstddef>
#include <cstdint>
#include <string>

#include "h5.hpp"
#include "value.hpp"

namespace gamut_core {
namespace exchange {

// Count keys and stored values across operations (section 7.4). Readers,
// writers and migration share this limit, separate from the study layout.
class DataBudget {
 public:
  // One more entry, `key`, whose value stores `payload` bytes.
  void add(const std::string& key, std::uint64_t payload, const std::string& path);
  // One more entry, `key`, holding `v`; a dictionary's entries are added
  // one by one.
  void add(const std::string& key, const internal::Value& v, const std::string& path);
  // `n` values of `width` bytes each, of an array already added.
  void add_values(std::uint64_t n, std::uint64_t width, const std::string& path);

 private:
  std::uint64_t entries_ = 0;
  std::uint64_t bytes_ = 0;
};

// Reads the dictionary on the hard-linked group `path` (absolute), possibly
// empty. In a gamut/2 file it is /gamut_operators/<id>/data, and `type`,
// `inputs` and `repr` there are refused (X2); with `original` it is
// /models/<id>, whose attributes of those names belong to the caller and are
// skipped. Before the codec reads anything: every attribute is a scalar of
// one exact encoding, int64, float64, int8 (0 or 1, E18), text sized to its
// UTF-8 bytes or the null of section 12 (X4); every array is int8,
// int32, int64, float64, in a gamut/2 file also uint8 (internal::Codec), or
// one-dimensional fixed-length UTF-8, by H5Tequal (X4), with every value
// stored, no fill value of its own and only its zero axes growable. In gamut/2,
// arrays are unfiltered and contiguous, except that an empty array is
// chunked (X5). Each axis carries the dimension without a
// variable `gamut_<array>_d<axis>` beside it, by object identity, of the
// axis's length, attached nowhere else (X6); nothing else is present, no
// object is reached twice and no name is both an attribute and a member
// (X2). At most kMaxValues values per array (X11). Every entry is added to
// `budget`, the entries already read, before its value is read, an
// attribute by its stored size and an array by its shape (X11); `budget` is
// updated only on success. The caller validates the resulting contract,
// including keys, text and boolean values.
internal::Dict read_operation_data(const internal::File& f, const std::string& path,
                                   DataBudget& budget, bool original = false);

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_OPERATOR_DATA_HPP
