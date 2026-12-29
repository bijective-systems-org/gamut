// The calls that studies of both formats share (gamut/study.h), for both MATLAB
// gateways: gamut_mex, which holds the files of gamut/1 and the studies that
// gamut.create writes, and gamutexchange_mex, which holds the studies of gamut/2.
// Each gives its own objects to these calls, so that neither needs a handle of the
// other.
//
// The core decides what is asked, given and refused.  This converts: rows, points
// and cells are positions from 1; arrays go from MATLAB's column-major order to C
// order and back; and since a MATLAB array has at least two extents, the number of
// extents a declaration asks for says how one is read, so that a vector in either
// orientation is one value per node.  A refusal is the error gamut:<rule>, or
// gamut:usage for what never reached the core, and names MATLAB's words.
#ifndef GAMUT_MATLAB_STUDY_CALLS_HPP
#define GAMUT_MATLAB_STUDY_CALLS_HPP

#include <gamut/exchange.h>
#include <gamut/study.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "mex.h"

namespace study_calls {

// An error for MATLAB, for the gateway to raise once nothing is left to release.
struct Refusal {
  std::string id, message;
};

[[noreturn]] inline void usage(const std::string& why) { throw Refusal{"gamut:usage", why}; }

template <class F>
std::string call(F f) {
  gamut_error e{};
  gamut::detail::check(f(&e), e);
  return e.message;   // what it remarks on, or ""
}

// --- words ---------------------------------------------------------------------

// The words of a declaration or an argument that MATLAB spells otherwise.
inline const std::vector<std::pair<std::string, std::string>>& spellings() {
  static const std::vector<std::pair<std::string, std::string>> all = {
      {"longName", "long_name"}, {"runGroup", "run_group"}, {"withRespectTo", "with_respect_to"},
      {"rowId", "row_id"}, {"rowIds", "row_ids"}, {"nRows", "n_rows"}, {"shapeId", "shape_id"},
      {"shapeIds", "shape_ids"}, {"shapeOfRow", "shape_of_row"},
      {"referenceValues", "reference_values"}, {"cylindricalAxis", "cylindrical_axis"},
      {"portionMarking", "portion_marking"}, {"generalisationGroup", "generalisation_group"},
      {"fileId", "file_id"}, {"parentRevision", "parent_revision"},
      {"createRevision", "create_revision"}, {"addResults", "add_results"},
      {"computedFromVersionId", "computed_from_version_id"}, {"derivedFromVersionIds", "derived_from_version_ids"}};
  return all;
}

// A word as the core has it.  One that is spelled as the core spells it would be
// taken in one call and not in the next, so it is refused.
inline std::string word_in(const std::string& given, const std::string& what) {
  for (const auto& [here, core] : spellings()) {
    if (given == here) return core;
    if (given == core) usage(what + ": " + core + " is spelled " + here + " in MATLAB");
  }
  return given;
}

// A message of the core with MATLAB's words in it: whole words, and none that is the caller's own,
// which stand in quotation marks, in a path, or are the name that the message is about.
inline std::string message_out(const std::string& s, const std::string& about = "") {
  std::string out;
  bool quoted = false;
  for (std::size_t i = 0; i < s.size();) {
    const auto of_word = [&](std::size_t k) {
      return k < s.size() && (std::isalnum(static_cast<unsigned char>(s[k])) || s[k] == '_' || s[k] == '/' || s[k] == '\\');
    };
    if (!of_word(i)) {
      if (s[i] == '"') quoted = !quoted;
      out += s[i++];
      continue;
    }
    std::size_t end = i;
    while (of_word(end)) ++end;
    std::string word = s.substr(i, end - i);
    for (const auto& [here, core] : spellings()) {
      if (!quoted && word == core && word != about) {
        word = here;
        break;
      }
    }
    out += word;
    i = end;
  }
  return out;
}

// A key of a description as a field: n_points is nPoints.
inline std::string field_out(const std::string& key) {
  std::string out;
  for (std::size_t i = 0; i < key.size(); ++i) {
    if (key[i] == '_' && i + 1 < key.size()) {
      out += static_cast<char>(std::toupper(static_cast<unsigned char>(key[++i])));
    }
    else out += key[i];
  }
  return out;
}

// --- text ------------------------------------------------------------------------

inline bool is_string(const mxArray* a) { return mxIsClass(a, "string"); }
inline bool is_text(const mxArray* a) {
  return mxIsChar(a) || is_string(a) || mxIsCell(a) || mxIsLogical(a) || mxIsClass(a, "categorical");
}
// [], which says that nothing is given.
inline bool is_none(const mxArray* a) {
  return a == nullptr || (mxIsDouble(a) && mxGetNumberOfDimensions(a) == 2 && mxGetM(a) == 0 && mxGetN(a) == 0);
}

inline mxArray* matlab(const char* function, const mxArray* a, const std::string& what) {
  mxArray* in = const_cast<mxArray*>(a);
  mxArray* out = nullptr;
  if (mxArray* e = mexCallMATLABWithTrap(1, &out, 1, &in, function); e != nullptr) {
    mxDestroyArray(e);
    usage(what + " must be text");
  }
  return out;
}

// The texts of an array, in the order MATLAB lists its elements: characters are one
// text, and a logical is "true" or "false", as the category of a label.
inline std::vector<std::string> texts(const mxArray* a, const std::string& what) {
  std::vector<std::string> out;
  if (mxIsChar(a)) {
    if (mxGetNumberOfElements(a) > 0 && (mxGetNumberOfDimensions(a) != 2 || mxGetM(a) != 1)) {
      usage(what + " must be one row of text; give the rows of a char matrix as string(...)");
    }
    // C reads up to the first NUL, so text holding one would arrive cut short.
    const mxChar* chars = mxGetChars(a);
    if (std::find(chars, chars + mxGetNumberOfElements(a), mxChar(0)) != chars + mxGetNumberOfElements(a)) {
      usage(what + " holds a NUL character, which no name or text may hold");
    }
    char* s = mxArrayToUTF8String(a);
    if (s == nullptr) usage(what + " is not valid text");
    out.emplace_back(s);
    mxFree(s);
  } else if (mxIsLogical(a)) {
    const mxLogical* p = mxGetLogicals(a);
    for (mwSize i = 0; i < mxGetNumberOfElements(a); ++i) out.emplace_back(p[i] ? "true" : "false");
  } else if (mxIsCell(a)) {
    for (mwSize i = 0; i < mxGetNumberOfElements(a); ++i) {
      const mxArray* c = mxGetCell(a, i);
      if (c == nullptr || !(mxIsChar(c) || is_string(c))) usage(what + ": a cell array is taken for text alone; give numbers as an array");
      const std::vector<std::string> one = texts(c, what);
      if (one.size() != 1) usage(what + ": each cell holds one text");
      out.push_back(one.front());
    }
  } else if (is_string(a) || mxIsClass(a, "categorical")) {
    mxArray* gone = matlab("ismissing", a, what);   // cellstr would give it a text of its own
    const mxLogical* p = mxGetLogicals(gone);
    const bool any = std::find(p, p + mxGetNumberOfElements(gone), mxLogical(true)) != p + mxGetNumberOfElements(gone);
    mxDestroyArray(gone);
    if (any) usage(what + ": a text is missing; name it");
    mxArray* cells = matlab("cellstr", a, what);
    out = texts(cells, what);
    mxDestroyArray(cells);
  } else {
    usage(what + " must be text");
  }
  return out;
}

// Texts that are one list, which a matrix is not.
inline std::vector<std::string> list_of_texts(const mxArray* a, const std::string& what) {
  const std::vector<std::string> all = texts(a, what);
  if (is_string(a) || mxIsClass(a, "categorical")) {   // whose size only MATLAB knows
    mxArray* cells = matlab("cellstr", a, what);
    list_of_texts(cells, what);
    mxDestroyArray(cells);
  } else if (!mxIsChar(a)) {
    const mwSize* d = mxGetDimensions(a);
    const bool empty = d[0] * d[1] == 0;
    if (mxGetNumberOfDimensions(a) != 2 || !(empty || d[0] == 1 || d[1] == 1)) {
      usage(what + " are one list, not a matrix");
    }
  }
  return all;
}

inline std::string text(const mxArray* a, const std::string& what) {
  if (a == nullptr || !(mxIsChar(a) || is_string(a))) usage(what + " must be text");
  const std::vector<std::string> all = texts(a, what);
  if (all.size() != 1) usage(what + " must be one text");
  return all.front();
}

inline mxArray* cell_column(const std::vector<std::string>& v) {
  mxArray* out = mxCreateCellMatrix(v.size(), 1);
  for (std::size_t i = 0; i < v.size(); ++i) mxSetCell(out, i, mxCreateString(v[i].c_str()));
  return out;
}

// --- numbers ---------------------------------------------------------------------

inline std::vector<int64_t> extents(const mxArray* a) {
  const mwSize* d = mxGetDimensions(a);
  return {d, d + mxGetNumberOfDimensions(a)};
}

// visit(c, m) for each element of an array of these extents: c is its place in C
// order, the last extent fastest, and m in MATLAB's order, the first fastest.
template <class F>
void each(const std::vector<int64_t>& shape, F visit) {
  std::size_t total = 1;
  for (const int64_t d : shape) total *= static_cast<std::size_t>(d);
  std::vector<std::size_t> stride(shape.size(), 1), index(shape.size(), 0);
  for (std::size_t k = 1; k < shape.size(); ++k) stride[k] = stride[k - 1] * static_cast<std::size_t>(shape[k - 1]);
  std::size_t m = 0;
  for (std::size_t c = 0; c < total; ++c) {
    visit(c, m);
    for (std::size_t k = shape.size(); k-- > 0;) {
      if (++index[k] < static_cast<std::size_t>(shape[k])) {
        m += stride[k];
        break;
      }
      m -= stride[k] * (index[k] - 1);
      index[k] = 0;
    }
  }
}

// The extents of an array where `rank` are asked for.  A vector is one extent, and
// one number none; otherwise MATLAB has left ones off at the end, or shows more.
inline std::vector<int64_t> shape_in(const mxArray* a, std::size_t rank) {
  std::vector<int64_t> d = extents(a);
  if (rank <= 1 && d.size() == 2) {
    if (rank == 0 && d[0] == 1 && d[1] == 1) return {};
    if (d[0] == 1 || d[1] == 1) return {d[0] * d[1]};
    if (d[0] == 0 && d[1] == 0) return {0};
  }
  while (d.size() > std::max<std::size_t>(rank, 1) && d.back() == 1) d.pop_back();
  d.resize(std::max(rank, d.size()), 1);
  return d;
}

// Numbers as given, in C order.
struct Numbers {
  int dtype = GAMUT_FLOAT64;
  std::vector<int64_t> shape;
  std::vector<unsigned char> bytes;
};

template <class From, class To>
void append_as(const void* from, std::size_t i, unsigned char* to) {
  const To v = static_cast<To>(static_cast<const From*>(from)[i]);
  std::memcpy(to, &v, sizeof v);
}

inline Numbers numbers(const mxArray* a, const std::string& what, std::size_t rank) {
  if (a == nullptr || !mxIsNumeric(a)) {
    usage(what + ": numbers are needed, not " + (a == nullptr ? "nothing" : mxGetClassName(a)));
  }
  if (mxIsSparse(a)) usage(what + ": a sparse array is not taken; give full(...)");
  if (mxIsComplex(a)) {
    usage(what + ": complex values cannot be stored; store real(v) and imag(v) under names of their own");
  }
  Numbers out;
  out.shape = shape_in(a, rank);
  const void* p = mxGetData(a);
  const std::size_t n = mxGetNumberOfElements(a);
  const mxClassID type = mxGetClassID(a);
  void (*put)(const void*, std::size_t, unsigned char*) = nullptr;
  std::size_t width = 8;
  switch (type) {
    case mxDOUBLE_CLASS: put = append_as<double, double>; break;
    case mxSINGLE_CLASS:
      put = append_as<float, float>;
      out.dtype = GAMUT_FLOAT32;
      width = 4;
      break;
    case mxINT8_CLASS: put = append_as<int8_t, int64_t>; break;
    case mxUINT8_CLASS: put = append_as<uint8_t, int64_t>; break;
    case mxINT16_CLASS: put = append_as<int16_t, int64_t>; break;
    case mxUINT16_CLASS: put = append_as<uint16_t, int64_t>; break;
    case mxINT32_CLASS: put = append_as<int32_t, int64_t>; break;
    case mxUINT32_CLASS: put = append_as<uint32_t, int64_t>; break;
    case mxINT64_CLASS: put = append_as<int64_t, int64_t>; break;
    case mxUINT64_CLASS:
      for (std::size_t i = 0; i < n; ++i) {
        if (const uint64_t x = static_cast<const uint64_t*>(p)[i]; x > static_cast<uint64_t>(INT64_MAX))
          usage(what + ": " + std::to_string(x) + " is above int64's range");
      }
      put = append_as<uint64_t, int64_t>;
      break;
    default: usage(what + ": numbers are needed, not " + mxGetClassName(a));
  }
  if (type != mxDOUBLE_CLASS && type != mxSINGLE_CLASS) out.dtype = GAMUT_INT64;
  out.bytes.resize(n * width);
  each(out.shape, [&](std::size_t c, std::size_t m) { put(p, m, out.bytes.data() + c * width); });
  return out;
}

// Whole numbers of any class, as a list; a matrix is refused, never flattened.
inline std::vector<int64_t> whole_numbers(const mxArray* a, const std::string& what) {
  const Numbers v = numbers(a, what, 1);
  if (v.shape.size() != 1) usage(what + " must be one list of whole numbers, not a matrix");
  std::vector<int64_t> out(mxGetNumberOfElements(a));
  for (std::size_t i = 0; i < out.size(); ++i) {
    if (v.dtype == GAMUT_INT64) {
      std::memcpy(&out[i], v.bytes.data() + i * 8, 8);
      continue;
    }
    double x = 0;
    if (v.dtype == GAMUT_FLOAT64) {
      std::memcpy(&x, v.bytes.data() + i * 8, 8);
    } else {
      float f = 0;
      std::memcpy(&f, v.bytes.data() + i * 4, 4);
      x = f;
    }
    if (!(x == std::floor(x) && x >= -9223372036854775808.0 && x < 9223372036854775808.0)) {
      usage(what + " must be whole numbers");
    }
    out[i] = static_cast<int64_t>(x);
  }
  return out;
}
inline int64_t whole_number(const mxArray* a, const std::string& what) {
  if (a == nullptr || mxGetNumberOfElements(a) != 1) usage(what + " is one whole number");
  return whole_numbers(a, what).front();
}

// NULL says that nothing is given, so an empty list has an address too.
template <class T>
const T* address(const std::vector<T>& v) {
  static const T none{};
  return v.empty() ? &none : v.data();
}
inline int64_t size(const std::vector<int64_t>& v) { return static_cast<int64_t>(v.size()); }

template <class T> mxClassID class_id();
template <> inline mxClassID class_id<double>() { return mxDOUBLE_CLASS; }
template <> inline mxClassID class_id<float>() { return mxSINGLE_CLASS; }
template <> inline mxClassID class_id<int64_t>() { return mxINT64_CLASS; }
template <> inline mxClassID class_id<uint8_t>() { return mxUINT8_CLASS; }

inline std::vector<mwSize> matlab_extents(const std::vector<int64_t>& shape) {
  std::vector<mwSize> d(shape.begin(), shape.end());
  d.resize(std::max<std::size_t>(d.size(), 2), 1);
  return d;
}

// Values in C order as a MATLAB array: one extent is a column, none one number.
template <class T>
mxArray* array_out(const std::vector<T>& values, const std::vector<int64_t>& shape) {
  const std::vector<mwSize> d = matlab_extents(shape);
  mxArray* out = mxCreateNumericArray(d.size(), d.data(), class_id<T>(), mxREAL);
  T* to = static_cast<T*>(mxGetData(out));
  each(shape, [&](std::size_t c, std::size_t m) { to[m] = values[c]; });
  return out;
}
template <class T>
mxArray* column_out(const std::vector<T>& v) { return array_out(v, {static_cast<int64_t>(v.size())}); }

// The same of texts, as a string array.
inline mxArray* strings_out(const std::vector<std::string>& values, const std::vector<int64_t>& shape) {
  const std::vector<mwSize> d = matlab_extents(shape);
  mxArray* cells = mxCreateCellArray(d.size(), d.data());
  each(shape, [&](std::size_t c, std::size_t m) { mxSetCell(cells, m, mxCreateString(values[c].c_str())); });
  mxArray* out = matlab("string", cells, "the values");
  mxDestroyArray(cells);
  return out;
}

inline mxArray* none() { return mxCreateDoubleMatrix(0, 0, mxREAL); }

// --- dictionaries --------------------------------------------------------------------

using Tree = gamut::detail::Tree;

inline mxArray* value_out(const Tree& t, const std::string& key, bool keep_class);

// A dictionary as a struct, what does not apply as [].  The words of reference values
// are the producer's own, and stay as they are.
inline mxArray* struct_out(const Tree& t, const std::string& prefix) {
  gamut::detail::Strings s;
  call([&](gamut_error* e) { return gamut_tree_keys(t.t, prefix.c_str(), &s.s, e); });
  mxArray* out = mxCreateStructMatrix(1, 1, 0, nullptr);
  for (const std::string& key : s.take()) {
    const std::string name = prefix == "reference_values" ? key : field_out(key);
    mxAddField(out, name.c_str());
    mxSetField(out, 0, name.c_str(), value_out(t, prefix.empty() ? key : prefix + "/" + key, false));
  }
  return out;
}

// One value: a whole number is a double where that holds it exactly, or keeps its
// class, int64, where the producer chose it.
inline mxArray* value_out(const Tree& t, const std::string& key, bool keep_class) {
  switch (t.kind(key.c_str())) {
    case GAMUT_TREE_BOOL: return mxCreateLogicalScalar(t.scalar(key.c_str()).first != 0);
    case GAMUT_TREE_INT: {
      const int64_t x = t.scalar(key.c_str()).first;
      if (keep_class || x > (int64_t(1) << 53) || x < -(int64_t(1) << 53)) {
        return array_out(std::vector<int64_t>{x}, {});
      }
      return mxCreateDoubleScalar(static_cast<double>(x));
    }
    case GAMUT_TREE_FLOAT: return mxCreateDoubleScalar(t.scalar(key.c_str()).second);
    case GAMUT_TREE_STRING: return mxCreateString(t.word(key.c_str()).c_str());
    case GAMUT_TREE_STRINGS: return cell_column(t.list(key.c_str()));
    case GAMUT_TREE_DICT: return struct_out(t, key);
    case GAMUT_TREE_NUMBERS: {   // bounds, [lower upper]
      int dtype = 0, rank = 0;
      int64_t shape[8] = {};
      call([&](gamut_error* e) { return gamut_tree_array_info(t.t, key.c_str(), &dtype, &rank, shape, 8, e); });
      if (dtype != GAMUT_FLOAT64 || rank != 1) return none();
      std::vector<double> v(static_cast<std::size_t>(shape[0]));
      const auto bytes = static_cast<int64_t>(v.size() * 8);
      call([&](gamut_error* e) { return gamut_tree_array(t.t, key.c_str(), v.data(), bytes, e); });
      return array_out(v, {1, shape[0]});
    }
    default: return none();
  }
}

// The words of a declaration, a struct, as the core takes them; [] says that one is
// not given.
struct Declared {
  Tree tree;
  std::size_t rank = 0;   // the extents of its values in one row

