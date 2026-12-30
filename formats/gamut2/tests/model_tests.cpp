// Model contracts and predictions of gamut/2 through the C interface
// (formats/gamut2/SPEC.md sections 7.4 and 8), for one operation
// taking a field on one fixed support and giving a field on another. A
// contract is written from a layout study of no rows and read back exactly,
// whatever its type names; the library checks its form, never its meaning.
// A prediction is a request the library checks, the application's answers,
// and a study the library checks and writes; the answers here are chosen by
// the test and computed from nothing. The rules are decided in the core
// (contract_tests, request_tests); here they are reached through C, where
// each refusal carries its rule and leaves nothing at the path. Files are
// broken with plain HDF5 calls, as exchange_tests does.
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
#include "one_operation.hpp"
#include "scratch_dir.hpp"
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
using gamut_test::Contract;
using gamut_test::Request;
using Bytes = std::vector<uint8_t>;
using Answers = std::vector<gamut_exchange_answer>;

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
// One more than gamut/2 takes: of values, and of rows or sites.
const int64_t kTooManyValues = (int64_t(1) << 28) + 1;
const int64_t kTooManyRows = (int64_t(1) << 24) + 1;

// The type the contracts here declare, which nothing recognizes.
const char kType[] = "org.example/response-table";

// Every byte value once, 255 and then NUL in the middle.
Bytes every_byte() {
  Bytes b;
  for (int k = 0; k < 256; ++k) b.push_back(static_cast<uint8_t>((k + 128) & 0xff));
  return b;
}

// --- studies ------------------------------------------------------------------
// The input temp_left (K) on left, three sites in m; the result flux_right
// (W) on right, two sites in mm by default. A layout holds no rows and no
// identity. A query holds rows, and a stale flux_right of -1 everywhere,
// which no request reads.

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
  const char* file_id = nullptr;        // a layout has no identity
  int64_t revision = 0;                 // 0: none
  const char* marking = "internal";
  std::vector<int64_t> rows;            // a layout has none
  std::vector<int64_t> left = {1, 2, 3};
  std::vector<int64_t> right = {4, 5};
  const char* input_units = "K";
  const char* input_support = "left";
  bool input_on_axis = false;           // temp_left with a fixed axis of one label
  bool with_axes = false;               // an axis, and quantities on it, beside the fields
};

Spec query_spec() {
  Spec s;
  s.file_id = "observed";
  s.revision = 4;
  s.rows = {10, 11, 12, kBig};
  return s;
}

