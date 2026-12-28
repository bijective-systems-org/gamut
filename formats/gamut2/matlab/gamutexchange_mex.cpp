// The MATLAB gateway to gamut/2 (formats/gamut2/SPEC.md): one MEX
// function dispatching on a command name to the C++ interface of
// <gamut/exchange.hpp>.  It links the same core as gamut_mex, from the same
// folder.
//
// Each study, contract and request MATLAB holds is owned here, in a
// registry keyed by a number never reused while the gateway is loaded, so a
// released or forged handle finds nothing rather than being dereferenced.  A
// reload numbers from 1 again: the MATLAB classes neither save a number nor
// keep one past its release.  A contract's layout and a request's inputs are
// reached through their owner's handle.  Every failure
// becomes a MATLAB error gamutexchange:<rule>, raised once every C++ object
// of the call is gone; what this gateway refuses itself is
// gamutexchange:usage.
//
// Arrays cross in their exact class: values double, single or int64,
// reason codes and cell types uint8, IDs, selectors and offsets int64, row- and
// mesh-label codes int32 or int64, the width stored.  Values and points are checked against
// the shape required before they are packed from MATLAB's column-major order to
// C order: an extent MATLAB leaves off at the end is 1, and nothing else is
// reshaped, transposed or converted.  The gateway computes nothing.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <map>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include <gamut/exchange.hpp>

#include "mex.h"

