#include "file_state.hpp"

#include <cerrno>
#include <cstring>
#include <filesystem>

#include "held.hpp"

#if defined(_WIN32)
#include <io.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace gamut_core {
namespace internal {

#if defined(_WIN32)
namespace {

DWORD read_state(HANDLE h, FileState& state) {
  BY_HANDLE_FILE_INFORMATION info{};
  if (!::GetFileInformationByHandle(h, &info)) return ::GetLastError();
  auto joined = [](DWORD high, DWORD low) { return (static_cast<std::uint64_t>(high) << 32) | low; };
  state.exists = true;
  state.device = info.dwVolumeSerialNumber;
  state.id = joined(info.nFileIndexHigh, info.nFileIndexLow);
  state.size = joined(info.nFileSizeHigh, info.nFileSizeLow);
  state.modified = {static_cast<std::int64_t>(joined(info.ftLastWriteTime.dwHighDateTime,
                                                     info.ftLastWriteTime.dwLowDateTime)), 0};
  return 0;
}

}  // namespace

std::string state_of(const std::string& path, FileState& state) {
  state = FileState();
  HANDLE h = INVALID_HANDLE_VALUE;
  const std::wstring name = std::filesystem::u8path(path).wstring();
  const DWORD error = error_after_waiting([&] {
    h = ::CreateFileW(name.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                      nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    return h != INVALID_HANDLE_VALUE;
  });
  if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return {};
  if (error != 0) return windows_reason(error);
  const DWORD unread = read_state(h, state);
  ::CloseHandle(h);
  return unread != 0 ? windows_reason(unread) : std::string();
}

FileState state_of(int fd) {
  FileState state;
  (void)read_state(reinterpret_cast<HANDLE>(::_get_osfhandle(fd)), state);
  return state;
}
#else
namespace {

FileState state_from(const struct stat& st) {
  FileState state;
  state.exists = true;
  state.named = st.st_nlink > 0;
  state.device = static_cast<std::uint64_t>(st.st_dev);
  state.id = static_cast<std::uint64_t>(st.st_ino);
  state.size = static_cast<std::uint64_t>(st.st_size);
#if defined(__APPLE__)
  const struct timespec& modified = st.st_mtimespec;
  const struct timespec& touched = st.st_ctimespec;
#else
  const struct timespec& modified = st.st_mtim;
  const struct timespec& touched = st.st_ctim;
#endif
  state.modified = {static_cast<std::int64_t>(modified.tv_sec), static_cast<std::int64_t>(modified.tv_nsec)};
  state.touched = {static_cast<std::int64_t>(touched.tv_sec), static_cast<std::int64_t>(touched.tv_nsec)};
  return state;
}

}  // namespace

std::string state_of(const std::string& path, FileState& state) {
  state = FileState();
  struct stat st{};
  // A network drive answers from what it remembers, for a second or more.
  // Opening the file makes NFS ask the server, and Linux has a call that asks
  // on any drive and leaves the answer for fstat. Not to wait: a pipe may be
  // there by now.
  const int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
#if defined(__linux__) && defined(AT_STATX_FORCE_SYNC) && defined(STATX_BASIC_STATS)
  struct statx asked{};
  if (fd >= 0) (void)::statx(fd, "", AT_EMPTY_PATH | AT_STATX_FORCE_SYNC, STATX_BASIC_STATS, &asked);
#endif
  bool read = fd >= 0 && ::fstat(fd, &st) == 0;
  if (fd >= 0) ::close(fd);
  if (!read) read = ::stat(path.c_str(), &st) == 0;
  if (!read) return errno == ENOENT || errno == ENOTDIR ? std::string() : std::string(std::strerror(errno));
  state = state_from(st);
  return {};
}

FileState state_of(int fd) {
  struct stat st{};
  return ::fstat(fd, &st) == 0 ? state_from(st) : FileState();
}
#endif

}  // namespace internal
}  // namespace gamut_core