void add_support(gamut_exchange* s, const char* name, const char* units,
                 const std::vector<int64_t>& sites, const Table& table) {
  std::vector<double> points;
  for (const int64_t id : sites) {
    const auto at = table.find(id);
    const std::pair<double, double> p =
        at == table.end() ? std::make_pair(100 + as_double(id), 0.0) : at->second;
    points.push_back(p.first);
    points.push_back(p.second);
  }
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

Study fresh() {
  gamut_error err;
  gamut_exchange* raw = nullptr;
  CHECK(gamut_exchange_new(&raw, &err) == 0);
  return Study(raw, gamut_exchange_release);
}

Study build(const Spec& spec) {
  gamut_error err;
  Study s = fresh();
  if (spec.file_id) CHECK(gamut_exchange_set_text(s.get(), "file_id", spec.file_id, &err) == 0);
  if (spec.revision) CHECK(gamut_exchange_set_revision(s.get(), spec.revision, 0, 0, &err) == 0);
  if (spec.marking) CHECK(gamut_exchange_set_text(s.get(), "marking", spec.marking, &err) == 0);
  CHECK(gamut_exchange_set_rows(s.get(), spec.rows.data(), count(spec.rows.size()), &err) == 0);
  add_support(s.get(), "left", "m", spec.left, kLeft);
  add_support(s.get(), "right", "mm", spec.right, kRight);
  const std::string on = spec.input_support;
  const std::vector<double> v = temps(spec.rows, on == "left" ? spec.left : spec.right);
  if (spec.input_on_axis) {
    // The same values, each now at the one position of an axis.
    const char* label = "x";
    const char* axis = "component";
    CHECK(gamut_exchange_add_label_axis(s.get(), axis, &label, 1, &err) == 0);
    CHECK(gamut_exchange_add_quantity_on_axes(s.get(), "temp_left", spec.input_units,
                                              spec.input_support, &axis, 1, v.data(),
                                              count(v.size()), &err) == 0);
  } else {
    add_quantity(s.get(), "temp_left", spec.input_units, spec.input_support, v);
  }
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
  const int status = gamut_exchange_open(path.c_str(), &s, &err) != 0
                         ? 1 : gamut_exchange_validate(s, &err);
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

int64_t index_of(const gamut_exchange* s, int what, const char* name) {
  gamut_error err;
  int64_t index = -1;
  CHECK(gamut_exchange_find(s, what, name, &index, &err) == 0);
  return index;
}

struct Geometry {
  std::string units;
  std::vector<int64_t> sites;
  std::vector<double> points;
};

// A support of two coordinates per site.
Geometry support_of(const gamut_exchange* s, const char* name) {
  gamut_error err;
  const int64_t index = index_of(s, GAMUT_EXCHANGE_SUPPORTS, name);
  int64_t n = 0;
  char units[GAMUT_EXCHANGE_NAME_SIZE] = "";
  CHECK(gamut_exchange_support(s, index, nullptr, 0, units, sizeof units, &n, &err) == 0);
  Geometry g{units, std::vector<int64_t>(size_of(n)), std::vector<double>(2 * size_of(n))};
  CHECK(gamut_exchange_support_sites(s, index, g.sites.data(), n, g.points.data(), 2 * n,
                                     &err) == 0);
  return g;
}

std::vector<double> values_of(const gamut_exchange* s, const char* name) {
  gamut_error err;
  const int64_t index = index_of(s, GAMUT_EXCHANGE_QUANTITIES, name);
  int64_t n = 0;
  CHECK(gamut_exchange_quantity_info(s, index, nullptr, 0, nullptr, 0, nullptr, 0, nullptr, &n,
                                     &err) == 0);
  std::vector<double> v(size_of(n));
  CHECK(gamut_exchange_quantity_values(s, index, v.data(), n, &err) == 0);
  return v;
}

std::string units_of(const gamut_exchange* s, const char* name) {
  gamut_error err;
  char units[GAMUT_EXCHANGE_NAME_SIZE] = "";
  CHECK(gamut_exchange_quantity_info(s, index_of(s, GAMUT_EXCHANGE_QUANTITIES, name), nullptr, 0,
                                     units, sizeof units, nullptr, 0, nullptr, nullptr,
                                     &err) == 0);
  return units;
}

int64_t members(const gamut_exchange* s, int what) {
  gamut_error err;
  int64_t n = -1;
  CHECK(gamut_exchange_count(s, what, &n, &err) == 0);
  return n;
}

int64_t notes_of(const gamut_exchange* s) {
  gamut_error err;
  int64_t n = -1;
  CHECK(gamut_exchange_note_count(s, &n, &err) == 0);
  return n;
}

std::string text_of(const gamut_exchange* s, const char* key) {
  gamut_error err;
  std::vector<char> text(GAMUT_EXCHANGE_TEXT_SIZE);
  int present = 0;
  CHECK(gamut_exchange_get_text(s, key, text.data(), text.size(), nullptr, &present, &err) == 0);
  return present ? std::string(text.data()) : std::string("(absent)");
}

// --- contracts ------------------------------------------------------------------

// The contract of conduct, taking temp_left and giving flux_right.
struct ContractArgs {
  const char* id = "conduction";
  int64_t revision = 2;
  gamut_test::OneOperation op{"conduct", kType, {"temp_left"}, {"flux_right"}, nullptr};
};

// What creating a contract over `layout` at the new file `name` gives; a
// refusal leaves nothing at the path, a success reports nothing left over.
std::string create(const gamut_exchange* layout, const ContractArgs& a, const std::string& name,
                   std::string* where = nullptr) {
  const std::string path = file(name);
  gamut_error err;
  const int status = gamut_test::create_contract(layout, a.id, a.revision, a.op, path, &err);
  if (status == 0) {
    CHECK(err.message[0] == '\0');
  } else {
    CHECK(!exists(path));
  }
  if (where != nullptr) *where = err.path;
  return outcome(status, err);
}

Contract open_contract(const std::string& path) {
  gamut_error err;
  int reader = 0;
  CHECK(gamut_exchange_identify(path.c_str(), &reader, &err) == 0);
  CHECK(reader == GAMUT_EXCHANGE_CONTRACT);
  Contract c = gamut_test::open_contract(path, &err);
  CHECK(c != nullptr);
  return c;
}

std::string opened_contract(const std::string& path, std::string* where = nullptr) {
  gamut_error err;
  gamut_exchange_contract* c = nullptr;
  const int status = gamut_exchange_open_contract(path.c_str(), &c, &err);
  CHECK((status == 0) == (c != nullptr));
  gamut_exchange_contract_release(c);
  if (where != nullptr) *where = err.path;
  return outcome(status, err);
}

// The view of a contract of one operation, or NULL.
const gamut_exchange_contract_spec* view_of(const gamut_exchange_contract* c) {
  gamut_error err;
  const gamut_exchange_contract_spec* v = nullptr;
  CHECK(gamut_exchange_contract_view(c, &v, &err) == 0 && v != nullptr && v->n_operations == 1);
  return v != nullptr && v->n_operations == 1 ? v : nullptr;
}

// --- predictions ----------------------------------------------------------------

struct Prepared {
  std::string outcome;
  std::string where;
  Request request{nullptr, gamut_exchange_request_release};
};

// The request to apply `c` to `rows` of `query`, or its refusal, after
// which the request pointer is NULL.
Prepared prepare(const gamut_exchange_contract* c, const gamut_exchange* query,
                 const std::vector<int64_t>& rows, const char* id = "forecast",
                 int64_t revision = 1) {
  gamut_error err;
  int placeholder = 0;
  auto* const untouched = reinterpret_cast<gamut_exchange_request*>(&placeholder);
  auto* raw = untouched;
  const int status = gamut_exchange_prepare_request(c, query, rows.data(), count(rows.size()), id,
                                                    revision, &raw, &err);
  Prepared p;
  p.outcome = outcome(status, err);
  p.where = err.path;
  if (status == 0) {
    CHECK(raw != nullptr && raw != untouched);
    if (raw != untouched) p.request.reset(raw);
  } else {
    CHECK(raw == nullptr);
  }
  return p;
}

// A failed positive case must count as a failure before its caller skips
// the checks that require a live request.
Prepared checked_request(const gamut_exchange_contract* c, const gamut_exchange* query,
                         const std::vector<int64_t>& rows) {
  Prepared p = prepare(c, query, rows);
  CHECK(p.outcome == "ok" && p.request != nullptr);
  return p;
}

const gamut_exchange_request_info* info_of(const gamut_exchange_request* r) {
  gamut_error err;
  const gamut_exchange_request_info* info = nullptr;
  CHECK(gamut_exchange_request_view(r, &info, &err) == 0 && info != nullptr);
  return info;
}

// What the application reads of a request: its rows, and temp_left for
// them in left's site order.
struct Inputs {
  std::vector<int64_t> rows;
  std::vector<double> values;
};

Inputs inputs_of(const gamut_exchange_request* r) {
  Inputs in;
  const gamut_exchange_request_info* info = info_of(r);
  if (info == nullptr) return in;
  in.rows.assign(info->rows, info->rows + info->n_rows);
  in.values = values_of(info->inputs, "temp_left");
  return in;
}

// The request's description of each result, flux_right answered with
// `values`.
Answers flux(const gamut_exchange_request* r, const std::vector<double>& values) {
  return gamut_test::answers(r, {{"flux_right", values.data()}});
}

// What publishing `answers` for `rows` at `name` gives; a refusal leaves no
// new file there, a success reports nothing left over.
std::string publish(const gamut_exchange_request* r, const std::vector<int64_t>& rows,
                    const Answers& answers, const std::string& name,
                    std::string* where = nullptr) {
  const std::string path = file(name);
  const bool existed = exists(path);
  gamut_error err;
  const int status = gamut_exchange_publish_prediction(r, rows.data(), count(rows.size()),
                                                       answers.data(), count(answers.size()),
                                                       path.c_str(), &err);
  if (status == 0) {
    CHECK(err.message[0] == '\0');
  } else if (!existed) {
    CHECK(!exists(path));
  }
  if (where != nullptr) *where = err.path;
  return outcome(status, err);
}

// The attribution of a prediction, NULL for another study.
const gamut_exchange_attribution* attribution_of(const gamut_exchange* s) {
  gamut_error err;
  const gamut_exchange_attribution* a = nullptr;
  CHECK(gamut_exchange_attribution_view(s, &a, &err) == 0);
  return a;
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

bool make_group(hid_t f, const char* name) {
  const hid_t g = H5Gcreate2(f, name, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
  return g >= 0 && H5Gclose(g) >= 0;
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

// The operation group of a contract made from ContractArgs().
const char kOperation[] = "gamut_operators/conduct";

// The attribution of a prediction by conduct from the sources "model" and
// "query", added to a study file.
bool attribute(hid_t f) {
  return text_attr(f, "/", "gamut_model_id", "model") &&
         int_attr(f, "/", "gamut_model_revision", 1) &&
         text_attr(f, "/", "gamut_query_id", "query") &&
         int_attr(f, "/", "gamut_query_revision", 1) && make_group(f, "gamut_operators") &&
         make_group(f, kOperation) && text_attr(f, kOperation, "type", kType) &&
         text_attr(f, kOperation, "inputs", "temp_left") &&
         text_attr(f, kOperation, "results", "flux_right") &&
         text_attr(f, kOperation, "outputs", "flux_right");
}

// --- contracts ------------------------------------------------------------------

// Public notes are set on the layout, all or none, and belong to the
// contract beside its marking. A request carries none of them.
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
  // More than any version takes, so the count is refused before a note is read.
  CHECK(gamut_exchange_set_notes(layout.get(), &label, 65535 - 64 + 1, &err) != 0);
  CHECK(notes_of(layout.get()) == 1);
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

  // The contract's notes: a key named marking is a note, never the marking.
  CHECK(create(layout.get(), ContractArgs(), "annotated.nc") == "ok");
  const Contract annotated = open_contract(file("annotated.nc"));
  const gamut_exchange_contract_spec* v = annotated ? view_of(annotated.get()) : nullptr;
  if (v == nullptr) return;
  CHECK(notes_of(v->layout) == 1);
  CHECK(gamut_exchange_note_at(v->layout, 0, key, sizeof key, &kind, text, sizeof text, nullptr,
                               nullptr, &err) == 0);
  CHECK(std::string(key) == "marking" && std::string(text) == "blue stripe");
  CHECK(text_of(v->layout, "marking") == "internal");

  // Replaced whole by an int64 above 2^53, kept exactly.
  CHECK(gamut_exchange_set_notes(layout.get(), entries, 1, &err) == 0);
  CHECK(create(layout.get(), ContractArgs(), "stepped.nc") == "ok");
  const Contract stepped = open_contract(file("stepped.nc"));
  const gamut_exchange_contract_spec* sv = stepped ? view_of(stepped.get()) : nullptr;
  if (sv == nullptr) return;
  int64_t step = 0;
  CHECK(gamut_exchange_note_at(sv->layout, 0, key, sizeof key, &kind, nullptr, 0, &step, nullptr,
                               &err) == 0);
  CHECK(std::string(key) == "step" && kind == GAMUT_EXCHANGE_NOTE_INT64 && step == kBig);

  const Prepared p = checked_request(stepped.get(), build(query_spec()).get(), {10});
  const gamut_exchange_request_info* info = p.request ? info_of(p.request.get()) : nullptr;
  if (info == nullptr) return;
  CHECK(notes_of(info->inputs) == 0);
  CHECK(text_of(info->inputs, "marking") == "internal");
}

void test_contract_roundtrip() {
  const Study layout = build(Spec());
  gamut_error err;
  // Numbers nothing reads: every byte value, and no bytes.
  const Bytes bytes = every_byte();
  const int64_t all[] = {256};
  const int64_t none[] = {0};
  gamut_tree* numbers = nullptr;
  CHECK(gamut_tree_new(&numbers, &err) == 0);
  CHECK(gamut_tree_set_array(numbers, "table", GAMUT_UINT8, bytes.data(), 256, 1, all, &err) ==
        0);
  CHECK(gamut_tree_set_array(numbers, "empty", GAMUT_UINT8, bytes.data(), 0, 1, none, &err) == 0);
  ContractArgs args;
  args.op.numbers = numbers;
  const std::string path = file("model.nc");
  CHECK(create(layout.get(), args, "model.nc") == "ok");
  gamut_tree_free(numbers);
  const Contract c = open_contract(path);
  const gamut_exchange_contract_spec* v = c ? view_of(c.get()) : nullptr;
  if (v == nullptr) return;

  // The identity apart from the layout, which keeps the marking, no note
  // and no rows.
  CHECK(std::string(v->file_id) == "conduction" && v->revision == 2 && v->has_parent == 0);
  CHECK(text_of(v->layout, "file_id") == "(absent)");
  CHECK(text_of(v->layout, "marking") == "internal");
  CHECK(text_of(v->layout, "note") == "(absent)");
  CHECK(rows_of(v->layout).empty());

  // The operation as declared, its numbers exactly.
  const gamut_exchange_operation& op = v->operations[0];
  CHECK(std::string(op.name) == "conduct" && std::string(op.type) == kType && op.repr == nullptr);
  CHECK(op.n_inputs == 1 && std::string(op.inputs[0]) == "temp_left");
  CHECK(op.n_outputs == 1 && std::string(op.results[0]) == "flux_right" &&
        std::string(op.outputs[0]) == "flux_right");
  Bytes back(257, 7);
  CHECK(gamut_tree_array(op.numbers, "table", back.data(), 257, &err) == 0);
  CHECK(Bytes(back.begin(), back.begin() + 256) == bytes && back[256] == 7);
  int dtype = 0, rank = 0;
  int64_t extent = -1;
  CHECK(gamut_tree_array_info(op.numbers, "empty", &dtype, &rank, &extent, 1, &err) == 0);
  CHECK(dtype == GAMUT_UINT8 && rank == 1 && extent == 0);

  // Each field's support whole, with its units and points: three sites,
  // two sites.
  CHECK(units_of(v->layout, "temp_left") == "K" && units_of(v->layout, "flux_right") == "W");
  const Geometry left = support_of(v->layout, "left");
  CHECK(left.units == "m" && left.sites == std::vector<int64_t>({1, 2, 3}));
  CHECK(left.points == std::vector<double>({0, 0, 1, 0, 0, 1}));
  const Geometry right = support_of(v->layout, "right");
  CHECK(right.units == "mm" && right.sites == std::vector<int64_t>({4, 5}));
  CHECK(right.points == std::vector<double>({5, 0, 6, 0}));

  // A contract is not a study, nor a study a contract.
  CHECK(opened_study(path) == "M1");
  CHECK(opened_contract(written(query_spec(), "study.nc")) == "M1");

  // Any type of 1 to 255 bytes of UTF-8, stored and read back as given;
  // none is recognized. Without numbers, the dictionary is empty.
  const std::string types[] = {"kriging?variant=7", "r\xc3\xa9ponse/\xce\xb2-2",
                               "lookup table, 2 columns", std::string(255, 'z')};
  int k = 0;
  for (const std::string& type : types) {
    ContractArgs a;
    a.op.type = type;
    const std::string name = "type_" + std::to_string(k++) + ".nc";
    CHECK(create(layout.get(), a, name) == "ok");
    const Contract read = open_contract(file(name));
    const gamut_exchange_contract_spec* rv = read ? view_of(read.get()) : nullptr;
    if (rv == nullptr) continue;
    CHECK(std::string(rv->operations[0].type) == type);
    gamut_strings* keys = nullptr;
    CHECK(gamut_tree_keys(rv->operations[0].numbers, "", &keys, &err) == 0);
    CHECK(keys != nullptr && gamut_strings_count(keys) == 0);
    gamut_strings_free(keys);
  }

  // An unmarked layout gives an unmarked contract.
  Spec unmarked;
  unmarked.marking = nullptr;
  CHECK(create(build(unmarked).get(), ContractArgs(), "unmarked.nc") == "ok");
  const Contract u = open_contract(file("unmarked.nc"));
  const gamut_exchange_contract_spec* uv = u ? view_of(u.get()) : nullptr;
  if (uv != nullptr) CHECK(text_of(uv->layout, "marking") == "(absent)");
}

// A line and a volume in one contract. The last coordinate is significant
// even when the first two and every site ID agree, but only where an input
// lives: nothing of a result's support is read from the query.
void test_widths() {
  const int64_t row = 10, left = 3, right[] = {4, 5};
  const double x[] = {2, 0};
  const std::vector<int64_t> none, one = {row};
  gamut_error err;
  // A study of `rows`, none for a layout, with left of `width` coordinates
  // and right in three, the last of its second site at z.
  const auto make = [&](const std::vector<int64_t>& rows, double z, int64_t width) {
    Study s = fresh();
    if (!rows.empty()) {
      CHECK(gamut_exchange_set_text(s.get(), "file_id", "experiment", &err) == 0);
      CHECK(gamut_exchange_set_revision(s.get(), 1, 0, 0, &err) == 0);
    }
    CHECK(gamut_exchange_set_rows(s.get(), rows.data(), count(rows.size()), &err) == 0);
    const double xyz[] = {1, 2, 3, 4, 5, z};
    CHECK(gamut_exchange_add_support_nd(s.get(), "left", "m", width, &left, 1, x, width, &err) ==
          0);
    CHECK(gamut_exchange_add_support_nd(s.get(), "right", "m", 3, right, 2, xyz, 6, &err) == 0);
    add_quantity(s.get(), "temp_left", "K", "left", std::vector<double>(rows.size(), 289));
    add_quantity(s.get(), "flux_right", "W", "right", std::vector<double>(2 * rows.size(), 11));
    return s;
  };
  const Study layout = make(none, 6, 1);
  CHECK(create(layout.get(), ContractArgs(), "mixed.nc") == "ok");
  const Contract c = open_contract(file("mixed.nc"));
  const gamut_exchange_contract_spec* v = c ? view_of(c.get()) : nullptr;
  if (v == nullptr) return;
  int64_t d = 0;
  int64_t ids[] = {-1, -1};
  double points[6] = {};
  const int64_t on_left = index_of(v->layout, GAMUT_EXCHANGE_SUPPORTS, "left");
  const int64_t on_right = index_of(v->layout, GAMUT_EXCHANGE_SUPPORTS, "right");
  CHECK(gamut_exchange_support_dimensions(v->layout, on_left, &d, &err) == 0 && d == 1);
  CHECK(outcome(gamut_exchange_support_sites(v->layout, on_left, ids, 2, points, 6, &err), err) ==
        "X5");
  CHECK(ids[0] == -1 && points[0] == 0);
  CHECK(gamut_exchange_support_dimensions(v->layout, on_right, &d, &err) == 0 && d == 3);
  CHECK(gamut_exchange_support_sites_nd(v->layout, on_right, d, ids, 2, points, 6, &err) == 0);
  CHECK(ids[1] == 5 && points[5] == 6);

  // The query states another support of the result than the model, which is
  // not passed over (the option use_model_constants does). Turned around, the same
  // change to z is a disagreement in the input; so is another width of left.
  CHECK(prepare(c.get(), make(one, 7, 1).get(), {row}).outcome == "P2");
  ContractArgs reverse;
  reverse.op.inputs = {"flux_right"};
  reverse.op.results = {"temp_left"};
  CHECK(create(layout.get(), reverse, "reverse.nc") == "ok");
  const Contract reversed = open_contract(file("reverse.nc"));
  CHECK(prepare(reversed.get(), make(one, 6, 1).get(), {row}).outcome == "ok");
  Prepared p = prepare(reversed.get(), make(one, 7, 1).get(), {row});
  CHECK(p.outcome == "P2" && p.where == "support/right");
  p = prepare(c.get(), make(one, 6, 2).get(), {row});
  CHECK(p.outcome == "P2" && p.where == "support/left");

  // A field may name a vector component, which the input then requires.
  const auto directed = [&](const std::vector<int64_t>& rows) {
    Study s = make(rows, 6, 1);
    CHECK(gamut_exchange_set_component(s.get(), "flux_right", "heat", "z", &err) == 0);
    return s;
  };
  CHECK(create(directed(none).get(), reverse, "component_input.nc") == "ok");
  const Contract component = open_contract(file("component_input.nc"));
  CHECK(prepare(component.get(), directed(one).get(), {row}).outcome == "ok");
  p = prepare(component.get(), make(one, 6, 1).get(), {row});
  CHECK(p.outcome == "P2" && p.where == "quantity/flux_right");

  // Cells are part of a support: neither the input's nor the result's gains
  // any in the query.
  const int64_t cell = 12, offsets[] = {0, 1};
  const uint8_t vertex = 1;
  const auto meshed = [&](const char* support, const int64_t* node) {
    Study s = make(one, 6, 1);
    CHECK(gamut_exchange_set_cells(s.get(), support, &cell, 1, &vertex, 1, offsets, 2, node, 1,
                                   &err) == 0);
    return s;
  };
  p = prepare(c.get(), meshed("left", &left).get(), {row});
  CHECK(p.outcome == "P2" && p.where == "support/left");
  CHECK(prepare(c.get(), meshed("right", right).get(), {row}).outcome == "P2");

  // The prediction keeps each support's width, and no builder adds cells.
  p = checked_request(c.get(), make(one, 6, 1).get(), {row});
  if (p.request == nullptr) return;
  const std::vector<double> answer = {10, 15};
  CHECK(publish(p.request.get(), one, flux(p.request.get(), answer), "mixed_output.nc") == "ok");
  const Study out = open_study(file("mixed_output.nc"));
  if (out == nullptr) return;
  CHECK(outcome(gamut_exchange_set_cells(out.get(), "right", &cell, 1, &vertex, 1, offsets, 2,
                                         right, 1, &err), err) == "P7");
  for (int64_t i : {0, 1}) {
    CHECK(gamut_exchange_support_dimensions(out.get(), i, &d, &err) == 0);
    CHECK(gamut_exchange_support_sites_nd(out.get(), i, d, ids, 2, points, 6, &err) == 0);
    CHECK((ids[0] == left && d == 1 && points[0] == 2) ||
          (ids[0] == right[0] && d == 3 && points[5] == 6));
  }
}

// What the C interface decides of a contract it is given, each count before
// its array is read. A few of the core's rules, reached through it.
void test_contract_refusals() {
  const gamut_test::Writing old("3.0");
  const Study layout = build(Spec());
  std::string where;

  // The identity is given apart from the layout, whose own is not the model's.
  ContractArgs a;
  a.id = nullptr;
  CHECK(create(layout.get(), a, "no_id.nc", &where) == "M5");
  CHECK(where == "file_id");
  a.id = "";
  CHECK(create(layout.get(), a, "empty_id.nc") == "X10");
  a = ContractArgs();
  a.revision = 0;
  CHECK(create(layout.get(), a, "revision_zero.nc") == "X10");
  Spec identified;
  identified.file_id = "layout";
  identified.revision = 1;
  CHECK(create(build(identified).get(), ContractArgs(), "identified.nc") == "ok");

  // A layout holds no observation; a type is 1 to 255 bytes of UTF-8.
  Spec observed;
  observed.rows = {1};
  CHECK(create(build(observed).get(), ContractArgs(), "observed.nc", &where) == "M6");
  CHECK(where == "row");
  for (const char* type : {"", "\xff\xfe"}) {
    a = ContractArgs();
    a.op.type = type;
    CHECK(create(layout.get(), a, "bad_type.nc", &where) == "M2");
    CHECK(where == "operation/conduct/type");
  }

  using Description = gamut_exchange_contract_spec;
  using Operation = gamut_exchange_operation;
  const std::string target = file("described.nc");
  const auto attempt = [&](const std::function<void(Description&, Operation&)>& edit,
                           const char* at) {
    const char* in[] = {"temp_left"};
    const char* out[] = {"flux_right"};
    Operation op = {"conduct", kType, nullptr, in, 1, out, out, 1, nullptr};
    Description spec = {layout.get(), "conduction", 2, 0, 0, &op, 1};
    edit(spec, op);
    gamut_error err;
    return outcome(gamut_exchange_create_contract(&spec, at, &err), err);
  };
  const char* to = target.c_str();
  CHECK(attempt([](Description& s, Operation&) { s.layout = nullptr; }, to) == "error");
  CHECK(attempt([](Description& s, Operation&) { s.has_parent = 2; }, to) == "error");
  CHECK(attempt([](Description& s, Operation&) { s.n_operations = -1; }, to) == "error");
  CHECK(attempt([](Description& s, Operation&) { s.n_operations = 65; }, to) == "X11");
  CHECK(attempt([](Description& s, Operation&) { s.operations = nullptr; }, to) == "error");
  CHECK(attempt([](Description&, Operation& o) { o.n_inputs = 257; }, to) == "X11");
  CHECK(attempt([](Description&, Operation& o) { o.inputs = nullptr; }, to) == "error");
  CHECK(attempt([](Description&, Operation& o) { o.outputs = nullptr; }, to) == "error");
  const auto unchanged = [](Description&, Operation&) {};
  CHECK(attempt(unchanged, nullptr) == "error");
  CHECK(attempt(unchanged, "") == "error");
  CHECK(!exists(target));
  gamut_error err;
  CHECK(outcome(gamut_exchange_create_contract(nullptr, to, &err), err) == "error");
  CHECK(outcome(gamut_exchange_open_contract(to, nullptr, &err), err) == "error");
  const gamut_exchange_contract_spec* view = nullptr;
  CHECK(outcome(gamut_exchange_contract_view(nullptr, &view, &err), err) == "error");
  CHECK(view == nullptr);

  // One entry more than all operations' data may hold, refused before
  // anything is written.
  gamut_tree* many = nullptr;
  CHECK(gamut_tree_new(&many, &err) == 0);
  for (int k = 0; k <= 65536; ++k) {
    CHECK(gamut_tree_set_int(many, ("v" + std::to_string(k)).c_str(), k, &err) == 0);
  }
  a = ContractArgs();
  a.op.numbers = many;
  CHECK(create(layout.get(), a, "many_entries.nc", &where) == "X11");
  CHECK(where == "operation/conduct/numbers/v9999");
  gamut_tree_free(many);

  // An existing file is never replaced.
  const std::string taken = file("taken_model.nc");
  std::ofstream(taken) << "keep";
  CHECK(outcome(gamut_test::create_contract(layout.get(), "conduction", 2, ContractArgs().op,
                                            taken, &err), err) == "error");
  CHECK(content_of(taken) == "keep");
}

// The form of a contract file.
void test_contract_file_rules() {
  CHECK(create(build(Spec()).get(), ContractArgs(), "model_source.nc") == "ok");
  const std::string good = file("model_source.nc");
  std::string where;
  CHECK(opened_contract(broken(good, "model_copy.nc", [](hid_t) { return true; })) == "ok");

  // The reader is chosen from the root declarations, the identity included.
  const auto refused = [](const std::string& path, const std::string& rule) {
    int reader = -1;
    gamut_error err;
    CHECK(gamut_exchange_identify(path.c_str(), &reader, &err) != 0);
    CHECK(reader == 0 && rule == err.rule);
  };
  refused(broken(good, "unnamed.nc", [](hid_t f) { return drop_attr(f, "/", "revision"); }),
          "M5");
  refused(broken(good, "revision_zero.nc", [](hid_t f) {
            return int_attr(f, "/", "revision", 0);
          }), "X10");

  // A type the format does not interpret reads back as stored.
  const std::string other = broken(good, "other_type.nc", [](hid_t f) {
    return text_attr(f, kOperation, "type", "net.example/never-seen#3");
  });
  const Contract c = open_contract(other);
  const gamut_exchange_contract_spec* v = c ? view_of(c.get()) : nullptr;
  if (v != nullptr) CHECK(std::string(v->operations[0].type) == "net.example/never-seen#3");

  // M2 and X4: the type's form.
  CHECK(opened_contract(broken(good, "long_type.nc",
                               [](hid_t f) {
                                 return text_attr(f, kOperation, "type", std::string(256, 'z'));
                               }),
                        &where) == "M2");
  CHECK(where == "operation/conduct/type");
  CHECK(opened_contract(broken(good, "type_not_utf8.nc", [](hid_t f) {
          return text_attr(f, kOperation, "type", "\xff");
        })) == "X4");

  // X2 and M6: an operation's attributes and its data group.
  CHECK(opened_contract(broken(good, "operation_kind.nc", [](hid_t f) {
          return text_attr(f, kOperation, "gamut_kind", "table");
        })) == "X2");
  CHECK(opened_contract(broken(good, "no_inputs.nc", [](hid_t f) {
          return drop_attr(f, kOperation, "inputs");
        })) == "M6");
  CHECK(opened_contract(broken(good, "no_data.nc", [](hid_t f) {
          return H5Ldelete(f, "gamut_operators/conduct/data", H5P_DEFAULT) >= 0;
        })) == "M6");

  // X11: the data's bytes as stored, keys and scalars included, counted
  // before any value is read. Beside the text "t", an array "w" of
  // 2^28 - 1 float64 values that were never stored: 1 + 6 + 1 + 8 (2^28 - 1)
  // bytes is exactly the limit, so the array is examined and refused as
  // unstored (X5); a seventh byte of text refuses it unread.
  const auto unstored = [&](const std::string& name, const std::string& text) {
    return broken(good, name, [&](hid_t f) {
      const hsize_t n = (hsize_t(1) << 28) - 1;
      const hid_t space = H5Screate_simple(1, &n, nullptr);
      const hid_t dset = H5Dcreate2(f, "gamut_operators/conduct/data/w", H5T_IEEE_F64LE, space,
                                    H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
      const bool ok = dset >= 0 && text_attr(f, "gamut_operators/conduct/data", "t", text);
      if (dset >= 0) H5Dclose(dset);
      H5Sclose(space);
      return ok;
    });
  };
  CHECK(opened_contract(unstored("data_at_limit.nc", "abcdef")) == "X5");
  if (gamut_test::g_for_3_0) {
    CHECK(opened_contract(unstored("data_past_limit.nc", "abcdefg"), &where) == "X11");
    CHECK(where == "gamut_operators/conduct/data/w");
  }

  // M1 and X2: what the file holds.
  const std::string unlabeled = broken(
      good, "no_content.nc", [](hid_t f) { return drop_attr(f, "/", "gamut_content"); });
  CHECK(opened_contract(unlabeled) == "M1");
  CHECK(opened_study(unlabeled) == "X2");
  CHECK(opened_contract(broken(good, "other_content.nc", [](hid_t f) {
          return text_attr(f, "/", "gamut_content", "study");
        })) == "X2");
  const std::string study = written(query_spec(), "study_source.nc");
  CHECK(opened_study(broken(study, "study_as_model.nc",
                            [](hid_t f) { return text_attr(f, "/", "gamut_content", "model"); })) ==
        "M1");

  // M5: a contract without its identity.
  CHECK(opened_contract(broken(good, "anonymous.nc", [](hid_t f) {
          return drop_attr(f, "/", "revision") && drop_attr(f, "/", "file_id");
        })) == "M5");
}

// --- predictions --------------------------------------------------------------

// The query: rows 10, 11, 12 and 2^53 + 1, its flux_right present and
// stale, so a request that read it would show.
void test_prediction() {
  ContractArgs args;
  args.op.type = "r\xc3\xa9ponse/\xce\xb2-2";
  CHECK(create(build(Spec()).get(), args, "eval_model.nc") == "ok");
  const std::string query_path = written(query_spec(), "query.nc");
  const std::vector<int64_t> rows = {12, 10, kBig};

  // The request outlives the contract and the query it was prepared from.
  Prepared p;
  {
    const Contract c = open_contract(file("eval_model.nc"));
    const Study query = open_study(query_path);
    if (c == nullptr || query == nullptr) return;
    p = checked_request(c.get(), query.get(), rows);
  }
  if (p.request == nullptr) return;

  // The rows in the requested order, their inputs in left's site order,
  // and the result to give on right's two sites.
  const Inputs in = inputs_of(p.request.get());
  CHECK(in.rows == rows);
  CHECK(in.values == temps(rows, {1, 2, 3}));
  const gamut_exchange_request_info* info = info_of(p.request.get());
  if (info == nullptr || info->n_answers != 1) {
    CHECK(false);
    return;
  }
  const gamut_exchange_answer& want = info->answers[0];
  CHECK(std::string(want.result) == "flux_right" && std::string(want.units) == "W");
  CHECK(want.dtype == GAMUT_FLOAT64 && want.rank == 2 && want.n_values == 6);
  CHECK(want.n_entities == 2 && want.entities[0] == 4 && want.entities[1] == 5);

  // The application's answer, chosen freely.
  const std::vector<double> answer = {-7.5, 0.0, 1e300, -2.5e-300, 42.25, 6.02e23};
  CHECK(publish(p.request.get(), rows, flux(p.request.get(), answer), "result.nc") == "ok");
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
  CHECK(values_of(result.get(), "flux_right") == answer);

  // The attribution, as declared; a study that is no prediction has none.
  const gamut_exchange_attribution* at = attribution_of(result.get());
  CHECK(at != nullptr && at->n_operations == 1);
  if (at != nullptr && at->n_operations == 1) {
    CHECK(std::string(at->model_id) == "conduction" && at->model_revision == 2);
    CHECK(std::string(at->query_id) == "observed" && at->query_revision == 4);
    CHECK(std::string(at->operations[0].type) == args.op.type);
  }
  const Study query = open_study(query_path);
  if (query == nullptr) return;
  CHECK(attribution_of(query.get()) == nullptr);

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
  const gamut_exchange_attribution* copied = copy ? attribution_of(copy.get()) : nullptr;
  CHECK(copied != nullptr && copied->n_operations == 1 &&
        std::string(copied->operations[0].type) == args.op.type);

  // A query built in memory gives the same request; each request keeps its
  // own order.
  const Contract c = open_contract(file("eval_model.nc"));
  const Study built = build(query_spec());
  if (c == nullptr) return;
  const Prepared same = checked_request(c.get(), built.get(), rows);
  if (same.request != nullptr) CHECK(inputs_of(same.request.get()).values == in.values);
  const Prepared sorted = checked_request(c.get(), built.get(), {10, 12, kBig});
  if (sorted.request != nullptr) {
    CHECK(inputs_of(sorted.request.get()).values == temps({10, 12, kBig}, {1, 2, 3}));
  }
  const Prepared single = checked_request(c.get(), built.get(), {kBig});
  if (single.request != nullptr) CHECK(inputs_of(single.request.get()).rows.size() == 1);

  // A received prediction can hold words from version 3.1 on, and is apart from its sources.
  const std::string source = file("result.nc");
  CHECK(opened_study(broken(source, "prediction_keyed_note.nc", [](hid_t f) {
          return text_attr(f, "/", "gamut_note_extra", "data");
        })) == (gamut_test::g_for_3_0 ? "P7" : "ok"));
  CHECK(opened_study(broken(source, "prediction_note.nc", [](hid_t f) {
          return text_attr(f, "/", "note", "extra");
        })) == (gamut_test::g_for_3_0 ? "P7" : "ok"));
  CHECK(opened_study(broken(source, "own_model.nc", [](hid_t f) {
          return text_attr(f, "/", "gamut_model_id", "forecast");
        })) == "P5");

  // Ordinary studies may have empty dimensions. A prediction has requested
  // rows, and sites on each of its fields' supports.
  for (const std::string part : {"none", "rows", "left", "right"}) {
    Spec spec;
    spec.file_id = "training";
    spec.revision = 1;
    spec.rows = {1, 2};
    if (part == "rows") spec.rows.clear();
    if (part == "left") spec.left.clear();
    if (part == "right") spec.right.clear();
    const std::string ordinary = written(spec, "empty_" + part + ".nc");
    CHECK(opened_study(ordinary) == "ok");
    CHECK(opened_study(broken(ordinary, "attributed_" + part + ".nc", attribute)) ==
          (part == "none" ? "ok" : "P7"));
  }
}

// An answer is checked whole before anything is published; a refused one
// leaves nothing at the path, and the unchanged request takes a corrected
// one at the same path.
void test_answer_refusals() {
  CHECK(create(build(Spec()).get(), ContractArgs(), "answer_model.nc") == "ok");
  const Contract c = open_contract(file("answer_model.nc"));
  const Study query = build(query_spec());
  if (c == nullptr) return;
  const Prepared prepared = checked_request(c.get(), query.get(), {11, 10});
  const gamut_exchange_request* r = prepared.request.get();
  if (r == nullptr) return;
  const Inputs before = inputs_of(r);
  const std::string target = file("answer.nc");
  const std::vector<int64_t> rows = {11, 10};
  const std::vector<double> good = {1.5, -2, 3e-5, 4e5, 0};
  std::string where;
  const auto refused = [&](const std::vector<int64_t>& given, const Answers& a) {
    return publish(r, given, a, "answer.nc", &where);
  };

  // P9: a result by name, never the input or another name.
  for (const char* result : {"temp_left", "flux", ""}) {
    Answers a = flux(r, good);
    a[0].result = result;
    CHECK(refused(rows, a) == "P9");
    CHECK(where == std::string("quantity/") + result);
  }

  // P9: the request's rows in its order, none more, none fewer.
  for (const std::vector<int64_t>& given : std::vector<std::vector<int64_t>>{
           {10, 11}, {11}, {11, 10, 12}, {11, 99}, {11, -10}, {}}) {
    CHECK(refused(given, flux(r, good)) == "P9");
    CHECK(where == "row");
  }

  // P9: the result's sites in its support's order; never the input's.
  for (const std::vector<int64_t>& sites : std::vector<std::vector<int64_t>>{
           {5, 4}, {4}, {4, 5, 6}, {4, 1}, {1, 2}, {}}) {
    Answers a = flux(r, good);
    a[0].entities = sites.data();
    a[0].n_entities = count(sites.size());
    CHECK(refused(rows, a) == "P9");
    CHECK(where == "quantity/flux_right");
  }

  // P9: rows x sites values; P6: each finite and not the fill value.
  for (const int64_t n : {3, 5, 0}) {
    Answers a = flux(r, good);
    a[0].n_values = n;
    CHECK(refused(rows, a) == "P9");
    CHECK(where == "quantity/flux_right");
  }
  for (const double bad : {kNaN, kInf, -kInf, kFill}) {
    std::vector<double> values = good;
    values[2] = bad;
    CHECK(refused(rows, flux(r, values)) == "P6");
    CHECK(where == "quantity/flux_right");
  }

  // Counts are decided before any array is read: one element, or none, is
  // behind each pointer here.
  const auto direct = [&](const int64_t* ids, int64_t n_ids, const int64_t* entities,
                          int64_t n_entities, const double* data, int64_t n_data) {
    Answers a = flux(r, good);
    a[0].entities = entities;
    a[0].n_entities = n_entities;
    a[0].values = data;
    a[0].n_values = n_data;
    gamut_error err;
    const std::string out =
        outcome(gamut_exchange_publish_prediction(r, ids, n_ids, a.data(), count(a.size()),
                                                  target.c_str(), &err),
                err);
    CHECK(!exists(target));
    return out;
  };
  const int64_t* ids = rows.data();
  const int64_t sites[] = {4, 5};
  const double* values = good.data();
  CHECK(direct(ids, -1, sites, 2, values, 4) == "error");
  CHECK(direct(ids, 2, sites, -1, values, 4) == "error");
  CHECK(direct(ids, 2, sites, 2, values, -1) == "error");
  // Not what was asked for, whatever version the file will have.
  const char* over = "P9";
  CHECK(direct(ids, kTooManyRows, sites, 2, values, 4) == over);
  CHECK(direct(ids, 2, sites, kTooManyRows, values, 4) == over);
  CHECK(direct(ids, 2, sites, 2, nullptr, kTooManyValues) == over);
  // A size mismatch is knowable before reading even the first ID.
  CHECK(direct(nullptr, 3, sites, 2, values, 4) == "P9");
  CHECK(direct(ids, 2, nullptr, 3, values, 4) == "P9");
  CHECK(direct(nullptr, 2, sites, 2, values, 4) == "error");
  CHECK(direct(ids, 2, nullptr, 2, values, 4) == "error");
  CHECK(direct(ids, 2, sites, 2, nullptr, 3) == "P9");
  CHECK(direct(ids, 2, sites, 2, nullptr, 4) == "error");
  {
    gamut_error err;
    const Answers a = flux(r, good);
    for (const char* path : {"", static_cast<const char*>(nullptr)}) {
      CHECK(outcome(gamut_exchange_publish_prediction(r, ids, 2, a.data(), 1, path, &err), err) ==
            "error");
    }
  }

  // The request is as it was; the corrected answer is published at the path.
  const Inputs after = inputs_of(r);
  CHECK(after.rows == before.rows && after.values == before.values);
  CHECK(publish(r, rows, flux(r, good), "answer.nc") == "ok");
  const std::vector<double> given(good.begin(), good.begin() + 4);
  const Study result = open_study(target);
  if (result != nullptr) CHECK(values_of(result.get(), "flux_right") == given);

  // A path is never replaced; another path takes the same answer again.
  std::vector<double> changed = good;
  changed[0] = 99;
  CHECK(publish(r, rows, flux(r, changed), "answer.nc") == "error");
  const Study kept = open_study(target);
  if (kept != nullptr) CHECK(values_of(kept.get(), "flux_right") == given);
  CHECK(publish(r, rows, flux(r, good), "answer_again.nc") == "ok");
  const std::string taken = file("taken_answer.nc");
  std::ofstream(taken) << "keep";
  CHECK(publish(r, rows, flux(r, good), "taken_answer.nc") == "error");
  CHECK(content_of(taken) == "keep");
}

// Supports of the same shape, three sites each: the inputs come from the
// input field in the request's order, the answer is the caller's as given,
// and neither is taken for the other or for the query's stale result.
void test_same_shaped_supports() {
  Spec square;
  square.right = {4, 5, 6};
  ContractArgs args;
  args.op.type = "kriging?variant=7";
  CHECK(create(build(square).get(), args, "square_model.nc") == "ok");
  const Contract c = open_contract(file("square_model.nc"));
  Spec q = query_spec();
  q.right = {4, 5, 6};
  const Study query = build(q);
  if (c == nullptr) return;

  const Prepared first = checked_request(c.get(), query.get(), {11, 10});
  const Prepared second = checked_request(c.get(), query.get(), {10, 11});
  if (first.request == nullptr || second.request == nullptr) return;
  const Inputs in = inputs_of(first.request.get());
  CHECK(in.values == temps({11, 10}, {1, 2, 3}));
  CHECK(inputs_of(second.request.get()).values == temps({10, 11}, {1, 2, 3}));
  CHECK(in.values != inputs_of(second.request.get()).values);
  const gamut_exchange_request_info* info = info_of(first.request.get());
  if (info != nullptr) CHECK(info->n_answers == 1 && info->answers[0].n_entities == 3);

  // The input named as the result, or the input's sites: refused.
  const gamut_exchange_request* r = first.request.get();
  const std::vector<int64_t> rows = {11, 10};
  const std::vector<double> values = {3, 2, 1, -1, -2, -3};
  Answers a = flux(r, values);
  a[0].result = "temp_left";
  CHECK(publish(r, rows, a, "square_swapped.nc") == "P9");
  const std::vector<int64_t> left_sites = {1, 2, 3};
  a = flux(r, values);
  a[0].entities = left_sites.data();
  CHECK(publish(r, rows, a, "square_input_sites.nc") == "P9");
  CHECK(publish(r, rows, flux(r, values), "square_result.nc") == "ok");
  const Study result = open_study(file("square_result.nc"));
  if (result == nullptr) return;
  CHECK(rows_of(result.get()) == rows);
  CHECK(values_of(result.get(), "temp_left") == in.values);
  CHECK(values_of(result.get(), "flux_right") == values);
  const gamut_exchange_attribution* at = attribution_of(result.get());
  CHECK(at != nullptr && std::string(at->operations[0].type) == args.op.type);
}

// The core's request rules as they reach C, with their paths, and the C
// interface's own refusals.
void test_request_refusals() {
  CHECK(create(build(Spec()).get(), ContractArgs(), "refusal_model.nc") == "ok");
  const Contract c = open_contract(file("refusal_model.nc"));
  const Study query = build(query_spec());
  if (c == nullptr) return;
  std::string where;
  const auto with = [&](const Spec& spec, std::string* at = nullptr) {
    const Prepared p = prepare(c.get(), build(spec).get(), {10, 11});
    if (at != nullptr) *at = p.where;
    return p.outcome;
  };

  // P3: the rows asked for, each a row of the query, once.
  Prepared p = prepare(c.get(), query.get(), {10, 99});
  CHECK(p.outcome == "P3" && p.where == "row");
  CHECK(prepare(c.get(), query.get(), {-1}).outcome == "P3");

  // P2: the input by name and declaration, its support by name and site
  // IDs in order; never by size.
  Spec s = query_spec();
  s.input_units = "W";
  CHECK(with(s, &where) == "P2");
  CHECK(where == "quantity/temp_left");
  s = query_spec();
  s.left = {3, 1, 2};
  CHECK(with(s, &where) == "P2");
  CHECK(where == "support/left");
  // On right, a support of three sites too: not the input's.
  s = query_spec();
  s.input_support = "right";
  s.right = {4, 5, 6};
  CHECK(with(s, &where) == "P2");
  CHECK(where == "quantity/temp_left");

  // P1: the query is identified; P4: the markings agree, or both are absent.
  s = query_spec();
  s.file_id = nullptr;
  s.revision = 0;
  CHECK(with(s, &where) == "P1");
  CHECK(where == "file_id");
  s = query_spec();
  s.marking = "restricted";
  CHECK(with(s, &where) == "P4");
  CHECK(where == "marking");
  s.marking = nullptr;
  Spec bare;
  bare.marking = nullptr;
  CHECK(create(build(bare).get(), ContractArgs(), "unmarked_model.nc") == "ok");
  const Contract u = open_contract(file("unmarked_model.nc"));
  if (u != nullptr) {
    CHECK(prepare(u.get(), build(s).get(), {10}).outcome == "ok");
    CHECK(prepare(u.get(), query.get(), {10}).outcome == "P4");
  }

  // P5 and X10: a new, valid identity for the result.
  p = prepare(c.get(), query.get(), {10}, "observed");
  CHECK(p.outcome == "P5" && p.where == "file_id");
  CHECK(prepare(c.get(), query.get(), {10}, "conduction", 3).outcome == "P5");
  CHECK(prepare(c.get(), query.get(), {10}, "").outcome == "X10");
  CHECK(prepare(c.get(), query.get(), {10}, nullptr).outcome == "X10");
  CHECK(prepare(c.get(), query.get(), {10}, "forecast", 0).outcome == "X10");

  // The row count is decided before the array is read; NULL is refused.
  gamut_error err;
  const int64_t row = 10;
  gamut_exchange_request* out = nullptr;
  CHECK(outcome(gamut_exchange_prepare_request(c.get(), query.get(), &row, kTooManyRows,
                                               "forecast", 1, &out, &err), err) == (gamut_test::g_for_3_0 ? "X11" : "P3"));
  CHECK(out == nullptr);
  CHECK(outcome(gamut_exchange_prepare_request(c.get(), query.get(), &row, -1, "forecast", 1,
                                               &out, &err), err) == "error");
  CHECK(outcome(gamut_exchange_prepare_request(c.get(), query.get(), nullptr, 1, "forecast", 1,
                                               &out, &err), err) == "error");
  CHECK(outcome(gamut_exchange_prepare_request(c.get(), query.get(), &row, 1, "forecast", 1,
                                               nullptr, &err), err) == "error");
  CHECK(out == nullptr);
  CHECK(prepare(nullptr, query.get(), {10}).outcome == "error");
  CHECK(prepare(c.get(), nullptr, {10}).outcome == "error");
}

// A file_id and revision name one artifact, so the contract and the query
// of a prediction are two pairs (P1). The same declared file_id at another
// revision is another artifact.
void test_distinct_sources() {
  ContractArgs args;
  args.id = "example";
  args.revision = 5;
  CHECK(create(build(Spec()).get(), args, "example_model.nc") == "ok");
  const Contract c = open_contract(file("example_model.nc"));
  if (c == nullptr) return;

  // Control: the contract's file_id at revision 6.
  Spec s = query_spec();
  s.file_id = "example";
  s.revision = 6;
  const Prepared p = checked_request(c.get(), build(s).get(), {10, 11});
  if (p.request == nullptr) return;
  const std::vector<double> values = {1, 2, 3, 4};
  CHECK(publish(p.request.get(), {10, 11}, flux(p.request.get(), values), "other_revision.nc") ==
        "ok");
  const Study result = open_study(file("other_revision.nc"));
  const gamut_exchange_attribution* at = result ? attribution_of(result.get()) : nullptr;
  CHECK(at != nullptr);
  if (at != nullptr) {
    CHECK(std::string(at->model_id) == "example" && at->model_revision == 5);
    CHECK(std::string(at->query_id) == "example" && at->query_revision == 6);
  }

  // The contract's own pair: refused when the request is prepared.
  s.revision = 5;
  const Prepared same = prepare(c.get(), build(s).get(), {10, 11});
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

// A field's fixed axes are part of its declaration: an axis of one
// position, which leaves every count as it was, still makes another input.
// The query's axes and the quantities on them beside the input are not
// read. A result on an axis brings the axis into the prediction, which no
// builder or edited file then extends.
void test_fixed_axes() {
  const gamut_test::Writing old("3.0");
  std::string where;
  CHECK(create(build(Spec()).get(), ContractArgs(), "plain_fields.nc") == "ok");
  Spec on_axis;
  on_axis.input_on_axis = true;
  CHECK(create(build(on_axis).get(), ContractArgs(), "input_on_axis.nc") == "ok");
  const Contract plain = open_contract(file("plain_fields.nc"));
  const Contract axial = open_contract(file("input_on_axis.nc"));
  if (plain == nullptr || axial == nullptr) return;
  Spec q = query_spec();
  q.input_on_axis = true;
  Prepared p = prepare(plain.get(), build(q).get(), {10, 11});
  CHECK(p.outcome == "P2" && p.where == "quantity/temp_left");
  CHECK(prepare(axial.get(), build(q).get(), {10, 11}).outcome == "ok");
  p = prepare(axial.get(), build(query_spec()).get(), {10, 11});
  CHECK(p.outcome == "P2" && p.where == "quantity/temp_left");

  q = query_spec();
  q.with_axes = true;
  p = checked_request(plain.get(), build(q).get(), {10, 11});
  if (p.request == nullptr) return;
  const std::vector<double> values = {0.5, -0.5, 8, 9};
  CHECK(publish(p.request.get(), {10, 11}, flux(p.request.get(), values), "query_with_axes.nc") ==
        "ok");
  const Study result = open_study(file("query_with_axes.nc"));
  if (result == nullptr) return;
  CHECK(members(result.get(), GAMUT_EXCHANGE_AXES) == 0);
  CHECK(values_of(result.get(), "flux_right") == values);

  // A second result on right and an axis: answered in its dimensions'
  // order, the rows, right's sites, then the axis.
  const Study layout = build(Spec());
  gamut_error err;
  const std::vector<double> freq = {1, 2};
  const char* axis = "freq";
  CHECK(gamut_exchange_add_coordinate_axis(layout.get(), axis, "Hz", freq.data(), 2, &err) == 0);
  CHECK(gamut_exchange_add_quantity_on_axes(layout.get(), "flux_vector", "W", "right", &axis, 1,
                                            nullptr, 0, &err) == 0);
  ContractArgs two_results;
  two_results.op.results = {"flux_right", "flux_vector"};
  CHECK(create(layout.get(), two_results, "result_on_axis.nc") == "ok");
  const Contract on_freq = open_contract(file("result_on_axis.nc"));
  if (on_freq == nullptr) return;
  p = checked_request(on_freq.get(), build(query_spec()).get(), {10, 11});
  const gamut_exchange_request_info* info = p.request ? info_of(p.request.get()) : nullptr;
  if (info == nullptr) return;
  const gamut_exchange_answer* described = nullptr;
  for (int64_t k = 0; k < info->n_answers; ++k) {
    if (std::string(info->answers[k].result) == "flux_vector") described = &info->answers[k];
  }
  CHECK(described != nullptr && described->rank == 3 && described->n_values == 8);
  if (described != nullptr && described->rank == 3) {
    const gamut_exchange_dimension* d = described->dimensions;
    CHECK(d[0].role == GAMUT_EXCHANGE_ROW_DIMENSION && d[0].extent == 2);
    CHECK(d[1].role == GAMUT_EXCHANGE_SITE_DIMENSION && std::string(d[1].name) == "right" &&
          d[1].extent == 2);
    CHECK(d[2].role == GAMUT_EXCHANGE_AXIS_DIMENSION && std::string(d[2].name) == "freq" &&
          d[2].extent == 2);
  }
  const std::vector<double> spectrum = {1, 2, 3, 4, 5, 6, 7, 8};
  const Answers both = gamut_test::answers(
      p.request.get(), {{"flux_right", values.data()}, {"flux_vector", spectrum.data()}});
  CHECK(publish(p.request.get(), {10, 11}, both, "vector_result.nc") == "ok");
  const Study vector_result = open_study(file("vector_result.nc"));
  if (vector_result != nullptr) {
    CHECK(members(vector_result.get(), GAMUT_EXCHANGE_AXES) == 1);
    CHECK(values_of(vector_result.get(), "flux_vector") == spectrum);
  }

  // The prediction stays closed: no builder adds an axis, and a file given
  // one no longer holds only what its operation binds.
  const double coordinate = 1;
  const char* label = "x";
  CHECK(outcome(gamut_exchange_add_coordinate_axis(result.get(), "extra", "1", &coordinate, 1,
                                                   &err), err) == "P7");
  CHECK(outcome(gamut_exchange_add_label_axis(result.get(), "extra", &label, 1, &err), err) ==
        "P7");
  CHECK(opened_study(broken(file("query_with_axes.nc"), "prediction_with_axis.nc",
                            [](hid_t f) { return add_axis(f, "extra"); }),
                     &where) == "P7");
  CHECK(where == "axis/extra");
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
  test_contract_roundtrip();
  test_widths();
  test_contract_refusals();
  test_contract_file_rules();
  test_prediction();
  test_answer_refusals();
  test_same_shaped_supports();
  test_request_refusals();
  test_distinct_sources();
  test_fixed_axes();
  test_nothing_staged();
  std::printf("exchange_model_tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