namespace {

namespace gx = gamut::exchange;

using Object = std::variant<gx::Study, gx::Contract, gx::Request>;

std::map<std::uint64_t, Object> g_objects;
std::uint64_t g_last = 0;

// An error for MATLAB, thrown so the stack unwinds and every object below
// releases what it holds; mexFunction reports it once nothing is left to
// release (mexErrMsgIdAndTxt itself leaves without running destructors).
struct Refusal {
  std::string id, message;
};

[[noreturn]] void usage(const std::string& why) { throw Refusal{"gamutexchange:usage", why}; }

void release_all() { g_objects.clear(); }

// --- handles -------------------------------------------------------------------

// The output is made before the object, so a MATLAB allocation failure, which
// leaves the MEX function at once, cannot strand one.
mxArray* new_handle() { return mxCreateNumericMatrix(1, 1, mxUINT64_CLASS, mxREAL); }

// Live objects keep the gateway loaded, so clear mex cannot orphan them.
mxArray* hold(mxArray* out, Object object) {
  const std::uint64_t id = g_last + 1;
  g_objects.emplace(id, std::move(object));
  g_last = id;
  if (g_objects.size() == 1) mexLock();
  *static_cast<std::uint64_t*>(mxGetData(out)) = id;
  return out;
}

Object& object(const mxArray* a) {
  if (a == nullptr || !mxIsUint64(a) || mxGetNumberOfElements(a) != 1) {
    usage("not an exchange handle, or one already released");
  }
  const auto it = g_objects.find(*static_cast<const std::uint64_t*>(mxGetData(a)));
  if (it == g_objects.end()) usage("the object was released, or the handle is not one this gateway made");
  return it->second;
}

template <class T>
T& owned(const mxArray* a, const char* what) {
  T* p = std::get_if<T>(&object(a));
  if (p == nullptr) usage(std::string("the handle is not a ") + what);
  return *p;
}

// Any study to read: one MATLAB holds, a contract's layout or a request's
// inputs, valid while its owner is held.
gx::StudyView study_view(const mxArray* a) {
  Object& o = object(a);
  if (auto* s = std::get_if<gx::Study>(&o)) return *s;
  if (auto* c = std::get_if<gx::Contract>(&o)) return c->layout();
  return std::get<gx::Request>(o).inputs();
}

gx::Study& builder(const mxArray* a) {
  if (auto* s = std::get_if<gx::Study>(&object(a))) return *s;
  usage("a contract's layout and a request's inputs are read-only");
}

// --- text ----------------------------------------------------------------------

// Only the literal empty shape signals absence. A zero-length selection
// can retain other dimensions and must still pass the argument's checks.
bool empty_matrix(const mxArray* a) {
  return mxGetNumberOfDimensions(a) == 2 && mxGetM(a) == 0 && mxGetN(a) == 0;
}

bool is_none(const mxArray* a) {
  return a == nullptr || (mxIsDouble(a) && !mxIsComplex(a) && !mxIsSparse(a) && empty_matrix(a));
}

std::string text(const mxArray* a, const std::string& what) {
  if (a == nullptr) usage(what + " is missing");
  if (mxIsClass(a, "string")) {   // a string scalar, as a char row
    if (mxGetNumberOfElements(a) != 1) usage(what + " must be one string");
    mxArray* in = const_cast<mxArray*>(a);
    mxArray* c = nullptr;
    if (mexCallMATLABWithTrap(1, &c, 1, &in, "char") != nullptr) usage(what + " must be text");
    const std::string out = text(c, what);
    mxDestroyArray(c);
    return out;
  }
  if (!mxIsChar(a)) usage(what + " must be text");
  if (mxIsEmpty(a)) return std::string();
  if (mxGetNumberOfDimensions(a) != 2 || mxGetM(a) != 1) usage(what + " must be one row of text");
  // C reads up to the first NUL, so text holding one would arrive cut short.
  const mxChar* chars = mxGetChars(a);
  for (size_t i = 0, n = mxGetNumberOfElements(a); i < n; ++i) {
    if (chars[i] == 0) usage(what + " contains a NUL character");
  }
  char* s = mxArrayToUTF8String(a);
  if (s == nullptr) usage(what + " is not valid text");
  const std::string out(s);
  mxFree(s);
  return out;
}

// [] for none.
std::optional<std::string> text_or_none(const mxArray* a, const std::string& what) {
  if (is_none(a)) return std::nullopt;
  return text(a, what);
}

// Names as a cell array or string array, one char row for one name, [] or
// {} for none.
std::vector<std::string> texts(const mxArray* a, const std::string& what) {
  std::vector<std::string> out;
  if (is_none(a)) return out;
  if (mxIsChar(a)) {
    out.push_back(text(a, what));
    return out;
  }
  if (mxIsClass(a, "string")) {
    mxArray* in = const_cast<mxArray*>(a);
    mxArray* cells = nullptr;
    mxArray* none = nullptr;
    if (mexCallMATLABWithTrap(1, &none, 1, &in, "ismissing") != nullptr) usage(what + " must be text");
    const mxLogical* gone = mxGetLogicals(none);
    const bool any = std::any_of(gone, gone + mxGetNumberOfElements(none), [](mxLogical x) { return x; });
    mxDestroyArray(none);
    if (any) usage(what + " holds missing, which is no text");
    if (mexCallMATLABWithTrap(1, &cells, 1, &in, "cellstr") != nullptr) usage(what + " must be text");
    for (size_t i = 0, n = mxGetNumberOfElements(cells); i < n; ++i) out.push_back(text(mxGetCell(cells, i), what));
    mxDestroyArray(cells);
    return out;
  }
  if (!mxIsCell(a)) usage(what + " must be a cell array or string array of text");
  for (size_t i = 0, n = mxGetNumberOfElements(a); i < n; ++i) out.push_back(text(mxGetCell(a, i), what));
  return out;
}

// (result, output key) pairs: an n x 2 cell array, one pair per row.
std::vector<std::pair<std::string, std::string>> pairs(const mxArray* a, const std::string& what) {
  std::vector<std::pair<std::string, std::string>> out;
  if (is_none(a) || (mxIsCell(a) && empty_matrix(a))) return out;
  if (!mxIsCell(a) || mxGetNumberOfDimensions(a) != 2 || mxGetN(a) != 2) {
    usage(what + " must be an n x 2 cell array of result and output key");
  }
  const size_t m = mxGetM(a);
  for (size_t i = 0; i < m; ++i) out.emplace_back(text(mxGetCell(a, i), what), text(mxGetCell(a, i + m), what));
  return out;
}

// --- numbers -------------------------------------------------------------------

// A row or column vector, one axis.  A 0 x n or n x 0 matrix is not one: its
// extents are kept or refused, never collapsed.
bool is_vector(const mxArray* a) {
  return mxGetNumberOfDimensions(a) == 2 && (mxGetM(a) == 1 || mxGetN(a) == 1);
}

// A list, which has no orientation: a vector, or [] for an empty one.
bool is_list(const mxArray* a) {
  return is_vector(a) || (mxGetNumberOfDimensions(a) == 2 && mxGetM(a) == 0 && mxGetN(a) == 0);
}

// IDs exactly: a double cannot hold every int64 above 2^53.
std::vector<int64_t> ids(const mxArray* a, const std::string& what) {
  if (a == nullptr || !mxIsInt64(a) || mxIsComplex(a)) {
    usage(what + " must be int64; a double cannot hold every ID exactly");
  }
  if (!is_list(a)) usage(what + " must be a vector, or [] for none");
  const auto* p = static_cast<const int64_t*>(mxGetData(a));
  const size_t n = mxGetNumberOfElements(a);
  return n ? std::vector<int64_t>(p, p + n) : std::vector<int64_t>();
}

// One whole number: int64, or a double small enough to hold it exactly.
int64_t whole(const mxArray* a, const std::string& what) {
  if (a != nullptr && mxGetNumberOfElements(a) == 1 && !mxIsComplex(a)) {
    if (mxIsInt64(a)) return *static_cast<const int64_t*>(mxGetData(a));
    if (mxIsDouble(a)) {
      const double x = mxGetScalar(a);
      if (x == std::floor(x) && std::fabs(x) <= 9007199254740992.0) return static_cast<int64_t>(x);
    }
  }
  usage(what + " must be one whole number, int64 or a double of magnitude at most 2^53");
}

std::optional<int64_t> whole_or_none(const mxArray* a, const std::string& what) {
  if (is_none(a)) return std::nullopt;
  return whole(a, what);
}

std::vector<double> doubles(const mxArray* a, const std::string& what) {
  if (a == nullptr || !mxIsDouble(a) || mxIsComplex(a) || !is_list(a)) usage(what + " must be a real double vector");
  const double* p = mxGetPr(a);
  const size_t n = mxGetNumberOfElements(a);
  return n ? std::vector<double>(p, p + n) : std::vector<double>();
}

// GAMUT_FLOAT64, _FLOAT32 or _INT64 for a full real double, single or int64
// array; 0 for any other.
int dtype_of(const mxArray* a) {
  if (mxIsComplex(a) || mxIsSparse(a)) return 0;
  switch (mxGetClassID(a)) {
    case mxDOUBLE_CLASS: return GAMUT_FLOAT64;
    case mxSINGLE_CLASS: return GAMUT_FLOAT32;
    case mxINT64_CLASS: return GAMUT_INT64;
    default: return 0;
  }
}

const char* class_name(int dtype) {
  switch (dtype) {
    case GAMUT_FLOAT64: return "double";
    case GAMUT_FLOAT32: return "single";
    case GAMUT_INT64: return "int64";
    default: return "unknown";
  }
}

template <class T> mxClassID class_id();
template <> mxClassID class_id<double>() { return mxDOUBLE_CLASS; }
template <> mxClassID class_id<float>() { return mxSINGLE_CLASS; }
template <> mxClassID class_id<int64_t>() { return mxINT64_CLASS; }
template <> mxClassID class_id<int32_t>() { return mxINT32_CLASS; }
template <> mxClassID class_id<uint8_t>() { return mxUINT8_CLASS; }

// A list of class T exactly; `classes` names what is taken.
template <class T>
std::vector<T> list(const mxArray* a, const std::string& what, const std::string& classes) {
  if (a == nullptr || mxGetClassID(a) != class_id<T>() || mxIsComplex(a)) usage(what + " must be " + classes);
  if (!is_list(a)) usage(what + " must be a vector, or [] for none");
  const auto* p = static_cast<const T*>(mxGetData(a));
  const size_t n = mxGetNumberOfElements(a);
  return n ? std::vector<T>(p, p + n) : std::vector<T>();
}

// Calls f with a value of the C type of a quantity's element type.
template <class F>
auto by_dtype(int dtype, const std::string& what, F&& f) {
  switch (dtype) {
    case GAMUT_FLOAT64: return f(double());
    case GAMUT_FLOAT32: return f(float());
    case GAMUT_INT64: return f(int64_t());
    default: usage(what + " must be double, single or int64");
  }
}

// --- shapes --------------------------------------------------------------------

const char* const kRoles[] = {"", "row", "sites", "axis", "samples", "cells", "cell_samples"};

const char* role_name(int role) { return role >= 1 && role <= 6 ? kRoles[role] : "unknown"; }

int role_code(const std::string& name, const std::string& what) {
  for (int r = 1; r <= 6; ++r) {
    if (name == kRoles[r]) return r;
  }
  usage(what + ": a dimension's role is row, sites, axis, samples, cells or cell_samples");
}

std::vector<int64_t> extents(const mxArray* a) {
  const mwSize* d = mxGetDimensions(a);
  return std::vector<int64_t>(d, d + mxGetNumberOfDimensions(a));
}

// Whether a MATLAB array has, one by one, the extents `shape` lists in C
// order; an extent MATLAB leaves off at the end is 1.
bool fits(const mxArray* a, const std::vector<int64_t>& shape) {
  const std::vector<int64_t> have = extents(a);
  for (size_t k = 0; k < std::max(have.size(), shape.size()); ++k) {
    if ((k < have.size() ? have[k] : 1) != (k < shape.size() ? shape[k] : 1)) return false;
  }
  return true;
}

// A size as MATLAB writes it, "2x3x4".
std::string shown(std::vector<int64_t> shape) {
  while (shape.size() < 2) shape.push_back(1);
  std::string out;
  for (size_t k = 0; k < shape.size(); ++k) out += (k ? "x" : "") + std::to_string(shape[k]);
  return out;
}

// The C-order shape of points, a real double array of the extents `lead`
// (sites, or instances and sites) then one per coordinate.  The flat points
// cannot show their arrangement, so it is checked here.
std::vector<int64_t> point_shape(const mxArray* p, std::vector<int64_t> lead, const std::string& what) {
  std::string want;
  for (const int64_t d : lead) want += std::to_string(d) + "x";
  const std::string required = want + "D (" + (lead.size() > 1 ? "instances x " : "") +
                               "sites x coordinates) required; nothing is reshaped or transposed";
  if (p == nullptr || dtype_of(p) != GAMUT_FLOAT64) usage(what + ": points must be real double, " + required);
  const std::vector<int64_t> have = extents(p);
  const size_t rank = lead.size() + 1;
  bool ok = have.size() <= rank;
  for (size_t k = 0; ok && k < lead.size(); ++k) ok = (k < have.size() ? have[k] : 1) == lead[k];
  if (!ok) usage(what + ": points of size " + shown(have) + " given, " + required);
  lead.push_back(have.size() == rank ? have.back() : 1);
  return lead;
}

// visit(c, m) for each element of an array of extents `shape`: c is its
// offset in C order, the last dimension fastest, and m its offset in
// MATLAB's column-major order, the first fastest.
template <class F>
void each(const std::vector<int64_t>& shape, F&& visit) {
  size_t total = 1;
  for (const int64_t d : shape) total *= static_cast<size_t>(d);
  const size_t rank = shape.size();
  std::vector<size_t> stride(rank, 1), index(rank, 0);
  for (size_t k = 1; k < rank; ++k) stride[k] = stride[k - 1] * static_cast<size_t>(shape[k - 1]);
  size_t m = 0;
  for (size_t c = 0; c < total; ++c) {
    visit(c, m);
    for (size_t k = rank; k-- > 0;) {
      if (++index[k] < static_cast<size_t>(shape[k])) {
        m += stride[k];
        break;
      }
      m -= stride[k] * (index[k] - 1);
      index[k] = 0;
    }
  }
}

// A MATLAB array of class T that fits `shape`, in C order.
template <class T>
std::vector<T> c_order(const mxArray* a, const std::vector<int64_t>& shape) {
  std::vector<T> out(mxGetNumberOfElements(a));
  const T* src = static_cast<const T*>(mxGetData(a));
  each(shape, [&](size_t c, size_t m) { out[c] = src[m]; });
  return out;
}

// Values in C order as a MATLAB array of the same extents: one axis is a
// column, none a scalar.
template <class T>
mxArray* matlab_array(const std::vector<T>& values, const std::vector<int64_t>& shape) {
  std::vector<mwSize> dims(shape.begin(), shape.end());
  while (dims.size() < 2) dims.push_back(1);
  mxArray* out = mxCreateNumericArray(dims.size(), dims.data(), class_id<T>(), mxREAL);
  T* dst = static_cast<T*>(mxGetData(out));
  each(shape, [&](size_t c, size_t m) { dst[m] = values[c]; });
  return out;
}

mxArray* none() { return mxCreateDoubleMatrix(0, 0, mxREAL); }

mxArray* int64_scalar(int64_t x) { return matlab_array(std::vector<int64_t>{x}, {}); }

mxArray* int64_column(const std::vector<int64_t>& v) {
  return matlab_array(v, {static_cast<int64_t>(v.size())});
}

mxArray* cell_column(const std::vector<std::string>& v) {
  mxArray* out = mxCreateCellMatrix(v.size(), 1);
  for (size_t i = 0; i < v.size(); ++i) mxSetCell(out, i, mxCreateString(v[i].c_str()));
  return out;
}

// A MATLAB size row: at least two extents.
mxArray* size_row(std::vector<int64_t> shape) {
  while (shape.size() < 2) shape.push_back(1);
  mxArray* out = mxCreateDoubleMatrix(1, shape.size(), mxREAL);
  for (size_t k = 0; k < shape.size(); ++k) mxGetPr(out)[k] = static_cast<double>(shape[k]);
  return out;
}

// --- structs -------------------------------------------------------------------

const mxArray* field(const mxArray* s, size_t i, const char* name, const std::string& what) {
  const mxArray* f = mxGetField(s, i, name);
  if (f == nullptr) usage(what + " needs the field " + name);
  return f;
}

mxArray* dimensions_out(const std::vector<gx::Dimension>& dims) {
  const char* fields[] = {"role", "name", "extent"};
  mxArray* out = mxCreateStructMatrix(1, dims.size(), 3, fields);
  for (size_t k = 0; k < dims.size(); ++k) {
    mxSetField(out, k, "role", mxCreateString(role_name(dims[k].role)));
    mxSetField(out, k, "name", mxCreateString(dims[k].name.c_str()));
    mxSetField(out, k, "extent", mxCreateDoubleScalar(static_cast<double>(dims[k].extent)));
  }
  return out;
}

std::vector<gx::Dimension> dimensions_in(const mxArray* a, const std::string& what) {
  if (a == nullptr || !mxIsStruct(a)) usage(what + ": dimensions must be a struct array of role, name and extent");
  std::vector<gx::Dimension> out;
  for (size_t k = 0, n = mxGetNumberOfElements(a); k < n; ++k) {
    gx::Dimension d;
    d.role = role_code(text(field(a, k, "role", what), what + " dimension role"), what);
    d.name = text(field(a, k, "name", what), what + " dimension name");
    d.extent = whole(field(a, k, "extent", what), what + " dimension extent");
    out.push_back(std::move(d));
  }
  return out;
}

mxArray* identity_out(const gx::Identity& id) {
  const char* fields[] = {"fileId", "revision"};
  mxArray* out = mxCreateStructMatrix(1, 1, 2, fields);
  mxSetField(out, 0, "fileId", mxCreateString(id.file_id.c_str()));
  mxSetField(out, 0, "revision", int64_scalar(id.revision));
  return out;
}

mxArray* pairs_out(const std::vector<std::pair<std::string, std::string>>& v) {
  mxArray* out = mxCreateCellMatrix(v.size(), 2);
  for (size_t i = 0; i < v.size(); ++i) {
    mxSetCell(out, i, mxCreateString(v[i].first.c_str()));
    mxSetCell(out, i + v.size(), mxCreateString(v[i].second.c_str()));
  }
  return out;
}

// Keyed notes: an n x 2 cell array of key and value, one note per row, the
// value text (possibly empty), one int64 or one double, kept in its class.
// The map cannot hold a key twice, so a repeated key is refused, not dropped.
std::map<std::string, gx::Note> notes_in(const mxArray* a) {
  std::map<std::string, gx::Note> out;
  if (a != nullptr && mxIsCell(a) && empty_matrix(a)) return out;
  if (a == nullptr || !mxIsCell(a) || mxGetNumberOfDimensions(a) != 2 || mxGetN(a) != 2) {
    usage("notes must be an n x 2 cell array of key and value");
  }
  const size_t m = mxGetM(a);
  for (size_t i = 0; i < m; ++i) {
    const std::string key = text(mxGetCell(a, i), "a note's key");
    const mxArray* v = mxGetCell(a, i + m);
    const int dtype = v != nullptr && mxGetNumberOfElements(v) == 1 ? dtype_of(v) : 0;
    gx::Note note;
    if (v != nullptr && (mxIsChar(v) || mxIsClass(v, "string"))) {
      note = text(v, key);
    } else if (dtype == GAMUT_INT64) {
      note = *static_cast<const int64_t*>(mxGetData(v));
    } else if (dtype == GAMUT_FLOAT64) {
      note = mxGetScalar(v);
    } else {
      usage(key + ": a note's value is text, one int64 or one double");
    }
    if (!out.emplace(key, std::move(note)).second) usage("the note " + key + " is given twice");
  }
  return out;
}

// Notes as notes_in takes them, in byte order of the keys.
mxArray* notes_out(const std::map<std::string, gx::Note>& notes) {
  mxArray* out = mxCreateCellMatrix(notes.size(), 2);
  size_t i = 0;
  for (const auto& [key, value] : notes) {
    mxSetCell(out, i, mxCreateString(key.c_str()));
    mxSetCell(out, i + notes.size(), std::visit([](const auto& v) {
      using V = std::decay_t<decltype(v)>;
      if constexpr (std::is_same_v<V, std::string>) {
        return mxCreateString(v.c_str());
      } else if constexpr (std::is_same_v<V, int64_t>) {
        return int64_scalar(v);
      } else {
        return mxCreateDoubleScalar(v);
      }
    }, value));
    ++i;
  }
  return out;
}

mxArray* operations_out(const std::vector<gx::Operation>& ops) {
  const char* fields[] = {"name", "type", "inputs", "results", "repr"};
  mxArray* out = mxCreateStructMatrix(1, ops.size(), 5, fields);
  for (size_t k = 0; k < ops.size(); ++k) {
    mxSetField(out, k, "name", mxCreateString(ops[k].name.c_str()));
    mxSetField(out, k, "type", mxCreateString(ops[k].type.c_str()));
    mxSetField(out, k, "inputs", cell_column(ops[k].inputs));
    mxSetField(out, k, "results", pairs_out(ops[k].results));
    mxSetField(out, k, "repr", mxCreateString(ops[k].repr.value_or("").c_str()));
  }
  return out;
}

// The options of a call: a scalar struct with any of forReader, compression,
// shuffle, check, memory and strict, or [] for none; a field [] is not set.
gx::Options options_in(const mxArray* a) {
  gx::Options out;
  if (is_none(a)) return out;
  if (!mxIsStruct(a) || mxGetNumberOfElements(a) != 1) usage("the options must be name-value pairs");
  for (int i = 0, n = mxGetNumberOfFields(a); i < n; ++i) {
    const std::string name = mxGetFieldNameByNumber(a, i);
    const mxArray* v = mxGetFieldByNumber(a, 0, i);
    if (is_none(v)) continue;
    const auto yes = [&] {
      if (!mxIsLogicalScalar(v)) usage(name + " is true or false");
      return mxIsLogicalScalarTrue(v);
    };
    if (name == "forReader") {
      out.for_reader = text(v, name);
    } else if (name == "compression") {
      out.compression = static_cast<int>(std::min<int64_t>(std::max<int64_t>(whole(v, name), -1), 99));
    } else if (name == "shuffle") {
      out.shuffle = yes();
    } else if (name == "check") {
      out.check = text(v, name);
    } else if (name == "memory") {
      out.memory = whole(v, name);
    } else if (name == "strict") {
      out.strict = yes();
    } else if (name == "use_model_constants") {
      out.use_model_constants = yes();
    } else {
      usage("\"" + name + "\" is not an option of this call");
    }
  }
  return out;
}

// Spans: an n x 2 cell array of a dimension's name and its positions, a
// one-based range such as 5:9, or [] for none.
std::vector<gx::Span> spans_in(const mxArray* a) {
  std::vector<gx::Span> out;
  if (is_none(a) || (mxIsCell(a) && empty_matrix(a))) return out;
  if (!mxIsCell(a) || mxGetNumberOfDimensions(a) != 2 || mxGetN(a) != 2) {
    usage("spans must be an n x 2 cell array of a dimension's name and its positions");
  }
  const size_t m = mxGetM(a);
  for (size_t i = 0; i < m; ++i) {
    const std::string name = text(mxGetCell(a, i), "a span's dimension");
    const mxArray* v = mxGetCell(a, i + m);
    const std::string what = "the span of " + name + " must be a range of positions from 1, such as 5:9";
    if (v == nullptr || !(mxIsDouble(v) || mxIsInt64(v)) || mxIsComplex(v)) usage(what);
    const size_t n = mxGetNumberOfElements(v);
    if (n > 0 && !is_vector(v)) usage(what);
    const auto at = [&](size_t k) {
      if (mxIsInt64(v)) return *(static_cast<const int64_t*>(mxGetData(v)) + k);
      const double x = mxGetPr(v)[k];
      if (!(x == std::floor(x) && std::fabs(x) <= 9007199254740992.0)) usage(what);
      return static_cast<int64_t>(x);
    };
    if (n > 0 && at(0) < 1) usage(what);
    for (size_t k = 1; k < n; ++k) {
      if (at(k) != at(0) + static_cast<int64_t>(k)) usage(what);
    }
    out.push_back({name, n > 0 ? at(0) - 1 : 0, static_cast<int64_t>(n)});
  }
  return out;
}

// --- operation data ------------------------------------------------------------

void array_in(gx::Numbers& t, const std::string& key, const mxArray* v) {
  const std::vector<int64_t> shape =
      is_vector(v) ? std::vector<int64_t>{static_cast<int64_t>(mxGetNumberOfElements(v))} : extents(v);
  switch (mxGetClassID(v)) {
    case mxDOUBLE_CLASS: t.set_array(key, shape, c_order<double>(v, shape)); break;
    case mxINT64_CLASS: t.set_array(key, shape, c_order<int64_t>(v, shape)); break;
    case mxINT32_CLASS: t.set_array(key, shape, c_order<int32_t>(v, shape)); break;
    case mxUINT8_CLASS: t.set_array(key, shape, c_order<uint8_t>(v, shape)); break;
    case mxLOGICAL_CLASS: {   // stored as int8 booleans
      std::vector<int8_t> b(mxGetNumberOfElements(v));
      const mxLogical* p = mxGetLogicals(v);
      each(shape, [&](size_t c, size_t m) { b[c] = p[m] ? 1 : 0; });
      t.set_array(key, shape, b);
      break;
    }
    default: usage(key + ": an array of operation data is double, int64, int32, uint8 or logical");
  }
}

// A string or missing object does not say how many it holds through the C interface.
bool is_scalar_string(const mxArray* v) {
  mxArray* in = const_cast<mxArray*>(v);
  mxArray* n = nullptr;
  if (mexCallMATLABWithTrap(1, &n, 1, &in, "numel") != nullptr) return false;
  const bool one = mxGetScalar(n) == 1;
  mxDestroyArray(n);
  return one;
}

// A scalar struct as an operation's data: a struct is a dictionary, text a
// string, a cell array or a string array a list of strings, missing a null, one double, int64 or logical a number of that kind, and any other
// array keeps its class, a row or column vector as one axis and any other
// array, empty or not, in its extents.
void fill(gx::Numbers& t, const std::string& prefix, const mxArray* s) {
  if (!mxIsStruct(s) || mxGetNumberOfElements(s) != 1) {
    usage((prefix.empty() ? std::string("numbers") : prefix) + " must be a scalar struct");
  }
  for (int i = 0, n = mxGetNumberOfFields(s); i < n; ++i) {
    const std::string name = mxGetFieldNameByNumber(s, i);
    const std::string key = prefix.empty() ? name : prefix + "/" + name;
    const mxArray* v = mxGetFieldByNumber(s, 0, i);
    if (v == nullptr) usage(key + " has no value");
    if (mxIsStruct(v)) {
      t.set_dict(key);
      fill(t, key, v);
    } else if (mxIsClass(v, "missing")) {
      if (!is_scalar_string(v)) usage(key + " is an array of missing; one missing is a null");
      t.set_null(key);
    } else if (mxIsCell(v) || (mxIsClass(v, "string") && !is_scalar_string(v))) {
      t.set_strings(key, texts(v, key));
    } else if (mxIsChar(v) || mxIsClass(v, "string")) {
      t.set_string(key, text(v, key));
    } else if (mxIsComplex(v) || mxIsSparse(v)) {
      usage(key + " must be real and full");
    } else if (mxGetNumberOfElements(v) == 1 && mxIsDouble(v)) {
      t.set_float(key, mxGetScalar(v));
    } else if (mxGetNumberOfElements(v) == 1 && mxIsInt64(v)) {
      t.set_int(key, *static_cast<const int64_t*>(mxGetData(v)));
    } else if (mxGetNumberOfElements(v) == 1 && mxIsLogical(v)) {
      t.set_bool(key, mxIsLogicalScalarTrue(v));
    } else {
      array_in(t, key, v);
    }
  }
}

mxArray* numbers_out(const gx::NumbersView& t, const std::string& prefix);

template <class T>
mxArray* tree_array(const gx::NumbersView& t, const std::string& key) {
  const gamut::Array<T> a = t.get_array<T>(key);
  return matlab_array(a.values, a.shape);
}

mxArray* number_out(const gx::NumbersView& t, const std::string& key) {
  switch (t.kind(key)) {
    case GAMUT_TREE_INT: return int64_scalar(t.get_int(key));
    case GAMUT_TREE_BOOL: return mxCreateLogicalScalar(t.get_bool(key));
    case GAMUT_TREE_FLOAT: return mxCreateDoubleScalar(t.get_float(key));
    case GAMUT_TREE_STRING: return mxCreateString(t.get_string(key).c_str());
    case GAMUT_TREE_STRINGS: return cell_column(t.get_strings(key));
    case GAMUT_TREE_NULL: {   // [] is an array
      mxArray* none = nullptr;
      if (mexCallMATLABWithTrap(1, &none, 0, nullptr, "missing") != nullptr) usage(key + ": no value for null");
      return none;
    }
    case GAMUT_TREE_DICT: return numbers_out(t, key);
    case GAMUT_TREE_NUMBERS: break;
    default: usage(key + " holds a kind of value this interface does not read");
  }
  int dtype = 0, rank = 0;
  int64_t shape[32] = {};
  gamut_error e{};
  if (gamut_tree_array_info(t.handle(), key.c_str(), &dtype, &rank, shape, 32, &e) != 0) throw gamut::Error(e);
  switch (dtype) {
    case GAMUT_FLOAT64: return tree_array<double>(t, key);
    case GAMUT_INT64: return tree_array<int64_t>(t, key);
    case GAMUT_INT32: return tree_array<int32_t>(t, key);
    case GAMUT_UINT8: return tree_array<uint8_t>(t, key);
    case GAMUT_INT8: {   // booleans
      const gamut::Array<int8_t> a = t.get_array<int8_t>(key);
      std::vector<mwSize> dims(a.shape.begin(), a.shape.end());
      while (dims.size() < 2) dims.push_back(1);
      mxArray* out = mxCreateLogicalArray(dims.size(), dims.data());
      mxLogical* dst = mxGetLogicals(out);
      each(a.shape, [&](size_t c, size_t m) { dst[m] = a.values[c] != 0; });
      return out;
    }
    default: usage(key + " holds an array of a type this interface does not read");
  }
}

bool is_field_name(const std::string& k) {
  if (k.empty() || k.size() > 63 || !std::isalpha(static_cast<unsigned char>(k[0]))) return false;
  return std::all_of(k.begin(), k.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; });
}

