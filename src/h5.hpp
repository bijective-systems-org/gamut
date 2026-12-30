// A thin RAII layer over the HDF5 C API and its dimension-scale API, so
// that the reader, the writer and the validator see a file the same way.
// Ported from the version 0 C++ library, whose limits, link handling and
// dimension-scale index were hardened against hostile files; the reads
// and writes are generalised to typed buffers and per-axis selections.
// Internal.
#ifndef GAMUT_CORE_H5_HPP
#define GAMUT_CORE_H5_HPP

#include <hdf5.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <initializer_list>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "file_state.hpp"
#include "kept_state.hpp"
#include "types.hpp"

namespace gamut_core {
namespace internal {

// Turns off HDF5's printing of its error stack on the calling thread.
void quiet_hdf5();

// An HDF5 identifier that closes itself. A close can fail: closing a
// dataset writes the chunks HDF5 still holds for it, which a full disk
// refuses. `failed`, when given, is set to true if this id's close fails;
// it must outlive the id.
class Id {
 public:
  Id() : id_(H5I_INVALID_HID) {}
  explicit Id(hid_t id, bool* failed = nullptr) : id_(id), failed_(failed) {}
  Id(const Id&) = delete;
  Id& operator=(const Id&) = delete;
  Id(Id&& o) noexcept : id_(o.id_), failed_(o.failed_) { o.id_ = H5I_INVALID_HID; }
  Id& operator=(Id&& o) noexcept {
    if (this != &o) {
      close();
      id_ = o.id_;
      failed_ = o.failed_;
      o.id_ = H5I_INVALID_HID;
    }
    return *this;
  }
  ~Id() { close(); }

  hid_t get() const { return id_; }
  bool valid() const { return id_ >= 0; }
  // Releases the id with the close call of its type; false when that call
  // failed. The id is gone either way.
  bool close();

