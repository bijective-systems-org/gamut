// A study built straight into its new file: values supplied in parts go to
// the disk as they come, so the study can be larger than memory (SPEC.md
// 2.8). Internal.
#ifndef GAMUT_EXCHANGE_SPOOL_HPP
#define GAMUT_EXCHANGE_SPOOL_HPP

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "slabs.hpp"
#include "storage.hpp"
#include "stored.hpp"
#include "study.hpp"

namespace gamut_core {
namespace exchange {

// The staged file of a study to be published at path(). It is removed with
// the last array that lies in it, unless it was published.
class Spool {
 public:
  // Refuses an occupied path, and a version other than the marked ones.
  static std::shared_ptr<Spool> begin(const std::string& path, const WriteOptions& options);
  // A further file beside a finished one, for what its study is given later.
  std::shared_ptr<Spool> next() const;
  Spool(const Spool&) = delete;
  Spool& operator=(const Spool&) = delete;

  const std::string& path() const { return path_; }
  const std::string& staged() const { return staged_; }
  const WriteOptions& options() const { return options_; }
  internal::File& file() { return *open_->file; }
  const std::shared_ptr<OpenFile>& open() const { return open_; }

  // Ends the writing: the file is closed and opened again to be read, so the
  // study keeps its values whether it is published or not. It is open before
  // it has its name, and so remains this file whatever happens at the path.
  void finish();
  bool finished() const { return finished_; }
  // How many datasets it keeps for its study, and taking back those after the first `n`.
  std::size_t kept() const { return kept_.size(); }
  void keep(const std::string& dataset) { kept_.push_back(dataset); }
  void take_back(std::size_t n);

  // Ends the writing without closing the file, after a failure.
  void retire() { finished_ = true; }
  // That the staged file is the one at path() now, or that it is not.
  void published() noexcept;
  void unpublished() noexcept;

 private:
  Spool() = default;
  void open_again(const std::string& path);
  static std::shared_ptr<Spool> in(const std::string& path, const std::string& staged,
                                   const WriteOptions& options);
  std::string path_, staged_;
  WriteOptions options_;
  std::shared_ptr<OpenFile> open_;
  std::vector<std::string> kept_;
  bool finished_ = false;
};

// Where a study being built puts a large array: its spool, a further one when
// that is finished, or null for a study in memory.
std::shared_ptr<Spool> spool_for(const Study& study);

// One dataset of a spool, written from its start to its end.
template <class T>
class SpoolWriter {
 public:
  SpoolWriter(std::shared_ptr<Spool> spool, std::string name, DType dtype,
              std::vector<hsize_t> shape);
  // Removes the dataset unless keep() was called.
  ~SpoolWriter();
  SpoolWriter(const SpoolWriter&) = delete;
  SpoolWriter& operator=(const SpoolWriter&) = delete;

  std::size_t written() const { return written_; }
  // Refuses to go on after a write that failed, as on a full disk.
  void need_whole() const;
  void append(const T* values, std::size_t n);
  // `n` times `value`.
  void append_same(T value, std::size_t n);
  // The values as an array of the study, once all are written; and that a
  // study holds it now.
  Array<T> array() const;
  void keep() {
    spool_->keep(path_);
    kept_ = true;
  }

 private:
  void put(const T* values, std::size_t n);
  void write(const T* values);

  std::shared_ptr<Spool> spool_;
  std::string path_;
  DType dtype_;
  std::vector<hsize_t> shape_;
  Slabs slabs_;
  std::vector<T> held_;   // values of the block being filled
  std::size_t written_ = 0;
  Checksum sum_;
  bool kept_ = false;
  bool failed_ = false;   // a write did, so what is stored is unknown
};

// Whether the values of `a` are already in the dataset `name` of `file`.
template <class T>
bool spooled_in(const Array<T>& a, const internal::File& file, const std::string& path) {
  const auto* stored = dynamic_cast<const StoredArray<T>*>(a.source());
  return stored != nullptr && stored->is_in(file, path);
}

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_SPOOL_HPP