  Declared(const std::string& name, const mxArray* entries, bool frame = false) : frame_(frame) {
    call([&](gamut_error* e) { return gamut_tree_new(&tree.t, e); });
    if (entries == nullptr || !mxIsStruct(entries) || mxGetNumberOfElements(entries) != 1) {
      usage(name + ": a declaration is one struct");
    }
    bool field = false;
    for (int i = 0; i < mxGetNumberOfFields(entries); ++i) {
      const mxArray* v = mxGetFieldByNumber(entries, 0, i);
      const std::string key = word_in(mxGetFieldNameByNumber(entries, i), name);
      if (is_none(v)) {
        call([&](gamut_error* e) { return gamut_tree_set_null(tree.t, key.c_str(), e); });
        continue;
      }
      set(name, key, v);
      field = field || ((key == "mesh" || key == "at") && is_text(v) && texts(v, name) != std::vector<std::string>{""});
      if (key == "axes" && !frame) rank += list_of_texts(v, name + ": axes").size();   // a frame has directions there
      if (key == "vector" || key == "length") ++rank;
    }
    rank += field;
  }

 private:
  bool frame_;

  // A key, or a path of them, as MATLAB spells it: of a path the first, as the others are the caller's.
  static std::string here(const std::string& key) {
    const std::size_t end = std::min(key.find('/'), key.size());
    return message_out(key.substr(0, end)) + key.substr(end);
  }

