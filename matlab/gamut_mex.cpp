// The MATLAB gateway to the core: one MEX function dispatching on a command
// name to the C interface.  It converts between MATLAB's column-major arrays
// and the core's C order, numbers the files it opens and never uses a number
// twice, so a handle left from a closed file is refused and never means
// another, and turns every core error into a MATLAB error with identifier
// gamut:<rule>.  The calls for a study of either format are those of
// study_calls.hpp.
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "mex.h"
#include "gamut/gamut.h"
#include "study_calls.hpp"

namespace {

std::map<std::uint64_t, gamut_file*> g_files;
// Each live evaluation, with the model file it reads: freed before that file
// closes, whatever order MATLAB clears them in.
std::map<std::uint64_t, std::pair<gamut_evaluation*, gamut_file*>> g_evaluations;
std::uint64_t g_last = 0;   // the last number given to a file or an evaluation

void free_evaluations_of(gamut_file* model) {
  for (auto it = g_evaluations.begin(); it != g_evaluations.end();) {
    if (it->second.second == model) {
      gamut_evaluation_free(it->second.first);
      it = g_evaluations.erase(it);
    } else {
      ++it;
    }
  }
}

// An error for MATLAB, thrown so the stack unwinds and every guard below
// frees what it holds; mexFunction reports it once nothing is left to free
// (mexErrMsgIdAndTxt itself leaves without running destructors).
using study_calls::Refusal;

[[noreturn]] void raise(const gamut_error& e) {
  std::string msg = e.message;
  if (e.path[0]) msg = std::string(e.path) + ": " + msg;
  if (std::strcmp(e.rule, "E1") == 0) msg = study_calls::message_out(msg, e.path);   // the calls that gamut/2 has instead
  throw Refusal{std::string("gamut:") + (e.rule[0] ? e.rule : "error"), msg};
}

[[noreturn]] void usage(const std::string& why) { throw Refusal{"gamut:usage", why}; }

// Open handles keep the gateway loaded, so clear mex cannot orphan them;
// at exit, each is finished as close would, or abandoned.
void forget(std::uint64_t id) {
  g_files.erase(id);
  if (g_files.empty()) mexUnlock();
}

// The notice on opening a marked file, as the warning gamut:marking, so
// warning('off', 'gamut:marking') turns it off.  The core's sink only
// queues it: the warning is issued once the core has returned, so a warning
// made an error (warning('error', 'gamut:marking')) never crosses its frames.
std::vector<std::string> g_notices;

void warn_marking(const char*, const char* text, void*) { g_notices.emplace_back(text); }

// Issues the queued notices; the text is the format's argument, never the
// format, so a % in a marking is text.  A warning made an error is trapped
// and returned (the first, if several), for mexFunction to raise from an
// open; after a call that changed a file it is not raised, since the error
// would hide what was done, and the notice is printed instead.
mxArray* issue_notices(bool raise) {
  mxArray* raised = nullptr;
  std::vector<std::string> notices;
  notices.swap(g_notices);
  for (const std::string& text : notices) {
    // A marking can be turned off by its identifier; what a call has to say of
    // its own work has another.
    const std::string end = "---- end of portion marking ----";
    const bool marking = text.size() >= end.size() &&
                         text.compare(text.size() - end.size(), end.size(), end) == 0;
    mxArray* args[3] = {mxCreateString(marking ? "gamut:marking" : "gamut:remark"), mxCreateString("%s"),
                        mxCreateString(text.c_str())};
    mxArray* e = mexCallMATLABWithTrap(0, nullptr, 3, args, "warning");
    for (mxArray* a : args) mxDestroyArray(a);
    if (e == nullptr) continue;
    if (raise && raised == nullptr) {
      raised = e;
    } else {
      if (!raise) mexPrintf("%s\n", text.c_str());
      mxDestroyArray(e);
    }
  }
  return raised;
}

study_calls::Calls& study_commands();

void finish_open_files() {
  // The core outlives this gateway when another user loaded it.
  gamut_set_marking_notice(nullptr, nullptr);
  study_commands().close_all();
  for (const auto& kv : g_evaluations) gamut_evaluation_free(kv.second.first);
  g_evaluations.clear();
  for (const auto& kv : g_files) {
    gamut_error e{};
    if (gamut_close(kv.second, &e) != 0) gamut_abandon(kv.second, 0);
  }
  g_files.clear();
}

void check(int status, const gamut_error& e) {
  if (status != 0) raise(e);
}

// A string scalar ("x.gamut", the usual text since R2017a) as a char row.
mxArray* char_of_string(const mxArray* a, const char* what) {
  if (mxGetNumberOfElements(a) != 1) usage(std::string(what) + " must be one string");
  mxArray* in = const_cast<mxArray*>(a);
  mxArray* out = nullptr;
  if (mexCallMATLABWithTrap(1, &out, 1, &in, "char") != nullptr) usage(std::string(what) + " must be text");
  return out;
}

std::string text(const mxArray* a, const char* what) {
  if (a == nullptr) usage(std::string(what) + " is missing");
  if (mxIsClass(a, "string")) {
    mxArray* c = char_of_string(a, what);
    const std::string out = text(c, what);
    mxDestroyArray(c);
    return out;
  }
  if (mxIsEmpty(a)) return std::string();
  if (!mxIsChar(a)) usage(std::string(what) + " must be text");
  if (mxGetNumberOfDimensions(a) != 2 || mxGetM(a) != 1) {
    usage(std::string(what) + " must be one row of text; give the rows of a char matrix as cellstr(...)");
  }
  // C reads up to the first NUL, so text holding one would arrive cut short.
  const mxChar* chars = mxGetChars(a);
  // NULs that only pad the end of a fixed-width field cut nothing.
  mwSize n = mxGetNumberOfElements(a);
  while (n > 0 && chars[n - 1] == 0) --n;
  for (mwSize i = 0; i < n; ++i) {
    if (chars[i] == 0) usage(std::string(what) + " holds a NUL character, which no name or text may hold");
  }
  char* s = mxArrayToUTF8String(a);
  std::string out = s == nullptr ? std::string() : std::string(s);
  mxFree(s);
  return out;
}

// Integers given in any numeric class, converted by that class; a value that is
// not a whole number, or out of int64's range, is refused.
std::vector<int64_t> integers(const mxArray* a, const char* what) {
  if (a == nullptr || !mxIsNumeric(a) || mxIsComplex(a) || mxIsSparse(a)) {
    usage(std::string(what) + " must be full integer arrays");
  }
  const mwSize n = mxGetNumberOfElements(a);
  std::vector<int64_t> out(n);
  const void* d = mxGetData(a);
  for (mwSize i = 0; i < n; ++i) {
    switch (mxGetClassID(a)) {
      case mxDOUBLE_CLASS:
      case mxSINGLE_CLASS: {
        const double x = mxGetClassID(a) == mxDOUBLE_CLASS ? static_cast<const double*>(d)[i]
                                                           : static_cast<const float*>(d)[i];
        if (!(x == std::floor(x) && x >= -9.2233720368547758e18 && x < 9.2233720368547758e18)) {
          usage(std::string(what) + " must be whole numbers");
        }
        out[i] = static_cast<int64_t>(x);
        break;
      }
      case mxINT8_CLASS: out[i] = static_cast<const int8_t*>(d)[i]; break;
      case mxUINT8_CLASS: out[i] = static_cast<const uint8_t*>(d)[i]; break;
      case mxINT16_CLASS: out[i] = static_cast<const int16_t*>(d)[i]; break;
      case mxUINT16_CLASS: out[i] = static_cast<const uint16_t*>(d)[i]; break;
      case mxINT32_CLASS: out[i] = static_cast<const int32_t*>(d)[i]; break;
      case mxUINT32_CLASS: out[i] = static_cast<const uint32_t*>(d)[i]; break;
      case mxINT64_CLASS: out[i] = static_cast<const int64_t*>(d)[i]; break;
      case mxUINT64_CLASS: {
        const uint64_t u = static_cast<const uint64_t*>(d)[i];
        if (u > static_cast<uint64_t>(INT64_MAX)) usage(std::string(what) + " are out of range");
        out[i] = static_cast<int64_t>(u);
        break;
      }
      default: usage(std::string(what) + " must be integers");
    }
  }
  return out;
}

// mxGetData gives a complex array's real part alone, so one is refused, never
// cut down to it.
void real_only(const mxArray* a, const std::string& what, const char* rule) {
  if (mxIsComplex(a)) {
    throw Refusal{rule, what + ": complex values cannot be stored; store real(v) and imag(v) under names of their own"};
  }
}

// The core takes the values in C order, which gives a run's values on a grid,
// runs x nx x ny, to other sites than X(:) lists: each run's are one row.
void one_row_each(const mxArray* a, const std::string& what) {
  const mwSize* d = mxGetDimensions(a);
  int wide = 0;
  std::string size = std::to_string(d[0]);
  for (mwSize i = 1; i < mxGetNumberOfDimensions(a); ++i) {
    if (d[i] > 1) ++wide;
    size += " x " + std::to_string(d[i]);
  }
  if (wide > 1) {
    std::string turned = "1";
    for (mwSize i = mxGetNumberOfDimensions(a); i > 1; --i) turned += " " + std::to_string(i);
    throw Refusal{"gamut:E5", what + ": the values are " + size + "; give each run's in one row, in the order of the " +
                                  "sites. Where a grid's first axis varies fastest along them, that is " +
                                  "reshape(values, size(values, 1), []); where its last one does, " +
                                  "reshape(permute(values, [" + turned + "]), size(values, 1), [])"};
  }
}

// One int64 value, read only when there is exactly one.
int64_t one_int64(const mxArray* v) {
  if (mxGetNumberOfElements(v) != 1) usage("an int64 value is one number");
  return *static_cast<const int64_t*>(mxGetData(v));
}

// One integer of any integer class as int64 (a constant or a note), where a
// double would round a uint64 or int64 past 2^53.
bool is_integer(const mxArray* v) {
  return v != nullptr && !mxIsComplex(v) && (mxIsInt8(v) || mxIsUint8(v) || mxIsInt16(v) || mxIsUint16(v) ||
                          mxIsInt32(v) || mxIsUint32(v) || mxIsInt64(v) || mxIsUint64(v));
}
int64_t one_integer(const mxArray* v) {
  if (mxIsInt64(v)) return one_int64(v);
  if (mxGetNumberOfElements(v) != 1) usage("an integer value is one number");
  if (mxIsUint64(v)) {
    const uint64_t u = *static_cast<const uint64_t*>(mxGetData(v));
    if (u > static_cast<uint64_t>(INT64_MAX))
      throw Refusal{"gamut:E4", std::to_string(u) + " is above int64's range"};
    return static_cast<int64_t>(u);
  }
  return static_cast<int64_t>(mxGetScalar(v));    // int8 to uint32: exact as a double
}

// A model tree, freed on every path out, a thrown usage error included.
struct Tree {
  gamut_tree* t = nullptr;
  Tree() = default;
  Tree(const Tree&) = delete;
  Tree& operator=(const Tree&) = delete;
  ~Tree() {
    if (t != nullptr) gamut_tree_free(t);
  }
};

double scalar(const mxArray* a, const char* what) {
  if (a == nullptr || !mxIsNumeric(a) && !mxIsLogical(a) || mxGetNumberOfElements(a) != 1) {
    usage(std::string(what) + " must be a number");
  }
  real_only(a, what, "gamut:E4");
  return mxGetScalar(a);
}

// One whole number of any numeric class: a cast would drop a fraction.
int64_t whole(const mxArray* a, const char* what) {
  const std::vector<int64_t> v = integers(a, what);
  if (v.size() != 1) usage(std::string(what) + " is one whole number");
  return v[0];
}
int whole_int(const mxArray* a, const char* what) {
  const int64_t v = whole(a, what);
  if (v < INT_MIN || v > INT_MAX) usage(std::string(what) + " is out of range");
  return static_cast<int>(v);
}

std::uint64_t file_id(const mxArray* a) {
  // A study closed, or loaded from a saved workspace, holds no handle.
  if (a != nullptr && mxIsEmpty(a)) usage("the study is not open; open its file again with gamut.open");
  if (a == nullptr || !mxIsUint64(a) || mxGetNumberOfElements(a) != 1) usage("not a Gamut handle");
  const std::uint64_t id = *static_cast<const std::uint64_t*>(mxGetData(a));
  if (g_files.count(id) == 0) usage("the file is closed or the handle is not one Gamut made");
  return id;
}

gamut_file* file(const mxArray* a) { return g_files.at(file_id(a)); }

// A file of gamut/1 that is open here, for the calls that read a study of either
// format, which read it for as long as one call lasts.
gamut::OpenStudy study_of(const mxArray* a, const std::string& path) {
  gamut_study* s = nullptr;
  gamut_error e{};
  check(gamut_study_of(file(a), nullptr, path.c_str(), &s, &e), e);
  return gamut::OpenStudy(s);
}

study_calls::Calls& study_commands() {
  static study_calls::Calls calls(g_last, study_of, file);
  return calls;
}

std::uint64_t evaluation_id(const mxArray* a) {
  if (a == nullptr || !mxIsUint64(a) || mxGetNumberOfElements(a) != 1) usage("not a Gamut evaluation");
  return *static_cast<const std::uint64_t*>(mxGetData(a));
}

gamut_evaluation* evaluation(const mxArray* a) {
  const auto it = g_evaluations.find(evaluation_id(a));
  if (it == g_evaluations.end()) usage("the evaluation is over or the handle is not one Gamut made");
  return it->second.first;
}

// A handle's output is made before the file is acquired, so a MATLAB allocation
// failure (which leaves the MEX function at once) cannot strand an open file.
mxArray* new_handle() { return mxCreateNumericMatrix(1, 1, mxUINT64_CLASS, mxREAL); }

mxArray* handle_out(mxArray* out, gamut_file* f) {
  const std::uint64_t id = ++g_last;
  try {
    g_files.emplace(id, f);
  } catch (...) {
    gamut_abandon(f, 1);   // a file this handle created is removed; one opened is only closed
    throw;
  }
  if (g_files.size() == 1) mexLock();
  *static_cast<std::uint64_t*>(mxGetData(out)) = id;
  return out;
}

// A string array as a cell array of text.  The C interface does not promise a
// string array's size, so only the cells are counted.
mxArray* cells_of_strings(const mxArray* a, const std::string& what) {
  mxArray* in = const_cast<mxArray*>(a);
  mxArray *missing = nullptr, *cells = nullptr;
  if (mexCallMATLABWithTrap(1, &missing, 1, &in, "ismissing") != nullptr ||
      mexCallMATLABWithTrap(1, &cells, 1, &in, "cellstr") != nullptr) {
    usage(what + " must be text");
  }
  for (mwSize i = 0; i < mxGetNumberOfElements(missing); ++i) {   // cellstr would give it as ''
    if (mxGetLogicals(missing)[i]) usage(what + ": a string is missing; give its text");
  }
  mxDestroyArray(missing);
  return cells;
}

std::vector<std::string> cellstr(const mxArray* a, const char* what) {
  std::vector<std::string> out;
  if (a == nullptr) return out;
  if (mxIsClass(a, "string")) {   // one name per element
    mxArray* cells = cells_of_strings(a, what);
    out = cellstr(cells, what);
    mxDestroyArray(cells);
    return out;
  }
  if (mxIsEmpty(a)) return out;
  if (mxIsChar(a)) {
    out.push_back(text(a, what));
    return out;
  }
  if (!mxIsCell(a)) usage(std::string(what) + " must be a cell array of text");
  const mwSize n = mxGetNumberOfElements(a);
  for (mwSize i = 0; i < n; ++i) out.push_back(text(mxGetCell(a, i), what));
  return out;
}

std::vector<const char*> pointers(const std::vector<std::string>& v) {
  std::vector<const char*> out;
  for (const auto& s : v) out.push_back(s.c_str());
  return out;
}

mxArray* cell_out(gamut_strings* s) {
  const int64_t n = gamut_strings_count(s);
  mxArray* out = mxCreateCellMatrix(static_cast<mwSize>(n), 1);
  for (int64_t i = 0; i < n; ++i) {
    mxSetCell(out, static_cast<mwIndex>(i), mxCreateString(gamut_strings_get(s, i)));
  }
  gamut_strings_free(s);
  return out;
}

int dtype_code(mxClassID c) {
  switch (c) {
    case mxDOUBLE_CLASS: return GAMUT_FLOAT64;
    case mxSINGLE_CLASS: return GAMUT_FLOAT32;
    case mxINT64_CLASS: return GAMUT_INT64;
    case mxINT32_CLASS: return GAMUT_INT32;
    case mxUINT8_CLASS: return GAMUT_UINT8;
    case mxINT8_CLASS: return GAMUT_INT8;
    case mxLOGICAL_CLASS: return GAMUT_INT8;
    default: return -1;
  }
}

mxClassID class_of(int code) {
  switch (code) {
    case GAMUT_FLOAT64: return mxDOUBLE_CLASS;
    case GAMUT_FLOAT32: return mxSINGLE_CLASS;
    case GAMUT_INT64: return mxINT64_CLASS;
    case GAMUT_INT32: return mxINT32_CLASS;
    case GAMUT_UINT8: return mxUINT8_CLASS;
    case GAMUT_INT8: return mxINT8_CLASS;
    default: return mxDOUBLE_CLASS;
  }
}

std::size_t size_of(int code) {
  switch (code) {
    case GAMUT_FLOAT64: case GAMUT_INT64: return 8;
    case GAMUT_FLOAT32: case GAMUT_INT32: return 4;
    default: return 1;
  }
}

// C order with logical extents `dims` to a MATLAB array of the same extents.
mxArray* from_c_order(const unsigned char* src, const std::vector<int64_t>& dims, int code) {
  std::vector<mwSize> md(dims.begin(), dims.end());
  if (md.empty()) md = {1, 1};
  if (md.size() == 1) md.push_back(1);
  mxArray* out = mxCreateNumericArray(md.size(), md.data(), class_of(code), mxREAL);
  unsigned char* dst = static_cast<unsigned char*>(mxGetData(out));
  const std::size_t item = size_of(code);
  std::size_t total = 1;
  for (const auto d : dims) total *= static_cast<std::size_t>(d);
  if (dims.size() <= 1) {
    if (total) std::memcpy(dst, src, total * item);
    return out;
  }
  // index[k] runs over dims in C order; the MATLAB offset is column-major.
  std::vector<int64_t> index(dims.size(), 0);
  for (std::size_t c = 0; c < total; ++c) {
    std::size_t m = 0, stride = 1;
    for (std::size_t k = 0; k < dims.size(); ++k) {
      m += static_cast<std::size_t>(index[k]) * stride;
      stride *= static_cast<std::size_t>(dims[k]);
    }
    std::memcpy(dst + m * item, src + c * item, item);
    for (std::size_t k = dims.size(); k-- > 0;) {
      if (++index[k] < dims[k]) break;
      index[k] = 0;
    }
  }
  return out;
}

// A MATLAB array to C order, its extents as MATLAB gives them (trailing
// singleton extents beyond `rank` dropped).
std::vector<unsigned char> to_c_order(const mxArray* a, std::size_t rank, std::vector<int64_t>* dims) {
  if (mxIsSparse(a)) usage("a sparse array is not taken; give full(...)");
  const mwSize nd = mxGetNumberOfDimensions(a);
  const mwSize* md = mxGetDimensions(a);
  dims->assign(md, md + nd);
  while (dims->size() > rank && dims->back() == 1) dims->pop_back();
  while (dims->size() < rank) dims->push_back(1);
  const std::size_t item = mxGetElementSize(a);
  const std::size_t total = mxGetNumberOfElements(a);
  std::vector<unsigned char> out(total * item);
  const unsigned char* src = static_cast<const unsigned char*>(mxGetData(a));
  if (dims->size() <= 1) {
    if (total) std::memcpy(out.data(), src, total * item);
    return out;
  }
  std::vector<int64_t> index(dims->size(), 0);
  for (std::size_t c = 0; c < total; ++c) {
    std::size_t m = 0, stride = 1;
    for (std::size_t k = 0; k < dims->size(); ++k) {
      m += static_cast<std::size_t>(index[k]) * stride;
      stride *= static_cast<std::size_t>((*dims)[k]);
    }
    std::memcpy(out.data() + c * item, src + m * item, item);
    for (std::size_t k = dims->size(); k-- > 0;) {
      if (++index[k] < (*dims)[k]) break;
      index[k] = 0;
    }
  }
  return out;
}

// A selection from MATLAB: ':' (or nothing) for everything, [] for nothing,
// or 0-based positions as doubles or integers (the M layer converts from
// 1-based). [] is no positions, so a select that matched nothing reads nothing.
struct Sel {
  gamut_sel sel{};
  std::vector<int64_t> index;
  const gamut_sel* ptr() const { return &sel; }
};

Sel selection(const mxArray* a) {
  Sel s;
  s.sel.kind = GAMUT_SEL_ALL;
  if (a == nullptr) return s;
  if (mxIsChar(a)) {
    if (text(a, "positions") != ":") usage("positions are ':' for every one, or numbers");
    return s;
  }
  if (mxIsEmpty(a)) {
    s.sel.kind = GAMUT_SEL_INDEX;
    s.sel.count = 0;
    s.sel.index = nullptr;
    return s;
  }
  if (mxIsComplex(a) || !mxIsDouble(a) && !mxIsInt64(a)) usage("positions are real double or int64");
  const mwSize n = mxGetNumberOfElements(a);
  s.index.resize(n);
  for (mwSize i = 0; i < n; ++i) {
    if (mxIsInt64(a)) {
      s.index[i] = static_cast<int64_t*>(mxGetData(a))[i];
      continue;
    }
    const double v = mxGetPr(a)[i];
    // A double outside int64's range has no int64 value (undefined to cast).
    if (!(v == std::floor(v)) || v < -9.2e18 || v > 9.2e18) {
      usage("positions are whole numbers");
    }
    s.index[i] = static_cast<int64_t>(v);
  }
  s.sel.kind = GAMUT_SEL_INDEX;
  s.sel.index = s.index.data();
  s.sel.count = static_cast<int64_t>(n);
  return s;
}

// --- trees <-> structs ---------------------------------------------------------

void tree_from(gamut_tree* t, const std::string& prefix, const mxArray* value);

void tree_set(gamut_tree* t, const std::string& key, const mxArray* v) {
  gamut_error e{};
  if (v == nullptr) usage(key + " was never given a value; give it one, or remove the field");
  if (mxIsClass(v, "string")) {   // one string as text, several as a list
    mxArray* cells = cells_of_strings(v, key);
    tree_set(t, key, mxGetNumberOfElements(cells) == 1 ? mxGetCell(cells, 0) : cells);
    mxDestroyArray(cells);
    return;
  }
  real_only(v, key, "gamut:E18");
  if (mxIsClass(v, "missing")) {
    check(gamut_tree_set_null(t, key.c_str(), &e), e);
  } else if (mxIsStruct(v)) {
    check(gamut_tree_set_dict(t, key.c_str(), &e), e);
    tree_from(t, key, v);
  } else if (mxIsChar(v)) {
    check(gamut_tree_set_string(t, key.c_str(), text(v, key.c_str()).c_str(), &e), e);
  } else if (mxIsCell(v)) {
    if (!mxIsEmpty(v) && (mxGetNumberOfDimensions(v) != 2 || (mxGetM(v) != 1 && mxGetN(v) != 1))) {
      throw Refusal{"gamut:E18", key + ": text is stored as one list of strings; give one row or column"};
    }
    const auto items = cellstr(v, key.c_str());
    const auto p = pointers(items);
    check(gamut_tree_set_strings(t, key.c_str(), p.data(), static_cast<int64_t>(p.size()), &e), e);
  } else if (mxGetNumberOfElements(v) == 1 && (mxIsLogical(v) || mxIsDouble(v) || mxIsInt64(v))) {
    if (mxIsLogical(v)) {
      check(gamut_tree_set_bool(t, key.c_str(), mxIsLogicalScalarTrue(v) ? 1 : 0, &e), e);
    } else if (mxIsInt64(v)) {
      check(gamut_tree_set_int(t, key.c_str(), one_int64(v), &e), e);
    } else {
      check(gamut_tree_set_float(t, key.c_str(), mxGetScalar(v), &e), e);
    }
  } else {
    int code = dtype_code(mxGetClassID(v));
    if ((code != GAMUT_FLOAT64 && code != GAMUT_INT64 && code != GAMUT_INT32 && code != GAMUT_INT8) ||
        mxGetClassID(v) == mxINT8_CLASS) {   // int8 in a file is a boolean, a logical here
      usage(key + ": model data arrays are logical, int32, int64 or double");
    }
    std::vector<int64_t> dims;
    const mwSize nd = mxGetNumberOfDimensions(v);
    // A row or column vector is one axis.
    const mwSize* md = mxGetDimensions(v);
    std::size_t rank = nd;
    if (nd == 2 && (md[0] == 1 || md[1] == 1)) rank = 1;
    const auto bytes = to_c_order(v, rank, &dims);
    if (rank == 1) dims = {static_cast<int64_t>(mxGetNumberOfElements(v))};
    check(gamut_tree_set_array(t, key.c_str(), code, bytes.data(),
                             static_cast<int64_t>(mxGetNumberOfElements(v)), static_cast<int>(dims.size()),
                             dims.data(), &e),
          e);
  }
}

void tree_from(gamut_tree* t, const std::string& prefix, const mxArray* value) {
  if (!mxIsStruct(value) || mxGetNumberOfElements(value) != 1) usage("model numbers are a scalar struct");
  const int n = mxGetNumberOfFields(value);
  for (int i = 0; i < n; ++i) {
    const std::string name = mxGetFieldNameByNumber(value, i);
    const mxArray* v = mxGetFieldByNumber(value, 0, i);
    tree_set(t, prefix.empty() ? name : prefix + "/" + name, v);
  }
}

// The numbers of a stored nearest table (spec section 7.5), written with the
// exact ranks its layout needs, which a struct cannot carry (MATLAB has no
// one-axis or one-element arrays): columns as strings; lower and upper one
// axis; x points x columns; each output points first, one axis when it
// holds one value per point.  The core checks the layout; nothing here
// computes the model.
void nearest_tree(gamut_tree* t, const mxArray* numbers) {
  if (!mxIsStruct(numbers) || mxGetNumberOfElements(numbers) != 1) {
    usage("nearest numbers are a scalar struct");
  }
  auto field = [&](const char* name) {
    const mxArray* f = mxGetField(numbers, 0, name);
    if (f == nullptr) usage(std::string("nearest numbers need ") + name);
    return f;
  };
  gamut_error e{};
  auto doubles = [&](const mxArray* a, const char* what) {
    if (a == nullptr || !mxIsDouble(a) || mxIsComplex(a) || mxIsSparse(a)) {
      usage(std::string(what) + " is real full double");
    }
  };
  const auto columns = cellstr(field("columns"), "columns");
  const auto p = pointers(columns);
  check(gamut_tree_set_strings(t, "columns", p.data(), static_cast<int64_t>(p.size()), &e), e);
  for (const char* name : {"lower", "upper"}) {
    const mxArray* a = field(name);
    doubles(a, name);
    int64_t n = static_cast<int64_t>(mxGetNumberOfElements(a));
    check(gamut_tree_set_array(t, name, GAMUT_FLOAT64, mxGetData(a), n, 1, &n, &e), e);
  }
  // widths: optional, one whole number per column (spec section 7.5).
  if (const mxArray* w = mxGetField(numbers, 0, "widths"); w != nullptr && !mxIsEmpty(w)) {
    const std::vector<int64_t> widths = integers(w, "widths");
    int64_t n = static_cast<int64_t>(widths.size());
    check(gamut_tree_set_array(t, "widths", GAMUT_INT64, widths.data(), n, 1, &n, &e), e);
  }
  const mxArray* x = field("x");
  doubles(x, "x");
  {
    // x in C order in its own shape: the core refuses one that is not
    // points x columns.
    std::vector<int64_t> dims;
    const auto bytes = to_c_order(x, mxGetNumberOfDimensions(x), &dims);
    check(gamut_tree_set_array(t, "x", GAMUT_FLOAT64, bytes.data(), static_cast<int64_t>(mxGetNumberOfElements(x)),
                             static_cast<int>(dims.size()), dims.data(), &e),
          e);
  }
  check(gamut_tree_set_dict(t, "outputs", &e), e);
  const mxArray* outs = field("outputs");
  if (!mxIsStruct(outs) || mxGetNumberOfElements(outs) != 1) usage("outputs is a scalar struct");
  for (int i = 0; i < mxGetNumberOfFields(outs); ++i) {
    const std::string key = std::string("outputs/") + mxGetFieldNameByNumber(outs, i);
    const mxArray* v = mxGetFieldByNumber(outs, 0, i);
    doubles(v, key.c_str());
    const mwSize nd = mxGetNumberOfDimensions(v);
    const mwSize* md = mxGetDimensions(v);
    std::vector<int64_t> dims(md, md + nd);
    while (dims.size() > 1 && dims.back() == 1) dims.pop_back();
    std::vector<int64_t> c_dims;
    const auto bytes = to_c_order(v, dims.size(), &c_dims);
    check(gamut_tree_set_array(t, key.c_str(), GAMUT_FLOAT64, bytes.data(),
                             static_cast<int64_t>(mxGetNumberOfElements(v)), static_cast<int>(dims.size()),
                             dims.data(), &e),
          e);
  }
  // Only the fields above require ranks that MATLAB cannot express.
  const std::set<std::string> table = {"columns", "lower", "upper", "widths", "x", "outputs"};
  for (int i = 0; i < mxGetNumberOfFields(numbers); ++i) {
    const std::string key = mxGetFieldNameByNumber(numbers, i);
    if (!table.count(key)) tree_set(t, key, mxGetFieldByNumber(numbers, 0, i));
  }
}

mxArray* struct_from(const gamut_tree* t, const std::string& prefix);

mxArray* tree_value(const gamut_tree* t, const std::string& key) {
  gamut_error e{};
  int kind = 0;
  check(gamut_tree_kind(t, key.c_str(), &kind, &e), e);
  switch (kind) {
    case GAMUT_TREE_NULL: {
      mxArray* m = nullptr;
      if (mexCallMATLABWithTrap(1, &m, 0, nullptr, "missing") != nullptr) usage("cannot make a missing value");
      return m;
    }
    case GAMUT_TREE_BOOL:
    case GAMUT_TREE_INT:
    case GAMUT_TREE_FLOAT: {
      int64_t i = 0;
      double d = 0.0;
      check(gamut_tree_scalar(t, key.c_str(), &i, &d, &e), e);
      if (kind == GAMUT_TREE_BOOL) return mxCreateLogicalScalar(i != 0);
      if (kind == GAMUT_TREE_INT) {
        mxArray* m = mxCreateNumericMatrix(1, 1, mxINT64_CLASS, mxREAL);
        *static_cast<int64_t*>(mxGetData(m)) = i;
        return m;
      }
      return mxCreateDoubleScalar(d);
    }
    case GAMUT_TREE_STRING: {
      gamut_strings* s = nullptr;
      check(gamut_tree_strings(t, key.c_str(), &s, &e), e);
      mxArray* m = mxCreateString(gamut_strings_get(s, 0));
      gamut_strings_free(s);
      return m;
    }
    case GAMUT_TREE_STRINGS: {
      gamut_strings* s = nullptr;
      check(gamut_tree_strings(t, key.c_str(), &s, &e), e);
      return cell_out(s);
    }
    case GAMUT_TREE_DICT: return struct_from(t, key);
    default: {
      int dtype = 0, rank = 0;
      int64_t shape[8];
      check(gamut_tree_array_info(t, key.c_str(), &dtype, &rank, shape, 8, &e), e);
      std::vector<int64_t> dims(shape, shape + rank);
      std::size_t total = 1;
      for (const auto d : dims) total *= static_cast<std::size_t>(d);
      std::vector<unsigned char> bytes(total * size_of(dtype));
      check(gamut_tree_array(t, key.c_str(), bytes.data(), static_cast<int64_t>(bytes.size()), &e), e);
      if (rank == 1) dims.push_back(1);   // a column
      mxArray* m = from_c_order(bytes.data(), dims, dtype);
      if (dtype == GAMUT_INT8) {
        mxArray* l = nullptr;
        if (mexCallMATLABWithTrap(1, &l, 1, &m, "logical") != nullptr) usage("cannot make a logical array");
        return l;
      }
      return m;
    }
  }
}

mxArray* struct_from(const gamut_tree* t, const std::string& prefix) {
  gamut_error e{};
  gamut_strings* keys = nullptr;
  check(gamut_tree_keys(t, prefix.c_str(), &keys, &e), e);
  const int64_t n = gamut_strings_count(keys);
  std::vector<std::string> names;
  for (int64_t i = 0; i < n; ++i) names.push_back(gamut_strings_get(keys, i));
  gamut_strings_free(keys);
  std::vector<const char*> p = pointers(names);
  mxArray* out = mxCreateStructMatrix(1, 1, static_cast<int>(p.size()), p.data());
  for (std::size_t i = 0; i < names.size(); ++i) {
    mxSetFieldByNumber(out, 0, static_cast<int>(i),
                       tree_value(t, prefix.empty() ? names[i] : prefix + "/" + names[i]));
  }
  return out;
}

}  // namespace

