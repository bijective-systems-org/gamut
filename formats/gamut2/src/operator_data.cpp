// The numbers of an operation or of a stored model: their storage checked,
// then read by the codec of gamut/1 section 12 (operator_data.hpp).
#include "operator_data.hpp"

#include <hdf5.h>

#include <algorithm>
#include <cstdint>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "bare_dimension.hpp"
#include "codec.hpp"
#include "names.hpp"
#include "storage.hpp"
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
// What an entry takes in memory beside its value, roughly.
const std::uint64_t kEntryBytes = 256;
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

// A gamut/2 operation's data may hold raw bytes; a stored gamut/1 model's may not.
internal::Codec codec_of(bool original) {
  return original ? internal::Codec::Original : internal::Codec::Exchange;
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

// Count stored scalar bytes before loading values. Stop at the first
// refusal and propagate it only after the HDF5 iterator has returned.
void count_scalars(const File& f, const std::string& path, bool top, DataBudget& budget) {
  struct State {
    const std::string& path;
    bool top;
    DataBudget& budget;
    std::exception_ptr error;
  } state{path, top, budget, {}};
  const auto visit = [](hid_t, const char* name, const H5A_info_t* info, void* context) -> herr_t {
    auto& s = *static_cast<State*>(context);
    try {
      if (!s.top || !kModelAttributes.count(name)) s.budget.add(name, info->data_size, s.path);
      return 0;
    } catch (...) {
      s.error = std::current_exception();
      return 1;
    }
  };
  hsize_t at = 0;
  const herr_t rc = H5Aiterate_by_name(f.get(), path.c_str(), H5_INDEX_NAME, H5_ITER_INC, &at,
                                       visit, &state, H5P_DEFAULT);
  if (state.error) std::rethrow_exception(state.error);
  need(rc == 0, "X2", "cannot read all attributes of " + path, path);
}

// A partial list would silently remove a dictionary entry on the next write.
std::vector<RawAttr> all_attributes(const File& f, const std::string& path, bool marked) {
  H5O_info2_t info;
  auto attrs = f.attributes(path);
  need(H5Oget_info_by_name3(f.get(), path.c_str(), &info, H5O_INFO_NUM_ATTRS, H5P_DEFAULT) >= 0 &&
           info.num_attrs == attrs.size(),
       "X2", "cannot read all attributes of " + path, path);
  if (marked) {
    const std::string problem = marked_header_problem(f, path, attrs);
    need(problem.empty(), "X5", quoted(path) + " " + problem, path);
  }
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
void check_scale(const File& f, const std::string& scale, hsize_t length, bool marked,
                 bool foreign) {
  const DsetInfo info = f.dataset_info(scale);
  const std::string conflict = dimension_conflict(f, scale, info, length == 0 || foreign);
  need(conflict.empty(), "X6", quoted(scale) + ": " + conflict, scale);
  need(length != 0 || info.maxshape[0] == H5S_UNLIMITED, "X6",
       quoted(scale) + " must be unlimited for a zero extent", scale);
  need(info.shape[0] == length, "X6",
       quoted(scale) + " has length " + count(info.shape[0]) + " and its axis " + count(length),
       scale);
  bool labeled = false;
  for (const RawAttr& a : all_attributes(f, scale, marked)) {
    if (a.name == "NAME") {
      labeled = scale_text(a) && a.value.as_text().rfind(kBarePhrase, 0) == 0;
    } else if (a.name == "CLASS") {
      need(scale_text(a) && a.value.as_text() == "DIMENSION_SCALE", "X6",
           quoted(scale) + " needs the HDF5 dimension scale class", scale);
    } else if (a.name == "REFERENCE_LIST" && !marked) {
      need(a.type.points == 1, "X6", quoted(scale) + " is attached to more than one axis", scale);
    } else if (!foreign || a.name != "_Netcdf4Dimid") {   // netCDF's own
      throw Error("X2", quoted(scale) + " carries the attribute " + quoted(a.name) +
                            ", which a dimension without a variable does not",
                  scale);
    }
  }
  need(labeled, "X6", quoted(scale) + " is not labeled as a dimension without a variable", scale);
}

// An array as the codec writes it, holding nothing the codec does not read.
// Whether any of the `n` values of an array is its fill value, which HDF5
// gives where nothing was written: an empty text, or a NaN when that is what
// the fill value is.
bool holds_fill(hid_t dset, hid_t dcpl, hid_t type, const DsetInfo& info, std::uint64_t n) {
  const std::size_t width = info.type.size;
  std::vector<unsigned char> fill(width, 0);
  need(H5Pget_fill_value(dcpl, type, fill.data()) >= 0, "X5", "cannot read a fill value", "");
  double number = 0.0;
  const bool nan = info.type.klass == H5T_FLOAT &&
                   H5Pget_fill_value(dcpl, H5T_NATIVE_DOUBLE, &number) >= 0 && std::isnan(number);
  std::vector<unsigned char> values(static_cast<std::size_t>(n) * width);
  need(H5Dread(dset, type, H5S_ALL, H5S_ALL, H5P_DEFAULT, values.data()) >= 0, "X5",
       "cannot read model data", "");
  if (nan) {
    need(H5Tconvert(type, H5T_NATIVE_DOUBLE, static_cast<std::size_t>(n), values.data(), nullptr,
                    H5P_DEFAULT) >= 0, "X5", "cannot convert model data", "");
    for (std::size_t k = 0; k < n; ++k) {
      double v = 0.0;
      std::memcpy(&v, values.data() + k * sizeof v, sizeof v);
      if (std::isnan(v)) return true;
    }
    return false;
  }
  for (std::size_t k = 0; k < n; ++k) {
    if (std::memcmp(values.data() + k * width, fill.data(), width) == 0) return true;
  }
  return false;
}

// The scales of its axes are taken out of `scales`, the group's gamut_
// members, and its values as stored added to `budget`.
void check_array(const File& f, const std::string& path, const std::string& name,
                 std::map<std::string, Member>& scales, DataBudget& budget, bool original) {
  const std::string child = path + "/" + name;
  const DsetInfo info = f.dataset_info(child);   // E22 for values kept elsewhere
  for (const RawAttr& a : all_attributes(f, child, budget.stored_as_marked())) {
    if (budget.foreign() != nullptr) {
      if (a.name == "_Netcdf4Coordinates") continue;   // netCDF's own
      // A value that is the fill value is looked for below.
      if (a.name == "_FillValue" && names_no_value(a, info.type)) continue;
    }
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
    need(!budget.stored_as_marked() || info.type.size <= kMaxChunk, "X11",
         quoted(child) + " stores items of more than " + std::to_string(kMaxChunk) + " bytes", child);
  } else {
    need(stored_dtype(type.get(), codec_of(original)), "X4",
         quoted(child) + " must hold " + (original ? "" : "uint8, ") +
             "int8, int32, int64 or float64 values",
         child);
  }

  ExtentProduct size;
  for (const hsize_t e : info.shape) size.multiply(e);
  need(size.fits(budget.version()), "X11",
       quoted(child) + ": its nonzero extents multiply to more than " +
           (budget.marked() ? "2^63 - 1"
                            : count(kMaxValues) + ", the most values of an unmarked file"),
       child);
  const std::uint64_t n = size.values();
  budget.add_values(n, info.type.size, child);

  // The original codec can store chunks. A gamut/2 array uses them
  // only when a zero extent requires an unlimited dimension.
  if (budget.foreign() != nullptr) {
    // A path from the root, as members of the root are named.
    const std::string given = child.substr(1);
    Id dcpl(H5Dget_create_plist(dset.get()));
    // Model data may hold any number, so a value that is the fill value is not
    // known to be missing, nor known to be there.
    if (n > 0 && budget.foreign()->complete.count(given) == 0 &&
        !(dcpl.valid() && (text || shows_unwritten(dcpl.get(), type.get())) &&
          !holds_fill(dset.get(), dcpl.get(), type.get(), info, n))) {
      budget.foreign()->unsure.push_back(given);
    }
    need(n == 0 || !f.has_unwritten_part(child), "X5",
         quoted(child) + " has a part that is not stored; the file is incomplete", child);
  } else if (!original && budget.marked() && n > 0) {
    Id dcpl(H5Dget_create_plist(dset.get()));
    need(dcpl.valid(), "X5", "cannot read how " + quoted(child) + " is stored", child);
    const std::string problem = marked_storage_problem(dcpl.get(), type.get(), info, text);
    need(problem.empty(), "X5", quoted(child) + " " + problem, child);
  } else if (!original) {
    Id layout(H5Dget_create_plist(dset.get()));
    const auto expected = n ? H5D_CONTIGUOUS : H5D_CHUNKED;
    need(layout.valid() && H5Pget_layout(layout.get()) == expected &&
             H5Pget_nfilters(layout.get()) == 0,
         "X5", quoted(child) + " must be unfiltered and " +
                   (n ? "contiguous" : "chunked for a zero extent"), child);
  }
  need((!original && budget.marked() && n > 0) || budget.foreign() != nullptr ||
           !info.has_fill_value_set, "X5",
       quoted(child) + " has a fill value of its own, which model data does not carry", child);
  H5D_space_status_t status = H5D_SPACE_STATUS_ERROR;
  need(n == 0 || budget.marked() || (H5Dget_space_status(dset.get(), &status) >= 0 &&
                  status == H5D_SPACE_STATUS_ALLOCATED),
       "X5", quoted(child) + " has values that were never stored", child);
  need(!info.is_scale, "X6",
       quoted(child) + " is a dimension scale; model data holds no variable of its own", child);
  for (std::size_t axis = 0; axis < info.shape.size(); ++axis) {
    const std::string where = quoted(child) + ": axis " + count(axis);
    const hsize_t limit = info.shape[axis] == 0 ? H5S_UNLIMITED : info.shape[axis];
    need(info.maxshape[axis] == limit || budget.foreign() != nullptr, "X5",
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
    check_scale(f, scale, info.shape[axis], budget.stored_as_marked(), budget.foreign() != nullptr);
  }
}

// Everything on and below the group `path`, as deep as the codec reads.
void check_group(const File& f, const std::string& path, bool top, bool original, int depth,
                 DataBudget& budget) {
  if (depth >= internal::kMaxDictDepth) {
    throw Error(budget.marked() ? "V2" : "E26",
                quoted(path) + " is at level " + std::to_string(depth + 1) + " of the model data, and this version of "
                    "Gamut reads " + count(internal::kMaxDictDepth) + " levels",
                path.substr(1));
  }
  count_scalars(f, path, top, budget);
  std::set<std::string> names;
  for (const RawAttr& a : all_attributes(f, path, budget.stored_as_marked())) {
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
  need(H5Gget_info_by_name(f.get(), path.c_str(), &info, H5P_DEFAULT) >= 0, "X2",
       "cannot count the members of " + path, path);
  // At most one link for the entry and eight for its dimension scales.
  need(budget.marked() || info.nlinks <= 9 * kMaxDataEntries, "X11", "too many links in " + path,
       path);
  const auto members = f.members(path);
  need(members.size() == info.nlinks, "X2", "cannot read all members of " + path, path);
  for (const Member& m : members) {
    const std::string child = path + "/" + m.name;
    if (m.kind != internal::LinkKind::Hard) {
      throw Error(original ? "E22" : "X2",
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
    budget.add(m.name, 0, child);
    if (m.is_group) {
      check_group(f, child, false, original, depth + 1, budget);
    } else {
      arrays.insert(m.name);
    }
  }
  for (const std::string& name : arrays) check_array(f, path, name, scales, budget, original);
  if (!scales.empty()) {
    const std::string extra = path + "/" + scales.begin()->first;
    throw Error("X6", quoted(extra) + " is not the dimension scale of an axis of an array beside it",
                extra.substr(1));
  }
}

}  // namespace

DataBudget::DataBudget(Version version, std::uint64_t memory, Foreign* foreign)
    : marked_(version != Version::V3_0),
      foreign_(foreign),
      most_entries_(marked_ ? memory / kEntryBytes : kMaxDataEntries),
      most_bytes_(marked_ ? memory : kMaxTotalBytes) {}

void DataBudget::refuse(const char* what, const std::string& path) const {
  const std::string holds = std::string("the operations' data hold more ") + what;
  if (marked_) {
    need(false, "V2", holds + " than the memory budget of " + bytes_text(most_bytes_) + " allows",
         path);
  }
  need(false, "X11",
       holds + " than an unmarked gamut/2 file: " + count(most_entries_) + " entries and " +
           count(most_bytes_) + " bytes as stored",
       path);
  std::abort();
}

void DataBudget::add(const std::string& key, std::uint64_t payload, const std::string& path) {
  if (entries_ >= most_entries_) refuse("entries", path);
  if (key.size() > most_bytes_ - bytes_ || payload > most_bytes_ - bytes_ - key.size()) {
    refuse("bytes", path);
  }
  ++entries_;
  bytes_ += key.size() + payload;
}

void DataBudget::add(const std::string& key, const internal::Value& v, const std::string& path) {
  using Kind = internal::Value::Kind;
  switch (v.kind()) {
    case Kind::Null: add(key, sizeof kNull, path); return;
    case Kind::Bool: add(key, 1, path); return;
    case Kind::Int:
    case Kind::Float: add(key, 8, path); return;
    case Kind::Str: add(key, std::max<std::uint64_t>(1, v.as_text().size()), path); return;
    case Kind::Numbers:
      add(key, 0, path);
      add_values(v.bytes().size(), 1, path);
      return;
    case Kind::Strings: {
      std::uint64_t width = 1;
      for (const std::string& s : v.items()) width = std::max<std::uint64_t>(width, s.size());
      add(key, 0, path);
      add_values(v.items().size(), width, path);
      return;
    }
    case Kind::Dict: add(key, 0, path); return;
  }
}

void DataBudget::add_values(std::uint64_t n, std::uint64_t width, const std::string& path) {
  if (width != 0 && n > (most_bytes_ - bytes_) / width) refuse("bytes", path);
  bytes_ += n * width;
}

Dict read_operation_data(const File& f, const std::string& path, DataBudget& budget,
                         bool original) {
  DataBudget counted = budget;
  check_group(f, path, true, original, 0, counted);
  Dict d = internal::read_dict_group(f, path, true, 0, codec_of(original));
  // validate_contract checks keys, text and boolean values for both readers and writers.
  budget = counted;
  return d;
}

}  // namespace exchange
}  // namespace gamut_core
