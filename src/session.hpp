// An append session (spec section 11.5).  Runs are added to a copy beside
// the file, and the copy replaces the file when the session closes, so a
// writer stopped partway leaves the file as it was.  A lock file beside the
// file lets one session at a time append; readers keep the file itself.
// Other programs do not take the lock. A file that one of them replaced or
// changed meanwhile is left as it made it, and the copy is kept beside it.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <utility>

#include "types.hpp"

namespace gamut_core {
namespace internal {

// Which file is at a path, and whether it was written.
struct FileState {
  bool exists = false;
  std::uint64_t device = 0, id = 0, size = 0;
  std::pair<std::int64_t, std::int64_t> modified;
};

class AppendSession {
 public:
  // Takes the append lock of the file at `path` and removes copies that
  // stopped sessions left.  Refuses a file another session is appending to.
  static std::unique_ptr<AppendSession> lock(const std::string& path);
  ~AppendSession();
  AppendSession(const AppendSession&) = delete;
  AppendSession& operator=(const AppendSession&) = delete;

  // Copies the file beside itself (a clone where the filesystem has them)
  // and returns the copy's path, which the session writes.
  const std::string& copy();
  // Makes the copy durable and renames it over the file; until it does the
  // file is unchanged, and it can be called again.  Returns a note when the
  // file was replaced but its folder could not be written to disk.  A
  // session ended unpublished removes its copy.  When another program
  // replaced, changed or removed the file since the lock was taken, the copy
  // is kept under a name of its own, the error says it, and the session ends.
  // When nothing was `added`, the copy goes instead, and nothing is said.
  std::string publish(bool added = true);
  // Whether the session has ended: published, or its copy kept.
  bool ended() const { return ended_; }
  // How many copies sessions of this process have made (for the tests).
  static long long copies_made();

 private:
  AppendSession() = default;
  // What became of the file since the lock was taken; `unknown` says why that
  // cannot be told. `opening`: the copy was only just made.
  enum class Change { None, Replaced, Gone, Unknown };
  Change change(std::string& unknown, bool opening = false);
  [[noreturn]] void keep_copy(Change changed);
  void release();

  std::string target_;      // the file, symbolic links resolved
  std::string lock_path_;
  std::string copy_path_;
  FileState original_;
  bool ended_ = false;
#ifdef _WIN32
  void* handle_ = nullptr;  // the lock file, deleted when this handle closes
#else
  int fd_ = -1;
  std::int64_t sum_ = -1;   // the original's checksum, where copying it read it
#endif
};

}  // namespace internal
}  // namespace gamut_core
