// Windows only: what a program does while another one has a file open, as a
// virus scanner, a search indexer or a reader does for a moment. Internal.
#ifndef GAMUT_CORE_HELD_HPP
#define GAMUT_CORE_HELD_HPP

#if defined(_WIN32)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>
#include <system_error>

namespace gamut_core {
namespace internal {

inline bool may_be_held(DWORD error) {
  return error == ERROR_SHARING_VIOLATION || error == ERROR_ACCESS_DENIED;
}

// Tries `step`, one Windows call, again for five seconds while the file it is
// about may be held. 0, or the error of the last try.
template <class Step>
DWORD error_after_waiting(Step step) {
  for (int attempt = 1;; ++attempt) {
    if (step()) return 0;
    const DWORD error = ::GetLastError();
    if (!may_be_held(error) || attempt == 50) return error;
    ::Sleep(100);
  }
}

// Writes the file at `path` to the disk; what error_after_waiting gives.
inline DWORD flush_error(const std::wstring& path) {
  HANDLE h = INVALID_HANDLE_VALUE;
  DWORD error = error_after_waiting([&] {
    h = ::CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    return h != INVALID_HANDLE_VALUE;
  });
  if (error != 0) return error;
  if (!::FlushFileBuffers(h)) error = ::GetLastError();
  ::CloseHandle(h);
  return error;
}

inline std::string windows_reason(DWORD error) {
  return std::system_category().message(static_cast<int>(error)) +
         (may_be_held(error) ? " (Windows also refuses while another program has the file open)" : "");
}

}  // namespace internal
}  // namespace gamut_core

#endif  // _WIN32

#endif  // GAMUT_CORE_HELD_HPP
