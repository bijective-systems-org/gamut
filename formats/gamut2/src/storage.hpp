// How a marked gamut/2 file stores what it holds (SPEC.md 3.2), and what
// reading one may take (5.1). Internal.
#ifndef GAMUT_EXCHANGE_STORAGE_HPP
#define GAMUT_EXCHANGE_STORAGE_HPP

#include <hdf5.h>

#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

#include "h5.hpp"
#include "study.hpp"

namespace gamut_core {
namespace exchange {

// A new file's version and, when it is marked, its compression: gzip at
// `level` 0 to 9, after shuffle or not.
struct WriteOptions {
  Version version = writing_version();
  int level = 4;
  bool shuffle = true;
};

// The bytes of values that a reader takes into memory unless told otherwise:
// half of the computer's memory, and at least what an unmarked file can hold.
std::uint64_t default_memory();

// Another program's file (SPEC.md 3.3).
struct Foreign {
  // Arrays that the caller takes for wholly written, whatever their fill
  // value: a root member by its name, model data by its path from the root.
  std::set<std::string> complete;
  // Found while reading: the arrays that nothing shows to be wholly written.
  std::vector<std::string> unsure;
};

struct ReadOptions {
  std::uint64_t memory = default_memory();
  // Leave the arrays of a marked file in it, each checked as it is read
  // (stored.hpp), instead of reading and checking the whole file at once.
  bool as_read = false;
  // Read a file that another program wrote, as section 3.3 allows it. The
  // whole file is read at once.
  Foreign* foreign = nullptr;
};

// A new random version id (SPEC.md 2.4.1).
std::string new_version_id();
// The time now, in UTC to the second, as `created` holds it, and whether a
// text is such a time.
std::string utc_now();
bool utc_time(const std::string& text);

// A number of bytes for people: "1.5 GB".
std::string bytes_text(std::uint64_t bytes);

// The threads that decode a read of `bytes` bytes.
int read_threads(std::uint64_t bytes);

// What is wrong with how a marked file stores the values of a dataset without
// an extent 0, created with `dcpl`, of the stored `type`; "" when nothing is.
// `text`: a list of strings, which has no fill value of its own.
// The most bytes a chunk of a marked file decodes to.
const std::uint64_t kMaxChunk = std::uint64_t(1) << 26;
std::string marked_storage_problem(hid_t dcpl, hid_t type, const internal::DsetInfo& info,
                                   bool text = false);

// Whether an array created with `dcpl`, of the stored `type`, would show each
// value that was never written: its fill value is netCDF's default for the
// type, or NaN, and is written.
bool shows_unwritten(hid_t dcpl, hid_t type);

// Whether the attribute _FillValue of an array of `type` is netCDF's default
// for it or NaN, which no value of a study is.
bool names_no_value(const internal::RawAttr& a, const internal::AttrType& type);

// The same of the header of the object at `path`, whose attributes are
// `attrs`: its version, and long attributes outside it.
std::string marked_header_problem(const internal::File& f, const std::string& path,
                                  const std::vector<internal::RawAttr>& attrs);

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_STORAGE_HPP
