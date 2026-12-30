// New revisions of gamut/2 studies through the C interface
// (formats/gamut2/SPEC.md section 6): a base and a batch compose into
// a new file, and a batch that does not compose is refused with its rule and
// leaves nothing behind. New studies and contracts are published the same way
// (section 6.3), refusals included. Changing supports are composed in the
// core, their catalogs remapped by instance ID, and once through the C
// interface. Two internal seams are checked directly: the size preflight, at
// limits no test can afford to allocate, and the tidying after publication,
// whose failures no C call can cause on demand.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "gamut/exchange.h"
#include "one_operation.hpp"
#include "publish.hpp"
#include "revision.hpp"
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
using Pairs = std::vector<std::pair<int64_t, int64_t>>;

std::string outcome(int status, const gamut_error& err) {
  if (status == 0) return "ok";
  return err.rule[0] == '\0' ? std::string("error") : std::string(err.rule);
}

// This run's own directory, set by main.
const gamut_test::ScratchDir* g_dir = nullptr;

std::string file(const std::string& name) { return g_dir->file(name); }

int64_t count(std::size_t n) { return static_cast<int64_t>(n); }
std::size_t size_of(int64_t n) { return static_cast<std::size_t>(n); }

const int64_t kBig = (int64_t(1) << 53) + 1;

// --- building studies -------------------------------------------------------
// Two supports of three sites each, so only their site IDs tell them apart;
// the points by site ID. A row's measurements depend on its ID (or the ID it
// is measured as) and the site alone, so values can be checked site by site
// in any order.

using Table = std::map<int64_t, std::pair<double, double>>;
const Table kLeft = {{1, {0, 0}}, {2, {1, 0}}, {3, {0, 1}}};
const Table kRight = {{4, {5, 0}}, {5, {6, 0}}, {6, {5, 1}}};

double as_double(int64_t v) { return static_cast<double>(v); }
double load(int64_t row, int64_t) { return 1.5 * as_double(row % 1000); }
double temp(int64_t row, int64_t site) {
  return 300 + as_double(row % 1000) + 0.25 * as_double(site);
}
double flux(int64_t row, int64_t site) { return -2 * as_double(row % 1000) + as_double(site); }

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

// A study; by default a batch of the base's schema with no rows.
struct Spec {
  const char* file_id = nullptr;
  int64_t revision = 0;   // 0: none
  int64_t parent = 0;     // 0: none
  const char* note = nullptr;
  const char* marking = "internal";
  std::vector<int64_t> rows;
  std::vector<int64_t> measured_as;   // empty: each row as itself
  std::vector<int64_t> left = {1, 2, 3};
  std::vector<int64_t> right = {4, 5, 6};
  const char* left_units = "m";
  bool moved = false;                 // the first site of left moves
  const char* temp_units = "K";
  const char* temp_support = "left";  // "": a scalar
  bool with_flux = true;
  bool with_extra = false;
  bool with_pairs = true;
  const char* pairs_from = "left";
  const char* pairs_to = "right";
  Pairs pairs = {{1, 6}, {2, 5}, {3, 4}};
};

Spec base_spec() {
  Spec s;
  s.file_id = "lineage";
  s.revision = 3;
  s.parent = 2;
  s.note = "base note";
  s.rows = {7, kBig};
  return s;
}

// Two new rows; both supports and the claim listed in other orders than the
// base's, each its own way.
Spec batch_spec() {
  Spec s;
  s.rows = {11, 12};
  s.left = {3, 1, 2};
  s.right = {5, 6, 4};
  s.pairs = {{3, 4}, {1, 6}, {2, 5}};
  return s;
}

