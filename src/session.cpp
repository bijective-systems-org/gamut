#include "session.hpp"

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <random>
#include <system_error>

#include "names.hpp"
#include "types.hpp"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <sys/clonefile.h>
#elif defined(__linux__)
#include <linux/fs.h>
#include <sys/ioctl.h>
#endif
#endif

namespace fs = std::filesystem;

namespace gamut_core {
namespace internal {

namespace {

const char* const kLockSuffix = ".appending";
const char* const kCopySuffix = ".appending-";

std::string hex8() {
  std::random_device rd;
  char out[9];
  std::snprintf(out, sizeof out, "%08x", static_cast<unsigned>(rd()));
  return out;
}

bool is_hex8(const std::string& s) {
  if (s.size() != 8) return false;
  for (const char c : s) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return true;
}

std::string busy(const std::string& path) {
  return "\"" + path + "\" is being appended to by another session; close that one first (a "
         "file takes one append at a time)";
}

#if !defined(_WIN32)
std::string os_error() { return std::strerror(errno); }

// Writes the file or folder at `path` to the disk: the copy before it is
// renamed, then its folder, so the rename lasts.  Empty, or why it failed.
std::string sync_path(const std::string& path) {
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) return os_error();
  const bool ok = ::fsync(fd) == 0;
  const std::string why = ok ? std::string() : os_error();
  ::close(fd);
  return why;
}
#endif

// A copy of `src` at `dst`, which does not exist yet: a clone where the
// filesystem makes one, else the bytes.
void copy_file(const std::string& src, const std::string& dst) {
#if defined(__APPLE__)
  if (::clonefile(src.c_str(), dst.c_str(), 0) == 0) return;
#elif defined(__linux__) && defined(FICLONE)
  {
    const int in = ::open(src.c_str(), O_RDONLY | O_CLOEXEC);
    if (in >= 0) {
      struct stat st{};
      const mode_t mode = ::fstat(in, &st) == 0 ? (st.st_mode & 07777) : 0644;
      const int out = ::open(dst.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode);
      if (out >= 0) {
        const bool cloned = ::ioctl(out, FICLONE, in) == 0 && ::fchmod(out, mode) == 0;
        ::close(out);
        ::close(in);
        if (cloned) return;
        ::unlink(dst.c_str());
      } else {
        ::close(in);
      }
    }
  }
#endif
  std::error_code ec;
  const fs::path from = utf8_path(src), to = utf8_path(dst);
  fs::copy_file(from, to, fs::copy_options::none, ec);
  if (!ec) fs::permissions(to, fs::status(from, ec).permissions(), ec);
  if (ec) {
    std::error_code ignored;
    fs::remove(to, ignored);
    throw Error("", "cannot copy \"" + src + "\" beside itself to append to it: " + ec.message() +
                        "; the file is unchanged");
  }
}

}  // namespace

std::unique_ptr<AppendSession> AppendSession::lock(const std::string& path) {
  std::error_code ec;
  const fs::path given = utf8_path(path);
  if (!fs::exists(given, ec)) throw Error("E1", "there is no file \"" + path + "\"");
  const fs::path target = fs::canonical(given, ec);
  if (ec) throw Error("E1", "cannot open \"" + path + "\": " + ec.message());
  std::unique_ptr<AppendSession> s(new AppendSession());
  s->target_ = utf8_string(target);
  s->lock_path_ = s->target_ + kLockSuffix;
#if defined(_WIN32)
  // Opened without sharing and deleted when its handle closes, the process's
  // end included: a second session cannot open it.
  HANDLE h = ::CreateFileW(utf8_path(s->lock_path_).wstring().c_str(), GENERIC_READ | DELETE, 0,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE,
                           nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    const DWORD e = ::GetLastError();
    if (e == ERROR_SHARING_VIOLATION) throw Error("", busy(path));
    throw Error("", "cannot create \"" + s->lock_path_ + "\" to append to \"" + path +
                        "\": " + std::system_category().message(static_cast<int>(e)));
  }
  s->handle_ = h;
#else
  // flock on a lock file beside the file: the lock ends with the process,
  // and readers, which never take it, keep reading the file meanwhile.  The
  // file is opened to write where it can be, as NFS's emulated flock needs.
  for (int attempt = 0; attempt < 16 && s->fd_ < 0; ++attempt) {
    int fd = ::open(s->lock_path_.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0666);
    if (fd < 0 && errno == EACCES) fd = ::open(s->lock_path_.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
      throw Error("", "cannot create \"" + s->lock_path_ + "\" to append to \"" + path +
                          "\": " + os_error());
    }
    if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
      const int e = errno;
      ::close(fd);
      if (e == EWOULDBLOCK) throw Error("", busy(path));
      // Without the lock two sessions could each replace the file, and the
      // second would drop the first's runs: no session goes on unlocked.
      errno = e;
      throw Error("", "cannot lock \"" + s->lock_path_ + "\" to append to \"" + path + "\": " +
                          os_error() + "; appending needs a filesystem with file locks. On one "
                          "without, write each job's runs to a file of its own and append them "
                          "on a local disk");
    }
    // A session that ended between the open and the lock removed the file
    // this lock is on; the lock counts only on the file at the path now.
    struct stat held{}, now{};
    if (::fstat(fd, &held) == 0 && ::stat(s->lock_path_.c_str(), &now) == 0 &&
        held.st_dev == now.st_dev && held.st_ino == now.st_ino) {
      s->fd_ = fd;
    } else {
      ::close(fd);
    }
  }
  if (s->fd_ < 0) throw Error("", "cannot take the append lock \"" + s->lock_path_ + "\"");
#endif
  // Every copy beside the file is a stopped session's: a live one would hold
  // the lock.
  const std::string prefix = utf8_string(target.filename()) + kCopySuffix;
  for (const auto& entry : fs::directory_iterator(target.parent_path(), ec)) {
    const std::string name = utf8_string(entry.path().filename());
    if (name.size() == prefix.size() + 8 && name.compare(0, prefix.size(), prefix) == 0 &&
        is_hex8(name.substr(prefix.size()))) {
      std::error_code ignored;
      fs::remove(entry.path(), ignored);
    }
  }
  return s;
}