 private:
  hid_t id_;
  bool* failed_ = nullptr;
};

// Every count and length below comes out of the file, so each one is
// checked against a limit before it sizes a buffer (spec section 9.6).
const std::size_t kMaxAttributeBytes = std::size_t(16) << 20;
// Category tables are read when a file opens, as structure.
const std::size_t kMaxTableEntries = std::size_t(1) << 24;
const std::size_t kMaxTableBytes = std::size_t(256) << 20;
const std::size_t kMaxDatasetElements = std::size_t(1) << 31;
const std::size_t kMaxDatasetBytes = std::size_t(1) << 33;
const std::size_t kMaxFilterParameters = 1024;

// `n` elements of `item` bytes, a count taken from the file (or a product
// of such counts, given as factors), checked against the eager caps
// before it sizes a buffer: E26 above them.
std::size_t checked_count(const std::string& path, std::size_t item,
                          std::initializer_list<std::int64_t> factors);

// The element count of `shape`, a shape taken from the file: E26 above
// `limit`.
std::size_t checked_product(const std::string& path,
                            const std::vector<hsize_t>& shape,
                            std::size_t limit);

// A read touching more chunks than this is refused (E26): HDF5 keeps state
// per chunk touched, so a file of tiny chunks would make a small read cost
// gigabytes (spec section 9.6).
const std::size_t kMaxChunksRead = std::size_t(1) << 20;
// Reads over every row that the library makes on the caller's behalf: the
// where selector scans at most this many rows, and label names (a string
// per row) are read for at most kMaxNamesRead rows at once.
const std::int64_t kMaxRowsScanned = std::int64_t(1) << 27;
const std::int64_t kMaxNamesRead = std::int64_t(1) << 25;
// Of these small chunks, HDF5 is left to read at most this many at once: it
// takes about 6 kB for each. The core reads more itself, one at a time.
const std::size_t kMaxChunksByHdf5 = std::size_t(1) << 14;
struct DsetInfo;
// The chunks smaller than the default layout's that a selection of a chunked
// dataset touches; E26 above the cap.
std::size_t check_chunks_touched(const std::string& path, const DsetInfo& info,
                                 const std::vector<Selection>& sel);
// The bytes of the file `object` is in, those it has not written out included.
std::uint64_t file_bytes(hid_t object);
const std::size_t kMaxIndexedObjects = 1u << 20;
const int kMaxGroupDepth = 64;

// What the file says an attribute's or dataset's type is, before the
// format decides whether that is an encoding it allows.
struct AttrType {
  H5T_class_t klass = H5T_NO_CLASS;
  std::size_t size = 0;
  bool variable_length = false;
  H5T_cset_t cset = H5T_CSET_ASCII;
  H5T_str_t strpad = H5T_STR_NULLPAD;
  bool is_signed = true;
  H5T_order_t order = H5T_ORDER_LE;
  // For a number, and an enum's numbers: its type is exactly (H5Tequal) one of
  // HDF5's standard integers or IEEE floats, little- or big-endian.
  bool standard = false;
  bool scalar_dataspace = true;
  std::size_t points = 1;
};

struct RawAttr {
  std::string name;
  AttrType type;
  AttrValue value;
  std::string raw_bytes;   // a string attribute's stored bytes
  bool too_large = false;  // declared more elements than this build reads
  // A scalar whose type is exactly (H5Tequal) H5T_STD_I32LE or
  // H5T_STD_I64LE, its value read without conversion loss.
  bool exact_int = false;
  bool exact_bool = false;  // a signed byte read as a boolean without changing its value
  int signed_byte = 0;      // the number in it
  bool as_stored = false;   // `value` is the one value stored, not a stand-in for it
};

struct DsetInfo {
  bool is_dataset = false;
  AttrType type;
  std::vector<hsize_t> shape;
  std::vector<hsize_t> maxshape;
  bool chunked = false;
  std::vector<hsize_t> chunk;
  std::vector<std::pair<int, std::vector<unsigned>>> filters;
  bool attr_order_tracked = false;
  bool attr_order_indexed = false;
  bool is_scale = false;
  std::vector<std::vector<std::string>> scales;   // per axis, link names
  // Per axis, parallel to scales: each attached scale's object identity
  // (File::object_key), so a check reads the scale attached and not another
  // of the same name. Empty for a dataset that is itself a scale.
  std::vector<std::vector<std::string>> scale_keys;
  bool has_fill_value_set = false;
};

// The length a dimension scale gives its dimension (spec section 9.4): that of
// its first axis, since the names of a netCDF coordinate variable can take a
// second. A scalar gives none.
inline std::optional<hsize_t> scale_length(const DsetInfo& scale) {
  if (scale.shape.empty()) return std::nullopt;
  return scale.shape[0];
}

// Positions along one axis as increasing (start, count) runs.
using Runs = std::vector<std::pair<std::int64_t, std::int64_t>>;

// A stored chunk of a dataset, as its chunk index records it.
struct StoredChunk {
  std::uint64_t cell;   // its place in the dataset's grid of chunks, leading axis first
  hsize_t size;         // bytes the index records; 0 once HDF5 has rewritten it
  bool checked;         // known to decode to the whole chunk
};

// The core's own reading of chunked datasets (spec sections 9.6 and
// 11.2), one per open file. HDF5 is never handed a stored chunk this has
// not checked. On first use of a dataset, one pass over its chunk index
// records each stored chunk and its size. A filtered dataset is read here:
// each chunk a read touches is fetched raw and its filters undone, and one
// whose stored or decoded size is not the chunk's is refused (E23), where
// HDF5 would read or write past its buffer; before a write, each stored
// chunk HDF5 is about to rewrite is decoded here first. An unfiltered
// dataset whose stored chunks are all whole is left to HDF5; one that is
// not is read here too, and the chunks not stored whole are refused.
class ChunkStore {
 public:
  // True when HDF5 may read and write the chunked dataset `dset` itself.
  bool stored_whole(hid_t dset, const std::string& path, const DsetInfo& info);
  // True when a chunk of its shape is not stored.
  bool unwritten(hid_t dset, const std::string& path, const DsetInfo& info);
  // In a marked gamut/2 file (formats/gamut2/SPEC.md 3.2) every chunk is
  // stored, has passed shuffle (or not), gzip and Fletcher32, and is refused
  // (V3) when it is missing, skipped a filter or fails its checksum. Such a
  // dataset is always read here.
  void only_checked() { checked_only_ = true; }
  // Also reads chunks with a Fletcher32 checksum, which gamut/1 has not.
  void allow_checksums() { checksums_ = true; }
  // Reads `runs` (one list per axis) of the chunked dataset `dset` into
  // `out`, `elements` values of `mem_type` (`mem_size` bytes each),
  // decoding in up to `threads` threads.
  void read(hid_t dset, const std::string& path, const DsetInfo& info, hid_t mem_type,
            std::size_t mem_size, const std::vector<Runs>& runs, void* out,
            std::size_t elements, int threads);
  // Before and after HDF5 writes the block [start, start + count) of the
  // dataset `dset`, whose extent is now `shape`; `describe` gives its
  // dataset_info when this does not yet know it.
  void before_write(hid_t dset, const std::string& path, const std::vector<hsize_t>& shape,
                    const std::function<DsetInfo()>& describe,
                    const std::vector<hsize_t>& start, const std::vector<hsize_t>& count);
  void after_write(const std::string& path, const std::vector<hsize_t>& start,
                   const std::vector<hsize_t>& count);
  // After the extent changes; after a dataset (or a group of them) is
  // created or removed.
  void resized(const std::string& path, const std::vector<hsize_t>& shape);
  void forget(const std::string& path);