void add_support(gamut_exchange* s, const char* name, const char* units,
                 const std::vector<int64_t>& sites, const Table& table, bool moved) {
  std::vector<double> points;
  for (const int64_t id : sites) {
    const auto at = table.find(id);
    const std::pair<double, double> p = at == table.end() ? std::make_pair(100 + as_double(id), 0.0)
                                                          : at->second;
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
  if (spec.revision) {
    CHECK(gamut_exchange_set_revision(s.get(), spec.revision, spec.parent != 0, spec.parent,
                                      &err) == 0);
  }
  if (spec.note) CHECK(gamut_exchange_set_text(s.get(), "note", spec.note, &err) == 0);
  if (spec.marking) CHECK(gamut_exchange_set_text(s.get(), "marking", spec.marking, &err) == 0);
  CHECK(gamut_exchange_set_rows(s.get(), spec.rows.data(), count(spec.rows.size()), &err) == 0);
  add_support(s.get(), "left", spec.left_units, spec.left, kLeft, spec.moved);
  add_support(s.get(), "right", "m", spec.right, kRight, false);

  const std::vector<int64_t>& rows = spec.measured_as.empty() ? spec.rows : spec.measured_as;
  add_quantity(s.get(), "load", "N", nullptr, values(rows, {}, load));
  const std::string on = spec.temp_support;
  const std::vector<int64_t> none;
  const std::vector<int64_t>& temp_sites =
      on.empty() ? none : (on == "left" ? spec.left : spec.right);
  add_quantity(s.get(), "temp", spec.temp_units, spec.temp_support,
               values(rows, temp_sites, temp));
  if (spec.with_flux) add_quantity(s.get(), "flux", "W", "right", values(rows, spec.right, flux));
  if (spec.with_extra) add_quantity(s.get(), "extra", "1", nullptr, values(rows, {}, load));
  if (spec.with_pairs) {
    std::vector<int64_t> from, to;
    for (const auto& p : spec.pairs) {
      from.push_back(p.first);
      to.push_back(p.second);
    }
    CHECK(gamut_exchange_add_correspondence(s.get(), "left_right", spec.pairs_from, spec.pairs_to,
                                            from.data(), to.data(), count(from.size()),
                                            &err) == 0);
  }
  return s;
}

Study open_study(const std::string& path) {
  gamut_error err;
  gamut_exchange* raw = nullptr;
  CHECK(gamut_exchange_open(path.c_str(), &raw, &err) == 0);
  return Study(raw, gamut_exchange_release);
}

// --- inspecting ---------------------------------------------------------------

std::vector<int64_t> rows_of(const gamut_exchange* s) {
  gamut_error err;
  int64_t n = 0;
  CHECK(gamut_exchange_rows(s, nullptr, 0, &n, &err) == 0);
  std::vector<int64_t> ids(size_of(n));
  CHECK(gamut_exchange_rows(s, ids.data(), n, &n, &err) == 0);
  return ids;
}

std::vector<int64_t> sites_of(const gamut_exchange* s, const char* name,
                              std::vector<double>* points = nullptr) {
  gamut_error err;
  int64_t index = -1, n = 0;
  CHECK(gamut_exchange_find(s, GAMUT_EXCHANGE_SUPPORTS, name, &index, &err) == 0);
  CHECK(gamut_exchange_support(s, index, nullptr, 0, nullptr, 0, &n, &err) == 0);
  std::vector<int64_t> ids(size_of(n));
  std::vector<double> xy(2 * size_of(n));
  CHECK(gamut_exchange_support_sites(s, index, ids.data(), n, xy.data(), 2 * n, &err) == 0);
  if (points != nullptr) *points = xy;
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

Pairs pairs_of(const gamut_exchange* s, const char* name) {
  gamut_error err;
  int64_t index = -1, n = 0;
  CHECK(gamut_exchange_find(s, GAMUT_EXCHANGE_CORRESPONDENCES, name, &index, &err) == 0);
  CHECK(gamut_exchange_correspondence(s, index, nullptr, 0, nullptr, 0, nullptr, 0, &n, &err) ==
        0);
  std::vector<int64_t> from(size_of(n)), to(size_of(n));
  CHECK(gamut_exchange_correspondence_pairs(s, index, from.data(), to.data(), n, &err) == 0);
  Pairs out;
  for (std::size_t k = 0; k < from.size(); ++k) out.emplace_back(from[k], to[k]);
  return out;
}

std::string text_of(const gamut_exchange* s, const char* key) {
  gamut_error err;
  std::vector<char> text(GAMUT_EXCHANGE_TEXT_SIZE);
  int present = 0;
  CHECK(gamut_exchange_get_text(s, key, text.data(), text.size(), nullptr, &present, &err) == 0);
  return present ? std::string(text.data()) : std::string("(absent)");
}

std::pair<int64_t, int64_t> revision_of(const gamut_exchange* s) {
  gamut_error err;
  int has_revision = 0, has_parent = 0;
  int64_t revision = 0, parent = 0;
  CHECK(gamut_exchange_get_revision(s, &has_revision, &revision, &has_parent, &parent, &err) ==
        0);
  return {has_revision ? revision : 0, has_parent ? parent : 0};
}

std::vector<int64_t> joined(std::vector<int64_t> a, const std::vector<int64_t>& b) {
  a.insert(a.end(), b.begin(), b.end());
  return a;
}

// --- revising -------------------------------------------------------------------

// What creating revision `revision` of `base` from the batch `spec` at the
// new file `name` gives: "ok", or the rule of the refusal. A refusal leaves
// nothing at the path and does not set the count; a success sets it to the
// batch's rows and reports nothing left over.
std::string revise_with(const gamut_exchange* base, const gamut_exchange* batch,
                        std::size_t batch_rows, const std::string& name, int64_t revision,
                        std::string* where) {
  const std::string path = file(name);
  gamut_error err;
  int64_t appended = -1;
  const int status =
      gamut_exchange_create_revision(base, batch, revision, path.c_str(), &appended, &err);
  if (status == 0) {
    CHECK(appended == count(batch_rows));
    CHECK(err.message[0] == '\0');
  } else {
    CHECK(appended == -1);
    CHECK(!std::filesystem::exists(path));
  }
  if (where != nullptr) *where = err.path;
  return outcome(status, err);
}

std::string revise(const gamut_exchange* base, const Spec& spec, const std::string& name,
                   int64_t revision = 4, std::string* where = nullptr) {
  return revise_with(base, build(spec).get(), spec.rows.size(), name, revision, where);
}

void test_compose() {
  gamut_error err;
  const std::string base_path = file("base.nc");
  CHECK(gamut_exchange_create(build(base_spec()).get(), base_path.c_str(), &err) == 0);
  const Study base = open_study(base_path);
  if (base == nullptr) return;

  const Spec spec = batch_spec();
  const Study batch = build(spec);
  const std::string path = file("revision_4.nc");
  int64_t appended = -1;
  CHECK(gamut_exchange_create_revision(base.get(), batch.get(), 4, path.c_str(), &appended,
                                       &err) == 0);
  CHECK(appended == 2);
  const Study next = open_study(path);
  if (next == nullptr) return;

  // The base's identity, note and marking; the base as parent.
  CHECK(text_of(next.get(), "file_id") == "lineage");
  CHECK(revision_of(next.get()) == std::make_pair(int64_t(4), int64_t(3)));
  CHECK(text_of(next.get(), "note") == "base note");
  CHECK(text_of(next.get(), "marking") == "internal");

  // The base's rows, IDs exact, then the batch's.
  const std::vector<int64_t> rows = {7, kBig, 11, 12};
  CHECK(rows_of(next.get()) == rows);

  // Supports and the claim as the base has them; the batch's values moved
  // into the base's site order, each support by its own site IDs.
  std::vector<double> points;
  CHECK(sites_of(next.get(), "left", &points) == std::vector<int64_t>({1, 2, 3}));
  CHECK(points == std::vector<double>({0, 0, 1, 0, 0, 1}));
  CHECK(sites_of(next.get(), "right", &points) == std::vector<int64_t>({4, 5, 6}));
  CHECK(points == std::vector<double>({5, 0, 6, 0, 5, 1}));
  CHECK(values_of(next.get(), "load") == values(rows, {}, load));
  CHECK(values_of(next.get(), "temp") == values(rows, {1, 2, 3}, temp));
  CHECK(values_of(next.get(), "flux") == values(rows, {4, 5, 6}, flux));
  CHECK(pairs_of(next.get(), "left_right") == Pairs({{1, 6}, {2, 5}, {3, 4}}));

  // Neither input changed, nor the base's file.
  CHECK(rows_of(base.get()) == std::vector<int64_t>({7, kBig}));
  CHECK(revision_of(base.get()) == std::make_pair(int64_t(3), int64_t(2)));
  CHECK(rows_of(batch.get()) == spec.rows);
  CHECK(sites_of(batch.get(), "left") == spec.left);
  CHECK(text_of(batch.get(), "file_id") == "(absent)");
  const Study reread = open_study(base_path);
  if (reread != nullptr) CHECK(rows_of(reread.get()) == std::vector<int64_t>({7, kBig}));

  // A revision is a base in turn.
  Spec more;
  more.rows = {13};
  CHECK(revise(next.get(), more, "revision_5.nc", 5) == "ok");
  const Study fifth = open_study(file("revision_5.nc"));
  if (fifth != nullptr) {
    CHECK(revision_of(fifth.get()) == std::make_pair(int64_t(5), int64_t(4)));
    CHECK(rows_of(fifth.get()) == joined(rows, {13}));
  }
  // A later revision need not be the next one.
  CHECK(revise(base.get(), more, "revision_9.nc", 9) == "ok");

  // A new observation measuring exactly what a base row did is a new row.
  Spec same;
  same.rows = {20};
  same.measured_as = {7};
  CHECK(revise(base.get(), same, "same_values.nc") == "ok");
  const Study repeated = open_study(file("same_values.nc"));
  if (repeated != nullptr) {
    const std::vector<double> temps = values_of(repeated.get(), "temp");
    CHECK(rows_of(repeated.get()) == std::vector<int64_t>({7, kBig, 20}));
    CHECK(temps.size() == 9 && std::vector<double>(temps.begin(), temps.begin() + 3) ==
                                   std::vector<double>(temps.begin() + 6, temps.end()));
  }
}

// An empty base takes rows; an empty batch is refused (R4), and nothing is
// written.
void test_empty() {
  Spec empty_base = base_spec();
  empty_base.rows = {};
  const Study base = build(empty_base);
  CHECK(revise(base.get(), batch_spec(), "from_empty.nc") == "ok");
  const Study next = open_study(file("from_empty.nc"));
  if (next != nullptr) {
    CHECK(rows_of(next.get()) == std::vector<int64_t>({11, 12}));
    CHECK(values_of(next.get(), "temp") == values({11, 12}, {1, 2, 3}, temp));
  }
  std::string where;
  CHECK(revise(base.get(), Spec(), "empty_onto_empty.nc", 4, &where) == "R4");
  CHECK(where == "row");
  const Study full = build(base_spec());
  CHECK(revise(full.get(), Spec(), "empty_batch.nc") == "R4");
}

void test_refusals() {
  const Study base = build(base_spec());
  std::string where;

  // R1: lineage. A later revision than the base's. A base without identity
  // counts as revision 1, and a batch's own identity is left behind.
  CHECK(revise(base.get(), batch_spec(), "same_revision.nc", 3, &where) == "R1");
  CHECK(where == "revision");
  CHECK(revise(base.get(), batch_spec(), "earlier_revision.nc", 2) == "R1");
  Spec anonymous = base_spec();
  anonymous.file_id = nullptr;
  anonymous.revision = 0;
  CHECK(revise(build(anonymous).get(), batch_spec(), "anonymous_early.nc", 1) == "R1");
  CHECK(revise(build(anonymous).get(), batch_spec(), "anonymous_base.nc") == "ok");
  Spec unrevised = base_spec();
  unrevised.revision = 0;
  CHECK(revise(build(unrevised).get(), batch_spec(), "unrevised_base.nc") == "ok");
  Spec named = batch_spec();
  named.file_id = "lineage";
  CHECK(revise(base.get(), named, "same_id_batch.nc") == "ok");
  named.file_id = "elsewhere";
  CHECK(revise(base.get(), named, "other_id_batch.nc") == "ok");
  {
    gamut_error err;
    gamut_exchange* raw = nullptr;
    CHECK(gamut_exchange_open(file("other_id_batch.nc").c_str(), &raw, &err) == 0);
    const Study made(raw, gamut_exchange_release);
    char id[GAMUT_EXCHANGE_NAME_SIZE] = "";
    int present = 0;
    CHECK(gamut_exchange_get_text(made.get(), "file_id", id, sizeof id, nullptr, &present, &err) == 0);
    CHECK(std::string(id) == "lineage");
  }
  {
    gamut_error err;
    const std::string path = file("itself.nc");
    CHECK(outcome(gamut_exchange_create_revision(base.get(), base.get(), 4, path.c_str(), nullptr,
                                                 &err), err) == "R4");   // its rows are there
  }

  // R2: the base's marking, and no note of the batch's to lose.
  Spec marking = batch_spec();
  marking.marking = "restricted";
  CHECK(revise(base.get(), marking, "other_marking.nc", 4, &where) == "R2");
  CHECK(where == "marking");
  marking.marking = nullptr;
  CHECK(revise(base.get(), marking, "unmarked_batch.nc") == "R2");
  Spec unmarked = base_spec();
  unmarked.marking = nullptr;
  const Study unmarked_base = build(unmarked);
  CHECK(revise(unmarked_base.get(), batch_spec(), "marked_batch.nc") == "R2");
  CHECK(revise(unmarked_base.get(), marking, "both_unmarked.nc") == "ok");
  Spec noted = batch_spec();
  noted.note = "batch note";
  CHECK(revise(base.get(), noted, "batch_note.nc", 4, &where) == "R2");
  CHECK(where == "note");

  // R4: new rows only. (A row twice within the batch never builds: X7.)
  Spec rows = batch_spec();
  rows.rows = {30, 7};
  CHECK(revise(base.get(), rows, "row_again.nc", 4, &where) == "R4");
  CHECK(where == "row");
  rows.rows = {kBig};
  CHECK(revise(base.get(), rows, "big_row_again.nc") == "R4");

  // R3: supports by site ID: units, points, missing and extra sites.
  Spec s = batch_spec();
  s.left_units = "mm";
  CHECK(revise(base.get(), s, "support_units.nc", 4, &where) == "R3");
  CHECK(where == "support/left");
  s = batch_spec();
  s.moved = true;
  CHECK(revise(base.get(), s, "moved_point.nc", 4, &where) == "R3");
  CHECK(where == "support/left");
  s = batch_spec();
  s.left = {3, 1};
  s.pairs = {{3, 4}, {1, 6}};
  CHECK(revise(base.get(), s, "missing_site.nc", 4, &where) == "R3");
  CHECK(where == "support/left");
  s = batch_spec();
  s.left = {3, 1, 2, 9};
  CHECK(revise(base.get(), s, "extra_site.nc", 4, &where) == "R3");
  CHECK(where == "support/left");
  // Same size, other site IDs: the base's sites are not there.
  s.left = {7, 8, 9};
  s.pairs = {{7, 4}, {8, 5}, {9, 6}};
  CHECK(revise(base.get(), s, "other_sites.nc", 4, &where) == "R3");
  CHECK(where == "support/left");

  // R3: quantities: units, association, support, missing, unknown. The two
  // supports have the same size, so only the name tells temp's apart.
  s = batch_spec();
  s.temp_units = "W";
  CHECK(revise(base.get(), s, "quantity_units.nc", 4, &where) == "R3");
  CHECK(where == "quantity/temp");
  s = batch_spec();
  s.temp_support = "";
  CHECK(revise(base.get(), s, "now_scalar.nc") == "R3");
  s.temp_support = "right";
  CHECK(revise(base.get(), s, "other_support.nc", 4, &where) == "R3");
  CHECK(where == "quantity/temp");
  s = batch_spec();
  s.with_flux = false;
  CHECK(revise(base.get(), s, "missing_quantity.nc", 4, &where) == "R3");
  CHECK(where == "quantity/flux");
  s = batch_spec();
  s.with_extra = true;
  CHECK(revise(base.get(), s, "unknown_quantity.nc", 4, &where) == "R3");
  CHECK(where == "quantity/extra");

  // R3: the claim, by its pairs of site IDs: as many pairs over the same
  // IDs pairing others; fewer; the other way round; none.
  s = batch_spec();
  s.pairs = {{3, 5}, {1, 6}, {2, 4}};
  CHECK(revise(base.get(), s, "other_pairs.nc", 4, &where) == "R3");
  CHECK(where == "correspondence/left_right");
  s.pairs = {{1, 6}, {2, 5}};
  CHECK(revise(base.get(), s, "fewer_pairs.nc") == "R3");
  s.pairs = {{6, 1}, {5, 2}, {4, 3}};
  s.pairs_from = "right";
  s.pairs_to = "left";
  CHECK(revise(base.get(), s, "reversed_pairs.nc") == "R3");
  s = batch_spec();
  s.with_pairs = false;
  CHECK(revise(base.get(), s, "missing_pairs.nc") == "R3");

  // An existing file is never replaced; NULL is refused.
  {
    const std::string path = file("taken.nc");
    std::ofstream(path) << "keep";
    const Study batch = build(batch_spec());
    gamut_error err;
    int64_t appended = -1;
    CHECK(outcome(gamut_exchange_create_revision(base.get(), batch.get(), 4, path.c_str(),
                                                 &appended, &err), err) == "error");
    CHECK(appended == -1);
    std::ifstream in(path);
    CHECK(std::string(std::istreambuf_iterator<char>(in), {}) == "keep");
    CHECK(outcome(gamut_exchange_create_revision(nullptr, batch.get(), 4, file("null.nc").c_str(),
                                                 &appended, &err), err) == "error");
    CHECK(outcome(gamut_exchange_create_revision(base.get(), batch.get(), 4, nullptr, &appended,
                                                 &err), err) == "error");
  }
}

// --- fixed axes -------------------------------------------------------------------
// stress, a node quantity on left with two fixed axes after the sites, and
// spectrum, an array on one fixed axis. A value depends on the row, the site
// ID and its positions alone, so a batch listing the sites in another order
// shows whether each site's whole block moved with it.

struct AxisSpec {
  const char* file_id = nullptr;
  int64_t revision = 0;
  std::vector<int64_t> rows;
  std::vector<int64_t> left = {1, 2, 3};
  std::vector<double> freq = {30, 10};
  const char* freq_units = "Hz";
  std::vector<const char*> components = {"x", "y", "z"};
  bool components_as_coordinates = false;
  std::vector<const char*> stress_axes = {"component", "freq"};
  bool with_unused = false;   // a label axis no quantity uses
  // An axis of no positions, before the others on a node quantity and after
  // them on a row quantity: neither holds a value.
  bool with_hollow = false;
};

AxisSpec axis_base() {
  AxisSpec s;
  s.file_id = "axes";
  s.revision = 1;
  s.rows = {7, kBig};
  return s;
}

// Two new rows; left listed in another order.
AxisSpec axis_batch() {
  AxisSpec s;
  s.rows = {11, 12};
  s.left = {3, 1, 2};
  return s;
}

double stress_at(int64_t row, int64_t site, std::size_t i, std::size_t j) {
  return 1000 * as_double(row % 1000) + 10 * as_double(site) + static_cast<double>(i) +
         0.125 * static_cast<double>(j);
}

// rows x sites x n x m values in C order.
std::vector<double> stress_values(const std::vector<int64_t>& rows,
                                  const std::vector<int64_t>& sites, std::size_t n,
                                  std::size_t m) {
  std::vector<double> out;
  for (const int64_t r : rows) {
    for (const int64_t s : sites) {
      for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j < m; ++j) out.push_back(stress_at(r, s, i, j));
      }
    }
  }
  return out;
}