  // One of a dictionary within the declaration, by a word of the caller's.
  void set_in(const std::string& name, const std::string& key, const std::string& word, const mxArray* v) {
    if (word.find('/') != std::string::npos) usage(name + ": " + here(key) + ": the name \"" + word + "\" has a \"/\", which it cannot have");
    const std::string whole = key + "/" + word;
    if (is_none(v)) {
      call([&](gamut_error* e) { return gamut_tree_set_null(tree.t, whole.c_str(), e); });
    } else {
      set(name, whole, v);
    }
  }
  // A struct, or a containers.Map for names that no field can have.
  void set_dictionary(const std::string& name, const std::string& key, const mxArray* v) {
    const std::string what = name + ": " + here(key);
    if (mxIsStruct(v) && mxGetNumberOfElements(v) != 1) {
      usage(what + " is one struct, not an array of them. In struct(), write a cell array in double braces");
    }
    call([&](gamut_error* e) { return gamut_tree_set_dict(tree.t, key.c_str(), e); });
    if (mxIsStruct(v)) {
      for (int i = 0; i < mxGetNumberOfFields(v); ++i) set_in(name, key, mxGetFieldNameByNumber(v, i), mxGetFieldByNumber(v, 0, i));
      return;
    }
    mxArray* words = matlab("keys", v, what);
    mxArray* values = matlab("values", v, what);
    const std::vector<std::string> all = texts(words, what);
    for (std::size_t i = 0; i < all.size(); ++i) set_in(name, key, all[i], mxGetCell(values, i));
    mxDestroyArray(words);
    mxDestroyArray(values);
  }
  // {numbers, units}, for the origin of a frame or an axis.
  static bool with_units(const mxArray* v) {
    return mxIsCell(v) && mxGetNumberOfElements(v) == 2 && mxGetCell(v, 0) != nullptr && mxIsNumeric(mxGetCell(v, 0));
  }