mxArray* numbers_out(const gx::NumbersView& t, const std::string& prefix) {
  const std::vector<std::string> keys = t.keys(prefix);
  std::vector<const char*> names;
  for (const std::string& k : keys) {
    if (!is_field_name(k)) {
      usage("the key " + (prefix.empty() ? k : prefix + "/" + k) + " is not a MATLAB field name");
    }
    names.push_back(k.c_str());
  }
  mxArray* out = mxCreateStructMatrix(1, 1, static_cast<int>(names.size()), names.data());
  for (size_t i = 0; i < keys.size(); ++i) {
    mxSetFieldByNumber(out, 0, static_cast<int>(i), number_out(t, prefix.empty() ? keys[i] : prefix + "/" + keys[i]));
  }
  return out;
}

// --- reading -------------------------------------------------------------------

// Values in their class and the uint8 reason codes, both of the block's
// extents.
template <class T>
void block_out(const gx::Block<T>& b, int nlhs, mxArray* plhs[]) {
  plhs[0] = matlab_array(b.values, b.shape);
  if (nlhs > 1) plhs[1] = matlab_array(b.reasons, b.shape);
}

// A packed block, then the instance each requested row selects and the
// row offsets of the block's own segments.
template <class T>
void block_out(const gx::ChangingBlock<T>& b, int nlhs, mxArray* plhs[]) {
  block_out(static_cast<const gx::Block<T>&>(b), nlhs, plhs);
  if (nlhs > 2) plhs[2] = int64_column(b.instance_ids);
  if (nlhs > 3) plhs[3] = int64_column(b.row_offsets);
}