Study axis_study(const AxisSpec& spec) {
  gamut_error err;
  gamut_exchange* raw = nullptr;
  CHECK(gamut_exchange_new(&raw, &err) == 0);
  Study s(raw, gamut_exchange_release);
  if (spec.file_id) CHECK(gamut_exchange_set_text(s.get(), "file_id", spec.file_id, &err) == 0);
  if (spec.revision) CHECK(gamut_exchange_set_revision(s.get(), spec.revision, 0, 0, &err) == 0);
  CHECK(gamut_exchange_set_text(s.get(), "marking", "internal", &err) == 0);
  CHECK(gamut_exchange_set_rows(s.get(), spec.rows.data(), count(spec.rows.size()), &err) == 0);
  add_support(s.get(), "left", "m", spec.left, kLeft, false);
  CHECK(gamut_exchange_add_coordinate_axis(s.get(), "freq", spec.freq_units, spec.freq.data(),
                                           count(spec.freq.size()), &err) == 0);
  if (spec.components_as_coordinates) {
    const std::vector<double> c = {1, 2, 3};
    CHECK(gamut_exchange_add_coordinate_axis(s.get(), "component", "1", c.data(), 3, &err) == 0);
  } else {
    CHECK(gamut_exchange_add_label_axis(s.get(), "component", spec.components.data(),
                                        count(spec.components.size()), &err) == 0);
  }
  if (spec.with_unused) {
    const char* label = "a";
    CHECK(gamut_exchange_add_label_axis(s.get(), "unused", &label, 1, &err) == 0);
  }
  const std::vector<double> stress = stress_values(spec.rows, spec.left, 3, spec.freq.size());
  CHECK(gamut_exchange_add_quantity_on_axes(s.get(), "stress", "Pa", "left",
                                            spec.stress_axes.data(),
                                            count(spec.stress_axes.size()), stress.data(),
                                            count(stress.size()), &err) == 0);
  const char* freq = "freq";
  const std::vector<double> spectrum = stress_values(spec.rows, {0}, 1, spec.freq.size());
  CHECK(gamut_exchange_add_quantity_on_axes(s.get(), "spectrum", "Pa", nullptr, &freq, 1,
                                            spectrum.data(), count(spectrum.size()),
                                            &err) == 0);
  if (spec.with_hollow) {
    CHECK(gamut_exchange_add_coordinate_axis(s.get(), "never", "s", nullptr, 0, &err) == 0);
    const char* early[] = {"never", "component"};
    const char* late[] = {"freq", "never"};
    CHECK(gamut_exchange_add_quantity_on_axes(s.get(), "hollow", "Pa", "left", early, 2, nullptr,
                                              0, &err) == 0);
    CHECK(gamut_exchange_add_quantity_on_axes(s.get(), "late", "Pa", nullptr, late, 2, nullptr, 0,
                                              &err) == 0);
  }
  return s;
}

// The values of a quantity of any shape.
std::vector<double> array_of(const gamut_exchange* s, const char* name) {
  gamut_error err;
  int64_t index = -1, n = 0;
  CHECK(gamut_exchange_find(s, GAMUT_EXCHANGE_QUANTITIES, name, &index, &err) == 0);
  CHECK(gamut_exchange_quantity_info(s, index, nullptr, 0, nullptr, 0, nullptr, 0, nullptr, &n,
                                     &err) == 0);
  std::vector<double> v(size_of(n));
  CHECK(gamut_exchange_quantity_values(s, index, v.data(), n, &err) == 0);
  return v;
}

