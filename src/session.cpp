#include "session.hpp"

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <random>
#include <system_error>
#include <utility>
#include <vector>

#include "types.hpp"
#include "held.hpp"

#if defined(_WIN32)
#include <aclapi.h>
#include <fstream>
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
// A copy kept because the file changed meanwhile. The next session does not
// remove it, and a pattern such as *.gamut does not take it for another file.
const char* const kKeptSuffix = ".appended-";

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

[[noreturn]] void cannot_copy(const std::string& src, const std::string& dst, const std::string& why) {
  std::error_code ignored;
  fs::remove(fs::u8path(dst), ignored);
  throw Error("", "cannot copy \"" + src + "\" beside itself to append to it: " + why +
                      "; the file is unchanged");
}

#if defined(_WIN32)
// Gives the copy the file's own list of who may do what, where the system
// lets this user: a new file has its folder's.
void keep_access(const std::wstring& from, std::wstring to) {
  PACL list = nullptr;
  PSECURITY_DESCRIPTOR held = nullptr;
  if (::GetNamedSecurityInfoW(from.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr,
                              &list, nullptr, &held) != ERROR_SUCCESS) {
    return;
  }
  SECURITY_DESCRIPTOR_CONTROL control = 0;
  DWORD revision = 0;
  if (::GetSecurityDescriptorControl(held, &control, &revision)) {
    const bool own = (control & SE_DACL_PROTECTED) != 0;   // takes nothing from the folder
    (void)::SetNamedSecurityInfoW(&to[0], SE_FILE_OBJECT,
                                  DACL_SECURITY_INFORMATION | (own ? PROTECTED_DACL_SECURITY_INFORMATION
                                                                   : UNPROTECTED_DACL_SECURITY_INFORMATION),
                                  nullptr, nullptr, list, nullptr);
  }
  ::LocalFree(held);
}

void copy_file(const std::string& src, const std::string& dst) {
  std::error_code ec;
  const fs::path from = fs::u8path(src), to = fs::u8path(dst);
  fs::copy_file(from, to, fs::copy_options::none, ec);
  if (!ec) fs::permissions(to, fs::status(from, ec).permissions(), ec);
  if (ec) cannot_copy(src, dst, ec.message());
  keep_access(from.wstring(), to.wstring());
}
#else
// Gives the copy open as `fd` its original's group, its owner where the
// system lets this process, and its permissions, so that a shared file stays
// its group's after an append. When the group cannot be kept, the copy's own
// group gets what everyone else has: the original's permissions for its group
// were not given to another.
bool keep_owner(const struct stat& from, int fd) {
  struct stat to{};
  if (::fstat(fd, &to) != 0) return false;
  mode_t mode = from.st_mode & 07777;
  if ((from.st_uid != to.st_uid || from.st_gid != to.st_gid) &&
      ::fchown(fd, from.st_uid, from.st_gid) != 0 &&
      ::fchown(fd, static_cast<uid_t>(-1), from.st_gid) != 0) {
    mode = (mode & 0707) | ((mode & 07) << 3);
  }
  return ::fchmod(fd, mode) == 0;   // after chown, which can clear bits of it
}

// Gives the copy its original's owner, group and permissions again when they
// changed since it was made. Empty, or why it cannot.
std::string keep_owner_now(const std::string& original, const std::string& copy) {
  struct stat from{}, to{};
  const int fd = ::open(copy.c_str(), O_RDONLY | O_CLOEXEC);
  bool ok = fd >= 0 && ::stat(original.c_str(), &from) == 0 && ::fstat(fd, &to) == 0;
  if (ok && (from.st_uid != to.st_uid || from.st_gid != to.st_gid || ((from.st_mode ^ to.st_mode) & 07777) != 0)) {
    ok = keep_owner(from, fd) && ::fsync(fd) == 0;
  }
  const std::string why = ok ? std::string() : os_error();
  if (fd >= 0) ::close(fd);
  return why;
}
#endif