  void set(const std::string& name, const std::string& key, const mxArray* v) {
    const std::string what = name + ": " + here(key);
    const char* k = key.c_str();
    if (mxIsStruct(v) || mxIsClass(v, "containers.Map")) {
      set_dictionary(name, key, v);
    } else if (frame_ && with_units(v)) {
      call([&](gamut_error* e) { return gamut_tree_set_dict(tree.t, k, e); });
      set_in(name, key, "value", mxGetCell(v, 0));
      set_in(name, key, "units", mxGetCell(v, 1));
    } else if (mxIsLogical(v) && mxGetNumberOfElements(v) == 1) {
      call([&](gamut_error* e) { return gamut_tree_set_bool(tree.t, k, mxIsLogicalScalarTrue(v), e); });
    } else if (is_text(v) && (!mxIsLogical(v) || key == "categories")) {
      std::vector<std::string> all = list_of_texts(v, what);
      // MATLAB's names of the types too, as in the rest of the package.
      if (key == "dtype" && all.size() == 1) {
        all[0] = all[0] == "single" ? "float32" : all[0] == "double" ? "float64" : all[0];
      }
      if (all.size() == 1 && !mxIsCell(v)) {
        call([&](gamut_error* e) { return gamut_tree_set_string(tree.t, k, all[0].c_str(), e); });
        return;
      }
      const std::vector<const char*> p = gamut::detail::pointers(all);
      const auto n = static_cast<int64_t>(p.size());
      call([&](gamut_error* e) { return gamut_tree_set_strings(tree.t, k, address(p), n, e); });
    } else {
      const Numbers n = numbers(v, what, 0);
      if (key == "value" && n.dtype == GAMUT_INT64 && !n.shape.empty()) {
        call([&](gamut_error* e) {
          return gamut_tree_set_array(tree.t, k, GAMUT_INT64, address(n.bytes), static_cast<int64_t>(n.bytes.size() / 8),
                                      static_cast<int>(n.shape.size()), n.shape.data(), e);
        });
        return;
      }
      if (!n.shape.empty()) {
        std::vector<double> x;
        const std::size_t width = n.dtype == GAMUT_FLOAT32 ? 4 : 8;
        for (std::size_t i = 0; i < n.bytes.size() / width; ++i) x.push_back(real(n, i, what));
        // The core says what a frame takes in place of a matrix.
        if (n.shape.size() != 1 && !frame_) usage(what + " are one list of numbers, not a matrix");
        call([&](gamut_error* e) {
          return gamut_tree_set_array(tree.t, k, GAMUT_FLOAT64, address(x), static_cast<int64_t>(x.size()),
                                      static_cast<int>(n.shape.size()), n.shape.data(), e);
        });
        return;
      }
      // A length is a double in MATLAB, as every number that is written down.
      const double x = n.dtype == GAMUT_INT64 ? 0 : real(n, 0, what);
      if (n.dtype == GAMUT_INT64 || (key == "length" && x == std::floor(x) && std::fabs(x) < 9007199254740992.0)) {
        int64_t whole = static_cast<int64_t>(x);
        if (n.dtype == GAMUT_INT64) std::memcpy(&whole, n.bytes.data(), 8);
        call([&](gamut_error* e) { return gamut_tree_set_int(tree.t, k, whole, e); });
      } else {
        call([&](gamut_error* e) { return gamut_tree_set_float(tree.t, k, x, e); });
      }
    }
  }
  static double real(const Numbers& n, std::size_t i, const std::string& what) {
    if (n.dtype == GAMUT_FLOAT32) {
      float f = 0;
      std::memcpy(&f, n.bytes.data() + i * 4, 4);
      return f;
    }
    double x = 0;
    if (n.dtype == GAMUT_FLOAT64) {
      std::memcpy(&x, n.bytes.data() + i * 8, 8);
      return x;
    }
    int64_t w = 0;
    std::memcpy(&w, n.bytes.data() + i * 8, 8);
    x = static_cast<double>(w);
    if (std::fabs(x) > 9007199254740992.0) usage(what + ": " + std::to_string(w) + " is not a double exactly");
    return x;
  }
};

// --- meshes ------------------------------------------------------------------------------

// A gamut.Mesh, given as a struct of its arrays.  C reads as many entries as the
// counts say, so its arrays are measured here.
struct MeshIn {
  Numbers points;
  std::vector<int64_t> own_points, own_cells, offsets, corners;
  const int64_t *point_ids, *cell_ids;   // NULL to count them
  std::vector<uint8_t> types;
  std::string units;                     // of its points, "" where nobody said
  std::string frame;                     // that they are in, "" where nobody said, and which of its
  std::vector<std::string> coordinates;  // coordinates they have
  const mxArray *point_data, *cell_data;
  const mxArray* from;                   // the frame and the directions of values from a study, by name

  MeshIn(const mxArray* m, const std::string& what) {
    const auto part = [&](const char* name) {
      const mxArray* v = m == nullptr || !mxIsStruct(m) ? nullptr : mxGetField(m, 0, name);
      if (v == nullptr) usage(what + ": a mesh is a gamut.Mesh");
      return v;
    };
    points = numbers(part("points"), what + ": points", 2);
    if (points.shape.size() != 2) usage(what + ": points are a matrix, points x coordinates");
    for (const int64_t t : whole_numbers(part("celltypes"), what + ": cell types")) {
      if (t < 0 || t > 255) usage(what + ": a cell type is a VTK type from 0 to 255");
      types.push_back(static_cast<uint8_t>(t));
    }
    offsets = whole_numbers(part("cellOffsets"), what + ": cellOffsets");
    corners = whole_numbers(part("cellConnectivity"), what + ": cellConnectivity");
    const auto ids = [&](const char* name, int64_t n, std::vector<int64_t>& to) -> const int64_t* {
      if (is_none(part(name))) return nullptr;   // counted
      to = whole_numbers(part(name), what + ": " + name);
      if (size(to) != n) usage(what + ": " + name + " has " + std::to_string(to.size()) + " for " + std::to_string(n));
      return address(to);
    };
    point_ids = ids("pointIds", points.shape[0], own_points);
    cell_ids = ids("cellIds", n_cells(), own_cells);
    if (offsets.size() != types.size() + 1) usage(what + ": cellOffsets has one more entry than there are cells");
    if (!is_none(part("units"))) units = text(part("units"), what + ": units");
    if (!is_none(part("frame"))) frame = text(part("frame"), what + ": frame");
    if (!mxIsEmpty(part("coordinates"))) coordinates = list_of_texts(part("coordinates"), what + ": coordinates");
    point_data = part("pointData");
    cell_data = part("cellData");
    from = part("from");
  }
  MeshIn(const MeshIn&) = delete;
  // The core refuses points in other units than those declared, where they are known.
  const char* in() const { return units.empty() ? nullptr : units.c_str(); }
  int64_t n_points() const { return points.shape[0]; }
  int dimensions() const { return static_cast<int>(std::min<int64_t>(points.shape[1], 1000)); }
  int64_t n_cells() const { return static_cast<int64_t>(types.size()); }
};

// --- the calls ---------------------------------------------------------------------------

class Calls {
 public:
  // The study that a handle of the gateway's own names, for the calls that read; path
  // is what messages call it.
  using Find = std::function<gamut::OpenStudy(const mxArray* handle, const std::string& path)>;

  // The file that a handle of gamut_mex names, to add runs to it.
  using File = std::function<gamut_file*(const mxArray* handle)>;

  // last is the last number that the gateway gave to an object of its own.
  Calls(std::uint64_t& last, Find find, File file = nullptr)
      : last_(last), find_(std::move(find)), file_(std::move(file)) {}

  // Runs one command, or returns false where it is none of these.
  bool run(const std::string& cmd, int nlhs, mxArray* plhs[], int nrhs, const mxArray* prhs[]) {
    try {
      return cmd.rfind("study_", 0) == 0    ? read(cmd, nlhs, plhs, nrhs, prhs)
             : cmd.rfind("writer_", 0) == 0 ? write(cmd, nlhs, plhs, nrhs, prhs)
                                            : false;
    } catch (const gamut::Error& e) {
      std::string m = e.what();
      if (!e.rule().empty()) m.erase(0, e.rule().size() + 2);   // the identifier has it
      throw Refusal{"gamut:" + (e.rule().empty() ? std::string("error") : e.rule()), message_out(m, e.path())};
    }
  }

  // Gives out the writer that make(&writer, err) makes, which writes to the study of
  // the gateway's own handle `owner`, or 0 where it has one of its own.  `out` is
  // made before it (new_handle), so that no failure of MATLAB's allocation can
  // strand it.
  template <class Make>
  std::uint64_t hold(mxArray* out, Make make, std::uint64_t owner = 0) {
    gamut_writer* made = nullptr;
    call([&](gamut_error* e) { return make(&made, e); });
    Study study(made);
    call([&](gamut_error* e) { return gamut_writer_count_from(made, 1, e); });
    const std::uint64_t id = give(out);
    writers_.emplace(id, Writer{std::move(study), {}, 0, owner});
    mexLock();
    return id;
  }
  static mxArray* new_handle() { return mxCreateNumericMatrix(1, 1, mxUINT64_CLASS, mxREAL); }

  // A study is closed after what writes to it.
  void release_writers_of(std::uint64_t owner) {
    drop([&](std::uint64_t, const Writer& w) { return w.owner == owner; });
  }
  void close_all() { writers_.clear(); }   // at exit, when the gateway goes anyway

