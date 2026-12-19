// The gamut-draft/2 exchange slice through its C interface: a fixture study
// round-trips exactly, and studies and files that break the draft are
// refused with the rule experimental/exchange/SPEC.md gives. Files are
// broken with plain HDF5 calls on copies of the fixture's file.
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <hdf5.h>
#include <hdf5_hl.h>

#include "capi_common.hpp"
#include "gamut/exchange.h"
#include "scratch_dir.hpp"

namespace {

// netCDF's default fill values (netcdf.h NC_FILL_INT64, NC_FILL_DOUBLE),
// which netCDF tools read as missing.
const int64_t kNcFillInt64 = -9223372036854775806LL;
const double kNcFillDouble = 9.9692099683868690e+36;
// The longest note or marking (SPEC.md section 2.3).
const std::size_t kMaxText = 65496;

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

Study adopt(gamut_exchange* s) { return Study(s, gamut_exchange_release); }

// "ok" for a call that succeeded; otherwise the rule of its refusal, or
// "error" when no rule covers the failure (a wrong argument).
std::string outcome(int status, const gamut_error& err) {
  if (status == 0) return "ok";
  return err.rule[0] == '\0' ? std::string("error") : std::string(err.rule);
}

// This run's own directory, set by main.
const gamut_test::ScratchDir* g_dir = nullptr;

std::string file(const std::string& name) { return g_dir->file(name); }

// --- the fixture ----------------------------------------------------------
// Three rows, two of them 2^53 and 2^53 + 1: one apart as integers, the
// same number as doubles. Two supports of four sites each, sharing the site
// IDs 12 and 13 at different points; a correspondence pairs sites by
// explicit IDs, not by equal ones.

const int64_t kTwo53 = int64_t(1) << 53;
const std::vector<int64_t> kRows = {kTwo53 + 1, kTwo53, 3};
const std::vector<int64_t> kSitesA = {10, 11, 12, 13};
const std::vector<double> kPointsA = {0, 0, 1, 0, 1, 1, 0, 1};
const std::vector<int64_t> kSitesB = {12, 13, 14, 15};
const std::vector<double> kPointsB = {0.5, 0.5, 2, 0, 2, 2, 0, 2};
const std::vector<int64_t> kFrom = {12, 13};
const std::vector<int64_t> kTo = {14, 15};
const char kNote[] = "two supports, three scalars";

struct QuantitySpec {
  const char* name;
  const char* units;
  const char* support;
  std::vector<double> values;
};

const std::vector<QuantitySpec> kQuantities = {
    {"scalar_a", "N", "", {1.5, -2.25, 1e300}},
    {"scalar_b", "Pa", "", {101325.0, 0.0, -0.5}},
    {"scalar_c", "1", "", {0.1, 0.2, 0.3}},
    {"field_a", "K", "support_a",
     {300, 301, 302, 303, 310, 311, 312, 313, 320, 321, 322, 323}},
};

int64_t count(std::size_t n) { return static_cast<int64_t>(n); }

Study fixture() {
  gamut_error err;
  gamut_exchange* raw = nullptr;
  CHECK(gamut_exchange_new(&raw, &err) == 0);
  Study s = adopt(raw);
  CHECK(gamut_exchange_set_text(s.get(), "file_id", "fixture-study", &err) == 0);
  CHECK(gamut_exchange_set_revision(s.get(), 2, 1, 1, &err) == 0);
  CHECK(gamut_exchange_set_text(s.get(), "note", kNote, &err) == 0);
  CHECK(gamut_exchange_set_text(s.get(), "marking", "public", &err) == 0);
  CHECK(gamut_exchange_set_rows(s.get(), kRows.data(), count(kRows.size()), &err) == 0);
  CHECK(gamut_exchange_add_support(s.get(), "support_a", "m", kSitesA.data(),
                                   count(kSitesA.size()), kPointsA.data(),
                                   count(kPointsA.size()), &err) == 0);
  CHECK(gamut_exchange_add_support(s.get(), "support_b", "m", kSitesB.data(),
                                   count(kSitesB.size()), kPointsB.data(),
                                   count(kPointsB.size()), &err) == 0);
  for (const QuantitySpec& q : kQuantities) {
    CHECK(gamut_exchange_add_quantity(s.get(), q.name, q.units, q.support, q.values.data(),
                                      count(q.values.size()), &err) == 0);
  }
  CHECK(gamut_exchange_add_correspondence(s.get(), "a_to_b", "support_a", "support_b",
                                          kFrom.data(), kTo.data(), count(kFrom.size()),
                                          &err) == 0);
  return s;
}

void check_support(const gamut_exchange* s, const char* name, const char* units,
                   const std::vector<int64_t>& sites, const std::vector<double>& points) {
  gamut_error err;
  int64_t index = -1;
  CHECK(gamut_exchange_find(s, GAMUT_EXCHANGE_SUPPORTS, name, &index, &err) == 0);
  char got_name[GAMUT_EXCHANGE_NAME_SIZE];
  char got_units[GAMUT_EXCHANGE_NAME_SIZE];
  int64_t n_sites = -1;
  CHECK(gamut_exchange_support(s, index, got_name, sizeof got_name, got_units, sizeof got_units,
                               &n_sites, &err) == 0);
  CHECK(std::string(got_name) == name && std::string(got_units) == units);
  CHECK(n_sites == count(sites.size()));
  std::vector<int64_t> got_sites(sites.size());
  std::vector<double> got_points(points.size());
  CHECK(gamut_exchange_support_sites(s, index, got_sites.data(), count(got_sites.size()),
                                     got_points.data(), count(got_points.size()), &err) == 0);
  CHECK(got_sites == sites);
  CHECK(got_points == points);
}

void check_quantity(const gamut_exchange* s, const QuantitySpec& q) {
  gamut_error err;
  int64_t index = -1;
  CHECK(gamut_exchange_find(s, GAMUT_EXCHANGE_QUANTITIES, q.name, &index, &err) == 0);
  char units[GAMUT_EXCHANGE_NAME_SIZE];
  char support[GAMUT_EXCHANGE_NAME_SIZE];
  int64_t n = -1;
  CHECK(gamut_exchange_quantity(s, index, nullptr, 0, units, sizeof units, support,
                                sizeof support, &n, &err) == 0);
  CHECK(std::string(units) == q.units && std::string(support) == q.support);
  CHECK(n == count(q.values.size()));
  std::vector<double> values(q.values.size());
  CHECK(gamut_exchange_quantity_values(s, index, values.data(), count(values.size()), &err) == 0);
  CHECK(values == q.values);
}

void check_fixture(const gamut_exchange* s) {
  gamut_error err;
  int64_t n = -1;
  CHECK(gamut_exchange_rows(s, nullptr, 0, &n, &err) == 0 && n == 3);
  std::vector<int64_t> rows(3);
  CHECK(gamut_exchange_rows(s, rows.data(), count(rows.size()), &n, &err) == 0);
  CHECK(rows == kRows);
  CHECK(rows[0] - rows[1] == 1);
  CHECK(static_cast<double>(rows[0]) == static_cast<double>(rows[1]));

  CHECK(gamut_exchange_count(s, GAMUT_EXCHANGE_SUPPORTS, &n, &err) == 0 && n == 2);
  CHECK(gamut_exchange_count(s, GAMUT_EXCHANGE_QUANTITIES, &n, &err) == 0 && n == 4);
  CHECK(gamut_exchange_count(s, GAMUT_EXCHANGE_CORRESPONDENCES, &n, &err) == 0 && n == 1);
  check_support(s, "support_a", "m", kSitesA, kPointsA);
  check_support(s, "support_b", "m", kSitesB, kPointsB);
  for (const QuantitySpec& q : kQuantities) check_quantity(s, q);

  int64_t index = -1;
  CHECK(gamut_exchange_find(s, GAMUT_EXCHANGE_CORRESPONDENCES, "a_to_b", &index, &err) == 0);
  char from[GAMUT_EXCHANGE_NAME_SIZE];
  char to[GAMUT_EXCHANGE_NAME_SIZE];
  CHECK(gamut_exchange_correspondence(s, index, nullptr, 0, from, sizeof from, to, sizeof to, &n,
                                      &err) == 0);
  CHECK(std::string(from) == "support_a" && std::string(to) == "support_b" && n == 2);
  std::vector<int64_t> got_from(2), got_to(2);
  CHECK(gamut_exchange_correspondence_pairs(s, index, got_from.data(), got_to.data(), 2, &err) ==
        0);
  CHECK(got_from == kFrom && got_to == kTo);

  char text[GAMUT_EXCHANGE_TEXT_SIZE];
  std::size_t length = 0;
  int present = 0;
  CHECK(gamut_exchange_get_text(s, "file_id", text, sizeof text, &length, &present, &err) == 0);
  CHECK(present == 1 && std::string(text) == "fixture-study");
  CHECK(gamut_exchange_get_text(s, "note", text, sizeof text, &length, &present, &err) == 0);
  CHECK(present == 1 && length == std::strlen(kNote) && std::string(text) == kNote);
  CHECK(gamut_exchange_get_text(s, "marking", text, sizeof text, &length, &present, &err) == 0);
  CHECK(present == 1 && std::string(text) == "public");
  int has_revision = 0, has_parent = 0;
  int64_t revision = 0, parent = 0;
  CHECK(gamut_exchange_get_revision(s, &has_revision, &revision, &has_parent, &parent, &err) ==
        0);
  CHECK(has_revision == 1 && revision == 2 && has_parent == 1 && parent == 1);
}

// --- tests ------------------------------------------------------------------

void test_roundtrip() {
  CHECK(std::string(gamut_exchange_format()) == "gamut-draft/2");
  Study s = fixture();
  check_fixture(s.get());

  gamut_error err;
  const std::string path = file("fixture.nc");
  CHECK(gamut_exchange_create(s.get(), path.c_str(), &err) == 0);
  CHECK(err.message[0] == '\0');   // nothing left over to report
  gamut_exchange* raw = nullptr;
  CHECK(gamut_exchange_open(path.c_str(), &raw, &err) == 0);
  Study read = adopt(raw);
  if (read == nullptr) return;
  check_fixture(read.get());

  // Read back, the collections come in byte order of their names.
  char name[GAMUT_EXCHANGE_NAME_SIZE];
  CHECK(gamut_exchange_quantity(read.get(), 0, name, sizeof name, nullptr, 0, nullptr, 0,
                                nullptr, &err) == 0);
  CHECK(std::string(name) == "field_a");

  // An existing file is never replaced.
  CHECK(outcome(gamut_exchange_create(s.get(), path.c_str(), &err), err) == "error");
  raw = nullptr;
  CHECK(gamut_exchange_open(path.c_str(), &raw, &err) == 0);
  gamut_exchange_release(raw);

  // A study read from a file writes again, the same.
  const std::string again = file("fixture_again.nc");
  CHECK(gamut_exchange_create(read.get(), again.c_str(), &err) == 0);
  raw = nullptr;
  CHECK(gamut_exchange_open(again.c_str(), &raw, &err) == 0);
  Study reread = adopt(raw);
  if (reread != nullptr) check_fixture(reread.get());

  // An empty study is a study.
  raw = nullptr;
  CHECK(gamut_exchange_new(&raw, &err) == 0);
  Study empty = adopt(raw);
  const std::string empty_path = file("empty.nc");
  CHECK(gamut_exchange_create(empty.get(), empty_path.c_str(), &err) == 0);
  raw = nullptr;
  CHECK(gamut_exchange_open(empty_path.c_str(), &raw, &err) == 0);
  Study empty_read = adopt(raw);
  int64_t n = -1;
  CHECK(gamut_exchange_rows(empty_read.get(), nullptr, 0, &n, &err) == 0 && n == 0);
}

void test_buffers() {
  Study s = fixture();
  gamut_error err;
  int64_t n = -1;

  // Outputs that do not fit fail; nothing is truncated.
  char small[4];
  CHECK(outcome(gamut_exchange_support(s.get(), 0, small, sizeof small, nullptr, 0, nullptr,
                                       &err), err) == "error");
  std::vector<int64_t> two(2);
  CHECK(outcome(gamut_exchange_rows(s.get(), two.data(), 2, &n, &err), err) == "error");
  char tiny[3];
  std::size_t length = 0;
  int present = 0;
  CHECK(gamut_exchange_get_text(s.get(), "note", nullptr, 0, &length, &present, &err) == 0);
  CHECK(present == 1 && length == std::strlen(kNote));
  CHECK(outcome(gamut_exchange_get_text(s.get(), "note", tiny, sizeof tiny, &length, &present,
                                        &err), err) == "error");
  CHECK(outcome(gamut_exchange_get_text(s.get(), "author", nullptr, 0, &length, &present, &err),
                err) == "error");

  // Indices, handles and collections are checked.
  CHECK(outcome(gamut_exchange_quantity_values(s.get(), 4, nullptr, 0, &err), err) == "error");
  CHECK(outcome(gamut_exchange_quantity_values(s.get(), -1, nullptr, 0, &err), err) == "error");
  CHECK(outcome(gamut_exchange_count(nullptr, GAMUT_EXCHANGE_SUPPORTS, &n, &err), err) ==
        "error");
  CHECK(outcome(gamut_exchange_count(s.get(), 42, &n, &err), err) == "error");
  CHECK(outcome(gamut_exchange_find(s.get(), GAMUT_EXCHANGE_SUPPORTS, "support_c", &n, &err),
                err) == "error");
  CHECK(gamut_exchange_count(s.get(), 42, &n, nullptr) != 0);

  // Counts are checked before an input is read: the single ID given here
  // is never read past.
  const int64_t one = 1;
  const double xy[2] = {0, 0};
  CHECK(outcome(gamut_exchange_add_support(s.get(), "huge", "m", &one, int64_t(1) << 40, xy, 2,
                                           &err), err) == "X11");
  CHECK(outcome(gamut_exchange_add_support(s.get(), "negative", "m", &one, -1, xy, 2, &err),
                err) == "error");
  CHECK(outcome(gamut_exchange_add_quantity(s.get(), "nulls", "N", nullptr, nullptr, 3, &err),
                err) == "error");

  // A refused call leaves the study as it was.
  CHECK(gamut_exchange_count(s.get(), GAMUT_EXCHANGE_SUPPORTS, &n, &err) == 0 && n == 2);
  CHECK(gamut_exchange_count(s.get(), GAMUT_EXCHANGE_QUANTITIES, &n, &err) == 0 && n == 4);
}

void test_study_rules() {
  Study s = fixture();
  gamut_error err;
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const double inf = std::numeric_limits<double>::infinity();
  const auto scalar = [&](const char* name, const char* units, std::vector<double> values) {
    return outcome(gamut_exchange_add_quantity(s.get(), name, units, nullptr, values.data(),
                                               count(values.size()), &err), err);
  };
  const auto node = [&](const char* support, std::vector<double> values) {
    return outcome(gamut_exchange_add_quantity(s.get(), "node_q", "K", support, values.data(),
                                               count(values.size()), &err), err);
  };
  const auto support = [&](std::vector<int64_t> ids, std::vector<double> points) {
    return outcome(gamut_exchange_add_support(s.get(), "support_q", "m", ids.data(),
                                              count(ids.size()), points.data(),
                                              count(points.size()), &err), err);
  };
  const auto pairs = [&](const char* from, const char* to, std::vector<int64_t> from_sites,
                         std::vector<int64_t> to_sites) {
    return outcome(gamut_exchange_add_correspondence(s.get(), "pairs_q", from, to,
                                                     from_sites.data(), to_sites.data(),
                                                     count(from_sites.size()), &err), err);
  };

  // Names: one namespace, legal, not the layout's.
  CHECK(scalar("scalar_a", "N", {1, 2, 3}) == "X3");
  CHECK(scalar("support_a", "N", {1, 2, 3}) == "X3");
  CHECK(scalar("a_to_b", "N", {1, 2, 3}) == "X3");
  CHECK(scalar("row", "N", {1, 2, 3}) == "X3");
  CHECK(scalar("gamut_kind", "N", {1, 2, 3}) == "X3");
  CHECK(scalar("two words", "N", {1, 2, 3}) == "X3");
  CHECK(scalar("", "N", {1, 2, 3}) == "X3");
  CHECK(scalar(std::string(129, 'q').c_str(), "N", {1, 2, 3}) == "X3");
  // Units: mandatory and grammatical.
  CHECK(scalar("q", "", {1, 2, 3}) == "X9");
  CHECK(scalar("q", nullptr, {1, 2, 3}) == "X9");
  CHECK(scalar("q", "m//s", {1, 2, 3}) == "X9");
  // Values: finite, and as many as the axes need.
  CHECK(scalar("q", "N", {1, nan, 3}) == "X8");
  CHECK(scalar("q", "N", {1, 2, -inf}) == "X8");
  CHECK(scalar("q", "N", {1, 2}) == "X5");
  CHECK(node("support_c", std::vector<double>(12, 1.0)) == "X3");
  CHECK(node("support_b", std::vector<double>(11, 1.0)) == "X5");
  std::vector<double> with_inf(12, 1.0);
  with_inf[7] = inf;
  CHECK(node("support_b", with_inf) == "X8");
  // netCDF reads its default double fill value as missing; its neighbours
  // and its negation are ordinary numbers.
  CHECK(scalar("q", "N", {1, kNcFillDouble, 3}) == "X8");
  CHECK(std::string(err.path) == "quantity/q");
  std::vector<double> with_fill(12, 1.0);
  with_fill[11] = kNcFillDouble;
  CHECK(node("support_b", with_fill) == "X8");
  CHECK(scalar("near_fill", "N",
               {std::nextafter(kNcFillDouble, 0.0),
                std::nextafter(kNcFillDouble, std::numeric_limits<double>::infinity()),
                -kNcFillDouble}) == "ok");
  CHECK(node("support_b", std::vector<double>(12, 1.0)) == "ok");

  // Supports: nonnegative unique site IDs, two coordinates per site, each
  // finite and not the fill value.
  CHECK(support({1, 1}, {0, 0, 1, 1}) == "X7");
  CHECK(support({1, -1}, {0, 0, 1, 1}) == "X7");
  CHECK(support({1, kNcFillInt64}, {0, 0, 1, 1}) == "X7");
  CHECK(support({1, 2}, {0, 0, 1}) == "X5");
  CHECK(support({1, 2}, {0, 0, nan, 1}) == "X8");
  CHECK(support({1, 2}, {0, 0, kNcFillDouble, 1}) == "X8");
  CHECK(std::string(err.path) == "support/support_q");

  // Correspondences: IDs of their supports, one-to-one, two supports.
  CHECK(pairs("support_a", "support_b", {12}, {99}) == "X7");
  CHECK(pairs("support_a", "support_b", {12, 12}, {14, 15}) == "X7");
  CHECK(pairs("support_a", "support_b", {12, 13}, {14, 14}) == "X7");
  CHECK(pairs("support_a", "support_a", {12}, {13}) == "X7");
  CHECK(pairs("support_a", "support_b", {}, {}) == "X7");
  CHECK(pairs("support_z", "support_b", {12}, {14}) == "X3");
  // Equal IDs in two supports are related only when a correspondence says so.
  CHECK(pairs("support_a", "support_b", {12, 13}, {12, 13}) == "ok");

  // Rows: unique, and set before the quantities that depend on them.
  CHECK(outcome(gamut_exchange_set_rows(s.get(), kRows.data(), 3, &err), err) == "error");
  gamut_exchange* raw = nullptr;
  CHECK(gamut_exchange_new(&raw, &err) == 0);
  Study t = adopt(raw);
  const std::vector<int64_t> twice = {kTwo53, kTwo53 + 1, kTwo53};
  CHECK(outcome(gamut_exchange_set_rows(t.get(), twice.data(), 3, &err), err) == "X7");
  CHECK(std::string(err.path) == "row");
  const std::vector<int64_t> negative = {0, -1};
  CHECK(outcome(gamut_exchange_set_rows(t.get(), negative.data(), 2, &err), err) == "X7");
  const std::vector<int64_t> fill = {0, kNcFillInt64};
  CHECK(outcome(gamut_exchange_set_rows(t.get(), fill.data(), 2, &err), err) == "X7");
  CHECK(std::string(err.path) == "row");

  // Metadata: a revision of a file ID; a parent before it.
  CHECK(outcome(gamut_exchange_set_revision(t.get(), 1, 0, 0, &err), err) == "X10");
  CHECK(gamut_exchange_set_text(t.get(), "file_id", "study-t", &err) == 0);
  CHECK(outcome(gamut_exchange_set_revision(t.get(), 0, 0, 0, &err), err) == "X10");
  CHECK(outcome(gamut_exchange_set_revision(t.get(), 2, 1, 2, &err), err) == "X10");
  CHECK(outcome(gamut_exchange_set_revision(t.get(), 2, 1, 0, &err), err) == "X10");
  CHECK(outcome(gamut_exchange_set_text(t.get(), "note", "", &err), err) == "X10");
  CHECK(outcome(gamut_exchange_set_text(t.get(), "note", "\xff\xfe", &err), err) == "X10");
  CHECK(gamut_exchange_set_revision(t.get(), 3, 1, 2, &err) == 0);
  CHECK(outcome(gamut_exchange_set_text(t.get(), "file_id", nullptr, &err), err) == "X10");

  // Every refusal left the fixture as it was, with the three pieces accepted.
  int64_t n = -1;
  CHECK(gamut_exchange_count(s.get(), GAMUT_EXCHANGE_SUPPORTS, &n, &err) == 0 && n == 2);
  CHECK(gamut_exchange_count(s.get(), GAMUT_EXCHANGE_QUANTITIES, &n, &err) == 0 && n == 6);
  CHECK(gamut_exchange_count(s.get(), GAMUT_EXCHANGE_CORRESPONDENCES, &n, &err) == 0 && n == 2);
}

// --- breaking files ---------------------------------------------------------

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

// What opening `path` gives: "ok", or the rule of its refusal; `where`
// receives the refusal's path and `message` its message.
std::string opened(const std::string& path, std::string* where = nullptr,
                   std::string* message = nullptr) {
  gamut_error err;
  gamut_exchange* s = nullptr;
  const int status = gamut_exchange_open(path.c_str(), &s, &err);
  gamut_exchange_release(s);
  if (where != nullptr) *where = status == 0 ? std::string() : std::string(err.path);
  if (message != nullptr) *message = status == 0 ? std::string() : std::string(err.message);
  return outcome(status, err);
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

// A scalar int64 attribute, replacing any of that name.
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

// Writes one value, given as `mem`, at position `at` of a one-dimensional
// dataset.
bool poke(hid_t f, const char* name, hsize_t at, hid_t mem, const void* value) {
  const hid_t d = H5Dopen2(f, name, H5P_DEFAULT);
  if (d < 0) return false;
  const hid_t space = H5Dget_space(d);
  const hsize_t one = 1;
  const hid_t memspace = H5Screate_simple(1, &one, nullptr);
  const bool ok = H5Sselect_hyperslab(space, H5S_SELECT_SET, &at, nullptr, &one, nullptr) >= 0 &&
                  H5Dwrite(d, mem, memspace, space, H5P_DEFAULT, value) >= 0;
  H5Sclose(memspace);
  H5Sclose(space);
  H5Dclose(d);
  return ok;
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

// Writes a whole dataset from `data`, given as `mem`.
bool overwrite(hid_t f, const char* name, hid_t mem, const void* data) {
  const hid_t d = H5Dopen2(f, name, H5P_DEFAULT);
  if (d < 0) return false;
  const bool ok = H5Dwrite(d, mem, H5S_ALL, H5S_ALL, H5P_DEFAULT, data) >= 0;
  H5Dclose(d);
  return ok;
}

// How a replaced dataset gets its values: zeros written; zeros HDF5 fills
// in as it allocates the storage at creation; or never written, its
// storage never allocated.
enum class Storage { Written, AllocatedZero, Unwritten };

// Replaces the scalar quantity `name` by a contiguous dataset of `type` and
// `length` holding zeros as `storage` says, with the attributes of a scalar
// quantity, attached to row when `attach` is true.
bool replace_scalar(hid_t f, const char* name, hid_t type, hsize_t length, bool attach,
                    Storage storage = Storage::Written) {
  const hid_t row = H5Dopen2(f, "/row", H5P_DEFAULT);
  const hid_t old = H5Dopen2(f, name, H5P_DEFAULT);
  bool ok = row >= 0 && old >= 0 && H5DSdetach_scale(old, row, 0) >= 0;
  if (old >= 0) H5Dclose(old);
  ok = ok && H5Ldelete(f, name, H5P_DEFAULT) >= 0;
  const hid_t space = H5Screate_simple(1, &length, nullptr);
  const hid_t dcpl = H5Pcreate(H5P_DATASET_CREATE);
  if (storage == Storage::AllocatedZero) {
    const double zero = 0.0;
    ok = ok && H5Pset_alloc_time(dcpl, H5D_ALLOC_TIME_EARLY) >= 0 &&
         H5Pset_fill_time(dcpl, H5D_FILL_TIME_ALLOC) >= 0 &&
         H5Pset_fill_value(dcpl, H5T_NATIVE_DOUBLE, &zero) >= 0;
  }
  const hid_t d = ok ? H5Dcreate2(f, name, type, space, H5P_DEFAULT, dcpl, H5P_DEFAULT) : -1;
  ok = ok && d >= 0;
  if (ok && storage == Storage::Written) {
    const std::vector<double> zeros(static_cast<std::size_t>(length), 0.0);
    ok = H5Dwrite(d, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, zeros.data()) >= 0;
  }
  if (ok && attach) ok = H5DSattach_scale(d, row, 0) >= 0;
  if (d >= 0) H5Dclose(d);
  H5Pclose(dcpl);
  H5Sclose(space);
  if (row >= 0) H5Dclose(row);
  return ok && text_attr(f, name, "gamut_kind", "scalar") && text_attr(f, name, "units", "Pa");
}

// The storage status HDF5 gives the dataset `name` of the file at `path`.
H5D_space_status_t space_status(const std::string& path, const char* name) {
  H5D_space_status_t status = H5D_SPACE_STATUS_ERROR;
  const hid_t f = H5Fopen(path.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT);
  const hid_t d = f >= 0 ? H5Dopen2(f, name, H5P_DEFAULT) : -1;
  if (d >= 0) H5Dget_space_status(d, &status);
  if (d >= 0) H5Dclose(d);
  if (f >= 0) H5Fclose(f);
  return status;
}

// An axis of a dataset attached to a dimension scale.
struct Use {
  const char* dataset;
  unsigned axis;
};

// Rebuilds the dataset `name` as `layout` with its type, shape and values;
// its axes attached again to `scales`; when `scale` is given, again the
// dimension scale of that name, with the axes `users` attached to it; and
// the string attributes `attrs`. Rebuilt contiguous, a dataset of the
// fixture's file reads as before.
bool rebuild(hid_t f, const char* name, H5D_layout_t layout, const std::vector<const char*>& scales,
             const char* scale, const std::vector<Use>& users,
             const std::vector<std::pair<const char*, std::string>>& attrs) {
  const hid_t d = H5Dopen2(f, name, H5P_DEFAULT);
  if (d < 0) return false;
  const hid_t type = H5Dget_type(d);
  const hid_t space = H5Dget_space(d);
  const hssize_t n = H5Sget_simple_extent_npoints(space);
  bool ok = type >= 0 && space >= 0 && n >= 0;
  std::vector<unsigned char> data(ok ? static_cast<std::size_t>(n) * H5Tget_size(type) : 0);
  ok = ok && H5Dread(d, type, H5S_ALL, H5S_ALL, H5P_DEFAULT, data.data()) >= 0;
  for (std::size_t axis = 0; ok && axis < scales.size(); ++axis) {
    const hid_t s = H5Dopen2(f, scales[axis], H5P_DEFAULT);
    ok = s >= 0 && H5DSdetach_scale(d, s, static_cast<unsigned>(axis)) >= 0;
    if (s >= 0) H5Dclose(s);
  }
  for (const Use& u : users) {
    const hid_t user = ok ? H5Dopen2(f, u.dataset, H5P_DEFAULT) : -1;
    ok = user >= 0 && H5DSdetach_scale(user, d, u.axis) >= 0;
    if (user >= 0) H5Dclose(user);
  }
  H5Dclose(d);
  ok = ok && H5Ldelete(f, name, H5P_DEFAULT) >= 0;

  const hid_t dcpl = H5Pcreate(H5P_DATASET_CREATE);
  ok = ok && H5Pset_layout(dcpl, layout) >= 0;
  const hid_t made = ok ? H5Dcreate2(f, name, type, space, H5P_DEFAULT, dcpl, H5P_DEFAULT) : -1;
  ok = made >= 0 && H5Dwrite(made, type, H5S_ALL, H5S_ALL, H5P_DEFAULT, data.data()) >= 0;
  if (ok && scale != nullptr) ok = H5DSset_scale(made, scale) >= 0;
  for (const Use& u : users) {
    const hid_t user = ok ? H5Dopen2(f, u.dataset, H5P_DEFAULT) : -1;
    ok = user >= 0 && H5DSattach_scale(user, made, u.axis) >= 0;
    if (user >= 0) H5Dclose(user);
  }
  for (std::size_t axis = 0; ok && axis < scales.size(); ++axis) {
    const hid_t s = H5Dopen2(f, scales[axis], H5P_DEFAULT);
    ok = s >= 0 && H5DSattach_scale(made, s, static_cast<unsigned>(axis)) >= 0;
    if (s >= 0) H5Dclose(s);
  }
  if (made >= 0) H5Dclose(made);
  H5Pclose(dcpl);
  if (space >= 0) H5Sclose(space);
  if (type >= 0) H5Tclose(type);
  for (const auto& a : attrs) ok = ok && text_attr(f, name, a.first, a.second);
  return ok;
}

// The storage layout HDF5 gives the dataset `name` of the file at `path`.
H5D_layout_t layout_of(const std::string& path, const char* name) {
  H5D_layout_t layout = H5D_LAYOUT_ERROR;
  const hid_t f = H5Fopen(path.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT);
  const hid_t d = f >= 0 ? H5Dopen2(f, name, H5P_DEFAULT) : -1;
  const hid_t dcpl = d >= 0 ? H5Dget_create_plist(d) : -1;
  if (dcpl >= 0) layout = H5Pget_layout(dcpl);
  if (dcpl >= 0) H5Pclose(dcpl);
  if (d >= 0) H5Dclose(d);
  if (f >= 0) H5Fclose(f);
  return layout;
}

// X5: value datasets are contiguous. Compact storage is neither chunked nor
// filtered and keeps its values in the file, yet is not contiguous: it is
// refused for a quantity and for a coordinate variable alike, and the same
// datasets rebuilt contiguous read as before.
void test_compact_storage(const std::string& good) {
  const auto field = [](H5D_layout_t layout) {
    return [layout](hid_t f) {
      return rebuild(f, "/field_a", layout, {"/row", "/support_a"}, nullptr, {},
                     {{"gamut_kind", "node"}, {"units", "K"}, {"gamut_support", "support_a"}});
    };
  };
  const auto sites = [](H5D_layout_t layout) {
    return [layout](hid_t f) {
      return rebuild(f, "/support_b", layout, {}, "support_b", {{"/gamut_points_support_b", 0}},
                     {{"gamut_kind", "support"}});
    };
  };
  std::string where;
  std::string message;

  const std::string field_control = broken(good, "contiguous_field.nc", field(H5D_CONTIGUOUS));
  CHECK(layout_of(field_control, "/field_a") == H5D_CONTIGUOUS);
  CHECK(opened(field_control) == "ok");
  const std::string field_compact = broken(good, "compact_field.nc", field(H5D_COMPACT));
  CHECK(layout_of(field_compact, "/field_a") == H5D_COMPACT);
  CHECK(space_status(field_compact, "/field_a") == H5D_SPACE_STATUS_ALLOCATED);
  CHECK(opened(field_compact, &where, &message) == "X5");
  CHECK(where == "quantity/field_a");
  CHECK(message.find("compact storage") != std::string::npos);

  const std::string sites_control = broken(good, "contiguous_sites.nc", sites(H5D_CONTIGUOUS));
  CHECK(layout_of(sites_control, "/support_b") == H5D_CONTIGUOUS);
  CHECK(opened(sites_control) == "ok");
  const std::string sites_compact = broken(good, "compact_sites.nc", sites(H5D_COMPACT));
  CHECK(layout_of(sites_compact, "/support_b") == H5D_COMPACT);
  CHECK(opened(sites_compact, &where, &message) == "X5");
  CHECK(where == "support/support_b");
  CHECK(message.find("compact storage") != std::string::npos);
}

void test_file_rules() {
  Study s = fixture();
  gamut_error err;
  const std::string good = file("source.nc");
  CHECK(gamut_exchange_create(s.get(), good.c_str(), &err) == 0);
  std::string where;

  // The copying and editing alone break nothing.
  CHECK(opened(broken(good, "copy.nc", [](hid_t) { return true; })) == "ok");

  // X1: not a draft file.
  {
    const std::string path = file("not_hdf5.nc");
    std::ofstream(path) << "plain text\n";
    CHECK(opened(path) == "X1");
  }
  CHECK(opened(file("missing.nc")) == "X1");
  CHECK(opened(broken(good, "no_marker.nc", [](hid_t f) {
          return H5Adelete_by_name(f, "/", "gamut_draft", H5P_DEFAULT) >= 0;
        })) == "X1");
  CHECK(opened(broken(good, "other_draft.nc", [](hid_t f) {
          return text_attr(f, "/", "gamut_draft", "gamut-draft/3");
        })) == "X1");

  // X2: unknown content.
  CHECK(opened(broken(good, "unknown_attr.nc", [](hid_t f) {
          return text_attr(f, "/", "author", "someone");
        })) == "X2");
  CHECK(opened(broken(good, "unknown_kind.nc", [](hid_t f) {
          return text_attr(f, "/scalar_a", "gamut_kind", "edge");
        })) == "X2");
  CHECK(opened(broken(good, "group.nc", [](hid_t f) {
          const hid_t g = H5Gcreate2(f, "/extra", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
          return g >= 0 && H5Gclose(g) >= 0;
        })) == "X2");
  CHECK(opened(broken(good, "no_points.nc", [](hid_t f) {
          return H5Ldelete(f, "/gamut_points_support_b", H5P_DEFAULT) >= 0;
        })) == "X2");
  CHECK(opened(broken(good, "second_link.nc", [](hid_t f) {
          return H5Lcreate_hard(f, "/scalar_a", f, "/scalar_d", H5P_DEFAULT, H5P_DEFAULT) >= 0;
        })) == "X2");

  // X4: exact types.
  CHECK(opened(broken(good, "int_units.nc", [](hid_t f) {
          return int_attr(f, "/scalar_a", "units", 7);
        })) == "X4");
  CHECK(opened(broken(good, "float32.nc", [](hid_t f) {
          return replace_scalar(f, "/scalar_b", H5T_IEEE_F32LE, 3, true);
        })) == "X4");

  // X5: shapes.
  CHECK(opened(broken(good, "long.nc", [](hid_t f) {
          return replace_scalar(f, "/scalar_b", H5T_IEEE_F64LE, 4, false);
        })) == "X5");
  test_compact_storage(good);

  // X5: a value dataset never written has no storage, and HDF5 would read
  // it as zeros. Zeros written, or filled in as the storage is allocated,
  // are values.
  const std::string unwritten = broken(good, "unwritten.nc", [](hid_t f) {
    return replace_scalar(f, "/scalar_b", H5T_IEEE_F64LE, 3, true, Storage::Unwritten);
  });
  CHECK(space_status(unwritten, "/scalar_b") == H5D_SPACE_STATUS_NOT_ALLOCATED);
  CHECK(opened(unwritten, &where) == "X5");
  CHECK(where == "quantity/scalar_b");
  const std::string allocated = broken(good, "allocated_zero.nc", [](hid_t f) {
    return replace_scalar(f, "/scalar_b", H5T_IEEE_F64LE, 3, true, Storage::AllocatedZero);
  });
  CHECK(space_status(allocated, "/scalar_b") == H5D_SPACE_STATUS_ALLOCATED);
  CHECK(opened(allocated) == "ok");
  {
    gamut_exchange* raw = nullptr;
    CHECK(gamut_exchange_open(allocated.c_str(), &raw, &err) == 0);
    Study read = adopt(raw);
    int64_t index = -1;
    std::vector<double> values(3, 1.0);
    CHECK(read != nullptr &&
          gamut_exchange_find(read.get(), GAMUT_EXCHANGE_QUANTITIES, "scalar_b", &index,
                              &err) == 0 &&
          gamut_exchange_quantity_values(read.get(), index, values.data(), 3, &err) == 0);
    CHECK(values == std::vector<double>(3, 0.0));
  }
  CHECK(opened(broken(good, "written_zero.nc", [](hid_t f) {
          return replace_scalar(f, "/scalar_b", H5T_IEEE_F64LE, 3, true, Storage::Written);
        })) == "ok");

  // X6: dimension scales, by identity. The supports have the same extent,
  // so only the scale tells them apart.
  CHECK(opened(broken(good, "unattached.nc", [](hid_t f) {
          return replace_scalar(f, "/scalar_b", H5T_IEEE_F64LE, 3, false);
        }), &where) == "X6");
  CHECK(where == "quantity/scalar_b");
  CHECK(opened(broken(good, "wrong_support.nc", [](hid_t f) {
          return reattach(f, "/field_a", "/support_a", "/support_b", 1);
        }), &where) == "X6");
  CHECK(where == "quantity/field_a");
  CHECK(opened(broken(good, "wrong_declared.nc", [](hid_t f) {
          return text_attr(f, "/field_a", "gamut_support", "support_b");
        }), &where) == "X6");
  CHECK(where == "quantity/field_a");
  CHECK(opened(broken(good, "points_on_other_support.nc", [](hid_t f) {
          return reattach(f, "/gamut_points_support_a", "/support_a", "/support_b", 0);
        })) == "X6");
  CHECK(opened(broken(good, "mislabeled.nc", [](hid_t f) {
          return text_attr(f, "/support_b", "NAME", "support_c");
        }), &where) == "X6");
  CHECK(where == "support/support_b");

  // X7, X8, X10: the values, through the same validation as writing.
  const int64_t first_row = kRows[0];
  CHECK(opened(broken(good, "duplicate_row.nc", [&](hid_t f) {
          return poke(f, "/row", 2, H5T_NATIVE_INT64, &first_row);
        })) == "X7");
  const int64_t site = 13;
  CHECK(opened(broken(good, "duplicate_site.nc", [&](hid_t f) {
          return poke(f, "/support_b", 0, H5T_NATIVE_INT64, &site);
        })) == "X7");
  const double nan = std::numeric_limits<double>::quiet_NaN();
  CHECK(opened(broken(good, "nan.nc", [&](hid_t f) {
          return poke(f, "/scalar_c", 1, H5T_NATIVE_DOUBLE, &nan);
        }), &where) == "X8");
  CHECK(where == "quantity/scalar_c");

  // Values netCDF tools would read as missing.
  CHECK(opened(broken(good, "fill_row.nc", [](hid_t f) {
          return poke(f, "/row", 2, H5T_NATIVE_INT64, &kNcFillInt64);
        }), &where) == "X7");
  CHECK(where == "row");
  const int64_t negative_site = -1;
  CHECK(opened(broken(good, "negative_site.nc", [&](hid_t f) {
          return poke(f, "/support_b", 0, H5T_NATIVE_INT64, &negative_site);
        }), &where) == "X7");
  CHECK(where == "support/support_b");
  CHECK(opened(broken(good, "fill_value.nc", [](hid_t f) {
          return poke(f, "/scalar_c", 1, H5T_NATIVE_DOUBLE, &kNcFillDouble);
        }), &where) == "X8");
  CHECK(where == "quantity/scalar_c");
  std::vector<double> fill_points = kPointsA;
  fill_points[3] = kNcFillDouble;
  CHECK(opened(broken(good, "fill_point.nc", [&](hid_t f) {
          return overwrite(f, "/gamut_points_support_a", H5T_NATIVE_DOUBLE, fill_points.data());
        }), &where) == "X8");
  CHECK(where == "support/support_a");
  CHECK(opened(broken(good, "late_parent.nc", [](hid_t f) {
          return int_attr(f, "/", "parent_revision", 5);
        })) == "X10");
  CHECK(opened(broken(good, "bad_units.nc", [](hid_t f) {
          return text_attr(f, "/scalar_a", "units", "m//s");
        })) == "X9");

  // A support's units are on its points, never on its site IDs.
  {
    const hid_t f = H5Fopen(good.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT);
    CHECK(f >= 0);
    if (f >= 0) {
      CHECK(H5Aexists_by_name(f, "/support_a", "units", H5P_DEFAULT) == 0);
      CHECK(H5Aexists_by_name(f, "/gamut_points_support_a", "units", H5P_DEFAULT) > 0);
      H5Fclose(f);
    }
  }
  CHECK(opened(broken(good, "units_on_ids.nc", [](hid_t f) {
          return text_attr(f, "/support_a", "units", "m");
        }), &where) == "X2");
  CHECK(where == "support/support_a");
  CHECK(opened(broken(good, "no_point_units.nc", [](hid_t f) {
          return H5Adelete_by_name(f, "/gamut_points_support_b", "units", H5P_DEFAULT) >= 0;
        }), &where) == "X9");
  CHECK(where == "support/support_b");
  CHECK(opened(broken(good, "bad_point_units.nc", [](hid_t f) {
          return text_attr(f, "/gamut_points_support_b", "units", "m//s");
        })) == "X9");
}

// note and marking hold up to kMaxText bytes each, and a study holding both
// at the most, beside the longest file_id, writes and reopens.
void test_text_limits() {
  gamut_error err;
  gamut_exchange* raw = nullptr;
  CHECK(gamut_exchange_new(&raw, &err) == 0);
  Study s = adopt(raw);
  const std::string note(kMaxText, 'n');
  const std::string marking(kMaxText, 'm');
  const std::string file_id(255, 'f');
  for (const char* key : {"note", "marking"}) {
    CHECK(outcome(gamut_exchange_set_text(s.get(), key, std::string(kMaxText + 1, 'x').c_str(),
                                          &err), err) == "X10");
    CHECK(std::string(err.path) == key);
  }
  CHECK(gamut_exchange_set_text(s.get(), "file_id", file_id.c_str(), &err) == 0);
  CHECK(gamut_exchange_set_revision(s.get(), 2, 1, 1, &err) == 0);
  CHECK(gamut_exchange_set_text(s.get(), "note", note.c_str(), &err) == 0);
  CHECK(gamut_exchange_set_text(s.get(), "marking", marking.c_str(), &err) == 0);

  const std::string path = file("longest_text.nc");
  CHECK(gamut_exchange_create(s.get(), path.c_str(), &err) == 0);
  raw = nullptr;
  CHECK(gamut_exchange_open(path.c_str(), &raw, &err) == 0);
  Study read = adopt(raw);
  if (read == nullptr) return;
  std::vector<char> text(GAMUT_EXCHANGE_TEXT_SIZE);
  std::size_t length = 0;
  int present = 0;
  CHECK(gamut_exchange_get_text(read.get(), "note", text.data(), text.size(), &length, &present,
                                &err) == 0);
  CHECK(present == 1 && length == kMaxText && std::string(text.data()) == note);
  CHECK(gamut_exchange_get_text(read.get(), "marking", text.data(), text.size(), &length,
                                &present, &err) == 0);
  CHECK(present == 1 && length == kMaxText && std::string(text.data()) == marking);
}

// Supports with no sites, and quantities on them with no values, write and
// read back, as a study with no rows does (test_roundtrip).
void test_empty_support() {
  gamut_error err;
  gamut_exchange* raw = nullptr;
  CHECK(gamut_exchange_new(&raw, &err) == 0);
  Study s = adopt(raw);
  const std::vector<int64_t> rows = {0, 1};
  const std::vector<double> values = {1, 2};
  CHECK(gamut_exchange_set_rows(s.get(), rows.data(), 2, &err) == 0);
  CHECK(gamut_exchange_add_support(s.get(), "bare", "m", nullptr, 0, nullptr, 0, &err) == 0);
  CHECK(gamut_exchange_add_quantity(s.get(), "on_bare", "K", "bare", nullptr, 0, &err) == 0);
  CHECK(gamut_exchange_add_quantity(s.get(), "per_row", "K", nullptr, values.data(), 2, &err) ==
        0);
  const std::string path = file("empty_support.nc");
  CHECK(gamut_exchange_create(s.get(), path.c_str(), &err) == 0);
  raw = nullptr;
  CHECK(gamut_exchange_open(path.c_str(), &raw, &err) == 0);
  Study read = adopt(raw);
  if (read == nullptr) return;
  check_support(read.get(), "bare", "m", {}, {});
  check_quantity(read.get(), {"on_bare", "K", "bare", {}});
  check_quantity(read.get(), {"per_row", "K", "", values});
}

// A million valid values pass; the one refused is named, though no message
// is built for the others.
void test_many_values() {
  gamut_error err;
  gamut_exchange* raw = nullptr;
  CHECK(gamut_exchange_new(&raw, &err) == 0);
  Study s = adopt(raw);
  const std::size_t n = 1000000;
  std::vector<int64_t> rows(n);
  std::vector<double> values(n);
  for (std::size_t i = 0; i < n; ++i) {
    rows[i] = static_cast<int64_t>(i);
    values[i] = static_cast<double>(i) * 0.5;
  }
  CHECK(gamut_exchange_set_rows(s.get(), rows.data(), count(n), &err) == 0);
  CHECK(gamut_exchange_add_quantity(s.get(), "many", "1", nullptr, values.data(), count(n),
                                    &err) == 0);
  values[n - 1] = kNcFillDouble;
  CHECK(outcome(gamut_exchange_add_quantity(s.get(), "last_bad", "1", nullptr, values.data(),
                                            count(n), &err), err) == "X8");
  CHECK(std::strstr(err.message, "value 999999 ") != nullptr);
}

// The outcome of every builder on `s`; "error" for each when `s` is
// read-only.
std::vector<std::string> builders_on(gamut_exchange* s, gamut_error* last) {
  gamut_error err;
  const int64_t id = 99;
  const double v[3] = {1, 2, 3};
  std::vector<std::string> got;
  const auto keep = [&](int status) {
    got.push_back(outcome(status, err));
    if (last != nullptr) *last = err;
  };
  keep(gamut_exchange_set_text(s, "note", "edited", &err));
  keep(gamut_exchange_set_text(s, "file_id", "fixture-study", &err));
  keep(gamut_exchange_set_revision(s, 3, 1, 2, &err));
  keep(gamut_exchange_set_rows(s, &id, 1, &err));
  keep(gamut_exchange_add_support(s, "support_c", "m", &id, 1, v, 2, &err));
  keep(gamut_exchange_add_quantity(s, "scalar_d", "N", nullptr, v, 3, &err));
  keep(gamut_exchange_add_correspondence(s, "b_to_a", "support_b", "support_a", kTo.data(),
                                         kFrom.data(), count(kTo.size()), &err));
  return got;
}

// A study read from a file is a read-only snapshot: no builder changes it,
// so it is never written again, edited, under the identity it was read
// with. It is inspected, written again unchanged, and used as a base, a
// batch, a model's layout and a query. A study being built stays
// changeable after it is written.
void test_opened_read_only() {
  gamut_error err;
  Study s = fixture();
  const std::string path = file("snapshot.nc");
  CHECK(gamut_exchange_create(s.get(), path.c_str(), &err) == 0);
  CHECK(gamut_exchange_set_text(s.get(), "note", "still building", &err) == 0);

  gamut_exchange* raw = nullptr;
  CHECK(gamut_exchange_open(path.c_str(), &raw, &err) == 0);
  Study read = adopt(raw);
  if (read == nullptr) return;
  gamut_error last;
  CHECK(builders_on(read.get(), &last) == std::vector<std::string>(7, "error"));
  CHECK(std::strstr(last.message, "read from a file") != nullptr);
  CHECK(last.path[0] == '\0');
  check_fixture(read.get());

  // Written again, exactly.
  const std::string copy = file("snapshot_copy.nc");
  CHECK(gamut_exchange_create(read.get(), copy.c_str(), &err) == 0);
  raw = nullptr;
  CHECK(gamut_exchange_open(copy.c_str(), &raw, &err) == 0);
  Study reread = adopt(raw);
  if (reread != nullptr) check_fixture(reread.get());

  // A batch of one row, built, written and read back, revises the snapshot.
  raw = nullptr;
  CHECK(gamut_exchange_new(&raw, &err) == 0);
  Study batch = adopt(raw);
  const int64_t row = 4;
  CHECK(gamut_exchange_set_text(batch.get(), "marking", "public", &err) == 0);
  CHECK(gamut_exchange_set_rows(batch.get(), &row, 1, &err) == 0);
  CHECK(gamut_exchange_add_support(batch.get(), "support_a", "m", kSitesA.data(),
                                   count(kSitesA.size()), kPointsA.data(),
                                   count(kPointsA.size()), &err) == 0);
  CHECK(gamut_exchange_add_support(batch.get(), "support_b", "m", kSitesB.data(),
                                   count(kSitesB.size()), kPointsB.data(),
                                   count(kPointsB.size()), &err) == 0);
  for (const QuantitySpec& q : kQuantities) {
    const std::vector<double> one(q.values.end() - (q.support[0] == '\0' ? 1 : 4),
                                  q.values.end());
    CHECK(gamut_exchange_add_quantity(batch.get(), q.name, q.units, q.support, one.data(),
                                      count(one.size()), &err) == 0);
  }
  CHECK(gamut_exchange_add_correspondence(batch.get(), "a_to_b", "support_a", "support_b",
                                          kFrom.data(), kTo.data(), count(kFrom.size()),
                                          &err) == 0);
  const std::string batch_path = file("snapshot_batch.nc");
  CHECK(gamut_exchange_create(batch.get(), batch_path.c_str(), &err) == 0);
  raw = nullptr;
  CHECK(gamut_exchange_open(batch_path.c_str(), &raw, &err) == 0);
  Study read_batch = adopt(raw);
  if (read_batch == nullptr) return;
  CHECK(builders_on(read_batch.get(), nullptr) == std::vector<std::string>(7, "error"));
  int64_t appended = -1;
  const std::string revised = file("snapshot_r3.nc");
  CHECK(gamut_exchange_create_revision(read.get(), read_batch.get(), 3, revised.c_str(),
                                       &appended, &err) == 0);
  CHECK(appended == 1);
  raw = nullptr;
  CHECK(gamut_exchange_open(revised.c_str(), &raw, &err) == 0);
  Study next = adopt(raw);
  int has_revision = 0, has_parent = 0;
  int64_t revision = 0, parent = 0;
  CHECK(next != nullptr && gamut_exchange_get_revision(next.get(), &has_revision, &revision,
                                                       &has_parent, &parent, &err) == 0);
  CHECK(has_revision == 1 && revision == 3 && has_parent == 1 && parent == 2);

  // A layout read from a file makes a model, which the snapshot is a query
  // for.
  Study layout = fixture();
  const std::vector<double> field_b(12, 1.0);
  CHECK(gamut_exchange_add_quantity(layout.get(), "field_b", "K", "support_b", field_b.data(),
                                    count(field_b.size()), &err) == 0);
  const std::string layout_path = file("snapshot_layout.nc");
  CHECK(gamut_exchange_create(layout.get(), layout_path.c_str(), &err) == 0);
  raw = nullptr;
  CHECK(gamut_exchange_open(layout_path.c_str(), &raw, &err) == 0);
  Study read_layout = adopt(raw);
  if (read_layout == nullptr) return;
  const std::vector<double> weights(16, 0.25);
  const std::vector<double> bias(4, 1.0);
  const std::string model_path = file("snapshot_model.nc");
  CHECK(gamut_exchange_create_model(read_layout.get(), "field_a", "field_b", "fixture-model", 1,
                                    4, 4, weights.data(), count(weights.size()), bias.data(),
                                    count(bias.size()), model_path.c_str(), &err) == 0);
  gamut_exchange_model* model = nullptr;
  CHECK(gamut_exchange_open_model(model_path.c_str(), &model, &err) == 0);
  const int64_t rows[1] = {3};
  CHECK(model != nullptr &&
        gamut_exchange_evaluate(model, read.get(), rows, 1, "fixture-forecast", 1,
                                file("snapshot_forecast.nc").c_str(), &err) == 0);
  gamut_exchange_model_release(model);
  check_fixture(read.get());
}

// Opening a file takes the core's one HDF5 lock: while it is held, an open
// in another thread waits.
void test_shared_lock() {
  Study s = fixture();
  gamut_error err;
  const std::string path = file("locked.nc");
  CHECK(gamut_exchange_create(s.get(), path.c_str(), &err) == 0);
  std::atomic<bool> finished{false};
  std::atomic<bool> succeeded{false};
  std::thread opener;
  {
    const std::lock_guard<std::recursive_mutex> held(gamut_core::internal::hdf5_mutex());
    opener = std::thread([&] {
      gamut_error e;
      gamut_exchange* raw = nullptr;
      succeeded = gamut_exchange_open(path.c_str(), &raw, &e) == 0;
      gamut_exchange_release(raw);
      finished = true;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK(!finished);
  }
  opener.join();
  CHECK(finished && succeeded);
}

}  // namespace

int main() {
  H5Eset_auto2(H5E_DEFAULT, nullptr, nullptr);
  const gamut_test::ScratchDir dir("exchange_test_files");
  g_dir = &dir;
  test_roundtrip();
  test_buffers();
  test_study_rules();
  test_file_rules();
  test_text_limits();
  test_empty_support();
  test_many_values();
  test_opened_read_only();
  test_shared_lock();
  std::printf("exchange_tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
