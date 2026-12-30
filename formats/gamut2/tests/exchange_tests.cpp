// The gamut/2 C interface: a fixture study
// round-trips exactly, and studies and files that break gamut/2 are
// refused with the rule formats/gamut2/SPEC.md gives. Files are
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
#include "one_operation.hpp"
#include "scratch_dir.hpp"
#include "for_reader.hpp"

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
  CHECK(std::string(gamut_exchange_format()) == "gamut/2");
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

  // Read back, the collections come in the order they were added.
  char name[GAMUT_EXCHANGE_NAME_SIZE];
  CHECK(gamut_exchange_quantity(read.get(), 0, name, sizeof name, nullptr, 0, nullptr, 0,
                                nullptr, &err) == 0);
  char first[GAMUT_EXCHANGE_NAME_SIZE];
  CHECK(gamut_exchange_quantity(s.get(), 0, first, sizeof first, nullptr, 0, nullptr, 0, nullptr,
                                &err) == 0);
  // Version 3.0 lists them by name.
  CHECK(std::string(name) == (gamut_test::g_for_3_0 ? "field_a" : first));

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
  length = 42;
  present = -1;
  CHECK(outcome(gamut_exchange_get_text(s.get(), "note", tiny, sizeof tiny, &length, &present,
                                        &err), err) == "error");
  CHECK(length == 42 && present == -1);
  CHECK(outcome(gamut_exchange_get_text(s.get(), "author", nullptr, 0, &length, &present, &err),
                err) == "error");
  CHECK(std::string(err.message) == "unknown metadata key author; expected file_id, title, license, "
                                    "source, references, note, marking, computed_from_version_id, "
                                    "derived_from_version_ids or trained_on_version_ids");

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
  CHECK(scalar("q", "\xB0" "C", {1, 2, 3}) == "X9");   // Latin-1, not UTF-8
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
  const int status = gamut_exchange_open(path.c_str(), &s, &err) != 0
                         ? 1 : gamut_exchange_validate(s, &err);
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

// The same as a variable-length string (NC_STRING), replacing any of that name.
bool variable_text_attr(hid_t f, const char* object, const char* name, const char* value) {
  const hid_t obj = H5Oopen(f, object, H5P_DEFAULT);
  if (obj < 0) return false;
  if (H5Aexists(obj, name) > 0) H5Adelete(obj, name);
  const hid_t type = H5Tcopy(H5T_C_S1);
  H5Tset_size(type, H5T_VARIABLE);
  H5Tset_cset(type, H5T_CSET_UTF8);
  const hid_t space = H5Screate(H5S_SCALAR);
  const hid_t attr = H5Acreate2(obj, name, type, space, H5P_DEFAULT, H5P_DEFAULT);
  const bool ok = attr >= 0 && H5Awrite(attr, type, &value) >= 0;
  if (attr >= 0) H5Aclose(attr);
  H5Sclose(space);
  H5Tclose(type);
  H5Oclose(obj);
  return ok;
}

// The same as netCDF-C writes NC_CHAR text and _NCProperties: ASCII,
// NUL-terminated, sized to the text with no NUL stored; replacing any of that
// name.
bool char_attr(hid_t f, const char* object, const char* name, const std::string& value) {
  const hid_t obj = H5Oopen(f, object, H5P_DEFAULT);
  if (obj < 0) return false;
  if (H5Aexists(obj, name) > 0) H5Adelete(obj, name);
  const hid_t type = H5Tcopy(H5T_C_S1);
  H5Tset_size(type, value.size());
  const hid_t space = H5Screate(H5S_SCALAR);
  const hid_t attr = H5Acreate2(obj, name, type, space, H5P_DEFAULT, H5P_DEFAULT);
  const bool ok = attr >= 0 && H5Awrite(attr, type, value.data()) >= 0;
  if (attr >= 0) H5Aclose(attr);
  H5Sclose(space);
  H5Tclose(type);
  H5Oclose(obj);
  return ok;
}

