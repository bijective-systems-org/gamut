// A study whose arrays stay in its file until they are read, each part
// checked before anything of it is given out (SPEC.md 4.1). Internal.
#ifndef GAMUT_EXCHANGE_STORED_HPP
#define GAMUT_EXCHANGE_STORED_HPP

#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "array.hpp"
#include "h5.hpp"
#include "study.hpp"

namespace gamut_core {
namespace exchange {

// An open marked file that the arrays of one study share, and the memory
// that arrays read whole may take.
struct OpenFile {
  explicit OpenFile(std::shared_ptr<internal::File> f, std::uint64_t most)
      : file(std::move(f)), memory(most) {}
  // The file is only read from now on, and what was checked in it stands only
  // while it stays as it is: every read asks.
  // `opened` is what it was when its declarations were read.
  void settle(const internal::FileState& opened);
  void need_unchanged();
  ~OpenFile();
  OpenFile(const OpenFile&) = delete;
  OpenFile& operator=(const OpenFile&) = delete;
  std::shared_ptr<internal::File> file;
  // The path of a file that nobody published, removed with the last array in
  // it; "" for any other.
  std::string temporary;
  std::uint64_t memory;
  std::uint64_t used = 0;
  internal::FileState settled;
  std::uint32_t edges = 0;
  // `bytes` more for the whole of `what`, or V2.
  void take(std::uint64_t bytes, const std::string& what);
};

// The values of a dataset of an open marked file, as stored: chunks are
// checked (V3), values are not. T is the type they are read as.
template <class T>
class StoredArray : public Source<T> {
 public:
  StoredArray(std::shared_ptr<OpenFile> file, std::string path, DType mem,
              std::vector<hsize_t> shape, std::vector<hsize_t> chunk);
  std::size_t size() const override { return size_; }
  std::size_t step() const override;
  void read(std::size_t first, std::size_t n, T* out) const override;
  std::vector<T> whole() const override;
  // The positions given as rising runs on each axis.
  void read_runs(const std::vector<internal::Runs>& runs, T* out, std::size_t n) const;
  // Whether this is the dataset at `path` of `file`.
  bool is_in(const internal::File& file, const std::string& path) const {
    return file_->file.get() == &file && path_ == path;
  }

 private:
  void read_box(std::vector<internal::Runs>& prefix, std::size_t first, std::size_t n, T* out) const;

  std::shared_ptr<OpenFile> file_;
  std::string path_;
  DType mem_;
  std::vector<hsize_t> shape_;
  std::vector<std::size_t> stride_;   // values per position of each axis
  std::size_t size_ = 1;
  std::size_t step_ = 1;
};

extern template class StoredArray<double>;
extern template class StoredArray<float>;
extern template class StoredArray<std::int64_t>;
extern template class StoredArray<std::uint8_t>;

// A check made once. Its failure is final and is reported again to whoever
// asks next, except where it says nothing about the file: a budget (V2), or
// no memory.
class Once {
 public:
  template <class Check>
  void run(Check check) {
    if (state_ == Done) return;
    if (state_ == Failed) std::rethrow_exception(failure_);
    try {
      check();
      state_ = Done;
    } catch (...) {
      fail(std::current_exception());
      throw;
    }
  }
  // Records a failure found later, by a read of what this guards.
  void fail(std::exception_ptr failure);
  void check() const {
    if (state_ == Failed) std::rethrow_exception(failure_);
  }

 private:
  enum State { Open, Done, Failed };
  State state_ = Open;
  std::exception_ptr failure_;
};

// The steps of SPEC.md 4.1 for one open study. `raw` is the study as stored,
// its declarations decided and its arrays not. study() gives the same study
// with arrays that make these checks themselves, so no code can reach a
// value before what it depends on has been decided.
class StoredStudy : public std::enable_shared_from_this<StoredStudy> {
 public:
  // `positions`: the stored positions of the index and label axes, by name.
  static std::shared_ptr<StoredStudy> make(
      Study raw, std::map<std::string, Array<std::int64_t>> positions);
  Study study();

  // Every rule for every value, in bounded memory. Nothing is checked again
  // after it.
  void check_all();
  bool all_checked() const { return all_; }

  // The block `b` of the quantity `q` of study(), with its codes when it has
  // any; either output may be null. Returns how many values are missing, and
  // calls `decide` with that number before it writes anything. After a
  // failure the outputs hold what they held, or no value at all.
  template <class T>
  std::size_t read_block(const Quantity& q, const Block& b, T* values, std::uint8_t* reasons,
                         const std::function<void(std::size_t)>& decide);

  // One instance of a changing support: its sites and cells decided.
  void use_instance(const std::string& support, std::size_t k, bool cells);
  // The changing support `support` as the file holds it, the sites and cells
  // of instance `k` decided, for a read of that instance alone. The points
  // are not decided.
  const Support& instance_source(const std::string& support, std::size_t k);
  // Records that a read of what instance_source gave failed.
  void instance_failed(const std::string& support, std::exception_ptr failure);
  // Decides the codes of a row label, or the axis at `i`, for what a caller is
  // told of them without reading an array.
  // For a group, also returns the categories that have rows.
  const UsedCategories& decide_row_label(const std::string& name);
  void decide_axis(std::size_t i) { axes_[i].check(); use_axis(i); }
  void decide_mesh_label(std::size_t i);
  // Refuses the frame at `i` when what was checked of it failed.
  void need_frame(std::size_t i) const { frames_[i].check(); }

 private:
  explicit StoredStudy(Study raw, std::map<std::string, Array<std::int64_t>> positions);

  void use_rows();
  void use_support(std::size_t i);
  void use_catalog(std::size_t i);        // the site IDs of every instance
  void use_labeled(std::size_t i, bool cells);   // the sites or cells that a mesh label is of
  void use_cells(std::size_t i);          // every cell
  void use_instance_at(std::size_t i, std::size_t k, bool cells);
  void use_axis(std::size_t i);
  void use_pairs(std::size_t i);
  // What the quantity at `i` stands on.
  void use_dimensions(std::size_t i);
  // The array inputs at the row positions `rows`.
  std::size_t support_at(const std::string& name) const;
  template <class T>
  void check_read(std::size_t quantity, const T* values, const std::uint8_t* codes,
                  std::size_t first, std::size_t n) const;
  template <class T>
  Array<T> guarded(const Array<T>& raw, std::function<void()> before,
                   std::function<void(std::size_t, const T*, std::size_t)> check, Once* own);

  struct LabelStep {
    Once codes;
    UsedCategories used;   // set only by the whole-label check of a group
  };

  struct SupportSteps {
    Once own, index, catalog, cells;
    std::vector<bool> instances, instance_cells;
  };

  // Records the failure being handled at the object `path` names.
  void fail_named(const std::string& path);
  // The same for the frame `name`, the frames given in it, and what is along
  // or in one of them.
  void fail_frame(const std::string& name);

  Study raw_;
  std::map<std::string, Array<std::int64_t>> positions_;
  bool all_ = false;
  Once rows_, whole_;
  std::vector<SupportSteps> supports_;
  std::vector<LabelStep> labels_;
  std::vector<Once> axes_, pairs_, mesh_labels_, quantities_, dimensions_, frames_;
  std::vector<bool> radii_;   // the quantities that are a coordinate r
};

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_STORED_HPP