static void dispatch(int nlhs, mxArray* plhs[], int nrhs, const mxArray* prhs[]) {
  if (nrhs < 1) usage("gamut_mex(command, ...)");
  const std::string cmd = text(prhs[0], "command");
  auto arg = [&](int i) -> const mxArray* { return i < nrhs ? prhs[i] : nullptr; };
  gamut_error e{};
  for (int i = 1; i < nrhs; ++i) {   // nothing Gamut takes is sparse; its storage is compressed
    if (mxIsSparse(prhs[i])) usage("a sparse array is not taken; give full(...)");
  }

  if (study_commands().run(cmd, nlhs, plhs, nrhs, prhs)) return;
  if (cmd == "version") {
    plhs[0] = mxCreateString(gamut_version());
  } else if (cmd == "open" || cmd == "open_append") {
    gamut_file* f = nullptr;
    const std::string path = text(arg(1), "path");
    mxArray* out = new_handle();
    check(cmd == "open" ? gamut_open(path.c_str(), &f, &e) : gamut_open_append(path.c_str(), &f, &e), e);
    plhs[0] = handle_out(out, f);
  } else if (cmd == "create" || cmd == "create_model") {
    gamut_file* f = nullptr;
    const std::string path = text(arg(1), "path"), writer = text(arg(2), "writer");
    const std::string kind = text(arg(3), "mesh kind"), per = text(arg(4), "per");
    mxArray* out = new_handle();
    check(cmd == "create" ? gamut_create(path.c_str(), writer.c_str(), kind.c_str(), per.c_str(), &f, &e)
                          : gamut_create_model(path.c_str(), writer.c_str(), kind.c_str(), per.c_str(), &f, &e),
          e);
    plhs[0] = handle_out(out, f);
  } else if (cmd == "close") {
    const std::uint64_t id = file_id(arg(1));
    gamut_file* f = g_files.at(id);
    free_evaluations_of(f);
    study_commands().release_writers_of(id);   // the runs they added are the file's
    const int status = gamut_close(f, &e);
    // A refused close keeps the handle open (fix and close again, or abandon).
    if (status == 0) forget(id);
    check(status, e);
  } else if (cmd == "abandon") {
    const std::uint64_t id = file_id(arg(1));
    gamut_file* f = g_files.at(id);
    free_evaluations_of(f);
    study_commands().release_writers_of(id);
    forget(id);
    gamut_abandon(f, nrhs > 2 && mxIsLogicalScalarTrue(prhs[2]) ? 1 : 0);
  } else if (cmd == "info" || cmd == "names" || cmd == "table") {
    gamut_strings* s = nullptr;
    const std::string key = text(arg(2), "key");
    if (cmd == "info") check(gamut_info(file(arg(1)), key.c_str(), &s, &e), e);
    if (cmd == "names") check(gamut_names(file(arg(1)), key.c_str(), &s, &e), e);
    if (cmd == "table") check(gamut_table(file(arg(1)), key.c_str(), &s, &e), e);
    plhs[0] = cell_out(s);
  } else if (cmd == "describe") {
    gamut_strings *k = nullptr, *v = nullptr;
    check(gamut_describe(file(arg(1)), text(arg(2), "name").c_str(), &k, &v, &e), e);
    plhs[0] = cell_out(k);
    plhs[1] = cell_out(v);
  } else if (cmd == "related") {
    gamut_strings *t = nullptr, *k = nullptr, *n = nullptr;
    check(gamut_related(file(arg(1)), text(arg(2), "name").c_str(), &t, &k, &n, &e), e);
    plhs[0] = cell_out(t);
    plhs[1] = cell_out(k);
    plhs[2] = cell_out(n);
  } else if (cmd == "read") {
    gamut_file* f = file(arg(1));
    const std::string name = text(arg(2), "name");
    const Sel rows = selection(arg(3)), sites = selection(arg(4));
    const int code = static_cast<int>(scalar(arg(5), "dtype"));
    int64_t shape[4];
    int rank = 0;
    check(gamut_shape(f, name.c_str(), rows.ptr(), sites.ptr(), &rank, shape, 4, &e), e);
    std::vector<int64_t> dims(shape, shape + rank);
    std::size_t total = 1;
    for (const auto d : dims) total *= static_cast<std::size_t>(d);
    std::vector<unsigned char> buf(total * size_of(code));
    check(gamut_read(f, name.c_str(), rows.ptr(), sites.ptr(), code, buf.data(),
                   static_cast<int64_t>(buf.size()), &e),
          e);
    if (dims.size() == 1) dims.push_back(1);   // a column per run
    plhs[0] = from_c_order(buf.data(), dims, code);
  } else if (cmd == "outside") {
    gamut_file* f = file(arg(1));
    const std::string name = text(arg(2), "name");
    const Sel rows = selection(arg(3));
    int64_t shape[4];
    int rank = 0;
    check(gamut_shape(f, name.c_str(), rows.ptr(), nullptr, &rank, shape, 4, &e), e);
    // Sized as a read of the parameter (rows) or array (rows x length); for
    // any other name the core refuses.
    std::vector<int64_t> dims(shape, shape + (rank >= 1 ? rank : 0));
    std::size_t total = dims.empty() ? 0 : 1;
    for (const auto d : dims) total *= static_cast<std::size_t>(d);
    std::vector<double> buf(total);
    check(gamut_outside(f, name.c_str(), rows.ptr(), buf.data(),
                        static_cast<int64_t>(buf.size() * sizeof(double)), &e),
          e);
    if (dims.size() == 1) dims.push_back(1);   // a column per run
    if (dims.empty()) dims = {0, 1};
    plhs[0] = from_c_order(reinterpret_cast<const unsigned char*>(buf.data()), dims, GAMUT_FLOAT64);
  } else if (cmd == "label_names") {
    gamut_strings* s = nullptr;
    const Sel rows = selection(arg(3));
    check(gamut_label_names(file(arg(1)), text(arg(2), "label").c_str(), rows.ptr(), &s, &e), e);
    plhs[0] = cell_out(s);
  } else if (cmd == "select") {
    gamut_file* f = file(arg(1));
    gamut_strings* s = nullptr;
    check(gamut_info(f, "row_count", &s, &e), e);
    const int64_t rows = std::stoll(gamut_strings_get(s, 0));
    gamut_strings_free(s);
    // The core refuses a file of more rows than a selection scans (2^27,
    // docs/security.md) before it fills a buffer, so none larger is made.
    const bool scanned = rows > 0 && rows <= (int64_t(1) << 27);
    std::vector<int64_t> out(static_cast<std::size_t>(scanned ? rows : 1));
    int64_t n = 0;
    check(gamut_select(f, text(arg(2), "where").c_str(), out.data(), static_cast<int64_t>(out.size()), &n, &e), e);
    plhs[0] = mxCreateNumericMatrix(static_cast<mwSize>(n), 1, mxINT64_CLASS, mxREAL);
    if (n) std::memcpy(mxGetData(plhs[0]), out.data(), static_cast<std::size_t>(n) * 8);
  } else if (cmd == "set_compression") {
    check(gamut_set_compression(file(arg(1)), static_cast<int>(scalar(arg(2), "gzip level")),
                                static_cast<int>(scalar(arg(3), "shuffle")), &e),
          e);
  } else if (cmd == "set_threads") {
    check(gamut_set_threads(file(arg(1)), whole_int(arg(2), "threads"), &e), e);
  } else if (cmd == "validate") {
    gamut_report* r = nullptr;
    check(gamut_validate(text(arg(1), "path").c_str(), &r, &e), e);
    const int64_t n = gamut_report_count(r);
    const char* fields[] = {"rule", "severity", "path", "message"};
    plhs[0] = mxCreateStructMatrix(static_cast<mwSize>(n), 1, 4, fields);
    for (int64_t i = 0; i < n; ++i) {
      const char *rule, *sev, *path, *msg;
      gamut_report_get(r, i, &rule, &sev, &path, &msg);
      mxSetField(plhs[0], static_cast<mwIndex>(i), "rule", mxCreateString(rule));
      mxSetField(plhs[0], static_cast<mwIndex>(i), "severity", mxCreateString(sev));
      mxSetField(plhs[0], static_cast<mwIndex>(i), "path", mxCreateString(path));
      mxSetField(plhs[0], static_cast<mwIndex>(i), "message", mxCreateString(msg));
    }
    gamut_report_free(r);
  } else if (cmd == "set_attribute") {
    check(gamut_set_attribute(file(arg(1)), text(arg(2), "name").c_str(), text(arg(3), "value").c_str(), &e), e);
  } else if (cmd == "declare_parameter") {
    // f, name, role, units, dtype, hasBounds, lower, upper, runGroup
    check(gamut_declare_parameter(file(arg(1)), text(arg(2), "name").c_str(), text(arg(3), "role").c_str(),
                                text(arg(4), "units").c_str(), static_cast<int>(scalar(arg(5), "dtype")),
                                static_cast<int>(scalar(arg(6), "hasBounds")), scalar(arg(7), "lower"),
                                scalar(arg(8), "upper"), text(arg(9), "run_group").c_str(), &e),
          e);
  } else if (cmd == "declare_array") {
    // f, name, role, units, length, dtype, hasBounds, lower, upper
    check(gamut_declare_array(file(arg(1)), text(arg(2), "name").c_str(), text(arg(3), "role").c_str(),
                              text(arg(4), "units").c_str(), whole(arg(5), "length"),
                              static_cast<int>(scalar(arg(6), "dtype")), static_cast<int>(scalar(arg(7), "hasBounds")),
                              scalar(arg(8), "lower"), scalar(arg(9), "upper"), &e),
          e);
  } else if (cmd == "declare_label" || cmd == "declare_mesh_label") {
    const auto cats = cellstr(arg(4), "categories");
    const auto p = pointers(cats);
    const std::string name = text(arg(2), "name"), roleOrAt = text(arg(3), "role");
    if (cmd == "declare_label") {
      check(gamut_declare_label(file(arg(1)), name.c_str(), roleOrAt.c_str(), p.data(),
                              static_cast<int64_t>(p.size()), &e), e);
    } else {
      check(gamut_declare_mesh_label(file(arg(1)), name.c_str(), roleOrAt.c_str(), p.data(),
                                   static_cast<int64_t>(p.size()), &e), e);
    }
  } else if (cmd == "declare_result") {
    // f, name, where, units, dtype, of, statistic, hasQ, q, method, wrt, axis, vector, roundBits, model, output
    const auto bits = integers(arg(14), "round_bits");
    if (bits.size() != 1 || bits[0] < INT_MIN || bits[0] > INT_MAX)
      usage("round_bits must be one integer in C int range");
    check(gamut_declare_result(file(arg(1)), text(arg(2), "name").c_str(), text(arg(3), "where").c_str(),
                             text(arg(4), "units").c_str(), static_cast<int>(scalar(arg(5), "dtype")),
                             text(arg(6), "of").c_str(), text(arg(7), "statistic").c_str(),
                             static_cast<int>(scalar(arg(8), "hasQ")), scalar(arg(9), "q"),
                             text(arg(10), "method").c_str(), text(arg(11), "with_respect_to").c_str(),
                             text(arg(12), "axis").c_str(), text(arg(13), "vector").c_str(),
                             static_cast<int>(bits[0]), text(arg(15), "model").c_str(),
                             text(arg(16), "output").c_str(), &e),
          e);
  } else if (cmd == "declare_coordinates") {
    check(gamut_declare_coordinates(file(arg(1)), text(arg(2), "units").c_str(),
                                  static_cast<int>(scalar(arg(3), "dtype")),
                                  whole_int(arg(4), "axes"),
                                  text(arg(5), "model").c_str(), text(arg(6), "output").c_str(), &e),
          e);
  } else if (cmd == "set_constant") {
    const mxArray* v = arg(4);
    if (is_integer(v)) {
      check(gamut_set_constant(file(arg(1)), text(arg(2), "name").c_str(), text(arg(3), "units").c_str(),
                             GAMUT_INT64, 0.0, one_integer(v), &e), e);
    } else {
      check(gamut_set_constant(file(arg(1)), text(arg(2), "name").c_str(), text(arg(3), "units").c_str(),
                             GAMUT_FLOAT64, scalar(v, "value"), 0, &e), e);
    }
  } else if (cmd == "set_generalisation_group") {
    check(gamut_set_generalisation_group(file(arg(1)), text(arg(2), "label").c_str(), &e), e);
  } else if (cmd == "geometry_begin") {
    check(gamut_geometry_begin(file(arg(1)), &e), e);
  } else if (cmd == "geometry_points") {
    // points: nodes x axes (MATLAB), or [] with n_nodes and axes
    gamut_file* f = file(arg(1));
    const mxArray* p = arg(2);
    if (p == nullptr || mxIsEmpty(p)) {
      check(gamut_geometry_points(f, GAMUT_FLOAT64, nullptr, 0, whole(arg(3), "nNodes"),
                                whole_int(arg(4), "axes"), &e), e);
    } else {
      const int code = dtype_code(mxGetClassID(p));
      if (code != GAMUT_FLOAT64 && code != GAMUT_FLOAT32) usage("points are double or single");
      real_only(p, "coordinates", "gamut:E4");
      std::vector<int64_t> dims;
      const auto bytes = to_c_order(p, 2, &dims);
      // The count is the array's own, so an array of more axes than two is refused.
      check(gamut_geometry_points(f, code, bytes.data(), static_cast<int64_t>(mxGetNumberOfElements(p)),
                                dims[0], static_cast<int>(dims[1]), &e), e);
    }
  } else if (cmd == "geometry_cells") {
    // types (uint8), offsets (int64), connectivity (int64, 0-based as VTK)
    std::vector<uint8_t> types;
    for (const auto v : integers(arg(2), "cell types")) {
      if (v < 0 || v > 255) usage("cell types are 0 to 255");
      types.push_back(static_cast<uint8_t>(v));
    }
    const std::vector<int64_t> offsets = integers(arg(3), "cell offsets");
    const std::vector<int64_t> conn = integers(arg(4), "connectivity");
    check(gamut_geometry_cells(file(arg(1)), types.data(), static_cast<int64_t>(types.size()), offsets.data(),
                             static_cast<int64_t>(offsets.size()), conn.data(),
                             static_cast<int64_t>(conn.size()), &e),
          e);
  } else if (cmd == "geometry_label") {
    const std::vector<int64_t> v = integers(arg(3), "mesh-label codes");
    check(gamut_geometry_label(file(arg(1)), text(arg(2), "name").c_str(), v.data(), static_cast<int64_t>(v.size()), &e), e);
  } else if (cmd == "set_mesh") {
    check(gamut_set_mesh(file(arg(1)), &e), e);
  } else if (cmd == "batch_begin") {
    check(gamut_batch_begin(file(arg(1)), whole(arg(2), "rows"), &e), e);
  } else if (cmd == "batch_values") {
    // values: a column per run, or rows x sites for a field
    const mxArray* v = arg(3);
    const int code = dtype_code(mxGetClassID(v));
    const std::string name = text(arg(2), "name");
    if (code < 0 || mxIsLogical(v)) {
      usage(name + ": values are double, single, int64, int32, int8 or uint8, not " + mxGetClassName(v) +
            (mxIsNumeric(v) ? "; convert them with double or int64" : ""));
    }
    real_only(v, name, "gamut:E4");
    one_row_each(v, name);
    std::vector<int64_t> dims;
    const auto bytes = to_c_order(v, mxGetNumberOfDimensions(v), &dims);
    // A vector, row or column, is flat; anything else has a first axis.
    const mwSize* md = mxGetDimensions(v);
    const bool vector = mxGetNumberOfDimensions(v) == 2 && (md[0] == 1 || md[1] == 1);
    const int64_t first = vector ? 0 : static_cast<int64_t>(md[0]);
    check(gamut_batch_values(file(arg(1)), name.c_str(), code, bytes.data(), first,
                           static_cast<int64_t>(mxGetNumberOfElements(v)), &e),
          e);
  } else if (cmd == "batch_names") {
    const std::string label = text(arg(2), "label");
    const auto names = cellstr(arg(3), (label + ": a name").c_str());
    const auto p = pointers(names);
    check(gamut_batch_names(file(arg(1)), label.c_str(), p.data(), static_cast<int64_t>(p.size()), &e), e);
  } else if (cmd == "batch_geometry_for_row") {
    check(gamut_batch_geometry_for_row(file(arg(1)), &e), e);
  } else if (cmd == "batch_geometry_for_member") {
    check(gamut_batch_geometry_for_member(file(arg(1)), text(arg(2), "member").c_str(), &e), e);
  } else if (cmd == "batch_commit") {
    int64_t first = 0;
    check(gamut_batch_commit(file(arg(1)), &first, &e), e);
    // int64, as getRowIds reads it: a double would round an id past 2^53.
    plhs[0] = mxCreateNumericMatrix(1, 1, mxINT64_CLASS, mxREAL);
    *static_cast<int64_t*>(mxGetData(plhs[0])) = first;
  } else if (cmd == "flush") {
    check(gamut_flush(file(arg(1)), &e), e);
  } else if (cmd == "set_note") {
    gamut_file* f = file(arg(1));
    const std::string key = text(arg(2), "key");
    const mxArray* v = arg(3);
    if (v != nullptr && (mxIsChar(v) || mxIsClass(v, "string"))) {
      check(gamut_set_note_text(f, key.c_str(), text(v, "value").c_str(), &e), e);
    } else if (is_integer(v)) {
      check(gamut_set_note_int(f, key.c_str(), one_integer(v), &e), e);
    } else {
      check(gamut_set_note_float(f, key.c_str(), scalar(v, "value"), &e), e);
    }
  } else if (cmd == "model_numbers") {
    Tree t;
    check(gamut_model_numbers(file(arg(1)), text(arg(2), "id").c_str(), &t.t, &e), e);
    plhs[0] = struct_from(t.t, "");
  } else if (cmd == "add_model") {
    // f, id, type, inputs, numbers (struct), repr
    Tree t;
    check(gamut_tree_new(&t.t, &e), e);
    if (text(arg(3), "type") == "nearest") {
      nearest_tree(t.t, arg(5));
    } else {
      tree_from(t.t, "", arg(5));
    }
    const auto inputs = cellstr(arg(4), "inputs");
    const auto p = pointers(inputs);
    check(gamut_add_model(file(arg(1)), text(arg(2), "id").c_str(), text(arg(3), "type").c_str(),
                          p.data(), static_cast<int64_t>(p.size()), t.t, text(arg(6), "repr").c_str(), &e),
          e);
  } else if (cmd == "marking_notice") {
    // The warning again, and every file shown anew (what a checker needs).
    gamut_set_marking_notice(warn_marking, nullptr);
  } else if (cmd == "notices") {
    // Loads this gateway, whose sink the core's notices go to whichever
    // gateway opens the file, and issues those that wait, below. With a
    // second argument a file was written, and none is raised as an error.
  } else if (cmd == "append" || cmd == "append_files") {
    int64_t n = 0;
    const std::string dst = text(arg(1), "dst");
    const auto srcs = cmd == "append" ? std::vector<std::string>{text(arg(2), "src")} : cellstr(arg(2), "src");
    std::vector<const char*> paths;
    for (const std::string& s : srcs) paths.push_back(s.c_str());
    gamut_exchange_options* o = nullptr;
    check(gamut_exchange_options_new(&o, &e), e);
    std::unique_ptr<gamut_exchange_options, decltype(&gamut_exchange_options_release)> guard(o, gamut_exchange_options_release);
    const auto set = [&](const char* key, const mxArray* value) {
      if (!value || (mxIsDouble(value) && mxIsEmpty(value))) return;
      check(gamut_exchange_options_set(o, key, text(value, key).c_str(), &e), e);
    };
    set("marking", arg(3));
    set("marking_from", arg(4));
    if (arg(5)) {
      if (!mxIsLogicalScalar(arg(5))) usage("FillMissingResults is true or false");
      if (mxIsLogicalScalarTrue(arg(5))) check(gamut_exchange_options_set(o, "fill_missing_results", "1", &e), e);
    }
    if (arg(6)) {
      if (!mxIsLogicalScalar(arg(6))) usage("Strict is true or false");
      if (mxIsLogicalScalarTrue(arg(6))) check(gamut_exchange_options_set(o, "strict", "1", &e), e);
    }
    gamut_strings* remarks = nullptr;
    check(gamut_append_files_with(dst.c_str(), paths.data(), static_cast<int64_t>(paths.size()), o, &n,
                                  nlhs > 1 ? &remarks : nullptr, &e), e);
    if (nlhs > 1) plhs[1] = cell_out(remarks);
    plhs[0] = mxCreateDoubleScalar(static_cast<double>(n));
  } else if (cmd == "extract") {
    const Sel rows = selection(arg(3));   // ':' every row, [] none
    check(gamut_extract(text(arg(1), "src").c_str(), text(arg(2), "dst").c_str(), rows.ptr(), &e), e);
  } else if (cmd == "write_copy") {
    check(gamut_write_copy(text(arg(1), "src").c_str(), text(arg(2), "dst").c_str(), &e), e);
  } else if (cmd == "evaluation_begin_external") {
    gamut_file* m = file(arg(1));
    const std::string path = text(arg(3), "path");
    mxArray* out = new_handle();
    gamut_evaluation* ev = nullptr;
    check(gamut_evaluation_begin_external(m, one_integer(arg(2)), path.c_str(), &ev, &e), e);
    const std::uint64_t id = ++g_last;
    try {
      g_evaluations.emplace(id, std::make_pair(ev, m));
    } catch (...) {
      gamut_evaluation_free(ev);
      throw;
    }
    *static_cast<std::uint64_t*>(mxGetData(out)) = id;
    plhs[0] = out;
  } else if (cmd == "evaluation_free") {
    const auto it = g_evaluations.find(evaluation_id(arg(1)));
    if (it != g_evaluations.end()) {
      gamut_evaluation_free(it->second.first);
      g_evaluations.erase(it);
    }
  } else if (cmd == "evaluation_values" || cmd == "evaluation_coordinates") {
    const mxArray* v = arg(cmd == "evaluation_values" ? 3 : 2);
    const int code = dtype_code(mxGetClassID(v));
    if (code < 0 || mxIsLogical(v) || mxIsComplex(v) || mxIsSparse(v)) usage("values are real full numeric");
    std::vector<int64_t> dims;
    const auto bytes = to_c_order(v, mxGetNumberOfDimensions(v), &dims);
    const auto count = static_cast<int64_t>(mxGetNumberOfElements(v));
    gamut_evaluation* ev = evaluation(arg(1));
    check(cmd == "evaluation_values"
              ? gamut_evaluation_values(ev, text(arg(2), "name").c_str(), code, bytes.data(), count, &e)
              : gamut_evaluation_coordinates_array(ev, code, bytes.data(), count,
                                                   static_cast<int>(dims.size()), dims.data(), &e),
          e);
  } else if (cmd == "evaluation_array") {
    // ev, name, values: rows x length (a 1 x length row is one row)
    const mxArray* v = arg(3);
    const int code = dtype_code(mxGetClassID(v));
    if (code < 0 || mxIsLogical(v) || mxIsComplex(v) || mxIsSparse(v)) usage("values are real full numeric");
    const std::string name = text(arg(2), "name");
    one_row_each(v, name);
    std::vector<int64_t> dims;
    const auto bytes = to_c_order(v, mxGetNumberOfDimensions(v), &dims);
    check(gamut_evaluation_array(evaluation(arg(1)), name.c_str(), code, bytes.data(),
                                 static_cast<int64_t>(mxGetDimensions(v)[0]),
                                 static_cast<int64_t>(mxGetNumberOfElements(v)), &e),
          e);
  } else if (cmd == "evaluation_names") {
    const auto names = cellstr(arg(3), "names");
    const auto p = pointers(names);
    check(gamut_evaluation_names(evaluation(arg(1)), text(arg(2), "name").c_str(), p.data(),
                                 static_cast<int64_t>(p.size()), &e),
          e);
  } else if (cmd == "evaluation_ready") {
    gamut_strings *w = nullptr, *m = nullptr;
    check(gamut_evaluation_ready(evaluation(arg(1)), &w, &m, &e), e);
    plhs[0] = cell_out(w);
    plhs[1] = cell_out(m);
  } else if (cmd == "evaluation_requests") {
    gamut_strings *o = nullptr, *k = nullptr, *y = nullptr;
    check(gamut_evaluation_requests(evaluation(arg(1)), text(arg(2), "model").c_str(), &o, &k, &y, &e), e);
    plhs[0] = cell_out(o);
    plhs[1] = cell_out(k);
    plhs[2] = cell_out(y);
  } else if (cmd == "evaluation_input") {
    gamut_evaluation* ev = evaluation(arg(1));
    const std::string name = text(arg(2), "name");
    int code = 0, rank = 0;
    int64_t shape[3];
    check(gamut_evaluation_input_info(ev, name.c_str(), &code, &rank, shape, 3, &e), e);
    std::vector<int64_t> dims(shape, shape + rank);
    std::size_t total = 1;
    for (const auto d : dims) total *= static_cast<std::size_t>(d);
    std::vector<unsigned char> bytes(total * size_of(code));
    check(gamut_evaluation_input(ev, name.c_str(), bytes.data(), static_cast<int64_t>(bytes.size()), &e), e);
    plhs[0] = from_c_order(bytes.data(), dims, code);
  } else if (cmd == "evaluation_answer") {
    // values: a column per row, rows x sites for a field, rows x nodes x axes for coordinates
    // as given: the core converts it as written values
    const mxArray* v = arg(6);
    const int code = dtype_code(mxGetClassID(v));
    if (code < 0 || mxIsLogical(v) || mxIsComplex(v) || mxIsSparse(v)) usage("an answer is real full numeric");
    std::vector<int64_t> dims;
    const auto bytes = to_c_order(v, mxGetNumberOfDimensions(v), &dims);
    check(gamut_evaluation_answer_array(evaluation(arg(1)), text(arg(2), "model").c_str(),
                                        text(arg(3), "output").c_str(), text(arg(4), "kind").c_str(),
                                        text(arg(5), "key").c_str(), code, bytes.data(),
                                        static_cast<int64_t>(mxGetNumberOfElements(v)),
                                        static_cast<int>(dims.size()), dims.data(), &e),
          e);
  } else if (cmd == "evaluation_finish") {
    check(gamut_evaluation_finish(evaluation(arg(1)), &e), e);
  } else {
    usage("unknown command \"" + cmd + "\"");
  }
}