// Cells as the builder takes them; a changing support's, after its
// instance offsets.
mxArray* cells_out(const gx::Cells& c, const std::vector<int64_t>* instance_offsets = nullptr) {
  const char* fields[] = {"instanceOffsets", "ids", "types", "offsets", "nodeIds"};
  const int skip = instance_offsets ? 0 : 1;
  mxArray* out = mxCreateStructMatrix(1, 1, 5 - skip, fields + skip);
  if (instance_offsets) mxSetField(out, 0, "instanceOffsets", int64_column(*instance_offsets));
  mxSetField(out, 0, "ids", int64_column(c.ids));
  mxSetField(out, 0, "types", matlab_array(c.types, {static_cast<int64_t>(c.types.size())}));
  mxSetField(out, 0, "offsets", int64_column(c.offsets));
  mxSetField(out, 0, "nodeIds", int64_column(c.node_ids));
  return out;
}

// Text, or [] when not declared.
mxArray* text_out(const std::optional<std::string>& v) { return v ? mxCreateString(v->c_str()) : none(); }

mxArray* description_out(const gx::Description& d) {
  const char* fields[] = {"units", "support", "dtype", "dimensions", "size"};
  mxArray* out = mxCreateStructMatrix(1, 1, 5, fields);
  mxSetField(out, 0, "units", mxCreateString(d.units.c_str()));
  mxSetField(out, 0, "support", mxCreateString(d.support.c_str()));
  mxSetField(out, 0, "dtype", mxCreateString(class_name(d.dtype)));
  mxSetField(out, 0, "dimensions", dimensions_out(d.dimensions));
  mxSetField(out, 0, "size", size_row(d.shape()));
  return out;
}

mxArray* expected_out(const std::vector<gx::Expected>& xs) {
  const char* fields[] = {"result", "units", "dtype", "dimensions", "entities", "size"};
  mxArray* out = mxCreateStructMatrix(1, xs.size(), 6, fields);
  for (size_t k = 0; k < xs.size(); ++k) {
    mxSetField(out, k, "result", mxCreateString(xs[k].result.c_str()));
    mxSetField(out, k, "units", mxCreateString(xs[k].units.c_str()));
    mxSetField(out, k, "dtype", mxCreateString(class_name(xs[k].dtype)));
    mxSetField(out, k, "dimensions", dimensions_out(xs[k].dimensions));
    mxSetField(out, k, "entities", int64_column(xs[k].entities));
    mxSetField(out, k, "size", size_row(xs[k].shape()));
  }
  return out;
}

int collection(const std::string& what) {
  if (what == "supports") return GAMUT_EXCHANGE_SUPPORTS;
  if (what == "quantities") return GAMUT_EXCHANGE_QUANTITIES;
  if (what == "correspondences") return GAMUT_EXCHANGE_CORRESPONDENCES;
  if (what == "axes") return GAMUT_EXCHANGE_AXES;
  if (what == "row_labels") return GAMUT_EXCHANGE_ROW_LABELS;
  if (what == "mesh_labels") return GAMUT_EXCHANGE_MESH_LABELS;
  usage("the collection is supports, quantities, correspondences, axes, row_labels or mesh_labels");
}

// --- writing -------------------------------------------------------------------

std::string shape_refusal(const std::string& what, const mxArray* v, const gx::Plan& p) {
  std::string roles;
  for (const int r : p.roles) roles += (roles.empty() ? "" : ", ") + std::string(role_name(r));
  return what + " of size " + shown(extents(v)) + " given, " + shown(p.shape) + " required (" + roles +
         "); nothing is reshaped or transposed";
}

std::vector<gx::Answer> answers_in(const mxArray* a) {
  if (a == nullptr || !mxIsStruct(a)) {
    usage("answers must be a struct array of result, units, dimensions, entities and values");
  }
  std::vector<gx::Answer> out;
  for (size_t k = 0, n = mxGetNumberOfElements(a); k < n; ++k) {
    gx::Answer x;
    x.result = text(field(a, k, "result", "an answer"), "an answer's result");
    const std::string& what = x.result;
    x.units = text(field(a, k, "units", what), what + " units");
    x.dimensions = dimensions_in(field(a, k, "dimensions", what), what);
    if (const mxArray* e = mxGetField(a, k, "entities"); !is_none(e)) x.entities = ids(e, what + " entity IDs");
    const mxArray* v = field(a, k, "values", what);
    const std::vector<int64_t> shape = gx::shape_of(x.dimensions);
    by_dtype(dtype_of(v), what + " values", [&](auto t) {
      using T = decltype(t);
      if (!fits(v, shape)) {
        usage(what + ": values of size " + shown(extents(v)) + " given for the declared extents " + shown(shape) +
              "; nothing is reshaped or transposed");
      }
      x.values = c_order<T>(v, shape);
    });
    out.push_back(std::move(x));
  }
  return out;
}

// --- commands ------------------------------------------------------------------

