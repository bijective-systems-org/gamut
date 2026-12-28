// Which file is at a path, and whether it was written: what an append asks of
// the file it replaces, and a writer that gives up of the file it removes.
#pragma once

#include <cstdint>
#include <string>
#include <utility>

namespace gamut_core {
namespace internal {

struct FileState {
  bool exists = false;
  bool named = true;       // whether the file still has a name anywhere; true where the system does not say
  std::uint64_t device = 0, id = 0, size = 0;
  std::pair<std::int64_t, std::int64_t> modified;
  // When anything about it changed last, its names included; no program sets
  // this. Nothing on Windows.
  std::pair<std::int64_t, std::int64_t> touched;

  // The same file, whatever was written to it meanwhile.
  bool same_file(const FileState& o) const { return exists && o.exists && device == o.device && id == o.id; }
};

// What is at `path` now, or nothing there. Empty, or why it cannot be told.
std::string state_of(const std::string& path, FileState& state);
// The file open as `fd`; nothing there when the system does not say.
FileState state_of(int fd);

}  // namespace internal
}  // namespace gamut_core