 private:
  struct Dataset {
    std::vector<hsize_t> shape, chunk, grid;   // grid: chunks along each axis
    std::size_t item = 0, whole = 0;           // bytes of an element, of a chunk
    bool chunked = true;                       // false: known, and left to HDF5
    bool filtered = false;
    bool all_whole = false;                    // unfiltered, every stored chunk whole
    bool checked = false;                      // stored as only_checked says
    std::vector<int> filter_ids;
    std::vector<StoredChunk> stored;           // by cell
  };
  Dataset& state(hid_t dset, const std::string& path, const DsetInfo& info);
  static StoredChunk* find(Dataset& d, std::uint64_t cell);
  // Fetches a stored chunk raw into `raw`, its size checked against the
  // chunk's before anything is read.
  static void fetch(hid_t dset, const std::string& path, const Dataset& d, StoredChunk& c,
                    const std::vector<hsize_t>& offset, std::vector<unsigned char>& raw,
                    unsigned* mask);
  bool checked_only_ = false;
  bool checksums_ = false;
  // Buffers kept between reads, so a read of one chunk allocates nothing.
  std::vector<unsigned char> take();
  void give(std::vector<unsigned char>&& v);
  std::map<std::string, Dataset> datasets_;
  std::vector<std::vector<unsigned char>> spare_;
};

enum class LinkKind { Missing, Hard, Soft, External, Other };
const char* link_kind_name(LinkKind kind);

struct Member {
  std::string name;
  LinkKind kind = LinkKind::Missing;
  bool is_group = false;
  bool is_dataset = false;
  unsigned links = 0;   // hard links to the object; a group with more is not a tree
};

// The most bytes a text attribute named `name` holds.  HDF5 keeps it in
// its object's header at the writer's libver bounds, as one message of at
// most 64 KiB whose name is padded to 8 bytes.  Measured with HDF5 1.14.6
// for every root text attribute the writer sets, on a new file and over an
// existing value: up to 65,504 bytes less the padded name it writes a
// header that opens again (65,496 for title, license and source; 65,488 for
// references, portion_marking, evaluated_from and trained_on); a few bytes
// more and it writes one it cannot open, then refuses.  The other
// attributes make no difference, and those of /notes, models and results
// behave alike.  A larger value could only be written while appending, and
// no copy of the file could hold it.
inline std::size_t max_text_attribute_bytes(const std::string& name) {
  return 65504 - 8 * ((name.size() + 1 + 7) / 8);
}

// Which process this is, for what a fork copies.
long long process_id();

// A file open to write, by its descriptor. Another process this one starts
// must not hold it: HDF5 locks the file, a lock lasts while any copy of its
// descriptor does, and a forked child that lets go of the file would write
// its own idea of it. So a program started meanwhile does not inherit the
// descriptor, and in a forked child it leads nowhere (/dev/null).
class OwnDescriptor {
 public:
  OwnDescriptor() = default;
  explicit OwnDescriptor(hid_t file);
  OwnDescriptor(OwnDescriptor&& o) noexcept : slot_(o.slot_) { o.slot_ = -1; }
  OwnDescriptor& operator=(OwnDescriptor&& o) noexcept {
    std::swap(slot_, o.slot_);
    return *this;
  }
  ~OwnDescriptor();
  // Closes the file by `close` and then ends its lock, also for a program
  // that is still starting and has not let its copy go.
  template <class Close>
  bool closing(Close close) {
    const int held = duplicate();
    *this = OwnDescriptor();
    const bool closed = close();
    unlock(held);
    return closed;
  }

