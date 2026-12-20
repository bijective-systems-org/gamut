// Models and predictions of gamut-draft/2 through the C interface
// (experimental/exchange/SPEC.md sections 7 and 8). A model file holds two
// fixed supports, two ports, an operator identity and opaque payload bytes:
// it is written from a layout study and read back exactly, whatever the
// operator names, and the library checks its form, never its meaning. A
// prediction is a request the library checks, the application's answer,
// and a study the library checks and writes; the answers here are chosen
// by the test and computed from nothing. Each refusal carries its rule and
// leaves nothing at the path. Files are broken with plain HDF5 calls, as
// exchange_tests does.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <hdf5.h>
#include <hdf5_hl.h>

#include "gamut/exchange.h"
#include "scratch_dir.hpp"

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
using Model = std::unique_ptr<gamut_exchange_model, void (*)(gamut_exchange_model*)>;
using Request = std::unique_ptr<gamut_exchange_prediction, void (*)(gamut_exchange_prediction*)>;
using Bytes = std::vector<uint8_t>;

std::string outcome(int status, const gamut_error& err) {
  if (status == 0) return "ok";
  return err.rule[0] == '\0' ? std::string("error") : std::string(err.rule);
}

// This run's own directory, set by main.
const gamut_test::ScratchDir* g_dir = nullptr;

std::string file(const std::string& name) { return g_dir->file(name); }
bool exists(const std::string& path) { return std::filesystem::exists(path); }

std::string content_of(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), {});
}

int64_t count(std::size_t n) { return static_cast<int64_t>(n); }
std::size_t size_of(int64_t n) { return static_cast<std::size_t>(n); }
double as_double(int64_t v) { return static_cast<double>(v); }

const int64_t kBig = (int64_t(1) << 53) + 1;
const double kNaN = std::numeric_limits<double>::quiet_NaN();
const double kInf = std::numeric_limits<double>::infinity();
const double kFill = 9.969209968386869e+36;
// One more than the draft takes: of payload bytes or values, and of rows
// or sites.
const int64_t kTooManyValues = (int64_t(1) << 28) + 1;
const int64_t kTooManyRows = (int64_t(1) << 24) + 1;

// Every byte value once, 255 and then NUL in the middle.
Bytes every_byte() {
  Bytes b;
  for (int k = 0; k < 256; ++k) b.push_back(static_cast<uint8_t>((k + 128) & 0xff));
  return b;
}

// --- studies ------------------------------------------------------------------
// The input temp_left (K) on left, three sites in m; the output flux_right
// (W) on right, two sites in mm by default. A study also holds a stale
// flux_right of -1 everywhere, which no request reads.

using Table = std::map<int64_t, std::pair<double, double>>;
const Table kLeft = {{1, {0, 0}}, {2, {1, 0}}, {3, {0, 1}}};
const Table kRight = {{4, {5, 0}}, {5, {6, 0}}, {6, {5, 1}}};

double temp(int64_t row, int64_t site) {
  return 300 + as_double(row % 1000) + 0.25 * as_double(site);
}

// The query's input: rows x sites values in C order.
std::vector<double> temps(const std::vector<int64_t>& rows, const std::vector<int64_t>& sites) {
  std::vector<double> out;
  for (const int64_t r : rows) {
    for (const int64_t s : sites) out.push_back(temp(r, s));
  }
  return out;
}

struct Spec {
  const char* file_id = "training";
  int64_t revision = 1;                 // 0: none
  const char* marking = "internal";
  std::vector<int64_t> rows = {1, 2};
  bool with_left = true;
  std::vector<int64_t> left = {1, 2, 3};
  std::vector<int64_t> right = {4, 5};
  const char* left_units = "m";
  bool moved = false;                   // the first site of left moves
  bool with_input = true;
  const char* input_units = "K";
  const char* input_support = "left";   // "": a scalar
  bool with_flux = false;               // a second quantity on left
  bool input_on_axis = false;           // temp_left with a fixed axis of one label
  bool with_axes = false;               // an axis, and quantities on it, beside the ports
  int64_t missing_row = -1;             // a row whose first input value is missing
};

Spec query_spec() {
  Spec s;
  s.file_id = "observed";
  s.revision = 4;
  s.rows = {10, 11, 12, kBig};
  return s;
}

void add_support(gamut_exchange* s, const char* name, const char* units,
                 const std::vector<int64_t>& sites, const Table& table, bool moved) {
  std::vector<double> points;
  for (const int64_t id : sites) {
    const auto at = table.find(id);
    const std::pair<double, double> p =
        at == table.end() ? std::make_pair(100 + as_double(id), 0.0) : at->second;
    points.push_back(p.first);
    points.push_back(p.second);
  }
  if (moved && !points.empty()) points[0] += 0.5;
  gamut_error err;
  CHECK(gamut_exchange_add_support(s, name, units, sites.data(), count(sites.size()),
                                   points.data(), count(points.size()), &err) == 0);
}

void add_quantity(gamut_exchange* s, const char* name, const char* units, const char* support,
                  const std::vector<double>& v) {
  gamut_error err;
  CHECK(gamut_exchange_add_quantity(s, name, units, support, v.data(), count(v.size()), &err) ==
        0);
}

Study build(const Spec& spec) {
  gamut_error err;
  gamut_exchange* raw = nullptr;
  CHECK(gamut_exchange_new(&raw, &err) == 0);
  Study s(raw, gamut_exchange_release);
  if (spec.file_id) CHECK(gamut_exchange_set_text(s.get(), "file_id", spec.file_id, &err) == 0);
  if (spec.revision) CHECK(gamut_exchange_set_revision(s.get(), spec.revision, 0, 0, &err) == 0);
  if (spec.marking) CHECK(gamut_exchange_set_text(s.get(), "marking", spec.marking, &err) == 0);
  CHECK(gamut_exchange_set_rows(s.get(), spec.rows.data(), count(spec.rows.size()), &err) == 0);
  if (spec.with_left) add_support(s.get(), "left", spec.left_units, spec.left, kLeft, spec.moved);
  add_support(s.get(), "right", "mm", spec.right, kRight, false);
  if (spec.with_input) {
    const std::string on = spec.input_support;
    const std::vector<int64_t> sites =
        on.empty() ? std::vector<int64_t>{0} : (on == "left" ? spec.left : spec.right);
    std::vector<double> v = temps(spec.rows, sites);
    if (spec.input_on_axis) {
      // The same values, each now at the one position of an axis.
      const char* label = "x";
      const char* axis = "component";
      CHECK(gamut_exchange_add_label_axis(s.get(), axis, &label, 1, &err) == 0);
      CHECK(gamut_exchange_add_quantity_on_axes(s.get(), "temp_left", spec.input_units,
                                                spec.input_support, &axis, 1, v.data(),
                                                count(v.size()), &err) == 0);
    } else if (spec.missing_row >= 0) {
      Bytes reasons(v.size(), GAMUT_EXCHANGE_PRESENT);
      for (std::size_t r = 0; r < spec.rows.size(); ++r) {
        if (spec.rows[r] != spec.missing_row) continue;
        v[r * sites.size()] = kNaN;
        reasons[r * sites.size()] = GAMUT_EXCHANGE_FAILED;
      }
      CHECK(gamut_exchange_add_quantity_with_reasons(
                s.get(), "temp_left", spec.input_units, spec.input_support, nullptr, 0, v.data(),
                count(v.size()), reasons.data(), count(reasons.size()), &err) == 0);
    } else {
      add_quantity(s.get(), "temp_left", spec.input_units, spec.input_support, v);
    }
  }
  if (spec.with_flux) add_quantity(s.get(), "flux_left", "W", "left", temps(spec.rows, spec.left));
  if (spec.with_axes) {
    const std::vector<double> freq = {1, 2};
    const char* axis = "freq";
    CHECK(gamut_exchange_add_coordinate_axis(s.get(), axis, "Hz", freq.data(), 2, &err) == 0);
    const std::vector<double> spectrum(2 * spec.rows.size(), 0.5);
    CHECK(gamut_exchange_add_quantity_on_axes(s.get(), "spectrum", "Pa", nullptr, &axis, 1,
                                              spectrum.data(), count(spectrum.size()),
                                              &err) == 0);
    const std::vector<double> vector_right(2 * spec.rows.size() * spec.right.size(), 1.5);
    CHECK(gamut_exchange_add_quantity_on_axes(s.get(), "flux_vector", "W", "right", &axis, 1,
                                              vector_right.data(), count(vector_right.size()),
                                              &err) == 0);
  }
  add_quantity(s.get(), "flux_right", "W", "right",
               std::vector<double>(spec.rows.size() * spec.right.size(), -1.0));
  return s;
}

std::string written(const Spec& spec, const std::string& name) {
  const std::string path = file(name);
  gamut_error err;
  CHECK(gamut_exchange_create(build(spec).get(), path.c_str(), &err) == 0);
  return path;
}

Study open_study(const std::string& path) {
  gamut_error err;
  gamut_exchange* raw = nullptr;
  int reader = 0;
  CHECK(gamut_exchange_identify(path.c_str(), &reader, &err) == 0);
  CHECK(reader == GAMUT_EXCHANGE_STUDY);
  CHECK(gamut_exchange_open(path.c_str(), &raw, &err) == 0);
  return Study(raw, gamut_exchange_release);
}

std::string opened_study(const std::string& path, std::string* where = nullptr) {
  gamut_error err;
  gamut_exchange* s = nullptr;
  const int status = gamut_exchange_open(path.c_str(), &s, &err);
  gamut_exchange_release(s);
  if (where != nullptr) *where = err.path;
  return outcome(status, err);
}

std::vector<int64_t> rows_of(const gamut_exchange* s) {
  gamut_error err;
  int64_t n = 0;
  CHECK(gamut_exchange_rows(s, nullptr, 0, &n, &err) == 0);
  std::vector<int64_t> ids(size_of(n));
  CHECK(gamut_exchange_rows(s, ids.data(), n, &n, &err) == 0);
  return ids;
}

struct Geometry {
  std::string units;
  std::vector<int64_t> sites;
  std::vector<double> points;
};