void mexFunction(int nlhs, mxArray* plhs[], int nrhs, const mxArray* prhs[]) {
  static const bool at_exit =
      (mexAtExit(finish_open_files), gamut_set_marking_notice(warn_marking, nullptr), true);
  (void)at_exit;
  // The error is copied to fixed storage and every C++ object is gone before
  // mexErrMsgIdAndTxt, which leaves without running destructors.
  static char id[64];
  static char message[4096];
  // The last number given before the call, so that a call whose notice is
  // raised as an error closes what it opened rather than leaving it to exit.
  static std::uint64_t before;
  bool failed = false, opens = false;
  {
    before = g_last;
    if (nrhs > 0 && mxIsChar(prhs[0])) {
      char* c = mxArrayToString(prhs[0]);
      opens = c != nullptr && (std::strcmp(c, "open") == 0 || std::strcmp(c, "open_append") == 0 ||
                             (std::strcmp(c, "notices") == 0 && nrhs == 1));
      mxFree(c);
    }
    std::string i, m;
    try {
      dispatch(nlhs, plhs, nrhs, prhs);
    } catch (const Refusal& x) {
      failed = true;
      i = x.id;
      m = x.message;
    } catch (const std::exception& x) {
      failed = true;
      i = "gamut:error";
      m = x.what();
    }
    if (failed) {
      std::snprintf(id, sizeof id, "%s", i.c_str());
      std::snprintf(message, sizeof message, "%s", m.c_str());
    }
  }
  // On failure too: a refused append opened both files.  Only an open,
  // which changed nothing, fails for a notice made an error.
  mxArray* raised = issue_notices(opens && !failed);
  if (failed) {
    if (raised != nullptr) mxDestroyArray(raised);
    mexErrMsgIdAndTxt(id, "%s", message);
  }
  if (raised != nullptr) {
    for (auto it = g_files.upper_bound(before); it != g_files.end();) {
      const auto [id, f] = *it++;
      gamut_error e{};
      if (gamut_close(f, &e) != 0) gamut_abandon(f, 0);
      forget(id);
    }
    for (int k = 0; k < nlhs; ++k) {
      if (plhs[k] != nullptr) mxDestroyArray(plhs[k]);
      plhs[k] = nullptr;
    }
    mexCallMATLAB(0, nullptr, 1, &raised, "throw");
  }
}