std::string revise_axes(const gamut_exchange* base, const AxisSpec& spec, const std::string& name,
                        std::string* where = nullptr) {
  return revise_with(base, axis_study(spec).get(), spec.rows.size(), name, 2, where);
}

void test_axes_revision() {
  gamut_error err;
  const std::string base_path = file("axes_base.nc");
  CHECK(gamut_exchange_create(axis_study(axis_base()).get(), base_path.c_str(), &err) == 0);
  const Study base = open_study(base_path);
  if (base == nullptr) return;

  // The batch's blocks taken whole, site by site, into the base's order;
  // the axes as the base has them.
  CHECK(revise_axes(base.get(), axis_batch(), "axes_revision.nc") == "ok");
  const Study next = open_study(file("axes_revision.nc"));
  if (next == nullptr) return;
  const std::vector<int64_t> rows = {7, kBig, 11, 12};
  CHECK(rows_of(next.get()) == rows);
  CHECK(sites_of(next.get(), "left") == std::vector<int64_t>({1, 2, 3}));
  CHECK(array_of(next.get(), "stress") == stress_values(rows, {1, 2, 3}, 3, 2));
  CHECK(array_of(next.get(), "spectrum") == stress_values(rows, {0}, 1, 2));
  int64_t index = -1;
  std::vector<double> freq(2);
  CHECK(gamut_exchange_find(next.get(), GAMUT_EXCHANGE_AXES, "freq", &index, &err) == 0);
  CHECK(gamut_exchange_axis_coordinates(next.get(), index, freq.data(), 2, &err) == 0);
  CHECK(freq == std::vector<double>({30, 10}));

  // R3: every axis exactly the base's, position by position; never
  // realigned, though the batch holds the same positions.
  std::string where;
  AxisSpec s = axis_batch();
  s.freq = {10, 30};
  CHECK(revise_axes(base.get(), s, "freq_reordered.nc", &where) == "R3");
  CHECK(where == "axis/freq");
  s.freq = {30, 11};
  CHECK(revise_axes(base.get(), s, "freq_moved.nc") == "R3");
  s = axis_batch();
  s.freq_units = "kHz";
  CHECK(revise_axes(base.get(), s, "freq_units.nc", &where) == "R3");
  CHECK(where == "axis/freq");
  s = axis_batch();
  s.components = {"y", "x", "z"};
  CHECK(revise_axes(base.get(), s, "labels_reordered.nc", &where) == "R3");
  CHECK(where == "axis/component");
  s = axis_batch();
  s.components_as_coordinates = true;
  CHECK(revise_axes(base.get(), s, "labels_as_coordinates.nc", &where) == "R3");
  CHECK(where == "axis/component");

  // R3: a quantity's fixed axes in the base's order; axes in both inputs.
  s = axis_batch();
  s.stress_axes = {"freq", "component"};
  CHECK(revise_axes(base.get(), s, "axes_swapped.nc", &where) == "R3");
  CHECK(where == "quantity/stress");
  s = axis_batch();
  s.with_unused = true;
  CHECK(revise_axes(base.get(), s, "extra_axis.nc", &where) == "R3");
  CHECK(where == "axis/unused");
  AxisSpec unused = axis_base();
  unused.with_unused = true;
  CHECK(revise_axes(axis_study(unused).get(), axis_batch(), "missing_axis.nc", &where) == "R3");
  CHECK(where == "axis/unused");

  // An axis of no positions, early or late: the revision takes the rows and
  // still holds no value for those quantities, whatever their rank.
  AxisSpec hollow_base = axis_base();
  hollow_base.with_hollow = true;
  AxisSpec hollow_batch = axis_batch();
  hollow_batch.with_hollow = true;
  CHECK(revise_axes(axis_study(hollow_base).get(), hollow_batch, "hollow_revision.nc") == "ok");
  const Study hollow = open_study(file("hollow_revision.nc"));
  if (hollow == nullptr) return;
  CHECK(rows_of(hollow.get()) == rows);
  CHECK(array_of(hollow.get(), "stress") == stress_values(rows, {1, 2, 3}, 3, 2));
  CHECK(array_of(hollow.get(), "hollow").empty());
  CHECK(array_of(hollow.get(), "late").empty());
}

// A success sets the count with or without an error record; a retry at the
// published path is refused, sets nothing and leaves the revision as it was.
void test_publish_once() {
  const Study base = build(base_spec());
  const Study batch = build(batch_spec());
  const std::string path = file("published_once.nc");
  int64_t appended = -1;
  CHECK(gamut_exchange_create_revision(base.get(), batch.get(), 4, path.c_str(), &appended,
                                       nullptr) == 0);
  CHECK(appended == 2);

  gamut_error err;
  appended = -1;
  CHECK(outcome(gamut_exchange_create_revision(base.get(), batch.get(), 4, path.c_str(),
                                               &appended, &err), err) == "error");
  CHECK(appended == -1);
  const Study published = open_study(path);
  if (published != nullptr) {
    CHECK(rows_of(published.get()) == std::vector<int64_t>({7, kBig, 11, 12}));
  }
}

// --- new studies and contracts ----------------------------------------------------

// The base's schema with no rows and no correspondence, its load declared an
// input: the layout of a contract taking load and temp and giving flux.
Study contract_layout() {
  Spec s;
  s.with_pairs = false;
  Study layout = build(s);
  gamut_error err;
  CHECK(gamut_exchange_declare_input(layout.get(), "load", "design", 1, 0, 1e4, &err) == 0);
  return layout;
}

int create_contract_at(const gamut_exchange* layout, const std::string& path, gamut_error* err,
                       const char* type = "test.flux/1") {
  const gamut_test::OneOperation op{"conduct", type, {"load", "temp"}, {"flux"}, nullptr};
  return gamut_test::create_contract(layout, "conductance", 1, op, path, err);
}

// The contract create_contract_at writes by default, as read back.
void check_contract(const std::string& path) {
  gamut_error err;
  const gamut_test::Contract c = gamut_test::open_contract(path, &err);
  const gamut_exchange_contract_spec* view = nullptr;
  CHECK(gamut_exchange_contract_view(c.get(), &view, &err) == 0);
  if (view == nullptr || view->n_operations != 1) {
    CHECK(false);
    return;
  }
  const gamut_exchange_operation& op = view->operations[0];
  CHECK(std::string(view->file_id) == "conductance" && view->revision == 1);
  CHECK(std::string(op.type) == "test.flux/1" && op.n_inputs == 2 && op.n_outputs == 1);
  CHECK(std::string(op.results[0]) == "flux");
}

std::string contents(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), {});
}

// A failure before publication: no rule, nothing at the path, and a
// message that says so.
void check_unpublished(int status, const gamut_error& err, const std::string& path) {
  CHECK(outcome(status, err) == "error");
  CHECK(!std::filesystem::exists(path));
  CHECK(std::strstr(err.message, "nothing was published at") != nullptr);
}

// A success reports nothing left over and leaves one name, the path.
void check_published(int status, const gamut_error& err, const std::string& path) {
  CHECK(status == 0);
  CHECK(err.message[0] == '\0');
#if !defined(_WIN32)
  std::error_code ec;
  CHECK(std::filesystem::hard_link_count(path, ec) == 1 && !ec);
#else
  CHECK(std::filesystem::exists(path));
#endif
}

// The filesystem takes `fits` and refuses `over` as a name: a name of 250
// bytes is publishable in place, its staging name 17 bytes longer is not.
bool names_end_between(const std::string& fits, const std::string& over) {
  std::error_code ec;
  const bool fits_ok = static_cast<bool>(std::ofstream(fits));
  std::filesystem::remove(fits, ec);
  const bool over_ok = static_cast<bool>(std::ofstream(over));
  std::filesystem::remove(over, ec);
  return fits_ok && !over_ok;
}

