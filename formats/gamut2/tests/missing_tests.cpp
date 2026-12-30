// Missing values of gamut/2 quantities through the C interface
// (formats/gamut2/SPEC.md section 2.6): reason planes on scalar,
// array and node quantities with fixed axes round-trip exactly and stay
// coupled to their values; values and reasons that disagree are refused, in
// memory and on the wire; revisions take the union of the inputs' planes
// with the batch's blocks in the base's site order; and evaluation refuses
// a requested row whose input misses a value, and no other. Block reads
// select rows by ID and spans of the other dimensions, keeping values and
// reasons together and refusing a bad selection without writing anything.
// Files are broken with plain HDF5 calls, as exchange_tests does.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <hdf5.h>
#include <hdf5_hl.h>

#include "gamut/exchange.h"
#include "one_operation.hpp"
#include "scratch_dir.hpp"
#include "study.hpp"
#include "types.hpp"
#include "for_reader.hpp"

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                         \
  do {                                                                      \
    ++g_checks;                                                             \
    if (!(cond)) {                                                          \
      ++g_failures;                                                         \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, \
                   #cond);                                                  \
    }                                                                       \
  } while (0)

using Study = std::unique_ptr<gamut_exchange, void (*)(gamut_exchange*)>;
using Codes = std::vector<uint8_t>;

const double kNan = std::numeric_limits<double>::quiet_NaN();
const double kInf = std::numeric_limits<double>::infinity();
const double kNcFillDouble = 9.9692099683868690e+36;

std::string outcome(int status, const gamut_error& err) {
  if (status == 0) return "ok";
  return err.rule[0] == '\0' ? std::string("error") : std::string(err.rule);
}

// This run's own directory, set by main.
const gamut_test::ScratchDir* g_dir = nullptr;

std::string file(const std::string& name) { return g_dir->file(name); }
int64_t count(std::size_t n) { return static_cast<int64_t>(n); }
std::size_t size_of(int64_t n) { return static_cast<std::size_t>(n); }
double as_double(int64_t v) { return static_cast<double>(v); }

Study fresh() {
  gamut_error err;
  gamut_exchange* raw = nullptr;
  CHECK(gamut_exchange_new(&raw, &err) == 0);
  return Study(raw, gamut_exchange_release);
}

Study open_study(const std::string& path) {
  gamut_error err;
  gamut_exchange* raw = nullptr;
  CHECK(gamut_exchange_open(path.c_str(), &raw, &err) == 0);
  return Study(raw, gamut_exchange_release);
}

int add_with_reasons(gamut_exchange* s, const char* name, const char* units, const char* support,
                     const std::vector<const char*>& axes, const std::vector<double>& values,
                     const Codes& reasons, gamut_error* err) {
  return gamut_exchange_add_quantity_with_reasons(
      s, name, units, support, axes.data(), count(axes.size()), values.data(),
      count(values.size()), reasons.empty() ? nullptr : reasons.data(), count(reasons.size()), err);
}

// n values first, first + 1, ..., with the codes `holes` gives: NaN at
// each missing one. The codes are whole, zeros included.
struct Values {
  std::vector<double> values;
  Codes reasons;
};

using Holes = std::vector<std::pair<std::size_t, uint8_t>>;

Values with_holes(std::size_t n, double first, const Holes& holes) {
  Values out;
  for (std::size_t i = 0; i < n; ++i) out.values.push_back(first + static_cast<double>(i));
  out.reasons.assign(n, GAMUT_EXCHANGE_PRESENT);
  for (const auto& h : holes) {
    out.values[h.first] = kNan;
    out.reasons[h.first] = h.second;
  }
  return out;
}

// A quantity's values with their reasons, as the coupled call gives them.
struct Data {
  std::vector<double> values;
  Codes reasons;
  int64_t missing = -1;
};

int64_t quantity_index(const gamut_exchange* s, const char* name) {
  gamut_error err;
  int64_t index = -1;
  CHECK(gamut_exchange_find(s, GAMUT_EXCHANGE_QUANTITIES, name, &index, &err) == 0);
  return index;
}

Data data_of(const gamut_exchange* s, const char* name) {
  gamut_error err;
  const int64_t index = quantity_index(s, name);
  int64_t n = 0;
  CHECK(gamut_exchange_quantity_info(s, index, nullptr, 0, nullptr, 0, nullptr, 0, nullptr, &n,
                                     &err) == 0);
  Data d;
  d.values.resize(size_of(n));
  d.reasons.resize(size_of(n));
  CHECK(gamut_exchange_quantity_values_with_reasons(s, index, d.values.data(), n,
                                                    d.reasons.data(), n, &d.missing, &err) == 0);
  return d;
}

// Missing values compared as missing, never as numbers: NaN equals nothing.
bool same(const Data& d, const Values& want) {
  if (d.reasons != want.reasons || d.values.size() != want.values.size()) return false;
  int64_t missing = 0;
  for (std::size_t i = 0; i < d.values.size(); ++i) {
    if (want.reasons[i] != GAMUT_EXCHANGE_PRESENT) {
      ++missing;
      if (!std::isnan(d.values[i])) return false;
    } else if (d.values[i] != want.values[i]) {
      return false;
    }
  }
  return d.missing == missing;
}

// --- the fixture ----------------------------------------------------------
// A support of two sites; freq and component, two axes of three positions
// each, so only their identity tells them apart. plain, spectrum and stress
// miss values; complete and zeros miss none, zeros given explicit codes of
// 0, which leave it without a plane.

const std::vector<int64_t> kRows = {5, 6};
const std::vector<int64_t> kMeshSites = {20, 21};
const std::vector<double> kMeshPoints = {0, 0, 1, 0};
const std::vector<double> kFreq = {30, 10, 20};
const std::vector<const char*> kComponents = {"z", "x", "y"};

const Values kPlain = with_holes(2, 0.5, {{1, GAMUT_EXCHANGE_NOT_OBSERVED}});
const Values kSpectrum = with_holes(6, 1, {{4, GAMUT_EXCHANGE_FAILED}});
const Values kStress = with_holes(36, 100, {{5, GAMUT_EXCHANGE_WITHHELD},
                                            {22, GAMUT_EXCHANGE_NOT_OBSERVED},
                                            {30, GAMUT_EXCHANGE_FAILED}});
const Values kComplete = with_holes(4, 7, {});
const Values kZeros = with_holes(2, 9, {});

Study fixture() {
  gamut_error err;
  Study s = fresh();
  CHECK(gamut_exchange_set_rows(s.get(), kRows.data(), 2, &err) == 0);
  CHECK(gamut_exchange_add_support(s.get(), "mesh", "m", kMeshSites.data(), 2, kMeshPoints.data(),
                                   4, &err) == 0);
  CHECK(gamut_exchange_add_coordinate_axis(s.get(), "freq", "Hz", kFreq.data(), 3, &err) == 0);
  CHECK(gamut_exchange_add_label_axis(s.get(), "component", kComponents.data(), 3, &err) == 0);
  CHECK(add_with_reasons(s.get(), "plain", "1", nullptr, {}, kPlain.values, kPlain.reasons,
                         &err) == 0);
  CHECK(add_with_reasons(s.get(), "spectrum", "Pa", nullptr, {"freq"}, kSpectrum.values,
                         kSpectrum.reasons, &err) == 0);
  CHECK(add_with_reasons(s.get(), "stress", "Pa", "mesh", {"component", "freq"}, kStress.values,
                         kStress.reasons, &err) == 0);
  CHECK(gamut_exchange_add_quantity(s.get(), "complete", "K", "mesh", kComplete.values.data(), 4,
                                    &err) == 0);
  CHECK(add_with_reasons(s.get(), "zeros", "K", nullptr, {}, kZeros.values, kZeros.reasons,
                         &err) == 0);
  return s;
}

void check_fixture(const gamut_exchange* s) {
  CHECK(same(data_of(s, "plain"), kPlain));
  CHECK(same(data_of(s, "spectrum"), kSpectrum));
  CHECK(same(data_of(s, "stress"), kStress));
  CHECK(same(data_of(s, "complete"), kComplete));
  CHECK(same(data_of(s, "zeros"), kZeros));

  // The values-only call reads a quantity missing nothing and refuses one
  // missing a value, so an unaware caller never takes a NaN for a number.
  gamut_error err;
  std::vector<double> four(4, -1.0);
  CHECK(gamut_exchange_quantity_values(s, quantity_index(s, "complete"), four.data(), 4, &err) ==
        0);
  CHECK(four == kComplete.values);
  std::vector<double> two(2, -1.0);
  CHECK(gamut_exchange_quantity_values(s, quantity_index(s, "zeros"), two.data(), 2, &err) == 0);
  for (const char* masked : {"plain", "spectrum", "stress"}) {
    std::vector<double> sink(36, -1.0);
    CHECK(outcome(gamut_exchange_quantity_values(s, quantity_index(s, masked), sink.data(), 36,
                                                 &err), err) == "error");
    CHECK(sink == std::vector<double>(36, -1.0));
  }
}