 private:
  // Cleared before it is closed, a study keeps the runs that its file has already.
  struct End {
    void operator()(gamut_writer* w) const {
      gamut_writer_stop(w, 1, nullptr);
      gamut_writer_free(w);
    }
  };
  using Study = std::unique_ptr<gamut_writer, End>;
  struct Writer {
    Study study;
    struct Name {
      std::size_t rank = 0;      // the extents of its values in one run
      bool mesh_label = false;   // whose numbers are whole, though MATLAB writes them as doubles
    };
    std::map<std::string, Name> names;          // each that is declared
    std::size_t rank = 0;                       // of the quantity that was begun
    std::uint64_t owner = 0;
  };
  std::uint64_t& last_;
  Find find_;
  File file_;
  std::map<std::uint64_t, Writer> writers_;

  std::uint64_t give(mxArray* out) { return *static_cast<std::uint64_t*>(mxGetData(out)) = ++last_; }
  static std::uint64_t number(const mxArray* a) {
    if (a == nullptr || !mxIsUint64(a) || mxGetNumberOfElements(a) != 1) return 0;
    return *static_cast<const std::uint64_t*>(mxGetData(a));
  }
  template <class If>
  void drop(If gone) {
    for (auto it = writers_.begin(); it != writers_.end();) {
      if (!gone(it->first, it->second)) {
        ++it;
        continue;
      }
      // What was begun is dropped first, so that the study it was for can go on.
      gamut_writer_drop(it->second.study.get(), nullptr);
      it = writers_.erase(it);
      mexUnlock();
    }
  }

  // --- reading -----------------------------------------------------------------

  // Rows, nodes or cells that a caller chose of `total`: numbers from 1, ':', or one
  // true or false for each.  A mask keeps its dimension also where it chooses one.
  struct Positions {
    std::vector<int64_t> at;
    bool all = false, single = false;
  };
  template <class Total>
  static Positions positions(const mxArray* a, const std::string& what, Total total) {
    const std::string wanted = what + ": a position, several, a range, ':', or one true or false for each";
    Positions p;
    if (mxIsLogical(a)) {
      if (shape_in(a, 1).size() != 1) usage(what + " are one list, not a matrix");
      const int64_t n = total(), given = static_cast<int64_t>(mxGetNumberOfElements(a));
      if (given != n) usage(what + ": " + std::to_string(given) + " true or false given for " + std::to_string(n));
      const mxLogical* yes = mxGetLogicals(a);
      for (int64_t i = 0; i < n; ++i) {
        if (yes[i]) p.at.push_back(i + 1);
      }
      return p;
    }
    if (mxIsChar(a) || is_string(a)) {
      if (text(a, what) != ":") usage(wanted);
      p.all = true;
      return p;
    }
    if (!mxIsNumeric(a)) usage(wanted + "; got " + mxGetClassName(a));
    p.at = whole_numbers(a, what);
    p.single = p.at.size() == 1;
    return p;
  }

  // The rows that a struct of the arguments that were given asks for, all of them
  // where it has none.
  static Positions rows_of(const gamut::OpenStudy& s, const mxArray* given, const char* rows, const char* ids) {
    const mxArray *at = mxGetField(given, 0, rows), *id = mxGetField(given, 0, ids);
    if (at != nullptr && id != nullptr) {
      usage(std::string("give ") + rows + ", which is by position, or " + ids + ", not both");
    }
    if (at != nullptr) return positions(at, rows, [&] { return s.n_rows(); });
    Positions p;
    p.all = id == nullptr;
    if (id != nullptr) {
      p.at = s.find_rows(whole_numbers(id, ids));
      p.single = p.at.size() == 1;
    }
    return p;
  }
  static gamut::At part_of(const gamut::OpenStudy& s, const std::string& name, const mxArray* given) {
    const Positions rows = rows_of(s, given, "rows", "rowIds");
    const mxArray *nodes = mxGetField(given, 0, "nodes"), *cells = mxGetField(given, 0, "cells");
    if (nodes != nullptr && cells != nullptr) usage(name + ": give nodes or cells, not both");
    gamut::At at;
    if (rows.single) at.row(rows.at.front());
    else if (!rows.all) at.rows(rows.at);
    if (nodes == nullptr && cells == nullptr) return at;
    const char* where = nodes != nullptr ? "node" : "cell";
    const auto shape = [&](const char* place, const int64_t* sites) {
      int dtype = 0, rank = 0;
      std::vector<int64_t> out(16);
      call([&](gamut_error* e) {
        return gamut_study_shape(s.handle(), name.c_str(), rows.all ? nullptr : address(rows.at), size(rows.at),
                                 place, sites, 0, &dtype, &rank, out.data(), 16, e);
      });
      return out;
    };
    const int64_t no_site = 0;
    shape(where, &no_site);   // refused where the values are at the other, or at neither
    const Positions p = positions(nodes != nullptr ? nodes : cells, std::string(where) + "s", [&] {
      const auto labels = s.names("mesh_labels");   // whose values have no rows
      return shape(nullptr, nullptr)[std::find(labels.begin(), labels.end(), name) == labels.end() ? 1 : 0];
    });
    if (p.all) return at;
    if (nodes != nullptr) return p.single ? at.node(p.at.front()) : at.nodes(p.at);
    return p.single ? at.cell(p.at.front()) : at.cells(p.at);
  }

  static mxArray* data_out(const gamut::Data& d) {
    return std::visit([&](const auto& v) {
      if constexpr (std::is_same_v<std::decay_t<decltype(v)>, std::vector<std::string>>) return strings_out(v, d.shape);
      else return array_out(v, d.shape);
    }, d.values);
  }

  bool read(const std::string& cmd, int nlhs, mxArray* plhs[], int nrhs, const mxArray* prhs[]) {
    const auto arg = [&](int i) -> const mxArray* { return i < nrhs ? prhs[i] : nullptr; };
    if (cmd == "study_identify") {   // path: whether it is of gamut/2, a model too
      int reader = 0;
      gamut_error e{};
      if (gamut_exchange_identify(text(arg(1), "the path").c_str(), &reader, &e) != 0) {
        // What cannot be opened at all is told by the reader of gamut/1, and what the
        // file is by this one.
        const std::string rule = e.rule;
        if (rule.rfind("E", 0) != 0 && !(rule == "X1" && std::strncmp(e.message, "the file ", 9) != 0)) {
          throw gamut::Error(e);
        }
      }
      plhs[0] = mxCreateString(reader == GAMUT_EXCHANGE_STUDY      ? "study"
                               : reader == GAMUT_EXCHANGE_CONTRACT ? "model"
                                                                   : "");
      return true;
    }
    gamut::OpenStudy s = find_(arg(1), text(arg(2), "the path"));
    call([&](gamut_error* e) { return gamut_study_count_from(s.handle(), 1, e); });
    if (cmd == "study_format") {
      plhs[0] = mxCreateString(s.format().c_str());
    } else if (cmd == "study_rows") {
      plhs[0] = mxCreateDoubleScalar(static_cast<double>(s.n_rows()));
    } else if (cmd == "study_row_ids") {
      plhs[0] = column_out(s.row_ids());
    } else if (cmd == "study_names") {
      plhs[0] = cell_column(s.names(text(arg(3), "the kind of names")));
    } else if (cmd == "study_summary") {
      plhs[0] = mxCreateString(s.summary().c_str());
    } else if (cmd == "study_describe") {   // name, or '' for the file
      Tree t;
      const std::string name = text(arg(3), "the name");
      call([&](gamut_error* e) { return gamut_study_describe(s.handle(), name.c_str(), &t.t, e); });
      plhs[0] = struct_out(t, "");
    } else if (cmd == "study_notes") {   // the keys and the values
      Tree t;
      call([&](gamut_error* e) { return gamut_study_notes(s.handle(), &t.t, e); });
      gamut::detail::Strings keys;
      call([&](gamut_error* e) { return gamut_tree_keys(t.t, "", &keys.s, e); });
      const std::vector<std::string> all = keys.take();
      plhs[0] = cell_column(all);
      plhs[1] = mxCreateCellMatrix(all.size(), 1);
      for (std::size_t i = 0; i < all.size(); ++i) mxSetCell(plhs[1], i, value_out(t, all[i], true));
    } else if (cmd == "study_values" || cmd == "study_reasons") {   // name, a struct of what is chosen
      const std::string name = text(arg(3), "the name");
      const gamut::At at = part_of(s, name, arg(4));
      if (cmd == "study_values") {
        plhs[0] = data_out(s.data(name, at));
      } else {
        const gamut::Array<uint8_t> codes = s.reasons(name, at);
        std::vector<std::string> words;
        for (const uint8_t c : codes.values) words.emplace_back(gamut::reason_word(c));
        plhs[0] = strings_out(words, codes.shape);
        if (nlhs > 1) plhs[1] = array_out(codes.values, codes.shape);
      }
    } else if (cmd == "study_mesh") {   // name or '', a struct of what is chosen
      plhs[0] = mesh_out(s, text(arg(3), "the name of the mesh"), arg(4));
    } else {
      return false;
    }
    return true;
  }