// gamut_exchange_create and gamut_exchange_create_contract publish as a
// revision does: staged beside the path, never written in place.
void test_new_files() {
  const Study study = build(base_spec());
  const Study layout = contract_layout();
  gamut_error err;

  // Controls: published, nothing reported, one name; read back exactly.
  const std::string study_path = file("new_study.nc");
  std::memset(err.message, 'x', sizeof err.message);
  check_published(gamut_exchange_create(study.get(), study_path.c_str(), &err), err, study_path);
  const Study first = open_study(study_path);
  if (first != nullptr) CHECK(rows_of(first.get()) == std::vector<int64_t>({7, kBig}));
  const std::string model_path = file("new_model.nc");
  std::memset(err.message, 'x', sizeof err.message);
  check_published(create_contract_at(layout.get(), model_path, &err), err, model_path);
  check_contract(model_path);
  CHECK(gamut_exchange_create(study.get(), file("no_record.nc").c_str(), nullptr) == 0);
  CHECK(create_contract_at(layout.get(), file("no_record_model.nc"), nullptr) == 0);

  // No clobber: other content at a published path is refused and the file
  // is as first written.
  Spec other = base_spec();
  other.rows = {40};
  CHECK(outcome(gamut_exchange_create(build(other).get(), study_path.c_str(), &err), err) ==
        "error");
  CHECK(std::strstr(err.message, "never replaced") != nullptr);
  const Study kept = open_study(study_path);
  if (kept != nullptr) CHECK(rows_of(kept.get()) == std::vector<int64_t>({7, kBig}));
  CHECK(outcome(create_contract_at(layout.get(), model_path, &err, "test.flux/2"), err) ==
        "error");
  check_contract(model_path);

  // Refuse an invalid contract before considering an occupied path.
  const std::string taken = file("taken_by_text.nc");
  std::ofstream(taken) << "keep";
  CHECK(outcome(create_contract_at(layout.get(), taken, &err, ""), err) == "M2");
  CHECK(outcome(gamut_exchange_create(study.get(), taken.c_str(), &err), err) == "error");
  CHECK(contents(taken) == "keep");

  // A partial file a killed writer left under a staging name is not the
  // path, does not stop a new file there, and is left alone.
  const std::string after = file("after_crash.nc");
  const std::string orphan = after + ".staging-0badf00d";
  std::ofstream(orphan, std::ios::binary) << "\x89HDF\r\n partial";
  check_published(gamut_exchange_create(study.get(), after.c_str(), &err), err, after);
  CHECK(contents(orphan) == "\x89HDF\r\n partial");
  const std::string after_model = file("after_crash_model.nc");
  const std::string model_orphan = after_model + ".staging-0badf00d";
  std::ofstream(model_orphan, std::ios::binary) << "partial";
  check_published(create_contract_at(layout.get(), after_model, &err), err, after_model);
  CHECK(contents(model_orphan) == "partial");
  std::filesystem::remove(orphan);
  std::filesystem::remove(model_orphan);

  // Staging refused: the path is a name the filesystem takes, so a write in
  // place would succeed there; its staging name is too long, so publication
  // fails first and nothing is left at the path or beside it.
  const std::string prefix(247, 'n');
  if (names_end_between(file(std::string(250, 'p')), file(std::string(267, 'q')))) {
    const std::string long_study = file(prefix + ".nc");
    check_unpublished(gamut_exchange_create(study.get(), long_study.c_str(), &err), err,
                      long_study);
    const std::string long_model = file(prefix + "_m");
    check_unpublished(create_contract_at(layout.get(), long_model, &err), err, long_model);
    for (const auto& entry : std::filesystem::directory_iterator(g_dir->path())) {
      CHECK(entry.path().filename().string().compare(0, prefix.size(), prefix) != 0);
    }
  } else {
    std::printf("exchange_revision_tests: name limits differ here; staging refusal not run\n");
  }

#if !defined(_WIN32)
  // A dangling link occupies the path too, and is left untouched.
  for (const bool model : {false, true}) {
    const std::string occupied = file(model ? "dangling_model.nc" : "dangling.nc");
    const std::string nowhere = file("nowhere.nc");
    std::error_code ec;
    std::filesystem::create_symlink(nowhere, occupied, ec);
    if (ec) continue;
    const int status = model ? create_contract_at(layout.get(), occupied, &err)
                             : gamut_exchange_create(study.get(), occupied.c_str(), &err);
    CHECK(outcome(status, err) == "error");
    CHECK(std::strstr(err.message, "never replaced; nothing was published at") != nullptr);
    CHECK(std::filesystem::is_symlink(std::filesystem::symlink_status(occupied)));
    CHECK(!std::filesystem::exists(nowhere));
    std::filesystem::remove(occupied);
  }
#endif
}

// --- internal seams -------------------------------------------------------------

namespace ex = gamut_core::exchange;

// What check_row_limits makes of `shape` holding `rows` rows: "ok", or the
// rule of the refusal, its path in `where`.
std::string limits(const ex::Study& shape, std::uint64_t rows, std::string* where = nullptr) {
  try {
    ex::check_row_limits(shape, rows);
    return "ok";
  } catch (const gamut_core::Error& e) {
    if (where != nullptr) *where = e.path();
    return e.rule();
  }
}

ex::Quantity scalar_quantity(const std::string& name) {
  ex::Quantity q;
  q.name = name;
  q.units = "1";
  return q;
}

// Each limit at its boundary and one past it. The shapes hold sites but no
// rows or values, so nothing near the limits is allocated.
void test_row_limits() {
  const gamut_test::Writing old("3.0");
  const ex::Study empty;
  CHECK(limits(empty, ex::kMaxRows) == "ok");
  CHECK(limits(empty, ex::kMaxRows + 1) == "X11");
  CHECK(limits(empty, std::numeric_limits<std::uint64_t>::max()) == "X11");

  // A node quantity on 32 sites: each row costs 8 bytes of row ID and 256 of
  // values, the 32 site IDs 24 bytes each. The total cap binds first, below
  // the 2^23 rows at which the array alone holds kMaxValues (2^31 bytes).
  ex::Study node;
  ex::Support mesh;
  mesh.name = "mesh";
  mesh.units = "m";
  mesh.site_ids.edit().resize(32);
  node.supports.push_back(mesh);
  ex::Quantity heat;
  heat.name = "temp";
  heat.units = "K";
  heat.association = ex::Association::Node;
  heat.support = "mesh";
  node.quantities.push_back(heat);
  const std::uint64_t fits = (ex::kMaxTotalBytes - 32 * 24) / (8 * 33);
  const std::uint64_t full = ex::kMaxValues / 32;
  std::string where;
  CHECK(limits(node, fits) == "ok");
  where = "unset";
  CHECK(limits(node, fits + 1, &where) == "X11");
  CHECK(where.empty());

  // At full rows the array is within its own limit but the total is over;
  // one more row and the array itself is refused, by its path.
  where = "unset";
  CHECK(limits(node, full, &where) == "X11");
  CHECK(where.empty());
  where = "unset";
  CHECK(limits(node, full + 1, &where) == "X11");
  CHECK(where == "quantity/temp");

  // Bytes in total: at 2^24 rows, the row IDs and 15 scalar quantities are
  // 16 arrays of 2^27 bytes, 2^31 exactly; a 16th quantity is over.
  ex::Study scalars;
  for (int k = 0; k < 15; ++k) {
    scalars.quantities.push_back(scalar_quantity("q" + std::to_string(k)));
  }
  CHECK(limits(scalars, ex::kMaxRows) == "ok");
  scalars.quantities.push_back(scalar_quantity("q15"));
  where = "unset";
  CHECK(limits(scalars, ex::kMaxRows, &where) == "X11");
  CHECK(where.empty());
}

ex::Axis coordinate_axis(const std::string& name, std::size_t n) {
  ex::Axis a;
  a.name = name;
  a.units = "1";
  a.coordinates.edit().reserve(n);
  for (std::size_t i = 0; i < n; ++i) a.coordinates.edit().push_back(static_cast<double>(i));
  return a;
}

// Fixed axes multiply into a quantity's values per row, with a check at
// every step, and bound it even with no rows.
void test_axis_limits() {
  const gamut_test::Writing old("3.0");
  // Two axes of 2^10: 2^20 values a row. At 2^8 rows the array is full and
  // the total over; one row fewer fits; one more, the array is refused.
  ex::Study square;
  for (const char* name : {"k0", "k1", "k2"}) square.axes.push_back(coordinate_axis(name, 1024));
  ex::Quantity q = scalar_quantity("square");
  q.axes = {"k0", "k1"};
  square.quantities.push_back(q);
  std::string where;
  CHECK(limits(square, 255) == "ok");
  where = "unset";
  CHECK(limits(square, 256, &where) == "X11");
  CHECK(where.empty());
  CHECK(limits(square, 257, &where) == "X11");
  CHECK(where == "quantity/square");

  // Three: 2^30 a row, refused with no rows at all.
  square.quantities[0].axes = {"k0", "k1", "k2"};
  where = "unset";
  CHECK(limits(square, 0, &where) == "X11");
  CHECK(where == "quantity/square");

  // Eight axes of 2^14 multiply to 2^112, far past 64 bits: refused, never
  // wrapped. An empty axis among them, first or last, leaves 2^98 nonzero:
  // still refused, though nothing would be held.
  ex::Study wide;
  ex::Quantity w = scalar_quantity("wide");
  for (std::size_t k = 0; k < ex::kMaxQuantityAxes; ++k) {
    const std::string name = "w" + std::to_string(k);
    wide.axes.push_back(coordinate_axis(name, std::size_t(1) << 14));
    w.axes.push_back(name);
  }
  wide.quantities.push_back(w);
  CHECK(limits(wide, 0, &where) == "X11");
  CHECK(where == "quantity/wide");
  CHECK(limits(wide, 1, &where) == "X11");
  for (const std::size_t empty_at : {std::size_t(0), ex::kMaxQuantityAxes - 1}) {
    ex::Study hollow = wide;
    hollow.axes[empty_at].coordinates.edit().clear();
    where = "unset";
    CHECK(limits(hollow, 1, &where) == "X11");
    CHECK(where == "quantity/wide");
  }

  // The rows are an extent like any other: 2^14 x 2^14 with an empty axis
  // early or late fits with no rows and one, and not with two.
  for (const bool early : {true, false}) {
    ex::Study zero;
    zero.axes = {coordinate_axis("a", std::size_t(1) << 14),
                 coordinate_axis("b", std::size_t(1) << 14), coordinate_axis("none", 0)};
    ex::Quantity z = scalar_quantity("zero");
    z.axes = early ? std::vector<std::string>{"none", "a", "b"}
                   : std::vector<std::string>{"a", "b", "none"};
    zero.quantities.push_back(z);
    CHECK(limits(zero, 0) == "ok");
    CHECK(limits(zero, 1) == "ok");
    where = "unset";
    CHECK(limits(zero, 2, &where) == "X11");
    CHECK(where == "quantity/zero");
  }
}