// The dataset `name` exists in the file at `path`.
bool has_link(const std::string& path, const char* name) {
  const hid_t f = H5Fopen(path.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT);
  const bool found = f >= 0 && H5Lexists(f, name, H5P_DEFAULT) > 0;
  if (f >= 0) H5Fclose(f);
  return found;
}

// The type and extents of the dataset `name`: uint8 and `shape`.
bool is_plane(const std::string& path, const char* name, const std::vector<hsize_t>& shape) {
  const hid_t f = H5Fopen(path.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT);
  const hid_t d = f >= 0 ? H5Dopen2(f, name, H5P_DEFAULT) : -1;
  const hid_t type = d >= 0 ? H5Dget_type(d) : -1;
  const hid_t space = d >= 0 ? H5Dget_space(d) : -1;
  std::vector<hsize_t> got(shape.size() + 1, 0);
  const bool ok = type >= 0 && H5Tequal(type, H5T_STD_U8LE) > 0 && space >= 0 &&
                  H5Sget_simple_extent_ndims(space) == static_cast<int>(shape.size()) &&
                  H5Sget_simple_extent_dims(space, got.data(), nullptr) >= 0 &&
                  std::vector<hsize_t>(got.begin(), got.end() - 1) == shape &&
                  H5Aexists(d, "gamut_kind") > 0;
  if (space >= 0) H5Sclose(space);
  if (type >= 0) H5Tclose(type);
  if (d >= 0) H5Dclose(d);
  if (f >= 0) H5Fclose(f);
  return ok;
}

// --- tests ------------------------------------------------------------------

void test_roundtrip() {
  gamut_error err;
  Study s = fixture();
  check_fixture(s.get());
  const std::string path = file("missing.nc");
  CHECK(gamut_exchange_create(s.get(), path.c_str(), &err) == 0);
  CHECK(err.message[0] == '\0');
  const Study read = open_study(path);
  if (read == nullptr) return;
  check_fixture(read.get());
  const std::string again = file("missing_again.nc");
  CHECK(gamut_exchange_create(read.get(), again.c_str(), &err) == 0);
  const Study reread = open_study(again);
  if (reread != nullptr) check_fixture(reread.get());

  // On disk: a plane beside each quantity missing a value, on its
  // dimensions; none beside a quantity missing nothing, however it was
  // given.
  CHECK(is_plane(path, "/gamut_reason_plain", {2}));
  CHECK(is_plane(path, "/gamut_reason_spectrum", {2, 3}));
  CHECK(is_plane(path, "/gamut_reason_stress", {2, 2, 3, 3}));
  CHECK(!has_link(path, "/gamut_reason_complete"));
  CHECK(!has_link(path, "/gamut_reason_zeros"));

  // The coupled call: values never without their reasons; counts alone;
  // nothing written unless both outputs fit.
  const int64_t stress = quantity_index(read.get(), "stress");
  int64_t missing = -1;
  CHECK(gamut_exchange_quantity_values_with_reasons(read.get(), stress, nullptr, 0, nullptr, 0,
                                                    &missing, &err) == 0);
  CHECK(missing == 3);
  std::vector<double> values(36, -1.0);
  Codes codes(36, 9);
  CHECK(outcome(gamut_exchange_quantity_values_with_reasons(read.get(), stress, values.data(), 36,
                                                            nullptr, 0, &missing, &err), err) ==
        "error");
  CHECK(outcome(gamut_exchange_quantity_values_with_reasons(read.get(), stress, values.data(), 36,
                                                            codes.data(), 35, &missing, &err),
                err) == "error");
  CHECK(values == std::vector<double>(36, -1.0) && codes == Codes(36, 9));
  CHECK(gamut_exchange_quantity_values_with_reasons(read.get(), stress, nullptr, 0, codes.data(),
                                                    36, nullptr, &err) == 0);
  CHECK(codes == kStress.reasons);
  // A quantity missing nothing reads with or without the codes.
  std::vector<double> whole(4);
  const int64_t complete = quantity_index(read.get(), "complete");
  CHECK(gamut_exchange_quantity_values_with_reasons(read.get(), complete, whole.data(), 4, nullptr,
                                                    0, &missing, &err) == 0);
  CHECK(whole == kComplete.values && missing == 0);
}

// A file without a plane, as written before planes existed, reads as before:
// every value present, through either call.
void test_old_files() {
  gamut_error err;
  Study s = fresh();
  const std::vector<double> v = {1, 2};
  CHECK(gamut_exchange_set_rows(s.get(), kRows.data(), 2, &err) == 0);
  CHECK(gamut_exchange_add_quantity(s.get(), "plain", "1", nullptr, v.data(), 2, &err) == 0);
  const std::string path = file("complete.nc");
  CHECK(gamut_exchange_create(s.get(), path.c_str(), &err) == 0);
  CHECK(!has_link(path, "/gamut_reason_plain"));
  const Study read = open_study(path);
  if (read == nullptr) return;
  std::vector<double> got(2);
  CHECK(gamut_exchange_quantity_values(read.get(), 0, got.data(), 2, &err) == 0);
  CHECK(got == v);
  CHECK(same(data_of(read.get(), "plain"), with_holes(2, 1, {})));
}

void test_builder_rules() {
  gamut_error err;
  Study s = fixture();
  const auto add = [&](std::vector<double> values, Codes reasons) {
    return outcome(add_with_reasons(s.get(), "q", "1", nullptr, {"freq"}, values, reasons, &err),
                   err);
  };
  const std::vector<double> ok = {1, 2, 3, 4, 5, 6};
  const Codes none(6, 0);
  const auto hole = [](std::size_t at, uint8_t code) {
    Codes c(6, 0);
    c[at] = code;
    return c;
  };

  // Codes: 0 to 5 only, netCDF's ubyte fill value among those refused.
  CHECK(add({1, 2, kNan, 4, 5, 6}, hole(2, 6)) == "X12");
  CHECK(std::string(err.path) == "quantity/q");
  CHECK(add({1, 2, kNan, 4, 5, 6}, hole(2, 255)) == "X12");
  // A missing value is NaN, never a number, an infinity or the fill value.
  CHECK(add(ok, hole(2, GAMUT_EXCHANGE_NOT_OBSERVED)) == "X12");
  CHECK(add({1, 2, kInf, 4, 5, 6}, hole(2, GAMUT_EXCHANGE_FAILED)) == "X12");
  CHECK(add({1, 2, kNcFillDouble, 4, 5, 6}, hole(2, GAMUT_EXCHANGE_WITHHELD)) == "X12");
  // A present value is finite and not the fill value, with or without
  // codes; a NaN is never read as missing without its code.
  CHECK(add({1, 2, kNan, 4, 5, 6}, hole(3, GAMUT_EXCHANGE_FAILED)) == "X8");
  CHECK(add({1, 2, kNan, 4, 5, 6}, none) == "X8");
  CHECK(add({1, 2, kNan, 4, 5, 6}, {}) == "X8");
  CHECK(add({kNan, 2, -kInf, 4, 5, 6}, hole(0, GAMUT_EXCHANGE_FAILED)) == "X8");
  CHECK(add({kNan, 2, kNcFillDouble, 4, 5, 6}, hole(0, GAMUT_EXCHANGE_FAILED)) == "X8");
  const std::vector<double> with_nan = {1, kNan, 3};
  CHECK(outcome(gamut_exchange_add_quantity(s.get(), "q", "1", nullptr, with_nan.data(), 2, &err),
                err) == "X8");

  // Counts: one code per value, decided before either array is read: the
  // one code given here is never read past.
  const uint8_t one = 1;
  const char* freq = "freq";
  CHECK(add(ok, Codes(5, 0)) == "X5");
  CHECK(outcome(gamut_exchange_add_quantity_with_reasons(s.get(), "q", "1", nullptr, &freq, 1,
                                                         ok.data(), 6, &one, 7, &err), err) ==
        "X5");
  CHECK(outcome(gamut_exchange_add_quantity_with_reasons(s.get(), "q", "1", nullptr, &freq, 1,
                                                         ok.data(), 6, &one, int64_t(1) << 40,
                                                         &err), err) == "X11");
  CHECK(outcome(gamut_exchange_add_quantity_with_reasons(s.get(), "q", "1", nullptr, &freq, 1,
                                                         ok.data(), 6, &one, -1, &err), err) ==
        "error");
  CHECK(outcome(gamut_exchange_add_quantity_with_reasons(s.get(), "q", "1", nullptr, &freq, 1,
                                                         ok.data(), 6, nullptr, 6, &err), err) ==
        "error");

  // Every refusal left the study as it was; one success, with no plane.
  int64_t n = -1;
  CHECK(gamut_exchange_count(s.get(), GAMUT_EXCHANGE_QUANTITIES, &n, &err) == 0 && n == 5);
  CHECK(add(ok, none) == "ok");
  CHECK(same(data_of(s.get(), "q"), with_holes(6, 1, {})));
  // No values, no codes.
  CHECK(gamut_exchange_add_coordinate_axis(s.get(), "never", "s", nullptr, 0, &err) == 0);
  CHECK(add_with_reasons(s.get(), "empty", "1", "mesh", {"never"}, {}, {}, &err) == 0);
}