// A checksum of a file's bytes that takes far less time than reading them:
// four sums of 64-bit words, each step one that gives two sums, or two words,
// different results. It finds changes, not attacks.
class Checksum {
 public:
  // Every block but the last is a multiple of 32 bytes.
  void add(const char* data, std::size_t n) {
    std::size_t at = 0;
    for (; at + 32 <= n; at += 32) mix(data + at);
    if (at < n) {
      char last[32] = {};
      std::memcpy(last, data + at, n - at);
      mix(last);
    }
    bytes_ += n;
  }
  std::uint64_t value() const {
    std::uint64_t all = bytes_;
    for (const std::uint64_t one : sums_) all = step(all, one);
    return all;
  }

 private:
  static std::uint64_t step(std::uint64_t sum, std::uint64_t word) {
    sum = (sum ^ word) * 0x9E3779B185EBCA87u;
    // Multiplied again: the top bit of a product is that of the sum alone.
    return ((sum << 31) | (sum >> 33)) * 0xC2B2AE3D27D4EB4Fu;
  }
  void mix(const char* data) {
    std::uint64_t words[4];
    std::memcpy(words, data, sizeof words);
    for (int k = 0; k < 4; ++k) sums_[k] = step(sums_[k], words[k]);
  }
  std::uint64_t sums_[4] = {1, 2, 3, 4};
  std::uint64_t bytes_ = 0;
};

#if defined(_WIN32)
std::optional<std::uint64_t> checksum(const std::string& path) {
  std::ifstream in(fs::u8path(path), std::ios::binary);
  std::vector<char> block(std::size_t(1) << 20);
  Checksum sum;
  while (in) {
    in.read(block.data(), static_cast<std::streamsize>(block.size()));
    sum.add(block.data(), static_cast<std::size_t>(in.gcount()));
  }
  if (in.bad() || !in.eof()) return std::nullopt;
  return sum.value();
}
#else
// Reads the file open as `in` from its start and gives each block to `take`,
// which returns false to stop. The checksum of what was read, or none.
template <class Take>
std::optional<std::uint64_t> read_all(int in, Take take) {
  std::vector<char> block(std::size_t(1) << 20);
  Checksum sum;
  off_t at = 0;
  for (;;) {
    std::size_t held = 0;
    while (held < block.size()) {   // whole blocks, as the checksum needs, however the reads come
      const ssize_t n = ::pread(in, block.data() + held, block.size() - held, at);
      if (n < 0 && errno == EINTR) continue;
      if (n < 0) return std::nullopt;
      if (n == 0) break;
      held += static_cast<std::size_t>(n);
      at += n;
    }
    if (held != 0 && !take(block.data(), held)) return std::nullopt;
    sum.add(block.data(), held);
    if (held < block.size()) return sum.value();
  }
}

std::optional<std::uint64_t> checksum(int in) {
  return read_all(in, [](const char*, std::size_t) { return true; });
}

// The checksum of the file at `path` now, or none when it cannot be read.
std::optional<std::uint64_t> checksum(const std::string& path) {
  const int in = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (in < 0) return std::nullopt;
  const auto sum = checksum(in);
  ::close(in);
  return sum;
}

// Clones the file open as `in` to the empty one open as `out`, where the
// filesystem can.
bool cloned(int in, int out) {
#if defined(__linux__) && defined(FICLONE)
  return ::ioctl(out, FICLONE, in) == 0;
#else
  (void)in;
  (void)out;
  return false;
#endif
}