 private:
  int duplicate() const;
  static void unlock(int fd);
  int slot_ = -1;
};

class File {
 public:
  static File open_read(const std::string& path);
  static File open_write(const std::string& path);
  static File create(const std::string& path);
  // A new file that stores every dataset as a marked gamut/2 file does
  // (formats/gamut2/SPEC.md 3.2), whoever creates it here: HDF5 1.10
  // structures, chunks with gzip at `level` and Fletcher32, after shuffle
  // when `shuffle`, netCDF's fill values, attributes in the object headers.
  static File create_marked(const std::string& path, int level, bool shuffle);
  // From here on, reads this file as a marked gamut/2 file: whatever its
  // size, and every chunk checked (V3).
  void read_marked();
  // From here on, reads datasets with Fletcher32 checksums as well.
  void allow_checksums() { chunks_.allow_checksums(); }
  // The version of the file's superblock; and of the object header at
  // `path`, 0 when it cannot be read, with whether attributes are stored
  // outside it.
  unsigned superblock_version() const;
  unsigned header_version(const std::string& path, bool* attributes_outside) const;

  hid_t get() const { return id_.get(); }
  // Both refuse a file that has failed, and a failure of either makes it one.
  void flush();
  void close();
  // True once HDF5 could not write or close a dataset, flush or close the
  // file, or put back an attribute it could not replace: what the file holds
  // is then unknown and it cannot be finished. It is not flushed and no link
  // is removed from it afterwards (HDF5 walks the open ids in both); all that
  // is left is to release it. HDF5 frees
  // such a file's handle and not its metadata cache, which stays
  // allocated until the process ends: about 0.7 MB for a small file, more
  // for a file with many objects (the cache holds up to 32 MB by default).
  // HDF5 offers no call that frees a cache it could not write out.
  bool failed() const { return failed_; }
  // For a gamut/1 file whose runs are kept as they come (Writer::keep).  whole() puts all on
  // the disk.  From then on the file there stays as it is until the next whole(), or close().
  void whole();
  // Whether whole() put a state on the disk.  go_back() leaves a file that failed at the last one, and is
  // false where the disk took neither the next state nor that one back.
  bool has_whole_state() const { return kept_ != nullptr && kept_->any(); }
  bool go_back();
  // Releases a file that `create` made at `path` and that cannot be finished,
  // and removes it, unless it is no longer the file there. Says which.
  std::string discard(const std::string& path);
  // That this file, open to be read, is the one `writer` made, so that
  // discard() may remove it.
  void made_by(const File& writer) { made_ = writer.made_; }
  // Whether the file that `create` made is still the one at `path`, or that cannot be told.  One that is not
  // can have been moved, or be gone: state().named.
  bool is_at(const std::string& path) const;
  // Its size and when it was last written, as the system says now.
  FileState state() const;
  // A checksum of its first and last bytes as they are stored now, where a
  // marked file keeps what says which file it is.
  std::uint32_t edges() const;