// --- breaking files ---------------------------------------------------------

std::string broken(const std::string& source, const std::string& name,
                   const std::function<bool(hid_t)>& edit) {
  const std::string path = file(name);
  std::filesystem::copy_file(source, path, std::filesystem::copy_options::overwrite_existing);
  const hid_t f = H5Fopen(path.c_str(), H5F_ACC_RDWR, H5P_DEFAULT);
  bool ok = f >= 0 && edit(f);
  if (f >= 0) ok = H5Fclose(f) >= 0 && ok;
  CHECK(ok);
  return path;
}

std::string opened(const std::string& path, std::string* where = nullptr) {
  gamut_error err;
  gamut_exchange* s = nullptr;
  const int status = gamut_exchange_open(path.c_str(), &s, &err) != 0
                         ? 1 : gamut_exchange_validate(s, &err);
  gamut_exchange_release(s);
  if (where != nullptr) *where = status == 0 ? std::string() : std::string(err.path);
  return outcome(status, err);
}

bool text_attr(hid_t f, const char* object, const char* name, const std::string& value) {
  const hid_t obj = H5Oopen(f, object, H5P_DEFAULT);
  if (obj < 0) return false;
  if (H5Aexists(obj, name) > 0) H5Adelete(obj, name);
  const hid_t type = H5Tcopy(H5T_C_S1);
  H5Tset_size(type, value.empty() ? 1 : value.size());
  H5Tset_strpad(type, H5T_STR_NULLPAD);
  H5Tset_cset(type, H5T_CSET_UTF8);
  const hid_t space = H5Screate(H5S_SCALAR);
  const hid_t attr = H5Acreate2(obj, name, type, space, H5P_DEFAULT, H5P_DEFAULT);
  std::string padded = value;
  padded.resize(H5Tget_size(type), '\0');
  const bool ok = attr >= 0 && H5Awrite(attr, type, padded.data()) >= 0;
  if (attr >= 0) H5Aclose(attr);
  H5Sclose(space);
  H5Tclose(type);
  H5Oclose(obj);
  return ok;
}

bool reattach(hid_t f, const char* dataset, const char* from, const char* to, unsigned axis) {
  const hid_t d = H5Dopen2(f, dataset, H5P_DEFAULT);
  const hid_t a = H5Dopen2(f, from, H5P_DEFAULT);
  const hid_t b = H5Dopen2(f, to, H5P_DEFAULT);
  const bool ok = d >= 0 && a >= 0 && b >= 0 && H5DSdetach_scale(d, a, axis) >= 0 &&
                  H5DSattach_scale(d, b, axis) >= 0;
  if (b >= 0) H5Dclose(b);
  if (a >= 0) H5Dclose(a);
  if (d >= 0) H5Dclose(d);
  return ok;
}

// Element `at`, in C order, of the dataset `name` read and written whole as
// the memory type `mem` of elements T.
template <class T>
bool edit_whole(hid_t f, const char* name, hid_t mem, std::size_t at, T value) {
  const hid_t d = H5Dopen2(f, name, H5P_DEFAULT);
  if (d < 0) return false;
  const hid_t space = H5Dget_space(d);
  const hssize_t n = space >= 0 ? H5Sget_simple_extent_npoints(space) : -1;
  std::vector<T> data(n > 0 ? static_cast<std::size_t>(n) : 0);
  bool ok = n > 0 && at < data.size() &&
            H5Dread(d, mem, H5S_ALL, H5S_ALL, H5P_DEFAULT, data.data()) >= 0;
  if (ok) data[at] = value;
  ok = ok && H5Dwrite(d, mem, H5S_ALL, H5S_ALL, H5P_DEFAULT, data.data()) >= 0;
  if (space >= 0) H5Sclose(space);
  H5Dclose(d);
  return ok;
}

bool edit_code(hid_t f, const char* name, std::size_t at, uint8_t code) {
  return edit_whole<uint8_t>(f, name, H5T_NATIVE_UINT8, at, code);
}

bool edit_value(hid_t f, const char* name, std::size_t at, double v) {
  return edit_whole<double>(f, name, H5T_NATIVE_DOUBLE, at, v);
}

// A new contiguous dataset `name` of `type` and `shape` holding `codes`,
// axis k attached to scales[k], marked `kind` unless it is NULL.
bool make_plane(hid_t f, const char* name, hid_t type, const std::vector<hsize_t>& shape,
                const std::vector<const char*>& scales, const char* kind, const Codes& codes) {
  const hid_t space = H5Screate_simple(static_cast<int>(shape.size()), shape.data(), nullptr);
  const hid_t d =
      space >= 0 ? H5Dcreate2(f, name, type, space, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT) : -1;
  bool ok = d >= 0;
  if (ok && !codes.empty()) {
    ok = H5Dwrite(d, H5T_NATIVE_UINT8, H5S_ALL, H5S_ALL, H5P_DEFAULT, codes.data()) >= 0;
  }
  for (std::size_t axis = 0; ok && axis < scales.size(); ++axis) {
    const hid_t s = H5Dopen2(f, scales[axis], H5P_DEFAULT);
    ok = s >= 0 && H5DSattach_scale(d, s, static_cast<unsigned>(axis)) >= 0;
    if (s >= 0) H5Dclose(s);
  }
  if (d >= 0) H5Dclose(d);
  if (space >= 0) H5Sclose(space);
  return ok && (kind == nullptr || text_attr(f, name, "gamut_kind", kind));
}

// Detaches the dataset `name` from its scales and unlinks it.
bool remove_dataset(hid_t f, const char* name, const std::vector<const char*>& scales) {
  const hid_t d = H5Dopen2(f, name, H5P_DEFAULT);
  bool ok = d >= 0;
  for (std::size_t axis = 0; ok && axis < scales.size(); ++axis) {
    const hid_t s = H5Dopen2(f, scales[axis], H5P_DEFAULT);
    ok = s >= 0 && H5DSdetach_scale(d, s, static_cast<unsigned>(axis)) >= 0;
    if (s >= 0) H5Dclose(s);
  }
  if (d >= 0) H5Dclose(d);
  return ok && H5Ldelete(f, name, H5P_DEFAULT) >= 0;
}

