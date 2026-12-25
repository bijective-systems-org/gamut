// What the C interfaces share at their boundary: the one lock every call
// that reaches HDF5 holds, and the conversion of the exception in flight
// into a gamut_error. Internal.
#ifndef GAMUT_CORE_CAPI_COMMON_HPP
#define GAMUT_CORE_CAPI_COMMON_HPP

#include <cfenv>
#include <cstddef>
#include <cstring>
#include <exception>
#include <mutex>
#include <new>
#include <string>

#include "gamut/gamut.h"
#include "h5.hpp"
#include "types.hpp"
#include "value.hpp"

struct gamut_tree {
  gamut_core::internal::Dict root;
};

namespace gamut_core {
namespace internal {

// HDF5 keeps process-wide state and may be built without its thread-safety
// option, so two handles are not independent: every call that reaches a
// file holds this lock, and calls from several threads take turns.  One
// lock for the whole library, defined in capi.cpp; never destroyed, so a
// handle closed during process exit still finds it.
std::recursive_mutex& hdf5_mutex();

// The lock, taken by every call that reaches HDF5; on the way in it turns
// off HDF5's error printing on this thread (quiet_hdf5).  While it is held
// the thread computes in the default floating-point environment: a program
// may trap invalid operations, which a comparison with a missing value (NaN)
// is.  The caller's own comes back, with its flags, when the call ends.
struct Lock {
  explicit Lock(std::recursive_mutex& m) : guard(m) {
    std::fegetenv(&callers);
    std::fesetenv(FE_DFL_ENV);
    quiet_hdf5();
  }
  ~Lock() { std::fesetenv(&callers); }
  Lock(const Lock&) = delete;
  Lock& operator=(const Lock&) = delete;
  std::lock_guard<std::recursive_mutex> guard;
  std::fenv_t callers;
};

// Copies the `n` bytes at `src` into `dst` of `size` bytes, cut to fit
// and NUL-terminated.
inline void copy_into(char* dst, std::size_t size, const char* src, std::size_t n) {
  if (size == 0) return;
  if (n > size - 1) n = size - 1;
  std::memcpy(dst, src, n);
  dst[n] = '\0';
}

inline void copy_into(char* dst, std::size_t size, const std::string& src) {
  copy_into(dst, size, src.data(), src.size());
}

// A C string, read no further than fits: nothing is allocated, so it is
// safe while out of memory.
inline void copy_into(char* dst, std::size_t size, const char* src) {
  if (size == 0) return;
  std::size_t n = 0;
  while (n + 1 < size && src[n] != '\0') ++n;
  copy_into(dst, size, src, n);
}

// Fills *err, when given, from the exception being handled; returns 1.
// Called only from a catch block.
inline int fail(gamut_error* err) {
  if (err == nullptr) return 1;
  std::memset(err, 0, sizeof *err);
  try {
    throw;
  } catch (const Error& e) {
    copy_into(err->rule, sizeof err->rule, e.rule());
    copy_into(err->path, sizeof err->path, e.path());
    copy_into(err->message, sizeof err->message, e.what());
  } catch (const std::bad_alloc&) {
    copy_into(err->message, sizeof err->message, "out of memory");
  } catch (const std::exception& e) {
    copy_into(err->message, sizeof err->message, e.what());
  } catch (...) {
    copy_into(err->message, sizeof err->message, "unknown failure");
  }
  return 1;
}

inline void clear(gamut_error* err) {
  if (err != nullptr) std::memset(err, 0, sizeof *err);
}

}  // namespace internal
}  // namespace gamut_core

#endif  // GAMUT_CORE_CAPI_COMMON_HPP