Geometry support_of(const gamut_exchange* s, const char* name) {
  gamut_error err;
  int64_t index = -1, n = 0;
  char units[GAMUT_EXCHANGE_NAME_SIZE] = "";
  CHECK(gamut_exchange_find(s, GAMUT_EXCHANGE_SUPPORTS, name, &index, &err) == 0);
  CHECK(gamut_exchange_support(s, index, nullptr, 0, units, sizeof units, &n, &err) == 0);
  Geometry g{units, std::vector<int64_t>(size_of(n)), std::vector<double>(2 * size_of(n))};
  CHECK(gamut_exchange_support_sites(s, index, g.sites.data(), n, g.points.data(), 2 * n,
                                     &err) == 0);
  return g;
}

std::vector<double> values_of(const gamut_exchange* s, const char* name) {
  gamut_error err;
  int64_t index = -1, n = 0;
  CHECK(gamut_exchange_find(s, GAMUT_EXCHANGE_QUANTITIES, name, &index, &err) == 0);
  CHECK(gamut_exchange_quantity(s, index, nullptr, 0, nullptr, 0, nullptr, 0, &n, &err) == 0);
  std::vector<double> v(size_of(n));
  CHECK(gamut_exchange_quantity_values(s, index, v.data(), n, &err) == 0);
  return v;
}

std::string units_of(const gamut_exchange* s, const char* name) {
  gamut_error err;
  int64_t index = -1;
  char units[GAMUT_EXCHANGE_NAME_SIZE] = "";
  CHECK(gamut_exchange_find(s, GAMUT_EXCHANGE_QUANTITIES, name, &index, &err) == 0);
  CHECK(gamut_exchange_quantity(s, index, nullptr, 0, units, sizeof units, nullptr, 0, nullptr,
                                &err) == 0);
  return units;
}

int64_t members(const gamut_exchange* s, int what) {
  gamut_error err;
  int64_t n = -1;
  CHECK(gamut_exchange_count(s, what, &n, &err) == 0);
  return n;
}

std::string text_of(const gamut_exchange* s, const char* key) {
  gamut_error err;
  std::vector<char> text(GAMUT_EXCHANGE_TEXT_SIZE);
  int present = 0;
  CHECK(gamut_exchange_get_text(s, key, text.data(), text.size(), nullptr, &present, &err) == 0);
  return present ? std::string(text.data()) : std::string("(absent)");
}

struct Attribution {
  int present = -1;
  std::string op, model_id, query_id, input, output;
  int64_t model_revision = 0, query_revision = 0;
};

Attribution attribution_of(const gamut_exchange* s) {
  gamut_error err;
  char op[GAMUT_EXCHANGE_NAME_SIZE] = "", model_id[GAMUT_EXCHANGE_NAME_SIZE] = "";
  char query_id[GAMUT_EXCHANGE_NAME_SIZE] = "", input[GAMUT_EXCHANGE_NAME_SIZE] = "";
  char output[GAMUT_EXCHANGE_NAME_SIZE] = "";
  Attribution a;
  CHECK(gamut_exchange_get_attribution(s, &a.present, op, sizeof op, model_id, sizeof model_id,
                                       &a.model_revision, query_id, sizeof query_id,
                                       &a.query_revision, input, sizeof input, output,
                                       sizeof output, &err) == 0);
  a.op = op;
  a.model_id = model_id;
  a.query_id = query_id;
  a.input = input;
  a.output = output;
  return a;
}

// --- models -------------------------------------------------------------------

const char kOp[] = "org.example/response-table";

struct ModelArgs {
  const char* input = "temp_left";
  const char* output = "flux_right";
  const char* id = "conduction";
  int64_t revision = 2;
  const char* op = kOp;
  Bytes payload = every_byte();
};

// What creating a model from `layout` at the new file `name` gives; a
// refusal leaves nothing at the path, a success reports nothing left over.
std::string create_model(const gamut_exchange* layout, const ModelArgs& a, const std::string& name,
                         std::string* where = nullptr) {
  const std::string path = file(name);
  gamut_error err;
  const int status =
      gamut_exchange_create_model(layout, a.input, a.output, a.id, a.revision, a.op,
                                  a.payload.data(), count(a.payload.size()), path.c_str(), &err);
  if (status == 0) {
    CHECK(err.message[0] == '\0');
  } else {
    CHECK(!exists(path));
  }
  if (where != nullptr) *where = err.path;
  return outcome(status, err);
}

Model open_model(const std::string& path) {
  gamut_error err;
  gamut_exchange_model* raw = nullptr;
  int reader = 0;
  CHECK(gamut_exchange_identify(path.c_str(), &reader, &err) == 0);
  CHECK(reader == GAMUT_EXCHANGE_FIELD_MODEL);
  CHECK(gamut_exchange_open_model(path.c_str(), &raw, &err) == 0);
  return Model(raw, gamut_exchange_model_release);
}

std::string opened_model(const std::string& path, std::string* where = nullptr) {
  gamut_error err;
  gamut_exchange_model* m = nullptr;
  const int status = gamut_exchange_open_model(path.c_str(), &m, &err);
  CHECK((status == 0) == (m != nullptr));
  gamut_exchange_model_release(m);
  if (where != nullptr) *where = err.path;
  return outcome(status, err);
}

std::string model_text(const gamut_exchange_model* m, const char* key) {
  gamut_error err;
  std::vector<char> text(GAMUT_EXCHANGE_TEXT_SIZE);
  int present = 0;
  CHECK(gamut_exchange_model_get_text(m, key, text.data(), text.size(), nullptr, &present,
                                      &err) == 0);
  return present ? std::string(text.data()) : std::string("(absent)");
}

std::string operator_of(const gamut_exchange_model* m) {
  gamut_error err;
  char op[GAMUT_EXCHANGE_NAME_SIZE] = "";
  CHECK(gamut_exchange_model_operator(m, op, sizeof op, &err) == 0);
  return op;
}

Bytes payload_of(const gamut_exchange_model* m) {
  gamut_error err;
  int64_t n = -1;
  CHECK(gamut_exchange_model_payload(m, nullptr, 0, &n, &err) == 0);
  Bytes b(size_of(n));
  CHECK(gamut_exchange_model_payload(m, b.data(), n, &n, &err) == 0);
  return b;
}

struct PortInfo {
  std::string quantity, units, support, support_units;
  std::vector<int64_t> sites;
  std::vector<double> points;
};

PortInfo port_of(const gamut_exchange_model* m, int which) {
  gamut_error err;
  char quantity[GAMUT_EXCHANGE_NAME_SIZE], units[GAMUT_EXCHANGE_NAME_SIZE];
  char support[GAMUT_EXCHANGE_NAME_SIZE], support_units[GAMUT_EXCHANGE_NAME_SIZE];
  int64_t n = -1;
  PortInfo p;
  if (gamut_exchange_model_port(m, which, quantity, sizeof quantity, units, sizeof units, support,
                                sizeof support, support_units, sizeof support_units, &n,
                                &err) != 0) {
    CHECK(false);
    return p;
  }
  p = {quantity, units, support, support_units, std::vector<int64_t>(size_of(n)),
       std::vector<double>(2 * size_of(n))};
  CHECK(gamut_exchange_model_port_sites(m, which, p.sites.data(), n, p.points.data(), 2 * n,
                                        &err) == 0);
  return p;
}

// --- predictions --------------------------------------------------------------

struct Prepared {
  std::string outcome;
  std::string where;
  Request request{nullptr, gamut_exchange_prediction_release};
};

// The request to apply `m` to `rows` of `query`, or its refusal, after
// which the request pointer is NULL.
Prepared prepare(const gamut_exchange_model* m, const gamut_exchange* query,
                 const std::vector<int64_t>& rows, const char* id = "forecast",
                 int64_t revision = 1) {
  gamut_error err;
  int placeholder = 0;
  auto* raw = reinterpret_cast<gamut_exchange_prediction*>(&placeholder);
  const int status = gamut_exchange_prepare_prediction(m, query, rows.data(), count(rows.size()),
                                                       id, revision, &raw, &err);
  Prepared p;
  p.outcome = outcome(status, err);
  p.where = err.path;
  if (status == 0) {
    p.request.reset(raw);
  } else {
    CHECK(raw == nullptr);
  }
  return p;
}

struct Inputs {
  std::vector<int64_t> rows;
  std::vector<double> values;
  int64_t n_inputs = -1, n_outputs = -1;
};

Inputs inputs_of(const gamut_exchange_prediction* p) {
  gamut_error err;
  int64_t n_rows = -1;
  Inputs in;
  CHECK(gamut_exchange_prediction_input(p, nullptr, 0, nullptr, 0, &n_rows, &in.n_inputs,
                                        &in.n_outputs, &err) == 0);
  in.rows.resize(size_of(n_rows));
  in.values.resize(size_of(n_rows * in.n_inputs));
  CHECK(gamut_exchange_prediction_input(p, in.rows.data(), n_rows, in.values.data(),
                                        count(in.values.size()), nullptr, nullptr, nullptr,
                                        &err) == 0);
  return in;
}

// The application's answer for a request.
struct Answer {
  const char* output = "flux_right";
  const char* support = "right";
  std::vector<int64_t> rows;
  std::vector<int64_t> sites = {4, 5};
  std::vector<double> values;
};

// What writing `a` at `name` gives; a refusal leaves no new file there, a
// success reports nothing left over.
std::string write_answer(const gamut_exchange_prediction* p, const Answer& a,
                         const std::string& name, std::string* where = nullptr) {
  const std::string path = file(name);
  const bool existed = exists(path);
  gamut_error err;
  const int status = gamut_exchange_write_prediction(
      p, a.output, a.support, a.rows.data(), count(a.rows.size()), a.sites.data(),
      count(a.sites.size()), a.values.data(), count(a.values.size()), path.c_str(), &err);
  if (status == 0) {
    CHECK(err.message[0] == '\0');
  } else if (!existed) {
    CHECK(!exists(path));
  }
  if (where != nullptr) *where = err.path;
  return outcome(status, err);
}

// --- breaking files -----------------------------------------------------------

// A copy of `source` at `name`, changed by `edit` on the copy open to write.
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

// A scalar UTF-8 string attribute, replacing any of that name.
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