void test_wire() {
  const gamut_test::Writing old("3.0");
  gamut_error err;
  const std::string good = file("missing_source.nc");
  CHECK(gamut_exchange_create(fixture().get(), good.c_str(), &err) == 0);
  std::string where;
  CHECK(opened(broken(good, "missing_copy.nc", [](hid_t) { return true; })) == "ok");

  // Codes outside 0 to 4, that of version 3.1 and netCDF's ubyte fill value among them; 4 beside
  // a NaN is another valid reason.
  CHECK(opened(broken(good, "code_7.nc", [](hid_t f) {
          return edit_code(f, "/gamut_reason_stress", 5, 7);
        }), &where) == "X12");
  CHECK(where == "quantity/stress");
  CHECK(opened(broken(good, "code_5.nc", [](hid_t f) {
          return edit_code(f, "/gamut_reason_stress", 5, 5);
        })) == "X12");
  CHECK(opened(broken(good, "code_4.nc", [](hid_t f) {
          return edit_code(f, "/gamut_reason_stress", 5, GAMUT_EXCHANGE_UNSPECIFIED);
        })) == "ok");
  CHECK(opened(broken(good, "code_255.nc", [](hid_t f) {
          return edit_code(f, "/gamut_reason_stress", 5, 255);
        })) == "X12");

  // Values and reasons that disagree are refused, whichever changed.
  CHECK(opened(broken(good, "present_nan.nc", [](hid_t f) {
          return edit_value(f, "/stress", 0, kNan);
        }), &where) == "X8");
  CHECK(where == "quantity/stress");
  CHECK(opened(broken(good, "missing_number.nc", [](hid_t f) {
          return edit_value(f, "/stress", 5, 1.5);
        }), &where) == "X12");
  CHECK(opened(broken(good, "code_cleared.nc", [](hid_t f) {
          return edit_code(f, "/gamut_reason_stress", 5, 0);
        })) == "X8");
  CHECK(opened(broken(good, "code_on_number.nc", [](hid_t f) {
          return edit_code(f, "/gamut_reason_stress", 0, GAMUT_EXCHANGE_FAILED);
        })) == "X12");
  // A plane removed leaves NaNs that are never taken for missing values.
  CHECK(opened(broken(good, "plane_removed.nc", [](hid_t f) {
          return remove_dataset(f, "/gamut_reason_plain", {"/row"});
        }), &where) == "X8");
  CHECK(where == "quantity/plain");
  // An all-present quantity has no plane: an explicit plane of zeros, or one
  // whose code no NaN backs, is refused.
  CHECK(opened(broken(good, "zero_plane.nc", [](hid_t f) {
          return make_plane(f, "/gamut_reason_complete", H5T_STD_U8LE, {2, 2}, {"/row", "/mesh"},
                            "reasons", Codes(4, 0));
        }), &where) == "X12");
  CHECK(where == "quantity/complete");
  // With no rows, a redundant plane has no codes to inspect.
  Study empty = fresh();
  CHECK(add_with_reasons(empty.get(), "v", "K", nullptr, {}, {}, {}, &err) == 0);
  const std::string zero = file("no_rows.nc");
  CHECK(gamut_exchange_create(empty.get(), zero.c_str(), &err) == 0);
  CHECK(opened(broken(zero, "empty_plane.nc", [](hid_t f) {
          return make_plane(f, "/gamut_reason_v", H5T_STD_U8LE, {0}, {"/row"}, "reasons", {});
        }), &where) == "X12");
  CHECK(where == "quantity/v");
  CHECK(opened(broken(good, "unbacked_plane.nc", [](hid_t f) {
          return make_plane(f, "/gamut_reason_complete", H5T_STD_U8LE, {2, 2}, {"/row", "/mesh"},
                            "reasons", {0, 1, 0, 0});
        })) == "X12");

  // Stray planes: of no quantity, or beside a support.
  CHECK(opened(broken(good, "stray_plane.nc", [](hid_t f) {
          return make_plane(f, "/gamut_reason_nowhere", H5T_STD_U8LE, {2}, {"/row"}, "reasons",
                            {1, 0});
        })) == "X2");
  CHECK(opened(broken(good, "support_plane.nc", [](hid_t f) {
          return make_plane(f, "/gamut_reason_mesh", H5T_STD_U8LE, {2}, {"/mesh"}, "reasons",
                            {1, 0});
        })) == "X2");

  // Misdeclared planes: unmarked or marked otherwise, of another type, of
  // another shape.
  CHECK(opened(broken(good, "plane_unmarked.nc", [](hid_t f) {
          return H5Adelete_by_name(f, "/gamut_reason_plain", "gamut_kind", H5P_DEFAULT) >= 0;
        }), &where) == "X2");
  CHECK(where == "quantity/plain");
  CHECK(opened(broken(good, "plane_mismarked.nc", [](hid_t f) {
          return text_attr(f, "/gamut_reason_plain", "gamut_kind", "scalar");
        })) == "X2");
  CHECK(opened(broken(good, "plane_int8.nc", [](hid_t f) {
          return remove_dataset(f, "/gamut_reason_plain", {"/row"}) &&
                 make_plane(f, "/gamut_reason_plain", H5T_STD_I8LE, {2}, {"/row"}, "reasons",
                            {0, 1});
        }), &where) == "X4");
  CHECK(where == "quantity/plain");
  CHECK(opened(broken(good, "plane_long.nc", [](hid_t f) {
          return remove_dataset(f, "/gamut_reason_plain", {"/row"}) &&
                 make_plane(f, "/gamut_reason_plain", H5T_STD_U8LE, {3}, {}, "reasons",
                            {0, 1, 0});
        }), &where) == "X5");
  CHECK(where == "quantity/plain");
  CHECK(opened(broken(good, "plane_unattached.nc", [](hid_t f) {
          return remove_dataset(f, "/gamut_reason_plain", {"/row"}) &&
                 make_plane(f, "/gamut_reason_plain", H5T_STD_U8LE, {2}, {}, "reasons", {0, 1});
        })) == "X6");
  // The same planes rebuilt as written read as before.
  CHECK(opened(broken(good, "plane_rebuilt.nc", [](hid_t f) {
          return remove_dataset(f, "/gamut_reason_plain", {"/row"}) &&
                 make_plane(f, "/gamut_reason_plain", H5T_STD_U8LE, {2}, {"/row"}, "reasons",
                            {0, 1});
        })) == "ok");

  // component and freq both have three positions: the plane's axes swapped,
  // the quantity's left alone, keep every extent and are refused by the
  // identity of the scales.
  CHECK(opened(broken(good, "plane_axes_swapped.nc", [](hid_t f) {
          return reattach(f, "/gamut_reason_stress", "/component", "/freq", 2) &&
                 reattach(f, "/gamut_reason_stress", "/freq", "/component", 3);
        }), &where) == "X6");
  CHECK(where == "quantity/stress");
  CHECK(opened(broken(good, "plane_on_other_axis.nc", [](hid_t f) {
          return reattach(f, "/gamut_reason_spectrum", "/freq", "/component", 1);
        }), &where) == "X6");
  CHECK(where == "quantity/spectrum");
}

// --- revisions ----------------------------------------------------------------
// stress on left, [row, left, component, freq], and load, one value per
// row. A value depends on its row, site ID and positions alone, and so does
// its code, so a batch listing the sites in another order shows whether each
// site's whole block of values and codes moved with it.

using Mask = uint8_t (*)(int64_t row, int64_t site, std::size_t i, std::size_t j);

uint8_t no_holes(int64_t, int64_t, std::size_t, std::size_t) { return GAMUT_EXCHANGE_PRESENT; }
uint8_t base_holes(int64_t row, int64_t site, std::size_t i, std::size_t) {
  return row == 7 && site == 2 && i == 1 ? GAMUT_EXCHANGE_NOT_OBSERVED : GAMUT_EXCHANGE_PRESENT;
}
uint8_t batch_holes(int64_t row, int64_t site, std::size_t i, std::size_t j) {
  return row == 12 && site == 3 && i == 2 && j == 1 ? GAMUT_EXCHANGE_FAILED
                                                    : GAMUT_EXCHANGE_PRESENT;
}
uint8_t both_holes(int64_t row, int64_t site, std::size_t i, std::size_t j) {
  const uint8_t a = base_holes(row, site, i, j);
  return a != GAMUT_EXCHANGE_PRESENT ? a : batch_holes(row, site, i, j);
}

const std::vector<double> kRevFreq = {30, 10};
const std::vector<const char*> kRevComponents = {"x", "y", "z"};

Values tensor(const std::vector<int64_t>& rows, const std::vector<int64_t>& sites, Mask mask) {
  Values out;
  for (const int64_t r : rows) {
    for (const int64_t s : sites) {
      for (std::size_t i = 0; i < 3; ++i) {
        for (std::size_t j = 0; j < 2; ++j) {
          const uint8_t code = mask(r, s, i, j);
          out.reasons.push_back(code);
          out.values.push_back(code != GAMUT_EXCHANGE_PRESENT
                                   ? kNan
                                   : 1000 * as_double(r) + 10 * as_double(s) +
                                         static_cast<double>(i) + 0.125 * static_cast<double>(j));
        }
      }
    }
  }
  return out;
}

