#include "spool.hpp"

#include <hdf5.h>

#include <algorithm>
#include <utility>

#include "capi_common.hpp"
#include "publish.hpp"
#include "types.hpp"

namespace gamut_core {
namespace exchange {

using internal::File;

std::shared_ptr<Spool> Spool::begin(const std::string& path, const WriteOptions& options) {
  if (options.version == Version::V3_0) {
    throw Error("", "a study for Gamut 3.0 is built in memory; build it with gamut_exchange_new");
  }
  return in(path, new_staging_name(path), options);
}

std::shared_ptr<Spool> Spool::next() const {
  return in(path_, further_staging_name(path_), options_);
}

std::shared_ptr<Spool> Spool::in(const std::string& path, const std::string& staged,
                                 const WriteOptions& options) {
  internal::Lock lock(internal::hdf5_mutex());
  std::shared_ptr<Spool> spool(new Spool);
  spool->path_ = path;
  spool->staged_ = staged;
  spool->options_ = options;
  auto file = std::make_shared<File>(File::create_marked(staged, options.level, options.shuffle));
  file->read_marked();
  spool->open_ = std::make_shared<OpenFile>(std::move(file), default_memory());
  spool->open_->temporary = staged;
  return spool;
}

void Spool::finish() {
  finished_ = true;   // also when what follows fails: nothing is added to a half-closed file
  open_->file->close();
#if !defined(_WIN32)
  open_again(staged_);
#endif
}

void Spool::open_again(const std::string& path) {
  auto file = std::make_shared<File>(File::open_read(path));
  file->read_marked();
  file->made_by(*open_->file);
  open_->file = std::move(file);
  open_->settle(open_->file->state());
}

void Spool::take_back(std::size_t n) {
  if (finished_) return;
  internal::Lock lock(internal::hdf5_mutex());
  while (kept_.size() > n) {
    open_->file->remove_link(kept_.back());
    kept_.pop_back();
  }
}

void Spool::unpublished() noexcept {
#if defined(_WIN32)
  try {
    open_again(staged_);
  } catch (const std::exception&) {
  }
#endif
}

void Spool::published() noexcept {
  open_->temporary.clear();
#if defined(_WIN32)
  // An open file cannot be moved there, so it is opened at its new name. If
  // that fails, the study was published all the same, and only its own values
  // can no longer be read through this builder.
  try {
    open_again(path_);
  } catch (const std::exception&) {
  }
#endif
}

std::shared_ptr<Spool> spool_for(const Study& study) {
  if (!study.spool || !study.spool->finished()) return study.spool;
  return study.spool->next();
}

template <class T>
void SpoolWriter<T>::need_whole() const {
  if (!failed_) return;
  throw Error("", "an earlier write to the new file failed; discard what was begun, make room and "
                 "supply it again");
}

template <class T>
SpoolWriter<T>::SpoolWriter(std::shared_ptr<Spool> spool, std::string name, DType dtype,
                            std::vector<hsize_t> shape)
    : spool_(std::move(spool)), path_("/" + name), dtype_(dtype), shape_(std::move(shape)),
      slabs_(sizeof(T), shape_) {
  internal::Lock lock(internal::hdf5_mutex());
  spool_->file().create_dataset(path_, dtype_, 0, shape_, {}, {}, {});
}

template <class T>
SpoolWriter<T>::~SpoolWriter() {
  if (kept_) return;
  internal::Lock lock(internal::hdf5_mutex());
  try {
    spool_->file().remove_link(path_);
  } catch (const std::exception&) {
    // The file cannot be finished then either; whoever tries is told.
  }
}

template <class T>
void SpoolWriter<T>::write(const T* values) {
  internal::Lock lock(internal::hdf5_mutex());
  spool_->file().write_chunks(path_, dtype_, slabs_.start(), slabs_.count(), values,
                              read_threads(slabs_.size() * sizeof(T)));
  sum_.add(values, slabs_.size() * sizeof(T));
  slabs_.next();
}

template <class T>
void SpoolWriter<T>::append(const T* values, std::size_t n) {
  need_whole();
  try {
    put(values, n);
  } catch (...) {
    // HDF5 cannot go on with a file after a write that failed. What it holds
    // can still be read, and what comes next goes to another.
    failed_ = true;
    spool_->retire();
    throw;
  }
}

template <class T>
void SpoolWriter<T>::put(const T* values, std::size_t n) {
  written_ += n;
  while (n > 0) {
    const std::size_t block = slabs_.size();
    if (held_.empty() && n >= block) {
      write(values);
      values += block;
      n -= block;
      continue;
    }
    const std::size_t part = std::min(n, block - held_.size());
    held_.reserve(block);
    held_.insert(held_.end(), values, values + part);
    values += part;
    n -= part;
    if (held_.size() == block) {
      write(held_.data());
      held_.clear();
    }
  }
}

template <class T>
void SpoolWriter<T>::append_same(T value, std::size_t n) {
  const std::vector<T> some(std::min<std::size_t>(n, Array<T>::kBlockBytes / sizeof(T)), value);
  while (n > 0) {
    const std::size_t part = std::min(n, some.size());
    append(some.data(), part);
    n -= part;
  }
}

template <class T>
Array<T> SpoolWriter<T>::array() const {
  need_whole();
  Array<T> out(std::make_shared<StoredArray<T>>(spool_->open(), path_, dtype_, shape_,
                                                internal::marked_chunk(sizeof(T), shape_)));
  out.set_checksum(sum_.value());
  return out;
}

template class SpoolWriter<double>;
template class SpoolWriter<float>;
template class SpoolWriter<std::int64_t>;
template class SpoolWriter<std::uint8_t>;

}  // namespace exchange
}  // namespace gamut_core