  static mxArray* mesh_out(const gamut::OpenStudy& s, const std::string& name, const mxArray* given) {
    const auto yes = [&](const char* key, bool otherwise) {
      const mxArray* v = mxGetField(given, 0, key);
      if (v != nullptr && !mxIsLogicalScalar(v)) usage(std::string(key) + " is true or false");
      return v == nullptr ? otherwise : mxIsLogicalScalarTrue(v);
    };
    for (const char* key : {"row", "rowId"}) {
      const mxArray* v = mxGetField(given, 0, key);
      if (v != nullptr && (!mxIsNumeric(v) || mxGetNumberOfElements(v) != 1)) {
        usage("a mesh is that of one row; give one position as row, or one ID as rowId");
      }
    }
    const Positions row = rows_of(s, given, "row", "rowId");
    gamut::At at;
    if (!row.all) at.row(row.at.front());
    if (const mxArray* v = mxGetField(given, 0, "shapeId")) at.shape_id(whole_number(v, "shapeId"));
    if (yes("reference", false)) at.reference();
    if (!yes("data", true)) at.without_data();
    const gamut::Mesh m = s.mesh(name, at);
    const char* fields[] = {"points", "celltypes", "cellOffsets", "cellConnectivity", "pointIds", "cellIds",
                            "name", "units", "shapeId", "pointData", "cellData", "frame", "coordinates", "from"};
    mxArray* out = mxCreateStructMatrix(1, 1, 14, fields);
    mxSetField(out, 0, "points", array_out(m.points, {m.n_points(), m.dimensions}));
    mxSetField(out, 0, "celltypes", column_out(m.celltypes));
    mxSetField(out, 0, "cellOffsets", column_out(m.cell_offsets));
    mxSetField(out, 0, "cellConnectivity", column_out(m.cell_connectivity));
    mxSetField(out, 0, "pointIds", column_out(m.point_ids));
    mxSetField(out, 0, "cellIds", column_out(m.cell_ids));
    mxSetField(out, 0, "name", mxCreateString(m.name.c_str()));
    mxSetField(out, 0, "units", mxCreateString(m.units.c_str()));
    mxSetField(out, 0, "shapeId", m.shape_id ? array_out(std::vector<int64_t>{*m.shape_id}, {}) : none());
    mxSetField(out, 0, "frame", mxCreateString(m.frame.c_str()));
    mxSetField(out, 0, "coordinates", cell_column(m.coordinates));
    std::vector<std::pair<std::string, const gamut::Data*>> along;
    for (const bool nodes : {true, false}) {
      const auto& data = nodes ? m.point_data : m.cell_data;
      mxArray* on = mxCreateStructMatrix(1, 1, 0, nullptr);
      gamut::detail::Strings names;   // in the order of the study, which the map has not
      call([&](gamut_error* e) {
        return gamut_study_mesh_data(s.handle(), m.name.c_str(), nodes ? "node" : "cell", &names.s, e);
      });
      for (const std::string& field : names.take()) {
        if (const auto values = data.find(field); values != data.end()) {
          mxSetFieldByNumber(on, 0, mxAddField(on, field.c_str()), data_out(values->second));
          if (!values->second.directions.empty()) along.emplace_back(field, &values->second);
        }
      }
      mxSetField(out, 0, nodes ? "pointData" : "cellData", on);
    }
    const char* of[] = {"name", "frame", "directions"};
    mxArray* from = mxCreateStructMatrix(1, along.size(), 3, of);
    for (std::size_t i = 0; i < along.size(); ++i) {
      mxSetField(from, i, "name", mxCreateString(along[i].first.c_str()));
      mxSetField(from, i, "frame", mxCreateString(along[i].second->frame.c_str()));
      mxSetField(from, i, "directions", cell_column(along[i].second->directions));
    }
    mxSetField(out, 0, "from", from);
    return out;
  }

  // --- writing -----------------------------------------------------------------------

  Writer& writer(const mxArray* a) {
    const auto it = writers_.find(number(a));
    if (it == writers_.end()) usage("the study is closed");
    return it->second;
  }