Study rev_study(bool base, const std::vector<int64_t>& rows, const std::vector<int64_t>& left,
                Mask mask) {
  gamut_error err;
  Study s = fresh();
  if (base) {
    CHECK(gamut_exchange_set_text(s.get(), "file_id", "lineage", &err) == 0);
    CHECK(gamut_exchange_set_revision(s.get(), 1, 0, 0, &err) == 0);
  }
  CHECK(gamut_exchange_set_rows(s.get(), rows.data(), count(rows.size()), &err) == 0);
  std::vector<double> points;
  for (const int64_t id : left) {
    points.push_back(as_double(id));
    points.push_back(0);
  }
  CHECK(gamut_exchange_add_support(s.get(), "left", "m", left.data(), count(left.size()),
                                   points.data(), count(points.size()), &err) == 0);
  CHECK(gamut_exchange_add_coordinate_axis(s.get(), "freq", "Hz", kRevFreq.data(), 2, &err) == 0);
  CHECK(gamut_exchange_add_label_axis(s.get(), "component", kRevComponents.data(), 3, &err) == 0);
  const Values stress = tensor(rows, left, mask);
  CHECK(add_with_reasons(s.get(), "stress", "Pa", "left", {"component", "freq"}, stress.values,
                         stress.reasons, &err) == 0);
  std::vector<double> load;
  for (const int64_t r : rows) load.push_back(as_double(r));
  CHECK(gamut_exchange_add_quantity(s.get(), "load", "N", nullptr, load.data(),
                                    count(load.size()), &err) == 0);
  return s;
}

const std::vector<int64_t> kBaseRows = {7, 8};
const std::vector<int64_t> kBatchRows = {11, 12};
const std::vector<int64_t> kBaseSites = {1, 2, 3};
const std::vector<int64_t> kBatchSites = {3, 1, 2};

// Revises a base masked as `base_mask`, written and read back, with a batch
// masked as `batch_mask` listing its sites in another order: the revision
// holds `union_mask`, in the base's site order, and a plane only where some
// value is missing.
void check_append(const std::string& tag, Mask base_mask, Mask batch_mask, Mask union_mask) {
  gamut_error err;
  const std::string base_path = file("base_" + tag + ".nc");
  CHECK(gamut_exchange_create(rev_study(true, kBaseRows, kBaseSites, base_mask).get(),
                              base_path.c_str(), &err) == 0);
  const Study base = open_study(base_path);
  const Study batch = rev_study(false, kBatchRows, kBatchSites, batch_mask);
  if (base == nullptr) return;
  const std::string path = file("revision_" + tag + ".nc");
  int64_t appended = -1;
  CHECK(gamut_exchange_create_revision(base.get(), batch.get(), 2, path.c_str(), &appended,
                                       &err) == 0);
  CHECK(appended == 2);
  const Study next = open_study(path);
  if (next == nullptr) return;
  const std::vector<int64_t> rows = {7, 8, 11, 12};
  const Values want = tensor(rows, kBaseSites, union_mask);
  CHECK(same(data_of(next.get(), "stress"), want));
  bool any = false;
  for (const uint8_t code : want.reasons) any = any || code != GAMUT_EXCHANGE_PRESENT;
  CHECK(has_link(path, "/gamut_reason_stress") == any);
  CHECK(!has_link(path, "/gamut_reason_load"));
  CHECK(same(data_of(next.get(), "load"), Values{{7, 8, 11, 12}, Codes(4, 0)}));
}

void test_append() {
  check_append("base_only", base_holes, no_holes, base_holes);
  check_append("batch_only", no_holes, batch_holes, batch_holes);
  check_append("both", base_holes, batch_holes, both_holes);
  check_append("neither", no_holes, no_holes, no_holes);
}

// A reason plane counts a byte per value toward the bytes read in total,
// for a study written and a revision built alike. A node quantity on 32
// sites: each row costs 8 bytes of row ID, 256 of values and, masked, 32 of
// reasons.
void test_reason_bytes() {
  const gamut_test::Writing old("3.0");
  namespace ex = gamut_core::exchange;
  ex::Study node;
  ex::Support mesh;
  mesh.name = "mesh";
  mesh.units = "m";
  mesh.site_ids.edit().resize(32);
  node.supports.push_back(mesh);
  ex::Quantity q;
  q.name = "temp";
  q.units = "K";
  q.association = ex::Association::Node;
  q.support = "mesh";
  node.quantities.push_back(q);
  const auto limits = [&](std::uint64_t rows, const std::set<std::string>& masked) {
    try {
      ex::check_row_limits(node, rows, masked);
      return std::string("ok");
    } catch (const gamut_core::Error& e) {
      return std::string(e.rule());
    }
  };
  const std::uint64_t fits = (ex::kMaxTotalBytes - 32 * 24) / (8 + 32 * 9);
  CHECK(limits(fits, {"temp"}) == "ok");
  CHECK(limits(fits + 1, {"temp"}) == "X11");
  CHECK(limits(fits + 1, {}) == "ok");
}

// --- evaluation -----------------------------------------------------------------
// A contract taking temp_left on left and giving temp_right on right, three
// sites each.

const std::vector<int64_t> kLeftSites = {1, 2, 3};
const std::vector<int64_t> kRightSites = {4, 5, 6};

using SiteMask = uint8_t (*)(int64_t row, int64_t site);

uint8_t complete(int64_t, int64_t) { return GAMUT_EXCHANGE_PRESENT; }
uint8_t row_11_site_2(int64_t row, int64_t site) {
  return row == 11 && site == 2 ? GAMUT_EXCHANGE_NOT_OBSERVED : GAMUT_EXCHANGE_PRESENT;
}
uint8_t row_10(int64_t row, int64_t) {
  return row == 10 ? GAMUT_EXCHANGE_WITHHELD : GAMUT_EXCHANGE_PRESENT;
}

double temp(int64_t row, int64_t site) { return 300 + as_double(row) + 0.25 * as_double(site); }

Values site_values(const std::vector<int64_t>& rows, const std::vector<int64_t>& sites,
                   SiteMask mask) {
  Values out;
  for (const int64_t r : rows) {
    for (const int64_t s : sites) {
      const uint8_t code = mask(r, s);
      out.reasons.push_back(code);
      out.values.push_back(code != GAMUT_EXCHANGE_PRESENT ? kNan : temp(r, s));
    }
  }
  return out;
}

// A study of `rows`, identified unless file_id is NULL, as a layout is.
Study eval_study(const char* file_id, int64_t revision, const std::vector<int64_t>& rows,
                 SiteMask left_mask, SiteMask right_mask) {
  gamut_error err;
  Study s = fresh();
  if (file_id != nullptr) {
    CHECK(gamut_exchange_set_text(s.get(), "file_id", file_id, &err) == 0);
    CHECK(gamut_exchange_set_revision(s.get(), revision, 0, 0, &err) == 0);
  }
  CHECK(gamut_exchange_set_rows(s.get(), rows.data(), count(rows.size()), &err) == 0);
  for (const char* side : {"left", "right"}) {
    const std::vector<int64_t>& sites = side[0] == 'l' ? kLeftSites : kRightSites;
    std::vector<double> points;
    for (const int64_t id : sites) {
      points.push_back(as_double(id));
      points.push_back(1);
    }
    CHECK(gamut_exchange_add_support(s.get(), side, "m", sites.data(), 3, points.data(), 6,
                                     &err) == 0);
  }
  const Values left = site_values(rows, kLeftSites, left_mask);
  const Values right = site_values(rows, kRightSites, right_mask);
  CHECK(add_with_reasons(s.get(), "temp_left", "K", "left", {}, left.values, left.reasons,
                         &err) == 0);
  CHECK(add_with_reasons(s.get(), "temp_right", "K", "right", {}, right.values, right.reasons,
                         &err) == 0);
  return s;
}