namespace {
std::atomic<long long> copies{0};
}  // namespace

long long AppendSession::copies_made() { return copies.load(); }

const std::string& AppendSession::copy() {
  for (int attempt = 0; copy_path_.empty(); ++attempt) {
    const std::string candidate = target_ + kCopySuffix + hex8();
    std::error_code ec;
    if (fs::exists(utf8_path(candidate), ec)) {
      if (attempt > 16) throw Error("", "cannot name a copy of \"" + target_ + "\"");
      continue;
    }
    copy_file(target_, candidate);
    ++copies;
    copy_path_ = candidate;
  }
  return copy_path_;
}

std::string AppendSession::publish() {
  auto unchanged = [&](const std::string& what, const std::string& why) {
    return Error("", "cannot " + what + ": " + why + "; \"" + target_ +
                         "\" is unchanged: close again to retry, or give up and leave it as it was");
  };
  std::string why;
#if defined(_WIN32)
  const std::wstring from = utf8_path(copy_path_).wstring();
  const std::wstring to = utf8_path(target_).wstring();
  HANDLE h = ::CreateFileW(from.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
  const bool synced = h != INVALID_HANDLE_VALUE && ::FlushFileBuffers(h);
  if (!synced) why = std::system_category().message(static_cast<int>(::GetLastError()));
  if (h != INVALID_HANDLE_VALUE) ::CloseHandle(h);
  if (!synced) throw unchanged("write the appended copy to disk", why);
  // A reader holding the file open blocks the rename while it does.
  for (int attempt = 0; attempt < 50; ++attempt) {
    if (::MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
      why.clear();
      break;
    }
    const DWORD e = ::GetLastError();
    why = std::system_category().message(static_cast<int>(e));
    if (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED) break;
    why += " (Windows also refuses while another program has the file open)";
    ::Sleep(100);
  }
  if (!why.empty()) throw unchanged("replace the file with its appended copy", why);
  published_ = true;
  release();
  return {};
#else
  why = sync_path(copy_path_);
  if (!why.empty()) throw unchanged("write the appended copy to disk", why);
  if (::rename(copy_path_.c_str(), target_.c_str()) != 0) {
    throw unchanged("replace the file with its appended copy", os_error());
  }
  published_ = true;
  release();
  why = sync_path(utf8_string(utf8_path(target_).parent_path()));
  if (why.empty()) return {};
  return "the runs were added to \"" + target_ + "\", but its folder could not be written to "
         "disk: " + why + "; after a power failure the file may be as it was before";
#endif
}

void AppendSession::release() {
#if defined(_WIN32)
  if (handle_ != nullptr) {
    ::CloseHandle(static_cast<HANDLE>(handle_));
    handle_ = nullptr;
  }
#else
  if (fd_ >= 0) {
    // Removed while still locked, so a session waiting on this file sees
    // it replaced and takes the next one.
    ::unlink(lock_path_.c_str());
    ::close(fd_);
    fd_ = -1;
  }
#endif
}

AppendSession::~AppendSession() {
  if (!published_ && !copy_path_.empty()) {
    std::error_code ignored;
    fs::remove(utf8_path(copy_path_), ignored);
  }
  release();
}

}  // namespace internal
}  // namespace gamut_core