void dispatch(int nlhs, mxArray* plhs[], int nrhs, const mxArray* prhs[]) {
  if (nrhs < 1) usage("gamutexchange_mex(command, ...)");
  const std::string cmd = text(prhs[0], "the command");
  auto arg = [&](int i) -> const mxArray* { return i < nrhs ? prhs[i] : nullptr; };
  for (int i = 1; i < nrhs; ++i) {
    if (mxIsSparse(prhs[i])) usage("a sparse array is not taken; give full(...)");
  }

  // Files and objects.
  if (cmd == "format") {
    plhs[0] = mxCreateString(gx::format().c_str());
  } else if (cmd == "identify") {
    switch (gx::identify(text(arg(1), "the path"))) {
      case GAMUT_EXCHANGE_V1_DATA: plhs[0] = mxCreateString("v1_data"); break;
      case GAMUT_EXCHANGE_V1_MODEL: plhs[0] = mxCreateString("v1_model"); break;
      case GAMUT_EXCHANGE_STUDY: plhs[0] = mxCreateString("study"); break;
      case GAMUT_EXCHANGE_CONTRACT: plhs[0] = mxCreateString("contract"); break;
      default: plhs[0] = mxCreateString("unknown"); break;
    }
  } else if (cmd == "new_study") {
    // path ([] for a study in memory), options
    mxArray* out = new_handle();
    if (is_none(arg(1))) {
      plhs[0] = hold(out, gx::Study());
    } else {
      plhs[0] = hold(out, gx::Study::at(text(arg(1), "the path"), options_in(arg(2))));
    }
  } else if (cmd == "set_for_reader") {
    gx::set_for_reader(text(arg(1), "the version"));
  } else if (cmd == "repack") {
    // source, path, complete arrays ({} for none), options
    const std::string from = text(arg(1), "the path"), to = text(arg(2), "the new path");
    plhs[0] = mxCreateString(gx::repack(from, to, texts(arg(3), "complete"), options_in(arg(4))).c_str());
  } else if (cmd == "open_study" || cmd == "open_contract") {
    const std::string path = text(arg(1), "the path");
    mxArray* out = new_handle();
    if (cmd == "open_study") {
      plhs[0] = hold(out, gx::open(path, options_in(arg(2))));
    } else {
      plhs[0] = hold(out, gx::open_contract(path, options_in(arg(2))));
    }
  } else if (cmd == "release") {
    const mxArray* a = arg(1);
    if (a != nullptr && mxIsUint64(a) && mxGetNumberOfElements(a) == 1 &&
        g_objects.erase(*static_cast<const std::uint64_t*>(mxGetData(a))) != 0 && g_objects.empty()) {
      mexUnlock();
    }

  // Building a study.
  } else if (cmd == "set_text") {
    const std::string key = text(arg(2), "the key");
    builder(arg(1)).set_text(key, text_or_none(arg(3), key));
  } else if (cmd == "set_description") {
    // s, name, description ([] removes it)
    builder(arg(1)).set_description(text(arg(2), "the name"), text_or_none(arg(3), "the description"));
  } else if (cmd == "set_long_name") {
    // s, name, long name ([] removes it)
    builder(arg(1)).set_long_name(text(arg(2), "the name"), text_or_none(arg(3), "the long name"));
  } else if (cmd == "validate") {
    builder(arg(1)).validate();
  } else if (cmd == "begin_quantity") {
    // s, name, units, class of the values, axes, support ('' for row
    // values), whether its cells
    gx::Study& s = builder(arg(1));
    const std::string name = text(arg(2), "the name"), units = text(arg(3), "the units");
    const std::string type = text(arg(4), "the class of the values");
    const int dtype = type == "double"   ? GAMUT_FLOAT64
                      : type == "single" ? GAMUT_FLOAT32
                      : type == "int64"  ? GAMUT_INT64
                                         : 0;
    if (dtype == 0) usage(name + ": the class of the values is double, single or int64");
    const std::vector<std::string> axes = texts(arg(5), "the axes");
    const std::string support = text(arg(6), "the support");
    if (arg(7) != nullptr && !mxIsLogicalScalar(arg(7))) usage(name + ": 'cells' is true or false");
    const bool cells = arg(7) != nullptr && mxIsLogicalScalarTrue(arg(7));
    if (cells && support.empty()) usage(name + ": a cell quantity names its support");
    std::vector<const char*> names;
    for (const std::string& a : axes) names.push_back(a.c_str());
    int64_t n = 0, rank = 0;
    gamut_error e{};
    const int association = cells             ? GAMUT_EXCHANGE_CELL_VALUES
                            : support.empty() ? GAMUT_EXCHANGE_ROW_VALUES
                                              : GAMUT_EXCHANGE_SITE_VALUES;
    std::vector<int64_t> shape(names.size() + 2);
    if (gamut_exchange_plan_quantity(s.handle(), name.c_str(), units.c_str(),
                                     support.empty() ? nullptr : support.c_str(), names.data(),
                                     static_cast<int64_t>(names.size()), dtype, association, nullptr,
                                     shape.data(), static_cast<int64_t>(shape.size()), &rank, nullptr,
                                     &e) != 0 ||
        gamut_exchange_begin_typed_quantity(s.handle(), name.c_str(), units.c_str(),
                                            support.empty() ? nullptr : support.c_str(), names.data(),
                                            static_cast<int64_t>(names.size()), dtype, association, &n,
                                            &e) != 0) {
      throw gamut::Error(e);
    }
    plhs[0] = mxCreateDoubleScalar(static_cast<double>(n));
    // The size of one row, or of one sample on a changing support.
    if (nlhs > 1) {
      plhs[1] = mxCreateDoubleMatrix(1, static_cast<mwSize>(rank - 1), mxREAL);
      for (int64_t k = 1; k < rank; ++k) {
        mxGetPr(plhs[1])[k - 1] = static_cast<double>(shape[static_cast<size_t>(k)]);
      }
    }
  } else if (cmd == "write_values") {
    // s, how many values are written, values, reasons ([] for none); the
    // number of values given
    gx::Study& s = builder(arg(1));
    const int64_t first = whole(arg(2), "the first value");
    const mxArray *v = arg(3), *r = arg(4);
    if (v == nullptr) usage("the values are missing");
    const std::vector<int64_t> shape = extents(v);
    std::vector<uint8_t> reasons;
    if (!is_none(r)) {
      if (!mxIsUint8(r) || mxIsComplex(r)) usage("reasons must be uint8 codes");
      if (extents(r) != shape) usage("the reasons have another size than the values");
      reasons = c_order<uint8_t>(r, shape);
    }
    by_dtype(dtype_of(v), "the values", [&](auto t) {
      using T = decltype(t);
      const std::vector<T> values = c_order<T>(v, shape);
      gamut_error e{};
      if (!values.empty() &&
          gamut_exchange_write_typed_values(s.handle(), first, dtype_of(v), values.data(),
                                            static_cast<int64_t>(values.size()),
                                            reasons.empty() ? nullptr : reasons.data(),
                                            static_cast<int64_t>(reasons.size()), &e) != 0) {
        throw gamut::Error(e);
      }
    });
    plhs[0] = mxCreateDoubleScalar(static_cast<double>(mxGetNumberOfElements(v)));
  } else if (cmd == "begin_moving_support") {
    // s, name, units, dimensions, instance IDs, site IDs, selectors, group
    gx::Study& s = builder(arg(1));
    const std::string name = text(arg(2), "the name"), units = text(arg(3), "the units");
    const int64_t dimensions = whole(arg(4), name + " dimensions");
    const std::vector<int64_t> instances = ids(arg(5), name + " instance IDs");
    const std::vector<int64_t> sites = ids(arg(6), name + " site IDs");
    const std::vector<int64_t> selectors = list<int64_t>(arg(7), name + " selectors", "int64");
    const std::optional<std::string> group = text_or_none(arg(8), "the group");
    gamut_error e{};
    if (gamut_exchange_begin_moving_support(
            s.handle(), name.c_str(), units.c_str(), dimensions, instances.data(),
            static_cast<int64_t>(instances.size()), sites.data(), static_cast<int64_t>(sites.size()),
            selectors.data(), static_cast<int64_t>(selectors.size()), group ? group->c_str() : nullptr, &e) != 0) {
      throw gamut::Error(e);
    }
  } else if (cmd == "begin_changing_support") {
    // s, name, units, dimensions, instance IDs, sites of each instance, cells
    // of each ([] for a support without cells), node IDs of all cells,
    // selectors, group
    gx::Study& s = builder(arg(1));
    const std::string name = text(arg(2), "the name"), units = text(arg(3), "the units");
    const int64_t dimensions = whole(arg(4), name + " dimensions");
    const std::vector<int64_t> instances = ids(arg(5), name + " instance IDs");
    const auto ends = [&](const mxArray* a, const std::string& what) {
      const std::vector<int64_t> counts = list<int64_t>(a, name + what, "int64");
      std::vector<int64_t> out{0};
      for (const int64_t n : counts) out.push_back(out.back() + n);
      return out;
    };
    const std::vector<int64_t> sites = ends(arg(6), " site counts");
    const bool has_cells = !is_none(arg(7));
    const std::vector<int64_t> cells = has_cells ? ends(arg(7), " cell counts") : std::vector<int64_t>();
    const int64_t refs = whole(arg(8), name + " number of node IDs");
    const std::vector<int64_t> selectors = list<int64_t>(arg(9), name + " selectors", "int64");
    const std::optional<std::string> group = text_or_none(arg(10), "the group");
    gamut_error e{};
    if (gamut_exchange_begin_changing_support(
            s.handle(), name.c_str(), units.c_str(), dimensions, instances.data(),
            static_cast<int64_t>(instances.size()), sites.data(), static_cast<int64_t>(sites.size()),
            has_cells ? cells.data() : nullptr, static_cast<int64_t>(cells.size()), refs, selectors.data(),
            static_cast<int64_t>(selectors.size()), group ? group->c_str() : nullptr, &e) != 0) {
      throw gamut::Error(e);
    }
  } else if (cmd == "write_instance") {
    // s, instance ID, site IDs ([] on a moving support), points (sites x
    // dimensions), cells ([] or a struct of ids, types, offsets and nodeIds)
    gx::Study& s = builder(arg(1));
    const int64_t instance = whole(arg(2), "the instance ID");
    const std::string what = "instance " + std::to_string(instance);
    const std::vector<int64_t> sites = is_none(arg(3)) ? std::vector<int64_t>() : ids(arg(3), what + " site IDs");
    const mxArray* p = arg(4);
    if (p == nullptr || dtype_of(p) != GAMUT_FLOAT64 || mxGetNumberOfDimensions(p) != 2) {
      usage(what + ": points must be real double, sites x coordinates");
    }
    const std::vector<double> points = c_order<double>(p, extents(p));
    gx::Cells c;
    if (const mxArray* a = arg(5); !is_none(a)) {
      if (!mxIsStruct(a) || mxGetNumberOfElements(a) != 1) usage(what + ": cells must be one struct, or []");
      c.ids = ids(field(a, 0, "ids", what + " cells"), what + " cell IDs");
      c.types = list<uint8_t>(field(a, 0, "types", what + " cells"), what + " cell types", "uint8");
      c.offsets = list<int64_t>(field(a, 0, "offsets", what + " cells"), what + " cell offsets", "int64");
      c.node_ids = ids(field(a, 0, "nodeIds", what + " cells"), what + " node IDs");
      if (c.ids.size() != c.types.size()) usage(what + " has another number of cell IDs than of types");
    }
    gamut_error e{};
    if (gamut_exchange_write_instance(
            s.handle(), instance, sites.data(), static_cast<int64_t>(sites.size()), points.data(),
            static_cast<int64_t>(points.size()), c.ids.data(), c.types.data(), static_cast<int64_t>(c.ids.size()),
            c.offsets.data(), static_cast<int64_t>(c.offsets.size()), c.node_ids.data(),
            static_cast<int64_t>(c.node_ids.size()), &e) != 0) {
      throw gamut::Error(e);
    }
  } else if (cmd == "finish_quantity" || cmd == "discard_quantity" || cmd == "finish_support" ||
             cmd == "discard_support") {
    gamut_exchange* s = builder(arg(1)).handle();
    gamut_error e{};
    const int failed = cmd == "finish_quantity"    ? gamut_exchange_finish_quantity(s, &e)
                       : cmd == "discard_quantity" ? gamut_exchange_discard_quantity(s, &e)
                       : cmd == "finish_support"   ? gamut_exchange_finish_support(s, &e)
                                                   : gamut_exchange_discard_support(s, &e);
    if (failed != 0) throw gamut::Error(e);
  } else if (cmd == "set_notes") {
    builder(arg(1)).set_notes(notes_in(arg(2)));
  } else if (cmd == "set_revision") {
    builder(arg(1)).set_revision(whole(arg(2), "the revision"), whole_or_none(arg(3), "the parent revision"));
  } else if (cmd == "set_rows") {
    builder(arg(1)).set_rows(ids(arg(2), "row IDs"));
  } else if (cmd == "add_support") {
    // s, name, units, site IDs, points (sites x dimensions)
    gx::Study& s = builder(arg(1));
    const std::string name = text(arg(2), "the name");
    const std::vector<int64_t> sites = ids(arg(4), name + " site IDs");
    const std::vector<int64_t> shape = point_shape(arg(5), {static_cast<int64_t>(sites.size())}, name);
    s.add_support(name, text(arg(3), "the units"), shape[1], sites, c_order<double>(arg(5), shape));
  } else if (cmd == "add_position_field_support") {
    // s, name, units, dimensions, site IDs, vector, reference points (sites x
    // dimensions, [] for none)
    gx::Study& s = builder(arg(1));
    const std::string name = text(arg(2), "the name");
    const std::vector<int64_t> sites = ids(arg(5), name + " site IDs");
    std::optional<std::vector<double>> reference;
    int64_t dimensions = 0;
    if (is_none(arg(7))) {
      const std::optional<int64_t> given = whole_or_none(arg(4), "the dimensions");
      if (!given) usage(name + ": give the dimensions, 1, 2 or 3, or a reference shape");
      dimensions = *given;
    } else {
      const std::vector<int64_t> shape = point_shape(arg(7), {static_cast<int64_t>(sites.size())}, name);
      reference = c_order<double>(arg(7), shape);
      dimensions = shape[1];
      const std::optional<int64_t> given = whole_or_none(arg(4), "the dimensions");
      if (given && *given != dimensions) {
        usage(name + ": dimensions is " + std::to_string(*given) + " and the reference has " +
              std::to_string(dimensions) + " coordinates per site");
      }
    }
    s.add_position_field_support(name, text(arg(3), "the units"), dimensions, sites,
                                 text(arg(6), "the vector"), reference);
  } else if (cmd == "add_moving_support") {
    // s, name, units, instance IDs, site IDs, points (instances x sites x
    // dimensions), selectors, group ([] for none)
    gx::Study& s = builder(arg(1));
    const std::string name = text(arg(2), "the name");
    const std::vector<int64_t> instances = ids(arg(4), name + " instance IDs");
    const std::vector<int64_t> sites = ids(arg(5), name + " site IDs");
    const std::vector<int64_t> shape = point_shape(
        arg(6), {static_cast<int64_t>(instances.size()), static_cast<int64_t>(sites.size())}, name);
    s.add_moving_support(name, text(arg(3), "the units"), shape, instances, sites, c_order<double>(arg(6), shape),
                         list<int64_t>(arg(7), name + " selectors", "int64"), text_or_none(arg(8), "the group"));
  } else if (cmd == "add_changing_support") {
    // s, name, units, instance IDs, geometry offsets, site IDs, points
    // (sites x dimensions), selectors, group ([] for none)
    gx::Study& s = builder(arg(1));
    const std::string name = text(arg(2), "the name");
    const std::vector<int64_t> sites = ids(arg(6), name + " site IDs");
    const std::vector<int64_t> shape = point_shape(arg(7), {static_cast<int64_t>(sites.size())}, name);
    s.add_changing_support(name, text(arg(3), "the units"), shape[1], ids(arg(4), name + " instance IDs"),
                           list<int64_t>(arg(5), name + " geometry offsets", "int64"), sites,
                           c_order<double>(arg(7), shape), list<int64_t>(arg(8), name + " selectors", "int64"),
                           text_or_none(arg(9), "the group"));
  } else if (cmd == "set_cells" || cmd == "set_changing_cells") {
    // s, support, instance offsets on a changing support, cell IDs, VTK
    // types, offsets, node IDs
    gx::Study& s = builder(arg(1));
    const std::string support = text(arg(2), "the support");
    const bool changing = cmd == "set_changing_cells";
    const int k = changing ? 4 : 3;
    const std::vector<int64_t> cell_ids = ids(arg(k), "cell IDs");
    const std::vector<uint8_t> types = list<uint8_t>(arg(k + 1), "cell types", "uint8");
    const std::vector<int64_t> offsets = list<int64_t>(arg(k + 2), "cell offsets", "int64");
    const std::vector<int64_t> node_ids = ids(arg(k + 3), "node IDs");
    if (changing) {
      s.set_changing_cells(support, list<int64_t>(arg(3), "instance offsets", "int64"), cell_ids, types, offsets,
                           node_ids);
    } else {
      s.set_cells(support, cell_ids, types, offsets, node_ids);
    }
  } else if (cmd == "add_coordinate_axis") {
    builder(arg(1)).add_coordinate_axis(text(arg(2), "the name"), text(arg(3), "the units"),
                                        doubles(arg(4), "the coordinates"));
  } else if (cmd == "add_label_axis") {
    builder(arg(1)).add_label_axis(text(arg(2), "the name"), texts(arg(3), "the labels"));
  } else if (cmd == "add_index_axis") {
    builder(arg(1)).add_index_axis(text(arg(2), "the name"), whole(arg(3), "the length"));
  } else if (cmd == "add_correspondence") {
    // s, name, from support, to support, from site IDs, to site IDs
    gx::Study& s = builder(arg(1));
    const std::string name = text(arg(2), "the name");
    s.add_correspondence(name, text(arg(3), "the from support"), text(arg(4), "the to support"),
                         ids(arg(5), name + " from site IDs"), ids(arg(6), name + " to site IDs"));
  } else if (cmd == "add_typed_quantity" || cmd == "add_cell_quantity") {
    // s, name, units, values, axes, support ('' for row values; the cells'
    // support for a cell field), reasons ([] for none)
    gx::Study& s = builder(arg(1));
    const std::string name = text(arg(2), "the name"), units = text(arg(3), "the units");
    const std::vector<std::string> axes = texts(arg(5), "the axes");
    const std::string support = text(arg(6), "the support");
    const bool cells = cmd == "add_cell_quantity";
    const mxArray* v = arg(4);
    const mxArray* r = arg(7);
    if (v == nullptr) usage(name + " values are missing");
    const int dtype = dtype_of(v);
    by_dtype(dtype, name + " values", [&](auto t) {
      using T = decltype(t);
      const int association = cells             ? GAMUT_EXCHANGE_CELL_VALUES
                              : support.empty() ? GAMUT_EXCHANGE_ROW_VALUES
                                                : GAMUT_EXCHANGE_SITE_VALUES;
      const gx::Plan plan = s.plan(name, units, support, axes, dtype, association);
      if (!fits(v, plan.shape)) usage(shape_refusal(name + ": values", v, plan));
      std::vector<uint8_t> reasons;
      if (!is_none(r)) {
        if (!mxIsUint8(r) || mxIsComplex(r)) usage(name + ": reasons must be uint8 codes");
        if (!fits(r, plan.shape)) usage(shape_refusal(name + ": reasons", r, plan));
        reasons = c_order<uint8_t>(r, plan.shape);
      }
      if (cells) {
        s.add_cell_quantity<T>(name, units, plan.shape, c_order<T>(v, plan.shape), support, axes, reasons);
      } else {
        s.add_typed_quantity<T>(name, units, plan.shape, c_order<T>(v, plan.shape), axes, support, reasons);
      }
    });
  } else if (cmd == "add_constant") {
    gx::Study& s = builder(arg(1));
    const std::string name = text(arg(2), "the name"), units = text(arg(3), "the units");
    const mxArray* v = arg(4);
    if (v == nullptr || mxGetNumberOfElements(v) != 1) usage(name + ": a constant is one value");
    by_dtype(dtype_of(v), name, [&](auto t) {
      using T = decltype(t);
      s.add_constant<T>(name, units, *static_cast<const T*>(mxGetData(v)));
    });
  } else if (cmd == "declare_input") {
    // s, name, role ([] clears), bounds ([] or [lower upper])
    gx::Study& s = builder(arg(1));
    const std::string name = text(arg(2), "the name");
    const std::optional<std::string> role = text_or_none(arg(3), "the role");
    const mxArray* b = arg(4);
    if (is_none(b)) {
      s.declare_input(name, role);
    } else {
      if (!role) usage(name + ": bounds need a role");
      const std::vector<double> bounds = doubles(b, "the bounds");
      if (bounds.size() != 2) usage(name + ": the bounds are [lower upper]");
      s.declare_input(name, *role, bounds[0], bounds[1]);
    }
  } else if (cmd == "declare_result") {
    // s, name, whether it is
    if (arg(3) == nullptr || !mxIsLogicalScalar(arg(3))) usage("the third argument is true or false");
    builder(arg(1)).declare_result(text(arg(2), "the name"), mxIsLogicalScalarTrue(arg(3)));
  } else if (cmd == "set_round_bits") {
    // s, name, bits ([] clears)
    builder(arg(1)).set_round_bits(text(arg(2), "the name"), whole_or_none(arg(3), "round_bits"));
  } else if (cmd == "set_relation") {
    // s, name, of ([] clears), statistic, q, method, with_respect_to, each
    // [] when not declared; '' is text given, which the core refuses
    gx::Study& s = builder(arg(1));
    const std::string name = text(arg(2), "the name");
    std::optional<gx::Relation> relation;
    if (const std::optional<std::string> of = text_or_none(arg(3), "of")) {
      std::optional<double> q;
      if (const mxArray* x = arg(5); !is_none(x)) {
        if (dtype_of(x) != GAMUT_FLOAT64 || mxGetNumberOfElements(x) != 1) usage(name + ": q must be one double");
        q = mxGetScalar(x);
      }
      relation = gx::Relation{*of, text_or_none(arg(4), "the statistic"), q, text_or_none(arg(6), "the method"),
                              text_or_none(arg(7), "withRespectTo")};
    } else if (!is_none(arg(4)) || !is_none(arg(5)) || !is_none(arg(6)) || !is_none(arg(7))) {
      usage(name + ": of [] clears the relation and takes no other part");
    }
    s.set_relation(name, relation);
  } else if (cmd == "set_component") {
    // s, name, vector and axis, or [] for both to clear
    gx::Study& s = builder(arg(1));
    const std::string name = text(arg(2), "the name");
    const std::optional<std::string> vector = text_or_none(arg(3), "the vector");
    const std::optional<std::string> axis = text_or_none(arg(4), "the axis");
    if (vector.has_value() != axis.has_value()) usage(name + ": give the vector and the axis, or [] for both");
    std::optional<gx::Component> component;
    if (vector) component = gx::Component{*vector, *axis};
    s.set_component(name, component);
  } else if (cmd == "set_run_group") {
    // s, name, label ([] clears)
    builder(arg(1)).set_run_group(text(arg(2), "the name"), text_or_none(arg(3), "the label"));
  } else if (cmd == "add_row_label") {
    // s, name, role, categories, codes (int32 or int64, the width stored)
    gx::Study& s = builder(arg(1));
    const std::string name = text(arg(2), "the name"), role = text(arg(3), "the role");
    const std::vector<std::string> categories = texts(arg(4), "the categories");
    const mxArray* c = arg(5);
    if (c != nullptr && mxIsInt32(c)) {
      s.add_row_label(name, role, categories, list<int32_t>(c, name + " codes", "int32 or int64"));
    } else {
      s.add_row_label(name, role, categories, list<int64_t>(c, name + " codes", "int32 or int64"));
    }
  } else if (cmd == "add_mesh_label") {
    // s, name, support, dimension ('sites' or 'cells'), codes (int32 or
    // int64, the width stored), categories ([] for signed identifiers; {}
    // is a dictionary of none, which the library refuses)
    gx::Study& s = builder(arg(1));
    const std::string name = text(arg(2), "the name"), support = text(arg(3), "the support");
    const int dimension = role_code(text(arg(4), "the dimension"), name);
    std::optional<std::vector<std::string>> categories;
    if (!is_none(arg(6))) categories = texts(arg(6), "the categories");
    const mxArray* c = arg(5);
    if (c != nullptr && mxIsInt32(c)) {
      s.add_mesh_label(name, support, dimension, list<int32_t>(c, name + " codes", "int32 or int64"), categories);
    } else {
      s.add_mesh_label(name, support, dimension, list<int64_t>(c, name + " codes", "int32 or int64"), categories);
    }
  } else if (cmd == "set_generalisation_group") {
    // s, label ([] clears)
    builder(arg(1)).set_generalisation_group(text_or_none(arg(2), "the label"));

  // New files from any study.
  } else if (cmd == "create") {
    // s, path, options
    plhs[0] = mxCreateString(study_view(arg(1)).create(text(arg(2), "the path"), options_in(arg(3))).c_str());
  } else if (cmd == "create_revision") {
    // base, batch, revision, path, options
    const gx::StudyView base = study_view(arg(1)), batch = study_view(arg(2));
    const int64_t revision = whole(arg(3), "the revision");
    const auto [appended, notice] = base.create_revision(batch, revision, text(arg(4), "the path"), options_in(arg(5)));
    plhs[0] = mxCreateDoubleScalar(static_cast<double>(appended));
    if (nlhs > 1) plhs[1] = mxCreateString(notice.c_str());
  } else if (cmd == "add_results") {
    // base, results, revision, path, assumeSameStudy, missing (a reason code, 0 for
    // none), rows whose status changes, their categories, options
    const gx::StudyView base = study_view(arg(1)), results = study_view(arg(2));
    const int64_t revision = whole(arg(3), "the revision");
    const std::string path = text(arg(4), "the path");
    if (arg(5) == nullptr || !mxIsLogicalScalar(arg(5))) usage("assumeSameStudy is true or false");
    const int64_t missing = whole(arg(6), "missing");
    const std::vector<int64_t> rows = ids(arg(7), "the rows whose status changes");
    const std::vector<std::string> categories = texts(arg(8), "the statuses");
    if (rows.size() != categories.size()) usage("each row whose status changes has one status");
    std::map<int64_t, std::string> status;
    for (size_t k = 0; k < rows.size(); ++k) {
      if (!status.emplace(rows[k], categories[k]).second) usage("a row's status is given twice");
    }
    const gx::Added a = base.add_results(results, revision, path, mxIsLogicalScalarTrue(arg(5)),
                                         missing < 0 || missing > 255 ? 255 : static_cast<int>(missing), status,
                                         options_in(arg(9)));
    const char* fields[] = {"values", "repeated", "notice", "compared"};
    plhs[0] = mxCreateStructMatrix(1, 1, 4, fields);
    mxSetField(plhs[0], 0, "values", mxCreateDoubleScalar(static_cast<double>(a.values)));
    mxSetField(plhs[0], 0, "repeated", mxCreateDoubleScalar(static_cast<double>(a.repeated)));
    mxSetField(plhs[0], 0, "compared", mxCreateDoubleScalar(static_cast<double>(a.compared)));
    mxSetField(plhs[0], 0, "notice", mxCreateString(a.notice.c_str()));
  } else if (cmd == "create_contract") {
    // layout, model_id, revision, operations, path, parent ([] for none),
    // options
    const gx::StudyView s = study_view(arg(1));
    const std::string model = text(arg(2), "the model_id");
    const int64_t revision = whole(arg(3), "the revision");
    const mxArray* ops = arg(4);
    const std::string path = text(arg(5), "the path");
    const std::optional<int64_t> parent = whole_or_none(arg(6), "the parent revision");
    if (ops == nullptr || !mxIsStruct(ops)) usage("operations must be a struct array of name, type, inputs and results");
    const size_t n = mxGetNumberOfElements(ops);
    std::vector<gx::Numbers> numbers;
    numbers.reserve(n);   // the operations point into it
    std::vector<gx::Operation> operations;
    for (size_t k = 0; k < n; ++k) {
      gx::Operation op;
      op.name = text(field(ops, k, "name", "an operation"), "an operation's name");
      op.type = text(field(ops, k, "type", op.name), op.name + " type");
      op.inputs = texts(field(ops, k, "inputs", op.name), op.name + " inputs");
      op.results = pairs(field(ops, k, "results", op.name), op.name + " results");
      if (const mxArray* data = mxGetField(ops, k, "numbers"); !is_none(data)) {
        numbers.emplace_back();
        fill(numbers.back(), "", data);
        op.numbers = &numbers.back();
      }
      if (const mxArray* r = mxGetField(ops, k, "repr"); !is_none(r)) op.repr = text(r, op.name + " repr");
      operations.push_back(std::move(op));
    }
    plhs[0] =
        mxCreateString(s.create_contract(model, revision, operations, path, parent, options_in(arg(7))).c_str());

  // Reading any study.
  } else if (cmd == "text") {
    const std::optional<std::string> v = study_view(arg(1)).text(text(arg(2), "the key"));
    plhs[0] = mxCreateString(v.value_or("").c_str());
    if (nlhs > 1) plhs[1] = mxCreateLogicalScalar(v.has_value());
  } else if (cmd == "description") {
    plhs[0] = text_out(study_view(arg(1)).description(text(arg(2), "the name")));
  } else if (cmd == "long_name") {
    plhs[0] = text_out(study_view(arg(1)).long_name(text(arg(2), "the name")));
  } else if (cmd == "checked") {
    plhs[0] = mxCreateLogicalScalar(study_view(arg(1)).checked());
  } else if (cmd == "geometry") {
    // s, support, instance ID, or [] and a row ID; a fixed support takes
    // neither, one whose positions are fields takes a row
    const gx::StudyView s = study_view(arg(1));
    const std::string name = text(arg(2), "the support");
    const std::optional<int64_t> instance = whole_or_none(arg(3), "the instance ID");
    const std::optional<int64_t> row = whole_or_none(arg(4), "the row ID");
    const int kind = s.support_info(name).kind;
    const bool fixed = kind == GAMUT_EXCHANGE_FIXED_SUPPORT;
    if (kind == GAMUT_EXCHANGE_POSITION_FIELD_SUPPORT && (instance || !row)) {
      usage(name + " takes its positions from fields and has no instances: give a row");
    }
    if (fixed && (instance || row)) {
      usage(name + " is a fixed support, the same for every row: give neither a row nor an instance");
    }
    if (!fixed && instance.has_value() == row.has_value()) usage(name + ": give either a row or an instance");
    const gx::Geometry g =
        row ? s.row_geometry(name, *row) : s.geometry(name, instance);
    const char* fields[] = {"instance", "siteIds", "points", "cells"};
    plhs[0] = mxCreateStructMatrix(1, 1, 4, fields);
    mxSetField(plhs[0], 0, "instance", g.instance ? int64_scalar(*g.instance) : none());
    mxSetField(plhs[0], 0, "siteIds", int64_column(g.site_ids));
    mxSetField(plhs[0], 0, "points",
               matlab_array(g.points, {static_cast<int64_t>(g.site_ids.size()), g.dimensions}));
    mxSetField(plhs[0], 0, "cells", g.cells ? cells_out(*g.cells) : none());
  } else if (cmd == "notes") {
    plhs[0] = notes_out(study_view(arg(1)).notes());
  } else if (cmd == "revision") {
    const auto [revision, parent] = study_view(arg(1)).revision();
    plhs[0] = revision ? int64_scalar(*revision) : none();
    if (nlhs > 1) plhs[1] = parent ? int64_scalar(*parent) : none();
  } else if (cmd == "rows") {
    plhs[0] = int64_column(study_view(arg(1)).rows());
  } else if (cmd == "names") {
    plhs[0] = cell_column(study_view(arg(1)).names(collection(text(arg(2), "the collection"))));
  } else if (cmd == "describe") {
    plhs[0] = description_out(study_view(arg(1)).describe(text(arg(2), "the name")));
  } else if (cmd == "values" || cmd == "block" || cmd == "cell_block" || cmd == "changing_block" ||
             cmd == "changing_cell_block" || cmd == "constant") {
    // s, name, then rows for a block, or the expected support and rows for
    // a block on a support; then spans
    const gx::StudyView s = study_view(arg(1));
    const std::string name = text(arg(2), "the name");
    const bool on_support = cmd != "values" && cmd != "block" && cmd != "constant";
    const std::string support = on_support ? text(arg(3), "the support") : std::string();
    const std::vector<int64_t> rows = cmd == "block" ? ids(arg(3), "row IDs")
                                      : on_support   ? ids(arg(4), "row IDs")
                                                     : std::vector<int64_t>();
    const std::vector<gx::Span> spans = spans_in(arg(on_support ? 5 : 4));
    by_dtype(s.describe(name).dtype, name, [&](auto t) {
      using T = decltype(t);
      if (cmd == "constant") {
        plhs[0] = matlab_array(std::vector<T>{s.constant<T>(name)}, {});
      } else if (cmd == "cell_block") {
        block_out(s.cell_block<T>(name, support, rows, spans), nlhs, plhs);
      } else if (cmd == "changing_block") {
        block_out(s.changing_block<T>(name, support, rows, spans), nlhs, plhs);
      } else if (cmd == "changing_cell_block") {
        block_out(s.changing_cell_block<T>(name, support, rows, spans), nlhs, plhs);
      } else {
        block_out(cmd == "values" ? s.typed_values<T>(name) : s.block<T>(name, rows, spans), nlhs, plhs);
      }
    });
  } else if (cmd == "support_info") {
    const gx::SupportInfo p = study_view(arg(1)).support_info(text(arg(2), "the name"));
    const char* kind = p.kind == GAMUT_EXCHANGE_FIXED_SUPPORT      ? "fixed"
                       : p.kind == GAMUT_EXCHANGE_MOVING_SUPPORT   ? "moving"
                       : p.kind == GAMUT_EXCHANGE_CHANGING_SUPPORT ? "changing"
                       : p.kind == GAMUT_EXCHANGE_POSITION_FIELD_SUPPORT ? "position_fields"
                                                                         : "unknown";
    const char* fields[] = {"kind", "units", "dimensions", "instances", "sites", "samples"};
    plhs[0] = mxCreateStructMatrix(1, 1, 6, fields);
    mxSetField(plhs[0], 0, "kind", mxCreateString(kind));
    mxSetField(plhs[0], 0, "units", mxCreateString(p.units.c_str()));
    mxSetField(plhs[0], 0, "dimensions", mxCreateDoubleScalar(static_cast<double>(p.dimensions)));
    mxSetField(plhs[0], 0, "instances", mxCreateDoubleScalar(static_cast<double>(p.n_instances)));
    mxSetField(plhs[0], 0, "sites", mxCreateDoubleScalar(static_cast<double>(p.n_sites)));
    mxSetField(plhs[0], 0, "samples", mxCreateDoubleScalar(static_cast<double>(p.n_samples)));
  } else if (cmd == "position_field_support") {
    const gx::PositionFieldSupport p = study_view(arg(1)).position_field_support(text(arg(2), "the name"));
    const char* fields[] = {"units", "dimensions", "vector", "siteIds", "reference"};
    plhs[0] = mxCreateStructMatrix(1, 1, 5, fields);
    mxSetField(plhs[0], 0, "units", mxCreateString(p.units.c_str()));
    mxSetField(plhs[0], 0, "dimensions", mxCreateDoubleScalar(static_cast<double>(p.dimensions)));
    mxSetField(plhs[0], 0, "vector", mxCreateString(p.vector.c_str()));
    mxSetField(plhs[0], 0, "siteIds", int64_column(p.site_ids));
    mxSetField(plhs[0], 0, "reference",
               p.reference ? matlab_array(*p.reference, {static_cast<int64_t>(p.site_ids.size()), p.dimensions})
                           : none());
  } else if (cmd == "moving_support") {
    const gx::MovingSupport m = study_view(arg(1)).moving_support(text(arg(2), "the name"));
    const char* fields[] = {"units", "instanceIds", "siteIds", "points", "selectors", "group"};
    plhs[0] = mxCreateStructMatrix(1, 1, 6, fields);
    mxSetField(plhs[0], 0, "units", mxCreateString(m.units.c_str()));
    mxSetField(plhs[0], 0, "instanceIds", int64_column(m.instance_ids));
    mxSetField(plhs[0], 0, "siteIds", int64_column(m.site_ids));
    mxSetField(plhs[0], 0, "points", matlab_array(m.points, m.shape));
    mxSetField(plhs[0], 0, "selectors", int64_column(m.selectors));
    mxSetField(plhs[0], 0, "group", text_out(m.group));
  } else if (cmd == "catalog") {
    const gx::Catalog c = study_view(arg(1)).catalog(text(arg(2), "the name"));
    const char* fields[] = {"units", "dimensions", "instanceIds", "geometry", "siteIds", "points", "group"};
    plhs[0] = mxCreateStructMatrix(1, 1, 7, fields);
    mxSetField(plhs[0], 0, "units", mxCreateString(c.units.c_str()));
    mxSetField(plhs[0], 0, "dimensions", mxCreateDoubleScalar(static_cast<double>(c.dimensions)));
    mxSetField(plhs[0], 0, "instanceIds", int64_column(c.instance_ids));
    mxSetField(plhs[0], 0, "geometry", int64_column(c.geometry));
    mxSetField(plhs[0], 0, "siteIds", int64_column(c.site_ids));
    mxSetField(plhs[0], 0, "points",
               matlab_array(c.points, {static_cast<int64_t>(c.site_ids.size()), c.dimensions}));
    mxSetField(plhs[0], 0, "group", text_out(c.group));
  } else if (cmd == "selection") {
    const gx::Selection p = study_view(arg(1)).selection(text(arg(2), "the support"), ids(arg(3), "row IDs"));
    plhs[0] = int64_column(p.instance_ids);
    if (nlhs > 1) plhs[1] = int64_column(p.row_offsets);
  } else if (cmd == "support") {
    const gx::Support p = study_view(arg(1)).support(text(arg(2), "the name"));
    const char* fields[] = {"units", "dimensions", "siteIds", "points"};
    plhs[0] = mxCreateStructMatrix(1, 1, 4, fields);
    mxSetField(plhs[0], 0, "units", mxCreateString(p.units.c_str()));
    mxSetField(plhs[0], 0, "dimensions", mxCreateDoubleScalar(static_cast<double>(p.dimensions)));
    mxSetField(plhs[0], 0, "siteIds", int64_column(p.site_ids));
    mxSetField(plhs[0], 0, "points",
               matlab_array(p.points, {static_cast<int64_t>(p.site_ids.size()), p.dimensions}));
  } else if (cmd == "cells") {
    const std::optional<gx::Cells> c = study_view(arg(1)).cells(text(arg(2), "the support"));
    plhs[0] = c ? cells_out(*c) : none();
  } else if (cmd == "changing_cells") {
    const std::optional<gx::ChangingCells> c = study_view(arg(1)).changing_cells(text(arg(2), "the support"));
    plhs[0] = c ? cells_out(*c, &c->instance_offsets) : none();
  } else if (cmd == "row_label") {
    const gx::RowLabel l = study_view(arg(1)).row_label(text(arg(2), "the name"));
    const char* fields[] = {"role", "categories", "codes"};
    plhs[0] = mxCreateStructMatrix(1, 1, 3, fields);
    mxSetField(plhs[0], 0, "role", mxCreateString(l.role.c_str()));
    mxSetField(plhs[0], 0, "categories", cell_column(l.categories));
    mxSetField(plhs[0], 0, "codes", std::visit([](const auto& v) {
      return matlab_array(v, {static_cast<int64_t>(v.size())});
    }, l.codes));
  } else if (cmd == "mesh_label") {
    const gx::MeshLabel l = study_view(arg(1)).mesh_label(text(arg(2), "the name"));
    const char* fields[] = {"support", "dimension", "categories", "codes"};
    plhs[0] = mxCreateStructMatrix(1, 1, 4, fields);
    mxSetField(plhs[0], 0, "support", mxCreateString(l.support.c_str()));
    mxSetField(plhs[0], 0, "dimension", mxCreateString(role_name(l.dimension)));
    mxSetField(plhs[0], 0, "categories", l.categories ? cell_column(*l.categories) : none());
    mxSetField(plhs[0], 0, "codes", std::visit([](const auto& v) {
      return matlab_array(v, {static_cast<int64_t>(v.size())});
    }, l.codes));
  } else if (cmd == "generalisation_group") {
    plhs[0] = text_out(study_view(arg(1)).generalisation_group());
  } else if (cmd == "correspondence") {
    const gx::Correspondence c = study_view(arg(1)).correspondence(text(arg(2), "the name"));
    const char* fields[] = {"fromSupport", "toSupport", "fromSites", "toSites"};
    plhs[0] = mxCreateStructMatrix(1, 1, 4, fields);
    mxSetField(plhs[0], 0, "fromSupport", mxCreateString(c.from_support.c_str()));
    mxSetField(plhs[0], 0, "toSupport", mxCreateString(c.to_support.c_str()));
    mxSetField(plhs[0], 0, "fromSites", int64_column(c.from_sites));
    mxSetField(plhs[0], 0, "toSites", int64_column(c.to_sites));
  } else if (cmd == "axis") {
    const gx::Axis x = study_view(arg(1)).axis(text(arg(2), "the name"));
    const char* kind = x.kind == GAMUT_EXCHANGE_COORDINATES ? "coordinates"
                       : x.kind == GAMUT_EXCHANGE_LABELS    ? "labels"
                                                            : "index";
    const char* fields[] = {"kind", "units", "length", "coordinates", "labels"};
    plhs[0] = mxCreateStructMatrix(1, 1, 5, fields);
    mxSetField(plhs[0], 0, "kind", mxCreateString(kind));
    mxSetField(plhs[0], 0, "units", mxCreateString(x.units.c_str()));
    mxSetField(plhs[0], 0, "length", mxCreateDoubleScalar(static_cast<double>(x.length)));
    mxSetField(plhs[0], 0, "coordinates", matlab_array(x.coordinates, {static_cast<int64_t>(x.coordinates.size())}));
    mxSetField(plhs[0], 0, "labels", cell_column(x.labels));
  } else if (cmd == "is_result") {
    plhs[0] = mxCreateLogicalScalar(study_view(arg(1)).is_result(text(arg(2), "the name")));
  } else if (cmd == "input") {
    const std::optional<gx::Input> in = study_view(arg(1)).input(text(arg(2), "the name"));
    if (!in) {
      plhs[0] = none();
    } else {
      const char* fields[] = {"role", "bounds"};
      plhs[0] = mxCreateStructMatrix(1, 1, 2, fields);
      mxSetField(plhs[0], 0, "role", mxCreateString(in->role.c_str()));
      mxArray* bounds = none();
      if (in->bounds) {
        bounds = mxCreateDoubleMatrix(1, 2, mxREAL);
        mxGetPr(bounds)[0] = in->bounds->first;
        mxGetPr(bounds)[1] = in->bounds->second;
      }
      mxSetField(plhs[0], 0, "bounds", bounds);
    }
  } else if (cmd == "round_bits") {
    const std::optional<int64_t> bits = study_view(arg(1)).round_bits(text(arg(2), "the name"));
    plhs[0] = bits ? int64_scalar(*bits) : none();
  } else if (cmd == "relation") {
    const std::optional<gx::Relation> r = study_view(arg(1)).relation(text(arg(2), "the name"));
    if (!r) {
      plhs[0] = none();
    } else {
      const char* fields[] = {"of", "statistic", "q", "method", "withRespectTo"};
      plhs[0] = mxCreateStructMatrix(1, 1, 5, fields);
      mxSetField(plhs[0], 0, "of", mxCreateString(r->of.c_str()));
      mxSetField(plhs[0], 0, "statistic", text_out(r->statistic));
      mxSetField(plhs[0], 0, "q", r->q ? mxCreateDoubleScalar(*r->q) : none());
      mxSetField(plhs[0], 0, "method", text_out(r->method));
      mxSetField(plhs[0], 0, "withRespectTo", text_out(r->with_respect_to));
    }
  } else if (cmd == "component") {
    const std::optional<gx::Component> c = study_view(arg(1)).component(text(arg(2), "the name"));
    if (!c) {
      plhs[0] = none();
    } else {
      const char* fields[] = {"vector", "axis"};
      plhs[0] = mxCreateStructMatrix(1, 1, 2, fields);
      mxSetField(plhs[0], 0, "vector", mxCreateString(c->vector.c_str()));
      mxSetField(plhs[0], 0, "axis", mxCreateString(c->axis.c_str()));
    }
  } else if (cmd == "run_group") {
    plhs[0] = text_out(study_view(arg(1)).run_group(text(arg(2), "the name")));
  } else if (cmd == "attribution") {
    const std::optional<gx::Attribution> a = study_view(arg(1)).attribution();
    if (!a) {
      plhs[0] = none();
    } else {
      const char* fields[] = {"model", "query", "operations"};
      plhs[0] = mxCreateStructMatrix(1, 1, 3, fields);
      mxSetField(plhs[0], 0, "model", identity_out(a->model));
      mxSetField(plhs[0], 0, "query", identity_out(a->query));
      mxSetField(plhs[0], 0, "operations", operations_out(a->operations));
    }

  // Contracts.
  } else if (cmd == "identity") {
    plhs[0] = identity_out(owned<gx::Contract>(arg(1), "contract").identity());
  } else if (cmd == "parent_revision") {
    const std::optional<int64_t> parent = owned<gx::Contract>(arg(1), "contract").parent_revision();
    plhs[0] = parent ? int64_scalar(*parent) : none();
  } else if (cmd == "operations") {
    plhs[0] = operations_out(owned<gx::Contract>(arg(1), "contract").operations());
  } else if (cmd == "numbers") {
    const gx::Contract& c = owned<gx::Contract>(arg(1), "contract");
    const gx::NumbersView t = c.numbers(text(arg(2), "the operation"));
    // An operation stored without data has no dictionary to read.
    plhs[0] = t.handle() != nullptr ? numbers_out(t, "") : mxCreateStructMatrix(1, 1, 0, nullptr);
  } else if (cmd == "copy") {
    plhs[0] = mxCreateString(
        owned<gx::Contract>(arg(1), "contract").copy(text(arg(2), "the path"), options_in(arg(3))).c_str());
  } else if (cmd == "prepare_request") {
    // contract, query, rows, result_id, result_revision, options
    const gx::Contract& c = owned<gx::Contract>(arg(1), "contract");
    const gx::StudyView query = study_view(arg(2));
    const std::vector<int64_t> rows = ids(arg(3), "row IDs");
    const std::string id = text(arg(4), "the result_id");
    const int64_t revision = whole(arg(5), "the result revision");
    mxArray* out = new_handle();
    plhs[0] = hold(out, c.prepare_request(query, rows, id, revision, options_in(arg(6))));

  // Requests.
  } else if (cmd == "request_rows") {
    plhs[0] = int64_column(owned<gx::Request>(arg(1), "request").rows());
  } else if (cmd == "request_set_text") {
    // request, key, value ([] removes it)
    const std::string key = text(arg(2), "the key");
    owned<gx::Request>(arg(1), "request").set_text(key, text_or_none(arg(3), key));
  } else if (cmd == "request_set_notes") {
    owned<gx::Request>(arg(1), "request").set_notes(notes_in(arg(2)));
  } else if (cmd == "remarks") {
    plhs[0] = cell_column(owned<gx::Request>(arg(1), "request").remarks());
  } else if (cmd == "expected") {
    plhs[0] = expected_out(owned<gx::Request>(arg(1), "request").expected());
  } else if (cmd == "request_identity") {
    const gx::Request& r = owned<gx::Request>(arg(1), "request");
    const std::string which = text(arg(2), "the identity");
    if (which == "model") {
      plhs[0] = identity_out(r.model());
    } else if (which == "query") {
      plhs[0] = identity_out(r.query());
    } else if (which == "result") {
      plhs[0] = identity_out(r.result());
    } else {
      usage("the identity is model, query or result");
    }
  } else if (cmd == "publish") {
    // request, rows, answers, path, options
    const gx::Request& r = owned<gx::Request>(arg(1), "request");
    const std::vector<int64_t> rows = ids(arg(2), "row IDs");
    const std::vector<gx::Answer> answers = answers_in(arg(3));
    plhs[0] = mxCreateString(r.publish(rows, answers, text(arg(4), "the path"), options_in(arg(5))).c_str());
  } else {
    usage("unknown command \"" + cmd + "\"");
  }
}