void test_evaluate() {
  const gamut_test::Writing old("3.0");
  gamut_error err;
  const std::string model_path = file("model.nc");
  const gamut_test::OneOperation op{"conduct", "test.temp/1", {"temp_left"}, {"temp_right"},
                                    nullptr};
  CHECK(gamut_test::create_contract(eval_study(nullptr, 0, {}, complete, complete).get(),
                                    "conductance", 1, op, model_path, &err) == 0);
  const gamut_test::Contract model = gamut_test::open_contract(model_path, &err);
  if (model == nullptr) return;

  // The query misses an input value of row 11, and every value of its
  // result's namesake in row 10. Neither stops rows 12 and 10.
  const std::string query_path = file("query.nc");
  const Study observed = eval_study("observed", 4, {10, 11, 12}, row_11_site_2, row_10);
  CHECK(gamut_exchange_create(observed.get(), query_path.c_str(), &err) == 0);
  const Study query = open_study(query_path);
  if (query == nullptr) return;
  const std::vector<int64_t> rows = {12, 10};
  const std::string path = file("prediction.nc");
  const gamut_test::Request request =
      gamut_test::prepare_request(model.get(), query.get(), rows, "forecast", 1, &err);
  CHECK(request != nullptr);
  const Values out = site_values(rows, kRightSites, complete);
  CHECK(gamut_test::publish_answers(request.get(), {{"temp_right", out.values.data()}}, path,
                                    &err) == 0);
  const Study prediction = open_study(path);
  if (prediction == nullptr) return;
  CHECK(same(data_of(prediction.get(), "temp_left"), site_values(rows, kLeftSites, complete)));
  CHECK(same(data_of(prediction.get(), "temp_right"), out));
  CHECK(!has_link(path, "/gamut_reason_temp_left"));
  CHECK(!has_link(path, "/gamut_reason_temp_right"));

  // A requested row missing an input value is refused before anything is
  // computed or written, wherever it stands among the rows.
  for (const std::vector<int64_t>& with_hole : {std::vector<int64_t>{10, 11},
                                                std::vector<int64_t>{11}}) {
    gamut_exchange_request* refused = nullptr;
    CHECK(outcome(gamut_exchange_prepare_request(model.get(), query.get(), with_hole.data(),
                                                 count(with_hole.size()), "forecast", 2, &refused,
                                                 &err), err) == "P8");
    CHECK(std::string(err.path) == "quantity/temp_left");
    CHECK(refused == nullptr);
  }

  // A prediction holds no missing value: one given a plane is refused,
  // though the plane and its NaN agree.
  CHECK(opened(broken(path, "prediction_plane.nc", [](hid_t f) {
          return edit_value(f, "/temp_right", 0, kNan) &&
                 make_plane(f, "/gamut_reason_temp_right", H5T_STD_U8LE, {2, 3},
                            {"/row", "/right"}, "reasons", {1, 0, 0, 0, 0, 0});
        })) == "P7");
}

// --- blocks ---------------------------------------------------------------------
// Rows whose IDs no double holds exactly; stress on [row, mesh, component,
// freq], 3 x 3 x 2 x 4, value k = 1000 + k in C order; spectrum on [row,
// freq]; load, one value per row.

const int64_t kBig = (int64_t(1) << 53) + 1;
const int64_t kTop = std::numeric_limits<int64_t>::max();
const std::vector<int64_t> kBlockRows = {kBig, 7, kTop};
const std::vector<int64_t> kBlockSites = {40, 41, 42};
const std::vector<double> kBlockPoints = {0, 0, 1, 0, 0, 1};
const std::vector<double> kBlockFreq = {5, 1, 3, 2};
const std::vector<const char*> kXY = {"x", "y"};
const Values kBlockStress = with_holes(72, 1000, {{3, GAMUT_EXCHANGE_WITHHELD},
                                                  {22, GAMUT_EXCHANGE_FAILED},
                                                  {57, GAMUT_EXCHANGE_NOT_OBSERVED}});
const Values kBlockSpectrum = with_holes(12, 1, {{0, GAMUT_EXCHANGE_FAILED}});
const std::vector<double> kLoad = {0.25, 0.5, 0.75};

using Spans = std::vector<gamut_exchange_span>;

Study block_fixture() {
  gamut_error err;
  Study s = fresh();
  CHECK(gamut_exchange_set_rows(s.get(), kBlockRows.data(), 3, &err) == 0);
  CHECK(gamut_exchange_add_support(s.get(), "mesh", "m", kBlockSites.data(), 3,
                                   kBlockPoints.data(), 6, &err) == 0);
  CHECK(gamut_exchange_add_coordinate_axis(s.get(), "freq", "Hz", kBlockFreq.data(), 4, &err) ==
        0);
  CHECK(gamut_exchange_add_label_axis(s.get(), "component", kXY.data(), 2, &err) == 0);
  CHECK(add_with_reasons(s.get(), "stress", "Pa", "mesh", {"component", "freq"},
                         kBlockStress.values, kBlockStress.reasons, &err) == 0);
  CHECK(add_with_reasons(s.get(), "spectrum", "Pa", nullptr, {"freq"}, kBlockSpectrum.values,
                         kBlockSpectrum.reasons, &err) == 0);
  CHECK(gamut_exchange_add_quantity(s.get(), "load", "N", nullptr, kLoad.data(), 3, &err) == 0);
  return s;
}

struct BlockRead {
  std::vector<int64_t> extents;
  Data data;
};

// A block as a C caller reads it: the rank, then the size with no buffers,
// then the block into buffers of exactly that size.
BlockRead block(const gamut_exchange* s, const char* name, const std::vector<int64_t>& rows,
                const Spans& spans) {
  gamut_error err;
  const int64_t index = quantity_index(s, name);
  int64_t rank = 0;
  int64_t n = -1;
  int64_t missing = -1;
  CHECK(gamut_exchange_quantity_info(s, index, nullptr, 0, nullptr, 0, nullptr, 0, &rank, nullptr,
                                     &err) == 0);
  CHECK(gamut_exchange_quantity_block(s, index, rows.data(), count(rows.size()), spans.data(),
                                      count(spans.size()), nullptr, 0, nullptr, 0, nullptr, 0, &n,
                                      &missing, &err) == 0);
  BlockRead out;
  out.extents.assign(size_of(rank), -1);
  out.data.values.assign(size_of(n), -1.0);
  out.data.reasons.assign(size_of(n), 9);
  int64_t again = -1;
  CHECK(gamut_exchange_quantity_block(s, index, rows.data(), count(rows.size()), spans.data(),
                                      count(spans.size()), out.extents.data(), rank,
                                      out.data.values.data(), n, out.data.reasons.data(), n,
                                      &again, &out.data.missing, &err) == 0);
  CHECK(again == n && out.data.missing == missing);
  return out;
}

// The values of `whole` at `flats`, in that order.
Values pick(const Values& whole, const std::vector<std::size_t>& flats) {
  Values out;
  for (const std::size_t k : flats) {
    out.values.push_back(whole.values[k]);
    out.reasons.push_back(whole.reasons[k]);
  }
  return out;
}

std::size_t stress_at(std::size_t r, std::size_t m, std::size_t c, std::size_t f) {
  return ((r * 3 + m) * 2 + c) * 4 + f;
}

void check_blocks(const gamut_exchange* s) {
  // Mixed selectors on a site tensor: rows by ID in the caller's order,
  // spans named in neither dimension order, component whole.
  const BlockRead mixed = block(s, "stress", {kTop, kBig}, {{"freq", 1, 2}, {"mesh", 1, 2}});
  CHECK(mixed.extents == (std::vector<int64_t>{2, 2, 2, 2}));
  std::vector<std::size_t> flats;
  for (const std::size_t r : std::vector<std::size_t>{2, 0}) {
    for (std::size_t m = 1; m < 3; ++m) {
      for (std::size_t c = 0; c < 2; ++c) {
        for (std::size_t f = 1; f < 3; ++f) flats.push_back(stress_at(r, m, c, f));
      }
    }
  }
  CHECK(same(mixed.data, pick(kBlockStress, flats)) && mixed.data.missing == 2);

  // Every row in the study's order and no span is the whole quantity.
  const BlockRead whole = block(s, "stress", kBlockRows, {});
  CHECK(whole.extents == (std::vector<int64_t>{3, 3, 2, 4}));
  CHECK(same(whole.data, kBlockStress));

  // Singletons keep the rank.
  const BlockRead one = block(s, "stress", {7}, {{"component", 1, 1}, {"mesh", 2, 1},
                                                 {"freq", 0, 1}});
  CHECK(one.extents == (std::vector<int64_t>{1, 1, 1, 1}));
  CHECK(same(one.data, pick(kBlockStress, {stress_at(1, 2, 1, 0)})));

  // Off the mesh: an array quantity and a scalar one.
  const BlockRead spectrum = block(s, "spectrum", {kTop, kBig}, {{"freq", 1, 3}});
  CHECK(spectrum.extents == (std::vector<int64_t>{2, 3}));
  CHECK(same(spectrum.data, pick(kBlockSpectrum, {9, 10, 11, 1, 2, 3})));
  const BlockRead load = block(s, "load", {kTop, 7}, {});
  CHECK(load.extents == (std::vector<int64_t>{2}));
  CHECK(same(load.data, Values{{0.75, 0.5}, Codes(2, 0)}));

  // Empty selections keep the rank and the other extents.
  const BlockRead no_rows = block(s, "stress", {}, {});
  CHECK(no_rows.extents == (std::vector<int64_t>{0, 3, 2, 4}) && no_rows.data.values.empty());
  CHECK(no_rows.data.missing == 0);
  const BlockRead no_freq = block(s, "stress", kBlockRows, {{"freq", 4, 0}});
  CHECK(no_freq.extents == (std::vector<int64_t>{3, 3, 2, 0}) && no_freq.data.missing == 0);

  // Values alone are read where the block misses none, whatever the
  // quantity misses elsewhere; an empty block writes nothing.
  gamut_error err;
  const int64_t spectrum_index = quantity_index(s, "spectrum");
  const gamut_exchange_span last = {"freq", 3, 1};
  double value = -1;
  int64_t missing = -1;
  CHECK(gamut_exchange_quantity_block(s, spectrum_index, &kBlockRows[1], 1, &last, 1, nullptr, 0,
                                      &value, 1, nullptr, 0, nullptr, &missing, &err) == 0);
  CHECK(value == kBlockSpectrum.values[7] && missing == 0);
  int64_t n = -1;
  value = -1;
  CHECK(gamut_exchange_quantity_block(s, quantity_index(s, "stress"), nullptr, 0, nullptr, 0,
                                      nullptr, 0, &value, 0, nullptr, 0, &n, nullptr, &err) == 0);
  CHECK(n == 0 && value == -1);
}