// --- changing supports ------------------------------------------------------------
// A value depends on its row, instance ID, site ID and fixed-axis position
// alone, so a revision's values can be written out from its own catalogs and
// compared whole: each site moved with its block, whatever the order of the
// batch's catalog or of an instance's sites.

using Ids = std::vector<int64_t>;
using Codes = std::vector<uint8_t>;
using Gap = bool (*)(int64_t row, int64_t site, std::size_t j);

const double kNan = std::numeric_limits<double>::quiet_NaN();

// "ok", the rule of the refusal, or "error" for one without a rule; its
// path in `where`.
template <class F>
std::string core_outcome(F f, std::string* where = nullptr) {
  try {
    f();
    return "ok";
  } catch (const gamut_core::Error& e) {
    if (where != nullptr) *where = e.path();
    return e.rule().empty() ? std::string("error") : e.rule();
  }
}

double field_at(int64_t row, int64_t instance, int64_t site, std::size_t j) {
  return 1000 * as_double(row % 1000) + 10 * as_double(instance % 1000) + as_double(site) +
         0.125 * static_cast<double>(j);
}

// u misses a value in base row 11 only, p one in batch row 21 only.
bool u_gap(int64_t row, int64_t site, std::size_t j) { return row == 11 && site == 3 && j == 1; }
bool p_gap(int64_t row, int64_t site, std::size_t j) { return row == 21 && site == 2 && j == 0; }

struct FieldSpec {
  const char* name;
  const char* support;  // "": per row
  std::vector<std::string> axes;
  std::size_t per_site;
};

// Interleaved across supports: t on mesh, rank one; p on probe by pair; h
// on the fixed wall; u on mesh by freq; z on mesh by the empty axis none;
// load per row.
std::vector<FieldSpec> fields() {
  return {{"t", "mesh", {}, 1}, {"p", "probe", {"pair"}, 3},     {"h", "wall", {}, 1},
          {"u", "mesh", {"freq"}, 2}, {"z", "mesh", {"none"}, 0}, {"load", "", {}, 1}};
}

Gap gap_of(const std::string& name) {
  if (name == "u") return &u_gap;
  if (name == "p") return &p_gap;
  return nullptr;
}

ex::Quantity declared(const FieldSpec& f) {
  ex::Quantity q;
  q.name = f.name;
  q.units = "1";
  q.support = f.support;
  q.association = q.support.empty() ? ex::Association::Row : ex::Association::Node;
  q.axes = f.axes;
  return q;
}

// The values of `q` in `s`, `n` per site, with codes where `gap` marks any
// missing: rows, each row's sites in the catalog order of the instance it
// selects (the fixed support's order; one per row for a row quantity), then
// the fixed axes.
void fill_field(const ex::Study& s, ex::Quantity& q, std::size_t n, Gap gap) {
  const ex::Support* on =
      q.association == ex::Association::Node ? s.find_support(q.support) : nullptr;
  Codes codes;
  std::vector<double> values;
  for (std::size_t r = 0; r < s.rows.size(); ++r) {
    int64_t instance = 0;
    std::size_t first = 0, sites = 1;
    if (on != nullptr && on->changing()) {
      const auto k = static_cast<std::size_t>(on->selectors[r]);
      instance = on->instance_ids[k];
      first = static_cast<std::size_t>(on->geometry[k]);
      sites = static_cast<std::size_t>(on->geometry[k + 1]) - first;
    } else if (on != nullptr) {
      sites = on->site_ids.size();
    }
    for (std::size_t i = first; i < first + sites; ++i) {
      const int64_t site = on == nullptr ? 0 : on->site_ids[i];
      for (std::size_t j = 0; j < n; ++j) {
        const bool missing = gap != nullptr && gap(s.rows[r], site, j);
        values.push_back(missing ? kNan : field_at(s.rows[r], instance, site, j));
        codes.push_back(missing ? ex::kFailed : ex::kPresent);
      }
    }
  }
  q.values = std::move(values);
  const bool any = std::find(codes.begin(), codes.end(), ex::kFailed) != codes.end();
  q.reasons = any ? codes : Codes();
}

bool same_values(const std::vector<double>& a, const std::vector<double>& b) {
  return a.size() == b.size() &&
         std::equal(a.begin(), a.end(), b.begin(), [](double x, double y) {
           return x == y || (std::isnan(x) && std::isnan(y));
         });
}

// Every field of `s` holds what fill_field writes from its own catalogs.
void check_fields(const ex::Study& s) {
  for (const FieldSpec& f : fields()) {
    const ex::Quantity* q = s.find_quantity(f.name);
    CHECK(q != nullptr);
    if (q == nullptr) continue;
    ex::Quantity want = declared(f);
    fill_field(s, want, f.per_site, gap_of(f.name));
    CHECK(q->values.as<double>() != nullptr &&
          same_values(*q->values.as<double>(), *want.values.as<double>()));
    CHECK(q->reasons == want.reasons);
  }
}

// mesh: instance 7 with sites 1 and 2, kBig with 1, 2 and 3 at the same
// points, and 3 with site 5.
ex::Support base_mesh(const Ids& selectors) {
  return ex::changing_support("mesh", "m", {7, kBig, 3}, {0, 2, 5, 6}, {1, 2, 1, 2, 3, 5},
                              {0, 0, 1, 0, 0, 0, 1, 0, 0.5, 1, 2, 2}, selectors);
}

// The batch's mesh: new instance 4, kBig with its sites in another order,
// new instance 6, and 7 with its sites swapped; no instance 3.
ex::Support batch_mesh(const Ids& selectors) {
  return ex::changing_support("mesh", "m", {4, kBig, 6, 7}, {0, 2, 5, 6, 8},
                              {8, 9, 3, 1, 2, 1, 2, 1},
                              {3, 3, 4, 4, 0.5, 1, 0, 0, 1, 0, 9, 9, 1, 0, 0, 0}, selectors);
}

// probe: another support's instance 7, with sites 1 to 3, and 9 with site 4.
ex::Support base_probe(const Ids& selectors) {
  return ex::changing_support("probe", "mm", {7, 9}, {0, 3, 4}, {1, 2, 3, 4},
                              {0, 0, 0, 1, 0, 2, 5, 5}, selectors);
}

// The same catalog in the other order, instance 7's sites reordered.
ex::Support batch_probe(const Ids& selectors) {
  return ex::changing_support("probe", "mm", {9, 7}, {0, 1, 4}, {4, 3, 1, 2},
                              {5, 5, 0, 2, 0, 0, 0, 1}, selectors);
}

ex::Support wall(const Ids& ids, const std::vector<double>& points) {
  ex::Support s;
  s.name = "wall";
  s.units = "m";
  s.site_ids = ids;
  s.points = points;
  return s;
}

ex::Study changing_study(const Ids& rows, ex::Support mesh, ex::Support probe, ex::Support fixed) {
  ex::Study s;
  s.rows = rows;
  s.supports = {std::move(mesh), std::move(probe), std::move(fixed)};
  ex::Axis pair;
  pair.name = "pair";
  pair.kind = ex::AxisKind::Labels;
  pair.labels = {"a", "b", "c"};
  s.axes = {coordinate_axis("freq", 2), pair, coordinate_axis("none", 0)};
  for (const FieldSpec& f : fields()) {
    s.quantities.push_back(declared(f));
    fill_field(s, s.quantities.back(), f.per_site, gap_of(f.name));
  }
  return s;
}

ex::Study changing_base() {
  ex::Study s = changing_study({10, 11, 12}, base_mesh({0, 1, 0}), base_probe({0, 1, 0}),
                               wall({1, 2}, {0, 0, 1, 0}));
  s.metadata.file_id = "mesh";
  s.metadata.revision = 1;
  return s;
}

// Rows 20, 21, 22; the wall's sites listed the other way round.
ex::Study changing_batch(ex::Support mesh, ex::Support probe,
                         ex::Support fixed = wall({2, 1}, {1, 0, 0, 0})) {
  return changing_study({20, 21, 22}, std::move(mesh), std::move(probe), std::move(fixed));
}

