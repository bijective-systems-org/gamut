// The finished runs of a gamut/2 study that is not closed, in a file beside
// it: each is there when add_run returns, so a program that stops leaves them.
// It is no Gamut file: this library alone reads it, to finish the study, and
// removes it once the study is closed.
//
// After kStart, each record holds its kind and length (8 bytes each),
// the payload and the payload's CRC-32 in 8 bytes. A record cut short
// is one whose run was never accepted.
#ifndef GAMUT_CORE_RUN_LOG_HPP
#define GAMUT_CORE_RUN_LOG_HPP

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace gamut_core {
namespace internal {

// Where something lies in the file, and the checksum of its bytes.
struct Kept {
  std::uint64_t at = 0, bytes = 0;
  std::uint32_t sum = 0;
};

class RunLog {
 public:
  // The file of the study at `study`.
  static std::string beside(const std::string& study) { return study + ".unfinished"; }
  // For a message about a study that is not there: that its runs are, or nothing.
  static std::string what_is_beside(const std::string& study);
  // A new one, which other programs cannot take meanwhile.  Refuses where one is.
  // `shown` is what messages call it.
  static std::unique_ptr<RunLog> begin(const std::string& path, const std::string& shown);
  // The one that a stopped program left.  Refuses one that a program is writing.
  static std::unique_ptr<RunLog> take(const std::string& path, const std::string& shown);
  // Whether there is one at `path` that no program has.
  static bool left_at(const std::string& path);
  ~RunLog();   // keeps the file
  RunLog(const RunLog&) = delete;
  RunLog& operator=(const RunLog&) = delete;

  const std::string& shown() const { return shown_; }
  const std::string& path() const { return path_; }
  // One record: open(), put() any number of times, close().  What fails, as on a
  // full disk, throws, and the file is as it was before open().
  void open(std::uint64_t kind);
  void put(const void* data, std::size_t n);
  void close();
  void drop();                 // takes back a record that was begun
  // What is put between these two.
  std::uint64_t mark();
  Kept since(std::uint64_t mark);

  // The checksum of bytes, as Kept has it.
  static std::uint32_t sum(const void* data, std::size_t n);
  // Gives each whole record in turn, and cuts what a stopped program left after the last.
  void each(const std::function<void(std::uint64_t kind, const Kept& what)>& take);
  // The bytes of something kept.  Refuses those that are not what was put.
  std::vector<unsigned char> read(const Kept& what, bool checked = true) const;
  // How many bytes the file has.
  std::uint64_t size() const { return end_; }
  // Removes the file.
  void remove();

 private:
  RunLog() = default;
  void write(const void* data, std::size_t n, std::uint64_t at);
  std::size_t read_some(void* out, std::size_t n, std::uint64_t at) const;
  void flush();
  void cut(std::uint64_t to);

  std::string path_, shown_;
  std::uint64_t end_ = 0;      // of the last whole record
  bool begun_ = false;
  std::vector<unsigned char> held_;   // put and not written yet, from at_ on
  std::uint64_t at_ = 0;
  std::uint32_t record_ = 0, marked_ = 0;   // checksums, of the record and since mark()
#if defined(_WIN32)
  void* file_ = nullptr;
#else
  int file_ = -1;
#endif
};

}  // namespace internal
}  // namespace gamut_core

#endif  // GAMUT_CORE_RUN_LOG_HPP