void check_block_refusals(const gamut_exchange* s) {
  const int64_t stress = quantity_index(s, "stress");
  // Every output starts as a sentinel and, on a refusal, stays one.
  // reasons_room < 0 passes no reason buffer.
  const auto attempt = [&](int64_t index, const int64_t* rows, int64_t n_rows,
                           const gamut_exchange_span* spans, int64_t n_spans,
                           int64_t extents_room, int64_t values_room, int64_t reasons_room) {
    gamut_error err;
    std::vector<int64_t> extents(4, -7);
    std::vector<double> values(72, -7.0);
    Codes reasons(72, 9);
    int64_t n = -7;
    int64_t missing = -7;
    const int status = gamut_exchange_quantity_block(
        s, index, rows, n_rows, spans, n_spans, extents.data(), extents_room, values.data(),
        values_room, reasons_room < 0 ? nullptr : reasons.data(), reasons_room, &n, &missing,
        &err);
    // A value refused as it was read leaves no value: NaN and code 0.
    const bool held = values == std::vector<double>(72, -7.0) && reasons == Codes(72, 9);
    const bool none = std::all_of(values.begin(), values.end(),
                                  [](double v) { return v == -7.0 || std::isnan(v); });
    CHECK(status == 0 || (extents == std::vector<int64_t>(4, -7) && (held || none) &&
                          n == -7 && missing == -7));
    return outcome(status, err);
  };
  const auto select = [&](const std::vector<int64_t>& rows, const Spans& spans) {
    return attempt(stress, rows.data(), count(rows.size()), spans.data(), count(spans.size()), 4,
                   72, 72);
  };
  CHECK(select(kBlockRows, {}) == "ok");

  // Rows: by exact ID, each once. kBig - 1 is kBig as a double.
  CHECK(select({7, 7}, {}) == "error");
  CHECK(select({8}, {}) == "error");
  CHECK(select({kBig - 1}, {}) == "error");
  CHECK(select({kTop, 0}, {}) == "error");

  // Spans: of a dimension the quantity has, once, never the rows, within it.
  CHECK(select({7}, {{"row", 0, 1}}) == "error");
  CHECK(select({7}, {{"nowhere", 0, 1}}) == "error");
  CHECK(select({7}, {{"stress", 0, 1}}) == "error");
  CHECK(select({7}, {{"freq", 0, 1}, {"freq", 1, 1}}) == "error");
  CHECK(select({7}, {{"freq", -1, 1}}) == "error");
  CHECK(select({7}, {{"freq", 0, -1}}) == "error");
  CHECK(select({7}, {{"freq", 5, 0}}) == "error");
  CHECK(select({7}, {{"freq", 3, 2}}) == "error");
  CHECK(select({7}, {{"freq", 1, kTop}}) == "error");
  CHECK(select({7}, {{"freq", kTop, 1}}) == "error");

  // Counts and pointers, checked before anything is read: the one span
  // given here is never read past.
  const gamut_exchange_span freq = {"freq", 0, 1};
  const gamut_exchange_span unnamed = {nullptr, 0, 1};
  CHECK(attempt(stress, kBlockRows.data(), -1, nullptr, 0, 4, 72, 72) == "error");
  CHECK(attempt(stress, nullptr, 1, nullptr, 0, 4, 72, 72) == "error");
  CHECK(attempt(stress, nullptr, 0, nullptr, 1, 4, 72, 72) == "error");
  CHECK(attempt(stress, nullptr, 0, &unnamed, 1, 4, 72, 72) == "error");
  CHECK(attempt(stress, nullptr, 0, &freq, 10, 4, 72, 72) == "X11");
  CHECK(attempt(99, nullptr, 0, nullptr, 0, 4, 72, 72) == "error");

  // Buffers: every requested output fits, or none is written.
  CHECK(attempt(stress, kBlockRows.data(), 3, nullptr, 0, 3, 72, 72) == "error");
  CHECK(attempt(stress, kBlockRows.data(), 3, nullptr, 0, 4, 71, 72) == "error");
  CHECK(attempt(stress, kBlockRows.data(), 3, nullptr, 0, 4, 72, 71) == "error");
  CHECK(attempt(stress, kBlockRows.data(), 3, nullptr, 0, 4, -1, 72) == "error");

  // Values missing in the block are never read without their reasons.
  const Spans hole = {{"mesh", 1, 1}, {"component", 0, 1}, {"freq", 1, 1}};
  CHECK(attempt(stress, &kTop, 1, hole.data(), 3, 4, 72, -1) == "error");
  CHECK(attempt(stress, &kTop, 1, hole.data(), 3, 4, 72, 72) == "ok");
}

// A double could not distinguish adjacent counts in these two rows.
// Exercise the native C buffers and the revision's site reordering together.
void test_typed_quantities() {
  gamut_error e;
  const int64_t high = int64_t{1} << 53;
  const int64_t ids[] = {1, 2};
  const int64_t next_ids[] = {3, 4};
  const int64_t counts[] = {high, high + 1};
  const int64_t ends[] = {std::numeric_limits<int64_t>::min(), std::numeric_limits<int64_t>::max()};
  const int64_t reserved[] = {ends[0] + 2, 0};
  const int64_t sites[] = {8, 7};
  const int64_t reversed[] = {7, 8};
  const double points[] = {1, 0, 2, 0};
  const double reverse_points[] = {2, 0, 1, 0};
  const float first[] = {-0.0f, 0.1f, 0.2f, 0.3f};
  const float last[] = {std::numeric_limits<float>::quiet_NaN(), 3, 4, 5};
  const uint8_t reason[] = {2, 0, 0, 0};
  const auto add = [&](Study& s, int type, const void* data) {
    return gamut_exchange_add_typed_quantity(s.get(), "cycles", "1", nullptr, nullptr, 0, type,
                                             data, 2, nullptr, 0, &e);
  };
  Study base = fresh();
  CHECK(gamut_exchange_set_text(base.get(), "file_id", "test", &e) == 0);
  CHECK(gamut_exchange_set_revision(base.get(), 1, 0, 0, &e) == 0);
  CHECK(gamut_exchange_set_rows(base.get(), ids, 2, &e) == 0);
  CHECK(outcome(add(base, GAMUT_INT64, reserved), e) == "X8");
  CHECK(add(base, GAMUT_INT32, nullptr) != 0);
  CHECK(add(base, GAMUT_INT64, counts) == 0);
  CHECK(gamut_exchange_add_support(base.get(), "wall", "m", sites, 2, points, 4, &e) == 0);
  CHECK(gamut_exchange_add_typed_quantity(base.get(), "flux", "W m-2", "wall", nullptr, 0,
                                          GAMUT_FLOAT32, first, 4, nullptr, 0, &e) == 0);
  const auto batch = [&]() {
    Study s = fresh();
    CHECK(gamut_exchange_set_rows(s.get(), next_ids, 2, &e) == 0);
    CHECK(gamut_exchange_add_support(s.get(), "wall", "m", reversed, 2, reverse_points, 4, &e) == 0);
    CHECK(gamut_exchange_add_typed_quantity(s.get(), "flux", "W m-2", "wall", nullptr, 0,
                                            GAMUT_FLOAT32, last, 4, reason, 4, &e) == 0);
    return s;
  };
  Study wrong = batch();
  CHECK(add(wrong, GAMUT_FLOAT64, points) == 0);
  const std::string path = file("typed.nc");
  int64_t appended = -1;
  CHECK(outcome(gamut_exchange_create_revision(base.get(), wrong.get(), 2, path.c_str(),
                                                &appended, &e), e) == "R3");
  CHECK(!std::filesystem::exists(path));
  Study right = batch();
  CHECK(add(right, GAMUT_INT64, ends) == 0);
  CHECK(gamut_exchange_create_revision(base.get(), right.get(), 2, path.c_str(), &appended, &e) == 0);
  CHECK(appended == 2);
  Study read = open_study(path);
  if (!read) return;
  const int64_t c = quantity_index(read.get(), "cycles");
  const int64_t f = quantity_index(read.get(), "flux");
  int type = 0;
  CHECK(gamut_exchange_quantity_dtype(read.get(), c, &type, &e) == 0 && type == GAMUT_INT64);
  CHECK(gamut_exchange_quantity_dtype(read.get(), f, &type, &e) == 0 && type == GAMUT_FLOAT32);
  double untouched[] = {1, 2, 3, 4};
  CHECK(gamut_exchange_quantity_values(read.get(), c, untouched, 4, &e) != 0);
  CHECK(gamut_exchange_quantity_typed_values(read.get(), c, GAMUT_FLOAT64, untouched, 4,
                                              nullptr, 0, nullptr, nullptr, &e) != 0);
  CHECK(untouched[0] == 1 && untouched[3] == 4);
  int64_t exact[4] = {};
  CHECK(gamut_exchange_quantity_typed_values(read.get(), c, GAMUT_INT64, exact, 4,
                                              nullptr, 0, nullptr, nullptr, &e) == 0);
  CHECK(exact[0] == high && exact[1] == high + 1 && exact[2] == ends[0] && exact[3] == ends[1]);
  float flux[8] = {};
  Codes codes(8, 99);
  int64_t missing = -1;
  CHECK(gamut_exchange_quantity_typed_values(read.get(), f, GAMUT_FLOAT32, flux, 8,
                                              nullptr, 0, nullptr, nullptr, &e) != 0);
  CHECK(gamut_exchange_quantity_typed_values(read.get(), f, GAMUT_FLOAT32, flux, 8,
                                              codes.data(), 8, nullptr, &missing, &e) == 0);
  CHECK(std::signbit(flux[0]) && flux[1] == 0.1f && flux[4] == 3 && std::isnan(flux[5]));
  CHECK(flux[6] == 5 && flux[7] == 4 && missing == 1);
  CHECK(codes == Codes({0, 0, 0, 0, 0, 2, 0, 0}));
}