  // The kind of the last link of `path`, stopping at the first link that
  // is not hard, so nothing below a soft or external link is touched.
  LinkKind link_kind(const std::string& path) const;
  bool exists(const std::string& path) const;
  // A hard link whose object cannot be read is refused (E23), not taken for
  // neither.
  bool is_group(const std::string& path) const;
  bool is_dataset(const std::string& path) const;
  // Why the dataset at `path` keeps its values outside the file (external
  // storage, a virtual dataset), or "" when it does not; such a dataset is
  // never read (E22).
  std::string stored_outside(const std::string& path) const;
  // Why the dataset at `path` holds more than a dimension without a
  // variable, which is a length alone: storage for values, or a
  // user-defined fill value, which a read returns where nothing is stored.
  // "" when it holds neither. A writer recreates such a dimension from its
  // length, so either would be lost.
  std::string bare_scale_conflict(const std::string& path) const;
  // The links of the group at `path`, none when it is not one. An object that
  // cannot be read, or a group that cannot be listed, is refused (E23), or,
  // when `damaged` is given, left out and its error put there.
  std::vector<Member> members(const std::string& path, std::vector<Error>* damaged = nullptr) const;
  // What identifies the object at `path` in this file, whatever link reaches
  // it; empty when it cannot be read.
  std::string object_key(const std::string& path) const;

  std::vector<RawAttr> attributes(const std::string& path, const char* only = nullptr) const;
  // The first of `path`'s attribute names, or "" when it has none, reading
  // no value: for a check that refuses any attribute at all.
  std::string first_attribute(const std::string& path) const;
  // `scales = false` skips the dimension-scale lookups, for reads.
  DsetInfo dataset_info(const std::string& path, bool scales = true) const;
  // Refuses a dataset whose chunks a read would refuse before it touches one:
  // larger or more than this reader takes (E26), more than the file can hold
  // (E20), or not indexed whole (E23).
  void check_chunks(const std::string& path) const;
  // dataset_info without scales; refuses (E20) a dataset whose shape needs more
  // chunks than the file can hold, before a buffer is sized for it.
  DsetInfo check_written(const std::string& path) const;
  // Whether the dataset at `path` has a part no writer ever wrote, which a
  // read gives as zeros: a chunk that is not stored, or a contiguous
  // dataset without storage.
  bool has_unwritten_part(const std::string& path) const;
  // Only the type and the shape (with maxshape): what opening a file needs,
  // without the storage settings dataset_info reads for the validator.
  DsetInfo dataset_shape(const std::string& path) const;
  // The attributes and dataset_shape together, and whether a fill value is
  // set, opening the object once.
  std::pair<std::vector<RawAttr>, DsetInfo> inspect(const std::string& path) const;

  // Reads the selection into `out`, converting to `mem`.  `sel` gives
  // one selection per leading axis; axes beyond it are read whole.
  // `out_bytes` must equal the selected element count times the size of
  // `mem`.  A chunked dataset's chunks are decoded in up to `threads`
  // threads.  Strings are read with read_strings.
  void read(const std::string& path, DType mem,
            const std::vector<Selection>& sel, void* out,
            std::size_t out_bytes, int threads = 1) const;
  // The same for an array of a marked file without an extent 0, each axis's
  // positions given as rising runs.
  void read_runs(const std::string& path, DType mem, const std::vector<Runs>& runs, void* out,
                 std::size_t out_bytes, int threads) const;
  // The selected element count and per-axis counts, without reading.
  std::vector<std::int64_t> selected_shape(
      const std::string& path, const std::vector<Selection>& sel) const;
  std::vector<double> read_f64(const std::string& path) const;
  std::vector<std::int64_t> read_i64(const std::string& path) const;
  // A whole one-dimensional fixed-length string dataset, NULs stripped;
  // more entries or bytes than the caps is E26, before any allocation.
  std::vector<std::string> read_strings(const std::string& path,
                                        std::size_t max_entries = kMaxDatasetElements,
                                        std::size_t max_bytes = kMaxDatasetBytes) const;

