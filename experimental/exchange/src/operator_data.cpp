// The numbers of an operation or of a stored model: their storage checked,
// then read by the codec of gamut/1 section 12 (operator_data.hpp).
#include "operator_data.hpp"

#include <hdf5.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "bare_dimension.hpp"
#include "codec.hpp"
#include "names.hpp"
#include "study.hpp"
#include "types.hpp"

namespace gamut_core {
namespace exchange {

namespace {

using internal::Dict;
using internal::DsetInfo;
using internal::File;
using internal::Id;
using internal::Member;
using internal::RawAttr;

// Section 12: one NUL byte then "null", size 5.
const char kNull[5] = {'\0', 'n', 'u', 'l', 'l'};
const char kBarePhrase[] = "This is a netCDF dimension but not a netCDF variable.";
// A stored model's own attributes, beside its numbers.
const std::set<std::string> kModelAttributes = {"type", "inputs", "repr"};

// A refusal names the object it refuses without the leading slash.
void need(bool ok, const char* rule, const std::string& message, const std::string& at) {
  if (!ok) throw Error(rule, message, at.empty() || at[0] != '/' ? at : at.substr(1));
}

std::string quoted(const std::string& s) { return "\"" + s + "\""; }
std::string count(std::uint64_t n) { return std::to_string(n); }

bool exactly(hid_t type, hid_t want) { return H5Tequal(type, want) > 0; }

// A draft operation's data may hold raw bytes; a stored gamut/1 model's may not.
internal::Codec codec_of(bool original) {
  return original ? internal::Codec::Original : internal::Codec::Draft;
}

// An array stored in the one encoding of a dtype `codec` allows.
bool stored_dtype(hid_t type, internal::Codec codec) {
  const std::pair<hid_t, DType> encodings[] = {
      {H5T_STD_U8LE, DType::UInt8}, {H5T_STD_I8LE, DType::Int8}, {H5T_STD_I32LE, DType::Int32},
      {H5T_STD_I64LE, DType::Int64}, {H5T_IEEE_F64LE, DType::Float64}};
  for (const auto& e : encodings) {
    if (exactly(type, e.first)) return internal::array_dtype(e.second, codec);
  }
  return false;
}

// A partial list would silently remove a dictionary entry on the next write.
std::vector<RawAttr> all_attributes(const File& f, const std::string& path) {
  H5O_info2_t info;
  auto attrs = f.attributes(path);
  need(H5Oget_info_by_name3(f.get(), path.c_str(), &info, H5O_INFO_NUM_ATTRS, H5P_DEFAULT) >= 0 &&
           info.num_attrs == attrs.size(),
       "X2", "cannot read all attributes of " + path, path);
  return attrs;
}

// A scalar in the one encoding the codec reads back and writes again
// unchanged: the null, text sized to its UTF-8 bytes (one NUL when empty),
// int64, float64, or int8 holding 0 or 1.
void check_attribute(const File& f, const std::string& path, const RawAttr& a) {
  const std::string what = path + ": the attribute " + quoted(a.name);
  need(a.type.scalar_dataspace && a.type.points == 1 && !a.too_large, "X4",
       what + " is not a scalar", path);
  if (a.type.klass == H5T_STRING) {
    const std::string& raw = a.raw_bytes;
    const bool null = raw.size() == sizeof kNull && std::equal(raw.begin(), raw.end(), kNull);
    const bool text = raw == std::string(1, '\0') || raw.find('\0') == std::string::npos;
    need(!a.type.variable_length && a.type.cset == H5T_CSET_UTF8 &&
             a.type.strpad == H5T_STR_NULLPAD && !raw.empty() && raw.size() == a.type.size &&
             (null || text),
         "X4",
         what + " is neither fixed-length UTF-8 text sized to its bytes nor the null of "
                "section 12",
         path);
    return;
  }
  Id attr(H5Aopen_by_name(f.get(), path.c_str(), a.name.c_str(), H5P_DEFAULT, H5P_DEFAULT));
  Id type(attr.valid() ? H5Aget_type(attr.get()) : H5I_INVALID_HID);
  need(type.valid(), "X4", "cannot read the type of " + what, path);
  if (exactly(type.get(), H5T_STD_I64LE) || exactly(type.get(), H5T_IEEE_F64LE)) return;
  signed char b = -1;
  need(exactly(type.get(), H5T_STD_I8LE) && H5Aread(attr.get(), H5T_NATIVE_SCHAR, &b) >= 0,
       "X4", what + " must be int64, float64 or an int8 boolean", path);
  need(b == 0 || b == 1, "E18", what + " must hold 0 or 1", path);
}

// The scale of one axis: a dimension without a variable as both writers
// make it, of the axis's length, labeled so and attached to that axis only.
void check_scale(const File& f, const std::string& scale, hsize_t length) {
  const DsetInfo info = f.dataset_info(scale);
  const std::string conflict = dimension_conflict(f, scale, info, length == 0);
  need(conflict.empty(), "X6", quoted(scale) + ": " + conflict, scale);
  need(length != 0 || info.maxshape[0] == H5S_UNLIMITED, "X6",
       quoted(scale) + " must be unlimited for a zero extent", scale);
  need(info.shape[0] == length, "X6",
       quoted(scale) + " has length " + count(info.shape[0]) + " and its axis " + count(length),
       scale);
  bool labeled = false;
  for (const RawAttr& a : all_attributes(f, scale)) {
    if (a.name == "NAME") {
      labeled = a.type.klass == H5T_STRING && a.value.as_text().rfind(kBarePhrase, 0) == 0;
    } else if (a.name == "REFERENCE_LIST") {
      need(a.type.points == 1, "X6", quoted(scale) + " is attached to more than one axis", scale);
    } else {
      need(a.name == "CLASS", "X2",
           quoted(scale) + " carries the attribute " + quoted(a.name) +
               ", which a dimension without a variable does not",
           scale);
    }
  }
  need(labeled, "X6", quoted(scale) + " is not labeled as a dimension without a variable", scale);
}

// An array as the codec writes it, holding nothing the codec does not read.
// The scales of its axes are taken out of `scales`, the group's gamut_
// members, and its stored bytes added to `bytes`.
void check_array(const File& f, const std::string& path, const std::string& name,
                 std::map<std::string, Member>& scales, std::size_t& bytes, bool original) {
  const std::string child = path + "/" + name;
  const DsetInfo info = f.dataset_info(child);   // E22 for values kept elsewhere
  for (const RawAttr& a : all_attributes(f, child)) {
    need(a.name == "DIMENSION_LIST", "X2",
         quoted(child) + " carries the attribute " + quoted(a.name) +
             ", which model data does not hold",
         child);
  }
  const bool text = info.type.klass == H5T_STRING;
  need(!info.shape.empty() && (!text || info.shape.size() == 1), "E18",
       quoted(child) + " is not a shape section 12 stores: a number is an attribute and a list "
                       "of strings is one-dimensional",
       child);
  Id dset(H5Dopen2(f.get(), child.c_str(), H5P_DEFAULT));
  Id type(dset.valid() ? H5Dget_type(dset.get()) : H5I_INVALID_HID);
  need(type.valid(), "X4", "cannot read the type of " + quoted(child), child);
  if (text) {
    need(!info.type.variable_length && info.type.cset == H5T_CSET_UTF8 &&
             info.type.strpad == H5T_STR_NULLPAD && info.type.size > 0,
         "X4", quoted(child) + " is not a list of fixed-length, NUL-padded UTF-8 strings", child);
  } else {
    need(stored_dtype(type.get(), codec_of(original)), "X4",
         quoted(child) + " is not int8, int32, int64 or float64, the arrays section 12 stores" +
             (original ? "" : ", or uint8 bytes"),
         child);
  }

  ExtentProduct size;
  for (const hsize_t e : info.shape) size.multiply(e);
  need(size.fits(), "X11",
       quoted(child) + ": its nonzero extents multiply to more than " + count(kMaxValues) +
           ", the most values this draft reads",
       child);
  const std::uint64_t n = size.values();
  need(n <= (kMaxTotalBytes - bytes) / info.type.size, "X11",
       "the model data's arrays hold more than " + count(kMaxTotalBytes) +
           " bytes as stored; this draft reads at most that",
       child);
  bytes += static_cast<std::size_t>(n * info.type.size);

  // The original codec can store chunks. A draft array uses them
  // only when a zero extent requires an unlimited dimension.
  if (!original) {
    Id layout(H5Dget_create_plist(dset.get()));
    const auto expected = n ? H5D_CONTIGUOUS : H5D_CHUNKED;
    need(layout.valid() && H5Pget_layout(layout.get()) == expected &&
             H5Pget_nfilters(layout.get()) == 0,
         "X5", quoted(child) + " must be unfiltered and " +
                   (n ? "contiguous" : "chunked for a zero extent"), child);
  }
  need(!info.has_fill_value_set, "X5",
       quoted(child) + " has a fill value of its own, which model data does not carry", child);
  H5D_space_status_t status = H5D_SPACE_STATUS_ERROR;
  need(n == 0 || (H5Dget_space_status(dset.get(), &status) >= 0 &&
                  status == H5D_SPACE_STATUS_ALLOCATED),
       "X5", quoted(child) + " has values that were never stored", child);
  need(!info.is_scale, "X6",
       quoted(child) + " is a dimension scale; model data holds no variable of its own", child);
  for (std::size_t axis = 0; axis < info.shape.size(); ++axis) {
    const std::string where = quoted(child) + ": axis " + count(axis);
    const hsize_t limit = info.shape[axis] == 0 ? H5S_UNLIMITED : info.shape[axis];
    need(info.maxshape[axis] == limit, "X5",
         where + " must be unlimited at length zero and fixed otherwise", child);
    const std::string own = internal::scale_name(name, axis);
    const auto found = scales.find(own);
    need(found != scales.end() && found->second.is_dataset, "X6",
         where + " has no dimension scale " + quoted(own) + " beside it", child);
    scales.erase(found);
    // By identity: two scales of equal length are not interchangeable.
    const std::string scale = path + "/" + own;
    const std::string key = f.object_key(scale);
    need(info.scale_keys.size() == info.shape.size() && info.scale_keys[axis].size() == 1 &&
             !key.empty() && info.scale_keys[axis][0] == key,
         "X6", where + " must be attached to " + quoted(own) + " alone", child);
    check_scale(f, scale, info.shape[axis]);
  }
}

// Everything on and below the group `path`, as deep as the codec reads.
void check_group(const File& f, const std::string& path, bool top, bool original, int depth,
                 std::size_t& bytes) {
  if (depth >= internal::kMaxDictDepth) {
    throw Error("E26", quoted(path) + " is nested deeper than this reader walks",
                path.substr(1));
  }
  std::set<std::string> names;
  for (const RawAttr& a : all_attributes(f, path)) {
    if (top && kModelAttributes.count(a.name)) {
      need(original, "X2",
           path + " carries " + quoted(a.name) +
               ", an attribute of a stored model; an operation keeps it beside its data",
           path);
      continue;
    }
    need(!internal::kMachinery.count(a.name) && !internal::reserved_name(a.name), "X2",
         path + " carries the attribute " + quoted(a.name) + ", which is not model data", path);
    check_attribute(f, path, a);
    names.insert(a.name);
  }
  std::map<std::string, Member> scales;
  std::set<std::string> arrays;
  H5G_info_t info;
  const auto members = f.members(path);
  need(H5Gget_info_by_name(f.get(), path.c_str(), &info, H5P_DEFAULT) >= 0 &&
           members.size() == info.nlinks,
       "X2", "cannot read all members of " + path, path);
  for (const Member& m : members) {
    const std::string child = path + "/" + m.name;
    if (m.kind != internal::LinkKind::Hard) {
      throw Error("E22",
                  quoted(child) + " is " + internal::link_kind_name(m.kind) +
                      "; a reader never follows one",
                  child.substr(1));
    }
    need(m.links == 1, "X2",
         quoted(child) + " is reached by " + count(m.links) + " hard links; model data is a tree",
         child);
    need(m.is_group || m.is_dataset, "X2", quoted(child) + " is neither a group nor a dataset",
         child);
    if (internal::reserved_name(m.name)) {
      scales.emplace(m.name, m);
      continue;
    }
    need(names.insert(m.name).second, "X2",
         path + " holds " + quoted(m.name) + " both as an attribute and as a member", child);
    if (m.is_group) {
      check_group(f, child, false, original, depth + 1, bytes);
    } else {
      arrays.insert(m.name);
    }
  }
  for (const std::string& name : arrays) check_array(f, path, name, scales, bytes, original);
  if (!scales.empty()) {
    const std::string extra = path + "/" + scales.begin()->first;
    throw Error("X6", quoted(extra) + " is not the dimension scale of an axis of an array beside it",
                extra.substr(1));
  }
}

}  // namespace

Dict read_operation_data(const File& f, const std::string& path, std::size_t& bytes,
                         bool original) {
  need(bytes <= kMaxTotalBytes, "X11",
       "the model data's arrays hold more than " + count(kMaxTotalBytes) +
           " bytes as stored; this draft reads at most that",
       path);
  std::size_t total = bytes;
  check_group(f, path, true, original, 0, total);
  Dict d = internal::read_dict_group(f, path, true, 0, codec_of(original));
  // validate_contract checks keys, text and boolean values for both readers and writers.
  bytes = total;
  return d;
}

}  // namespace exchange
}  // namespace gamut_core