// A scalar little-endian int64 attribute, replacing any of that name.
bool int_attr(hid_t f, const char* object, const char* name, int64_t value) {
  const hid_t obj = H5Oopen(f, object, H5P_DEFAULT);
  if (obj < 0) return false;
  if (H5Aexists(obj, name) > 0) H5Adelete(obj, name);
  const hid_t space = H5Screate(H5S_SCALAR);
  const hid_t attr = H5Acreate2(obj, name, H5T_STD_I64LE, space, H5P_DEFAULT, H5P_DEFAULT);
  const bool ok = attr >= 0 && H5Awrite(attr, H5T_NATIVE_INT64, &value) >= 0;
  if (attr >= 0) H5Aclose(attr);
  H5Sclose(space);
  H5Oclose(obj);
  return ok;
}

bool drop_attr(hid_t f, const char* object, const char* name) {
  return H5Adelete_by_name(f, object, name, H5P_DEFAULT) >= 0;
}

// Moves axis `axis` of `dataset` from the dimension scale `from` to `to`.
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

// A coordinate axis `name` of one coordinate, laid out as the library lays
// one out.
bool add_axis(hid_t f, const char* name) {
  const hsize_t one = 1;
  const double value = 0;
  const hid_t space = H5Screate_simple(1, &one, nullptr);
  const hid_t d = H5Dcreate2(f, name, H5T_IEEE_F64LE, space, H5P_DEFAULT, H5P_DEFAULT,
                             H5P_DEFAULT);
  const bool ok = d >= 0 &&
                  H5Dwrite(d, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, &value) >= 0 &&
                  H5DSset_scale(d, name) >= 0;
  if (d >= 0) H5Dclose(d);
  H5Sclose(space);
  return ok && text_attr(f, name, "gamut_kind", "coordinates") && text_attr(f, name, "units", "1");
}

// Writes the whole payload dataset.
bool overwrite_payload(hid_t f, const Bytes& data) {
  const hid_t d = H5Dopen2(f, "gamut_payload", H5P_DEFAULT);
  if (d < 0) return false;
  const bool ok = H5Dwrite(d, H5T_NATIVE_UINT8, H5S_ALL, H5S_ALL, H5P_DEFAULT, data.data()) >= 0;
  H5Dclose(d);
  return ok;
}

// Replaces the payload of the model ModelArgs() describes, and its
// dimension, by `length` entries of `type`: zeros when `written`, otherwise
// storage never allocated. The payload's attributes are set again.
bool replace_payload(hid_t f, hid_t type, hsize_t length, bool written) {
  const hid_t old = H5Dopen2(f, "gamut_payload", H5P_DEFAULT);
  const hid_t old_dim = H5Dopen2(f, "gamut_payload_bytes", H5P_DEFAULT);
  bool ok = old >= 0 && old_dim >= 0 && H5DSdetach_scale(old, old_dim, 0) >= 0;
  if (old_dim >= 0) H5Dclose(old_dim);
  if (old >= 0) H5Dclose(old);
  ok = ok && H5Ldelete(f, "gamut_payload", H5P_DEFAULT) >= 0 &&
       H5Ldelete(f, "gamut_payload_bytes", H5P_DEFAULT) >= 0;
  const hid_t space = H5Screate_simple(1, &length, nullptr);
  const hid_t dim = ok ? H5Dcreate2(f, "gamut_payload_bytes", H5T_IEEE_F32LE, space, H5P_DEFAULT,
                                    H5P_DEFAULT, H5P_DEFAULT)
                       : -1;
  const hid_t d = dim >= 0 ? H5Dcreate2(f, "gamut_payload", type, space, H5P_DEFAULT,
                                        H5P_DEFAULT, H5P_DEFAULT)
                           : -1;
  ok = d >= 0 &&
       H5DSset_scale(dim, "This is a netCDF dimension but not a netCDF variable.") >= 0 &&
       H5DSattach_scale(d, dim, 0) >= 0;
  if (ok && written && length > 0) {
    const Bytes zeros(size_of(static_cast<int64_t>(length)) * H5Tget_size(type), 0);
    ok = H5Dwrite(d, type, H5S_ALL, H5S_ALL, H5P_DEFAULT, zeros.data()) >= 0;
  }
  if (d >= 0) H5Dclose(d);
  if (dim >= 0) H5Dclose(dim);
  H5Sclose(space);
  const std::pair<const char*, const char*> attrs[] = {
      {"gamut_kind", "payload"},        {"gamut_operator", kOp},
      {"gamut_input", "temp_left"},     {"gamut_input_units", "K"},
      {"gamut_input_support", "left"},  {"gamut_output", "flux_right"},
      {"gamut_output_units", "W"},      {"gamut_output_support", "right"}};
  for (const auto& a : attrs) ok = ok && text_attr(f, "gamut_payload", a.first, a.second);
  return ok;
}

// --- models -------------------------------------------------------------------

void test_public_notes() {
  const Study layout = build(Spec());
  const gamut_exchange_note label = {"marking", GAMUT_EXCHANGE_NOTE_TEXT, "blue stripe", 0, 0};
  gamut_error err;
  CHECK(gamut_exchange_set_notes(layout.get(), &label, 1, &err) == 0);
  const gamut_exchange_note entries[] = {
      {"step", GAMUT_EXCHANGE_NOTE_INT64, nullptr, kBig, 0},
      {"step", GAMUT_EXCHANGE_NOTE_FLOAT64, nullptr, 0, 1.5}};
  CHECK(gamut_exchange_set_notes(layout.get(), entries, 2, &err) != 0);
  CHECK(gamut_exchange_set_notes(layout.get(), nullptr, 1, &err) != 0);
  CHECK(gamut_exchange_set_notes(layout.get(), nullptr, -1, &err) != 0);
  CHECK(gamut_exchange_set_notes(layout.get(), &label, 1025, &err) != 0);
  int64_t n = -1;
  CHECK(gamut_exchange_note_count(layout.get(), &n, &err) == 0 && n == 1);
  int kind = -1;
  char key[16] = "key", text[16] = "text";
  for (const auto i : {-1, 0, 1}) {
    const auto capacity = i == 0 ? std::size_t(2) : sizeof text;
    CHECK(gamut_exchange_note_at(layout.get(), i, key, sizeof key, &kind, text, capacity, nullptr,
                                 nullptr, &err) != 0);
    CHECK(std::string(key) == "key" && kind == -1 && std::string(text) == "text");
  }
  CHECK(gamut_exchange_note_at(layout.get(), 0, key, sizeof key, &kind, text, sizeof text,
                               nullptr, nullptr, &err) == 0);
  CHECK(std::string(key) == "marking" && kind == GAMUT_EXCHANGE_NOTE_TEXT);
  CHECK(std::string(text) == "blue stripe");
  CHECK(text_of(layout.get(), "marking") == "internal");

  const ModelArgs a;
  CHECK(create_model(layout.get(), a, "plain.nc") == "ok");
  const Model plain = open_model(file("plain.nc"));
  CHECK(gamut_exchange_model_note_count(plain.get(), &n, &err) == 0 && n == 0);

  const auto path = file("annotated.nc");
  const auto save = [&](int64_t count_notes) {
    return gamut_exchange_create_model_with_notes(
        layout.get(), a.input, a.output, a.id, a.revision, a.op, a.payload.data(),
        count(a.payload.size()), entries, count_notes, path.c_str(), &err);
  };
  CHECK(save(2) != 0 && !exists(path));
  CHECK(save(1) == 0);
  const Model model = open_model(path);
  CHECK(gamut_exchange_model_note_count(model.get(), &n, &err) == 0 && n == 1);
  int64_t step = 0;
  CHECK(gamut_exchange_model_note_at(model.get(), 0, key, sizeof key, &kind, nullptr, 0, &step,
                                     nullptr, &err) == 0);
  CHECK(std::string(key) == "step" && kind == GAMUT_EXCHANGE_NOTE_INT64 && step == kBig);
  CHECK(model_text(model.get(), "marking") == "internal");
}

void test_model_roundtrip() {
  const Spec spec;
  const Study layout = build(spec);
  // A split describes the observations. It never selects the rows
  // that trained an externally supplied operator.
  const char* categories[] = {"test", "train"};
  std::vector<int32_t> codes(spec.rows.size(), 1);
  gamut_error label_error;
  CHECK(gamut_exchange_add_row_label(layout.get(), "fold", "split", categories, 2,
                                     GAMUT_INT32, codes.data(), count(codes.size()), &label_error) == 0);
  const ModelArgs args;
  const std::string path = file("model.nc");
  CHECK(create_model(layout.get(), args, "model.nc") == "ok");
  const Model m = open_model(path);
  if (m == nullptr) return;

  // The operator, the identity and the marking, as declared.
  gamut_error err;
  CHECK(operator_of(m.get()) == kOp);
  CHECK(model_text(m.get(), "file_id") == "conduction");
  CHECK(model_text(m.get(), "marking") == "internal");
  CHECK(model_text(m.get(), "note") == "(absent)");
  int64_t revision = 0, parent = -1;
  int has_parent = -1;
  CHECK(gamut_exchange_model_get_revision(m.get(), &revision, &has_parent, &parent, &err) == 0);
  CHECK(revision == 2 && has_parent == 0);

  // The ports, each with its units and its support whole: three input
  // sites, two output sites.
  const PortInfo in = port_of(m.get(), GAMUT_EXCHANGE_INPUT);
  CHECK(in.quantity == "temp_left" && in.units == "K" && in.support == "left" &&
        in.support_units == "m");
  CHECK(in.sites == std::vector<int64_t>({1, 2, 3}));
  CHECK(in.points == std::vector<double>({0, 0, 1, 0, 0, 1}));
  const PortInfo out = port_of(m.get(), GAMUT_EXCHANGE_OUTPUT);
  CHECK(out.quantity == "flux_right" && out.units == "W" && out.support == "right" &&
        out.support_units == "mm");
  CHECK(out.sites == std::vector<int64_t>({4, 5}));
  CHECK(out.points == std::vector<double>({5, 0, 6, 0}));

  // The payload, every byte value, NUL and 255 included, exactly.
  CHECK(payload_of(m.get()) == every_byte());

  // In the file: no rows; the bytes as uint8 on their own dimension.
  const hid_t f = H5Fopen(path.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT);
  CHECK(f >= 0);
  if (f >= 0) {
    CHECK(H5Lexists(f, "row", H5P_DEFAULT) == 0);
    CHECK(H5Aexists_by_name(f, "/", "gamut_content", H5P_DEFAULT) > 0);
    const hid_t d = H5Dopen2(f, "gamut_payload", H5P_DEFAULT);
    const hid_t type = d >= 0 ? H5Dget_type(d) : -1;
    const hid_t space = d >= 0 ? H5Dget_space(d) : -1;
    CHECK(type >= 0 && H5Tequal(type, H5T_STD_U8LE) > 0);
    CHECK(space >= 0 && H5Sget_simple_extent_npoints(space) == 256);
    Bytes stored(256, 0);
    CHECK(d >= 0 && H5Dread(d, H5T_NATIVE_UINT8, H5S_ALL, H5S_ALL, H5P_DEFAULT,
                            stored.data()) >= 0);
    CHECK(stored == every_byte());
    if (space >= 0) H5Sclose(space);
    if (type >= 0) H5Tclose(type);
    if (d >= 0) H5Dclose(d);
    H5Fclose(f);
  }

  // A model is not a study, nor a study a model.
  std::string where;
  CHECK(opened_study(path, &where) == "M1");
  CHECK(opened_model(written(Spec(), "layout.nc"), &where) == "M1");

  // Any operator identity of 1 to 255 bytes of UTF-8 and any payload of one
  // or more bytes, stored and read back as given; none is recognized.
  const std::pair<std::string, Bytes> cases[] = {
      {"kriging?variant=7", {0}},
      {"r\xc3\xa9ponse/\xce\xb2-2", {255}},
      {"lookup table, 2 columns", {0, 0, 0}},
      {std::string(255, 'z'), {10, 0, 255, 13}},
  };
  int k = 0;
  for (const auto& c : cases) {
    ModelArgs a;
    a.op = c.first.c_str();
    a.payload = c.second;
    const std::string name = "operator_" + std::to_string(k++) + ".nc";
    CHECK(create_model(layout.get(), a, name) == "ok");
    const Model back = open_model(file(name));
    if (back == nullptr) continue;
    CHECK(operator_of(back.get()) == c.first);
    CHECK(payload_of(back.get()) == c.second);
  }

  // Ports of the same shape, three sites each.
  Spec square;
  square.right = {4, 5, 6};
  CHECK(create_model(build(square).get(), args, "square.nc") == "ok");
  const Model sq = open_model(file("square.nc"));
  if (sq != nullptr) {
    CHECK(port_of(sq.get(), GAMUT_EXCHANGE_OUTPUT).sites == std::vector<int64_t>({4, 5, 6}));
  }

  // An unmarked layout gives an unmarked model.
  Spec unmarked;
  unmarked.marking = nullptr;
  CHECK(create_model(build(unmarked).get(), args, "unmarked.nc") == "ok");
  const Model u = open_model(file("unmarked.nc"));
  if (u != nullptr) CHECK(model_text(u.get(), "marking") == "(absent)");
}

