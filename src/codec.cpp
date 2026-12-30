#include "codec.hpp"

#include <algorithm>
#include <cstdio>
#include <set>

#include "names.hpp"

namespace gamut_core {
namespace internal {

std::string scale_name(const std::string& dataset, std::size_t axis) {
  char buffer[32];
  std::snprintf(buffer, sizeof buffer, "_d%zu", axis);
  return "gamut_" + dataset + buffer;
}

namespace {

// Spec section 12: one NUL byte then "null", size 5.
const char kNull[5] = {'\0', 'n', 'u', 'l', 'l'};

const std::set<std::string> kTopLevel = {"type", "inputs", "repr"};

// One budget for all of a model's arrays: each is capped as one read, and
// together they are capped the same, so many arrays cannot add up (E26).
Dict read_dict(const File& f, const std::string& path, bool top_level, int depth,
               std::size_t* left, Codec codec);

// An array whose dtype the codec in use does not store.
void check_array_dtype(const Value& v, const std::string& key, Codec codec) {
  if (v.kind() == Value::Kind::Numbers && !array_dtype(v.dtype(), codec)) {
    throw Error("E18", "the model-data array \"" + key + "\" is " + dtype_name(v.dtype()) +
                           "; section 12 stores int8 (booleans), int32, int64 and float64 arrays");
  }
  if (v.kind() == Value::Kind::Numbers && v.dtype() == DType::Int8) {
    for (const unsigned char b : v.bytes()) {
      if (b > 1) {
        throw Error("E18", "the model-data array \"" + key + "\" is int8, which holds booleans, and has the "
                           "value " + std::to_string(static_cast<int>(static_cast<signed char>(b))) +
                               "; give int32 or int64");
      }
    }
  }
}

}  // namespace

Dict read_dict_group(const File& f, const std::string& path, bool top_level, int depth,
                     Codec codec) {
  // A gamut/2 file's model data is counted before it is read.
  std::size_t left = codec == Codec::Original ? kMaxDatasetBytes : std::size_t(-1);
  return read_dict(f, path, top_level, depth, &left, codec);
}

namespace {

Dict read_dict(const File& f, const std::string& path, bool top_level, int depth,
               std::size_t* left, Codec codec) {
  if (depth >= kMaxDictDepth) {
    throw Error("E26", "\"" + path + "\" is nested deeper than this reader walks");
  }
  Dict d;
  for (const RawAttr& a : f.attributes(path)) {
    if (kMachinery.count(a.name) || reserved_name(a.name)) continue;
    if (top_level && kTopLevel.count(a.name)) continue;
    if (a.too_large) throw Error("E18", "\"" + path + "\": the attribute " + a.name + " is not a scalar");
    if (a.type.klass == H5T_STRING && a.raw_bytes.size() == 5 &&
        std::equal(a.raw_bytes.begin(), a.raw_bytes.end(), kNull)) {
      d[a.name] = Value::null();
      continue;
    }
    switch (a.value.kind()) {
      case AttrValue::Kind::Bool: d[a.name] = Value::boolean(a.value.as_bool()); break;
      case AttrValue::Kind::Int:
        if (!is_spec_int64(a.type)) {
          throw Error("E18", "\"" + path + "\": the integer " + a.name + " is not int64, as "
                             "section 12 stores integers");
        }
        d[a.name] = Value::integer(a.value.as_int());
        break;
      case AttrValue::Kind::Float:
        if (!is_spec_float64(a.type)) {
          throw Error("E18", "\"" + path + "\": the number " + a.name + " is not float64, as "
                             "section 12 stores numbers");
        }
        d[a.name] = Value::real(a.value.as_float());
        break;
      case AttrValue::Kind::Str:
        if (a.type.klass != H5T_STRING) {
          throw Error("E18", "\"" + path + "\": the number " + a.name + " is neither int64 nor float64, "
                             "as section 12 stores numbers");
        }
        if (embedded_nul(a.raw_bytes) || !valid_utf8(a.value.as_text())) {
          throw Error("E18", "\"" + path + "\": the string " + a.name + " is not valid UTF-8 "
                             "without NUL bytes");
        }
        d[a.name] = Value::text(a.value.as_text());
        break;
    }
  }
  for (const Member& m : f.members(path)) {
    if (reserved_name(m.name)) continue;
    const std::string child = path + "/" + m.name;
    if (m.kind != LinkKind::Hard) {
      throw Error("E22", "\"" + child + "\" is " + link_kind_name(m.kind) +
                             "; a reader never follows one");
    }
    if (m.is_group) {
      if (m.links > 1) {
        throw Error("E18", "\"" + child + "\" is a group reachable by more than one hard link, "
                           "which model data, a tree, cannot represent");
      }
      d[m.name] = Value::dict(read_dict(f, child, false, depth + 1, left, codec));
      continue;
    }
    if (!m.is_dataset) continue;
    const DsetInfo info = f.dataset_info(child, false);
    if (info.shape.empty()) {
      throw Error("E18", "\"" + child + "\" is a zero-dimensional dataset; section 12 stores it "
                         "as the number it holds");
    }
    std::vector<std::int64_t> shape(info.shape.begin(), info.shape.end());
    const bool capped = codec == Codec::Original;
    const std::size_t most = capped ? kMaxDatasetElements : std::size_t(-1);
    const std::size_t most_bytes = capped ? kMaxDatasetBytes : std::size_t(-1);
    const auto too_many = [&] {
      return Error("E26", "\"" + child + "\" declares more elements than this reader reads at once");
    };
    DType t;
    if (!dtype_of(info.type, &t) || !(t == DType::String || array_dtype(t, codec))) {
      throw Error("E18", "\"" + child + "\" has a dtype model data may not hold");
    }
    if (t == DType::String) {
      if (shape.size() != 1) throw Error("E18", "\"" + child + "\": a list of strings is one-dimensional");
      std::vector<std::string> list = f.read_strings(child, most, *left);
      *left -= list.size() * info.type.size;
      d[m.name] = Value::strings(shape, std::move(list));
      continue;
    }
    // The shape comes from the file: counted against the eager caps (spec
    // section 9.6) before it sizes anything.
    std::size_t n = std::count(shape.begin(), shape.end(), 0) != 0 ? 0 : 1;
    for (const auto e : shape) {
      const std::size_t x = static_cast<std::size_t>(e);
      if (x != 0 && n > most / x) throw too_many();
      n *= x;
    }
    if (n > most_bytes / dtype_size(t)) {
      throw too_many();
    }
    if (n * dtype_size(t) > *left) {
      throw Error("E26", "\"" + child + "\": the model's arrays together declare more bytes "
                         "than this reader reads at once");
    }
    *left -= n * dtype_size(t);
    std::vector<unsigned char> bytes(n * dtype_size(t));
    if (n > 0) f.read(child, t, {}, bytes.data(), bytes.size());
    d[m.name] = Value::numbers(t, shape, std::move(bytes));
    check_array_dtype(d[m.name], m.name, codec);
  }
  return d;
}

}  // namespace

void check_dict(const Dict& d, bool top_level, int depth, const std::string& where,
                Codec codec) {
  if (depth >= kMaxDictDepth) {
    throw Error("E26", "\"" + where + "\" is nested deeper than this writer walks");
  }
  auto clean = [](const std::string& s) {
    return s.find('\0') == std::string::npos && valid_utf8(s);
  };
  for (const auto& entry : d) {
    const std::string& key = entry.first;
    const Value& v = entry.second;
    if (const std::string problem = name_problem(key); !problem.empty()) {
      throw Error("E8", "the model-data key \"" + key + "\"" + problem);
    }
    if (top_level && kTopLevel.count(key)) {
      throw Error("E18", "the model data's top level may not use \"" + key +
                             "\", which is an attribute of the model");
    }
    check_array_dtype(v, key, codec);
    if (codec == Codec::Original && v.kind() == Value::Kind::Numbers && v.shape().size() > 8) {
      throw Error("E18", "the model-data array \"" + key + "\" has " +
                             std::to_string(v.shape().size()) + " axes; gamut/1 takes up to 8");
    }
    if (v.kind() == Value::Kind::Str && !clean(v.as_text())) {
      throw Error("E18", "the model-data string \"" + key + "\" is not valid UTF-8 without "
                         "NUL bytes");
    }
    if (v.kind() == Value::Kind::Strings) {
      for (const auto& s : v.items()) {
        if (!clean(s)) {
          throw Error("E18", "a model-data string in \"" + key + "\" is not valid UTF-8 "
                             "without NUL bytes");
        }
      }
    }
    if (v.kind() == Value::Kind::Dict) {
      check_dict(v.as_dict(), false, depth + 1, where + "/" + key, codec);
    }
  }
}

bool many_short(const Dict& d) {
  const std::size_t kMany = 64, kShort = 3500;
  std::size_t scalars = 0;
  for (const auto& entry : d) {
    const Value& v = entry.second;
    if (v.kind() == Value::Kind::Str && v.as_text().size() > kShort) return false;
    if (v.kind() != Value::Kind::Dict && v.kind() != Value::Kind::Numbers &&
        v.kind() != Value::Kind::Strings) {
      ++scalars;
    }
  }
  return scalars > kMany;
}

void write_dict_group(File& f, const std::string& path, const Dict& d, bool top_level,
                      int depth, Codec codec) {
  if (depth >= kMaxDictDepth) {
    throw Error("E26", "\"" + path + "\" is nested deeper than this writer walks");
  }
  for (const auto& entry : d) {
    const std::string& key = entry.first;
    const Value& v = entry.second;
    if (const std::string problem = name_problem(key); !problem.empty()) {
      throw Error("E8", "the model-data key \"" + key + "\"" + problem);
    }
    if (top_level && kTopLevel.count(key)) {
      throw Error("E18", "the model data's top level may not use \"" + key +
                             "\", which is an attribute of the model");
    }
    check_array_dtype(v, key, codec);
    const std::string child = path + "/" + key;
    switch (v.kind()) {
      case Value::Kind::Null: f.write_raw_string_attr(path, key, std::string(kNull, 5)); break;
      case Value::Kind::Bool: f.write_attr(path, key, AttrValue::boolean(v.as_bool())); break;
      case Value::Kind::Int: f.write_attr(path, key, AttrValue::integer(v.as_int())); break;
      case Value::Kind::Float: f.write_attr(path, key, AttrValue::real(v.as_float())); break;
      case Value::Kind::Str:
        if (v.as_text().find('\0') != std::string::npos || !valid_utf8(v.as_text())) {
          throw Error("E18", "the model-data string \"" + key + "\" is not valid UTF-8 without "
                             "NUL bytes");
        }
        f.write_attr(path, key, AttrValue::text(v.as_text()));
        break;
      case Value::Kind::Numbers:
      case Value::Kind::Strings: {
        std::vector<hsize_t> shape(v.shape().begin(), v.shape().end());
        const bool empty = std::find(shape.begin(), shape.end(), hsize_t(0)) != shape.end();
        std::vector<hsize_t> maxshape, chunk;
        if (empty) {
          // A zero-length axis is unlimited, the only legal way to write it.
          maxshape = shape;
          for (auto& e : maxshape) {
            if (e == 0) e = H5S_UNLIMITED;
          }
          chunk.assign(shape.size(), 1);
        }
        if (v.kind() == Value::Kind::Strings) {
          std::size_t width = 1;
          for (const auto& s : v.items()) {
            if (s.find('\0') != std::string::npos || !valid_utf8(s)) {
              throw Error("E18", "a model-data string in \"" + key + "\" is not valid UTF-8 "
                                 "without NUL bytes");
            }
            width = std::max(width, s.size());
          }
          f.create_dataset(child, DType::String, width, shape, maxshape, chunk, {});
          f.write_strings(child, 0, v.items());
        } else {
          f.create_dataset(child, v.dtype(), 0, shape, maxshape, chunk, {});
          if (!empty) {
            std::vector<hsize_t> start(shape.size(), 0);
            f.write(child, v.dtype(), start, shape, v.bytes().data());
          }
        }
        std::vector<std::string> scales;
        for (std::size_t axis = 0; axis < shape.size(); ++axis) {
          scales.push_back(path + "/" + scale_name(key, axis));
          f.make_scale(scales.back(), shape[axis], shape[axis] == 0);
        }
        f.attach_scales(child, scales);
        break;
      }
      case Value::Kind::Dict:
        f.make_group(child, many_short(v.as_dict()));
        write_dict_group(f, child, v.as_dict(), false, depth + 1, codec);
        break;
    }
  }
}

}  // namespace internal
}  // namespace gamut_core