  // --- writing -------------------------------------------------------
  // `short_attributes`: the group gets many attributes and none is long. A
  // marked file then lets HDF5 index them, which keeps many of them fast.
  void make_group(const std::string& path, bool short_attributes = false);
  void write_attr(const std::string& path, const std::string& name,
                  const AttrValue& value);
  // A scalar int32 attribute, for the one attribute spec section 9.2 lets
  // be int32 when a copy keeps it so.
  void write_int32_attr(const std::string& path, const std::string& name, std::int32_t value);
  void replace_attr(const std::string& path, const std::string& name,
                    const AttrValue& value);
  // Nothing where there is none.
  void remove_attr(const std::string& path, const std::string& name);
  void write_raw_string_attr(const std::string& path, const std::string& name,
                             const std::string& bytes);
  // `maxshape` empty means fixed; `chunk` empty means contiguous;
  // `string_size` is used when `dtype` is String.
  void create_dataset(const std::string& path, DType dtype,
                      std::size_t string_size,
                      const std::vector<hsize_t>& shape,
                      const std::vector<hsize_t>& maxshape,
                      const std::vector<hsize_t>& chunk,
                      const FilterPipeline& filters,
                      bool scale_properties = false);
  // Writes a block: `start` and `count` per axis (all axes given).
  void write(const std::string& path, DType mem,
             const std::vector<hsize_t>& start,
             const std::vector<hsize_t>& count, const void* data);
  // The same in a file of create_marked for a block of whole chunks whose
  // values are consecutive in the array, compressed in up to `threads`
  // threads. Each chunk is written once.
  void write_chunks(const std::string& path, DType mem, const std::vector<hsize_t>& start,
                    const std::vector<hsize_t>& count, const void* data, int threads);
  // Writes strings into a one-dimensional string dataset from `start`.
  // The rows of the last chunk from its first, `row`, on, while more will come: the dataset ends with them,
  // and they are stored without compressing them (stored_quickly), with room for `room` rows.  False, and
  // nothing is written, for a dataset that is stored in another way or where that takes too much.
  bool write_unfilled(const std::string& path, DType mem, hsize_t row, hsize_t rows, hsize_t room, const void* data);
  void write_strings(const std::string& path, hsize_t start,
                     const std::vector<std::string>& values);
  void set_extent(const std::string& path, const std::vector<hsize_t>& shape);

  // A dimension scale written as netCDF-C writes a dimension with no
  // coordinate variable (spec section 9.4).
  void make_scale(const std::string& path, hsize_t length, bool unlimited);
  // Grows such a scale and rewrites its NAME, which spells the length.
  void set_scale_length(const std::string& path, hsize_t length);
  // Marks an existing dataset as a coordinate variable: a dimension scale
  // whose NAME is its own name (the `row` ids).
  void mark_coordinate_scale(const std::string& path, const std::string& name);
  // Refuses (E19) a dataset nothing can be attached to: no dimension scale, or
  // one whose own attributes are not as HDF5 writes them.
  void need_scale(const std::string& path) const;
  void attach_scale(const std::string& dataset, const std::string& scale,
                    unsigned axis);
  // scales[k] to axis k, for every axis of a dataset that has none yet. A
  // marked file gets the DIMENSION_LIST alone, without the scales' reverse
  // index.
  void attach_scales(const std::string& dataset, const std::vector<std::string>& scales);
  // Before a dataset with an attached scale is deleted, so the scale's
  // REFERENCE_LIST does not keep a reference to it.
  void detach_scale(const std::string& dataset, const std::string& scale,
                    unsigned axis);

  std::string dataset_link_name(hid_t object) const;
  void remove_link(const std::string& path);
  // Renames the link `from` to `to`, where nothing is linked yet. The
  // object keeps its attached scales, which refer to it, not to a name.
  void move_link(const std::string& from, const std::string& to);