// A line and a volume in one model. The last coordinate is significant
// even when the first two and every site ID agree.
void test_port_dimensions() {
  const int64_t row = 10, left = 3, right[] = {4, 5};
  const double x[] = {2, 0};
  gamut_error err;
  auto make = [&](double z, int64_t width) {
    gamut_exchange* raw = nullptr;
    CHECK(gamut_exchange_new(&raw, &err) == 0);
    Study s(raw, gamut_exchange_release);
    CHECK(gamut_exchange_set_text(raw, "file_id", "experiment", &err) == 0);
    CHECK(gamut_exchange_set_revision(raw, 1, 0, 0, &err) == 0);
    CHECK(gamut_exchange_set_rows(raw, &row, 1, &err) == 0);
    const double xyz[] = {1, 2, 3, 4, 5, z};
    CHECK(gamut_exchange_add_support_nd(raw, "left", "m", width, &left, 1, x, width, &err) == 0);
    CHECK(gamut_exchange_add_support_nd(raw, "right", "m", 3, right, 2, xyz, 6, &err) == 0);
    add_quantity(raw, "temp_left", "K", "left", {289});
    add_quantity(raw, "flux_right", "W", "right", {11, 12});
    return s;
  };
  const Study layout = make(6, 1);
  CHECK(create_model(layout.get(), ModelArgs(), "mixed.nc") == "ok");
  const Model m = open_model(file("mixed.nc"));
  if (!m) return;
  int64_t d = 0;
  const int in = GAMUT_EXCHANGE_INPUT, out = GAMUT_EXCHANGE_OUTPUT;
  CHECK(gamut_exchange_model_port_dimensions(m.get(), in, &d, &err) == 0 && d == 1);
  CHECK(gamut_exchange_model_port_dimensions(m.get(), out, &d, &err) == 0 && d == 3);
  int64_t ids[] = {-1, -1};
  double points[6] = {};
  CHECK(outcome(gamut_exchange_model_port_sites(m.get(), in, ids, 2, points, 6, &err), err) ==
        "X5");
  CHECK(ids[0] == -1 && points[0] == 0);
  CHECK(gamut_exchange_model_port_sites_nd(m.get(), out, d, ids, 2, points, 6, &err) == 0);
  CHECK(ids[1] == 5 && points[5] == 6);
  // Only the input comes from the query. Turning the ports around
  // makes the same change to z a disagreement in the required input.
  const Study shifted = make(7, 1);
  CHECK(prepare(m.get(), shifted.get(), {row}).outcome == "ok");
  ModelArgs reverse;
  std::swap(reverse.input, reverse.output);
  CHECK(create_model(layout.get(), reverse, "reverse.nc") == "ok");
  const Model reverse_model = open_model(file("reverse.nc"));
  CHECK(prepare(reverse_model.get(), layout.get(), {row}).outcome == "ok");
  CHECK(prepare(reverse_model.get(), shifted.get(), {row}).outcome == "P2");
  CHECK(create_model(make(-0., 1).get(), reverse, "zero.nc") == "ok");
  const Model zero = open_model(file("zero.nc"));
  CHECK(prepare(zero.get(), make(+0., 1).get(), {row}).outcome == "ok");
  CHECK(prepare(m.get(), make(6, 2).get(), {row}).outcome == "P2");
  // The layout can describe a direction. The port cannot carry it.
  const Study directed = make(6, 1);
  CHECK(gamut_exchange_set_component(directed.get(), "flux_right", "heat", "z", &err) == 0);
  CHECK(create_model(directed.get(), ModelArgs(), "component_output.nc") == "M3");
  CHECK(create_model(directed.get(), reverse, "component_input.nc") == "M3");
  CHECK(prepare(reverse_model.get(), directed.get(), {row}).outcome == "P2");
  CHECK(prepare(m.get(), directed.get(), {row}).outcome == "ok");
  const Study rounded = make(6, 1);
  CHECK(gamut_exchange_set_round_bits(rounded.get(), "flux_right", 1, 10, &err) == 0);
  CHECK(create_model(rounded.get(), ModelArgs(), "rounded_output.nc") == "M3");
  CHECK(create_model(rounded.get(), reverse, "rounded_input.nc") == "M3");
  CHECK(prepare(reverse_model.get(), rounded.get(), {row}).outcome == "P2");
  CHECK(prepare(m.get(), rounded.get(), {row}).outcome == "ok");
  // The model has no connectivity. Neither port can acquire cells.
  const Study meshed = make(6, 1);
  const int64_t edge = 12, offsets[] = {0, 2};
  const uint8_t line = 3;
  CHECK(gamut_exchange_set_cells(meshed.get(), "right", &edge, 1, &line, 1,
                                 offsets, 2, right, 2, &err) == 0);
  CHECK(create_model(meshed.get(), ModelArgs(), "cell_output.nc") == "M3");
  CHECK(create_model(meshed.get(), reverse, "cell_input.nc") == "M3");
  CHECK(prepare(reverse_model.get(), meshed.get(), {row}).outcome == "P2");
  CHECK(prepare(m.get(), meshed.get(), {row}).outcome == "ok");
  const Prepared p = prepare(m.get(), layout.get(), {row});
  CHECK(p.outcome == "ok");
  if (!p.request) return;
  Answer a;
  a.rows = {row};
  a.values = {10, 15};
  CHECK(write_answer(p.request.get(), a, "mixed_output.nc") == "ok");
  const Study answer = open_study(file("mixed_output.nc"));
  CHECK(outcome(gamut_exchange_set_cells(answer.get(), "right", &edge, 1, &line, 1,
                                         offsets, 2, right, 2, &err), err) == "P7");
  for (int64_t i : {0, 1}) {
    CHECK(gamut_exchange_support_dimensions(answer.get(), i, &d, &err) == 0);
    CHECK(gamut_exchange_support_sites_nd(answer.get(), i, d, ids, 2, points, 6, &err) == 0);
    CHECK((ids[0] == left && d == 1 && points[0] == 2) ||
          (ids[0] == right[0] && d == 3 && points[5] == 6));
  }
}