  bool write(const std::string& cmd, int nlhs, mxArray* plhs[], int nrhs, const mxArray* prhs[]) {
    const auto arg = [&](int i) -> const mxArray* { return i < nrhs ? prhs[i] : nullptr; };
    if (cmd == "writer_new") {   // path, format
      plhs[0] = new_handle();
      const std::string path = text(arg(1), "the path"), format = text(arg(2), "format");
      hold(plhs[0], [&](gamut_writer** w, gamut_error* e) { return gamut_writer_new(path.c_str(), format.c_str(), w, e); });
      return true;
    }
    if (cmd == "writer_stop") {   // gamut/1 keeps the runs it has, gamut/2 writes no file
      const std::uint64_t id = number(arg(1));
      drop([&](std::uint64_t x, const Writer&) { return x == id; });
      return true;
    }
    if (cmd == "writer_drop") {   // what was begun and not ended, if anything
      if (const auto w = writers_.find(number(arg(1))); w != writers_.end()) {
        gamut_writer_drop(w->second.study.get(), nullptr);
      }
      return true;
    }
    if (cmd == "writer_add_to") {   // the gateway's own file, its path, the names it declares, their extents, and which are mesh labels
      const std::string path = text(arg(2), "the path");
      const std::vector<std::string> names = texts(arg(3), "the names");
      const std::vector<int64_t> ranks = whole_numbers(arg(4), "the extents");
      const mxArray* labels = arg(5);
      if (names.size() != ranks.size() || labels == nullptr || !mxIsLogical(labels) || mxGetNumberOfElements(labels) != names.size()) {
        usage("one number of extents, and one true or false, for each name");
      }
      gamut_file* f = file_(arg(1));
      plhs[0] = new_handle();
      Writer& w = writers_.at(hold(plhs[0], [&](gamut_writer** to, gamut_error* e) {
        return gamut_writer_add_to(f, path.c_str(), to, e);
      }, number(arg(1))));
      for (std::size_t i = 0; i < names.size(); ++i) w.names[names[i]] = {static_cast<std::size_t>(ranks[i]), mxGetLogicals(labels)[i]};
      return true;
    }
    Writer& w = writer(arg(1));
    gamut_writer* h = w.study.get();
    if (cmd == "writer_set") {   // key, text
      const std::string given = text(arg(2), "the key"), key = word_in(given, given), value = text(arg(3), given);
      call([&](gamut_error* e) { return gamut_writer_set(h, key.c_str(), value.c_str(), e); });
    } else if (cmd == "writer_note") {   // key, value
      note(h, text(arg(2), "the key of a note"), arg(3));
    } else if (cmd == "writer_declare") {   // kind, name, entries
      const std::string kind = text(arg(2), "the kind"), name = text(arg(3), "a name");
      const Declared d(name, arg(4), kind == "frame");
      call([&](gamut_error* e) { return gamut_writer_declare(h, kind.c_str(), name.c_str(), d.tree.t, e); });
      w.names[name] = {d.rank, kind == "mesh_label"};
    } else if (cmd == "writer_rows") {   // how many, IDs or []
      const std::vector<int64_t> ids = is_none(arg(3)) ? std::vector<int64_t>() : whole_numbers(arg(3), "rowIds");
      const int64_t n = whole_number(arg(2), "nRows");
      if (!is_none(arg(3)) && size(ids) != n) {
        usage("nRows is " + std::to_string(n) + " and rowIds has " + std::to_string(ids.size()));
      }
      call([&](gamut_error* e) { return gamut_writer_rows(h, is_none(arg(3)) ? nullptr : address(ids), n, e); });
    } else if (cmd == "writer_start") {
      call([&](gamut_error* e) { return gamut_writer_start(h, e); });
    } else if (cmd == "writer_run") {
      add_run(w, nlhs, plhs, arg);
    } else if (cmd == "writer_begin_mesh") {
      begin_mesh(h, arg);
    } else if (cmd == "writer_shape" && arg(2) != nullptr && is_text(arg(2))) {   // why there is none
      const std::string why = text(arg(2), "the reason in place of a mesh");
      call([&](gamut_error* e) { return gamut_writer_no_shape(h, why.c_str(), e); });
    } else if (cmd == "writer_shape") {   // mesh
      const MeshIn m(arg(2), "a mesh");
      in_frame(h, "", m);
      call([&](gamut_error* e) {
        return gamut_writer_shape(h, m.in(), m.n_points(), m.dimensions(), m.points.dtype, address(m.points.bytes), m.point_ids,
                                  m.n_cells(), address(m.types), address(m.offsets), size(m.corners),
                                  address(m.corners), m.cell_ids, e);
      });
    } else if (cmd == "writer_begin_quantity") {   // name, entries, an array of the class of the values, or []
      const std::string name = text(arg(2), "the name");
      const Declared d(name, arg(3));
      const int dtype = is_none(arg(4)) || mxIsDouble(arg(4)) ? GAMUT_FLOAT64
                        : mxIsSingle(arg(4))                  ? GAMUT_FLOAT32
                                                              : GAMUT_INT64;
      call([&](gamut_error* e) { return gamut_writer_begin_quantity(h, name.c_str(), d.tree.t, dtype, e); });
      w.rank = d.rank;
    } else if (cmd == "writer_reason") {   // name, one word for all that are NaN
      reason(h, text(arg(2), "the name"), arg(3));
    } else if (cmd == "writer_part") {   // name, values, reason codes or [], whether it is all rows
      const std::string name = text(arg(2), "the name");
      const std::size_t rank = w.rank + (mxIsLogicalScalarTrue(arg(5)) ? 1 : 0);
      const Numbers v = numbers(arg(3), name, rank);
      std::vector<uint8_t> reasons;
      if (!is_none(arg(4))) {
        if (extents(arg(4)) != extents(arg(3))) usage(name + ": reasons have the size of the values");
        reasons = codes_in(arg(4), name, v.shape);
      }
      call([&](gamut_error* e) {
        return gamut_writer_part(h, v.dtype, static_cast<int>(v.shape.size()), address(v.shape), address(v.bytes),
                                 is_none(arg(4)) ? nullptr : address(reasons), e);
      });
    } else if (cmd == "writer_label") {   // name, entries, texts or whole numbers
      const std::string name = text(arg(2), "the name");
      const Declared d(name, arg(3));
      const bool words = arg(4) != nullptr && is_text(arg(4));
      const std::vector<std::string> given = words ? list_of_texts(arg(4), name) : std::vector<std::string>();
      const std::vector<int64_t> codes = words ? std::vector<int64_t>() : whole_numbers(arg(4), name);
      const std::vector<const char*> p = gamut::detail::pointers(given);
      call([&](gamut_error* e) {
        return gamut_writer_label(h, name.c_str(), d.tree.t, words ? address(p) : nullptr,
                                  words ? nullptr : address(codes),
                                  static_cast<int64_t>(words ? p.size() : codes.size()), e);
      });
    } else if (cmd == "writer_end") {
      call([&](gamut_error* e) { return gamut_writer_end(h, e); });
    } else if (cmd == "writer_move") {   // another path
      const std::string path = text(arg(2), "the path");
      call([&](gamut_error* e) { return gamut_writer_move(h, path.c_str(), e); });
    } else if (cmd == "writer_close") {   // what it remarks on; refused, it stays open
      const std::string remark = call([&](gamut_error* e) { return gamut_writer_finish(h, e); });
      const std::uint64_t id = number(arg(1));
      drop([&](std::uint64_t x, const Writer&) { return x == id; });
      plhs[0] = mxCreateString(message_out(remark).c_str());
    } else {
      return false;
    }
    return true;
  }

  // Why values are missing: one word for all that are NaN, or the codes of an array in C order.
  static void reason(gamut_writer* h, const std::string& name, const mxArray* why) {
    const std::string word = text(why, name + ": the reason");
    call([&](gamut_error* e) { return gamut_writer_reason(h, name.c_str(), word.c_str(), e); });
  }
  static std::vector<uint8_t> codes_in(const mxArray* a, const std::string& name, const std::vector<int64_t>& shape) {
    if (!mxIsUint8(a)) usage(name + ": reasons are words, or uint8 codes");
    std::vector<uint8_t> codes(mxGetNumberOfElements(a));
    const auto* p = static_cast<const uint8_t*>(mxGetData(a));
    each(shape, [&](std::size_t c, std::size_t m) { codes[c] = p[m]; });
    return codes;
  }

  static void note(gamut_writer* h, const std::string& key, const mxArray* v) {
    Tree t;
    call([&](gamut_error* e) { return gamut_tree_new(&t.t, e); });
    if (v != nullptr && (mxIsChar(v) || is_string(v))) {
      const std::string s = text(v, "the note " + key);
      call([&](gamut_error* e) { return gamut_tree_set_string(t.t, key.c_str(), s.c_str(), e); });
    } else if (v == nullptr || !mxIsNumeric(v) || mxGetNumberOfElements(v) != 1) {
      usage("the note " + key + " is text or one number");
    } else if (numbers(v, "the note " + key, 0).dtype == GAMUT_INT64) {
      const int64_t n = whole_number(v, key);
      call([&](gamut_error* e) { return gamut_tree_set_int(t.t, key.c_str(), n, e); });
    } else {
      call([&](gamut_error* e) { return gamut_tree_set_float(t.t, key.c_str(), mxGetScalar(v), e); });
    }
    call([&](gamut_error* e) { return gamut_writer_note(h, t.t, e); });
  }

