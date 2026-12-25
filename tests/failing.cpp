// The C library has one write call by two names, and the header would give
// this file the second for both.
#undef _FILE_OFFSET_BITS
#include "failing.hpp"

#if defined(__linux__)

#include <cerrno>
#include <cstdlib>
#include <new>

#include <sys/syscall.h>
#include <unistd.h>

long g_failing_allocation = -1, g_failing_write = -1;
bool g_failed = false;

namespace {

bool fails_now(long& countdown) {
  if (countdown < 0 || countdown-- > 0) return false;
  g_failed = true;
  return true;
}

}  // namespace

void* operator new(std::size_t size) {
  void* p = fails_now(g_failing_allocation) ? nullptr : std::malloc(size == 0 ? 1 : size);
  if (p == nullptr) throw std::bad_alloc();
  return p;
}
void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
  return fails_now(g_failing_allocation) ? nullptr : std::malloc(size == 0 ? 1 : size);
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

// Instead of the C library's.
extern "C" ssize_t pwrite64(int fd, const void* data, size_t size, off64_t at) {
  if (fails_now(g_failing_write)) {
    errno = EIO;
    return -1;
  }
  return syscall(SYS_pwrite64, fd, data, size, at);
}
extern "C" ssize_t pwrite(int fd, const void* data, size_t size, off_t at) {
  return pwrite64(fd, data, size, at);
}

#endif  // __linux__