// Every output of a model's inspection: refused, untouched, when it does
// not fit.
void test_model_outputs() {
  CHECK(create_model(build(Spec()).get(), ModelArgs(), "outputs.nc") == "ok");
  const Model m = open_model(file("outputs.nc"));
  if (m == nullptr) return;
  gamut_error err;

  // The payload's length alone, then too small or negative a capacity.
  int64_t n = -1;
  CHECK(gamut_exchange_model_payload(m.get(), nullptr, 0, &n, &err) == 0);
  CHECK(n == 256);
  const Bytes untouched(258, 0xa5);
  Bytes buffer = untouched;
  n = -1;
  CHECK(outcome(gamut_exchange_model_payload(m.get(), buffer.data(), 255, &n, &err), err) ==
        "error");
  CHECK(buffer == untouched && n == -1);
  CHECK(outcome(gamut_exchange_model_payload(m.get(), buffer.data(), -1, &n, &err), err) ==
        "error");
  CHECK(buffer == untouched && n == -1);
  // Room to spare: the bytes, and the rest as it was.
  CHECK(gamut_exchange_model_payload(m.get(), buffer.data(), 258, &n, &err) == 0);
  CHECK(n == 256 && Bytes(buffer.begin(), buffer.begin() + 256) == every_byte());
  CHECK(buffer[256] == 0xa5 && buffer[257] == 0xa5);
  CHECK(outcome(gamut_exchange_model_payload(nullptr, nullptr, 0, &n, &err), err) == "error");

  // The operator needs its bytes and a NUL.
  const std::string op = kOp;
  char text[64];
  std::fill(std::begin(text), std::end(text), '#');
  CHECK(outcome(gamut_exchange_model_operator(m.get(), text, op.size(), &err), err) == "error");
  CHECK(std::string(text, sizeof text) == std::string(sizeof text, '#'));
  CHECK(gamut_exchange_model_operator(m.get(), text, op.size() + 1, &err) == 0);
  CHECK(std::string(text) == op);

  // Metadata: an unknown key, and a value that does not fit.
  std::fill(std::begin(text), std::end(text), '#');
  CHECK(outcome(gamut_exchange_model_get_text(m.get(), "owner", text, sizeof text, nullptr,
                                              nullptr, &err), err) == "error");
  std::size_t length = 42;
  int present = -1;
  CHECK(outcome(gamut_exchange_model_get_text(m.get(), "marking", text, 8, &length, &present,
                                              &err), err) == "error");
  CHECK(std::string(text, sizeof text) == std::string(sizeof text, '#'));
  CHECK(length == 42 && present == -1);

  // Ports: only the two, and room for every site.
  for (const int which : {0, 3}) {
    CHECK(outcome(gamut_exchange_model_port(m.get(), which, nullptr, 0, nullptr, 0, nullptr, 0,
                                            nullptr, 0, nullptr, &err), err) == "error");
    CHECK(outcome(gamut_exchange_model_port_sites(m.get(), which, nullptr, 0, nullptr, 0, &err),
                  err) == "error");
  }
  std::vector<int64_t> ids(3, -9);
  CHECK(outcome(gamut_exchange_model_port_sites(m.get(), GAMUT_EXCHANGE_INPUT, ids.data(), 2,
                                                nullptr, 0, &err), err) == "error");
  CHECK(ids == std::vector<int64_t>(3, -9));
  std::vector<double> points(6, -1.0);
  CHECK(outcome(gamut_exchange_model_port_sites(m.get(), GAMUT_EXCHANGE_INPUT, ids.data(), 3,
                                                points.data(), 5, &err), err) == "error");
  CHECK(ids == std::vector<int64_t>(3, -9) && points == std::vector<double>(6, -1.0));
}

void test_model_refusals() {
  const Study layout = build(Spec());
  std::string where;

  // M3: the ports, two node quantities without fixed axes on two distinct
  // fixed supports.
  ModelArgs a;
  a.output = "temp_left";
  CHECK(create_model(layout.get(), a, "same_quantity.nc") == "M3");
  Spec flux;
  flux.with_flux = true;
  a.output = "flux_left";
  CHECK(create_model(build(flux).get(), a, "same_support.nc", &where) == "M3");
  CHECK(where == "operator");
  a = ModelArgs();
  a.output = "nothing";
  CHECK(create_model(layout.get(), a, "missing_port.nc", &where) == "M3");
  CHECK(where == "operator/output");
  Spec scalar;
  scalar.input_support = "";
  CHECK(create_model(build(scalar).get(), ModelArgs(), "scalar_port.nc", &where) == "M3");
  CHECK(where == "operator/input");

  // M4: a port's support with no site; a payload of no bytes.
  Spec empty;
  empty.right = {};
  CHECK(create_model(build(empty).get(), ModelArgs(), "no_sites.nc", &where) == "M4");
  CHECK(where == "operator");
  a = ModelArgs();
  a.payload = {};
  CHECK(create_model(layout.get(), a, "no_payload.nc", &where) == "M4");
  CHECK(where == "operator/payload");

  // M2: the operator's form, 1 to 255 bytes of UTF-8.
  const std::string long_op(256, 'z');
  for (const char* op : {static_cast<const char*>(nullptr), "", long_op.c_str(), "\xff\xfe"}) {
    a = ModelArgs();
    a.op = op;
    CHECK(create_model(layout.get(), a, "bad_operator.nc", &where) == "M2");
    CHECK(where == "operator");
  }

  // X10: the identity.
  a = ModelArgs();
  a.id = nullptr;
  CHECK(create_model(layout.get(), a, "no_id.nc") == "X10");
  a.id = "";
  CHECK(create_model(layout.get(), a, "empty_id.nc") == "X10");
  a = ModelArgs();
  a.revision = 0;
  CHECK(create_model(layout.get(), a, "revision_zero.nc") == "X10");

  // The payload's count is decided before its pointer is read: one byte is
  // behind each pointer here, or none.
  const ModelArgs good;
  const std::string path = file("payload_count.nc");
  const auto with_payload = [&](const uint8_t* bytes, int64_t n) {
    gamut_error err;
    const std::string out =
        outcome(gamut_exchange_create_model(layout.get(), good.input, good.output, good.id,
                                            good.revision, good.op, bytes, n, path.c_str(), &err),
                err);
    CHECK(!exists(path));
    return out;
  };
  const uint8_t one = 0;
  CHECK(with_payload(&one, kTooManyValues) == "X11");
  CHECK(with_payload(nullptr, kTooManyValues) == "X11");
  CHECK(with_payload(&one, -1) == "error");
  CHECK(with_payload(nullptr, -1) == "error");
  CHECK(with_payload(nullptr, 3) == "error");
  CHECK(with_payload(nullptr, 0) == "M4");

  // An existing file is never replaced; NULL is refused.
  const std::string taken = file("taken_model.nc");
  std::ofstream(taken) << "keep";
  gamut_error err;
  CHECK(outcome(gamut_exchange_create_model(layout.get(), good.input, good.output, good.id,
                                            good.revision, good.op, good.payload.data(),
                                            count(good.payload.size()), taken.c_str(), &err),
                err) == "error");
  CHECK(content_of(taken) == "keep");
  CHECK(create_model(nullptr, good, "null_layout.nc") == "error");
}