  // names, their values, the meshes (a struct array of name, mesh or why there is none, and shapeId), rowId
  // or [], and where values are missing the names of results and why, for each; the ID of the row
  // and what the core remarks on.
  template <class Arg>
  void add_run(Writer& w, int nlhs, mxArray* plhs[], Arg arg) {
    gamut_writer* h = w.study.get();
    call([&](gamut_error* e) { return gamut_writer_run(h, e); });
    try {
      add_begun(w, nlhs, plhs, arg);
    } catch (...) {   // refused here, the core does not know that the run is over
      gamut_writer_drop(h, nullptr);
      throw;
    }
  }
  template <class Arg>
  void add_begun(Writer& w, int nlhs, mxArray* plhs[], Arg arg) {
    gamut_writer* h = w.study.get();
    const std::vector<std::string> names = texts(arg(2), "the names of the values");
    const std::vector<std::string> missing = is_none(arg(6)) ? std::vector<std::string>() : texts(arg(6), "the names of the reasons");
    const auto each_told = [&](const std::string& name) {   // with a code for each value
      const std::size_t i = std::find(missing.begin(), missing.end(), name) - missing.begin();
      return i < missing.size() && mxGetCell(arg(7), i) != nullptr && !is_text(mxGetCell(arg(7), i));
    };
    for (std::size_t i = 0; i < names.size(); ++i) {
      const std::string& name = names[i];
      const mxArray* v = mxGetCell(arg(3), i);
      if (v == nullptr) usage(name + " has no value");
      const auto known = w.names.find(name);
      const auto give = [&](const Numbers& n) {
        call([&](gamut_error* e) {
          return gamut_writer_value(h, name.c_str(), n.dtype, static_cast<int>(n.shape.size()), address(n.shape),
                                    address(n.bytes), e);
        });
      };
      try {
        if (is_text(v)) {
          const std::vector<std::string> one = texts(v, name);
          if (one.size() != 1) usage(name + ": a run has one category of a label, or one reason");
          call([&](gamut_error* e) { return gamut_writer_text(h, name.c_str(), one.front().c_str(), e); });
          continue;
        }
        // One NaN is a run without the result, also where that has a mesh or axes.
        const bool absent = (mxIsDouble(v) || mxIsSingle(v)) && mxGetNumberOfElements(v) == 1 && std::isnan(mxGetScalar(v)) &&
                            !each_told(name);
        give(numbers(v, name, absent || known == w.names.end() ? 0 : known->second.rank));
      } catch (const Refusal&) {
        // The core refuses a name that is not declared, whatever its value, and knows those that a frame declared.
        if (known == w.names.end()) give(unknown(shape_in(v, 0)));
        throw;
      }
    }
    for (std::size_t i = 0; i < missing.size(); ++i) {
      const std::string& name = missing[i];
      const mxArray* why = mxGetCell(arg(7), i);
      if (why != nullptr && is_text(why)) {
        reason(h, name, why);
        continue;
      }
      if (why == nullptr) usage(name + " has no reasons");
      const auto known = w.names.find(name);
      const std::vector<int64_t> shape = shape_in(why, known == w.names.end() ? 0 : known->second.rank);
      const std::vector<uint8_t> codes = codes_in(why, name, shape);
      call([&](gamut_error* e) {
        return gamut_writer_reasons(h, name.c_str(), static_cast<int>(shape.size()), address(shape), address(codes), e);
      });
    }
    const mxArray* meshes = arg(4);
    for (mwIndex i = 0; i < mxGetNumberOfElements(meshes); ++i) {
      const std::string name = text(mxGetField(meshes, i, "name"), "the name of a mesh");
      const mxArray *given = mxGetField(meshes, i, "mesh"), *shape = mxGetField(meshes, i, "shapeId");
      const int64_t id = is_none(shape) ? 0 : whole_number(shape, "shapeId");
      if (given != nullptr && is_text(given)) {   // why the run has none
        const std::string why = text(given, (name.empty() ? "mesh" : name) + ": the reason in place of a mesh");
        call([&](gamut_error* e) {
          return gamut_writer_no_mesh(h, name.c_str(), why.c_str(), is_none(shape) ? 0 : 1, id, e);
        });
        continue;
      }
      const MeshIn m(given, name.empty() ? "mesh" : name);
      in_frame(h, name, m);
      call([&](gamut_error* e) {
        return gamut_writer_mesh(h, name.c_str(), m.in(), m.n_points(), m.dimensions(), m.points.dtype,
                                 address(m.points.bytes), m.point_ids, m.n_cells(), address(m.types), address(m.offsets), size(m.corners),
                                 address(m.corners), m.cell_ids, is_none(shape) ? 0 : 1, id, e);
      });
      on_mesh(w, name, "node", m.point_data, m.from);
      on_mesh(w, name, "cell", m.cell_data, m.from);
    }
    const mxArray* row = arg(5);
    const int64_t row_id = is_none(row) ? 0 : whole_number(row, "rowId");
    int64_t got = 0;
    const int numbered = is_none(row) ? 0 : 1;
    const std::string remark = call([&](gamut_error* e) { return gamut_writer_add(h, numbered, row_id, &got, e); });
    plhs[0] = array_out(std::vector<int64_t>{got}, {});
    if (nlhs > 1) plhs[1] = mxCreateString(message_out(remark).c_str());
  }
  static Numbers unknown(std::vector<int64_t> shape) {
    Numbers n;
    n.shape = std::move(shape);
    std::size_t count = 1;
    for (const int64_t d : n.shape) count *= static_cast<std::size_t>(d);
    n.bytes.resize(8 * count);
    return n;
  }
  static Numbers whole(const std::vector<int64_t>& v) {
    Numbers n;
    n.dtype = GAMUT_INT64;
    n.shape = {size(v)};
    n.bytes.resize(v.size() * 8);
    if (!v.empty()) std::memcpy(n.bytes.data(), v.data(), n.bytes.size());
    return n;
  }
  // Has the core compare the frame that a mesh, or a value on it, came with and the declared one.
  static void in_frame(gamut_writer* h, const std::string& mesh, const MeshIn& m) {
    if (!m.frame.empty()) in_frame(h, mesh, nullptr, nullptr, m.frame, m.coordinates);
  }
  static void in_frame(gamut_writer* h, const std::string& mesh, const char* where, const char* name,
                       const std::string& frame, const std::vector<std::string>& directions) {
    const std::vector<const char*> p = gamut::detail::pointers(directions);
    call([&](gamut_error* e) {
      return gamut_writer_mesh_frame(h, mesh.c_str(), where, name, frame.empty() ? nullptr : frame.c_str(), address(p),
                                     static_cast<int64_t>(p.size()), e);
    });
  }
  static void on_mesh(Writer& w, const std::string& mesh, const char* where, const mxArray* data, const mxArray* from) {
    if (!mxIsStruct(data) || mxGetNumberOfElements(data) != 1) {
      usage("pointData and cellData are one struct each, with an array for each name");
    }
    for (int i = 0; i < mxGetNumberOfFields(data); ++i) {
      const std::string name = mxGetFieldNameByNumber(data, i);
      const mxArray* v = mxGetFieldByNumber(data, 0, i);
      if (v == nullptr) usage(name + " has no value");
      for (mwIndex k = 0; mxIsStruct(from) && k < mxGetNumberOfElements(from); ++k) {
        if (text(mxGetField(from, k, "name"), "a name") != name) continue;
        try {
          in_frame(w.study.get(), mesh, where, name.c_str(), text(mxGetField(from, k, "frame"), "a frame"),
                   texts(mxGetField(from, k, "directions"), "the directions"));
        } catch (const gamut::Error& e) {
          // An array that is put in the place of one with the same numbers cannot be told from it.
          throw gamut::Error("", std::string(e.what()) + ". If you have converted it and its numbers are still the same, take it off "
                                       "the mesh with rmfield and put it on again");
        }
      }
      const auto known = w.names.find(name);
      if (known != w.names.end() && is_text(v)) {
        const std::vector<std::string> all = list_of_texts(v, name);
        const std::vector<const char*> p = gamut::detail::pointers(all);
        call([&](gamut_error* e) {
          return gamut_writer_mesh_texts(w.study.get(), mesh.c_str(), where, name.c_str(), address(p),
                                         static_cast<int64_t>(p.size()), e);
        });
        continue;
      }
      // One that is not declared is only named, for the core to say that it is left out.
      const Numbers n = known == w.names.end()     ? unknown({1})
                        : known->second.mesh_label ? whole(whole_numbers(v, name))
                                                   : numbers(v, name, std::max<std::size_t>(known->second.rank, 1));
      call([&](gamut_error* e) {
        return gamut_writer_mesh_data(w.study.get(), mesh.c_str(), where, name.c_str(), nullptr, n.dtype,
                                      static_cast<int>(n.shape.size()), address(n.shape), address(n.bytes), e);
      });
    }
  }

  // name, entries, coordinates per point, how many shapes, their IDs, the shape of each
  // row, the points and the cells of each, each [] where it is not given, and the
  // entries of all connectivity.
  template <class Arg>
  static void begin_mesh(gamut_writer* h, Arg arg) {
    const std::string name = text(arg(2), "the name");
    const Declared d(name, arg(3));
    const int64_t n = whole_number(arg(5), "the number of shapes");
    std::array<std::vector<int64_t>, 4> lists;
    std::array<const int64_t*, 4> given{};
    const char* what[] = {"shapeIds", "shapeOfRow", "counts", "counts"};
    for (std::size_t k = 0; k < 4; ++k) {
      const mxArray* a = arg(static_cast<int>(6 + k));
      if (is_none(a)) continue;
      lists[k] = whole_numbers(a, name + ": " + what[k]);
      given[k] = address(lists[k]);
      if (k != 1 && size(lists[k]) != n) {
        usage(name + ": " + what[k] + " has " + std::to_string(lists[k].size()) + " for " + std::to_string(n) + " shapes");
      }
    }
    const auto dimensions = static_cast<int>(whole_number(arg(4), "the coordinates"));
    const int64_t n_corners = whole_number(arg(10), name + ": counts");
    call([&](gamut_error* e) {
      return gamut_writer_begin_mesh(h, name.c_str(), d.tree.t, dimensions, n, given[0], given[1], size(lists[1]), given[2],
                                     given[3], n_corners, e);
    });
  }
};

}  // namespace study_calls

#endif  // GAMUT_MATLAB_STUDY_CALLS_HPP
