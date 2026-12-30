#include "run_log.hpp"

#include <zlib.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <system_error>
#include <utility>

#include "gamut/gamut.h"
#include "held.hpp"
#include "types.hpp"

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace gamut_core {
namespace internal {

namespace {

// The last digit is the version of what follows.  The numbers are those of the computer, which the
// first record's kind shows.
const char kStart[] = "Gamut: runs of a study that is not closed, 2\n";
const std::size_t kStartBytes = sizeof kStart - 1;
const std::size_t kHeadBytes = 16, kTailBytes = 8;
const std::size_t kBlock = std::size_t(1) << 20;

std::string in_quotes(const std::string& path) { return "\"" + path + "\""; }

std::uint32_t added(std::uint32_t sum, const void* data, std::size_t n) {
  return static_cast<std::uint32_t>(crc32_z(sum, static_cast<const Bytef*>(data), n));
}

Error busy(const std::string& path) {
  return Error("", in_quotes(path) + " has the runs of a study that another program is writing now; wait until it is done");
}

#if defined(_WIN32)
HANDLE handle(void* f) { return static_cast<HANDLE>(f); }
std::string reason(DWORD e) { return windows_reason(e); }
#else
std::string reason(int e) { return std::strerror(e); }

// Whoever asks whether a program has the file (left_at) holds it for a moment.
bool locked(int fd) {
  for (int attempt = 0; ::flock(fd, LOCK_EX | LOCK_NB) != 0; ++attempt) {
    if (errno != EWOULDBLOCK || attempt == 20) return false;
    ::usleep(10000);
  }
  return true;
}
#endif

}  // namespace

#if defined(_WIN32)
namespace {
// Shared to read alone: no second program gets it to write.  0, or why not.
DWORD open_alone(const std::string& path, DWORD how, HANDLE& h) {
  h = ::CreateFileW(fs::u8path(path).wstring().c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, FILE_SHARE_READ,
                    nullptr, how, FILE_ATTRIBUTE_NORMAL, nullptr);
  return h == INVALID_HANDLE_VALUE ? ::GetLastError() : 0;
}
}  // namespace

std::unique_ptr<RunLog> RunLog::begin(const std::string& path, const std::string& shown) {
  std::unique_ptr<RunLog> log(new RunLog());
  log->path_ = path;
  log->shown_ = shown;
  HANDLE h = INVALID_HANDLE_VALUE;
  const DWORD e = open_alone(path, CREATE_NEW, h);
  if (e != 0) throw Error("", "cannot create " + in_quotes(shown) + ", which keeps the runs until the study is closed: " + reason(e));
  log->file_ = h;
  try {
    log->write(kStart, kStartBytes, 0);
  } catch (...) {
    log->remove();
    throw;
  }
  log->end_ = kStartBytes;
  return log;
}

std::unique_ptr<RunLog> RunLog::take(const std::string& path, const std::string& shown) {
  std::unique_ptr<RunLog> log(new RunLog());
  log->path_ = path;
  log->shown_ = shown;
  HANDLE h = INVALID_HANDLE_VALUE;
  const DWORD e = open_alone(path, OPEN_EXISTING, h);
  if (e == ERROR_SHARING_VIOLATION) throw busy(shown);
  if (e != 0) throw Error("", "cannot open " + in_quotes(shown) + ": " + reason(e));
  log->file_ = h;
  return log;
}

bool RunLog::left_at(const std::string& path) {
  HANDLE h = INVALID_HANDLE_VALUE;
  if (open_alone(path, OPEN_EXISTING, h) != 0) return false;
  ::CloseHandle(h);
  return true;
}

RunLog::~RunLog() {
  if (file_ == nullptr) return;
  if (begun_) {
    try {
      drop();
    } catch (const std::exception&) {   // whoever takes it cuts what follows the last whole record
    }
  }
  ::CloseHandle(handle(file_));
}

void RunLog::remove() {
  if (file_ == nullptr) return;
  FILE_DISPOSITION_INFO gone{};
  gone.DeleteFile = TRUE;
  const bool ok = ::SetFileInformationByHandle(handle(file_), FileDispositionInfo, &gone, sizeof gone) != 0;
  const DWORD e = ok ? 0 : ::GetLastError();
  ::CloseHandle(handle(file_));
  file_ = nullptr;
  if (!ok) throw Error("", "cannot remove " + in_quotes(shown_) + ": " + reason(e));
}

void RunLog::write(const void* data, std::size_t n, std::uint64_t at) {
  const auto* p = static_cast<const unsigned char*>(data);
  while (n > 0) {
    OVERLAPPED where{};
    where.Offset = static_cast<DWORD>(at & 0xffffffffu);
    where.OffsetHigh = static_cast<DWORD>(at >> 32);
    DWORD done = 0;
    if (!::WriteFile(handle(file_), p, static_cast<DWORD>(std::min(n, kBlock)), &done, &where) || done == 0) {
      const DWORD e = ::GetLastError();
      throw Error("", "cannot write to " + in_quotes(shown_) + ", which keeps the runs until the study is closed: " + reason(e));
    }
    p += done;
    n -= done;
    at += done;
  }
}

std::size_t RunLog::read_some(void* out, std::size_t n, std::uint64_t at) const {
  OVERLAPPED where{};
  where.Offset = static_cast<DWORD>(at & 0xffffffffu);
  where.OffsetHigh = static_cast<DWORD>(at >> 32);
  DWORD done = 0;
  if (!::ReadFile(handle(file_), out, static_cast<DWORD>(std::min(n, kBlock)), &done, &where)) {
    const DWORD e = ::GetLastError();
    if (e == ERROR_HANDLE_EOF) return 0;
    throw Error("", "cannot read " + in_quotes(shown_) + ": " + reason(e));
  }
  return done;
}

void RunLog::cut(std::uint64_t to) {
  LARGE_INTEGER end;
  end.QuadPart = static_cast<LONGLONG>(to);
  if (!::SetFilePointerEx(handle(file_), end, nullptr, FILE_BEGIN) || !::SetEndOfFile(handle(file_))) {
    const DWORD e = ::GetLastError();
    throw Error("", "cannot take back what was begun in " + in_quotes(shown_) + ": " + reason(e));
  }
}
#else
std::unique_ptr<RunLog> RunLog::begin(const std::string& path, const std::string& shown) {
  std::unique_ptr<RunLog> log(new RunLog());
  log->path_ = path;
  log->shown_ = shown;
  log->file_ = ::open(path.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
  if (log->file_ < 0) {
    throw Error("", "cannot create " + in_quotes(shown) + ", which keeps the runs until the study is closed: " + reason(errno));
  }
  // Where the filesystem has no locks this program writes alone all the same, since it made the file.
  // Whoever would take it then is refused.
  (void)locked(log->file_);
  try {
    log->write(kStart, kStartBytes, 0);
  } catch (...) {
    log->remove();
    throw;
  }
  log->end_ = kStartBytes;
  return log;
}

std::unique_ptr<RunLog> RunLog::take(const std::string& path, const std::string& shown) {
  std::unique_ptr<RunLog> log(new RunLog());
  log->path_ = path;
  log->shown_ = shown;
  log->file_ = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
  if (log->file_ < 0) throw Error("", "cannot open " + in_quotes(shown) + ": " + reason(errno));
  if (!locked(log->file_)) {
    const int e = errno;
    if (e == EWOULDBLOCK) throw busy(shown);
    throw Error("", "cannot lock " + in_quotes(shown) + ": " + reason(e) + ". Without a lock nothing shows whether a program is still "
                    "writing it; copy it and its study to a drive of this computer");
  }
  // A program that closed its study meanwhile has removed the file.
  struct stat held{}, now{};
  if (::fstat(log->file_, &held) != 0 || ::stat(path.c_str(), &now) != 0 || held.st_dev != now.st_dev || held.st_ino != now.st_ino) {
    throw busy(shown);
  }
  return log;
}

bool RunLog::left_at(const std::string& path) {
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) return false;
  const bool free = ::flock(fd, LOCK_SH | LOCK_NB) == 0;
  ::close(fd);
  return free;
}

RunLog::~RunLog() {
  if (file_ < 0) return;
  if (begun_) {
    try {
      drop();
    } catch (const std::exception&) {   // whoever takes it cuts what follows the last whole record
    }
  }
  ::close(file_);
}

void RunLog::remove() {
  if (file_ < 0) return;
  // Removed while it is locked, so nobody takes it.
  const bool ok = ::unlink(path_.c_str()) == 0 || errno == ENOENT;
  const int e = errno;
  ::close(file_);
  file_ = -1;
  if (!ok) throw Error("", "cannot remove " + in_quotes(shown_) + ": " + reason(e));
}

void RunLog::write(const void* data, std::size_t n, std::uint64_t at) {
  const auto* p = static_cast<const unsigned char*>(data);
  while (n > 0) {
    const ssize_t done = ::pwrite(file_, p, std::min(n, std::size_t(1) << 30), static_cast<off_t>(at));
    if (done < 0 && errno == EINTR) continue;
    if (done <= 0) {
      const int e = done == 0 ? ENOSPC : errno;
      throw Error("", "cannot write to " + in_quotes(shown_) + ", which keeps the runs until the study is closed: " + reason(e));
    }
    p += done;
    n -= static_cast<std::size_t>(done);
    at += static_cast<std::uint64_t>(done);
  }
}

std::size_t RunLog::read_some(void* out, std::size_t n, std::uint64_t at) const {
  for (;;) {
    const ssize_t done = ::pread(file_, out, std::min(n, std::size_t(1) << 30), static_cast<off_t>(at));
    if (done < 0 && errno == EINTR) continue;
    if (done < 0) throw Error("", "cannot read " + in_quotes(shown_) + ": " + reason(errno));
    return static_cast<std::size_t>(done);
  }
}

void RunLog::cut(std::uint64_t to) {
  if (::ftruncate(file_, static_cast<off_t>(to)) != 0) {
    throw Error("", "cannot take back what was begun in " + in_quotes(shown_) + ": " + reason(errno));
  }
}
#endif

std::string RunLog::what_is_beside(const std::string& study) {
  std::error_code ec;
  const std::string path = beside(study);
  if (!fs::exists(fs::u8path(path), ec) || ec) return "";
  if (!left_at(path)) return "; a program is writing it now, and its runs so far are in " + in_quotes(path);
  return "; " + in_quotes(path) + " has the finished runs of a program that stopped before it closed the study. Open " + in_quotes(study) +
         " to add runs, which finishes it with those too";
}

std::uint32_t RunLog::sum(const void* data, std::size_t n) { return added(0, data, n); }

void RunLog::open(std::uint64_t kind) {
  begun_ = true;
  record_ = 0;
  held_.clear();
  at_ = end_;
  const std::uint64_t head[2] = {kind, 0};   // the length is not known yet, and 0 is no record's
  put(head, sizeof head);
  record_ = 0;
}

void RunLog::put(const void* data, std::size_t n) {
  if (n == 0) return;
  record_ = added(record_, data, n);
  marked_ = added(marked_, data, n);
  if (n >= kBlock) {
    flush();
    write(data, n, at_);
    at_ += n;
    return;
  }
  const auto* p = static_cast<const unsigned char*>(data);
  held_.insert(held_.end(), p, p + n);
  if (held_.size() >= kBlock) flush();
}

void RunLog::flush() {
  if (held_.empty()) return;
  write(held_.data(), held_.size(), at_);
  at_ += held_.size();
  held_.clear();
}

std::uint64_t RunLog::mark() {
  marked_ = 0;
  return at_ + held_.size();
}

Kept RunLog::since(std::uint64_t mark) { return {mark, at_ + held_.size() - mark, marked_}; }

void RunLog::close() {
  const std::uint64_t bytes = at_ + held_.size() - end_ - kHeadBytes;
  const std::uint64_t sum = record_;
  put(&sum, sizeof sum);
  if (at_ == end_) {   // all of it is still here
    std::memcpy(held_.data() + 8, &bytes, sizeof bytes);
    flush();
  } else {
    flush();
    write(&bytes, sizeof bytes, end_ + 8);   // last, so that a record with a length is whole
  }
  end_ = at_;
  begun_ = false;
}

void RunLog::drop() {
  if (!begun_) return;
  begun_ = false;
  held_.clear();
  cut(end_);
}

std::vector<unsigned char> RunLog::read(const Kept& what, bool checked) const {
  std::vector<unsigned char> out(static_cast<std::size_t>(what.bytes));
  std::size_t got = 0;
  while (got < out.size()) {
    const std::size_t n = read_some(out.data() + got, out.size() - got, what.at + got);
    if (n == 0) break;
    got += n;
  }
  if (got != out.size() || (checked && added(0, out.data(), out.size()) != what.sum)) {
    throw Error("", in_quotes(shown_) + ", which keeps the runs of the study, is not as it was written: it was changed or its drive is "
                    "damaged");
  }
  return out;
}

void RunLog::each(const std::function<void(std::uint64_t kind, const Kept& what)>& take) {
  std::vector<unsigned char> start(kStartBytes);
  std::size_t got = 0;
  for (std::size_t n = 1; got < start.size() && n > 0; got += n) n = read_some(start.data() + got, start.size() - got, got);
  if (got < start.size() && std::memcmp(start.data(), kStart, got) == 0) return;   // stopped as it was made
  if (std::memcmp(start.data(), kStart, kStartBytes) != 0) {
    throw Error("", in_quotes(shown_) + " is not what Gamut " + gamut_version() + " keeps the runs of an unfinished study in; it was made by another "
                    "version, or by another program");
  }
  end_ = kStartBytes;
  std::vector<unsigned char> block(kBlock);
  const auto whole = [&](void* out, std::size_t n, std::uint64_t at) {
    std::size_t done = 0;
    while (done < n) {
      const std::size_t some = read_some(static_cast<unsigned char*>(out) + done, n - done, at + done);
      if (some == 0) return false;
      done += some;
    }
    return true;
  };
  for (;;) {
    std::uint64_t head[2] = {0, 0};
    if (!whole(head, sizeof head, end_) || head[1] == 0 || head[1] > (std::uint64_t(1) << 60)) break;
    const std::uint64_t first = end_ + kHeadBytes;
    std::uint32_t sum = 0;
    std::uint64_t at = first;
    const std::uint64_t last = first + head[1];
    bool good = true;
    while (good && at < last) {
      const auto n = static_cast<std::size_t>(std::min<std::uint64_t>(kBlock, last - at));
      good = whole(block.data(), n, at);
      if (good) sum = added(sum, block.data(), n);
      at += n;
    }
    std::uint64_t stored = 0;
    if (!good || !whole(&stored, sizeof stored, last) || stored != sum) break;
    take(head[0], {first, head[1], sum});
    end_ = last + kTailBytes;
  }
  cut(end_);
}

}  // namespace internal
}  // namespace gamut_core