// The core's message, after the path it concerns; the rule is in the
// identifier.
std::string message_of(const gamut::Error& x) {
  std::string m = x.what();
  const std::string ruled = x.rule() + ": ";
  if (!x.rule().empty() && m.compare(0, ruled.size(), ruled) == 0) m.erase(0, ruled.size());
  return x.path().empty() ? m : x.path() + ": " + m;
}

}  // namespace

void mexFunction(int nlhs, mxArray* plhs[], int nrhs, const mxArray* prhs[]) {
  static const bool at_exit = (mexAtExit(release_all), true);
  (void)at_exit;
  // The error is copied to fixed storage and every C++ object of the call is
  // gone before mexErrMsgIdAndTxt, which leaves without running destructors.
  static char id[64];
  static char message[4096];
  bool failed = false;
  {
    std::string i, m;
    try {
      dispatch(nlhs, plhs, nrhs, prhs);
    } catch (const Refusal& x) {
      failed = true;
      i = x.id;
      m = x.message;
    } catch (const gamut::Error& x) {
      failed = true;
      i = "gamutexchange:" + (x.rule().empty() ? std::string("error") : x.rule());
      m = message_of(x);
    } catch (const std::exception& x) {
      failed = true;
      i = "gamutexchange:error";
      m = x.what();
    }
    if (failed) {
      std::snprintf(id, sizeof id, "%s", i.c_str());
      std::snprintf(message, sizeof message, "%s", m.c_str());
    }
  }
  if (failed) mexErrMsgIdAndTxt(id, "%s", message);
}