void test_changing_compose() {
  const ex::Study base = changing_base();
  // Rows 20, 21, 22 select kBig, new instance 4 and 7; probe's 9, 7, 9.
  const ex::Study batch = changing_batch(batch_mesh({1, 0, 3}), batch_probe({0, 1, 0}));
  ex::Study next;
  CHECK(core_outcome([&] { next = ex::compose_revision(base, batch, 2); }) == "ok");
  const ex::Support* mesh = next.find_support("mesh");
  const ex::Support* probe = next.find_support("probe");
  const ex::Support* fixed = next.find_support("wall");
  CHECK(mesh != nullptr && probe != nullptr && fixed != nullptr);
  if (mesh == nullptr || probe == nullptr || fixed == nullptr) return;

  // The base's catalog in place, unused instance 3 included, then 4 and the
  // unselected 6 once each in the batch's order; kBig and 7 not again.
  CHECK((mesh->instance_ids == Ids{7, kBig, 3, 4, 6}));
  CHECK((mesh->geometry == Ids{0, 2, 5, 6, 8, 9}));
  CHECK((mesh->site_ids == Ids{1, 2, 1, 2, 3, 5, 8, 9, 1}));
  CHECK((mesh->points ==
         std::vector<double>{0, 0, 1, 0, 0, 0, 1, 0, 0.5, 1, 2, 2, 3, 3, 4, 4, 9, 9}));
  CHECK((mesh->selectors == Ids{0, 1, 0, 1, 3, 0}));
  CHECK((mesh->row_offsets == Ids{0, 2, 5, 7, 10, 12, 14}));
  // A reordered catalog of the same instances is the base's, selected by ID.
  const ex::Support& base_p = *base.find_support("probe");
  CHECK(probe->instance_ids == base_p.instance_ids && probe->site_ids == base_p.site_ids &&
        ex::same_bits(probe->points, base_p.points) && probe->units == "mm");
  CHECK((probe->selectors == Ids{0, 1, 0, 1, 0, 1}));
  CHECK((probe->row_offsets == Ids{0, 3, 4, 7, 8, 11, 12}));
  CHECK(!fixed->changing() && (fixed->site_ids == Ids{1, 2}));

  // Every field's values and reasons moved site by site with whole blocks:
  // u missing in the base only, p in the batch only, the others complete.
  check_fields(next);
  CHECK(next.find_quantity("u")->reasons.size() == 28);
  CHECK(next.find_quantity("p")->reasons.size() == 36);
  CHECK(next.find_quantity("t")->reasons.empty() && next.find_quantity("z")->values.empty());
  CHECK(base.find_support("mesh")->instance_ids.size() == 3);

  // A revision is a base in turn: instance 6, now known, is not added again
  // and a catalog of it alone selects it by ID.
  const ex::Study more =
      changing_study({30}, ex::changing_support("mesh", "m", {6}, {0, 1}, {1}, {9, 9}, {0}),
                     base_probe({1}), wall({2, 1}, {1, 0, 0, 0}));
  ex::Study third;
  CHECK(core_outcome([&] { third = ex::compose_revision(next, more, 3); }) == "ok");
  const ex::Support* again = third.find_support("mesh");
  CHECK(again != nullptr);
  if (again == nullptr) return;
  CHECK(again->instance_ids == mesh->instance_ids && again->geometry == mesh->geometry);
  CHECK((again->selectors == Ids{0, 1, 0, 1, 3, 0, 4}));
  check_fields(third);
}

// R3: a support keeps its kind and units, and an instance in both inputs
// its sites by local ID, used or not. Equal IDs, counts or totals relate
// nothing.
void test_changing_refusals() {
  const ex::Study base = changing_base();
  const auto composed = [&](ex::Support mesh, ex::Support probe, ex::Support fixed,
                            std::string* where) {
    const ex::Study batch = changing_batch(std::move(mesh), std::move(probe), std::move(fixed));
    return core_outcome([&] { ex::compose_revision(base, batch, 2); }, where);
  };
  const ex::Support probe = batch_probe({0, 1, 0});
  const ex::Support fixed = wall({2, 1}, {1, 0, 0, 0});
  std::string where;

  // A fixed mesh of a changing instance's IDs and points, and the reverse.
  ex::Support plain = wall({1, 2}, {0, 0, 1, 0});
  plain.name = "mesh";
  CHECK(composed(plain, probe, fixed, &where) == "R3" && where == "support/mesh");
  const ex::Support one = ex::changing_support("wall", "m", {0}, {0, 2}, {1, 2}, {0, 0, 1, 0},
                                               {0, 0, 0});
  CHECK(composed(batch_mesh({1, 0, 3}), probe, one, &where) == "R3" && where == "support/wall");
  ex::Support units = batch_mesh({1, 0, 3});
  units.units = "mm";
  CHECK(composed(units, probe, fixed, &where) == "R3" && where == "support/mesh");

  // The base's five sites of 7 and kBig, split 3 and 2 instead of 2 and 3.
  const ex::Support split = ex::changing_support(
      "mesh", "m", {7, kBig}, {0, 3, 5}, {1, 2, 3, 1, 2}, {0, 0, 1, 0, 0.5, 1, 0, 0, 1, 0},
      {0, 1, 0});
  where.clear();
  CHECK(composed(split, probe, fixed, &where) == "R3" && where == "support/mesh");
  // kBig without its site 3.
  const ex::Support fewer =
      ex::changing_support("mesh", "m", {kBig}, {0, 2}, {1, 2}, {0, 0, 1, 0}, {0, 0, 0});
  where.clear();
  CHECK(composed(fewer, probe, fixed, &where) == "R3" && where == "support/mesh");
  // Instance 3, which no row selects, with its site at another point.
  const ex::Support moved = ex::changing_support("mesh", "m", {7, 3}, {0, 2, 3}, {1, 2, 5},
                                                 {0, 0, 1, 0, 2, 2.5}, {0, 0, 0});
  where.clear();
  CHECK(composed(moved, probe, fixed, &where) == "R3" && where == "support/mesh");
  // probe's instance 9 holding site 1, which only its instance 7 holds.
  const ex::Support other =
      ex::changing_support("probe", "mm", {9}, {0, 1}, {1}, {0, 0}, {0, 0, 0});
  where.clear();
  CHECK(composed(batch_mesh({1, 0, 3}), other, fixed, &where) == "R3" &&
        where == "support/probe");
}

// An empty base: no rows, mesh with an empty catalog and probe with one no
// row selects. The revision's mesh is the batch's catalog in its order.
void test_changing_empty_base() {
  ex::Study base = changing_study({}, ex::changing_support("mesh", "m", {}, {0}, {}, {}, {}),
                                  base_probe({}), wall({1, 2}, {0, 0, 1, 0}));
  base.metadata.file_id = "empty";
  base.metadata.revision = 1;
  const ex::Study batch = changing_batch(batch_mesh({1, 0, 3}), batch_probe({0, 1, 0}));
  ex::Study next;
  CHECK(core_outcome([&] { next = ex::compose_revision(base, batch, 2); }) == "ok");
  const ex::Support* mesh = next.find_support("mesh");
  const ex::Support* probe = next.find_support("probe");
  CHECK(mesh != nullptr && probe != nullptr);
  if (mesh == nullptr || probe == nullptr) return;
  const ex::Support& in = *batch.find_support("mesh");
  CHECK(mesh->instance_ids == in.instance_ids && mesh->geometry == in.geometry &&
        mesh->site_ids == in.site_ids && ex::same_bits(mesh->points, in.points));
  CHECK((mesh->selectors == Ids{1, 0, 3}) && (mesh->row_offsets == Ids{0, 3, 5, 7}));
  CHECK((probe->instance_ids == Ids{7, 9}) && (probe->selectors == Ids{1, 0, 1}));
  check_fields(next);
}

