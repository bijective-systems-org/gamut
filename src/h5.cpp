#include "h5.hpp"
#include "run_log.hpp"

#include <hdf5_hl.h>
#include <zlib.h>

#include <fcntl.h>
#include <sys/stat.h>
#if defined(_WIN32)
#include <io.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#include <pthread.h>
#include <sys/file.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <set>
#include <system_error>
#include <thread>

#include "chunk.hpp"
#include "names.hpp"

namespace gamut_core {
namespace internal {

// HDF5 prints its own error stack on any failure; the core reports
// failures through gamut_core::Error instead.  An HDF5 built thread-safe
// (as HDF5_jll is) keeps that setting per thread, so each thread turns it
// off the first time it calls in.  It stays off on that thread afterwards,
// replacing any handler the host program had set there.
void quiet_hdf5() {
  thread_local const bool quiet = H5Eset_auto2(H5E_DEFAULT, nullptr, nullptr) >= 0;
  (void)quiet;
}

namespace {

// With its own copy of HDF5 the core loads no filter plugin: the format
// allows only gzip and shuffle, which HDF5 has built in, so a file naming
// another filter is refused rather than loading code from
// HDF5_PLUGIN_PATH.  A core sharing the process's HDF5 leaves that setting
// to the process.
struct SilenceHdf5 {
  SilenceHdf5() {
    quiet_hdf5();
#ifdef GAMUT_OWN_HDF5
    H5PLset_loading_state(0);
#endif
  }
};
const SilenceHdf5 kSilence;

void need(bool ok, const std::string& message) {
  if (!ok) throw Error("", message);
}

std::string parent_of(const std::string& path) {
  const std::size_t at = path.find_last_of('/');
  if (at == std::string::npos || at == 0) return "/";
  return path.substr(0, at);
}

Id open_object(hid_t file, const std::string& path, bool* failed) {
  Id id(H5Oopen(file, path.c_str(), H5P_DEFAULT), failed);
  need(id.valid(), "cannot open \"" + path + "\"");
  return id;
}

// Why a dataset's values live outside the file, or "" when they are inside
// it.  HDF5 external storage and virtual datasets read other paths, so they
// are refused (E22) before a dataset's extent or values are touched.
std::string outside_storage(hid_t dset, const std::string& path) {
  Id dcpl(H5Dget_create_plist(dset));
  need(dcpl.valid(), "cannot read how \"" + path + "\" is stored");
  if (H5Pget_layout(dcpl.get()) == H5D_VIRTUAL) {
    return "\"" + path + "\" is a virtual dataset, whose values are in other files; a file "
           "holds its own values, and readers never open another path";
  }
  const int external = H5Pget_external_count(dcpl.get());
  need(external >= 0, "cannot read how \"" + path + "\" is stored");
  if (external > 0) {
    return "\"" + path + "\" keeps its values in external files; a file holds its own "
           "values, and readers never open another path";
  }
  return "";
}


std::string token_key(hid_t where, const H5O_token_t& token) {
  char* text = nullptr;
  if (H5Otoken_to_str(where, &token, &text) < 0 || text == nullptr) {
    return std::string();
  }
  std::string out(text);
  H5free_memory(text);
  return out;
}

struct ScaleVisit {
  std::vector<std::string>* names;
  std::vector<std::string>* keys;
  const File* file;
};

// HDF5's dimension-scale calls trust DIMENSION_LIST to be what they write:
// one variable-length list of object references per axis. One of another
// type sends them through a wild pointer, so it is checked first; a dataset
// whose list is wrong is treated as having no scales (E19 says so).
bool dimension_list_ok(hid_t dset, int rank) {
  const htri_t has = H5Aexists(dset, "DIMENSION_LIST");
  if (has == 0) return true;
  if (has < 0) return false;
  Id attr(H5Aopen(dset, "DIMENSION_LIST", H5P_DEFAULT));
  if (!attr.valid()) return false;
  Id type(H5Aget_type(attr.get()));
  Id space(H5Aget_space(attr.get()));
  if (!type.valid() || !space.valid() || H5Tget_class(type.get()) != H5T_VLEN) return false;
  Id base(H5Tget_super(type.get()));
  if (!base.valid() || H5Tequal(base.get(), H5T_STD_REF_OBJ) <= 0) return false;
  if (H5Sget_simple_extent_ndims(space.get()) != 1) return false;
  hsize_t n = 0;
  H5Sget_simple_extent_dims(space.get(), &n, nullptr);
  return n == static_cast<hsize_t>(rank);
}

// HDF5's dimension-scale calls read CLASS into room for one string. A dataset
// whose CLASS is not one value is treated as neither a scale nor attached to
// any (E19 says so).
bool class_ok(hid_t dset) {
  const htri_t has = H5Aexists(dset, "CLASS");
  if (has <= 0) return has == 0;
  Id attr(H5Aopen(dset, "CLASS", H5P_DEFAULT));
  if (!attr.valid()) return false;
  Id space(H5Aget_space(attr.get()));
  // HDF5 writes one word past an array of its own for a space of 32 dimensions.
  return space.valid() && H5Sget_simple_extent_ndims(space.get()) <= 1 &&
         H5Sget_simple_extent_npoints(space.get()) == 1;
}

// They also trust REFERENCE_LIST, the scale's own list of what it is attached
// to, to hold what they write: pairs of an object reference and an integer.
bool reference_list_ok(hid_t scale) {
  const htri_t has = H5Aexists(scale, "REFERENCE_LIST");
  if (has <= 0) return has == 0;
  Id attr(H5Aopen(scale, "REFERENCE_LIST", H5P_DEFAULT));
  if (!attr.valid()) return false;
  Id type(H5Aget_type(attr.get()));
  Id space(H5Aget_space(attr.get()));
  if (!type.valid() || !space.valid() || H5Tget_class(type.get()) != H5T_COMPOUND ||
      H5Tget_nmembers(type.get()) != 2 || H5Sget_simple_extent_ndims(space.get()) > 1) {
    return false;
  }
  Id object(H5Tget_member_type(type.get(), 0)), axis(H5Tget_member_type(type.get(), 1));
  const hssize_t n = H5Sget_simple_extent_npoints(space.get());
  return object.valid() && axis.valid() && H5Tequal(object.get(), H5T_STD_REF_OBJ) > 0 &&
         H5Tget_class(axis.get()) == H5T_INTEGER && H5Tget_size(axis.get()) <= 8 && n >= 0 &&
         static_cast<std::size_t>(n) <= kMaxDatasetElements;
}

bool is_dimension_scale(hid_t dset) {
  return class_ok(dset) && H5DSis_scale(dset) > 0 && reference_list_ok(dset);
}

herr_t collect_scale(hid_t /*did*/, unsigned /*dim*/, hid_t dsid, void* data) {
  ScaleVisit* visit = static_cast<ScaleVisit*>(data);
  // A dimension's name is the scale's link name, never its NAME
  // attribute, and it is found through the object index, never by
  // asking HDF5 for a path (spec section 9.4).
  visit->names->push_back(visit->file->dataset_link_name(dsid));
  // The attached scale's identity, whatever else shares its name.
  H5O_info2_t info;
  visit->keys->push_back(H5Oget_info3(dsid, &info, H5O_INFO_BASIC) >= 0 ? token_key(dsid, info.token)
                                                                         : std::string());
  return 0;
}

struct MemberVisit {
  std::vector<Member> members;
  std::vector<std::string> unreadable;   // hard links whose object cannot be read
};

herr_t collect_member(hid_t group, const char* name, const H5L_info2_t* linfo,
                      void* data) {
  MemberVisit* visit = static_cast<MemberVisit*>(data);
  std::vector<Member>* out = &visit->members;
  Member m;
  m.name = name == nullptr ? std::string() : std::string(name);
  if (linfo == nullptr) {
    out->push_back(m);
    return 0;
  }
  switch (linfo->type) {
    case H5L_TYPE_HARD: m.kind = LinkKind::Hard; break;
    case H5L_TYPE_SOFT: m.kind = LinkKind::Soft; break;
    case H5L_TYPE_EXTERNAL: m.kind = LinkKind::External; break;
    default: m.kind = LinkKind::Other; break;
  }
  if (m.kind == LinkKind::Hard) {
    H5O_info2_t oinfo;
    if (H5Oget_info_by_name3(group, m.name.c_str(), &oinfo, H5O_INFO_BASIC,
                             H5P_DEFAULT) < 0) {
      visit->unreadable.push_back(m.name);
      return 0;
    }
    m.is_group = oinfo.type == H5O_TYPE_GROUP;
    m.is_dataset = oinfo.type == H5O_TYPE_DATASET;
    m.links = oinfo.rc;
  }
  out->push_back(m);
  return 0;
}

herr_t collect_attr_name(hid_t /*object*/, const char* name,
                         const H5A_info_t* /*info*/, void* data) {
  std::vector<std::string>* out = static_cast<std::vector<std::string>*>(data);
  if (name != nullptr) out->push_back(name);
  return 0;
}

herr_t first_attr_name(hid_t /*object*/, const char* name, const H5A_info_t* /*info*/,
                       void* data) {
  if (name != nullptr) *static_cast<std::string*>(data) = name;
  return 1;
}

// Whether a number's type is the standard one of its size, in either byte
// order. Size, sign and byte order alone do not say so: a type can place its
// bits otherwise, and HDF5 does not convert values to every such type safely.
bool standard_number(hid_t type) {
  const hid_t standard[] = {   // not kept: a program that closes HDF5 renumbers them
      H5T_STD_I8LE,   H5T_STD_I16LE,  H5T_STD_I32LE,  H5T_STD_I64LE,
      H5T_STD_I8BE,   H5T_STD_I16BE,  H5T_STD_I32BE,  H5T_STD_I64BE,
      H5T_STD_U8LE,   H5T_STD_U16LE,  H5T_STD_U32LE,  H5T_STD_U64LE,
      H5T_STD_U8BE,   H5T_STD_U16BE,  H5T_STD_U32BE,  H5T_STD_U64BE,
      H5T_IEEE_F16LE, H5T_IEEE_F32LE, H5T_IEEE_F64LE,
      H5T_IEEE_F16BE, H5T_IEEE_F32BE, H5T_IEEE_F64BE};
  return std::any_of(std::begin(standard), std::end(standard),
                     [type](hid_t one) { return H5Tequal(type, one) > 0; });
}

AttrType type_of(hid_t type_id, hid_t space_id) {
  AttrType t;
  t.klass = H5Tget_class(type_id);
  t.size = H5Tget_size(type_id);
  if (t.klass == H5T_STRING) {
    t.variable_length = H5Tis_variable_str(type_id) > 0;
    t.cset = H5Tget_cset(type_id);
    t.strpad = H5Tget_strpad(type_id);
  } else if (t.klass == H5T_INTEGER) {
    t.is_signed = H5Tget_sign(type_id) == H5T_SGN_2;
    t.order = H5Tget_order(type_id);
    t.standard = standard_number(type_id);
  } else if (t.klass == H5T_FLOAT) {
    t.order = H5Tget_order(type_id);
    t.standard = standard_number(type_id);
  } else if (t.klass == H5T_ENUM) {
    t.standard = standard_number(Id(H5Tget_super(type_id)).get());
  }
  if (space_id >= 0) {
    t.scalar_dataspace = H5Sget_simple_extent_type(space_id) == H5S_SCALAR;
    const hssize_t points = H5Sget_simple_extent_npoints(space_id);
    t.points = points > 0 ? static_cast<std::size_t>(points) : 0;
  }
  return t;
}


hid_t file_type(DType t) {
  switch (t) {
    case DType::UInt8: return H5T_STD_U8LE;
    case DType::Int8: return H5T_STD_I8LE;
    case DType::Int32: return H5T_STD_I32LE;
    case DType::Int64: return H5T_STD_I64LE;
    case DType::Float32: return H5T_IEEE_F32LE;
    case DType::Float64: return H5T_IEEE_F64LE;
    case DType::String: break;
  }
  return H5I_INVALID_HID;
}

Id make_space(const std::vector<hsize_t>& shape,
              const std::vector<hsize_t>& maxshape) {
  if (shape.empty()) return Id(H5Screate(H5S_SCALAR));
  const hsize_t* max = maxshape.empty() ? nullptr : maxshape.data();
  return Id(H5Screate_simple(static_cast<int>(shape.size()), shape.data(),
                             max));
}

Id make_dcpl(const std::vector<hsize_t>& chunk, const FilterPipeline& filters) {
  Id dcpl(H5Pcreate(H5P_DATASET_CREATE));
  // Object time tracking off, so that the same content gives the same
  // bytes.
  H5Pset_obj_track_times(dcpl.get(), 0);
  if (!chunk.empty()) {
    H5Pset_chunk(dcpl.get(), static_cast<int>(chunk.size()), chunk.data());
    for (const FilterStep& step : filters) {
      if (step.kind == FilterStep::Shuffle) {
        need(H5Pset_shuffle(dcpl.get()) >= 0, "cannot set the shuffle filter");
      } else {
        need(step.level >= 1 && step.level <= 9,
             "gzip level " + std::to_string(step.level) +
                 " is outside 1 to 9 (spec section 11.2)");
        need(H5Pset_deflate(dcpl.get(), static_cast<unsigned>(step.level)) >= 0,
             "cannot set the gzip filter");
      }
    }
    H5Pset_fill_time(dcpl.get(), H5D_FILL_TIME_ALLOC);
  } else {
    need(filters.empty(), "a filter needs a chunked dataset");
  }
  return dcpl;
}

}  // namespace

std::size_t checked_product(const std::string& path,
                            const std::vector<hsize_t>& shape,
                            std::size_t limit) {
  std::size_t n = 1;
  for (const hsize_t raw : shape) {
    const std::size_t e = static_cast<std::size_t>(raw);
    if (e != 0 && n > limit / e) {
      throw Error("E26", "\"" + path + "\" declares more elements than this "
                                        "reader will read");
    }
    n *= e;
  }
  if (n > limit) {
    throw Error("E26", "\"" + path + "\" declares more elements than this "
                                      "reader will read");
  }
  return n;
}

std::vector<hsize_t> marked_chunk(std::size_t item, const std::vector<hsize_t>& shape) {
  std::vector<hsize_t> chunk = shape;
  hsize_t below = std::max<std::size_t>(1, item);   // bytes of one entry of the axis
  for (std::size_t a = shape.size(); a-- > 0;) {
    if (below > kChunkBytes) {
      chunk[a] = 1;
      continue;
    }
    const hsize_t most = std::max<hsize_t>(1, kChunkBytes / below);
    // Even parts, since the chunk at the edge is stored whole.
    const hsize_t parts = (shape[a] + most - 1) / most;
    chunk[a] = parts <= 1 ? shape[a] : (shape[a] + parts - 1) / parts;
    below = chunk[a] < shape[a] ? hsize_t(kChunkBytes) + 1 : below * shape[a];
  }
  return chunk;
}

std::vector<unsigned char> netcdf_fill_bytes(DType dtype) {
  std::vector<unsigned char> out(dtype_size(dtype));
  const auto put = [&](auto fill) { std::memcpy(out.data(), &fill, sizeof fill); };
  switch (dtype) {
    case DType::UInt8: put(std::uint8_t(255)); break;
    case DType::Int8: put(std::int8_t(-127)); break;
    case DType::Int32: put(std::int32_t(-2147483647)); break;
    case DType::Int64: put(std::int64_t(-9223372036854775806LL)); break;
    case DType::Float32: put(0x1.ep+122f); break;
    case DType::Float64: put(0x1.ep+122); break;
    case DType::String: break;
  }
  return out;
}

// Each type's own close call, because H5Idec_ref keeps an id whose close
// failed in HDF5's table although the object behind it is freed, and HDF5
// reads that object the next time it walks its open ids. H5Dclose removes
// the id whether or not the close succeeds.
bool Id::close() {
  if (id_ < 0) return true;
  herr_t status;
  switch (H5Iget_type(id_)) {
    case H5I_FILE: status = H5Fclose(id_); break;
    case H5I_GROUP: status = H5Gclose(id_); break;
    case H5I_DATATYPE: status = H5Tclose(id_); break;
    case H5I_DATASPACE: status = H5Sclose(id_); break;
    case H5I_DATASET: status = H5Dclose(id_); break;
    case H5I_ATTR: status = H5Aclose(id_); break;
    case H5I_GENPROP_LST: status = H5Pclose(id_); break;
    default: status = H5Idec_ref(id_) < 0 ? -1 : 0; break;
  }
  id_ = H5I_INVALID_HID;
  if (status < 0 && failed_ != nullptr) *failed_ = true;
  return status >= 0;
}

const char* link_kind_name(LinkKind kind) {
  switch (kind) {
    case LinkKind::Missing: return "missing";
    case LinkKind::Hard: return "a hard link";
    case LinkKind::Soft: return "a soft link";
    case LinkKind::External: return "an external link";
    case LinkKind::Other: return "a link of a kind this reader does not know";
  }
  return "a link";
}

std::string scale_name_attribute(hsize_t length) {
  char buffer[128];
  std::snprintf(buffer, sizeof(buffer), "%s%10lld",
                "This is a netCDF dimension but not a netCDF variable.",
                static_cast<long long>(length));
  return std::string(buffer);
}

FilterPipeline pipeline_of(const DsetInfo& info) {
  FilterPipeline out;
  for (const auto& filter : info.filters) {
    if (filter.first == H5Z_FILTER_SHUFFLE) {
      out.push_back(FilterStep::shuffle());
    } else if (filter.first == H5Z_FILTER_DEFLATE) {
      const unsigned level = filter.second.empty() ? 0 : filter.second[0];
      if (level >= 1 && level <= 9) {
        out.push_back(FilterStep::gzip(static_cast<int>(level)));
      }
    }
  }
  return out;
}

Id string_type(std::size_t size) {
  Id t(H5Tcopy(H5T_C_S1));
  need(t.valid(), "cannot make a string type");
  H5Tset_size(t.get(), size == 0 ? 1 : size);
  H5Tset_strpad(t.get(), H5T_STR_NULLPAD);
  H5Tset_cset(t.get(), H5T_CSET_UTF8);
  return t;
}

hid_t memory_type(DType t) {
  switch (t) {
    case DType::UInt8: return H5T_NATIVE_UINT8;
    case DType::Int8: return H5T_NATIVE_INT8;
    case DType::Int32: return H5T_NATIVE_INT32;
    case DType::Int64: return H5T_NATIVE_INT64;
    case DType::Float32: return H5T_NATIVE_FLOAT;
    case DType::Float64: return H5T_NATIVE_DOUBLE;
    case DType::String: break;
  }
  return H5I_INVALID_HID;
}

bool is_spec_string(const AttrType& t) {
  return t.klass == H5T_STRING && !t.variable_length &&
         t.cset == H5T_CSET_UTF8 && t.strpad == H5T_STR_NULLPAD &&
         t.scalar_dataspace;
}

bool is_spec_text(const RawAttr& a) {
  const std::string& text = a.value.as_text();
  // A failed read leaves no bytes. Empty text still occupies one byte.
  return !a.too_large && is_spec_string(a.type) && a.value.kind() == AttrValue::Kind::Str &&
         a.raw_bytes.size() == a.type.size && valid_utf8(text) &&
         a.type.size == std::max<std::size_t>(1, text.size());
}

bool is_spec_int64(const AttrType& t) {
  return t.standard && t.klass == H5T_INTEGER && t.size == 8 && t.is_signed &&
         t.order == H5T_ORDER_LE && t.scalar_dataspace;
}

bool is_spec_int32(const AttrType& t) {
  return t.standard && t.klass == H5T_INTEGER && t.size == 4 && t.is_signed &&
         t.order == H5T_ORDER_LE && t.scalar_dataspace;
}

bool is_spec_float64(const AttrType& t) {
  return t.standard && t.klass == H5T_FLOAT && t.size == 8 && t.order == H5T_ORDER_LE &&
         t.scalar_dataspace;
}

bool dtype_of(const AttrType& t, DType* out) {
  if (t.klass == H5T_STRING) {
    if (t.variable_length) return false;
    *out = DType::String;
    return true;
  }
  if (!t.standard) return false;
  if (t.klass == H5T_FLOAT) {
    if (t.order != H5T_ORDER_LE) return false;
    if (t.size == 8) {
      *out = DType::Float64;
      return true;
    }
    if (t.size == 4) {
      *out = DType::Float32;
      return true;
    }
    return false;
  }
  if (t.klass == H5T_INTEGER) {
    if (t.size == 1) {
      *out = t.is_signed ? DType::Int8 : DType::UInt8;
      return true;
    }
    if (t.order != H5T_ORDER_LE || !t.is_signed) return false;
    if (t.size == 4) {
      *out = DType::Int32;
      return true;
    }
    if (t.size == 8) {
      *out = DType::Int64;
      return true;
    }
  }
  return false;
}

// --- File ------------------------------------------------------------

#if defined(_WIN32)
long long process_id() { return 0; }   // Windows has no fork

namespace {
void close_inherited() {}
}  // namespace

namespace {
// A program started meanwhile must not hold the file, which an append then
// could not replace.
void keep_from_started_programs(hid_t file) {
  void* handle = nullptr;
  if (H5Fget_vfd_handle(file, H5P_DEFAULT, &handle) < 0 || handle == nullptr) return;
  const auto own = reinterpret_cast<HANDLE>(::_get_osfhandle(*static_cast<int*>(handle)));
  if (own != INVALID_HANDLE_VALUE) ::SetHandleInformation(own, HANDLE_FLAG_INHERIT, 0);
}
}  // namespace

OwnDescriptor::OwnDescriptor(hid_t file) { keep_from_started_programs(file); }
OwnDescriptor::~OwnDescriptor() = default;
int OwnDescriptor::duplicate() const { return -1; }
void OwnDescriptor::unlock(int) {}
#else
long long process_id() { return static_cast<long long>(::getpid()); }

namespace {

// The descriptors open to write, each plus one; 0 is a free place. A fixed
// table of atomics, because the child of a fork may read it while the
// thread that was changing it is gone.
constexpr int kDescriptors = 1024;
std::atomic<int> open_to_write[kDescriptors];
// The file each place is of, and whether this is a forked child in which
// the parent's are still open to HDF5.
std::atomic<hid_t> file_of[kDescriptors];
std::atomic<bool> inherited{false};

void in_forked_child() {
  int nowhere = ::open("/dev/null", O_RDWR | O_CLOEXEC);
  for (auto& place : open_to_write) {
    const int fd = place.exchange(0) - 1;
    if (fd < 0) continue;
    inherited = true;
    if (nowhere < 0) {   // no descriptor was free: this one is, once closed
      ::close(fd);
      nowhere = ::open("/dev/null", O_RDWR | O_CLOEXEC);
      if (nowhere == fd) nowhere = ::fcntl(fd, F_DUPFD_CLOEXEC, 0);
      continue;
    }
    ::dup2(nowhere, fd);
  }
  if (nowhere >= 0) ::close(nowhere);
}

// HDF5 takes a file opened again for the one it has open, so a forked child
// would be served its parent's file as it was at the fork. Its copies are
// closed before it opens any; what they still write goes to /dev/null.
void close_inherited() {
  if (!inherited.exchange(false)) return;
  for (auto& place : file_of) {
    const hid_t file = place.exchange(0);
    if (file > 0) (void)H5Fclose(file);
  }
}

// The handler above must outlive an unloading of this library, as MATLAB's
// `clear mex` does; Linux drops the handler with the library, macOS keeps it.
void stay_loaded() {
#if defined(__APPLE__)
  Dl_info self;
  if (::dladdr(reinterpret_cast<const void*>(&in_forked_child), &self) != 0) {
    (void)::dlopen(self.dli_fname, RTLD_LAZY | RTLD_NODELETE);
  }
#endif
}

}  // namespace

OwnDescriptor::OwnDescriptor(hid_t file) {
  void* handle = nullptr;
  if (H5Fget_vfd_handle(file, H5P_DEFAULT, &handle) < 0 || handle == nullptr) return;
  const int fd = *static_cast<int*>(handle);
  ::fcntl(fd, F_SETFD, ::fcntl(fd, F_GETFD) | FD_CLOEXEC);
  static const int registered = [] {
    stay_loaded();
    return ::pthread_atfork(nullptr, nullptr, in_forked_child);
  }();
  (void)registered;
  for (int i = 0; i < kDescriptors && slot_ < 0; ++i) {
    int unused = 0;
    if (open_to_write[i].compare_exchange_strong(unused, fd + 1)) slot_ = i;
  }
  if (slot_ >= 0) file_of[slot_] = file;
}

OwnDescriptor::~OwnDescriptor() {
  if (slot_ < 0) return;
  file_of[slot_] = 0;
  open_to_write[slot_] = 0;
}

int OwnDescriptor::duplicate() const {
  return slot_ < 0 ? -1 : ::fcntl(open_to_write[slot_] - 1, F_DUPFD_CLOEXEC, 0);
}

void OwnDescriptor::unlock(int fd) {
  if (fd < 0) return;
  ::flock(fd, LOCK_UN);
  ::close(fd);
}
#endif

namespace {

// Opens the file to read, or returns -1 and leaves the reason in errno.
int open_descriptor(const std::string& path) {
#if defined(_WIN32)
  return ::_wopen(std::filesystem::u8path(path).wstring().c_str(), _O_RDONLY | _O_BINARY | _O_NOINHERIT);
#else
  return ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
#endif
}

// Whether another handle, here or in another program, has the file open to
// write: HDF5 holds a lock on it then. One open to read shares its lock.
bool being_written(int fd) {
#if defined(_WIN32)
  const auto file = reinterpret_cast<HANDLE>(::_get_osfhandle(fd));
  OVERLAPPED first{};   // the first byte; HDF5 locks them all
  if (!::LockFileEx(file, LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &first)) {
    return ::GetLastError() == ERROR_LOCK_VIOLATION;
  }
  ::UnlockFileEx(file, 0, 1, 0, &first);
  return false;
#else
  if (::flock(fd, LOCK_SH | LOCK_NB) != 0) return errno == EWOULDBLOCK;
  ::flock(fd, LOCK_UN);
  return false;
#endif
}

// Whether the file is as File::create left it, but for what was added
// behind: HDF5 records a file's length at its start (12 + 8 + 8 bytes in)
// when it is made, 2048, and next when it is flushed or closed.
bool never_closed(int fd) {
  unsigned char head[36];
#if defined(_WIN32)
  if (::_read(fd, head, sizeof head) != static_cast<int>(sizeof head)) return false;
#else
  if (::read(fd, head, sizeof head) != static_cast<ssize_t>(sizeof head)) return false;
#endif
  const unsigned char made[8] = {0x00, 0x08, 0, 0, 0, 0, 0, 0};
  return std::memcmp(head, "\211HDF\r\n\032\n\002", 9) == 0 && std::memcmp(head + 28, made, 8) == 0;
}

// Why the file cannot be opened: HDF5 says only that it cannot.
std::string cannot_open(const std::string& path, const std::string& otherwise) {
  std::error_code ec;
  if (!std::filesystem::exists(std::filesystem::u8path(path), ec) && !ec)
    return "there is no file \"" + path + "\"" + RunLog::what_is_beside(path);
  const int fd = open_descriptor(path);
  if (fd < 0) return "cannot open \"" + path + "\": " + std::strerror(errno);
  std::string why = "cannot open \"" + path + "\" " + otherwise;
  if (being_written(fd)) {
    why = "\"" + path + "\" is still being written; close it in the program that has it open first";
  } else if (never_closed(fd)) {
    why = "\"" + path + "\" is not finished: the program that was creating it stopped before closing "
          "it, or is still writing it. If it stopped, delete the file and run the job again";
  }
#if defined(_WIN32)
  ::_close(fd);
#else
  ::close(fd);
#endif
  return why;
}

// Creates an empty file at `path`, which must not exist: the one step that
// tells an existing file from a file that cannot be made. HDF5 reports both
// as a failed create, and leaves an empty file behind when it could make
// the file and not write to it. Returns which file it made.
FileState create_exclusively(const std::string& path) {
#if defined(_WIN32)
  const int fd = ::_wopen(std::filesystem::u8path(path).wstring().c_str(),
                          _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY, _S_IREAD | _S_IWRITE);
#else
  const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
#endif
  if (fd < 0) {
    if (errno == EEXIST) {
      throw Error("", "cannot create new file \"" + path +
                          "\"; an existing file is never replaced");
    }
    throw Error("", "cannot create new file \"" + path + "\": " + std::strerror(errno));
  }
  const FileState made = state_of(fd);
#if defined(_WIN32)
  ::_close(fd);
#else
  ::close(fd);
#endif
  return made;
}

// Removes the file `made`, which this process could not finish, where `now`
// is what is at its path, and says what became of it, for the error that
// reports the write. Another program may have moved it and put its own there,
// and some network drives number a file anew each time: what is not surely
// `made` stays.
std::string removed(const std::string& path, const FileState& made, const FileState& now, bool known) {
  if (known && !now.exists) return "the incomplete file is no longer at \"" + path + "\"";
  if (!known || made.id == 0 || !now.same_file(made)) {   // some drives give every file the number 0
    return "\"" + path + "\" was left as it is: it could not be recognized as the incomplete file, and may "
           "be another";
  }
  std::error_code ec;
  const std::filesystem::path file = std::filesystem::u8path(path);
  std::filesystem::remove(file, ec);
  if (!ec && !std::filesystem::exists(file, ec) && !ec) {
    return "the incomplete \"" + path + "\" was removed";
  }
  return "the incomplete \"" + path + "\" could not be removed and is still there";
}

}  // namespace

namespace {

// The root's format while a run is being written: as long as "gamut/1", so that it is
// changed in place, and no format that any reader takes.
const char kHalfWritten[] = "gamut/~";

// An object with more than eight attributes otherwise stores them elsewhere,
// the long ones without a checksum.
void keep_attributes_in_header(hid_t creation) {
  need(H5Pset_attr_phase_change(creation, 65535, 65535) >= 0,
       "cannot keep the attributes in the object header");
}

}  // namespace

namespace {

void need_not_writing(const std::string& path) {
  FileState now;
  if (state_of(path, now).empty() && KeptState::has(now)) {
    throw Error("E1", "\"" + path + "\" is still being written; close it first");
  }
}

}  // namespace

File File::open_read(const std::string& path) {
  close_inherited();
  need_not_writing(path);
  File f;
  // An append session that closes replaces the file by a rename, which an
  // open can meet halfway (HDF5 sees the file change under it); the file at
  // the path is whole before and after, so the open is tried again.
  for (int attempt = 0; attempt < 3 && !f.id_.valid(); ++attempt) {
    f.id_ = Id(H5Fopen(path.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT));
  }
  if (!f.id_.valid()) {
    throw Error("E1", cannot_open(path, "as an HDF5 file"));
  }
#if defined(_WIN32)
  keep_from_started_programs(f.id_.get());
#endif
  // Another handle of this process has it open to write: HDF5 shares that
  // one, without the runs not yet written, and an append from it would
  // replace the file under the handle.
  unsigned intent = 0;
  if (H5Fget_intent(f.id_.get(), &intent) >= 0 && (intent & H5F_ACC_RDWR) != 0) {
    throw Error("E1", "\"" + path + "\" is still being written; close it first");
  }
  // One that a program did not finish opens and has no root group.
  if (!Id(H5Oopen(f.id_.get(), "/", H5P_DEFAULT)).valid()) {
    throw Error("E1", cannot_open(path, "as an HDF5 file: its root group cannot be read"));
  }
  if (H5Aexists(f.id_.get(), "format") > 0) {
    for (const RawAttr& a : f.attributes("/", "format")) {
      if (a.value.kind() == AttrValue::Kind::Str && a.value.as_text() == kHalfWritten) {
        throw Error("E1", "\"" + path + "\" is not finished: the program that was writing it stopped in the instant in "
                          "which it stored a run, or is still writing it. If it stopped, delete the file and run the job again");
      }
    }
  }
  return f;
}

File File::open_write(const std::string& path) {
  close_inherited();
  need_not_writing(path);
  File f;
  f.id_ = Id(H5Fopen(path.c_str(), H5F_ACC_RDWR, H5P_DEFAULT));
  if (!f.id_.valid()) {
    throw Error("", cannot_open(path, "for writing"));
  }
  f.descriptor_ = OwnDescriptor(f.id_.get());
  return f;
}

void check_new_name(const std::string& path) {
#if defined(_WIN32)
  // "run 12:30.gamut" would be a hidden part, "30.gamut", of an empty file
  // "run 12". Only a drive's letter has a colon after it.
  const std::size_t colon = path.rfind(':'), folder = path.find_last_of("/\\");
  if (colon != std::string::npos && colon != 1 && (folder == std::string::npos || colon > folder)) {
    throw Error("", "cannot create new file \"" + path + "\": on Windows a file's name holds no colon; "
                    "choose another name");
  }
#else
  (void)path;
#endif
}

File File::create(const std::string& path) {
  close_inherited();
  check_new_name(path);
  File f;
  Id fcpl(H5Pcreate(H5P_FILE_CREATE));
  H5Pset_obj_track_times(fcpl.get(), 0);
  // Spec section 11.4: persistent free-space management, so the space a
  // rewritten compressed chunk leaves is reused, also after the file is
  // closed and reopened; it needs the 1.10 file format.
  need(H5Pset_file_space_strategy(fcpl.get(), H5F_FSPACE_STRATEGY_FSM_AGGR, 1,
                                  1) >= 0,
       "cannot set the file-space strategy");
  Id fapl(H5Pcreate(H5P_FILE_ACCESS));
  need(H5Pset_libver_bounds(fapl.get(), H5F_LIBVER_EARLIEST, H5F_LIBVER_V110) >= 0,
       "cannot set the library version bounds");
  f.made_ = create_exclusively(path);
  // HDF5 then writes into the file made here.
  f.kept_ = std::make_shared<KeptState>(f.made_);
  need(KeptState::use(fapl.get(), f.kept_), "cannot set the file driver");
  f.id_ = Id(H5Fcreate(path.c_str(), H5F_ACC_TRUNC, fcpl.get(), fapl.get()));
  if (!f.id_.valid()) {
    throw Error("", "cannot write the new file \"" + path +
                        "\" (no space left on the device?); " + f.discard(path));
  }
  f.descriptor_ = OwnDescriptor(f.id_.get());
  return f;
}

File File::create_marked(const std::string& path, int level, bool shuffle) {
  need(level >= 0 && level <= 9, "a gzip level is 0 to 9, not " + std::to_string(level));
  close_inherited();
  check_new_name(path);
  File f;
  f.creates_marked_ = Marked{level, shuffle};
  Id fcpl(H5Pcreate(H5P_FILE_CREATE));
  H5Pset_obj_track_times(fcpl.get(), 0);
  keep_attributes_in_header(fcpl.get());
  Id fapl(H5Pcreate(H5P_FILE_ACCESS));
  need(H5Pset_libver_bounds(fapl.get(), H5F_LIBVER_V110, H5F_LIBVER_V110) >= 0,
       "cannot set the library version bounds");
  f.made_ = create_exclusively(path);
  // HDF5 then writes into the file made here.
  f.id_ = Id(H5Fcreate(path.c_str(), H5F_ACC_TRUNC, fcpl.get(), fapl.get()));
  if (!f.id_.valid()) {
    throw Error("", "cannot write the new file \"" + path +
                        "\" (no space left on the device?); " + f.discard(path));
  }
  f.descriptor_ = OwnDescriptor(f.id_.get());
  return f;
}

FileState File::state() const {
  void* handle = nullptr;
  if (H5Fget_vfd_handle(id_.get(), H5P_DEFAULT, &handle) < 0 || handle == nullptr) return {};
  return state_of(*static_cast<int*>(handle));
}

std::uint32_t File::edges() const {
#if defined(_WIN32)
  return 0;   // reading beside HDF5 would move its place in the file
#else
  void* handle = nullptr;
  if (H5Fget_vfd_handle(id_.get(), H5P_DEFAULT, &handle) < 0 || handle == nullptr) return 0;
  const int fd = *static_cast<int*>(handle);
  const std::uint64_t size = state_of(fd).size, edge = std::uint64_t(1) << 20;
  std::vector<unsigned char> bytes(static_cast<std::size_t>(std::min(size, edge)));
  uLong sum = crc32_z(0, nullptr, 0);
  for (const std::uint64_t from : {std::uint64_t(0), size - bytes.size()}) {
    std::size_t have = 0;
    while (have < bytes.size()) {
      const ssize_t n = ::pread(fd, bytes.data() + have, bytes.size() - have,
                                static_cast<off_t>(from + have));
      if (n <= 0) break;
      have += static_cast<std::size_t>(n);
    }
    sum = crc32_z(sum, bytes.data(), have);
  }
  return static_cast<std::uint32_t>(sum);
#endif
}

void File::read_marked() {
  reads_marked_ = true;
  chunks_.only_checked();
}

unsigned File::superblock_version() const {
  H5F_info2_t info;
  return H5Fget_info2(id_.get(), &info) >= 0 ? info.super.version : 0;
}

unsigned File::header_version(const std::string& path, bool* attributes_outside) const {
  H5O_native_info_t info;
  if (H5Oget_native_info_by_name(id_.get(), path.c_str(), &info,
                                 H5O_NATIVE_INFO_HDR | H5O_NATIVE_INFO_META_SIZE,
                                 H5P_DEFAULT) < 0) {
    return 0;
  }
  *attributes_outside = info.meta_size.attr.index_size > 0 || info.meta_size.attr.heap_size > 0;
  return info.hdr.version;
}

std::string File::discard(const std::string& path) {
  // Asked while the file is still open, so that no other has its number.
  FileState now;
  const bool known = state_of(path, now).empty();
  const FileState made = made_;
  descriptor_ = OwnDescriptor();   // before its number is free, as its destructor would
  *this = File();
  return removed(path, made, now, known);
}

bool File::is_at(const std::string& path) const {
  FileState now;
  if (made_.id == 0 || !state_of(path, now).empty()) return true;   // some drives give every file the number 0
  return now.same_file(made_);
}

void File::need_not_failed() const {
  need(!failed_, "an earlier write to the file failed");
}

void File::set_format(const char* format) {
  Id object = open_object(id_.get(), "/", &failed_);
  Id attr(H5Aopen(object.get(), "format", H5P_DEFAULT));
  Id type(H5Aget_type(attr.get()));
  need(type.valid() && H5Tget_size(type.get()) == std::strlen(kHalfWritten) &&
           H5Awrite(attr.get(), type.get(), format) >= 0,
       "cannot write the attribute \"format\"");
}

void File::whole() {
  // The mark is on the disk while the rest is written over the last whole state (kept_state.hpp).
  set_format(kHalfWritten);
  flush();
  kept_->marked();
  set_format("gamut/1");
  flush();
  failed_ = !kept_->whole();
  need(!failed_, "cannot write the file");
}

bool File::go_back() {
  const std::shared_ptr<KeptState> state = kept_;
  state->go_back();
  descriptor_ = OwnDescriptor();   // before its number is free, as its destructor would
  *this = File();
  return !state->broken();
}

void File::flush() {
  need_not_failed();
  failed_ = H5Fflush(id_.get(), H5F_SCOPE_GLOBAL) < 0;
  need(!failed_, "cannot flush the file");
}

void File::close() {
  need_not_failed();
  failed_ = !descriptor_.closing([this] { return id_.close(); });
  need(!failed_, "cannot close the file");
}

LinkKind File::link_kind(const std::string& path) const {
  if (path == "/") return LinkKind::Hard;
  std::size_t at = 1;
  LinkKind last = LinkKind::Hard;
  while (at <= path.size()) {
    const std::size_t next = path.find('/', at);
    const std::string prefix =
        next == std::string::npos ? path : path.substr(0, next);
    H5L_info2_t info;
    if (H5Lget_info2(id_.get(), prefix.c_str(), &info, H5P_DEFAULT) < 0) {
      return LinkKind::Missing;
    }
    switch (info.type) {
      case H5L_TYPE_HARD: last = LinkKind::Hard; break;
      case H5L_TYPE_SOFT: last = LinkKind::Soft; break;
      case H5L_TYPE_EXTERNAL: last = LinkKind::External; break;
      default: last = LinkKind::Other; break;
    }
    if (next == std::string::npos) break;
    if (last != LinkKind::Hard) return last;
    at = next + 1;
  }
  return last;
}

bool File::exists(const std::string& path) const {
  return link_kind(path) != LinkKind::Missing;
}

namespace {

Error unreadable(const std::string& path) {
  return Error("E23", "cannot read \"" + path + "\"; the file is damaged there", concept_path(path));
}

}  // namespace

H5O_type_t File::object_type(const std::string& path) const {
  if (link_kind(path) != LinkKind::Hard) return H5O_TYPE_UNKNOWN;
  H5O_info2_t info;
  if (H5Oget_info_by_name3(id_.get(), path.c_str(), &info, H5O_INFO_BASIC,
                           H5P_DEFAULT) < 0) {
    throw unreadable(path);
  }
  return info.type;
}

bool File::is_group(const std::string& path) const {
  return object_type(path) == H5O_TYPE_GROUP;
}

bool File::is_dataset(const std::string& path) const {
  return object_type(path) == H5O_TYPE_DATASET;
}

std::vector<Member> File::members(const std::string& path, std::vector<Error>* damaged) const {
  MemberVisit visit;
  std::vector<Error> errors;
  if (is_group(path)) {
    Id group(H5Gopen2(id_.get(), path.c_str(), H5P_DEFAULT));
    need(group.valid(), "cannot open the group \"" + path + "\"");
    // One ordered iteration, never a lookup per index, which is quadratic
    // on groups in dense link storage.
    hsize_t at = 0;
    if (H5Literate2(group.get(), H5_INDEX_NAME, H5_ITER_INC, &at, collect_member, &visit) < 0) {
      errors.push_back(Error("E23", "cannot list the group \"" + path + "\"", concept_path(path)));
    }
    for (const std::string& name : visit.unreadable) {
      errors.push_back(unreadable((path == "/" ? path : path + "/") + name));
    }
  }
  if (damaged == nullptr && !errors.empty()) throw errors.front();
  if (damaged != nullptr) *damaged = std::move(errors);
  return std::move(visit.members);
}

namespace {

// Read just one declaration when choosing a reader or opening for append.
std::vector<RawAttr> attributes_of(hid_t object_id, const std::string& path,
                                   const char* only = nullptr) {
  std::vector<RawAttr> out;
  std::vector<std::string> names;
  if (only != nullptr) {
    names.emplace_back(only);
  } else {
    hsize_t at = 0;
    if (H5Aiterate2(object_id, H5_INDEX_NAME, H5_ITER_INC, &at, collect_attr_name, &names) < 0) {
      throw Error("E23", "cannot list the attributes of \"" + path + "\"", concept_path(path));
    }
  }
  for (const std::string& attr_name : names) {
    if (only != nullptr && H5Aexists(object_id, only) == 0) break;
    Id attr(H5Aopen(object_id, attr_name.c_str(), H5P_DEFAULT));
    if (!attr.valid()) {
      throw Error("E23", "cannot open the attribute " + attr_name + " of \"" + path + "\"",
                  concept_path(path));
    }
    RawAttr a;
    a.name = attr_name;
    Id type(H5Aget_type(attr.get()));
    Id space(H5Aget_space(attr.get()));
    a.type = type_of(type.get(), space.get());
    // Every attribute the format defines is a scalar, so only scalars are
    // read; anything larger is marked and its contents never allocated (a
    // crafted file can declare millions of elements).
    const std::size_t points = a.type.points;
    const bool readable = points == 1;
    if (points > 1) a.too_large = true;

    if (a.type.klass == H5T_STRING && readable) {
      bool read = false;
      if (a.type.variable_length) {
        std::vector<char*> values(points, nullptr);
        Id mem(H5Tcopy(H5T_C_S1));
        H5Tset_size(mem.get(), H5T_VARIABLE);
        H5Tset_cset(mem.get(), a.type.cset);
        read = H5Aread(attr.get(), mem.get(), values.data()) >= 0;
        if (read && values[0] != nullptr) a.raw_bytes = values[0];
        for (char* p : values) {
          if (p != nullptr) H5free_memory(p);
        }
      } else if (a.type.size > 0 && points > kMaxAttributeBytes / a.type.size) {
        a.too_large = true;
      } else {
        std::string bytes(a.type.size * points, '\0');
        read = !bytes.empty() && H5Aread(attr.get(), type.get(), &bytes[0]) >= 0;
        if (read) a.raw_bytes = bytes.substr(0, a.type.size);
      }
      a.value = AttrValue::text(strip_nul(a.raw_bytes));
      a.as_stored = read && valid_utf8(a.value.as_text());
    } else if ((a.type.klass == H5T_INTEGER || a.type.klass == H5T_FLOAT) && !a.type.standard) {
      a.value = AttrValue::text("");   // never read, and so never taken for a number
    } else if (a.type.klass == H5T_INTEGER && readable) {
      std::vector<std::int64_t> values(points, 0);
      if (H5Aread(attr.get(), H5T_NATIVE_INT64, values.data()) >= 0) {
        // An unsigned value past int64 reads as the largest one.
        a.as_stored = a.type.size < 8 || a.type.is_signed || values[0] != INT64_MAX;
        if (a.type.size == 1 && a.type.is_signed) {
          a.value = AttrValue::boolean(values[0] != 0);
          a.exact_bool = values[0] == 0 || values[0] == 1;
          a.signed_byte = static_cast<int>(values[0]);
        } else {
          a.value = AttrValue::integer(values[0]);
          a.exact_int = a.type.scalar_dataspace &&
                        (H5Tequal(type.get(), H5T_STD_I32LE) > 0 ||
                         H5Tequal(type.get(), H5T_STD_I64LE) > 0);
        }
      }
    } else if (a.type.klass == H5T_FLOAT && readable) {
      std::vector<double> values(points, 0.0);
      if (H5Aread(attr.get(), H5T_NATIVE_DOUBLE, values.data()) >= 0) {
        a.value = AttrValue::real(values[0]);
        a.as_stored = a.type.size <= 8;
      }
    } else if (a.type.klass == H5T_ENUM && a.type.standard && readable && a.type.size == 1) {
      // h5py's boolean: an enum of FALSE and TRUE.
      signed char v = 0;
      char name[8] = "";
      if (H5Aread(attr.get(), type.get(), &v) >= 0 && (v == 0 || v == 1) &&
          H5Tenum_nameof(type.get(), &v, name, sizeof name) >= 0 &&
          std::strcmp(name, v == 1 ? "TRUE" : "FALSE") == 0) {
        a.value = AttrValue::boolean(v == 1);
        a.as_stored = true;
      }
    }
    out.push_back(a);
  }
  return out;
}

}  // namespace

std::vector<RawAttr> File::attributes(const std::string& path, const char* only) const {
  if (link_kind(path) != LinkKind::Hard) return {};
  return attributes_of(open_object(id_.get(), path, &failed_).get(), path, only);
}

std::string File::first_attribute(const std::string& path) const {
  if (link_kind(path) != LinkKind::Hard) return {};
  Id object = open_object(id_.get(), path, &failed_);
  std::string name;
  hsize_t at = 0;
  need(H5Aiterate2(object.get(), H5_INDEX_NAME, H5_ITER_INC, &at, first_attr_name, &name) >= 0,
       "cannot list the attributes of \"" + path + "\"");
  return name;
}


namespace {

// A dataset's type and its shape with maxshape.
DsetInfo& with_shape(hid_t dset, DsetInfo& info) {
  Id type(H5Dget_type(dset));
  Id space(H5Dget_space(dset));
  info.type = type_of(type.get(), space.get());
  const int rank = H5Sget_simple_extent_ndims(space.get());
  if (rank > 0) {
    info.shape.resize(static_cast<std::size_t>(rank));
    info.maxshape.resize(static_cast<std::size_t>(rank));
    H5Sget_simple_extent_dims(space.get(), info.shape.data(), info.maxshape.data());
  }
  return info;
}

}  // namespace

void File::need_hard_link(const std::string& path) const {
  const LinkKind kind = link_kind(path);
  if (kind != LinkKind::Hard && kind != LinkKind::Missing) {
    throw Error("E22", "\"" + path + "\" is reached through " + link_kind_name(kind) +
                           "; a file holds hard links only, and readers never follow others",
                concept_path(path));
  }
}

Id File::open_dataset(const std::string& path) const {
  const bool known = inside_.count(path) != 0;
  if (!known) need_hard_link(path);
  Id dset(H5Dopen2(id_.get(), path.c_str(), H5P_DEFAULT), &failed_);
  need(dset.valid(), "cannot open \"" + path + "\"");
  // How a dataset stores its values is fixed when it is created, so each
  // is checked once per open file.
  if (!known) {
    const std::string outside = outside_storage(dset.get(), path);
    if (!outside.empty()) throw Error("E22", outside, concept_path(path));
    inside_.insert(path);
  }
  return dset;
}

std::string File::stored_outside(const std::string& path) const {
  need_hard_link(path);
  Id dset(H5Dopen2(id_.get(), path.c_str(), H5P_DEFAULT), &failed_);
  need(dset.valid(), "cannot open \"" + path + "\"");
  return outside_storage(dset.get(), path);
}

std::string File::bare_scale_conflict(const std::string& path) const {
  need_hard_link(path);
  Id dset(H5Dopen2(id_.get(), path.c_str(), H5P_DEFAULT), &failed_);
  if (!dset.valid()) return "cannot open the dimension scale";
  H5D_space_status_t status = H5D_SPACE_STATUS_ERROR;
  if (H5Dget_space_status(dset.get(), &status) < 0 ||
      status != H5D_SPACE_STATUS_NOT_ALLOCATED) {
    return "a dimension without a variable must have no stored values";
  }
  Id dcpl(H5Dget_create_plist(dset.get()));
  H5D_fill_value_t fill = H5D_FILL_VALUE_ERROR;
  if (!dcpl.valid() || H5Pfill_value_defined(dcpl.get(), &fill) < 0 ||
      fill == H5D_FILL_VALUE_USER_DEFINED) {
    return "a dimension without a variable cannot carry a custom fill value";
  }
  return {};
}

// The bytes of the file `object` is in, those it has not written out included.
std::uint64_t file_bytes(hid_t object) {
  Id file(H5Iget_file_id(object));
  hsize_t size = 0;
  need(file.valid() && H5Fget_filesize(file.get(), &size) >= 0, "cannot read the size of the file");
  return size;
}

namespace {

// Whether a chunked dataset's shape numbers more chunks than its file has
// bytes. A stored chunk takes at least one, so some were never written, and
// the work a read would do is out of proportion to the file: HDF5 walks a
// chunk index as far as the shape claims.
bool more_chunks_than_bytes(hid_t dset, const DsetInfo& info) {
  if (!info.chunked) return false;
  const std::uint64_t bytes = file_bytes(dset);
  std::uint64_t chunks = 1;
  bool more = false;
  for (std::size_t a = 0; a < info.shape.size(); ++a) {
    if (info.shape[a] == 0) return false;
    const std::uint64_t n = info.chunk[a] == 0 ? 1 : (info.shape[a] - 1) / info.chunk[a] + 1;
    more = more || chunks > bytes / n;
    if (!more) chunks *= n;
  }
  return more;
}

bool fill_value_set(hid_t dcpl) {
  H5D_fill_value_t fill = H5D_FILL_VALUE_DEFAULT;
  return H5Pfill_value_defined(dcpl, &fill) >= 0 && fill == H5D_FILL_VALUE_USER_DEFINED;
}

}  // namespace

void File::need_written(hid_t dset, const std::string& path, const DsetInfo& info) const {
  if (!more_chunks_than_bytes(dset, info)) return;
  throw Error("E20", "\"" + path + "\" has more chunks by its shape than the file has bytes, so part of "
                     "it was never written; every element is written (spec section 11.1)",
              concept_path(path));
}

DsetInfo File::check_written(const std::string& path) const {
  Id dset;
  DsetInfo info = opened(path, &dset, false);
  if (info.is_dataset) need_written(dset.get(), path, info);
  return info;
}

void File::check_chunks(const std::string& path) const {
  Id dset = open_dataset(path);
  const DsetInfo info = described(dset.get(), false);
  if (!info.chunked || info.shape.empty()) return;
  need_written(dset.get(), path, info);
  (void)chunks_.stored_whole(dset.get(), path, info);
}

bool File::has_unwritten_part(const std::string& path) const {
  Id dset = open_dataset(path);
  const DsetInfo info = described(dset.get(), false);
  for (const hsize_t x : info.shape) {
    if (x == 0) return false;
  }
  if (info.chunked && !info.shape.empty()) {
    return more_chunks_than_bytes(dset.get(), info) || chunks_.unwritten(dset.get(), path, info);
  }
  H5D_space_status_t status = H5D_SPACE_STATUS_ERROR;
  return H5Dget_space_status(dset.get(), &status) >= 0 && status == H5D_SPACE_STATUS_NOT_ALLOCATED;
}

DsetInfo File::dataset_shape(const std::string& path) const {
  DsetInfo info;
  if (!is_dataset(path)) return info;
  info.is_dataset = true;
  Id dset(open_dataset(path));
  return with_shape(dset.get(), info);
}

std::pair<std::vector<RawAttr>, DsetInfo> File::inspect(const std::string& path) const {
  if (link_kind(path) != LinkKind::Hard) return {};
  Id object = open_object(id_.get(), path, &failed_);
  DsetInfo info;
  if (H5Iget_type(object.get()) == H5I_DATASET) {
    const std::string outside = outside_storage(object.get(), path);
    if (!outside.empty()) throw Error("E22", outside, concept_path(path));
    inside_.insert(path);
    info.is_dataset = true;
    with_shape(object.get(), info);
    info.has_fill_value_set = fill_value_set(Id(H5Dget_create_plist(object.get())).get());
  }
  return {attributes_of(object.get(), path), info};
}

DsetInfo File::dataset_info(const std::string& path, bool scales) const {
  Id dset;
  return opened(path, &dset, scales);
}

DsetInfo File::opened(const std::string& path, Id* dset, bool scales) const {
  DsetInfo info;
  if (!is_dataset(path)) return info;
  *dset = open_dataset(path);
  return described(dset->get(), scales);
}

DsetInfo File::described(hid_t dset, bool scales) const {
  DsetInfo info;
  info.is_dataset = true;
  with_shape(dset, info);
  const int rank = static_cast<int>(info.shape.size());
  Id dcpl(H5Dget_create_plist(dset));
  info.chunked = H5Pget_layout(dcpl.get()) == H5D_CHUNKED;
  if (info.chunked && rank > 0) {
    info.chunk.resize(static_cast<std::size_t>(rank));
    H5Pget_chunk(dcpl.get(), rank, info.chunk.data());
  }
  const int filters = H5Pget_nfilters(dcpl.get());
  for (int i = 0; i < filters; ++i) {
    unsigned flags = 0;
    unsigned config = 0;
    std::size_t count = 0;
    if (H5Pget_filter2(dcpl.get(), static_cast<unsigned>(i), &flags, &count,
                       nullptr, 0, nullptr, &config) < 0) {
      continue;
    }
    if (count > kMaxFilterParameters) count = kMaxFilterParameters;
    std::vector<unsigned> params(count, 0u);
    std::size_t given = count;
    const H5Z_filter_t id = H5Pget_filter2(
        dcpl.get(), static_cast<unsigned>(i), &flags, &given,
        params.empty() ? nullptr : params.data(), 0, nullptr, &config);
    if (id < 0) continue;
    if (given < params.size()) params.resize(given);
    info.filters.emplace_back(static_cast<int>(id), params);
  }
  info.has_fill_value_set = fill_value_set(dcpl.get());
  unsigned crt_order = 0;
  if (H5Pget_attr_creation_order(dcpl.get(), &crt_order) >= 0) {
    info.attr_order_tracked = (crt_order & H5P_CRT_ORDER_TRACKED) != 0;
    info.attr_order_indexed = (crt_order & H5P_CRT_ORDER_INDEXED) != 0;
  }
  if (!scales) return info;
  info.is_scale = is_dimension_scale(dset);
  info.scales.resize(static_cast<std::size_t>(rank > 0 ? rank : 0));
  info.scale_keys.resize(info.scales.size());
  if (!info.is_scale) {
    if (class_ok(dset) && dimension_list_ok(dset, rank)) {
      for (int axis = 0; axis < rank; ++axis) {
        const std::size_t a = static_cast<std::size_t>(axis);
        ScaleVisit visit{&info.scales[a], &info.scale_keys[a], this};
        int index = 0;
        H5DSiterate_scales(dset, static_cast<unsigned>(axis), &index,
                           collect_scale, &visit);
      }
    }
  } else if (rank == 1) {
    // A coordinate variable carries itself as its own scale.
    info.scales[0].push_back(dataset_link_name(dset));
  }
  return info;
}

namespace {

// The file-space selection and per-axis counts for `sel` over `shape`.
// The selection is the cartesian product of each axis's runs; axes
// beyond `sel` are whole.
// The runs `sel` picks on each axis of `shape` and how many positions that
// is; axes beyond `sel` are whole.
std::vector<Runs> runs_of(const std::string& path, const std::vector<hsize_t>& shape,
                          const std::vector<Selection>& sel, std::vector<hsize_t>* count) {
  const std::size_t rank = shape.size();
  need(sel.size() <= rank, "\"" + path + "\" has " + std::to_string(rank) +
                               " axes and was given " +
                               std::to_string(sel.size()) + " selections");
  std::vector<Runs> runs(rank);
  count->assign(rank, 0);
  for (std::size_t a = 0; a < rank; ++a) {
    const std::int64_t length = static_cast<std::int64_t>(shape[a]);
    if (a < sel.size()) {
      (*count)[a] = static_cast<hsize_t>(sel[a].count(length, path));
      runs[a] = sel[a].runs(length, path);
    } else {
      (*count)[a] = shape[a];
      if (length > 0) runs[a].emplace_back(0, length);
    }
  }
  return runs;
}

std::vector<hsize_t> select(hid_t space, const std::string& path,
                            const std::vector<hsize_t>& shape,
                            const std::vector<Selection>& sel) {
  const std::size_t rank = shape.size();
  std::vector<hsize_t> count;
  const std::vector<Runs> runs = runs_of(path, shape, sel, &count);
  for (std::size_t a = 0; a < rank; ++a) {
    if (count[a] == 0) {
      H5Sselect_none(space);
      return count;
    }
  }
  if (rank == 0) {
    H5Sselect_all(space);
    return count;
  }
  // Odometer over the runs of every axis.
  std::vector<std::size_t> at(rank, 0);
  bool first = true;
  std::vector<hsize_t> start(rank), block(rank);
  while (true) {
    for (std::size_t a = 0; a < rank; ++a) {
      start[a] = static_cast<hsize_t>(runs[a][at[a]].first);
      block[a] = static_cast<hsize_t>(runs[a][at[a]].second);
    }
    H5Sselect_hyperslab(space, first ? H5S_SELECT_SET : H5S_SELECT_OR,
                        start.data(), nullptr, block.data(), nullptr);
    first = false;
    std::size_t a = rank;
    while (a > 0) {
      --a;
      if (++at[a] < runs[a].size()) break;
      at[a] = 0;
      if (a == 0) return count;
    }
  }
}

}  // namespace

std::vector<std::int64_t> File::selected_shape(
    const std::string& path, const std::vector<Selection>& sel) const {
  const DsetInfo info = dataset_info(path, false);
  need(info.is_dataset, "\"" + path + "\" is not a dataset");
  std::vector<std::int64_t> out;
  for (std::size_t a = 0; a < info.shape.size(); ++a) {
    const std::int64_t length = static_cast<std::int64_t>(info.shape[a]);
    out.push_back(a < sel.size() ? sel[a].count(length, path) : length);
  }
  return out;
}

std::size_t checked_count(const std::string& path, std::size_t item,
                          std::initializer_list<std::int64_t> factors) {
  std::size_t n = 1;
  bool over = false;
  for (const std::int64_t f : factors) {
    if (f < 0) throw Error("E21", path + ": a negative count", path);
    const std::size_t x = static_cast<std::size_t>(f);
    if (x != 0 && n > kMaxDatasetElements / x) over = true;
    else n *= x;
  }
  if (over || n > kMaxDatasetElements || n > kMaxDatasetBytes / item) {
    throw Error("E26", path + ": more elements than this reader reads at once", path);
  }
  return n;
}

std::size_t check_chunks_touched(const std::string& path, const DsetInfo& info,
                                 const std::vector<Selection>& sel) {
  if (!info.chunked || info.chunk.size() != info.shape.size() || info.shape.empty()) return 0;
  // Only chunks smaller than the default layout's (spec section 11.4) are
  // capped: a file written with the defaults reads to the element cap.
  {
    const std::vector<hsize_t> trailing(info.shape.begin() + 1, info.shape.end());
    const std::vector<hsize_t> dflt =
        leading_chunk(info.type.size == 0 ? 1 : info.type.size, trailing);
    std::size_t have = 1, want = 1;
    for (const hsize_t c : info.chunk) have *= static_cast<std::size_t>(c == 0 ? 1 : c);
    for (const hsize_t c : dflt) want *= static_cast<std::size_t>(c == 0 ? 1 : c);
    if (have >= want) return 0;
  }
  std::size_t total = 1;
  for (std::size_t a = 0; a < info.shape.size(); ++a) {
    const std::int64_t length = static_cast<std::int64_t>(info.shape[a]);
    const std::int64_t c = static_cast<std::int64_t>(info.chunk[a] == 0 ? 1 : info.chunk[a]);
    std::vector<std::pair<std::int64_t, std::int64_t>> runs;
    if (a < sel.size()) {
      runs = sel[a].runs(length, path);
    } else if (length > 0) {
      runs.emplace_back(0, length);
    }
    // Distinct chunk indices along this axis; runs are increasing.
    std::size_t touched = 0;
    std::int64_t last = -1;
    for (const auto& r : runs) {
      if (r.second <= 0) continue;
      std::int64_t first = r.first / c;
      const std::int64_t end = (r.first + r.second - 1) / c;
      if (first <= last) first = last + 1;
      if (end >= first) touched += static_cast<std::size_t>(end - first + 1);
      last = std::max(last, end);
    }
    if (touched == 0) return 0;
    if (total > kMaxChunksRead / touched) total = kMaxChunksRead + 1;
    else total *= touched;
  }
  if (total > kMaxChunksRead) {
    throw Error("E26", "\"" + path + "\": the read touches more than " +
                           std::to_string(kMaxChunksRead) + " chunks smaller than the default "
                           "layout; read fewer rows, or rewrite the file with the default "
                           "chunks (write_copy)", concept_path(path));
  }
  return total;
}

bool File::read_here(hid_t dset, const std::string& path, const DsetInfo& info,
                     const std::vector<Selection>& sel) const {
  if (!info.chunked || info.shape.empty()) return false;
  if (reads_marked_) return true;
  const std::size_t touched = check_chunks_touched(path, info, sel);
  need_written(dset, path, info);
  return !chunks_.stored_whole(dset, path, info) || touched > kMaxChunksByHdf5;
}

bool File::read_gathered(const std::string& path, const std::vector<hsize_t>& shape, DType mem,
                         const std::vector<Selection>& sel, void* out,
                         std::size_t out_bytes) const {
  // HDF5 joins hyperslabs at a cost that grows faster than their number:
  // 400 x 400 scattered indices took 2 s against 0.02 s for the whole
  // field.  Many blocks are read as one bounding box and gathered here.
  const std::size_t rank = shape.size();
  if (rank == 0 || sel.empty()) return false;
  std::vector<std::vector<std::pair<std::int64_t, std::int64_t>>> runs(rank);
  std::vector<std::int64_t> lo(rank);
  std::vector<std::size_t> extent(rank);
  std::vector<Selection> box(rank);
  std::size_t blocks = 1, box_elems = 1, n = 1;
  const std::size_t kMaxBlocks = 64;
  for (std::size_t a = 0; a < rank; ++a) {
    const std::int64_t length = static_cast<std::int64_t>(shape[a]);
    if (a < sel.size()) {
      runs[a] = sel[a].runs(length, path);
    } else if (length > 0) {
      runs[a].emplace_back(0, length);
    }
    if (runs[a].empty()) return false;
    blocks = blocks > kMaxBlocks ? blocks : blocks * runs[a].size();
    lo[a] = runs[a].front().first;
    const std::int64_t hi = runs[a].back().first + runs[a].back().second;
    extent[a] = static_cast<std::size_t>(hi - lo[a]);
    box[a] = Selection::range(lo[a], hi);
    if (box_elems > kMaxDatasetElements / extent[a]) return false;
    box_elems *= extent[a];
    std::size_t selected = 0;
    for (const auto& r : runs[a]) selected += static_cast<std::size_t>(r.second);
    n *= selected;
  }
  if (blocks <= kMaxBlocks) return false;
  const std::size_t item = dtype_size(mem);
  if (out_bytes != n * item) return false;   // the plain path reports it
  // The box may hold much that is not selected; it is used while it stays
  // within a few times the result (or 64 MiB).
  const std::size_t cap = std::max<std::size_t>(std::size_t(64) << 20, 4 * out_bytes);
  if (box_elems > cap / item) return false;
  std::vector<unsigned char> tmp(box_elems * item);
  read(path, mem, box, tmp.data(), tmp.size());
  std::vector<std::size_t> stride(rank, 1);
  for (std::size_t a = rank - 1; a > 0; --a) stride[a - 1] = stride[a] * extent[a];
  // Positions selected on every axis but the last, relative to the box; the
  // last axis is copied a run at a time.
  std::vector<std::vector<std::size_t>> at_axis(rank - 1);
  for (std::size_t a = 0; a + 1 < rank; ++a) {
    for (const auto& r : runs[a]) {
      for (std::int64_t j = 0; j < r.second; ++j) {
        at_axis[a].push_back(static_cast<std::size_t>(r.first + j - lo[a]));
      }
    }
  }
  unsigned char* dst = static_cast<unsigned char*>(out);
  std::vector<std::size_t> at(rank - 1, 0);
  while (true) {
    std::size_t base = 0;
    for (std::size_t a = 0; a + 1 < rank; ++a) base += at_axis[a][at[a]] * stride[a];
    for (const auto& r : runs[rank - 1]) {
      const std::size_t bytes = static_cast<std::size_t>(r.second) * item;
      std::memcpy(dst, tmp.data() + (base + static_cast<std::size_t>(r.first - lo[rank - 1])) * item,
                  bytes);
      dst += bytes;
    }
    std::size_t a = rank - 1;
    bool done = true;
    while (a > 0) {
      --a;
      if (++at[a] < at_axis[a].size()) {
        done = false;
        break;
      }
      at[a] = 0;
    }
    if (done) break;
  }
  return true;
}

namespace {

// Before HDF5 converts any value from or to the stored type.
void need_standard(const AttrType& type, const std::string& path) {
  if ((type.klass == H5T_INTEGER || type.klass == H5T_FLOAT) && !type.standard) {
    throw Error("E4", "\"" + path + "\" is stored as a number type that is not one of HDF5's standard "
                      "integers and IEEE floats", concept_path(path));
  }
}

}  // namespace

void File::read(const std::string& path, DType mem,
                const std::vector<Selection>& sel, void* out,
                std::size_t out_bytes, int threads) const {
  need(mem != DType::String, "strings are read with read_strings");
  Id dset;
  const DsetInfo info = opened(path, &dset, false);
  need(info.is_dataset, "\"" + path + "\" is not a dataset");
  need_standard(info.type, path);
  auto need_bytes = [&](std::size_t n) {
    need(out_bytes == n * dtype_size(mem),
         "\"" + path + "\": the buffer holds " + std::to_string(out_bytes) +
             " bytes and the selection needs " + std::to_string(n * dtype_size(mem)));
  };
  if (read_here(dset.get(), path, info, sel)) {
    std::vector<hsize_t> count;
    const std::vector<Runs> runs = runs_of(path, info.shape, sel, &count);
    // The caller of a marked file has made room for what it asks.
    const std::size_t n = checked_product(
        path, count, reads_marked_ ? std::numeric_limits<std::size_t>::max() / 16 : kMaxDatasetElements);
    need_bytes(n);
    if (n == 0) return;
    chunks_.read(dset.get(), path, info, memory_type(mem), dtype_size(mem), runs, out, n, threads);
    return;
  }
  if (read_gathered(path, info.shape, mem, sel, out, out_bytes)) return;
  Id space(H5Dget_space(dset.get()));
  const std::vector<hsize_t> count = select(space.get(), path, info.shape, sel);
  const std::size_t n = checked_product(path, count, kMaxDatasetElements);
  need_bytes(n);
  if (n == 0) return;
  Id memspace = count.empty() ? Id(H5Screate(H5S_SCALAR))
                              : Id(H5Screate_simple(static_cast<int>(count.size()),
                                                    count.data(), nullptr));
  need(H5Dread(dset.get(), memory_type(mem), memspace.get(), space.get(),
               H5P_DEFAULT, out) >= 0,
       "cannot read \"" + path + "\"");
}

void File::read_runs(const std::string& path, DType mem, const std::vector<Runs>& runs, void* out,
                     std::size_t out_bytes, int threads) const {
  Id dset;
  const DsetInfo info = opened(path, &dset, false);
  need(reads_marked_ && info.is_dataset && info.chunked, "\"" + path + "\" is not an array");
  std::size_t n = 1;
  for (const Runs& axis : runs) {
    std::size_t count = 0;
    for (const auto& r : axis) count += static_cast<std::size_t>(r.second);
    n *= count;
  }
  need(out_bytes == n * dtype_size(mem), "\"" + path + "\": the buffer does not fit the selection");
  if (n == 0) return;
  chunks_.read(dset.get(), path, info, memory_type(mem), dtype_size(mem), runs, out, n, threads);
}

std::vector<double> File::read_f64(const std::string& path) const {
  const DsetInfo info = check_written(path);
  std::vector<double> out(checked_product(path, info.shape, kMaxDatasetElements));
  read(path, DType::Float64, {}, out.data(), out.size() * sizeof(double));
  return out;
}

std::vector<std::int64_t> File::read_i64(const std::string& path) const {
  const DsetInfo info = check_written(path);
  std::vector<std::int64_t> out(
      checked_product(path, info.shape, kMaxDatasetElements));
  read(path, DType::Int64, {}, out.data(), out.size() * sizeof(std::int64_t));
  return out;
}

std::vector<std::string> File::read_strings(const std::string& path, std::size_t max_entries,
                                            std::size_t max_bytes) const {
  Id dset;
  const DsetInfo info = opened(path, &dset, false);
  need(info.is_dataset && info.type.klass == H5T_STRING,
       "\"" + path + "\" is not a string dataset");
  need(!info.type.variable_length,
       "\"" + path + "\" holds variable-length strings");
  const std::size_t count = checked_product(path, info.shape, max_entries);
  std::vector<std::string> out;
  if (count == 0) return out;
  const std::size_t item = info.type.size;
  if (item != 0 && count > max_bytes / item) {
    throw Error("E26", "\"" + path + "\" declares more bytes than this reader "
                                     "will read");
  }
  Id type(H5Dget_type(dset.get()));
  const bool here = read_here(dset.get(), path, info, {});
  std::string buffer(item * count, '\0');
  if (here) {
    std::vector<hsize_t> counts;
    const std::vector<Runs> runs = runs_of(path, info.shape, {}, &counts);
    chunks_.read(dset.get(), path, info, type.get(), item, runs, &buffer[0], count, 1);
  } else {
    need(H5Dread(dset.get(), type.get(), H5S_ALL, H5S_ALL, H5P_DEFAULT,
                 &buffer[0]) >= 0,
         "cannot read \"" + path + "\"");
  }
  out.reserve(count);
  for (std::size_t i = 0; i < count; ++i) {
    out.push_back(strip_nul(buffer.substr(i * item, item)));
  }
  return out;
}

// --- writing ---------------------------------------------------------

void File::make_group(const std::string& path, bool short_attributes) {
  if (path == "/" || exists(path)) return;
  make_group(parent_of(path));
  Id gcpl(H5Pcreate(H5P_GROUP_CREATE));
  H5Pset_obj_track_times(gcpl.get(), 0);
  if (creates_marked_ && !short_attributes) keep_attributes_in_header(gcpl.get());
  Id group(H5Gcreate2(id_.get(), path.c_str(), H5P_DEFAULT, gcpl.get(),
                      H5P_DEFAULT));
  need(group.valid(), "cannot create the group \"" + path + "\"");
}

void File::write_raw_string_attr(const std::string& path,
                                 const std::string& name,
                                 const std::string& bytes) {
  // Refused here and not by HDF5, which writes some lengths it cannot read
  // back, and, over an existing value, some that no copy of the file holds.
  const std::size_t most = max_text_attribute_bytes(name);
  if (bytes.size() > most) {
    throw Error("", (path == "/" ? std::string() : path + ": ") + "\"" + name + "\" is " +
                        std::to_string(bytes.size()) + " bytes of text, and an attribute holds at "
                        "most " + std::to_string(most), path == "/" ? name : path.substr(1));
  }
  Id object = open_object(id_.get(), path, &failed_);
  const std::size_t size = bytes.empty() ? 1 : bytes.size();
  Id type = string_type(size);
  Id space(H5Screate(H5S_SCALAR));
  Id attr(H5Acreate2(object.get(), name.c_str(), type.get(), space.get(),
                     H5P_DEFAULT, H5P_DEFAULT));
  need(attr.valid(), "cannot create the attribute \"" + name + "\"");
  std::string padded = bytes;
  padded.resize(size, '\0');
  need(H5Awrite(attr.get(), type.get(), padded.data()) >= 0,
       "cannot write the attribute \"" + name + "\"");
}

void File::write_attr(const std::string& path, const std::string& name,
                      const AttrValue& value) {
  if (value.kind() == AttrValue::Kind::Str) {
    if (!valid_utf8(value.as_text())) {
      throw Error("E3", (path == "/" ? std::string() : path + ": ") + "\"" + name + "\" is not valid UTF-8",
                  path == "/" ? name : path.substr(1));
    }
    write_raw_string_attr(path, name, value.as_text());
    return;
  }
  Id object = open_object(id_.get(), path, &failed_);
  Id space(H5Screate(H5S_SCALAR));
  hid_t ftype = H5T_STD_I64LE;
  hid_t mtype = H5T_NATIVE_INT64;
  std::int64_t i = 0;
  signed char b = 0;
  double d = 0.0;
  const void* data = &i;
  switch (value.kind()) {
    case AttrValue::Kind::Bool:
      ftype = H5T_STD_I8LE;
      mtype = H5T_NATIVE_SCHAR;
      b = value.as_bool() ? 1 : 0;
      data = &b;
      break;
    case AttrValue::Kind::Int:
      i = value.as_int();
      break;
    case AttrValue::Kind::Float:
      ftype = H5T_IEEE_F64LE;
      mtype = H5T_NATIVE_DOUBLE;
      d = value.as_float();
      data = &d;
      break;
    case AttrValue::Kind::Str: break;
  }
  Id attr(H5Acreate2(object.get(), name.c_str(), ftype, space.get(),
                     H5P_DEFAULT, H5P_DEFAULT));
  need(attr.valid(), "cannot create the attribute \"" + name + "\"");
  need(H5Awrite(attr.get(), mtype, data) >= 0,
       "cannot write the attribute \"" + name + "\"");
}

void File::remove_attr(const std::string& path, const std::string& name) {
  Id object = open_object(id_.get(), path, &failed_);
  need(H5Aexists(object.get(), name.c_str()) <= 0 || H5Adelete(object.get(), name.c_str()) >= 0,
       "cannot remove the attribute \"" + name + "\"");
}

void File::write_int32_attr(const std::string& path, const std::string& name,
                            std::int32_t value) {
  Id object = open_object(id_.get(), path, &failed_);
  Id space(H5Screate(H5S_SCALAR));
  Id attr(H5Acreate2(object.get(), name.c_str(), H5T_STD_I32LE, space.get(), H5P_DEFAULT,
                     H5P_DEFAULT));
  need(attr.valid(), "cannot create the attribute \"" + name + "\"");
  need(H5Awrite(attr.get(), H5T_NATIVE_INT32, &value) >= 0,
       "cannot write the attribute \"" + name + "\"");
}

void File::replace_attr(const std::string& path, const std::string& name,
                        const AttrValue& value) {
  Id object = open_object(id_.get(), path, &failed_);
  const htri_t exists = H5Aexists(object.get(), name.c_str());
  need(exists >= 0, "cannot inspect the attribute \"" + name + "\"");
  if (exists == 0) {
    try {
      write_attr(path, name, value);
    } catch (...) {
      // Made and not written: it goes again, or the file is not to be kept.
      if (H5Aexists(object.get(), name.c_str()) != 0 && H5Adelete(object.get(), name.c_str()) < 0) {
        failed_ = true;
      }
      throw;
    }
    return;
  }
  // Keep a separate copy: H5Arename can delete its source before failing.
  // A backup name must not grow a compact attribute past its message limit.
  std::string backup;
  // One byte first, then two once those are taken: the backup is written
  // before the original is touched, so one that does not fit is refused
  // with the original intact.
  const std::string letters = "_abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
  std::vector<std::string> candidates;
  for (const char a : letters) candidates.emplace_back(1, a);
  for (const char a : letters) {
    for (const char b : letters) candidates.push_back(std::string{a, b});
  }
  for (const std::string& next : candidates) {
    const htri_t found = H5Aexists(object.get(), next.c_str());
    need(found >= 0, "cannot inspect the recovery attribute \"" + next + "\"");
    if (found == 0) {
      backup = next;
      break;
    }
  }
  need(!backup.empty(),
       "cannot replace \"" + name + "\": no short unused recovery attribute name");
  Id type, space, properties;
  std::vector<unsigned char> bytes;
  {
    Id attr(H5Aopen(object.get(), name.c_str(), H5P_DEFAULT));
    need(attr.valid(), "cannot open the attribute \"" + name + "\"");
    type = Id(H5Aget_type(attr.get()));
    space = Id(H5Aget_space(attr.get()));
    properties = Id(H5Aget_create_plist(attr.get()));
    need(type.valid() && space.valid() && properties.valid(),
         "cannot inspect the attribute \"" + name + "\" for recovery");
    const H5T_class_t kind = H5Tget_class(type.get());
    need(kind == H5T_INTEGER || kind == H5T_FLOAT ||
             (kind == H5T_STRING && H5Tis_variable_str(type.get()) == 0),
         "cannot replace \"" + name + "\": another tool wrote it, in a form this library does not "
         "replace; delete it with that tool first");
    const hssize_t count = H5Sget_simple_extent_npoints(space.get());
    const std::size_t item = H5Tget_size(type.get());
    need(count >= 0 && item > 0, "cannot size the attribute \"" + name + "\"");
    const std::size_t size = checked_product(name,
        {static_cast<hsize_t>(count), static_cast<hsize_t>(item)}, kMaxAttributeBytes);
    bytes.resize(size == 0 ? 1 : size);
    need(H5Aread(attr.get(), type.get(), bytes.data()) >= 0,
         "cannot read the attribute \"" + name + "\" for recovery");
  }
  const auto copy_saved = [&](const std::string& target) {
    Id attr(H5Acreate2(object.get(), target.c_str(), type.get(), space.get(),
                       properties.get(), H5P_DEFAULT));
    need(attr.valid(), "cannot create recovery attribute \"" + target + "\"");
    need(H5Awrite(attr.get(), type.get(), bytes.data()) >= 0,
         "cannot write recovery attribute \"" + target + "\"");
  };
  const auto remove_copy = [&] {
    const htri_t present = H5Aexists(object.get(), backup.c_str());
    need(present >= 0 && (present == 0 ||
             H5Adelete(object.get(), backup.c_str()) >= 0 ||
             H5Aexists(object.get(), backup.c_str()) == 0),
         "cannot clean up recovery attribute \"" + backup + "\" on \"" + path + "\"");
  };
  const auto restore_saved = [&] {
    const htri_t target = H5Aexists(object.get(), name.c_str());
    need(target >= 0 && (target == 0 ||
             H5Adelete(object.get(), name.c_str()) >= 0 ||
             H5Aexists(object.get(), name.c_str()) == 0),
         "cannot remove the failed replacement");
    copy_saved(name);
  };
  // Where the attributes cannot be put back as they were, the file is not to
  // be kept either.
  const bool failed = failed_;
  try {
    copy_saved(backup);
  } catch (...) {
    // Nothing has touched the original, even if creating/writing the copy
    // changed the file before reporting failure.
    failed_ = true;
    remove_copy();
    failed_ = failed;
    throw;
  }
  try {
    need(H5Adelete(object.get(), name.c_str()) >= 0,
         "cannot replace the attribute \"" + name + "\"");
    write_attr(path, name, value);
    need(H5Adelete(object.get(), backup.c_str()) >= 0,
         "cannot remove recovery attribute \"" + backup + "\"");
  } catch (...) {
    // A failed delete may already have removed the copy. Re-establish it
    // from the bounded snapshot before attempting any recovery mutation.
    failed_ = true;
    const htri_t present = H5Aexists(object.get(), backup.c_str());
    if (present <= 0) {
      try {
        need(present >= 0, "cannot inspect recovery attribute \"" + backup + "\"");
        copy_saved(backup);
      } catch (...) {
        // Even if recreating the on-file copy fails, the original bytes and
        // metadata are still in memory. Try restoring them directly.
        try {
          restore_saved();
        } catch (...) {
          throw Error("", "cannot recreate recovery attribute or restore \"" + name +
                              "\" on \"" + path + "\"; replacement state is uncertain");
        }
        remove_copy();
        failed_ = failed;
        throw;
      }
    }
    try {
      restore_saved();
    } catch (...) {
      throw Error("", "cannot restore \"" + name + "\"; previous value is in \"" +
                          backup + "\" on \"" + path + "\"");
    }
    remove_copy();
    failed_ = failed;
    throw;
  }
}

void File::create_dataset(const std::string& path, DType dtype,
                          std::size_t string_size,
                          const std::vector<hsize_t>& shape,
                          const std::vector<hsize_t>& maxshape,
                          const std::vector<hsize_t>& chunk,
                          const FilterPipeline& filters,
                          bool scale_properties) {
  make_group(parent_of(path));
  Id space = make_space(shape, maxshape);
  // A chunk may not exceed a fixed extent: clamp it, keeping at least 1.
  std::vector<hsize_t> fitted = chunk;
  for (std::size_t i = 0; i < fitted.size() && i < shape.size(); ++i) {
    const hsize_t limit = maxshape.empty() ? shape[i] : maxshape[i];
    if (limit != H5S_UNLIMITED && fitted[i] > limit) fitted[i] = limit == 0 ? 1 : limit;
  }
  bool empty = false;
  for (const hsize_t n : shape) empty = empty || n == 0;
  const bool marked = creates_marked_ && !empty;
  if (marked) {
    fitted = marked_chunk(dtype == DType::String ? string_size : dtype_size(dtype), shape);
  }
  Id dcpl = make_dcpl(fitted, marked ? FilterPipeline() : filters);
  if (creates_marked_) keep_attributes_in_header(dcpl.get());
  if (marked) {
    if (dtype != DType::String) {
      need(H5Pset_fill_value(dcpl.get(), file_type(dtype), netcdf_fill_bytes(dtype).data()) >= 0,
           "cannot set the fill value");
    }
    if (shape.empty()) {
      need(H5Pset_layout(dcpl.get(), H5D_COMPACT) >= 0 &&
               H5Pset_alloc_time(dcpl.get(), H5D_ALLOC_TIME_EARLY) >= 0,
           "cannot store a single value in the object header");
      H5Pset_fill_time(dcpl.get(), H5D_FILL_TIME_ALLOC);
    } else {
      // Mandatory filters: a chunk one of them cannot process is an error,
      // never stored without it.
      const std::size_t item = dtype == DType::String ? string_size : dtype_size(dtype);
      const unsigned level = static_cast<unsigned>(creates_marked_->level);
      need((!creates_marked_->shuffle || item == 1 || H5Pset_shuffle(dcpl.get()) >= 0) &&
               H5Pset_filter(dcpl.get(), H5Z_FILTER_DEFLATE, H5Z_FLAG_MANDATORY, 1, &level) >= 0 &&
               H5Pset_fletcher32(dcpl.get()) >= 0,
           "cannot set the filters");
    }
  }
  if (scale_properties && !creates_marked_) {
    // A dataset that will be a dimension scale (the `row` coordinate
    // variable) gets the creation order every scale has (section 9.4).
    H5Pset_attr_creation_order(dcpl.get(),
                               H5P_CRT_ORDER_TRACKED | H5P_CRT_ORDER_INDEXED);
  }
  Id strtype;
  hid_t ftype;
  if (dtype == DType::String) {
    strtype = string_type(string_size);
    ftype = strtype.get();
  } else {
    ftype = file_type(dtype);
  }
  Id dset(H5Dcreate2(id_.get(), path.c_str(), ftype, space.get(), H5P_DEFAULT,
                     dcpl.get(), H5P_DEFAULT), &failed_);
  need(dset.valid(), "cannot create the dataset \"" + path + "\"");
  forget(path);
}

void File::write(const std::string& path, DType mem,
                 const std::vector<hsize_t>& start,
                 const std::vector<hsize_t>& count, const void* data) {
  need(mem != DType::String, "strings are written with write_strings");
  Id dset(open_dataset(path));
  Id space(H5Dget_space(dset.get()));
  need_standard(type_of(Id(H5Dget_type(dset.get())).get(), space.get()), path);
  const int rank = H5Sget_simple_extent_ndims(space.get());
  need(static_cast<std::size_t>(rank) == start.size() &&
           start.size() == count.size(),
       "\"" + path + "\": a write needs a start and count per axis");
  for (const hsize_t c : count) {
    if (c == 0) return;
  }
  std::vector<hsize_t> shape(static_cast<std::size_t>(rank));
  if (rank > 0) H5Sget_simple_extent_dims(space.get(), shape.data(), nullptr);
  // A marked file is only written once, each chunk whole.
  if (!creates_marked_) {
    chunks_.before_write(dset.get(), path, shape, [&] { return described(dset.get(), false); },
                         start, count);
  }
  Id memspace;
  if (rank == 0) {
    memspace = Id(H5Screate(H5S_SCALAR));
  } else {
    need(H5Sselect_hyperslab(space.get(), H5S_SELECT_SET, start.data(),
                             nullptr, count.data(), nullptr) >= 0,
         "\"" + path + "\": the block is outside the dataset");
    memspace = Id(H5Screate_simple(rank, count.data(), nullptr));
  }
  need(written(H5Dwrite(dset.get(), memory_type(mem), memspace.get(), space.get(),
                        H5P_DEFAULT, data)),
       "cannot write \"" + path + "\"");
  if (!creates_marked_) chunks_.after_write(path, start, count);
}

void File::write_chunks(const std::string& path, DType mem, const std::vector<hsize_t>& start,
                        const std::vector<hsize_t>& count, const void* data, int threads) {
  if (!creates_marked_ || start.empty() || H5Tequal(memory_type(mem), file_type(mem)) <= 0) {
    write(path, mem, start, count, data);
    return;
  }
  Id dset(open_dataset(path));
  const DsetInfo info = described(dset.get(), false);
  const std::vector<hsize_t>& chunk = info.chunk;
  std::size_t axis = 0;
  while (axis + 1 < chunk.size() && chunk[axis] == 1) ++axis;
  const std::size_t item = dtype_size(mem);
  std::size_t below = item;   // bytes of one entry of `axis`
  for (std::size_t a = axis + 1; a < chunk.size(); ++a) below *= static_cast<std::size_t>(chunk[a]);
  const std::size_t whole = static_cast<std::size_t>(chunk[axis]) * below;
  const std::size_t bytes = static_cast<std::size_t>(count[axis]) * below;
  need(info.chunked && start[axis] % chunk[axis] == 0 &&
           (count[axis] % chunk[axis] == 0 || start[axis] + count[axis] == info.shape[axis]),
       "\"" + path + "\": the block is not of whole chunks");
  const std::size_t n = (bytes + whole - 1) / whole;
  std::vector<std::vector<unsigned char>> stored(n);
  std::atomic<std::size_t> next{0};
  std::atomic<bool> failed{false};
  const auto* from = static_cast<const unsigned char*>(data);
  const auto work = [&] {
    try {
      std::vector<unsigned char> padded;
      for (std::size_t k = next.fetch_add(1); k < n && !failed; k = next.fetch_add(1)) {
        const unsigned char* values = from + k * whole;
        const std::size_t have = std::min(whole, bytes - k * whole);
        if (have < whole) {
          // Past the edge of the array a chunk holds the fill value.
          const std::vector<unsigned char> fill = netcdf_fill_bytes(mem);
          padded.resize(whole);
          std::memcpy(padded.data(), values, have);
          for (std::size_t at = have; at < whole; at += item) {
            std::memcpy(padded.data() + at, fill.data(), item);
          }
          values = padded.data();
        }
        stored[k] = encode_checked(values, whole, item, creates_marked_->shuffle,
                                   creates_marked_->level);
      }
    } catch (const std::exception&) {
      failed = true;
    }
  };
  std::vector<std::thread> pool;
  try {
    for (std::size_t t = 1; t < std::min<std::size_t>(static_cast<std::size_t>(threads), n); ++t) {
      pool.emplace_back(work);
    }
  } catch (...) {
    // Fewer threads than asked: this one and those running finish.
  }
  work();
  for (std::thread& t : pool) t.join();
  need(!failed, "cannot compress \"" + path + "\": out of memory");
  std::vector<hsize_t> offset = start;
  for (const std::vector<unsigned char>& c : stored) {
    need(written(H5Dwrite_chunk(dset.get(), H5P_DEFAULT, 0, offset.data(), c.size(), c.data())),
         "cannot write \"" + path + "\"");
    offset[axis] += chunk[axis];
  }
}

bool File::write_unfilled(const std::string& path, DType mem, hsize_t row, hsize_t rows, hsize_t room, const void* data) {
  Id dset(open_dataset(path));
  auto known = unfilled_.find(path);
  if (known == unfilled_.end()) {
    const DsetInfo info = described(dset.get(), false);
    const std::size_t n = info.filters.size();
    Unfilled u;
    u.shuffle = n == 2 && info.filters[0].first == H5Z_FILTER_SHUFFLE;
    u.fits = info.chunked && (n == 1 || u.shuffle) && info.filters[n - 1].first == H5Z_FILTER_DEFLATE &&
             H5Tequal(memory_type(mem), file_type(mem)) > 0;
    u.entry = dtype_size(mem);
    for (std::size_t a = 1; a < info.shape.size(); ++a) {
      u.fits = u.fits && info.chunk[a] == info.shape[a];
      u.entry *= static_cast<std::size_t>(info.shape[a]);
    }
    u.shape = info.shape;
    u.rows = info.chunked ? info.chunk[0] : 0;
    known = unfilled_.emplace(path, std::move(u)).first;
  }
  Unfilled& u = known->second;
  if (!u.fits || row % u.rows != 0 || rows > room || room >= u.rows) return false;
  const std::size_t whole = static_cast<std::size_t>(u.rows) * u.entry;
  const std::vector<unsigned char> c = stored_quickly(static_cast<const unsigned char*>(data), static_cast<std::size_t>(rows) * u.entry,
                                                      static_cast<std::size_t>(room) * u.entry, whole, dtype_size(mem), u.shuffle);
  // One that is almost full is as large as its values, or larger, which readers refuse.
  if (c.size() >= whole) return false;
  u.shape[0] = row + rows;
  need(H5Dset_extent(dset.get(), u.shape.data()) >= 0, "cannot resize \"" + path + "\"");
  chunks_.resized(path, u.shape);
  std::vector<hsize_t> start(u.shape.size(), 0), count = u.shape;
  start[0] = row;
  count[0] = rows;
  need(written(H5Dwrite_chunk(dset.get(), H5P_DEFAULT, 0, start.data(), c.size(), c.data())),
       "cannot write \"" + path + "\"");
  chunks_.after_write(path, start, count);
  return true;
}

void File::write_strings(const std::string& path, hsize_t start,
                         const std::vector<std::string>& values) {
  if (values.empty()) return;
  Id dset;
  const DsetInfo info = opened(path, &dset, false);
  need(info.is_dataset && info.type.klass == H5T_STRING &&
           !info.type.variable_length && info.shape.size() == 1,
       "\"" + path + "\" is not a one-dimensional fixed-length string dataset");
  const std::size_t item = info.type.size;
  std::string buffer(item * values.size(), '\0');
  for (std::size_t i = 0; i < values.size(); ++i) {
    need(values[i].size() <= item,
         "\"" + path + "\" holds strings of " + std::to_string(item) +
             " bytes and \"" + values[i] + "\" is longer");
    std::memcpy(&buffer[i * item], values[i].data(), values[i].size());
  }
  const hsize_t count = values.size();
  if (!creates_marked_) {
    chunks_.before_write(dset.get(), path, info.shape, [&] { return info; }, {start}, {count});
  }
  Id type(H5Dget_type(dset.get()));
  Id space(H5Dget_space(dset.get()));
  need(H5Sselect_hyperslab(space.get(), H5S_SELECT_SET, &start, nullptr,
                           &count, nullptr) >= 0,
       "\"" + path + "\": the strings lie outside the dataset");
  Id memspace(H5Screate_simple(1, &count, nullptr));
  need(written(H5Dwrite(dset.get(), type.get(), memspace.get(), space.get(),
                        H5P_DEFAULT, buffer.data())),
       "cannot write \"" + path + "\"");
  if (!creates_marked_) chunks_.after_write(path, {start}, {count});
}

void File::set_extent(const std::string& path,
                      const std::vector<hsize_t>& shape) {
  Id dset(open_dataset(path));
  Id space(H5Dget_space(dset.get()));
  need(H5Sget_simple_extent_ndims(space.get()) == static_cast<int>(shape.size()),
       "\"" + path + "\" has another number of axes than what is added to it");
  need(H5Dset_extent(dset.get(), shape.data()) >= 0,
       "cannot resize \"" + path + "\"");
  chunks_.resized(path, shape);
}

void File::make_scale(const std::string& path, hsize_t length, bool unlimited) {
  make_group(parent_of(path));
  const hsize_t max = unlimited ? H5S_UNLIMITED : length;
  Id space(H5Screate_simple(1, &length, &max));
  Id dcpl(H5Pcreate(H5P_DATASET_CREATE));
  // Attribute creation order tracked and indexed gives the scale a
  // version 2 object header, so its REFERENCE_LIST lives in the heap and
  // a scale can carry more than 4085 attachments (spec section 9.4).
  if (creates_marked_) {
    keep_attributes_in_header(dcpl.get());
  } else {
    H5Pset_attr_creation_order(dcpl.get(),
                               H5P_CRT_ORDER_TRACKED | H5P_CRT_ORDER_INDEXED);
  }
  H5Pset_obj_track_times(dcpl.get(), 0);
  // One chunk, which holds nothing, or more where HDF5's limit of 4 GiB for
  // a chunk asks it.
  const hsize_t chunk = unlimited || length == 0 ? 1 : std::min<hsize_t>(length, (hsize_t(1) << 30) - 1);
  H5Pset_chunk(dcpl.get(), 1, &chunk);
  H5Pset_fill_time(dcpl.get(), H5D_FILL_TIME_ALLOC);
  Id dset(H5Dcreate2(id_.get(), path.c_str(), H5T_IEEE_F32BE, space.get(),
                     H5P_DEFAULT, dcpl.get(), H5P_DEFAULT), &failed_);
  need(dset.valid(), "cannot create the dimension scale \"" + path + "\"");
  forget(path);
  const std::string name = scale_name_attribute(length);
  need(H5DSset_scale(dset.get(), name.c_str()) >= 0,
       "cannot mark \"" + path + "\" as a dimension scale");
}

void File::set_scale_length(const std::string& path, hsize_t length) {
  set_extent(path, {length});
  Id dset(open_dataset(path));
  const std::string name = scale_name_attribute(length);
  if (H5Aexists(dset.get(), "NAME") > 0) {
    // In place where it is as long: an object gives out 65,535 numbers for attributes, one for each made.
    Id old(H5Aopen(dset.get(), "NAME", H5P_DEFAULT));
    Id kept(H5Aget_type(old.get()));
    if (kept.valid() && H5Tget_class(kept.get()) == H5T_STRING && H5Tis_variable_str(kept.get()) == 0 &&
        H5Tget_size(kept.get()) == name.size() + 1) {
      need(H5Awrite(old.get(), kept.get(), name.c_str()) >= 0, "cannot write the NAME of \"" + path + "\"");
      return;
    }
    old = Id();
    need(H5Adelete(dset.get(), "NAME") >= 0,
         "cannot replace the NAME of \"" + path + "\"");
  }
  // NAME as H5DSset_scale writes it: NUL-terminated, one byte longer.
  Id type(H5Tcopy(H5T_C_S1));
  H5Tset_size(type.get(), name.size() + 1);
  Id space(H5Screate(H5S_SCALAR));
  Id attr(H5Acreate2(dset.get(), "NAME", type.get(), space.get(), H5P_DEFAULT,
                     H5P_DEFAULT));
  need(attr.valid(), "cannot write the NAME of \"" + path + "\"");
  need(H5Awrite(attr.get(), type.get(), name.c_str()) >= 0,
       "cannot write the NAME of \"" + path + "\"");
}

void File::mark_coordinate_scale(const std::string& path,
                                 const std::string& name) {
  Id dset(open_dataset(path));
  need(H5DSset_scale(dset.get(), name.c_str()) >= 0,
       "cannot mark \"" + path + "\" as a dimension scale");
}

void File::need_scale(const std::string& path) const {
  if (!is_dimension_scale(open_dataset(path).get())) {
    throw Error("E19", "\"" + path + "\" is not a dimension scale, or its CLASS or REFERENCE_LIST is "
                       "damaged", concept_path(path));
  }
}

namespace {

// Before HDF5 changes the scales `dset` is attached to.
void need_dimension_list(hid_t dset, const std::string& path) {
  Id space(H5Dget_space(dset));
  // H5DSdetach_scale frees pointers it never read when the list cannot be read.
  if (!class_ok(dset) || !dimension_list_ok(dset, H5Sget_simple_extent_ndims(space.get())) ||
      H5DSget_num_scales(dset, 0) < 0) {
    throw Error("E19", "\"" + path + "\": its CLASS or DIMENSION_LIST is not what a dataset with "
                       "dimension scales has", concept_path(path));
  }
}

}  // namespace

void File::attach_scale(const std::string& dataset, const std::string& scale,
                        unsigned axis) {
  need_scale(scale);
  Id d(open_dataset(dataset));
  Id s(open_dataset(scale));
  need_dimension_list(d.get(), dataset);
  // A failed attachment has already deleted the REFERENCE_LIST it was
  // extending; the file must be discarded, and the message says so.
  need(H5DSattach_scale(d.get(), s.get(), axis) >= 0,
       "cannot attach \"" + scale + "\" to \"" + dataset +
           "\"; the scale's REFERENCE_LIST was lost and the file must be "
           "discarded");
}

void File::attach_scales(const std::string& dataset, const std::vector<std::string>& scales) {
  if (!creates_marked_) {
    for (std::size_t axis = 0; axis < scales.size(); ++axis) {
      attach_scale(dataset, scales[axis], static_cast<unsigned>(axis));
    }
    return;
  }
  if (scales.empty()) return;
  // As H5DSattach_scale writes it: for each axis a list of one reference.
  std::vector<hobj_ref_t> refs(scales.size());
  std::vector<hvl_t> lists(scales.size());
  for (std::size_t axis = 0; axis < scales.size(); ++axis) {
    need_scale(scales[axis]);
    need(H5Rcreate(&refs[axis], id_.get(), scales[axis].c_str(), H5R_OBJECT, -1) >= 0,
         "cannot refer to the dimension \"" + scales[axis] + "\"");
    lists[axis].len = 1;
    lists[axis].p = &refs[axis];
  }
  Id d(open_dataset(dataset));
  Id type(H5Tvlen_create(H5T_STD_REF_OBJ));
  const hsize_t n = scales.size();
  Id space(H5Screate_simple(1, &n, nullptr));
  Id attr(H5Acreate2(d.get(), "DIMENSION_LIST", type.get(), space.get(), H5P_DEFAULT, H5P_DEFAULT));
  need(attr.valid() && H5Awrite(attr.get(), type.get(), lists.data()) >= 0,
       "cannot attach the dimensions of \"" + dataset + "\"");
}

void File::detach_scale(const std::string& dataset, const std::string& scale,
                        unsigned axis) {
  need_scale(scale);
  Id d(open_dataset(dataset));
  Id s(open_dataset(scale));
  need_dimension_list(d.get(), dataset);
  need(H5DSdetach_scale(d.get(), s.get(), axis) >= 0,
       "cannot detach \"" + scale + "\" from \"" + dataset + "\"");
}

void File::build_object_index() const {
  object_index_built_ = true;
  object_paths_.clear();
  std::vector<std::pair<std::string, int>> todo;
  std::set<std::string> walked;   // groups reachable by more than one link
  todo.emplace_back("/", 0);
  while (!todo.empty()) {
    const std::pair<std::string, int> here = todo.back();
    todo.pop_back();
    if (here.second > kMaxGroupDepth) continue;
    if (object_paths_.size() >= kMaxIndexedObjects) return;
    // Called from inside HDF5, which an exception must not cross: what is
    // damaged is refused where it is read.
    std::vector<Error> damaged;
    for (const Member& m : members(here.first, &damaged)) {
      if (m.kind != LinkKind::Hard) continue;
      const std::string child =
          (here.first == "/" ? std::string("/") : here.first + "/") + m.name;
      if (m.is_group) {
        // A group linked twice is walked once: once per path is exponential.
        if (m.links == 1 || walked.insert(object_key(child)).second) {
          todo.emplace_back(child, here.second + 1);
        }
        continue;
      }
      if (!m.is_dataset) continue;
      H5O_info2_t info;
      if (H5Oget_info_by_name3(id_.get(), child.c_str(), &info, H5O_INFO_BASIC,
                               H5P_DEFAULT) < 0) {
        continue;
      }
      const std::string key = token_key(id_.get(), info.token);
      if (!key.empty()) object_paths_[key] = child;
      if (object_paths_.size() >= kMaxIndexedObjects) return;
    }
  }
}

std::string File::object_key(const std::string& path) const {
  H5O_info2_t info;
  if (link_kind(path) != LinkKind::Hard ||
      H5Oget_info_by_name3(id_.get(), path.c_str(), &info, H5O_INFO_BASIC, H5P_DEFAULT) < 0) {
    return std::string();
  }
  return token_key(id_.get(), info.token);
}

std::string File::dataset_path(hid_t object) const {
  if (!object_index_built_) build_object_index();
  H5O_info2_t info;
  if (H5Oget_info3(object, &info, H5O_INFO_BASIC) < 0) return std::string();
  const std::string key = token_key(id_.get(), info.token);
  if (key.empty()) return std::string();
  auto it = object_paths_.find(key);
  if (it == object_paths_.end()) {
    // A dataset created after the index was built: rebuild once.
    build_object_index();
    it = object_paths_.find(key);
    if (it == object_paths_.end()) return std::string();
  }
  return it->second;
}

std::string File::dataset_link_name(hid_t object) const {
  const std::string path = dataset_path(object);
  const std::size_t at = path.find_last_of('/');
  return at == std::string::npos ? path : path.substr(at + 1);
}

void File::forget(const std::string& path) {
  chunks_.forget(path);
  const std::string below = path == "/" ? path : path + "/";
  for (auto it = inside_.begin(); it != inside_.end();) {
    if (*it == path || it->compare(0, below.size(), below) == 0) {
      it = inside_.erase(it);
    } else {
      ++it;
    }
  }
}

void File::remove_link(const std::string& path) {
  need_not_failed();
  need(H5Ldelete(id_.get(), path.c_str(), H5P_DEFAULT) >= 0,
       "cannot remove \"" + path + "\"");
  object_index_built_ = false;
  forget(path);
}

void File::move_link(const std::string& from, const std::string& to) {
  need_not_failed();
  need(H5Lmove(id_.get(), from.c_str(), id_.get(), to.c_str(), H5P_DEFAULT, H5P_DEFAULT) >= 0,
       "cannot move \"" + from + "\" to \"" + to + "\"");
  object_index_built_ = false;
  forget(from);
  forget(to);
}

}  // namespace internal
}  // namespace gamut_core
