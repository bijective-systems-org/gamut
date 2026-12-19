// Models and predictions of gamut-draft/2 through the C interface
// (experimental/exchange/SPEC.md sections 7 and 8): a model file written from
// a layout study and read back, inspected without evaluating; a prediction
// written for requested rows of a query and read back as a study that no
// builder extends; and the refusals, each with its rule, leaving nothing at
// the path. Files are broken with plain HDF5 calls, as exchange_tests does.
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

std::string outcome(int status, const gamut_error& err) {
  if (status == 0) return "ok";
  return err.rule[0] == '\0' ? std::string("error") : std::string(err.rule);
}

// This run's own directory, set by main.
const gamut_test::ScratchDir* g_dir = nullptr;

std::string file(const std::string& name) { return g_dir->file(name); }
bool exists(const std::string& path) { return std::filesystem::exists(path); }

int64_t count(std::size_t n) { return static_cast<int64_t>(n); }
std::size_t size_of(int64_t n) { return static_cast<std::size_t>(n); }
double as_double(int64_t v) { return static_cast<double>(v); }

const int64_t kBig = (int64_t(1) << 53) + 1;

// --- studies ------------------------------------------------------------------
// Two supports of three sites each by default, so only their site IDs and
// names tell them apart. temp_left is the operator's input on left,
// temp_right its output on right.

using Table = std::map<int64_t, std::pair<double, double>>;
const Table kLeft = {{1, {0, 0}}, {2, {1, 0}}, {3, {0, 1}}};
const Table kRight = {{4, {5, 0}}, {5, {6, 0}}, {6, {5, 1}}};

double temp(int64_t row, int64_t site) {
  return 300 + as_double(row % 1000) + 0.25 * as_double(site);
}