// The revision's sampled sites decided from counts before anything is
// sized: on a support with no field, and through a quantity whose empty
// axis holds no value but whose nonzero extents are bounded.
void test_changing_limits() {
  const gamut_test::Writing old("3.0");
  // c: one instance of 2^14 sites. A base row and 2^14 - 1 batch rows select
  // 2^28 sites, kMaxValues; one batch row more is refused.
  const std::size_t wide = std::size_t(1) << 14;
  Ids ids(wide);
  std::vector<double> points(2 * wide);
  for (std::size_t k = 0; k < wide; ++k) {
    ids[k] = count(k);
    points[2 * k] = static_cast<double>(k);
  }
  const auto sampled = [&](const Ids& rows) {
    ex::Study s;
    s.rows = rows;
    s.supports = {ex::changing_support("c", "m", {7}, {0, count(wide)}, ids, points,
                                       Ids(rows.size(), 0))};
    return s;
  };
  ex::Study base = sampled({1});
  base.metadata.file_id = "c";
  base.metadata.revision = 1;
  Ids rows(wide - 1);
  for (std::size_t k = 0; k < rows.size(); ++k) rows[k] = count(2 + k);
  CHECK(core_outcome([&] { ex::compose_revision(base, sampled(rows), 2); }) == "ok");
  rows.push_back(count(wide + 1));
  std::string where;
  CHECK(core_outcome([&] { ex::compose_revision(base, sampled(rows), 2); }, &where) == "X11");
  CHECK(where == "support/c");

  // z on d by none (0), a (2^14) and b (2^13): no values, 2^27 nonzero per
  // sampled site. Two sampled sites reach kMaxValues; three are refused.
  const auto hollow = [&](const Ids& rows_of_d) {
    ex::Study s;
    s.rows = rows_of_d;
    s.supports = {ex::changing_support("d", "m", {7}, {0, 1}, {1}, {0, 0},
                                       Ids(rows_of_d.size(), 0))};
    s.axes = {coordinate_axis("none", 0), coordinate_axis("a", std::size_t(1) << 14),
              coordinate_axis("b", std::size_t(1) << 13)};
    ex::Quantity z = scalar_quantity("z");
    z.association = ex::Association::Node;
    z.support = "d";
    z.axes = {"none", "a", "b"};
    s.quantities = {z};
    return s;
  };
  ex::Study hollow_base = hollow({1});
  hollow_base.metadata.file_id = "d";
  hollow_base.metadata.revision = 1;
  CHECK(core_outcome([&] { ex::compose_revision(hollow_base, hollow({2}), 2); }) == "ok");
  where.clear();
  CHECK(core_outcome([&] { ex::compose_revision(hollow_base, hollow({2, 3}), 2); }, &where) ==
        "X11");
  CHECK(where == "quantity/z");
}

// Once through the C interface and the file: a base read back, and a batch
// with a new instance and a known one's sites in another order.
struct Pick {
  int64_t row;
  int64_t instance;
  Ids sites;
};

std::vector<double> picked(const std::vector<Pick>& picks) {
  std::vector<double> out;
  for (const Pick& p : picks) {
    for (const int64_t site : p.sites) out.push_back(field_at(p.row, p.instance, site, 0));
  }
  return out;
}

Study c_mesh_study(const Ids& rows, const Ids& instances, const Ids& geometry, const Ids& sites,
                   const std::vector<double>& points, const Ids& selectors,
                   const std::vector<Pick>& picks) {
  gamut_error err;
  gamut_exchange* raw = nullptr;
  CHECK(gamut_exchange_new(&raw, &err) == 0);
  Study s(raw, gamut_exchange_release);
  CHECK(gamut_exchange_set_rows(s.get(), rows.data(), count(rows.size()), &err) == 0);
  CHECK(gamut_exchange_add_changing_support(
            s.get(), "mesh", "m", instances.data(), count(instances.size()), geometry.data(),
            count(geometry.size()), sites.data(), count(sites.size()), points.data(),
            count(points.size()), selectors.data(), count(selectors.size()), &err) == 0);
  add_quantity(s.get(), "t", "K", "mesh", picked(picks));
  return s;
}

void test_changing_c() {
  gamut_error err;
  const Study base = c_mesh_study({10, 11}, {7, kBig}, {0, 2, 5}, {1, 2, 1, 2, 3},
                                  {0, 0, 1, 0, 0, 0, 1, 0, 0.5, 1}, {0, 1},
                                  {{10, 7, {1, 2}}, {11, kBig, {1, 2, 3}}});
  CHECK(gamut_exchange_set_text(base.get(), "file_id", "c_mesh", &err) == 0);
  CHECK(gamut_exchange_set_revision(base.get(), 1, 0, 0, &err) == 0);
  const std::string base_path = file("changing_base.nc");
  CHECK(gamut_exchange_create(base.get(), base_path.c_str(), &err) == 0);
  const Study read = open_study(base_path);
  if (read == nullptr) return;

  // Row 20 selects new instance 4, row 21 kBig, its sites listed 3, 1, 2.
  const Study batch = c_mesh_study({20, 21}, {kBig, 4}, {0, 3, 4}, {3, 1, 2, 8},
                                   {0.5, 1, 0, 0, 1, 0, 3, 3}, {1, 0},
                                   {{20, 4, {8}}, {21, kBig, {3, 1, 2}}});
  CHECK(revise_with(read.get(), batch.get(), 2, "changing_revision.nc", 2, nullptr) == "ok");
  const Study next = open_study(file("changing_revision.nc"));
  if (next == nullptr) return;
  int64_t index = -1;
  CHECK(gamut_exchange_find(next.get(), GAMUT_EXCHANGE_SUPPORTS, "mesh", &index, &err) == 0);
  Ids ids(3), geometry(4), sites(6);
  std::vector<double> points(12);
  CHECK(gamut_exchange_support_catalog(next.get(), index, ids.data(), 3, geometry.data(), 4,
                                       sites.data(), 6, points.data(), 12, &err) == 0);
  CHECK((ids == Ids{7, kBig, 4}) && (geometry == Ids{0, 2, 5, 6}));
  CHECK((sites == Ids{1, 2, 1, 2, 3, 8}));
  CHECK((points == std::vector<double>{0, 0, 1, 0, 0, 0, 1, 0, 0.5, 1, 3, 3}));
  const Ids rows = {10, 11, 20, 21};
  Ids chosen(4), offsets(5);
  int64_t total = -1;
  CHECK(gamut_exchange_support_selection(next.get(), index, rows.data(), 4, chosen.data(), 4,
                                         offsets.data(), 5, &total, &err) == 0);
  CHECK((chosen == Ids{7, kBig, 4, kBig}) && (offsets == Ids{0, 2, 5, 6, 9}) && total == 9);
  // The field's own block carries the same segmentation.
  int64_t t = -1, extent = -1, n_values = -1;
  CHECK(gamut_exchange_find(next.get(), GAMUT_EXCHANGE_QUANTITIES, "t", &t, &err) == 0);
  std::vector<double> values(9);
  Ids block_ids(4), block_offsets(5);
  CHECK(gamut_exchange_changing_block(next.get(), t, "mesh", rows.data(), 4, nullptr, 0, &extent,
                                      1, values.data(), 9, nullptr, 0, block_ids.data(), 4,
                                      block_offsets.data(), 5, &n_values, nullptr, &err) == 0);
  CHECK(extent == 9 && n_values == 9 && block_ids == chosen && block_offsets == offsets);
  CHECK(values == picked({{10, 7, {1, 2}},
                          {11, kBig, {1, 2, 3}},
                          {20, 4, {8}},
                          {21, kBig, {1, 2, 3}}}));
}

#if !defined(_WIN32)
// The tidying after publication reports what failed in the buffer it is
// given, cut short and terminated, and needs no buffer at all.
void test_tidy() {
  const std::string staged = file("never_staged.nc");
  const std::string folder = file("no_such_folder");
  char note[2048];
  std::memset(note, 'x', sizeof note);
  ex::tidy_published(staged.c_str(), folder.c_str(), note, sizeof note);
  const std::string full = note;
  CHECK(full.compare(0, 11, "published; ") == 0);
  CHECK(full.find("\"" + staged + "\" could not be removed") != std::string::npos);
  CHECK(full.find("\"" + folder + "\" could not be written to disk") != std::string::npos);

  char tiny[8];
  std::memset(tiny, 'x', sizeof tiny);
  ex::tidy_published(staged.c_str(), folder.c_str(), tiny, sizeof tiny);
  CHECK(std::strlen(tiny) == sizeof tiny - 1 && full.compare(0, sizeof tiny - 1, tiny) == 0);
  char one = 'x';
  ex::tidy_published(staged.c_str(), folder.c_str(), &one, 1);
  CHECK(one == '\0');
  ex::tidy_published(staged.c_str(), folder.c_str(), nullptr, 0);

  // Both steps succeed: the staged name is gone and the note empty.
  const std::string real = file("staged_name");
  std::ofstream(real) << "x";
  std::memset(note, 'x', sizeof note);
  ex::tidy_published(real.c_str(), g_dir->path().string().c_str(), note, sizeof note);
  CHECK(note[0] == '\0');
  CHECK(!std::filesystem::exists(real));
}
#endif

// No refusal or success left a staged copy behind.
void test_nothing_staged() {
  for (const auto& entry : std::filesystem::directory_iterator(g_dir->path())) {
    const std::string name = entry.path().filename().string();
    CHECK(name.find(".staging-") == std::string::npos);
  }
}

}  // namespace

int main() {
  const gamut_test::ScratchDir dir("exchange_revision_files");
  g_dir = &dir;
  test_compose();
  test_empty();
  test_refusals();
  test_axes_revision();
  test_publish_once();
  test_new_files();
  test_row_limits();
  test_axis_limits();
  test_changing_compose();
  test_changing_refusals();
  test_changing_empty_base();
  test_changing_limits();
  test_changing_c();
#if !defined(_WIN32)
  test_tidy();
#endif
  test_nothing_staged();
  std::printf("exchange_revision_tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