template <class T>
bool same_bits(const T* a, const T* b, std::size_t n) {
  return std::memcmp(a, b, n * sizeof(T)) == 0;
}

// Code 4, unspecified: missing for certain, with no cause given. Mixed with
// present float32 and float64 values, every bit kept (-0, a NaN payload).
// A status label claims nothing about values: a failed row may miss none,
// and a converged one may miss one.
void test_unspecified() {
  gamut_error e;
  const int64_t rows[] = {1, 2, 3};
  const char* statuses[] = {"converged", "failed"};
  const int32_t status[] = {1, 0, 1};
  double f64[] = {-0.0, kNan, 2.5};
  const uint64_t payload = 0x7ff8000000000123ULL;
  std::memcpy(&f64[1], &payload, sizeof(payload));
  const float f32[] = {std::numeric_limits<float>::quiet_NaN(), -0.0f, 1.5f};
  const Codes c64 = {0, GAMUT_EXCHANGE_UNSPECIFIED, 0};
  const Codes c32 = {GAMUT_EXCHANGE_UNSPECIFIED, 0, 0};
  const double complete[] = {1, 2, 3};
  const auto typed = [&](Study& s, const char* name, int dtype, const void* values,
                         const Codes& codes) {
    return outcome(gamut_exchange_add_typed_quantity(s.get(), name, "N", nullptr, nullptr, 0,
                                                     dtype, values, 3,
                                                     codes.empty() ? nullptr : codes.data(),
                                                     count(codes.size()), &e),
                   e);
  };
  Study s = fresh();
  CHECK(gamut_exchange_set_rows(s.get(), rows, 3, &e) == 0);
  CHECK(gamut_exchange_add_row_label(s.get(), "status", "status", statuses, 2, GAMUT_INT32,
                                     status, 3, &e) == 0);
  CHECK(typed(s, "f64", GAMUT_FLOAT64, f64, c64) == "ok");
  CHECK(typed(s, "f32", GAMUT_FLOAT32, f32, c32) == "ok");
  CHECK(gamut_exchange_add_quantity(s.get(), "complete", "K", nullptr, complete, 3, &e) == 0);

  // Still strict: 5 and 255, 4 beside a number or an infinity, a NaN with
  // code 0 or no codes, 4 on int64.
  const double finite[] = {1, 2, 3};
  const double infinite[] = {1, kInf, 3};
  const int64_t ints[] = {1, 2, 3};
  CHECK(typed(s, "q", GAMUT_FLOAT64, f64, {0, 6, 0}) == "X12");
  CHECK(typed(s, "q", GAMUT_FLOAT64, f64, {0, 255, 0}) == "X12");
  CHECK(typed(s, "q", GAMUT_FLOAT64, finite, c64) == "X12");
  CHECK(typed(s, "q", GAMUT_FLOAT64, infinite, c64) == "X12");
  CHECK(typed(s, "q", GAMUT_FLOAT64, f64, {0, 0, 0}) == "X8");
  CHECK(typed(s, "q", GAMUT_FLOAT64, f64, {}) == "X8");
  CHECK(typed(s, "q", GAMUT_INT64, ints, c64) == "X12");

  const std::string path = file("unspecified.nc");
  CHECK(gamut_exchange_create(s.get(), path.c_str(), &e) == 0);
  CHECK(has_link(path, "/gamut_reason_f64") && has_link(path, "/gamut_reason_f32"));
  CHECK(!has_link(path, "/gamut_reason_complete"));
  const Study read = open_study(path);
  if (!read) return;
  double v64[3] = {};
  float v32[3] = {};
  Codes r64(3, 99), r32(3, 99);
  int64_t n = -1, missing = -1;
  CHECK(gamut_exchange_quantity_typed_values(read.get(), quantity_index(read.get(), "f64"),
                                             GAMUT_FLOAT64, v64, 3, r64.data(), 3, &n, &missing,
                                             &e) == 0);
  CHECK(n == 3 && missing == 1 && r64 == c64 && same_bits(v64, f64, 3));
  CHECK(gamut_exchange_quantity_typed_values(read.get(), quantity_index(read.get(), "f32"),
                                             GAMUT_FLOAT32, v32, 3, r32.data(), 3, &n, &missing,
                                             &e) == 0);
  CHECK(n == 3 && missing == 1 && r32 == c32 && same_bits(v32, f32, 3));
  CHECK(same(data_of(read.get(), "complete"), Values{{1, 2, 3}, Codes(3, 0)}));

  // A reader refuses the unknown code 6. It accepts 2 as a different
  // declaration and must report it exactly as written.
  CHECK(opened(broken(path, "unspecified_6.nc", [](hid_t f) {
          return edit_code(f, "/gamut_reason_f64", 1, 6);
        })) == "X12");
  const Study failed = open_study(broken(path, "unspecified_2.nc", [](hid_t f) {
    return edit_code(f, "/gamut_reason_f64", 1, GAMUT_EXCHANGE_FAILED);
  }));
  if (failed) CHECK(data_of(failed.get(), "f64").reasons == Codes({0, GAMUT_EXCHANGE_FAILED, 0}));
}

void test_blocks() {
  gamut_error err;
  Study built = block_fixture();
  check_blocks(built.get());
  check_block_refusals(built.get());
  const std::string path = file("blocks.nc");
  CHECK(gamut_exchange_create(built.get(), path.c_str(), &err) == 0);
  const Study read = open_study(path);
  if (read == nullptr) return;
  check_blocks(read.get());
  check_block_refusals(read.get());
}

}  // namespace

int main() {
  H5Eset_auto2(H5E_DEFAULT, nullptr, nullptr);
  const gamut_test::ScratchDir dir("exchange_missing_files");
  g_dir = &dir;
  test_roundtrip();
  test_old_files();
  test_builder_rules();
  test_wire();
  test_append();
  test_reason_bytes();
  test_evaluate();
  test_blocks();
  test_typed_quantities();
  test_unspecified();
  std::printf("exchange_missing_tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