// A clone of the unchanged bytes, open and without a name, so that it is
// gone when the session is. Returns -1 where cloning is unavailable.
int second_clone(const std::string& copy, const std::string& target) {
  const std::string name = target + kCopySuffix + hex8();
#if defined(__APPLE__)
  if (::clonefile(copy.c_str(), name.c_str(), 0) != 0) return -1;
  const int fd = ::open(name.c_str(), O_RDONLY | O_CLOEXEC);
  ::unlink(name.c_str());
#else
  int fd = ::open(name.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  if (fd < 0) return -1;
  ::unlink(name.c_str());
  const int in = ::open(copy.c_str(), O_RDONLY | O_CLOEXEC);
  if (in < 0 || !cloned(in, fd)) {
    ::close(fd);
    fd = -1;
  }
  if (in >= 0) ::close(in);
#endif
  return fd;
}

// Copies the bytes of `in` to `out`, as a clone where the filesystem makes
// one. `sum` is the checksum of a copy that was read, and none of a clone.
bool copy_bytes(int in, int out, std::optional<std::uint64_t>& sum) {
  if (cloned(in, out)) return true;
  sum = read_all(in, [&](const char* data, std::size_t n) {
    for (std::size_t done = 0; done < n;) {
      const ssize_t w = ::write(out, data + done, n - done);
      if (w < 0 && errno != EINTR) return false;
      if (w > 0) done += static_cast<std::size_t>(w);
    }
    return true;
  });
  return sum.has_value();
}

// A copy of `src` at `dst`, which does not exist yet. It is this user's alone
// until its owner, group and permissions are set. Returns what copy_bytes
// gives as `sum`.
std::optional<std::uint64_t> copy_file(const std::string& src, const std::string& dst) {
  struct stat from{};
  const int in = ::open(src.c_str(), O_RDONLY | O_CLOEXEC);
  if (in < 0 || ::fstat(in, &from) != 0) {
    const std::string why = os_error();
    if (in >= 0) ::close(in);
    cannot_copy(src, dst, why);
  }
  bool copied = false;
#if defined(__APPLE__)
  copied = ::clonefile(src.c_str(), dst.c_str(), 0) == 0;
#endif
  std::optional<std::uint64_t> sum;
  const int out = copied ? ::open(dst.c_str(), O_RDONLY | O_CLOEXEC)
                         : ::open(dst.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  bool ok = out >= 0 && keep_owner(from, out) && (copied || copy_bytes(in, out, sum));
  std::string why = ok ? std::string() : os_error();
  if (out >= 0 && ::close(out) != 0 && ok) {
    ok = false;
    why = os_error();
  }
  ::close(in);
  if (!ok) cannot_copy(src, dst, why);
  return sum;
}
#endif

}  // namespace

std::unique_ptr<AppendSession> AppendSession::lock(const std::string& path,
                                                    const std::vector<std::string>& sources) {
  std::error_code ec;
  const fs::path given = fs::u8path(path);
  if (!fs::exists(given, ec)) throw Error("E1", "there is no file \"" + path + "\"");
  const fs::path target = fs::canonical(given, ec);
  if (ec) throw Error("E1", "cannot open \"" + path + "\": " + ec.message());
  std::unique_ptr<AppendSession> s(new AppendSession());
  s->target_ = target.u8string();
  // The copy that replaces the file needs no permission on the file itself,
  // so a file this user may not write is refused here.
#if defined(_WIN32)
  const bool writable = (fs::status(target, ec).permissions() & fs::perms::owner_write) != fs::perms::none;
  const std::string why = "it is read-only";
#else
  const bool writable = ::access(s->target_.c_str(), W_OK) == 0;
  const std::string why = os_error();
#endif
  if (!writable) throw Error("", "cannot append to \"" + path + "\": " + why);
  s->lock_path_ = s->target_ + kLockSuffix;
  // Both the lock and a stopped copy can be removed before a join has
  // read all its sources. Compare the files, including through links.
  auto protect_sources = [&](const fs::path& reserved) {
    std::error_code ignored;
    for (const auto& source : sources) {
      if (fs::equivalent(fs::u8path(source), reserved, ignored)) {
        throw Error("", "the source \"" + source + "\" is at \"" + reserved.u8string() +
                            "\", a name reserved for appending. Move or rename it first");
      }
    }
  };
  protect_sources(fs::u8path(s->lock_path_));
#if defined(_WIN32)
  // Opened without sharing and deleted when its handle closes, the process's
  // end included: a second session cannot open it.
  HANDLE h = ::CreateFileW(fs::u8path(s->lock_path_).wstring().c_str(), GENERIC_READ | DELETE, 0,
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
    if (fd < 0 && errno == EACCES) {
      fd = ::open(s->lock_path_.c_str(), O_RDONLY | O_CLOEXEC);
      if (fd < 0 && errno == ENOENT) errno = EACCES;   // no lock file: the folder refused one
    }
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
  // Before anything is read from the file, so that a change from here on is one.
  std::string unknown = state_of(s->target_, s->original_);
  if (unknown.empty() && !s->original_.exists) unknown = "it is gone";
  if (!unknown.empty()) throw Error("E1", "cannot open \"" + path + "\": " + unknown);
  // Every copy beside the file is a stopped session's: a live one would hold
  // the lock.
  const std::string prefix = target.filename().u8string() + kCopySuffix;
  for (const auto& entry : fs::directory_iterator(target.parent_path(), ec)) {
    const std::string name = entry.path().filename().u8string();
    if (name.size() == prefix.size() + 8 && name.compare(0, prefix.size(), prefix) == 0 &&
        is_hex8(name.substr(prefix.size()))) {
      protect_sources(entry.path());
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

void AppendSession::remember() {
#if defined(_WIN32)
  sum_ = checksum(target_);
#else
  // A clone holds the old bytes without reading the whole file at open.
  clone_ = second_clone(target_, target_);
  if (clone_ < 0) sum_ = checksum(target_);
#endif
  std::string unknown;
  if (change(unknown, true) != Change::None) {
    throw Error("", "the study changed while opening \"" + target_ + "\" to add runs. Open it again");
  }
}

std::uint64_t AppendSession::original_sum() {
#if !defined(_WIN32)
  if (!sum_ && clone_ >= 0) sum_ = checksum(clone_);
#endif
  if (!sum_) throw Error("", "cannot check the original contents of \"" + target_ + "\" to resume its runs");
  return *sum_;
}

bool AppendSession::time_moved() {
  const auto before = original_.modified;
  std::string unknown;
  return change(unknown) == Change::None && original_.modified != before;
}

AppendSession::Change AppendSession::change(std::string& unknown, bool opening) {
  FileState now;
  unknown = state_of(target_, now);
  if (!unknown.empty()) return Change::Unknown;
  if (!now.exists) return Change::Gone;
  if (now.size != original_.size) return Change::Replaced;
  const bool same_file = now.same_file(original_);
  if (same_file && now.modified == original_.modified) return Change::None;
  // The checksum is of what was copied, and not of what was read from the file before.
  if (opening) return Change::Replaced;
#if !defined(_WIN32)
  // A time or a number alone can move with nothing written: `touch`, a server
  // that sets the time after a file is closed, a filesystem that makes its
  // numbers up. The bytes settle it, unless the file changed as they were read.
  if (!sum_ && clone_ >= 0) sum_ = checksum(clone_);
#endif
  if (sum_ && checksum(target_) == sum_) {
    FileState after;
    unknown = state_of(target_, after);
    if (!unknown.empty()) return Change::Unknown;
    if (!after.exists) return Change::Gone;
    if (after.same_file(now) && after.size == now.size && after.modified == now.modified &&
        after.touched == now.touched) {
      original_ = now;
      return Change::None;
    }
  }
  return Change::Replaced;
}

const std::string& AppendSession::place() {
  for (int attempt = 0; copy_path_.empty(); ++attempt) {
    std::string candidate = target_ + kCopySuffix + hex8();
    std::error_code ec;
    if (fs::exists(fs::u8path(candidate), ec)) {
      if (attempt > 16) throw Error("", "cannot name a copy of \"" + target_ + "\"");
      continue;
    }
    copy_path_ = std::move(candidate);   // before it is made: it is removed whatever comes
  }
  return copy_path_;
}

const std::string& AppendSession::copy() {
  if (copy_path_.empty()) {
    (void)place();
#if defined(_WIN32)
    copy_file(target_, copy_path_);
#else
    sum_ = copy_file(target_, copy_path_);
    if (!sum_) clone_ = second_clone(copy_path_, target_);
#endif
    ++copies;
  }
  // What was checked before the copy was made is what was copied.
  std::string unknown;
  const Change changed = change(unknown, true);
  if (changed == Change::Unknown) cannot_copy(target_, copy_path_, unknown);
  if (changed != Change::None) {
    throw Error("", "another program changed \"" + target_ + "\" while it was being opened to append "
                    "to; open it again when that program is done");
  }
  return copy_path_;
}

void AppendSession::keep_copy(Change changed) {
  std::string kept = target_ + kKeptSuffix + copy_path_.substr(copy_path_.size() - 8), note;
#if defined(_WIN32)
  const std::wstring from = fs::u8path(copy_path_).wstring(), to = fs::u8path(kept).wstring();
  const bool named = error_after_waiting([&] { return ::MoveFileExW(from.c_str(), to.c_str(), 0) != 0; }) == 0;
#else
  const bool named = ::rename(copy_path_.c_str(), kept.c_str()) == 0;
#endif
  if (!named) {
    kept = copy_path_;
    note = "; rename it before the next append to this file, which removes it";
  }
  ended_ = true;   // the copy is the caller's now
  release();
#if !defined(_WIN32)
  (void)sync_path(fs::u8path(target_).parent_path().u8string());
#endif
  throw Error("", "another program " +
                      std::string(changed == Change::Gone ? "moved or deleted" : "replaced or changed") + " \"" +
                      target_ + "\" while it was open to append to, so the added runs did not go into it. "
                      "The earlier file with the added runs is \"" + kept + "\"" + note);
}

std::string AppendSession::publish(bool added) {
  auto unchanged = [&](const std::string& what, const std::string& why) {
    return Error("", "cannot " + what + ": " + why + "; \"" + target_ +
                         "\" is unchanged: close again to retry, or give up and leave it as it was");
  };
  // Asked last, just before the copy replaces the file: whether it still may.
  // When it may not, a copy with runs is kept, and one without is no loss.
  auto may_replace = [&] {
    std::string unknown;
    const Change changed = change(unknown);
    if (changed == Change::Unknown) throw unchanged("check whether another program changed the file", unknown);
    if (changed != Change::None && added) keep_copy(changed);
    return changed == Change::None;
  };
  auto need_found = [&] {
    std::error_code ec;
    FileState now;
    if (!fs::exists(fs::u8path(copy_path_), ec) && !ec && state_of(target_, now).empty() && !now.exists) {
      throw Error("", "cannot find \"" + target_ + "\" or the copy of it that has the added runs, \"" +
                          copy_path_ + "\": was their folder moved, or is its drive away? Put it back and "
                          "close again. If you cannot, rename the copy before the next append to this "
                          "file, which removes it");
    }
  };
#if defined(_WIN32)
  const std::wstring from = fs::u8path(copy_path_).wstring();
  const std::wstring to = fs::u8path(target_).wstring();
  DWORD error = flush_error(from);
  if (error != 0) {
    need_found();
    throw unchanged("write the appended copy to disk", windows_reason(error));
  }
  // A reader holding the file open blocks the rename while it does.
  bool may = true;
  error = error_after_waiting([&] {
    may = may_replace();
    return !may || ::MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
  });
  if (!may) return {};   // the session's end removes the copy
  if (error != 0) throw unchanged("replace the file with its appended copy", windows_reason(error));
  ended_ = true;
  release();
  return {};
#else
  // Named now: once the file is replaced, nothing may be refused.
  const std::string folder = fs::u8path(target_).parent_path().u8string();
  std::string why = sync_path(copy_path_);
  if (!why.empty()) {
    need_found();
    throw unchanged("write the appended copy to disk", why);
  }
  if (!may_replace()) return {};   // the session's end removes the copy
  why = keep_owner_now(target_, copy_path_);
  if (!why.empty()) throw unchanged("give the appended copy the file's permissions", why);
  if (::rename(copy_path_.c_str(), target_.c_str()) != 0) {
    throw unchanged("replace the file with its appended copy", os_error());
  }
  ended_ = true;
  release();
  why = sync_path(folder);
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
  if (clone_ >= 0) ::close(clone_);
  clone_ = -1;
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
  if (!ended_ && !copy_path_.empty()) {
    try {
      std::error_code ignored;
      fs::remove(fs::u8path(copy_path_), ignored);
    } catch (...) {   // no memory for its path: the next session removes it
    }
  }
  release();
}

}  // namespace internal
}  // namespace gamut_core