 private:
  H5O_type_t object_type(const std::string& path) const;
  void build_object_index() const;
  // dataset_info of `path`, leaving the dataset open in `dset` (invalid
  // when `path` is not a dataset), so a read or write opens it once.
  DsetInfo opened(const std::string& path, Id* dset, bool scales) const;
  DsetInfo described(hid_t dset, bool scales) const;
  // Refuses (E22) a path with a link that is not hard, before anything
  // follows it.
  void need_hard_link(const std::string& path) const;
  // Opens the dataset at `path`, refusing one reached through another link
  // than a hard one, or whose values are stored outside the file (E22),
  // before its extent or values are touched.
  Id open_dataset(const std::string& path) const;
  // Refuses (E20) a dataset whose shape needs more chunks than the file can
  // hold, before HDF5 walks its chunk index or reads from it.
  void need_written(hid_t dset, const std::string& path, const DsetInfo& info) const;
  // True when the core reads `sel` of a chunked dataset itself (class
  // ChunkStore): its chunks are filtered, or not all stored whole, or too many
  // to leave to HDF5. Refuses what no read is made of (E20, E23, E26).
  bool read_here(hid_t dset, const std::string& path, const DsetInfo& info,
                 const std::vector<Selection>& sel) const;
  // After a dataset, or a group of them, is created or removed.
  void forget(const std::string& path);
  // Reads a selection of many scattered blocks as its bounding box and
  // gathers; false (nothing read) when the plain path should read it.
  bool read_gathered(const std::string& path, const std::vector<hsize_t>& shape, DType mem,
                     const std::vector<Selection>& sel, void* out, std::size_t out_bytes) const;
  std::string dataset_path(hid_t object) const;

  void need_not_failed() const;
  // Notes what H5Dwrite returned: a write that failed leaves the file failed.
  bool written(herr_t status) {
    if (status < 0) failed_ = true;
    return status >= 0;
  }

  struct Unfilled {           // what write_unfilled needs to know of a dataset
    bool fits = false, shuffle = false;
    std::size_t entry = 0;    // bytes of a row
    hsize_t rows = 0;         // of a chunk
    std::vector<hsize_t> shape;
  };
  std::map<std::string, Unfilled> unfilled_;

  // How datasets are created in a marked file, set by create_marked.
  struct Marked {
    int level;
    bool shuffle;
  };
  std::optional<Marked> creates_marked_;
  bool reads_marked_ = false;

  std::shared_ptr<KeptState> kept_;   // of a file that `create` made
  Id id_;
  OwnDescriptor descriptor_;   // when open to write
  FileState made_;             // the file `create` made
  void set_format(const char* format);
  mutable bool failed_ = false;
  mutable ChunkStore chunks_;
  mutable std::set<std::string> inside_;   // datasets checked to hold their own values
  mutable std::map<std::string, std::string> object_paths_;
  mutable bool object_index_built_ = false;
};

// The chunk of an array of `item` bytes an element in a marked file: about
// kChunkBytes, or one element where that is larger. The last axes are kept
// whole as far as they fit, so a chunk is consecutive values.
std::vector<hsize_t> marked_chunk(std::size_t item, const std::vector<hsize_t>& shape);
// netCDF's default fill value for `dtype`, in its stored bytes.
std::vector<unsigned char> netcdf_fill_bytes(DType dtype);

// Whether a chunked dataset has the filters of a marked file: shuffle of its
// element size or not, gzip at level 0 to 9, Fletcher32, in this order.
bool checked_filters(const DsetInfo& info);
// Stores `chunk`, `whole` bytes of elements of `item` bytes, as a chunk of a
// marked file: shuffled or not, one gzip stream at `level`, its checksum.
std::vector<unsigned char> encode_checked(const unsigned char* chunk, std::size_t whole,
                                          std::size_t item, bool shuffle, int level);
// Refuses a dataset with a filter this reader does not undo (E20).
void check_filters(const DsetInfo& info, const std::string& path);
// Refuses to make a file by a name Windows takes for something else.
void check_new_name(const std::string& path);
std::string scale_name_attribute(hsize_t length);
FilterPipeline pipeline_of(const DsetInfo& info);
Id string_type(std::size_t size);
hid_t memory_type(DType t);
bool is_spec_string(const AttrType& t);
bool is_spec_text(const RawAttr& a);
bool is_spec_int64(const AttrType& t);
bool is_spec_int32(const AttrType& t);
bool is_spec_float64(const AttrType& t);
// The format dtype of a stored type; false when the format allows it
// nowhere (big-endian, unsigned other than uint8, variable-length ...).
bool dtype_of(const AttrType& t, DType* out);

}  // namespace internal
}  // namespace gamut_core

#endif  // GAMUT_CORE_H5_HPP