// The text attribute `name` of `object`, as HDF5 wrote it, rewritten with
// the same text as text_attr writes it.
bool repadded(hid_t f, const char* object, const char* name) {
  char text[128] = {0};
  return H5LTget_attribute_string(f, object, name, text) >= 0 && text_attr(f, object, name, text);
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
enum class Storage { Written, AllocatedZero, Unwritten, NoFill, CustomZero };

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
    ok = ok && H5Pset_alloc_time(dcpl, H5D_ALLOC_TIME_EARLY) >= 0 &&
         H5Pset_fill_time(dcpl, H5D_FILL_TIME_ALLOC) >= 0;
  } else if (storage == Storage::NoFill) {
    ok = ok && H5Pset_fill_time(dcpl, H5D_FILL_TIME_NEVER) >= 0 &&
         H5Pset_fill_value(dcpl, H5T_NATIVE_DOUBLE, nullptr) >= 0;
  } else if (storage == Storage::CustomZero) {
    const double zero = 0.0;
    ok = ok && H5Pset_fill_value(dcpl, H5T_NATIVE_DOUBLE, &zero) >= 0;
  }
  const hid_t d = ok ? H5Dcreate2(f, name, type, space, H5P_DEFAULT, dcpl, H5P_DEFAULT) : -1;
  ok = ok && d >= 0;
  if (ok && storage != Storage::AllocatedZero && storage != Storage::Unwritten) {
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
  const gamut_test::Writing old("3.0");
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

// HDF5's dimension-scale attributes stand only where the object's role puts
// them (X2), and _NCProperties only on the root (X2), as text (X4). A
// scale's CLASS and NAME are exactly as HDF5 writes them (X6), though HDF5
// itself takes less.
void test_scale_attributes(const std::string& good) {
  std::string where;
  const auto provenance = [](const char* object) {
    return [object](hid_t f) {
      return char_attr(f, object, "_NCProperties", "version=2,netcdf=4.9.2,hdf5=1.14.3");
    };
  };
  CHECK(opened(broken(good, "provenance.nc", provenance("/"))) == "ok");
  CHECK(opened(broken(good, "provenance_on_quantity.nc", provenance("/scalar_a")), &where) ==
        "X2");
  CHECK(where == "quantity/scalar_a");
  CHECK(opened(broken(good, "provenance_number.nc", [](hid_t f) {
          return int_attr(f, "/", "_NCProperties", 2);
        })) == "X4");
  CHECK(opened(broken(good, "name_on_quantity.nc", [](hid_t f) {
          return H5LTset_attribute_string(f, "/scalar_a", "NAME", "scalar_a") >= 0;
        }), &where) == "X2");
  CHECK(where == "quantity/scalar_a");
  CHECK(opened(broken(good, "references_on_root.nc", [](hid_t f) {
          return H5LTset_attribute_string(f, "/", "REFERENCE_LIST", "row") >= 0;
        })) == "X2");
  // H5DSis_scale takes any prefix of DIMENSION_SCALE.
  CHECK(opened(broken(good, "class_prefix.nc", [](hid_t f) {
          return H5LTset_attribute_string(f, "/support_b", "CLASS", "DIMENSION") >= 0;
        }), &where) == "X6");
  CHECK(where == "support/support_b");
  CHECK(opened(broken(good, "padded_name.nc", [](hid_t f) {
          return repadded(f, "/support_b", "NAME");
        }), &where) == "X6");
  CHECK(where == "support/support_b");
  for (const int bad : {0, 255}) {
    const std::string file = "scale_text_" + std::to_string(bad) + ".nc";
    CHECK(opened(broken(good, file, [=](hid_t f) {
            std::string label = "This is a netCDF dimension but not a netCDF variable.";
            label.push_back(static_cast<char>(bad));
            label += 'x';
            label += '\0';
            return char_attr(f, "/gamut_end", "NAME", label);
          })) == "X6");
  }
  CHECK(opened(broken(good, "padded_dimension.nc", [](hid_t f) {
          return repadded(f, "/gamut_end", "NAME");
        })) == "X6");
}

// Reading a declaration says which reader to call. The selected reader
// still checks the contents, even when the file has a familiar suffix.
void test_identify() {
  gamut_error err{};
  int reader = -1;
  const auto refused = [&](const std::string& path, const char* rule = nullptr) {
    reader = GAMUT_EXCHANGE_STUDY;
    CHECK(gamut_exchange_identify(path.c_str(), &reader, &err) != 0);
    CHECK(reader == 0 && err.message[0] != '\0');
    if (rule != nullptr) {
      if (std::string(err.rule) != rule) {
        std::fprintf(stderr, "%s: wanted %s, got %s (%s)\n", path.c_str(), rule, err.rule, err.message);
      }
      CHECK(std::string(err.rule) == rule);
    }
  };
  refused(file("absent"));
  CHECK(gamut_exchange_identify(nullptr, &reader, nullptr) != 0 && reader == 0);

  const std::string study = file("observations.gamut");
  CHECK(gamut_exchange_create(fixture().get(), study.c_str(), &err) == 0);
  CHECK(gamut_exchange_identify(study.c_str(), nullptr, &err) != 0);
  CHECK(gamut_exchange_identify(study.c_str(), &reader, &err) == 0);
  CHECK(reader == GAMUT_EXCHANGE_STUDY && err.message[0] == '\0');
  // Labelled gamut/1, the study goes to the gamut/1 reader, which refuses it.
  refused(broken(study, "relabelled", [](hid_t f) { return text_attr(f, "/", "format", "gamut/1"); }),
          "E1");
  refused(broken(study, "future", [](hid_t f) { return text_attr(f, "/", "format", "gamut/3"); }),
          "X1");
  refused(broken(study, "unmarked_format", [](hid_t f) {
    return H5Adelete_by_name(f, "/", "format", H5P_DEFAULT) >= 0;
  }), "X1");
  // The retired draft marker alone, beside this format or beside gamut/1.
  refused(broken(study, "retired_marker", [](hid_t f) {
    return H5Adelete_by_name(f, "/", "format", H5P_DEFAULT) >= 0 &&
           text_attr(f, "/", "gamut_draft", "gamut-draft/2");
  }), "X1");
  refused(broken(study, "retired_beside", [](hid_t f) {
    return text_attr(f, "/", "gamut_draft", "gamut-draft/2");
  }), "X1");
  refused(broken(study, "retired_beside_original", [](hid_t f) {
    return text_attr(f, "/", "format", "gamut/1") &&
           text_attr(f, "/", "gamut_draft", "gamut-draft/2");
  }), "X1");
  // The value selects the reader, which decides its encoding.
  refused(broken(study, "variable_format", [](hid_t f) {
    return variable_text_attr(f, "/", "format", "gamut/2");
  }), "X4");
  refused(broken(study, "missing_row", [](hid_t f) {
    return H5Ldelete(f, "/row", H5P_DEFAULT) >= 0;
  }));
  const auto bad = broken(study, "wrong_quantity", [](hid_t f) {
    return text_attr(f, "/scalar_a", "gamut_kind", "edge");
  });
  CHECK(gamut_exchange_identify(bad.c_str(), &reader, nullptr) == 0);
  CHECK(reader == GAMUT_EXCHANGE_STUDY && opened(bad) == "X2");

  const std::string data = file("data.nc");
  gamut_file* out = nullptr;
  CHECK(gamut_create(data.c_str(), "tests", nullptr, nullptr, &out, &err) == 0);
  CHECK(gamut_declare_parameter(out, "x", "design", "1", GAMUT_FLOAT64, 1, 0, 1, "", &err) == 0);
  CHECK(gamut_close(out, &err) == 0);
  CHECK(gamut_exchange_identify(data.c_str(), &reader, &err) == 0);
  CHECK(reader == GAMUT_EXCHANGE_V1_DATA);
  std::string message;
  CHECK(opened(data, nullptr, &message) == "X1");
  CHECK(message == "\"" + data + "\" is gamut/1, and the exchange interface reads gamut/2 only. Use the "
                   "ordinary reader, which opens gamut/1 files");
  refused(broken(data, "unknown_kind", [](hid_t f) { return text_attr(f, "/", "kind", "other"); }),
          "E1");
  refused(broken(data, "other_format", [](hid_t f) { return text_attr(f, "/", "format", "other"); }),
          "X1");
  // A supported format with unexpected root attributes (kind, created)
  // fails the selected reader's layout check, not format identification.
  refused(broken(data, "relabelled_data", [](hid_t f) {
    return text_attr(f, "/", "format", "gamut/2");
  }), "X2");
  refused(broken(data, "retired_beside_data", [](hid_t f) {
    return text_attr(f, "/", "gamut_draft", "gamut-draft/2");
  }), "X1");
  // gamut/1 reads its format as a variable-length string too.
  const auto variable = broken(data, "variable_data", [](hid_t f) {
    return variable_text_attr(f, "/", "format", "gamut/1");
  });
  CHECK(gamut_exchange_identify(variable.c_str(), &reader, &err) == 0);
  CHECK(reader == GAMUT_EXCHANGE_V1_DATA);

  // The gamut/1 reader refuses a study by its format, whatever gamut/1
  // attributes it also carries.
  const auto v1_refuses = [&](const std::string& path) {
    gamut_file* in = nullptr;
    CHECK(gamut_open(path.c_str(), &in, &err) != 0);
    CHECK(std::string(err.rule) == "E1");
  };
  v1_refuses(study);
  v1_refuses(broken(study, "study_as_data", [](hid_t f) {
    return text_attr(f, "/", "kind", "data") && text_attr(f, "/", "writer", "tests") &&
           text_attr(f, "/", "gamut_draft", "gamut-draft/2");
  }));

  // Only the root declares a model here. Opening the same file must
  // not repeat the marking that identification already delivered.
  const auto model = broken(data, "model", [](hid_t f) {
    return text_attr(f, "/", "kind", "model") &&
           text_attr(f, "/", "portion_marking", "Example for the test team");
  });
  int notices = 0;
  gamut_set_marking_notice([](const char*, const char* text, void* context) {
    CHECK(std::strstr(text, "Example for the test team") != nullptr);
    ++*static_cast<int*>(context);
  }, &notices);
  CHECK(gamut_exchange_identify(model.c_str(), &reader, &err) == 0);
  CHECK(reader == GAMUT_EXCHANGE_V1_MODEL && notices == 1);
  gamut_file* in = nullptr;
  CHECK(gamut_open(model.c_str(), &in, &err) == 0);
  CHECK(gamut_close(in, &err) == 0 && notices == 1);
  gamut_set_marking_notice(nullptr, nullptr);
}

void test_file_rules() {
  const gamut_test::Writing old("3.0");
  Study s = fixture();
  gamut_error err;
  const std::string good = file("source.nc");
  CHECK(gamut_exchange_create(s.get(), good.c_str(), &err) == 0);
  std::string where;

  // The copying and editing alone break nothing.
  CHECK(opened(broken(good, "copy.nc", [](hid_t) { return true; })) == "ok");

  // X1: not a gamut/2 file.
  {
    const std::string path = file("not_hdf5.nc");
    std::ofstream(path) << "plain text\n";
    CHECK(opened(path) == "X1");
  }
  CHECK(opened(file("missing.nc")) == "X1");
  CHECK(opened(broken(good, "no_marker.nc", [](hid_t f) {
          return H5Adelete_by_name(f, "/", "format", H5P_DEFAULT) >= 0;
        })) == "X1");
  CHECK(opened(broken(good, "other_draft.nc", [](hid_t f) {
          return text_attr(f, "/", "format", "gamut/3");
        })) == "X1");
  CHECK(opened(broken(good, "original.nc", [](hid_t f) {
          return text_attr(f, "/", "format", "gamut/1");
        })) == "X1");
  CHECK(opened(broken(good, "retired_marker.nc", [](hid_t f) {
          return H5Adelete_by_name(f, "/", "format", H5P_DEFAULT) >= 0 &&
                 text_attr(f, "/", "gamut_draft", "gamut-draft/2");
        })) == "X1");
  CHECK(opened(broken(good, "retired_beside.nc", [](hid_t f) {
          return text_attr(f, "/", "gamut_draft", "gamut-draft/2");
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
  // The stored values are identical. A custom fill would give a real
  // measurement a second meaning.
  CHECK(opened(broken(good, "no_fill.nc", [](hid_t f) {
          return replace_scalar(f, "/scalar_b", H5T_IEEE_F64LE, 3, true, Storage::NoFill);
        })) == "ok");
  CHECK(opened(broken(good, "custom_zero.nc", [](hid_t f) {
          return replace_scalar(f, "/scalar_b", H5T_IEEE_F64LE, 3, true, Storage::CustomZero);
        })) == "X5");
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
  test_scale_attributes(good);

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
  const char* label = "x";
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
  keep(gamut_exchange_add_coordinate_axis(s, "axis_d", "s", v, 3, &err));
  keep(gamut_exchange_add_label_axis(s, "labels_d", &label, 1, &err));
  keep(gamut_exchange_add_quantity_on_axes(s, "scalar_e", "N", nullptr, nullptr, 0, v, 3, &err));
  keep(gamut_exchange_add_quantity_with_reasons(s, "scalar_f", "N", nullptr, nullptr, 0,
                                                 v, 3, nullptr, 0, &err));
  return got;
}

// One entry per builder exercised by builders_on.
const std::size_t kBuilders = 11;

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
  CHECK(builders_on(read.get(), &last) == std::vector<std::string>(kBuilders, "error"));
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
  CHECK(builders_on(read_batch.get(), nullptr) == std::vector<std::string>(kBuilders, "error"));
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

  // A layout of no rows read from a file makes a contract, which the
  // snapshot is a query for.
  raw = nullptr;
  CHECK(gamut_exchange_new(&raw, &err) == 0);
  Study layout = adopt(raw);
  CHECK(gamut_exchange_set_text(layout.get(), "marking", "public", &err) == 0);
  CHECK(gamut_exchange_set_rows(layout.get(), nullptr, 0, &err) == 0);
  CHECK(gamut_exchange_add_support(layout.get(), "support_a", "m", kSitesA.data(),
                                   count(kSitesA.size()), kPointsA.data(),
                                   count(kPointsA.size()), &err) == 0);
  CHECK(gamut_exchange_add_support(layout.get(), "support_b", "m", kSitesB.data(),
                                   count(kSitesB.size()), kPointsB.data(),
                                   count(kPointsB.size()), &err) == 0);
  CHECK(gamut_exchange_add_quantity(layout.get(), "field_a", "K", "support_a", nullptr, 0,
                                    &err) == 0);
  CHECK(gamut_exchange_add_quantity(layout.get(), "field_b", "K", "support_b", nullptr, 0,
                                    &err) == 0);
  const std::string layout_path = file("snapshot_layout.nc");
  CHECK(gamut_exchange_create(layout.get(), layout_path.c_str(), &err) == 0);
  raw = nullptr;
  CHECK(gamut_exchange_open(layout_path.c_str(), &raw, &err) == 0);
  Study read_layout = adopt(raw);
  if (read_layout == nullptr) return;
  const std::string model_path = file("snapshot_model.nc");
  const gamut_test::OneOperation op{"map", "test.map/1", {"field_a"}, {"field_b"}, nullptr};
  CHECK(gamut_test::create_contract(read_layout.get(), "fixture-model", 1, op, model_path,
                                    &err) == 0);
  const gamut_test::Contract model = gamut_test::open_contract(model_path, &err);
  const gamut_test::Request request =
      gamut_test::prepare_request(model.get(), read.get(), {3}, "fixture-forecast", 1, &err);
  CHECK(request != nullptr);
  const std::vector<double> field_b(4, 1.0);
  CHECK(gamut_test::publish_answers(request.get(), {{"field_b", field_b.data()}},
                                    file("snapshot_forecast.nc"), &err) == 0);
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

// --- fixed axes ---------------------------------------------------------------
// A support of two sites; freq, a coordinate axis, and component, a label
// axis, both of three positions, so only their identity tells them apart;
// one, an axis of one label; never, a coordinate axis of none; unused, a
// label axis of none that no quantity uses. Coordinates and labels are not
// sorted: the producer's order is kept.

const std::vector<int64_t> kAxisRows = {5, 6};
const std::vector<int64_t> kMeshSites = {20, 21};
const std::vector<double> kMeshPoints = {0, 0, 1, 0};
const std::vector<double> kFreq = {30, 10, 20};
const std::vector<const char*> kComponents = {"z", "x", "y"};

double as_double(std::size_t n) { return static_cast<double>(n); }

// [row, mesh, component, freq] in C order; each value spells its indices.
std::vector<double> stress_values(std::size_t rows) {
  std::vector<double> out;
  for (std::size_t r = 0; r < rows; ++r) {
    for (std::size_t s = 0; s < kMeshSites.size(); ++s) {
      for (std::size_t c = 0; c < kComponents.size(); ++c) {
        for (std::size_t f = 0; f < kFreq.size(); ++f) {
          out.push_back(1000 * as_double(r) + 100 * as_double(s) + 10 * as_double(c) +
                        as_double(f));
        }
      }
    }
  }
  return out;
}

// [row, freq] in C order.
std::vector<double> spectrum_values(std::size_t rows) {
  std::vector<double> out;
  for (std::size_t r = 0; r < rows; ++r) {
    for (std::size_t f = 0; f < kFreq.size(); ++f) out.push_back(10 * as_double(r) + as_double(f));
  }
  return out;
}

// One value per row: first, first + 1, ...
std::vector<double> per_row(std::size_t rows, double first) {
  std::vector<double> out;
  for (std::size_t r = 0; r < rows; ++r) out.push_back(first + as_double(r));
  return out;
}

int add_on_axes(gamut_exchange* s, const char* name, const char* units, const char* support,
                const std::vector<const char*>& axes, const std::vector<double>& values,
                gamut_error* err) {
  return gamut_exchange_add_quantity_on_axes(s, name, units, support, axes.data(),
                                             count(axes.size()), values.data(),
                                             count(values.size()), err);
}

Study axis_fixture(const std::vector<int64_t>& rows) {
  gamut_error err;
  gamut_exchange* raw = nullptr;
  CHECK(gamut_exchange_new(&raw, &err) == 0);
  Study s = adopt(raw);
  const std::size_t n = rows.size();
  const char* only = "only";
  CHECK(gamut_exchange_set_rows(s.get(), rows.data(), count(n), &err) == 0);
  CHECK(gamut_exchange_add_support(s.get(), "mesh", "m", kMeshSites.data(), 2, kMeshPoints.data(),
                                   4, &err) == 0);
  CHECK(gamut_exchange_add_coordinate_axis(s.get(), "freq", "Hz", kFreq.data(), 3, &err) == 0);
  CHECK(gamut_exchange_add_label_axis(s.get(), "component", kComponents.data(), 3, &err) == 0);
  CHECK(gamut_exchange_add_label_axis(s.get(), "one", &only, 1, &err) == 0);
  CHECK(gamut_exchange_add_coordinate_axis(s.get(), "never", "s", nullptr, 0, &err) == 0);
  CHECK(gamut_exchange_add_label_axis(s.get(), "unused", nullptr, 0, &err) == 0);
  CHECK(add_on_axes(s.get(), "plain", "1", nullptr, {}, per_row(n, 0.5), &err) == 0);
  CHECK(add_on_axes(s.get(), "spectrum", "Pa", nullptr, {"freq"}, spectrum_values(n), &err) == 0);
  CHECK(add_on_axes(s.get(), "stress", "Pa", "mesh", {"component", "freq"}, stress_values(n),
                    &err) == 0);
  CHECK(add_on_axes(s.get(), "single", "K", nullptr, {"one"}, per_row(n, 0.25), &err) == 0);
  CHECK(add_on_axes(s.get(), "nothing", "K", "mesh", {"never"}, {}, &err) == 0);
  return s;
}

int64_t axis_index(const gamut_exchange* s, const char* name, int expected_kind,
                   const char* units, std::size_t length) {
  gamut_error err;
  int64_t index = -1, n = -1;
  int kind = 0;
  char got_units[GAMUT_EXCHANGE_NAME_SIZE];
  CHECK(gamut_exchange_find(s, GAMUT_EXCHANGE_AXES, name, &index, &err) == 0);
  CHECK(gamut_exchange_axis(s, index, nullptr, 0, &kind, got_units, sizeof got_units, &n, &err) ==
        0);
  CHECK(kind == expected_kind && std::string(got_units) == units && n == count(length));
  return index;
}

void check_coordinate_axis(const gamut_exchange* s, const char* name, const char* units,
                           const std::vector<double>& coordinates) {
  gamut_error err;
  const int64_t index =
      axis_index(s, name, GAMUT_EXCHANGE_COORDINATES, units, coordinates.size());
  std::vector<double> got(coordinates.size());
  CHECK(gamut_exchange_axis_coordinates(s, index, got.data(), count(got.size()), &err) == 0);
  CHECK(got == coordinates);
  CHECK(outcome(gamut_exchange_axis_label(s, index, 0, nullptr, 0, nullptr, &err), err) ==
        "error");
}

void check_label_axis(const gamut_exchange* s, const char* name,
                      const std::vector<const char*>& labels) {
  gamut_error err;
  const int64_t index = axis_index(s, name, GAMUT_EXCHANGE_LABELS, "", labels.size());
  for (std::size_t k = 0; k < labels.size(); ++k) {
    char label[GAMUT_EXCHANGE_NAME_SIZE];
    std::size_t length = 0;
    CHECK(gamut_exchange_axis_label(s, index, count(k), label, sizeof label, &length, &err) == 0);
    CHECK(std::string(label) == labels[k] && length == std::strlen(labels[k]));
  }
  CHECK(outcome(gamut_exchange_axis_label(s, index, count(labels.size()), nullptr, 0, nullptr,
                                          &err), err) == "error");
  CHECK(outcome(gamut_exchange_axis_coordinates(s, index, nullptr, 0, &err), err) == "error");
}

struct Dim {
  int role;
  std::string name;
  int64_t extent;
};

const int kRowDim = GAMUT_EXCHANGE_ROW_DIMENSION;
const int kSiteDim = GAMUT_EXCHANGE_SITE_DIMENSION;
const int kAxisDim = GAMUT_EXCHANGE_AXIS_DIMENSION;

// The quantity `name` has the support `support`, exactly the dimensions
// `dims`, in order, and the values `values`.
void check_shape(const gamut_exchange* s, const char* name, const char* support,
                 const std::vector<Dim>& dims, const std::vector<double>& values) {
  gamut_error err;
  int64_t index = -1, rank = -1, n = -1;
  char got_support[GAMUT_EXCHANGE_NAME_SIZE];
  CHECK(gamut_exchange_find(s, GAMUT_EXCHANGE_QUANTITIES, name, &index, &err) == 0);
  CHECK(gamut_exchange_quantity_info(s, index, nullptr, 0, nullptr, 0, got_support,
                                     sizeof got_support, &rank, &n, &err) == 0);
  CHECK(std::string(got_support) == support);
  CHECK(rank == count(dims.size()) && n == count(values.size()));
  for (std::size_t d = 0; d < dims.size(); ++d) {
    int role = 0;
    int64_t extent = -1;
    char dim[GAMUT_EXCHANGE_NAME_SIZE];
    CHECK(gamut_exchange_quantity_dimension(s, index, count(d), &role, dim, sizeof dim, &extent,
                                            &err) == 0);
    CHECK(role == dims[d].role && dims[d].name == dim && extent == dims[d].extent);
  }
  CHECK(outcome(gamut_exchange_quantity_dimension(s, index, rank, nullptr, nullptr, 0, nullptr,
                                                  &err), err) == "error");
  std::vector<double> got(values.size());
  CHECK(gamut_exchange_quantity_values(s, index, got.data(), count(got.size()), &err) == 0);
  CHECK(got == values);
}

void check_axis_fixture(const gamut_exchange* s, std::size_t rows) {
  gamut_error err;
  int64_t n = -1;
  CHECK(gamut_exchange_count(s, GAMUT_EXCHANGE_AXES, &n, &err) == 0 && n == 5);
  check_coordinate_axis(s, "freq", "Hz", kFreq);
  check_label_axis(s, "component", kComponents);
  check_label_axis(s, "one", {"only"});
  check_coordinate_axis(s, "never", "s", {});
  check_label_axis(s, "unused", {});

  const int64_t r = count(rows);
  check_shape(s, "plain", "", {{kRowDim, "row", r}}, per_row(rows, 0.5));
  check_shape(s, "spectrum", "", {{kRowDim, "row", r}, {kAxisDim, "freq", 3}},
              spectrum_values(rows));
  check_shape(s, "stress", "mesh",
              {{kRowDim, "row", r}, {kSiteDim, "mesh", 2}, {kAxisDim, "component", 3},
               {kAxisDim, "freq", 3}},
              stress_values(rows));
  check_shape(s, "single", "", {{kRowDim, "row", r}, {kAxisDim, "one", 1}}, per_row(rows, 0.25));
  check_shape(s, "nothing", "mesh",
              {{kRowDim, "row", r}, {kSiteDim, "mesh", 2}, {kAxisDim, "never", 0}}, {});

  // The scalar and node call describes a quantity without fixed axes and
  // refuses every other, even one whose axes have one position or none.
  int64_t index = -1;
  CHECK(gamut_exchange_find(s, GAMUT_EXCHANGE_QUANTITIES, "plain", &index, &err) == 0);
  CHECK(gamut_exchange_quantity(s, index, nullptr, 0, nullptr, 0, nullptr, 0, &n, &err) == 0);
  CHECK(n == r);
  for (const char* other : {"spectrum", "stress", "single", "nothing"}) {
    CHECK(gamut_exchange_find(s, GAMUT_EXCHANGE_QUANTITIES, other, &index, &err) == 0);
    CHECK(outcome(gamut_exchange_quantity(s, index, nullptr, 0, nullptr, 0, nullptr, 0, &n, &err),
                  err) == "error");
  }
}

// A string attribute as stored, without its padding; "(absent)" without one.
std::string stored_text(hid_t f, const char* object, const char* name) {
  if (H5Aexists_by_name(f, object, name, H5P_DEFAULT) <= 0) return "(absent)";
  const hid_t a = H5Aopen_by_name(f, object, name, H5P_DEFAULT, H5P_DEFAULT);
  const hid_t type = a >= 0 ? H5Aget_type(a) : -1;
  std::string out(type >= 0 ? H5Tget_size(type) : 0, '\0');
  const bool ok = type >= 0 && H5Aread(a, type, &out[0]) >= 0;
  if (type >= 0) H5Tclose(type);
  if (a >= 0) H5Aclose(a);
  return ok ? std::string(out.c_str()) : std::string("(unreadable)");
}

// The extents of the dataset `name`.
std::vector<hsize_t> extents_of(hid_t f, const char* name) {
  const hid_t d = H5Dopen2(f, name, H5P_DEFAULT);
  const hid_t space = d >= 0 ? H5Dget_space(d) : -1;
  const int rank = space >= 0 ? H5Sget_simple_extent_ndims(space) : 0;
  std::vector<hsize_t> out(rank > 0 ? static_cast<std::size_t>(rank) : 0);
  if (rank > 0) H5Sget_simple_extent_dims(space, out.data(), nullptr);
  if (space >= 0) H5Sclose(space);
  if (d >= 0) H5Dclose(d);
  return out;
}

// Built, written, read and written again, with rows and with none: every
// axis, position, rank and extent the same, including those of 1 and 0.
void test_axes_roundtrip() {
  gamut_error err;
  for (const std::vector<int64_t>& rows : {kAxisRows, std::vector<int64_t>()}) {
    const std::string tag = rows.empty() ? "no_rows" : "rows";
    Study s = axis_fixture(rows);
    check_axis_fixture(s.get(), rows.size());
    const std::string path = file("axes_" + tag + ".nc");
    CHECK(gamut_exchange_create(s.get(), path.c_str(), &err) == 0);
    gamut_exchange* raw = nullptr;
    CHECK(gamut_exchange_open(path.c_str(), &raw, &err) == 0);
    Study read = adopt(raw);
    if (read == nullptr) continue;
    check_axis_fixture(read.get(), rows.size());
    const std::string again = file("axes_" + tag + "_again.nc");
    CHECK(gamut_exchange_create(read.get(), again.c_str(), &err) == 0);
    raw = nullptr;
    CHECK(gamut_exchange_open(again.c_str(), &raw, &err) == 0);
    Study reread = adopt(raw);
    if (reread != nullptr) check_axis_fixture(reread.get(), rows.size());
  }

  // On disk: each axis a coordinate variable in the producer's order, with
  // its units or its labels; the fixed axes declared in order on the
  // quantities that have them, and only there.
  const hid_t f = H5Fopen(file("axes_rows.nc").c_str(), H5F_ACC_RDONLY, H5P_DEFAULT);
  CHECK(f >= 0);
  if (f < 0) return;
  CHECK(stored_text(f, "/freq", "gamut_kind") == "coordinates");
  CHECK(stored_text(f, "/freq", "units") == "Hz");
  CHECK(stored_text(f, "/component", "gamut_kind") == "labels");
  CHECK(stored_text(f, "/component", "gamut_labels") == "z/x/y");
  CHECK(stored_text(f, "/component", "units") == "(absent)");
  CHECK(stored_text(f, "/unused", "gamut_labels").empty());
  CHECK(stored_text(f, "/stress", "gamut_axes") == "component/freq");
  CHECK(stored_text(f, "/plain", "gamut_axes") == "(absent)");
  // A scalar has one value per row; a row quantity with fixed axes is an
  // array, even on one axis of length 1.
  CHECK(stored_text(f, "/plain", "gamut_kind") == "scalar");
  CHECK(stored_text(f, "/spectrum", "gamut_kind") == "array");
  CHECK(stored_text(f, "/single", "gamut_kind") == "array");
  CHECK(stored_text(f, "/stress", "gamut_kind") == "node");
  CHECK(stored_text(f, "/nothing", "gamut_kind") == "node");
  CHECK(extents_of(f, "/stress") == std::vector<hsize_t>({2, 2, 3, 3}));
  CHECK(extents_of(f, "/single") == std::vector<hsize_t>({2, 1}));
  CHECK(extents_of(f, "/nothing") == std::vector<hsize_t>({2, 2, 0}));
  std::vector<double> freq(3);
  const hid_t d = H5Dopen2(f, "/freq", H5P_DEFAULT);
  CHECK(d >= 0 && H5DSis_scale(d) > 0);
  CHECK(d >= 0 && H5Dread(d, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, freq.data()) >= 0);
  CHECK(freq == kFreq);
  if (d >= 0) H5Dclose(d);
  H5Fclose(f);
}

void test_axis_rules() {
  const gamut_test::Writing old("3.0");
  Study s = axis_fixture(kAxisRows);
  gamut_error err;
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const double inf = std::numeric_limits<double>::infinity();
  const auto coordinates = [&](const char* name, const char* units, std::vector<double> c) {
    return outcome(gamut_exchange_add_coordinate_axis(s.get(), name, units, c.data(),
                                                      count(c.size()), &err), err);
  };
  const auto labels = [&](const char* name, std::vector<const char*> l) {
    return outcome(gamut_exchange_add_label_axis(s.get(), name, l.data(), count(l.size()), &err),
                   err);
  };
  const auto on_axes = [&](const char* support, std::vector<const char*> axes, std::size_t n) {
    return outcome(add_on_axes(s.get(), "q", "1", support, axes, std::vector<double>(n, 1.0), &err),
                   err);
  };

  // Coordinates: finite, unique as numbers, with units; a name of their own.
  CHECK(coordinates("a", "s", {1, 2, 1}) == "X7");
  CHECK(std::string(err.path) == "axis/a");
  CHECK(coordinates("a", "s", {0.0, -0.0}) == "X7");
  CHECK(coordinates("a", "s", {1, nan}) == "X8");
  CHECK(coordinates("a", "s", {1, -inf}) == "X8");
  CHECK(coordinates("a", "s", {kNcFillDouble}) == "X8");
  CHECK(coordinates("a", "", {1}) == "X9");
  CHECK(coordinates("a", nullptr, {1}) == "X9");
  CHECK(coordinates("a", "m//s", {1}) == "X9");
  CHECK(coordinates("mesh", "s", {1}) == "X3");
  CHECK(coordinates("stress", "s", {1}) == "X3");
  CHECK(coordinates("freq", "s", {1}) == "X3");
  CHECK(coordinates("row", "s", {1}) == "X3");
  CHECK(coordinates("gamut_a", "s", {1}) == "X3");
  CHECK(coordinates("a/b", "s", {1}) == "X3");
  // The count is checked before the one coordinate given is read past.
  const double one = 1;
  CHECK(outcome(gamut_exchange_add_coordinate_axis(s.get(), "huge", "s", &one, int64_t(1) << 40,
                                                   &err), err) == "X11");

  // Labels: unique legal names of 1 to 64 bytes, so never holding '/'; a
  // label names no object, so row and gamut_ are labels.
  const std::string longest(64, 'k');
  const std::string over(65, 'k');
  CHECK(labels("l", {"x", "y", "x"}) == "X7");
  CHECK(std::string(err.path) == "axis/l");
  CHECK(labels("l", {"x", "y/z"}) == "X3");
  CHECK(labels("l", {"x", ""}) == "X3");
  CHECK(labels("l", {"two words"}) == "X3");
  CHECK(labels("l", {over.c_str()}) == "X3");
  CHECK(labels("l", {"x", nullptr}) == "error");
  CHECK(outcome(gamut_exchange_add_label_axis(s.get(), "l", nullptr, 2, &err), err) == "error");
  CHECK(outcome(gamut_exchange_add_label_axis(s.get(), "l", kComponents.data(), 257, &err), err) ==
        "X11");
  CHECK(labels("l", {longest.c_str(), "row", "gamut_x", "1"}) == "ok");

  // Fixed axes: axes of the study, each once, with a value for every
  // position; a support is not an axis.
  CHECK(on_axes(nullptr, {"nowhere"}, 2) == "X3");
  CHECK(std::string(err.path) == "quantity/q");
  CHECK(on_axes(nullptr, {"mesh"}, 4) == "X3");
  CHECK(on_axes("mesh", {"freq", "freq"}, 36) == "X3");
  CHECK(on_axes(nullptr, {"freq", "component"}, 17) == "X5");
  CHECK(on_axes("mesh", {"freq"}, 11) == "X5");
  CHECK(on_axes(nullptr, {"freq", nullptr}, 18) == "error");
  std::vector<double> with_nan(6, 1.0);
  with_nan[5] = nan;
  CHECK(outcome(add_on_axes(s.get(), "q", "1", nullptr, {"freq"}, with_nan, &err), err) == "X8");

  // Every refusal left the study as it was, with the one axis accepted.
  int64_t n = -1;
  CHECK(gamut_exchange_count(s.get(), GAMUT_EXCHANGE_AXES, &n, &err) == 0 && n == 6);
  CHECK(gamut_exchange_count(s.get(), GAMUT_EXCHANGE_QUANTITIES, &n, &err) == 0 && n == 5);

  // Counts: 64 axes and not 65; 8 fixed axes on a quantity and not 9.
  gamut_exchange* raw = nullptr;
  CHECK(gamut_exchange_new(&raw, &err) == 0);
  Study t = adopt(raw);
  const int64_t row = 0;
  CHECK(gamut_exchange_set_rows(t.get(), &row, 1, &err) == 0);
  std::vector<std::string> names;
  for (std::size_t k = 0; k < 64; ++k) names.push_back("a" + std::to_string(k));
  for (const std::string& name : names) {
    CHECK(gamut_exchange_add_coordinate_axis(t.get(), name.c_str(), "1", &one, 1, &err) == 0);
  }
  CHECK(outcome(gamut_exchange_add_coordinate_axis(t.get(), "a64", "1", &one, 1, &err), err) ==
        "X11");
  std::vector<const char*> nine;
  for (std::size_t k = 0; k < 9; ++k) nine.push_back(names[k].c_str());
  const std::vector<const char*> eight(nine.begin(), nine.end() - 1);
  CHECK(add_on_axes(t.get(), "eight", "1", nullptr, eight, {1.0}, &err) == 0);
  CHECK(outcome(add_on_axes(t.get(), "nine", "1", nullptr, nine, {1.0}, &err), err) == "X11");

  // The nonzero extents are bounded with no rows: three axes of 2^10
  // positions make 2^30, refused though the quantity holds no values, and an
  // axis with no positions, early or late, hides none of it.
  raw = nullptr;
  CHECK(gamut_exchange_new(&raw, &err) == 0);
  Study u = adopt(raw);
  std::vector<double> kilo(1024);
  for (std::size_t k = 0; k < kilo.size(); ++k) kilo[k] = as_double(k);
  for (const char* name : {"k0", "k1", "k2"}) {
    CHECK(gamut_exchange_add_coordinate_axis(u.get(), name, "1", kilo.data(), 1024, &err) == 0);
  }
  CHECK(gamut_exchange_add_coordinate_axis(u.get(), "none", "1", nullptr, 0, &err) == 0);
  CHECK(outcome(add_on_axes(u.get(), "cube", "1", nullptr, {"k0", "k1", "k2"}, {}, &err), err) ==
        "X11");
  CHECK(std::string(err.path) == "quantity/cube");
  CHECK(outcome(add_on_axes(u.get(), "hollow", "1", nullptr, {"k0", "k1", "k2", "none"}, {}, &err),
                err) == "X11");
  CHECK(outcome(add_on_axes(u.get(), "hollow", "1", nullptr, {"none", "k0", "k1", "k2"}, {}, &err),
                err) == "X11");
  CHECK(add_on_axes(u.get(), "square", "1", nullptr, {"k0", "k1"}, {}, &err) == 0);
  CHECK(add_on_axes(u.get(), "flat", "1", nullptr, {"none", "k0", "k1"}, {}, &err) == 0);
}

// The rows count among the nonzero extents. With one row, axes of 2^14 + 1
// and 2^14 and an empty one, early or late, are refused as they are added,
// before any value is read; 2^14 x 2^14 fits exactly, writes and reads
// back, and the same with two rows does not.
void test_hidden_by_zero() {
  const gamut_test::Writing old("3.0");
  gamut_error err;
  const std::size_t side = std::size_t(1) << 14;
  std::vector<double> positions(side + 1);
  for (std::size_t k = 0; k < positions.size(); ++k) positions[k] = as_double(k);
  const auto study = [&](const std::vector<int64_t>& rows) {
    gamut_exchange* raw = nullptr;
    CHECK(gamut_exchange_new(&raw, &err) == 0);
    Study s = adopt(raw);
    CHECK(gamut_exchange_set_rows(s.get(), rows.data(), count(rows.size()), &err) == 0);
    CHECK(gamut_exchange_add_coordinate_axis(s.get(), "over", "1", positions.data(),
                                             count(side + 1), &err) == 0);
    CHECK(gamut_exchange_add_coordinate_axis(s.get(), "side", "1", positions.data(), count(side),
                                             &err) == 0);
    CHECK(gamut_exchange_add_coordinate_axis(s.get(), "again", "1", positions.data(),
                                             count(side), &err) == 0);
    CHECK(gamut_exchange_add_coordinate_axis(s.get(), "none", "1", nullptr, 0, &err) == 0);
    return s;
  };
  const double never_read = 0;
  const auto add = [&](gamut_exchange* s, const std::vector<const char*>& axes) {
    // A count of 0 with a pointer the call must not need.
    return outcome(gamut_exchange_add_quantity_on_axes(s, "q", "1", nullptr, axes.data(),
                                                       count(axes.size()), &never_read, 0, &err),
                   err);
  };

  Study one = study({0});
  CHECK(add(one.get(), {"over", "side", "none"}) == "X11");
  CHECK(std::string(err.path) == "quantity/q");
  CHECK(add(one.get(), {"none", "over", "side"}) == "X11");
  CHECK(add(one.get(), {"over", "none", "side"}) == "X11");
  int64_t n = -1;
  CHECK(gamut_exchange_count(one.get(), GAMUT_EXCHANGE_QUANTITIES, &n, &err) == 0 && n == 0);
  CHECK(add(one.get(), {"none", "side", "again"}) == "ok");
  const std::string path = file("hidden_by_zero.nc");
  CHECK(gamut_exchange_create(one.get(), path.c_str(), &err) == 0);
  CHECK(opened(path) == "ok");

  Study two = study({0, 1});
  CHECK(add(two.get(), {"side", "again", "none"}) == "X11");
  CHECK(add(two.get(), {"none", "side", "again"}) == "X11");
}

void test_axis_file_rules() {
  const gamut_test::Writing old("3.0");
  Study s = axis_fixture(kAxisRows);
  gamut_error err;
  const std::string good = file("axes_source.nc");
  CHECK(gamut_exchange_create(s.get(), good.c_str(), &err) == 0);
  std::string where;
  CHECK(opened(broken(good, "axes_copy.nc", [](hid_t) { return true; })) == "ok");

  // X6: component and freq both have three positions. Swapping the
  // attachments, or the declaration alone, keeps every extent and is
  // refused by the identity of the scales.
  CHECK(opened(broken(good, "swapped_axes.nc", [](hid_t f) {
          return reattach(f, "/stress", "/component", "/freq", 2) &&
                 reattach(f, "/stress", "/freq", "/component", 3);
        }), &where) == "X6");
  CHECK(where == "quantity/stress");
  CHECK(opened(broken(good, "swapped_declaration.nc", [](hid_t f) {
          return text_attr(f, "/stress", "gamut_axes", "freq/component");
        }), &where) == "X6");
  CHECK(where == "quantity/stress");
  CHECK(opened(broken(good, "spectrum_on_component.nc", [](hid_t f) {
          return reattach(f, "/spectrum", "/freq", "/component", 1);
        }), &where) == "X6");
  CHECK(where == "quantity/spectrum");

  // The declaration: axes that exist, each once, matching the rank.
  CHECK(opened(broken(good, "unknown_axis.nc", [](hid_t f) {
          return text_attr(f, "/stress", "gamut_axes", "component/nowhere");
        }), &where) == "X3");
  CHECK(where == "quantity/stress");
  CHECK(opened(broken(good, "axis_twice.nc", [](hid_t f) {
          return text_attr(f, "/stress", "gamut_axes", "freq/freq") &&
                 reattach(f, "/stress", "/component", "/freq", 2);
        }), &where) == "X3");
  CHECK(where == "quantity/stress");
  CHECK(opened(broken(good, "empty_declaration.nc", [](hid_t f) {
          return text_attr(f, "/stress", "gamut_axes", "");
        })) == "X2");
  CHECK(opened(broken(good, "undeclared.nc", [](hid_t f) {
          return H5Adelete_by_name(f, "/stress", "gamut_axes", H5P_DEFAULT) >= 0;
        })) == "X5");

  // The kind and the declaration agree: a scalar declares no fixed axes, an
  // array one or more.
  CHECK(opened(broken(good, "declared_on_plain.nc", [](hid_t f) {
          return text_attr(f, "/plain", "gamut_axes", "freq");
        }), &where) == "X2");
  CHECK(where == "quantity/plain");
  CHECK(opened(broken(good, "array_undeclared.nc", [](hid_t f) {
          return H5Adelete_by_name(f, "/spectrum", "gamut_axes", H5P_DEFAULT) >= 0;
        }), &where) == "X2");
  CHECK(where == "quantity/spectrum");
  CHECK(opened(broken(good, "array_as_scalar.nc", [](hid_t f) {
          return text_attr(f, "/spectrum", "gamut_kind", "scalar");
        }), &where) == "X2");
  CHECK(where == "quantity/spectrum");
  CHECK(opened(broken(good, "scalar_as_array.nc", [](hid_t f) {
          return text_attr(f, "/plain", "gamut_kind", "array");
        }), &where) == "X2");
  CHECK(where == "quantity/plain");

  // The positions: coordinates unique and finite, label positions 0 to
  // n - 1 in order.
  const double thirty = 30;
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const int64_t five = 5;
  CHECK(opened(broken(good, "repeated_coordinate.nc", [&](hid_t f) {
          return poke(f, "/freq", 2, H5T_NATIVE_DOUBLE, &thirty);
        }), &where) == "X7");
  CHECK(where == "axis/freq");
  CHECK(opened(broken(good, "nan_coordinate.nc", [&](hid_t f) {
          return poke(f, "/freq", 1, H5T_NATIVE_DOUBLE, &nan);
        }), &where) == "X8");
  CHECK(where == "axis/freq");
  CHECK(opened(broken(good, "label_position.nc", [&](hid_t f) {
          return poke(f, "/component", 1, H5T_NATIVE_INT64, &five);
        }), &where) == "X7");
  CHECK(where == "axis/component");

  // The labels: one per position, each legal, none twice, always present.
  const auto labels_as = [&](const char* name, const char* object, const std::string& joined) {
    return opened(broken(good, name, [&](hid_t f) {
                    return text_attr(f, object, "gamut_labels", joined);
                  }), &where);
  };
  CHECK(labels_as("fewer_labels.nc", "/component", "z/x") == "X5");
  CHECK(where == "axis/component");
  CHECK(labels_as("trailing_separator.nc", "/component", "z/x/y/") == "X5");
  CHECK(labels_as("no_label_for_one.nc", "/one", "") == "X5");
  CHECK(labels_as("empty_label.nc", "/component", "z//y") == "X3");
  CHECK(labels_as("repeated_label.nc", "/component", "z/x/z") == "X7");
  CHECK(labels_as("label_for_unused.nc", "/unused", "a") == "X5");
  CHECK(opened(broken(good, "no_labels.nc", [](hid_t f) {
          return H5Adelete_by_name(f, "/component", "gamut_labels", H5P_DEFAULT) >= 0;
        }), &where) == "X2");
  CHECK(where == "axis/component");

  // Units on a coordinate axis, never on a label axis; the kind decides the
  // type, so positions are not coordinates.
  CHECK(opened(broken(good, "no_axis_units.nc", [](hid_t f) {
          return H5Adelete_by_name(f, "/freq", "units", H5P_DEFAULT) >= 0;
        }), &where) == "X9");
  CHECK(where == "axis/freq");
  CHECK(opened(broken(good, "bad_axis_units.nc", [](hid_t f) {
          return text_attr(f, "/freq", "units", "m//s");
        })) == "X9");
  CHECK(opened(broken(good, "units_on_labels.nc", [](hid_t f) {
          return text_attr(f, "/component", "units", "1");
        }), &where) == "X2");
  CHECK(opened(broken(good, "labels_on_coordinates.nc", [](hid_t f) {
          return text_attr(f, "/freq", "gamut_labels", "a/b/c");
        })) == "X2");
  CHECK(opened(broken(good, "positions_as_coordinates.nc", [](hid_t f) {
          return H5Adelete_by_name(f, "/component", "gamut_labels", H5P_DEFAULT) >= 0 &&
                 text_attr(f, "/component", "gamut_kind", "coordinates") &&
                 text_attr(f, "/component", "units", "1");
        }), &where) == "X4");
  CHECK(where == "axis/component");
  CHECK(opened(broken(good, "mislabeled_axis.nc", [](hid_t f) {
          return text_attr(f, "/freq", "NAME", "frequency");
        }), &where) == "X6");
  CHECK(where == "axis/freq");
}

}  // namespace

int main() {
  H5Eset_auto2(H5E_DEFAULT, nullptr, nullptr);
  const gamut_test::ScratchDir dir("exchange_test_files");
  g_dir = &dir;
  test_roundtrip();
  test_buffers();
  test_study_rules();
  test_identify();
  test_file_rules();
  test_text_limits();
  test_empty_support();
  test_many_values();
  test_opened_read_only();
  test_shared_lock();
  test_axes_roundtrip();
  test_axis_rules();
  test_hidden_by_zero();
  test_axis_file_rules();
  std::printf("exchange_tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