// The form of a model file. The source holds three payload bytes, as left
// holds three sites, so a payload attached to left keeps every length.
void test_model_file_rules() {
  ModelArgs args;
  args.payload = {255, 0, 10};
  CHECK(create_model(build(Spec()).get(), args, "model_source.nc") == "ok");
  const std::string good = file("model_source.nc");
  std::string where;
  CHECK(opened_model(broken(good, "model_copy.nc", [](hid_t) { return true; })) == "ok");

  // A reader choice depends on root declarations, including the model
  // identity and the distinction between bytes and named operations.
  const auto refused = [](const std::string& path, const std::string& rule) {
    int reader = -1;
    gamut_error err;
    CHECK(gamut_exchange_identify(path.c_str(), &reader, &err) != 0);
    CHECK(reader == 0 && rule == err.rule);
  };
  refused(broken(good, "unnamed", [](hid_t f) { return drop_attr(f, "/", "revision"); }), "M5");
  refused(broken(good, "revision_zero", [](hid_t f) {
    return int_attr(f, "/", "revision", 0);
  }), "X10");
  refused(broken(good, "no_width", [](hid_t f) {
    return H5Ldelete(f, "gamut_payload_bytes", H5P_DEFAULT) >= 0;
  }), "X2");
  refused(broken(good, "unexpected_row", [](hid_t f) { return add_axis(f, "row"); }), "M6");
  refused(broken(good, "both_layouts", [](hid_t f) {
    const hid_t group = H5Gcreate2(f, "gamut_operators", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    return group >= 0 && H5Gclose(group) >= 0;
  }), "M6");

  // Content the format does not interpret: another operator and other
  // bytes read back as stored.
  const std::string other = broken(good, "other_operator.nc", [](hid_t f) {
    return text_attr(f, "gamut_payload", "gamut_operator", "net.example/never-seen#3") &&
           overwrite_payload(f, {7, 0, 254});
  });
  CHECK(opened_model(other) == "ok");
  const Model m = open_model(other);
  if (m != nullptr) {
    CHECK(operator_of(m.get()) == "net.example/never-seen#3");
    CHECK(payload_of(m.get()) == Bytes({7, 0, 254}));
  }

  // M2 and X4: the operator's form.
  CHECK(opened_model(broken(good, "long_operator.nc",
                            [](hid_t f) {
                              return text_attr(f, "gamut_payload", "gamut_operator",
                                               std::string(256, 'z'));
                            }),
                     &where) == "M2");
  CHECK(where == "operator");
  CHECK(opened_model(broken(good, "operator_not_utf8.nc", [](hid_t f) {
          return text_attr(f, "gamut_payload", "gamut_operator", "\xff");
        })) == "X4");

  // X2, X3 and M3: the payload's marks and the ports it names.
  CHECK(opened_model(broken(good, "payload_kind.nc",
                            [](hid_t f) {
                              return text_attr(f, "gamut_payload", "gamut_kind", "table");
                            }),
                     &where) == "X2");
  CHECK(where == "operator/payload");
  CHECK(opened_model(broken(good, "no_operator.nc", [](hid_t f) {
          return drop_attr(f, "gamut_payload", "gamut_operator");
        })) == "X2");
  CHECK(opened_model(broken(good, "port_nowhere.nc",
                            [](hid_t f) {
                              return text_attr(f, "gamut_payload", "gamut_output_support",
                                               "nowhere");
                            }),
                     &where) == "X3");
  CHECK(where == "operator");
  CHECK(opened_model(broken(good, "one_support.nc",
                            [](hid_t f) {
                              return text_attr(f, "gamut_payload", "gamut_output_support",
                                               "left");
                            }),
                     &where) == "M3");
  CHECK(where == "operator");

  // The payload's axis and storage: attached to another scale of the same
  // length (X6); no bytes (M4); more than the draft reads, refused from
  // the dimension before the never-written storage is reached (X11); not
  // uint8 (X4); never written (X5). Rebuilt the same way with three written
  // bytes, it reads.
  CHECK(opened_model(broken(good, "payload_on_left.nc",
                            [](hid_t f) {
                              return reattach(f, "gamut_payload", "gamut_payload_bytes", "left",
                                              0);
                            }),
                     &where) == "X6");
  CHECK(where == "operator/payload");
  CHECK(opened_model(broken(good, "payload_empty.nc",
                            [](hid_t f) { return replace_payload(f, H5T_STD_U8LE, 0, true); }),
                     &where) == "M4");
  CHECK(where == "operator/payload");
  CHECK(opened_model(broken(good, "payload_too_long.nc",
                            [](hid_t f) {
                              return replace_payload(f, H5T_STD_U8LE, kTooManyValues, false);
                            }),
                     &where) == "X11");
  CHECK(where == "operator/payload");
  CHECK(opened_model(broken(good, "payload_float.nc", [](hid_t f) {
          return replace_payload(f, H5T_IEEE_F64LE, 3, true);
        })) == "X4");
  CHECK(opened_model(broken(good, "payload_unwritten.nc", [](hid_t f) {
          return replace_payload(f, H5T_STD_U8LE, 3, false);
        })) == "X5");
  CHECK(opened_model(broken(good, "payload_rewritten.nc", [](hid_t f) {
          return replace_payload(f, H5T_STD_U8LE, 3, true);
        })) == "ok");

  // M1 and X2: what the file holds.
  const std::string unlabeled = broken(
      good, "no_content.nc", [](hid_t f) { return drop_attr(f, "/", "gamut_content"); });
  CHECK(opened_model(unlabeled) == "M1");
  CHECK(opened_study(unlabeled) == "X2");
  CHECK(opened_model(broken(good, "other_content.nc",
                            [](hid_t f) { return text_attr(f, "/", "gamut_content", "study"); })) ==
        "X2");
  const std::string study = written(Spec(), "study_source.nc");
  CHECK(opened_study(broken(study, "study_as_model.nc",
                            [](hid_t f) { return text_attr(f, "/", "gamut_content", "model"); })) ==
        "M1");

  // M5: a model without its identity.
  CHECK(opened_model(broken(good, "anonymous.nc", [](hid_t f) {
          return drop_attr(f, "/", "revision") && drop_attr(f, "/", "file_id");
        })) == "M5");
}

// --- predictions --------------------------------------------------------------

// The query: rows 10, 11, 12 and 2^53 + 1, its flux_right present and
// stale, so a request that read it would show.
void test_prediction() {
  ModelArgs args;
  args.op = "r\xc3\xa9ponse/\xce\xb2-2";
  CHECK(create_model(build(Spec()).get(), args, "eval_model.nc") == "ok");
  const std::string query_path = written(query_spec(), "query.nc");
  const std::vector<int64_t> rows = {12, 10, kBig};

  // The request outlives the model and the query it was prepared from.
  Prepared p;
  {
    const Model m = open_model(file("eval_model.nc"));
    const Study query = open_study(query_path);
    if (m == nullptr || query == nullptr) return;
    p = prepare(m.get(), query.get(), rows);
  }
  CHECK(p.outcome == "ok");
  if (p.request == nullptr) return;

  // The rows in the requested order, their inputs in left's site order.
  const Inputs in = inputs_of(p.request.get());
  CHECK(in.rows == rows);
  CHECK(in.n_inputs == 3 && in.n_outputs == 2);
  CHECK(in.values == temps(rows, {1, 2, 3}));

  // The application's answer, chosen freely.
  Answer a;
  a.rows = rows;
  a.values = {-7.5, 0.0, 1e300, -2.5e-300, 42.25, 6.02e23};
  CHECK(write_answer(p.request.get(), a, "result.nc") == "ok");
  CHECK(inputs_of(p.request.get()).values == in.values);
  const Study result = open_study(file("result.nc"));
  if (result == nullptr) return;

  // A new study: its own identity, the shared marking, the rows in their
  // order, both supports with their units and points, the inputs and the
  // answer as given.
  gamut_error err;
  CHECK(text_of(result.get(), "file_id") == "forecast");
  int has_revision = 0, has_parent = -1;
  int64_t revision = 0, parent = 0;
  CHECK(gamut_exchange_get_revision(result.get(), &has_revision, &revision, &has_parent, &parent,
                                    &err) == 0);
  CHECK(has_revision == 1 && revision == 1 && has_parent == 0);
  CHECK(text_of(result.get(), "marking") == "internal");
  CHECK(text_of(result.get(), "note") == "(absent)");
  CHECK(rows_of(result.get()) == rows);
  const Geometry left = support_of(result.get(), "left");
  CHECK(left.units == "m" && left.sites == std::vector<int64_t>({1, 2, 3}));
  CHECK(left.points == std::vector<double>({0, 0, 1, 0, 0, 1}));
  const Geometry right = support_of(result.get(), "right");
  CHECK(right.units == "mm" && right.sites == std::vector<int64_t>({4, 5}));
  CHECK(right.points == std::vector<double>({5, 0, 6, 0}));
  CHECK(members(result.get(), GAMUT_EXCHANGE_QUANTITIES) == 2);
  CHECK(members(result.get(), GAMUT_EXCHANGE_CORRESPONDENCES) == 0);
  CHECK(members(result.get(), GAMUT_EXCHANGE_AXES) == 0);
  CHECK(units_of(result.get(), "temp_left") == "K");
  CHECK(units_of(result.get(), "flux_right") == "W");
  CHECK(values_of(result.get(), "temp_left") == in.values);
  CHECK(values_of(result.get(), "flux_right") == a.values);

  // The attribution, as declared; a study that is no prediction has none.
  const Attribution at = attribution_of(result.get());
  CHECK(at.present == 1);
  CHECK(at.op == args.op);
  CHECK(at.model_id == "conduction" && at.model_revision == 2);
  CHECK(at.query_id == "observed" && at.query_revision == 4);
  CHECK(at.input == "temp_left" && at.output == "flux_right");
  const Study query = open_study(query_path);
  if (query == nullptr) return;
  int present = -1;
  CHECK(gamut_exchange_get_attribution(query.get(), &present, nullptr, 0, nullptr, 0, nullptr,
                                       nullptr, 0, nullptr, nullptr, 0, nullptr, 0, &err) == 0);
  CHECK(present == 0);

  // The prediction is fixed: no builder changes it, and it is not revised,
  // as a base or as a batch. A copy is the same prediction.
  const double v[3] = {1, 2, 3};
  const int64_t id = 99;
  CHECK(outcome(gamut_exchange_add_quantity(result.get(), "extra", "1", nullptr, v, 3, &err),
                err) == "P7");
  CHECK(outcome(gamut_exchange_set_text(result.get(), "file_id", "other", &err), err) == "P7");
  CHECK(outcome(gamut_exchange_set_text(result.get(), "note", "edited", &err), err) == "P7");
  CHECK(outcome(gamut_exchange_set_notes(result.get(), nullptr, 0, &err), err) == "P7");
  CHECK(outcome(gamut_exchange_set_component(result.get(), "flux_right", "heat", "x", &err),
                err) == "P7");
  CHECK(outcome(gamut_exchange_set_round_bits(result.get(), "flux_right", 1, 10, &err),
                err) == "P7");
  CHECK(outcome(gamut_exchange_set_revision(result.get(), 5, 0, 0, &err), err) == "P7");
  CHECK(outcome(gamut_exchange_set_rows(result.get(), &id, 1, &err), err) == "P7");
  CHECK(outcome(gamut_exchange_add_support(result.get(), "more", "m", &id, 1, v, 2, &err), err) ==
        "P7");
  CHECK(text_of(result.get(), "file_id") == "forecast");
  const std::string revised = file("revised_result.nc");
  CHECK(outcome(gamut_exchange_create_revision(result.get(), query.get(), 2, revised.c_str(),
                                               nullptr, &err), err) == "P7");
  CHECK(outcome(gamut_exchange_create_revision(query.get(), result.get(), 5, revised.c_str(),
                                               nullptr, &err), err) == "P7");
  CHECK(!exists(revised));
  CHECK(gamut_exchange_create(result.get(), file("result_copy.nc").c_str(), &err) == 0);
  const Study copy = open_study(file("result_copy.nc"));
  if (copy != nullptr) CHECK(attribution_of(copy.get()).op == args.op);

  // A query built in memory gives the same request; each request keeps its
  // own order.
  const Model m = open_model(file("eval_model.nc"));
  const Study built = build(query_spec());
  if (m == nullptr) return;
  const Prepared same = prepare(m.get(), built.get(), rows);
  if (same.request != nullptr) CHECK(inputs_of(same.request.get()).values == in.values);
  const Prepared sorted = prepare(m.get(), built.get(), {10, 12, kBig});
  if (sorted.request != nullptr) {
    CHECK(inputs_of(sorted.request.get()).values == temps({10, 12, kBig}, {1, 2, 3}));
  }
  const Prepared single = prepare(m.get(), built.get(), {kBig});
  if (single.request != nullptr) CHECK(inputs_of(single.request.get()).rows.size() == 1);

  // A tampered attribution: partial, or not fitting its study.
  const std::string source = file("result.nc");
  std::string where;
  CHECK(opened_study(broken(source, "partial_attribution.nc",
                            [](hid_t f) { return drop_attr(f, "/", "gamut_query_id"); }),
                     &where) == "X2");
  CHECK(where == "attribution");
  CHECK(opened_study(broken(source, "input_is_output.nc", [](hid_t f) {
          return text_attr(f, "/", "gamut_input", "flux_right");
        })) == "P7");
  CHECK(opened_study(broken(source, "prediction_keyed_note.nc", [](hid_t f) {
          return text_attr(f, "/", "gamut_note_extra", "data");
        })) == "P7");
  CHECK(opened_study(broken(source, "prediction_note.nc", [](hid_t f) {
          return text_attr(f, "/", "note", "extra");
        })) == "P7");

  // Ordinary studies may have empty dimensions. A prediction must have
  // requested rows and both of the model's nonempty supports.
  for (const std::string part : {"none", "rows", "left", "right"}) {
    Spec spec;
    if (part == "rows") spec.rows.clear();
    if (part == "left") spec.left.clear();
    if (part == "right") spec.right.clear();
    const auto ordinary = written(spec, "empty_" + part + ".nc");
    CHECK(opened_study(ordinary) == "ok");
    const auto attributed = broken(ordinary, "attributed_" + part + ".nc", [](hid_t f) {
      return text_attr(f, "/", "gamut_operator", "lab.table") &&
             text_attr(f, "/", "gamut_model_id", "model") &&
             int_attr(f, "/", "gamut_model_revision", 1) &&
             text_attr(f, "/", "gamut_query_id", "query") &&
             int_attr(f, "/", "gamut_query_revision", 1) &&
             text_attr(f, "/", "gamut_input", "temp_left") &&
             text_attr(f, "/", "gamut_output", "flux_right");
    });
    CHECK(opened_study(attributed) == (part == "none" ? "ok" : "P7"));
  }
  CHECK(opened_study(broken(source, "own_model.nc", [](hid_t f) {
          return text_attr(f, "/", "gamut_model_id", "forecast");
        })) == "P5");
}

// What the application reads from a request: nothing is written unless
// every requested output fits.
void test_request_outputs() {
  CHECK(create_model(build(Spec()).get(), ModelArgs(), "outputs_model.nc") == "ok");
  const Model m = open_model(file("outputs_model.nc"));
  const Study query = build(query_spec());
  if (m == nullptr) return;
  const Prepared p = prepare(m.get(), query.get(), {12, 11, 10});
  if (p.request == nullptr) return;
  gamut_error err;

  int64_t n_rows = -5, n_inputs = -5, n_outputs = -5;
  CHECK(gamut_exchange_prediction_input(p.request.get(), nullptr, 0, nullptr, 0, &n_rows,
                                        &n_inputs, &n_outputs, &err) == 0);
  CHECK(n_rows == 3 && n_inputs == 3 && n_outputs == 2);

  const std::vector<int64_t> no_ids(4, -9);
  const std::vector<double> no_values(10, -9.0);
  std::vector<int64_t> ids = no_ids;
  std::vector<double> x = no_values;
  const auto refused = [&](int64_t row_capacity, int64_t input_capacity) {
    n_rows = n_inputs = n_outputs = -5;
    const std::string out = outcome(
        gamut_exchange_prediction_input(p.request.get(), ids.data(), row_capacity, x.data(),
                                        input_capacity, &n_rows, &n_inputs, &n_outputs, &err),
        err);
    CHECK(ids == no_ids && x == no_values);
    CHECK(n_rows == -5 && n_inputs == -5 && n_outputs == -5);
    return out;
  };
  CHECK(refused(2, 9) == "error");    // the rows do not fit
  CHECK(refused(3, 8) == "error");    // the rows fit, the inputs do not
  CHECK(refused(-1, 9) == "error");
  CHECK(refused(3, -1) == "error");

  // Room to spare: the request, and the rest as it was.
  CHECK(gamut_exchange_prediction_input(p.request.get(), ids.data(), 4, x.data(), 10, nullptr,
                                        nullptr, nullptr, &err) == 0);
  CHECK(ids == std::vector<int64_t>({12, 11, 10, -9}));
  CHECK(std::vector<double>(x.begin(), x.begin() + 9) == temps({12, 11, 10}, {1, 2, 3}));
  CHECK(x[9] == -9.0);
  CHECK(outcome(gamut_exchange_prediction_input(nullptr, nullptr, 0, nullptr, 0, &n_rows, nullptr,
                                                nullptr, &err), err) == "error");
}

// An answer is checked whole before anything is published; a refused one
// leaves nothing at the path, and the unchanged request takes a corrected
// one at the same path.
void test_answer_refusals() {
  CHECK(create_model(build(Spec()).get(), ModelArgs(), "answer_model.nc") == "ok");
  const Model m = open_model(file("answer_model.nc"));
  const Study query = build(query_spec());
  if (m == nullptr) return;
  const Prepared prepared = prepare(m.get(), query.get(), {11, 10});
  const gamut_exchange_prediction* p = prepared.request.get();
  if (p == nullptr) return;
  const Inputs before = inputs_of(p);
  const std::string target = file("answer.nc");

  Answer good;
  good.rows = {11, 10};
  good.values = {1.5, -2, 3e-5, 4e5};
  std::string where;
  const auto refused = [&](const Answer& a) { return write_answer(p, a, "answer.nc", &where); };

  // P9: the output by name, on its support.
  Answer a = good;
  for (const char* output : {"flux_left", "temp_left", "", static_cast<const char*>(nullptr)}) {
    a.output = output;
    CHECK(refused(a) == "P9");
    CHECK(where == "quantity/flux_right");
  }
  a = good;
  a.support = "left";
  CHECK(refused(a) == "P9");
  CHECK(where == "support/right");

  // P9: the request's rows in its order, none more, none fewer.
  for (const std::vector<int64_t>& rows : std::vector<std::vector<int64_t>>{
           {10, 11}, {11}, {11, 10, 12}, {11, 99}, {11, -10}, {}}) {
    a = good;
    a.rows = rows;
    CHECK(refused(a) == "P9");
    CHECK(where == "row");
  }

  // P9: the output support's sites in its order; never the input's.
  for (const std::vector<int64_t>& sites : std::vector<std::vector<int64_t>>{
           {5, 4}, {4}, {4, 5, 6}, {4, 1}, {1, 2}, {}}) {
    a = good;
    a.sites = sites;
    CHECK(refused(a) == "P9");
    CHECK(where == "support/right");
  }

  // P9: rows x sites values; P6: each finite and not the fill value.
  for (const std::vector<double>& values :
       std::vector<std::vector<double>>{{1.5, -2, 3e-5}, {1.5, -2, 3e-5, 4e5, 0}, {}}) {
    a = good;
    a.values = values;
    CHECK(refused(a) == "P9");
    CHECK(where == "quantity/flux_right");
  }
  for (const double bad : {kNaN, kInf, -kInf, kFill}) {
    a = good;
    a.values[2] = bad;
    CHECK(refused(a) == "P6");
    CHECK(where == "quantity/flux_right");
  }

  // Counts are decided before any array is read: one element, or none, is
  // behind each pointer here.
  const auto direct = [&](const gamut_exchange_prediction* request, const int64_t* rows,
                          int64_t n_rows, const int64_t* sites, int64_t n_sites,
                          const double* values, int64_t n_values) {
    gamut_error err;
    const std::string out =
        outcome(gamut_exchange_write_prediction(request, "flux_right", "right", rows, n_rows,
                                                sites, n_sites, values, n_values, target.c_str(),
                                                &err),
                err);
    CHECK(!exists(target));
    return out;
  };
  const int64_t* rows = good.rows.data();
  const int64_t* sites = good.sites.data();
  const double* values = good.values.data();
  CHECK(direct(p, rows, -1, sites, 2, values, 4) == "error");
  CHECK(direct(p, rows, 2, sites, -1, values, 4) == "error");
  CHECK(direct(p, rows, 2, sites, 2, values, -1) == "error");
  CHECK(direct(p, rows, kTooManyRows, sites, 2, values, 4) == "X11");
  CHECK(direct(p, rows, 2, sites, kTooManyRows, values, 4) == "X11");
  CHECK(direct(p, rows, 2, sites, 2, nullptr, kTooManyValues) == "X11");
  // A size mismatch is knowable before reading even the first ID.
  CHECK(direct(p, nullptr, 3, sites, 2, values, 4) == "P9");
  CHECK(direct(p, rows, 2, nullptr, 3, values, 4) == "P9");
  CHECK(direct(p, nullptr, 2, sites, 2, values, 4) == "error");
  CHECK(direct(p, rows, 2, nullptr, 2, values, 4) == "error");
  CHECK(direct(p, rows, 2, sites, 2, nullptr, 3) == "P9");
  CHECK(direct(p, rows, 2, sites, 2, nullptr, 4) == "error");
  CHECK(direct(nullptr, rows, 2, sites, 2, values, 4) == "error");
  {
    gamut_error err;
    for (const char* path : {"", static_cast<const char*>(nullptr)}) {
      CHECK(outcome(gamut_exchange_write_prediction(p, "flux_right", "right", rows, 2, sites, 2,
                                                    values, 4, path, &err), err) == "error");
    }
  }

  // The request is as it was; the corrected answer is written at the path.
  const Inputs after = inputs_of(p);
  CHECK(after.rows == before.rows && after.values == before.values);
  CHECK(write_answer(p, good, "answer.nc") == "ok");
  const Study result = open_study(target);
  if (result != nullptr) CHECK(values_of(result.get(), "flux_right") == good.values);

  // A path is never replaced; another path takes the same answer again.
  Answer changed = good;
  changed.values[0] = 99;
  CHECK(write_answer(p, changed, "answer.nc") == "error");
  const Study kept = open_study(target);
  if (kept != nullptr) CHECK(values_of(kept.get(), "flux_right") == good.values);
  CHECK(write_answer(p, good, "answer_again.nc") == "ok");
  const std::string taken = file("taken_answer.nc");
  std::ofstream(taken) << "keep";
  CHECK(write_answer(p, good, "taken_answer.nc") == "error");
  CHECK(content_of(taken) == "keep");
}

// Ports of the same shape, three sites each: the inputs come from the
// input quantity in the request's order, the answer is the caller's as
// given, and neither is taken for the other or for the query's stale output.
void test_same_shaped_ports() {
  Spec square = Spec();
  square.right = {4, 5, 6};
  ModelArgs args;
  args.op = "kriging?variant=7";
  CHECK(create_model(build(square).get(), args, "square_model.nc") == "ok");
  const Model m = open_model(file("square_model.nc"));
  Spec q = query_spec();
  q.right = {4, 5, 6};
  const Study query = build(q);
  if (m == nullptr) return;

  const Prepared first = prepare(m.get(), query.get(), {11, 10});
  const Prepared second = prepare(m.get(), query.get(), {10, 11});
  if (first.request == nullptr || second.request == nullptr) return;
  const Inputs in = inputs_of(first.request.get());
  CHECK(in.n_inputs == 3 && in.n_outputs == 3);
  CHECK(in.values == temps({11, 10}, {1, 2, 3}));
  CHECK(inputs_of(second.request.get()).values == temps({10, 11}, {1, 2, 3}));
  CHECK(in.values != inputs_of(second.request.get()).values);

  // The input port named as the output, with its sites: refused.
  Answer a;
  a.rows = {11, 10};
  a.sites = {1, 2, 3};
  a.values = {3, 2, 1, -1, -2, -3};
  a.output = "temp_left";
  a.support = "left";
  CHECK(write_answer(first.request.get(), a, "square_swapped.nc") == "P9");
  a.output = "flux_right";
  a.support = "right";
  CHECK(write_answer(first.request.get(), a, "square_input_sites.nc") == "P9");
  a.sites = {4, 5, 6};
  CHECK(write_answer(first.request.get(), a, "square_result.nc") == "ok");
  const Study result = open_study(file("square_result.nc"));
  if (result == nullptr) return;
  CHECK(rows_of(result.get()) == std::vector<int64_t>({11, 10}));
  CHECK(values_of(result.get(), "temp_left") == in.values);
  CHECK(values_of(result.get(), "flux_right") == a.values);
  CHECK(attribution_of(result.get()).op == args.op);
}

void test_request_refusals() {
  const Study layout = build(Spec());
  CHECK(create_model(layout.get(), ModelArgs(), "refusal_model.nc") == "ok");
  const Model m = open_model(file("refusal_model.nc"));
  const Study query = build(query_spec());
  if (m == nullptr) return;
  std::string where;
  const auto with = [&](const Spec& spec, std::string* at = nullptr) {
    const Prepared p = prepare(m.get(), build(spec).get(), {10, 11});
    if (at != nullptr) *at = p.where;
    return p.outcome;
  };

  // P3: the rows asked for, each a row of the query, once.
  Prepared p = prepare(m.get(), query.get(), {10, 99});
  CHECK(p.outcome == "P3" && p.where == "row");
  CHECK(prepare(m.get(), query.get(), {10, 12, 10}).outcome == "P3");
  CHECK(prepare(m.get(), query.get(), {}).outcome == "P3");
  CHECK(prepare(m.get(), query.get(), {-1}).outcome == "P3");

  // P2: the input support by name, units, site IDs in order and points; the
  // input quantity by name, association, support and units.
  Spec s = query_spec();
  s.input_units = "W";
  CHECK(with(s, &where) == "P2");
  CHECK(where == "quantity/temp_left");
  s = query_spec();
  s.left_units = "mm";
  CHECK(with(s, &where) == "P2");
  CHECK(where == "support/left");
  s = query_spec();
  s.left = {1, 2, 7};
  CHECK(with(s, &where) == "P2");
  CHECK(where == "support/left");
  s.left = {3, 1, 2};
  CHECK(with(s, &where) == "P2");
  CHECK(where == "support/left");
  s = query_spec();
  s.moved = true;
  CHECK(with(s) == "P2");
  s = query_spec();
  s.with_input = false;
  CHECK(with(s, &where) == "P2");
  CHECK(where == "quantity/temp_left");
  s = query_spec();
  s.input_support = "";
  CHECK(with(s) == "P2");
  // On right, a support of three sites too: not the input's.
  s.input_support = "right";
  s.right = {4, 5, 6};
  CHECK(with(s, &where) == "P2");
  CHECK(where == "quantity/temp_left");
  s = query_spec();
  s.with_left = false;
  s.with_input = false;
  CHECK(with(s, &where) == "P2");
  CHECK(where == "support/left");

  // P8: every input of the requested rows present; others may miss values.
  s = query_spec();
  s.missing_row = 11;
  CHECK(with(s, &where) == "P8");
  CHECK(where == "quantity/temp_left");
  const Prepared present = prepare(m.get(), build(s).get(), {12, 10});
  CHECK(present.outcome == "ok");
  if (present.request != nullptr) {
    CHECK(inputs_of(present.request.get()).values == temps({12, 10}, {1, 2, 3}));
  }

  // P1: the query is identified; P4: the markings agree.
  s = query_spec();
  s.file_id = nullptr;
  s.revision = 0;
  CHECK(with(s, &where) == "P1");
  s = query_spec();
  s.revision = 0;
  CHECK(with(s) == "P1");
  s = query_spec();
  s.marking = "restricted";
  CHECK(with(s, &where) == "P4");
  CHECK(where == "marking");
  s.marking = nullptr;
  CHECK(with(s) == "P4");
  Spec bare;
  bare.marking = nullptr;
  CHECK(create_model(build(bare).get(), ModelArgs(), "unmarked_model.nc") == "ok");
  const Model u = open_model(file("unmarked_model.nc"));
  if (u != nullptr) {
    CHECK(prepare(u.get(), build(s).get(), {10}).outcome == "ok");
    CHECK(prepare(u.get(), query.get(), {10}).outcome == "P4");
  }

  // P5 and X10: a new, valid identity for the result.
  p = prepare(m.get(), query.get(), {10}, "observed");
  CHECK(p.outcome == "P5" && p.where == "file_id");
  CHECK(prepare(m.get(), query.get(), {10}, "conduction", 3).outcome == "P5");
  CHECK(prepare(m.get(), query.get(), {10}, "").outcome == "X10");
  CHECK(prepare(m.get(), query.get(), {10}, nullptr).outcome == "X10");
  CHECK(prepare(m.get(), query.get(), {10}, "forecast", 0).outcome == "X10");

  // The row count is decided before the array is read; NULL is refused.
  gamut_error err;
  const int64_t row = 10;
  gamut_exchange_prediction* out = nullptr;
  CHECK(outcome(gamut_exchange_prepare_prediction(m.get(), query.get(), &row, kTooManyRows,
                                                  "forecast", 1, &out, &err), err) == "X11");
  CHECK(out == nullptr);
  CHECK(outcome(gamut_exchange_prepare_prediction(m.get(), query.get(), &row, -1, "forecast", 1,
                                                  &out, &err), err) == "error");
  CHECK(outcome(gamut_exchange_prepare_prediction(m.get(), query.get(), nullptr, 1, "forecast", 1,
                                                  &out, &err), err) == "error");
  CHECK(outcome(gamut_exchange_prepare_prediction(m.get(), query.get(), &row, 1, "forecast", 1,
                                                  nullptr, &err), err) == "error");
  CHECK(out == nullptr);
  CHECK(prepare(nullptr, query.get(), {10}).outcome == "error");
  CHECK(prepare(m.get(), nullptr, {10}).outcome == "error");
}

// A file_id and revision name one artifact, so the model and the query of a
// prediction are two pairs (P1). The same declared file_id at another
// revision is another artifact.
void test_distinct_sources() {
  ModelArgs args;
  args.id = "example";
  args.revision = 5;
  CHECK(create_model(build(Spec()).get(), args, "example_model.nc") == "ok");
  const Model m = open_model(file("example_model.nc"));
  if (m == nullptr) return;

  // Control: the model's file_id at revision 6.
  Spec s = query_spec();
  s.file_id = "example";
  s.revision = 6;
  const Prepared p = prepare(m.get(), build(s).get(), {10, 11});
  if (p.request == nullptr) return;
  Answer a;
  a.rows = {10, 11};
  a.values = {1, 2, 3, 4};
  CHECK(write_answer(p.request.get(), a, "other_revision.nc") == "ok");
  const Study result = open_study(file("other_revision.nc"));
  if (result != nullptr) {
    const Attribution at = attribution_of(result.get());
    CHECK(at.present == 1);
    CHECK(at.model_id == "example" && at.model_revision == 5);
    CHECK(at.query_id == "example" && at.query_revision == 6);
  }

  // The model's own pair: refused when the request is prepared.
  s.revision = 5;
  const Prepared same = prepare(m.get(), build(s).get(), {10, 11});
  CHECK(same.outcome == "P1" && same.where == "file_id");

  // A received prediction whose attribution names that pair is refused.
  const std::string source = file("other_revision.nc");
  std::string where;
  CHECK(opened_study(broken(source, "same_pair_attribution.nc",
                            [](hid_t f) { return int_attr(f, "/", "gamut_query_revision", 5); }),
                     &where) == "P1");
  CHECK(where == "attribution");
  CHECK(opened_study(broken(source, "renamed_query.nc", [](hid_t f) {
          return text_attr(f, "/", "gamut_query_id", "observed") &&
                 int_attr(f, "/", "gamut_query_revision", 5);
        })) == "ok");
}

// A port has one value per row and site: a port with a fixed axis is
// refused even when the axis has one position, in the layout and in the
// query. Axes and quantities on them elsewhere change nothing, and a
// prediction holds no axis.
void test_fixed_axes() {
  std::string where;
  Spec on_axis;
  on_axis.input_on_axis = true;
  CHECK(create_model(build(on_axis).get(), ModelArgs(), "input_on_axis.nc", &where) == "M3");
  CHECK(where == "operator/input");
  Spec with_axes;
  with_axes.with_axes = true;
  const Study layout = build(with_axes);
  ModelArgs vector_output;
  vector_output.output = "flux_vector";
  CHECK(create_model(layout.get(), vector_output, "output_on_axis.nc", &where) == "M3");
  CHECK(where == "operator/output");
  CHECK(create_model(layout.get(), ModelArgs(), "beside_axes.nc") == "ok");
  const Model m = open_model(file("beside_axes.nc"));
  if (m == nullptr) return;

  Spec q = query_spec();
  q.input_on_axis = true;
  const Prepared refused = prepare(m.get(), build(q).get(), {10, 11});
  CHECK(refused.outcome == "P2" && refused.where == "quantity/temp_left");
  q = query_spec();
  q.with_axes = true;
  const Prepared p = prepare(m.get(), build(q).get(), {10, 11});
  if (p.request == nullptr) return;
  Answer a;
  a.rows = {10, 11};
  a.values = {0.5, -0.5, 8, 9};
  CHECK(write_answer(p.request.get(), a, "query_with_axes.nc") == "ok");
  const Study result = open_study(file("query_with_axes.nc"));
  if (result == nullptr) return;
  CHECK(members(result.get(), GAMUT_EXCHANGE_AXES) == 0);
  CHECK(values_of(result.get(), "flux_right") == a.values);

  // The prediction stays closed: no builder adds an axis, and a file given
  // one no longer fits its attribution.
  gamut_error err;
  const double coordinate = 1;
  const char* label = "x";
  CHECK(outcome(gamut_exchange_add_coordinate_axis(result.get(), "extra", "1", &coordinate, 1,
                                                   &err), err) == "P7");
  CHECK(outcome(gamut_exchange_add_label_axis(result.get(), "extra", &label, 1, &err), err) ==
        "P7");
  CHECK(opened_study(broken(file("query_with_axes.nc"), "prediction_with_axis.nc",
                            [](hid_t f) { return add_axis(f, "extra"); }),
                     &where) == "P7");
  CHECK(where == "attribution");
}

// No refusal or success left a staged copy behind.
void test_nothing_staged() {
  for (const auto& entry : std::filesystem::directory_iterator(g_dir->path())) {
    const std::string name = entry.path().filename().string();
    CHECK(name.find(".staging-") == std::string::npos);
  }
}

}  // namespace

int main() {
  const gamut_test::ScratchDir dir("exchange_model_files");
  g_dir = &dir;
  test_public_notes();
  test_model_roundtrip();
  test_port_dimensions();
  test_model_outputs();
  test_model_refusals();
  test_model_file_rules();
  test_prediction();
  test_request_outputs();
  test_answer_refusals();
  test_same_shaped_ports();
  test_request_refusals();
  test_distinct_sources();
  test_fixed_axes();
  test_nothing_staged();
  std::printf("exchange_model_tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