// rows x sites values in C order; no sites gives one value per row.
std::vector<double> values(const std::vector<int64_t>& rows, const std::vector<int64_t>& sites,
                           double (*f)(int64_t, int64_t)) {
  std::vector<double> out;
  for (const int64_t r : rows) {
    if (sites.empty()) out.push_back(f(r, 0));
    for (const int64_t s : sites) out.push_back(f(r, s));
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
  std::vector<int64_t> right = {4, 5, 6};
  const char* left_units = "m";
  bool moved = false;                   // the first site of left moves
  bool with_input = true;
  const char* input_units = "K";
  const char* input_support = "left";   // "": a scalar
  bool with_flux = false;               // a second quantity on left
  bool input_on_axis = false;           // temp_left with a fixed axis of one label
  bool with_axes = false;               // an axis, and quantities on it, beside the ports
  double answer = -1;                   // every value of temp_right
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
  add_support(s.get(), "right", "m", spec.right, kRight, false);
  if (spec.with_input) {
    const std::string on = spec.input_support;
    const std::vector<int64_t> none;
    const std::vector<int64_t>& sites = on.empty() ? none : (on == "left" ? spec.left : spec.right);
    const std::vector<double> v = values(spec.rows, sites, temp);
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
  }
  if (spec.with_flux) {
    add_quantity(s.get(), "flux_left", "W", "left", values(spec.rows, spec.left, temp));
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
    CHECK(gamut_exchange_add_quantity_on_axes(s.get(), "temp_vector", "K", "right", &axis, 1,
                                              vector_right.data(), count(vector_right.size()),
                                              &err) == 0);
  }
  add_quantity(s.get(), "temp_right", "K", "right",
               std::vector<double>(spec.rows.size() * spec.right.size(), spec.answer));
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

std::vector<int64_t> sites_of(const gamut_exchange* s, const char* name) {
  gamut_error err;
  int64_t index = -1, n = 0;
  CHECK(gamut_exchange_find(s, GAMUT_EXCHANGE_SUPPORTS, name, &index, &err) == 0);
  CHECK(gamut_exchange_support(s, index, nullptr, 0, nullptr, 0, &n, &err) == 0);
  std::vector<int64_t> ids(size_of(n));
  CHECK(gamut_exchange_support_sites(s, index, ids.data(), n, nullptr, 0, &err) == 0);
  return ids;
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

// --- models -------------------------------------------------------------------
// w[o, i] = (o + 1) / 2 - i / 4 and bias[o] = 10 (o + 1): exact in binary,
// so a prediction can be checked bit for bit.

std::vector<double> weights_for(int64_t n_out, int64_t n_in) {
  std::vector<double> w;
  for (int64_t o = 0; o < n_out; ++o) {
    for (int64_t i = 0; i < n_in; ++i) w.push_back(0.5 * as_double(o + 1) - 0.25 * as_double(i));
  }
  return w;
}

std::vector<double> bias_for(int64_t n_out) {
  std::vector<double> b;
  for (int64_t o = 0; o < n_out; ++o) b.push_back(10 * as_double(o + 1));
  return b;
}

// y[r, o] = bias[o] + sum over i of w[o, i] x[r, i], left to right.
std::vector<double> predicted(const std::vector<int64_t>& rows, const std::vector<int64_t>& in,
                              const std::vector<double>& w, const std::vector<double>& b) {
  std::vector<double> y;
  for (const int64_t r : rows) {
    for (std::size_t o = 0; o < b.size(); ++o) {
      double sum = b[o];
      for (std::size_t i = 0; i < in.size(); ++i) sum += w[o * in.size() + i] * temp(r, in[i]);
      y.push_back(sum);
    }
  }
  return y;
}

struct ModelArgs {
  const char* input = "temp_left";
  const char* output = "temp_right";
  const char* id = "conduction";
  int64_t revision = 2;
  int64_t n_outputs = 3;
  int64_t n_inputs = 3;
  std::vector<double> weights = weights_for(3, 3);
  std::vector<double> bias = bias_for(3);
};

// What creating a model from `layout` at the new file `name` gives; a
// refusal leaves nothing at the path, a success reports nothing left over.
std::string create_model(const gamut_exchange* layout, const ModelArgs& a, const std::string& name,
                         std::string* where = nullptr) {
  const std::string path = file(name);
  gamut_error err;
  const int status = gamut_exchange_create_model(
      layout, a.input, a.output, a.id, a.revision, a.n_outputs, a.n_inputs, a.weights.data(),
      count(a.weights.size()), a.bias.data(), count(a.bias.size()), path.c_str(), &err);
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

// What evaluating `m` for `rows` of `query` into the new file `name` gives;
// a refusal leaves nothing at the path, a success reports nothing left over.
std::string evaluate(const gamut_exchange_model* m, const gamut_exchange* query,
                     const std::vector<int64_t>& rows, const char* id, int64_t revision,
                     const std::string& name, std::string* where = nullptr) {
  const std::string path = file(name);
  gamut_error err;
  const int status = gamut_exchange_evaluate(m, query, rows.data(), count(rows.size()), id,
                                             revision, path.c_str(), &err);
  if (status == 0) {
    CHECK(err.message[0] == '\0');
  } else {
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

// Writes a whole float64 dataset.
bool overwrite(hid_t f, const char* name, const std::vector<double>& data) {
  const hid_t d = H5Dopen2(f, name, H5P_DEFAULT);
  if (d < 0) return false;
  const bool ok = H5Dwrite(d, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, data.data()) >= 0;
  H5Dclose(d);
  return ok;
}

// --- tests --------------------------------------------------------------------

void test_model_roundtrip() {
  const Study layout = build(Spec());
  const ModelArgs args;
  const std::string path = file("model.nc");
  CHECK(create_model(layout.get(), args, "model.nc") == "ok");
  const Model m = open_model(path);
  if (m == nullptr) return;

  // The operator, the identity and the marking, without evaluating.
  gamut_error err;
  char op[GAMUT_EXCHANGE_NAME_SIZE];
  CHECK(gamut_exchange_model_operator(m.get(), op, sizeof op, &err) == 0);
  CHECK(std::string(op) == "affine/1" && std::string(op) == gamut_exchange_affine_operator());
  CHECK(model_text(m.get(), "file_id") == "conduction");
  CHECK(model_text(m.get(), "marking") == "internal");
  CHECK(model_text(m.get(), "note") == "(absent)");
  int64_t revision = 0, parent = -1;
  int has_parent = -1;
  CHECK(gamut_exchange_model_get_revision(m.get(), &revision, &has_parent, &parent, &err) == 0);
  CHECK(revision == 2 && has_parent == 0);

  // The ports, ordered, each with its support whole.
  const PortInfo in = port_of(m.get(), GAMUT_EXCHANGE_INPUT);
  CHECK(in.quantity == "temp_left" && in.units == "K" && in.support == "left" &&
        in.support_units == "m");
  CHECK(in.sites == std::vector<int64_t>({1, 2, 3}));
  CHECK(in.points == std::vector<double>({0, 0, 1, 0, 0, 1}));
  const PortInfo out = port_of(m.get(), GAMUT_EXCHANGE_OUTPUT);
  CHECK(out.quantity == "temp_right" && out.units == "K" && out.support == "right" &&
        out.support_units == "m");
  CHECK(out.sites == std::vector<int64_t>({4, 5, 6}));
  CHECK(outcome(gamut_exchange_model_port(m.get(), 3, nullptr, 0, nullptr, 0, nullptr, 0, nullptr,
                                          0, nullptr, &err), err) == "error");

  std::vector<double> w(9), b(3);
  CHECK(gamut_exchange_model_coefficients(m.get(), w.data(), 9, b.data(), 3, &err) == 0);
  CHECK(w == args.weights && b == args.bias);
  CHECK(outcome(gamut_exchange_model_coefficients(m.get(), w.data(), 8, nullptr, 0, &err), err) ==
        "error");

  // In the file: no rows, exact float64 weights [right, left].
  const hid_t f = H5Fopen(path.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT);
  CHECK(f >= 0);
  if (f >= 0) {
    CHECK(H5Lexists(f, "row", H5P_DEFAULT) == 0);
    CHECK(H5Aexists_by_name(f, "/", "gamut_content", H5P_DEFAULT) > 0);
    const hid_t d = H5Dopen2(f, "gamut_weights", H5P_DEFAULT);
    const hid_t type = d >= 0 ? H5Dget_type(d) : -1;
    CHECK(type >= 0 && H5Tequal(type, H5T_IEEE_F64LE) > 0);
    if (type >= 0) H5Tclose(type);
    if (d >= 0) H5Dclose(d);
    H5Fclose(f);
  }

  // A model is not a study, nor a study a model.
  std::string where;
  CHECK(opened_study(path, &where) == "M1");
  const std::string layout_path = written(Spec(), "layout.nc");
  CHECK(opened_model(layout_path, &where) == "M1");

  // Not square: two output sites, three input sites, [2, 3]. The extents
  // the other way round are refused before the arrays are read.
  Spec narrow;
  narrow.right = {4, 5};
  const Study narrow_layout = build(narrow);
  ModelArgs wide;
  wide.n_outputs = 2;
  wide.weights = weights_for(2, 3);
  wide.bias = bias_for(2);
  CHECK(create_model(narrow_layout.get(), wide, "narrow.nc") == "ok");
  const Model n = open_model(file("narrow.nc"));
  if (n != nullptr) {
    CHECK(port_of(n.get(), GAMUT_EXCHANGE_OUTPUT).sites == std::vector<int64_t>({4, 5}));
    std::vector<double> nw(6);
    CHECK(gamut_exchange_model_coefficients(n.get(), nw.data(), 6, nullptr, 0, &err) == 0);
    CHECK(nw == wide.weights);
  }
  wide.n_outputs = 3;
  wide.n_inputs = 2;
  CHECK(create_model(narrow_layout.get(), wide, "transposed.nc", &where) == "M4");
  CHECK(where == "operator/weights");

  // An unmarked layout gives an unmarked model.
  Spec unmarked;
  unmarked.marking = nullptr;
  CHECK(create_model(build(unmarked).get(), args, "unmarked.nc") == "ok");
  const Model u = open_model(file("unmarked.nc"));
  if (u != nullptr) CHECK(model_text(u.get(), "marking") == "(absent)");
}

void test_model_refusals() {
  const Study layout = build(Spec());
  std::string where;

  // M3: the ports, two node quantities on two distinct supports.
  ModelArgs a;
  a.output = "temp_left";
  CHECK(create_model(layout.get(), a, "same_quantity.nc", &where) == "M3");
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

  // M4: the counts against the stated extents.
  a = ModelArgs();
  a.weights.pop_back();
  CHECK(create_model(layout.get(), a, "short_weights.nc", &where) == "M4");
  a = ModelArgs();
  a.bias.pop_back();
  CHECK(create_model(layout.get(), a, "short_bias.nc") == "M4");
  a = ModelArgs();
  a.n_inputs = -3;
  CHECK(create_model(layout.get(), a, "negative.nc") == "M4");

  // X8: every number finite and not the fill value.
  a = ModelArgs();
  a.weights[4] = std::numeric_limits<double>::quiet_NaN();
  CHECK(create_model(layout.get(), a, "nan_weight.nc", &where) == "X8");
  CHECK(where == "operator/weights");
  a = ModelArgs();
  a.bias[1] = 9.969209968386869e+36;
  CHECK(create_model(layout.get(), a, "fill_bias.nc", &where) == "X8");
  CHECK(where == "operator/bias");

  // X10: the identity.
  a = ModelArgs();
  a.id = nullptr;
  CHECK(create_model(layout.get(), a, "no_id.nc") == "X10");
  a.id = "";
  CHECK(create_model(layout.get(), a, "empty_id.nc") == "X10");
  a = ModelArgs();
  a.revision = 0;
  CHECK(create_model(layout.get(), a, "revision_zero.nc") == "X10");

  // X11: more weights than the draft takes, refused before the array is
  // read: the extents match supports of 2^15 and 2^14 sites with no rows.
  Spec large;
  large.rows = {};
  large.left.clear();
  large.right.clear();
  for (int64_t k = 0; k < (int64_t(1) << 14); ++k) large.left.push_back(1000 + k);
  for (int64_t k = 0; k < (int64_t(1) << 15); ++k) large.right.push_back(100000 + k);
  {
    const Study big = build(large);
    const std::vector<double> one(1, 0.0);
    const std::vector<double> bias(size_of(int64_t(1) << 15), 0.0);
    gamut_error err;
    const std::string path = file("too_many_weights.nc");
    CHECK(outcome(gamut_exchange_create_model(big.get(), "temp_left", "temp_right", "big", 1,
                                              int64_t(1) << 15, int64_t(1) << 14, one.data(),
                                              int64_t(1) << 29, bias.data(), count(bias.size()),
                                              path.c_str(), &err), err) == "X11");
    CHECK(!exists(path));
  }

  // An existing file is never replaced; NULL is refused.
  {
    const std::string path = file("taken_model.nc");
    std::ofstream(path) << "keep";
    gamut_error err;
    const ModelArgs good;
    CHECK(outcome(gamut_exchange_create_model(layout.get(), good.input, good.output, good.id,
                                              good.revision, 3, 3, good.weights.data(), 9,
                                              good.bias.data(), 3, path.c_str(), &err), err) ==
          "error");
    std::ifstream in(path);
    CHECK(std::string(std::istreambuf_iterator<char>(in), {}) == "keep");
    CHECK(create_model(nullptr, good, "null_layout.nc") == "error");
  }
}

void test_model_file_rules() {
  const Study layout = build(Spec());
  const std::string good = file("model_source.nc");
  CHECK(create_model(layout.get(), ModelArgs(), "model_source.nc") == "ok");
  std::string where;
  CHECK(opened_model(broken(good, "model_copy.nc", [](hid_t) { return true; })) == "ok");

  // X6: the two supports have three sites each; the weights' axes swapped
  // between their scales keep every length and are refused by identity.
  CHECK(opened_model(broken(good, "swapped_axes.nc",
                            [](hid_t f) {
                              return reattach(f, "gamut_weights", "right", "left", 0) &&
                                     reattach(f, "gamut_weights", "left", "right", 1);
                            }),
                     &where) == "X6");
  CHECK(where == "operator/weights");
  // The ports' supports swapped instead, the axes left: the same refusal.
  CHECK(opened_model(broken(good, "swapped_ports.nc",
                            [](hid_t f) {
                              return text_attr(f, "gamut_weights", "gamut_input_support",
                                               "right") &&
                                     text_attr(f, "gamut_weights", "gamut_output_support",
                                               "left");
                            }),
                     &where) == "X6");
  CHECK(opened_model(broken(good, "bias_on_left.nc",
                            [](hid_t f) { return reattach(f, "gamut_bias", "right", "left", 0); }),
                     &where) == "X6");
  CHECK(where == "operator/bias");

  // M2: another operator version is refused by name.
  CHECK(opened_model(broken(good, "affine_2.nc",
                            [](hid_t f) {
                              return text_attr(f, "gamut_weights", "gamut_operator", "affine/2");
                            }),
                     &where) == "M2");
  CHECK(where == "operator");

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
  CHECK(opened_model(broken(good, "anonymous.nc",
                            [](hid_t f) {
                              return drop_attr(f, "/", "revision") && drop_attr(f, "/", "file_id");
                            }),
                     &where) == "M5");

  // X8: a stored weight that is not finite.
  std::vector<double> nan_weights = weights_for(3, 3);
  nan_weights[2] = std::numeric_limits<double>::infinity();
  CHECK(opened_model(broken(good, "inf_weight.nc",
                            [&](hid_t f) { return overwrite(f, "gamut_weights", nan_weights); }),
                     &where) == "X8");
}

// The query: rows 10, 11, 12 and 2^53 + 1, with temp_right present and
// wrong, so a prediction that read it would show.
void test_evaluate() {
  const Study layout = build(Spec());
  const ModelArgs args;
  CHECK(create_model(layout.get(), args, "eval_model.nc") == "ok");
  const Model m = open_model(file("eval_model.nc"));
  const Study query = open_study(written(query_spec(), "query.nc"));
  if (m == nullptr || query == nullptr) return;

  const std::vector<int64_t> rows = {12, 10, kBig};
  CHECK(evaluate(m.get(), query.get(), rows, "forecast", 1, "result.nc") == "ok");
  const Study result = open_study(file("result.nc"));
  if (result == nullptr) return;

  // A new study: its own identity, the shared marking, the rows asked for in
  // their order, both supports, the inputs given and the output computed.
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
  CHECK(sites_of(result.get(), "left") == std::vector<int64_t>({1, 2, 3}));
  CHECK(sites_of(result.get(), "right") == std::vector<int64_t>({4, 5, 6}));
  CHECK(members(result.get(), GAMUT_EXCHANGE_QUANTITIES) == 2);
  CHECK(members(result.get(), GAMUT_EXCHANGE_CORRESPONDENCES) == 0);
  CHECK(values_of(result.get(), "temp_left") == values(rows, {1, 2, 3}, temp));
  CHECK(values_of(result.get(), "temp_right") ==
        predicted(rows, {1, 2, 3}, args.weights, args.bias));

  // The attribution, as declared.
  int present = -1;
  char op[GAMUT_EXCHANGE_NAME_SIZE], model_id[GAMUT_EXCHANGE_NAME_SIZE];
  char query_id[GAMUT_EXCHANGE_NAME_SIZE], input[GAMUT_EXCHANGE_NAME_SIZE];
  char output[GAMUT_EXCHANGE_NAME_SIZE];
  int64_t model_revision = 0, query_revision = 0;
  CHECK(gamut_exchange_get_attribution(result.get(), &present, op, sizeof op, model_id,
                                       sizeof model_id, &model_revision, query_id,
                                       sizeof query_id, &query_revision, input, sizeof input,
                                       output, sizeof output, &err) == 0);
  CHECK(present == 1);
  CHECK(std::string(op) == "affine/1");
  CHECK(std::string(model_id) == "conduction" && model_revision == 2);
  CHECK(std::string(query_id) == "observed" && query_revision == 4);
  CHECK(std::string(input) == "temp_left" && std::string(output) == "temp_right");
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
  CHECK(outcome(gamut_exchange_set_revision(result.get(), 5, 0, 0, &err), err) == "P7");
  CHECK(outcome(gamut_exchange_set_rows(result.get(), &id, 1, &err), err) == "P7");
  CHECK(outcome(gamut_exchange_add_support(result.get(), "more", "m", &id, 1, v, 2, &err), err) ==
        "P7");
  CHECK(text_of(result.get(), "file_id") == "forecast");
  {
    const std::string path = file("revised_result.nc");
    CHECK(outcome(gamut_exchange_create_revision(result.get(), query.get(), 2, path.c_str(),
                                                 nullptr, &err), err) == "P7");
    CHECK(outcome(gamut_exchange_create_revision(query.get(), result.get(), 5, path.c_str(),
                                                 nullptr, &err), err) == "P7");
    CHECK(!exists(path));
  }
  CHECK(gamut_exchange_create(result.get(), file("result_copy.nc").c_str(), &err) == 0);
  const Study copy = open_study(file("result_copy.nc"));
  if (copy != nullptr) {
    CHECK(gamut_exchange_get_attribution(copy.get(), &present, nullptr, 0, nullptr, 0, nullptr,
                                         nullptr, 0, nullptr, nullptr, 0, nullptr, 0, &err) == 0);
    CHECK(present == 1);
  }

  // A query built in memory gives the same prediction; one row alone too.
  const Study built = build(query_spec());
  CHECK(evaluate(m.get(), built.get(), rows, "forecast", 1, "from_memory.nc") == "ok");
  const Study again = open_study(file("from_memory.nc"));
  if (again != nullptr) {
    CHECK(values_of(again.get(), "temp_right") == values_of(result.get(), "temp_right"));
  }
  CHECK(evaluate(m.get(), built.get(), {kBig}, "single", 1, "single.nc") == "ok");

  // Not square: [2, 3] from left to a right of two sites.
  Spec narrow;
  narrow.right = {4, 5};
  ModelArgs wide;
  wide.n_outputs = 2;
  wide.weights = weights_for(2, 3);
  wide.bias = bias_for(2);
  CHECK(create_model(build(narrow).get(), wide, "eval_narrow.nc") == "ok");
  const Model n = open_model(file("eval_narrow.nc"));
  if (n != nullptr) {
    CHECK(evaluate(n.get(), query.get(), {11, 10}, "narrow_forecast", 1, "narrow_result.nc") ==
          "ok");
    const Study r = open_study(file("narrow_result.nc"));
    if (r != nullptr) {
      CHECK(sites_of(r.get(), "right") == std::vector<int64_t>({4, 5}));
      CHECK(values_of(r.get(), "temp_right") ==
            predicted({11, 10}, {1, 2, 3}, wide.weights, wide.bias));
    }
  }

  // A tampered attribution: partial, or not fitting its study.
  const std::string source = file("result.nc");
  std::string where;
  CHECK(opened_study(broken(source, "partial_attribution.nc",
                            [](hid_t f) { return drop_attr(f, "/", "gamut_query_id"); }),
                     &where) == "X2");
  CHECK(where == "attribution");
  CHECK(opened_study(broken(source, "input_is_output.nc",
                            [](hid_t f) { return text_attr(f, "/", "gamut_input", "temp_right"); }),
                     &where) == "P7");
  CHECK(opened_study(broken(source, "own_model.nc",
                            [](hid_t f) { return text_attr(f, "/", "gamut_model_id", "forecast"); }),
                     &where) == "P5");
}

void test_evaluate_refusals() {
  const Study layout = build(Spec());
  CHECK(create_model(layout.get(), ModelArgs(), "refusal_model.nc") == "ok");
  const Model m = open_model(file("refusal_model.nc"));
  const Study query = build(query_spec());
  if (m == nullptr) return;
  std::string where;
  const auto with = [&](const Spec& spec, const std::string& name, std::string* at = nullptr) {
    return evaluate(m.get(), build(spec).get(), {10, 11}, "forecast", 1, name, at);
  };

  // P3: exactly the rows asked for, each a row of the query, once.
  CHECK(evaluate(m.get(), query.get(), {10, 99}, "forecast", 1, "missing_row.nc", &where) ==
        "P3");
  CHECK(where == "row");
  CHECK(evaluate(m.get(), query.get(), {10, 12, 10}, "forecast", 1, "repeated_row.nc") == "P3");
  CHECK(evaluate(m.get(), query.get(), {}, "forecast", 1, "no_rows.nc") == "P3");
  CHECK(evaluate(m.get(), query.get(), {-1}, "forecast", 1, "negative_row.nc") == "P3");

  // P2: the input support by name, units, site IDs in order and points; the
  // input quantity by name, association, support and units.
  Spec s = query_spec();
  s.input_units = "W";
  CHECK(with(s, "input_units.nc", &where) == "P2");
  CHECK(where == "quantity/temp_left");
  s = query_spec();
  s.left_units = "mm";
  CHECK(with(s, "support_units.nc", &where) == "P2");
  CHECK(where == "support/left");
  s = query_spec();
  s.left = {1, 2, 7};
  CHECK(with(s, "changed_sites.nc", &where) == "P2");
  CHECK(where == "support/left");
  s.left = {3, 1, 2};
  CHECK(with(s, "reordered_sites.nc", &where) == "P2");
  CHECK(where == "support/left");
  s = query_spec();
  s.moved = true;
  CHECK(with(s, "moved_site.nc", &where) == "P2");
  s = query_spec();
  s.with_input = false;
  CHECK(with(s, "no_input.nc", &where) == "P2");
  CHECK(where == "quantity/temp_left");
  s = query_spec();
  s.input_support = "";
  CHECK(with(s, "scalar_input.nc") == "P2");
  // On right, a support of the same size: not the input's.
  s.input_support = "right";
  CHECK(with(s, "input_elsewhere.nc", &where) == "P2");
  CHECK(where == "quantity/temp_left");
  s = query_spec();
  s.with_left = false;
  s.with_input = false;
  CHECK(with(s, "no_left.nc", &where) == "P2");
  CHECK(where == "support/left");

  // P1: the query is identified; P4: the markings agree.
  s = query_spec();
  s.file_id = nullptr;
  s.revision = 0;
  CHECK(with(s, "anonymous_query.nc", &where) == "P1");
  s = query_spec();
  s.revision = 0;
  CHECK(with(s, "unrevised_query.nc") == "P1");
  s = query_spec();
  s.marking = "restricted";
  CHECK(with(s, "other_marking.nc", &where) == "P4");
  CHECK(where == "marking");
  s.marking = nullptr;
  CHECK(with(s, "unmarked_query.nc") == "P4");
  {
    Spec bare;
    bare.marking = nullptr;
    CHECK(create_model(build(bare).get(), ModelArgs(), "unmarked_model.nc") == "ok");
    const Model u = open_model(file("unmarked_model.nc"));
    if (u != nullptr) {
      CHECK(evaluate(u.get(), build(s).get(), {10}, "forecast", 1, "both_unmarked.nc") == "ok");
      CHECK(evaluate(u.get(), query.get(), {10}, "forecast", 1, "marked_query.nc") == "P4");
    }
  }

  // P5 and X10: a new, valid identity.
  CHECK(evaluate(m.get(), query.get(), {10}, "observed", 1, "query_id.nc", &where) == "P5");
  CHECK(where == "file_id");
  CHECK(evaluate(m.get(), query.get(), {10}, "conduction", 3, "model_id.nc") == "P5");
  CHECK(evaluate(m.get(), query.get(), {10}, "", 1, "empty_id.nc") == "X10");
  CHECK(evaluate(m.get(), query.get(), {10}, nullptr, 1, "null_id.nc") == "X10");
  CHECK(evaluate(m.get(), query.get(), {10}, "forecast", 0, "revision_zero.nc") == "X10");

  // P6: arithmetic that leaves the finite numbers.
  {
    ModelArgs huge;
    huge.weights = std::vector<double>(9, 1e308);
    CHECK(create_model(layout.get(), huge, "huge_model.nc") == "ok");
    const Model h = open_model(file("huge_model.nc"));
    if (h != nullptr) {
      CHECK(evaluate(h.get(), query.get(), {10}, "forecast", 1, "overflow.nc", &where) == "P6");
      CHECK(where == "quantity/temp_right");
    }
  }

  // An existing file is never replaced; NULL is refused.
  {
    const std::string path = file("taken_result.nc");
    std::ofstream(path) << "keep";
    gamut_error err;
    const int64_t row = 10;
    CHECK(outcome(gamut_exchange_evaluate(m.get(), query.get(), &row, 1, "forecast", 1,
                                          path.c_str(), &err), err) == "error");
    std::ifstream in(path);
    CHECK(std::string(std::istreambuf_iterator<char>(in), {}) == "keep");
    CHECK(evaluate(nullptr, query.get(), {10}, "forecast", 1, "null_model.nc") == "error");
    CHECK(evaluate(m.get(), nullptr, {10}, "forecast", 1, "null_query.nc") == "error");
  }
}

// A file_id and revision name one artifact, so the model and the query of a
// prediction are two pairs (P1). The same declared file_id at another
// revision is another artifact and evaluates.
void test_distinct_sources() {
  const Study layout = build(Spec());
  ModelArgs args;
  args.id = "example";
  args.revision = 5;
  CHECK(create_model(layout.get(), args, "example_model.nc") == "ok");
  const Model m = open_model(file("example_model.nc"));
  if (m == nullptr) return;
  std::string where;

  // Control: the model's file_id at revision 6.
  Spec s = query_spec();
  s.file_id = "example";
  s.revision = 6;
  CHECK(evaluate(m.get(), build(s).get(), {10, 11}, "forecast", 1, "other_revision.nc") == "ok");
  const Study result = open_study(file("other_revision.nc"));
  if (result != nullptr) {
    gamut_error err;
    int present = 0;
    char model_id[GAMUT_EXCHANGE_NAME_SIZE], query_id[GAMUT_EXCHANGE_NAME_SIZE];
    int64_t model_revision = 0, query_revision = 0;
    CHECK(gamut_exchange_get_attribution(result.get(), &present, nullptr, 0, model_id,
                                         sizeof model_id, &model_revision, query_id,
                                         sizeof query_id, &query_revision, nullptr, 0, nullptr, 0,
                                         &err) == 0);
    CHECK(present == 1);
    CHECK(std::string(model_id) == "example" && model_revision == 5);
    CHECK(std::string(query_id) == "example" && query_revision == 6);
  }

  // The model's own pair: refused before evaluation, nothing at the path.
  s.revision = 5;
  CHECK(evaluate(m.get(), build(s).get(), {10, 11}, "forecast", 1, "same_pair.nc", &where) ==
        "P1");
  CHECK(where == "file_id");

  // A received prediction whose attribution names that pair is refused.
  const std::string source = file("other_revision.nc");
  CHECK(opened_study(broken(source, "same_pair_attribution.nc",
                            [](hid_t f) { return int_attr(f, "/", "gamut_query_revision", 5); }),
                     &where) == "P1");
  CHECK(where == "attribution");
  CHECK(opened_study(broken(source, "renamed_query.nc",
                            [](hid_t f) {
                              return text_attr(f, "/", "gamut_query_id", "observed") &&
                                     int_attr(f, "/", "gamut_query_revision", 5);
                            })) == "ok");
}

// affine/1 maps one value per row and site: a port with a fixed axis is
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
  vector_output.output = "temp_vector";
  CHECK(create_model(layout.get(), vector_output, "output_on_axis.nc", &where) == "M3");
  CHECK(where == "operator/output");
  CHECK(create_model(layout.get(), ModelArgs(), "beside_axes.nc") == "ok");
  const Model m = open_model(file("beside_axes.nc"));
  if (m == nullptr) return;

  Spec q = query_spec();
  q.input_on_axis = true;
  CHECK(evaluate(m.get(), build(q).get(), {10, 11}, "forecast", 1, "query_on_axis.nc", &where) ==
        "P2");
  CHECK(where == "quantity/temp_left");
  q = query_spec();
  q.with_axes = true;
  CHECK(evaluate(m.get(), build(q).get(), {10, 11}, "forecast", 1, "query_with_axes.nc") == "ok");
  const Study result = open_study(file("query_with_axes.nc"));
  if (result == nullptr) return;
  const ModelArgs args;
  CHECK(members(result.get(), GAMUT_EXCHANGE_AXES) == 0);
  CHECK(values_of(result.get(), "temp_right") ==
        predicted({10, 11}, {1, 2, 3}, args.weights, args.bias));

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
  test_model_roundtrip();
  test_model_refusals();
  test_model_file_rules();
  test_evaluate();
  test_evaluate_refusals();
  test_distinct_sources();
  test_fixed_axes();
  test_nothing_staged();
  std::printf("exchange_model_tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
