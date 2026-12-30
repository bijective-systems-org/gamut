// Quantities supplied in parts through the C interface
// (formats/gamut2/SPEC.md section 2.8): blocks written in order
// build exactly the quantity the one-shot builder adds, reasons included;
// a refused block changes nothing; only full coverage finishes; while a
// quantity is pending no other call reads, builds, publishes or evaluates
// the study; and the bytes read in total are decided before values or a
// reason plane are allocated.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <hdf5.h>

#include "gamut/exchange.h"
#include "identify.hpp"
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
const int64_t kTop = std::numeric_limits<int64_t>::max();

std::string outcome(int status, const gamut_error& err) {
  if (status == 0) return "ok";
  return err.rule[0] == '\0' ? std::string("error") : std::string(err.rule);
}

bool says(const gamut_error& err, const char* text) {
  return std::string(err.message).find(text) != std::string::npos;
}

const gamut_test::ScratchDir* g_dir = nullptr;

std::string file(const std::string& name) { return g_dir->file(name); }
int64_t count(std::size_t n) { return static_cast<int64_t>(n); }
std::size_t size_of(int64_t n) { return static_cast<std::size_t>(n); }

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

struct Values {
  std::vector<double> values;
  Codes reasons;
};

using Holes = std::vector<std::pair<std::size_t, uint8_t>>;

// n values first, first + 1, ..., NaN with its code at each hole.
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

int64_t quantity_index(const gamut_exchange* s, const char* name) {
  gamut_error err;
  int64_t index = -1;
  CHECK(gamut_exchange_find(s, GAMUT_EXCHANGE_QUANTITIES, name, &index, &err) == 0);
  return index;
}

struct Data {
  std::vector<double> values;
  Codes reasons;
  int64_t missing = -1;
};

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

// Missing values compared as missing, never as numbers.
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

// Holds a quantity no reasons: its values read alone.
bool no_plane(const gamut_exchange* s, const char* name, std::size_t n) {
  gamut_error err;
  std::vector<double> sink(n + 1);
  return gamut_exchange_quantity_values(s, quantity_index(s, name), sink.data(), count(n + 1),
                                        &err) == 0;
}

// --- the fixture ----------------------------------------------------------
// Three rows, a support of two sites and an axis of three frequencies:
// stress on [row, mesh, freq] holds 18 values, an explicit 0 first and its
// first missing value late, at 12; zeros, on [row], is all explicit zeros.

const std::vector<int64_t> kRows = {5, 6, 7};
const std::vector<int64_t> kSites = {20, 21};
const std::vector<double> kPoints = {0, 0, 1, 0};
const std::vector<double> kFreq = {30, 10, 20};
const char* const kFreqAxis[] = {"freq"};
const char* const kNoneAxis[] = {"none"};

const Values kStress =
    with_holes(18, 0, {{12, GAMUT_EXCHANGE_FAILED}, {13, GAMUT_EXCHANGE_WITHHELD}});
const Values kZeros = {{0, 0, 0}, Codes(3, GAMUT_EXCHANGE_PRESENT)};

Study base() {
  gamut_error err;
  Study s = fresh();
  CHECK(gamut_exchange_set_rows(s.get(), kRows.data(), 3, &err) == 0);
  CHECK(gamut_exchange_add_support(s.get(), "mesh", "m", kSites.data(), 2, kPoints.data(), 4,
                                   &err) == 0);
  CHECK(gamut_exchange_add_coordinate_axis(s.get(), "freq", "Hz", kFreq.data(), 3, &err) == 0);
  CHECK(gamut_exchange_add_coordinate_axis(s.get(), "none", "s", nullptr, 0, &err) == 0);
  return s;
}

int begin(gamut_exchange* s, const char* name, const char* support, const char* const* axes,
          int64_t n_axes, int64_t* expected, gamut_error* err) {
  return gamut_exchange_begin_quantity(s, name, "Pa", support, axes, n_axes, expected, err);
}

// Values [first, first + n) of `whole`, with their codes when `codes`.
int write(gamut_exchange* s, std::size_t first, std::size_t n, const Values& whole, bool codes,
          gamut_error* err) {
  return gamut_exchange_write_values(s, count(first), whole.values.data() + first, count(n),
                                     codes ? whole.reasons.data() + first : nullptr,
                                     codes ? count(n) : 0, err);
}

using Blocks = std::vector<std::pair<std::size_t, std::size_t>>;

// The producer's own record of the blocks the library accepted covers
// [0, n) once: each begins where the last ended, the last ends at n.
bool covers(const Blocks& blocks, std::size_t n) {
  std::size_t next = 0;
  for (const auto& b : blocks) {
    if (b.first != next || b.second == 0) return false;
    next += b.second;
  }
  return next == n;
}

// --- tests ------------------------------------------------------------------

// Blocks crossing rows and sites, a short last one, codes given, omitted
// and all 0, and a first missing value late build the quantity the
// one-shot builder adds; in memory and in a file they cannot be told apart.
void test_roundtrip() {
  gamut_error err;
  Study parts = base();
  int64_t expected = -1;
  CHECK(begin(parts.get(), "stress", "mesh", kFreqAxis, 1, &expected, &err) == 0);
  CHECK(expected == 18);
  Blocks accepted;
  const auto supply = [&](std::size_t first, std::size_t n, bool codes) {
    if (write(parts.get(), first, n, kStress, codes, &err) == 0) accepted.push_back({first, n});
  };
  supply(0, 5, false);
  supply(5, 5, true);   // every code 0
  supply(10, 5, true);  // the first missing value, at 12
  supply(15, 3, false);
  CHECK(covers(accepted, size_of(expected)));
  CHECK(gamut_exchange_finish_quantity(parts.get(), &err) == 0);

  int64_t n_zeros = -1;
  CHECK(begin(parts.get(), "zeros", nullptr, nullptr, 0, &n_zeros, &err) == 0 && n_zeros == 3);
  CHECK(write(parts.get(), 0, 2, kZeros, true, &err) == 0);
  CHECK(write(parts.get(), 2, 1, kZeros, true, &err) == 0);
  CHECK(gamut_exchange_finish_quantity(parts.get(), &err) == 0);

  Study whole = base();
  const char* freq = "freq";
  CHECK(gamut_exchange_add_quantity_with_reasons(whole.get(), "stress", "Pa", "mesh", &freq, 1,
                                                 kStress.values.data(), 18,
                                                 kStress.reasons.data(), 18, &err) == 0);
  CHECK(gamut_exchange_add_quantity_with_reasons(whole.get(), "zeros", "Pa", nullptr, nullptr, 0,
                                                 kZeros.values.data(), 3, kZeros.reasons.data(),
                                                 3, &err) == 0);

  const auto check = [](const gamut_exchange* s) {
    CHECK(same(data_of(s, "stress"), kStress));
    CHECK(same(data_of(s, "zeros"), kZeros));
    CHECK(no_plane(s, "zeros", 3));
    CHECK(!no_plane(s, "stress", 18));
    gamut_error e;
    int64_t rank = -1;
    CHECK(gamut_exchange_quantity_info(s, quantity_index(s, "stress"), nullptr, 0, nullptr, 0,
                                       nullptr, 0, &rank, nullptr, &e) == 0 && rank == 3);
  };
  check(parts.get());
  check(whole.get());
  const std::string from_parts = file("parts.nc");
  const std::string from_whole = file("whole.nc");
  CHECK(gamut_exchange_create(parts.get(), from_parts.c_str(), &err) == 0);
  CHECK(gamut_exchange_create(whole.get(), from_whole.c_str(), &err) == 0);
  for (const std::string& path : {from_parts, from_whole}) {
    const Study read = open_study(path);
    if (read != nullptr) check(read.get());
  }
}

// Each refused block changes nothing: the next correct block is accepted at
// the same offset, and a refused block that would have started the reason
// plane leaves none.
void test_refusals() {
  gamut_error err;
  Study s = base();
  int64_t expected = -1;
  CHECK(begin(s.get(), "stress", "mesh", kFreqAxis, 1, &expected, &err) == 0);
  const Values present = with_holes(18, 1, {});
  CHECK(write(s.get(), 0, 5, present, false, &err) == 0);
  const double* at5 = present.values.data() + 5;
  const auto attempt = [&](int64_t first, const double* values, int64_t n, const uint8_t* codes,
                           int64_t n_codes) {
    return outcome(gamut_exchange_write_values(s.get(), first, values, n, codes, n_codes, &err),
                   err);
  };

  // Offsets: a gap, a block again, an overlap, a negative or huge offset.
  CHECK(attempt(6, at5 + 1, 3, nullptr, 0) == "error");
  CHECK(attempt(0, present.values.data(), 5, nullptr, 0) == "error");
  CHECK(attempt(3, present.values.data() + 3, 4, nullptr, 0) == "error");
  CHECK(attempt(-1, at5, 1, nullptr, 0) == "error");
  CHECK(attempt(kTop, at5, 1, nullptr, 0) == "error");
  // Counts: empty, negative, beyond gamut/2, past the end without
  // overflow; codes other than none or one per value; NULL arrays.
  const Codes codes(14, GAMUT_EXCHANGE_PRESENT);
  CHECK(attempt(5, at5, 0, nullptr, 0) == "error");
  CHECK(attempt(5, at5, -1, nullptr, 0) == "error");
  CHECK(attempt(5, at5, kTop, nullptr, 0) == "X11");
  CHECK(attempt(5, at5, int64_t(1) << 40, nullptr, 0) == "X11");
  CHECK(attempt(5, at5, 14, nullptr, 0) == "X5");
  CHECK(attempt(5, at5, 3, codes.data(), 2) == "X5");
  CHECK(attempt(5, at5, 3, codes.data(), -1) == "error");
  CHECK(attempt(5, at5, 3, nullptr, 3) == "error");
  CHECK(attempt(5, nullptr, 3, nullptr, 0) == "error");

  // A bad last value, decided at its place in the whole quantity (9);
  // each block begins with a missing value that is never kept.
  Values late = with_holes(18, 1, {{5, GAMUT_EXCHANGE_FAILED}});
  late.values[9] = kNan;
  CHECK(outcome(write(s.get(), 5, 5, late, true, &err), err) == "X8");
  CHECK(std::string(err.path) == "quantity/stress" && says(err, "value 9 "));
  late.values[9] = 10;
  late.reasons[9] = 5;  // first unknown code
  CHECK(outcome(write(s.get(), 5, 5, late, true, &err), err) == "X12");
  late.reasons[9] = GAMUT_EXCHANGE_WITHHELD;
  CHECK(outcome(write(s.get(), 5, 5, late, true, &err), err) == "X12");

  // Omitted tail: finishing is refused and retried after the tail.
  CHECK(write(s.get(), 5, 10, present, false, &err) == 0);
  CHECK(outcome(gamut_exchange_finish_quantity(s.get(), &err), err) == "X5");
  CHECK(says(err, "15 of its 18"));
  CHECK(outcome(gamut_exchange_finish_quantity(s.get(), &err), err) == "X5");
  CHECK(write(s.get(), 15, 3, present, false, &err) == 0);
  CHECK(attempt(18, at5, 1, nullptr, 0) == "X5");
  CHECK(gamut_exchange_finish_quantity(s.get(), &err) == 0);
  CHECK(outcome(gamut_exchange_finish_quantity(s.get(), &err), err) == "error");
  CHECK(outcome(gamut_exchange_write_values(s.get(), 18, at5, 1, nullptr, 0, &err), err) ==
        "error");

  // Every refused block left nothing: no stray missing value, no plane.
  CHECK(same(data_of(s.get(), "stress"), present));
  CHECK(no_plane(s.get(), "stress", 18));
}

// While a quantity is pending, every other call refuses the study and writes
// no output, even once all its values are written; discarding or finishing
// restores it.
void test_pending() {
  gamut_error err;
  Study s = base();
  const std::vector<double> x = {1, 2, 3, 4, 5, 6};
  CHECK(gamut_exchange_add_quantity(s.get(), "x", "Pa", "mesh", x.data(), 6, &err) == 0);
  CHECK(gamut_exchange_set_text(s.get(), "file_id", "query", &err) == 0);
  CHECK(gamut_exchange_set_revision(s.get(), 1, 0, 0, &err) == 0);
  // A contract taking x from this study and giving y on a one-site support.
  const Study layout = fresh();
  const int64_t site = 1;
  const double point[] = {0, 0};
  CHECK(gamut_exchange_set_rows(layout.get(), nullptr, 0, &err) == 0);
  CHECK(gamut_exchange_add_support(layout.get(), "mesh", "m", kSites.data(), 2, kPoints.data(), 4,
                                   &err) == 0);
  CHECK(gamut_exchange_add_support(layout.get(), "probe", "m", &site, 1, point, 2, &err) == 0);
  CHECK(gamut_exchange_add_quantity(layout.get(), "x", "Pa", "mesh", nullptr, 0, &err) == 0);
  CHECK(gamut_exchange_add_quantity(layout.get(), "y", "Pa", "probe", nullptr, 0, &err) == 0);
  const gamut_test::OneOperation op{"probe", "test.probe/1", {"x"}, {"y"}, nullptr};
  const std::string model_path = file("model.nc");
  CHECK(gamut_test::create_contract(layout.get(), "model", 1, op, model_path, &err) == 0);
  const gamut_test::Contract model = gamut_test::open_contract(model_path, &err);

  // All zeros, all written, never finished.
  int64_t expected = -1;
  CHECK(begin(s.get(), "zeros", nullptr, nullptr, 0, &expected, &err) == 0 && expected == 3);
  CHECK(write(s.get(), 0, 3, kZeros, false, &err) == 0);

  const auto refused = [&](int status) {
    return status != 0 && err.rule[0] == '\0' && says(err, "being written in parts");
  };
  int64_t n = -7;
  int64_t index = -7;
  std::vector<int64_t> ids(3, -7);
  CHECK(refused(gamut_exchange_count(s.get(), GAMUT_EXCHANGE_QUANTITIES, &n, &err)));
  CHECK(refused(gamut_exchange_find(s.get(), GAMUT_EXCHANGE_QUANTITIES, "x", &index, &err)));
  CHECK(refused(gamut_exchange_rows(s.get(), ids.data(), 3, &n, &err)));
  CHECK(refused(gamut_exchange_quantity_block(s.get(), 0, nullptr, 0, nullptr, 0, nullptr, 0,
                                              nullptr, 0, nullptr, 0, &n, &index, &err)));
  CHECK(n == -7 && index == -7 && ids == std::vector<int64_t>(3, -7));
  CHECK(refused(gamut_exchange_set_text(s.get(), "note", "later", &err)));
  CHECK(refused(gamut_exchange_add_quantity(s.get(), "z", "Pa", nullptr, x.data(), 3, &err)));
  CHECK(refused(begin(s.get(), "other", nullptr, nullptr, 0, &expected, &err)));
  CHECK(expected == 3);

  const std::string path = file("pending.nc");
  const Study batch = fresh();
  CHECK(refused(gamut_exchange_create(s.get(), path.c_str(), &err)));
  CHECK(refused(gamut_exchange_create_revision(s.get(), batch.get(), 2, path.c_str(), &n, &err)));
  CHECK(refused(gamut_exchange_create_revision(batch.get(), s.get(), 2, path.c_str(), &n, &err)));
  // Neither a layout nor a query.
  const gamut_exchange_operation pending_op = {"probe", "test.probe/1", nullptr, nullptr, 0,
                                               nullptr, nullptr, 0, nullptr};
  const gamut_exchange_contract_spec pending_layout = {s.get(), "model", 2, 0, 0, &pending_op, 1};
  CHECK(refused(gamut_exchange_create_contract(&pending_layout, path.c_str(), &err)));
  gamut_exchange_request* request = nullptr;
  CHECK(refused(gamut_exchange_prepare_request(model.get(), s.get(), &kRows[0], 1, "result", 1,
                                               &request, &err)));
  CHECK(request == nullptr);
  CHECK(n == -7 && !std::filesystem::exists(path));

  // Discarded: the study is as it was, and the name is free again.
  CHECK(gamut_exchange_discard_quantity(s.get(), &err) == 0);
  CHECK(outcome(gamut_exchange_discard_quantity(s.get(), &err), err) == "error");
  CHECK(gamut_exchange_count(s.get(), GAMUT_EXCHANGE_QUANTITIES, &n, &err) == 0 && n == 1);
  CHECK(gamut_exchange_create(s.get(), path.c_str(), &err) == 0);
  const Study read = open_study(path);
  if (read != nullptr) {
    CHECK(gamut_exchange_count(read.get(), GAMUT_EXCHANGE_QUANTITIES, &n, &err) == 0 && n == 1);
  }

  // Finished: usable again, as a query too.
  CHECK(begin(s.get(), "zeros", nullptr, nullptr, 0, &expected, &err) == 0);
  CHECK(write(s.get(), 0, 3, kZeros, false, &err) == 0);
  CHECK(gamut_exchange_finish_quantity(s.get(), &err) == 0);
  CHECK(same(data_of(s.get(), "zeros"), kZeros));
  const gamut_test::Request ready =
      gamut_test::prepare_request(model.get(), s.get(), {kRows[0]}, "result", 1, &err);
  CHECK(ready != nullptr);
  const double answer = 42;
  CHECK(gamut_test::publish_answers(ready.get(), {{"y", &answer}}, file("result.nc"), &err) == 0);

  // Released while pending.
  Study dropped = base();
  CHECK(begin(dropped.get(), "zeros", nullptr, nullptr, 0, &expected, &err) == 0);
  CHECK(write(dropped.get(), 0, 1, kZeros, false, &err) == 0);
  dropped.reset();
}

// A refused declaration begins nothing; a study read from a file begins
// nothing and has nothing pending.
void test_declaration() {
  gamut_error err;
  Study s = base();
  const char* const unknown[] = {"time"};
  const char* const twice[] = {"freq", "freq"};
  int64_t expected = -7;
  CHECK(outcome(begin(s.get(), "q", nullptr, unknown, 1, &expected, &err), err) == "X3");
  CHECK(outcome(begin(s.get(), "q", nullptr, twice, 2, &expected, &err), err) == "X3");
  CHECK(outcome(begin(s.get(), "q", "nowhere", nullptr, 0, &expected, &err), err) == "X3");
  CHECK(outcome(begin(s.get(), "freq", nullptr, nullptr, 0, &expected, &err), err) == "X3");
  CHECK(outcome(begin(s.get(), "q", nullptr, nullptr, 9, &expected, &err), err) == "X11");
  CHECK(outcome(gamut_exchange_begin_quantity(s.get(), "q", "m//s", nullptr, nullptr, 0,
                                              &expected, &err), err) == "X9");
  CHECK(expected == -7);
  CHECK(outcome(write(s.get(), 0, 1, kZeros, false, &err), err) == "error");
  CHECK(outcome(gamut_exchange_finish_quantity(s.get(), &err), err) == "error");
  int64_t n = -1;
  CHECK(gamut_exchange_count(s.get(), GAMUT_EXCHANGE_QUANTITIES, &n, &err) == 0 && n == 0);

  const std::string path = file("declared.nc");
  CHECK(gamut_exchange_create(s.get(), path.c_str(), &err) == 0);
  const Study read = open_study(path);
  if (read == nullptr) return;
  CHECK(outcome(begin(read.get(), "q", nullptr, nullptr, 0, &expected, &err), err) == "error");
  CHECK(outcome(write(read.get(), 0, 1, kZeros, false, &err), err) == "error");
  CHECK(outcome(gamut_exchange_discard_quantity(read.get(), &err), err) == "error");
  CHECK(expected == -7);
}

// A shape holding no values finishes at once and accepts no block; it keeps
// its rank, with no rows as with an extent of 0.
void test_zero_extent() {
  gamut_error err;
  Study s = base();
  int64_t expected = -1;
  CHECK(begin(s.get(), "empty", "mesh", kNoneAxis, 1, &expected, &err) == 0 && expected == 0);
  CHECK(outcome(write(s.get(), 0, 1, kZeros, false, &err), err) == "X5");
  CHECK(gamut_exchange_finish_quantity(s.get(), &err) == 0);
  int64_t rank = -1;
  int64_t n = -1;
  CHECK(gamut_exchange_quantity_info(s.get(), quantity_index(s.get(), "empty"), nullptr, 0,
                                     nullptr, 0, nullptr, 0, &rank, &n, &err) == 0);
  CHECK(rank == 3 && n == 0);

  Study no_rows = fresh();
  CHECK(begin(no_rows.get(), "q", nullptr, nullptr, 0, &expected, &err) == 0 && expected == 0);
  CHECK(gamut_exchange_finish_quantity(no_rows.get(), &err) == 0);
  const std::string path = file("zero.nc");
  CHECK(gamut_exchange_create(no_rows.get(), path.c_str(), &err) == 0);
}

// --- the byte budget --------------------------------------------------------

namespace ex = gamut_core::exchange;

std::vector<double> positions(std::size_t n) {
  std::vector<double> out(n);
  for (std::size_t k = 0; k < n; ++k) out[k] = static_cast<double>(k);
  return out;
}

// The rule of a core refusal, or "ok".
template <class Call>
std::string rule_of(Call call) {
  try {
    call();
    return "ok";
  } catch (const gamut_core::Error& e) {
    return e.rule();
  }
}

// A full check can visit every block even when the values do not fit in memory together.
void test_validation_budget() {
  const gamut_test::Writing marked("3.1");
  const std::string path = file("budget.gamut");
  gamut_error err;
  const int64_t row = 1;
  const char* axis = "sample";
  const std::vector<double> p(125000, 3.5);
  Study s = fresh();
  CHECK(gamut_exchange_set_rows(s.get(), &row, 1, &err) == 0);
  CHECK(gamut_exchange_add_index_axis(s.get(), axis, count(p.size()), &err) == 0);
  for (const char* name : {"a", "b", "c", "d"}) {
    CHECK(gamut_exchange_add_quantity_with_reasons(s.get(), name, "Pa", nullptr, &axis, 1, p.data(), count(p.size()),
                                                   nullptr, 0, &err) == 0);
  }
  CHECK(gamut_exchange_create(s.get(), path.c_str(), &err) == 0);
  ex::ReadOptions options;
  options.memory = 2000000;  // Each array fits individually. The four together do not.
  CHECK(rule_of([&] { ex::read_study(path, options); }) == "V2");
  std::optional<gamut_core::Error> warning;
  const auto error = ex::first_error(path, warning, options.memory);
  if (error) std::fprintf(stderr, "validation: %s\n", error->what());
  CHECK(!error && !warning);
}

// One row on two axes of 16384 positions is 2^28 values, within the count,
// but its 2^31 bytes leave none for the row and the axes. Declaring it, in
// parts or whole, is refused before anything is reserved for it or any
// value is read, and leaves nothing pending.
void test_byte_preflight() {
  const gamut_test::Writing old("3.0");
  gamut_error err;
  Study s = fresh();
  const int64_t row = 1;
  const std::vector<double> side = positions(16384);
  CHECK(gamut_exchange_set_rows(s.get(), &row, 1, &err) == 0);
  CHECK(gamut_exchange_add_coordinate_axis(s.get(), "u", "m", side.data(), 16384, &err) == 0);
  CHECK(gamut_exchange_add_coordinate_axis(s.get(), "v", "m", side.data(), 16384, &err) == 0);
  const char* const uv[] = {"u", "v"};
  int64_t expected = -7;
  CHECK(outcome(begin(s.get(), "q", nullptr, uv, 2, &expected, &err), err) == "X11");
  CHECK(expected == -7 && says(err, "bytes of values"));
  int64_t n = -1;
  CHECK(gamut_exchange_count(s.get(), GAMUT_EXCHANGE_QUANTITIES, &n, &err) == 0 && n == 0);
  CHECK(outcome(gamut_exchange_add_quantity_with_reasons(s.get(), "q", "Pa", nullptr, uv, 2,
                                                         nullptr, int64_t(1) << 28, nullptr, 0,
                                                         &err),
                err) == "X11");
  CHECK(says(err, "bytes of values"));
}

// A quantity whose values fit the bytes read in total but whose plane would
// not. Another quantity is declared beside it and never given values: the
// budget counts shapes, so it spends 2^31 bytes less a little without
// allocating them. Explicit zeros are accepted, a late first missing value
// is refused (X11) and changes nothing, and the quantity finishes present.
void test_late_plane() {
  const gamut_test::Writing old("3.0");
  const std::size_t side = 16382;
  const std::size_t n = 16000;
  // One row ID, the coordinates of a, b and c, the declared [row, a, b]
  // and the new [row, c]; with a plane, a byte more per value of it.
  const std::uint64_t present = 8 * ((side + 1) * (side + 1) + 2 * n);
  CHECK(present <= ex::kMaxTotalBytes && present + n > ex::kMaxTotalBytes);

  ex::Study study;
  study.rows = {1};
  for (const char* name : {"a", "b", "c"}) {
    ex::Axis a;
    a.name = name;
    a.units = "m";
    a.coordinates = positions(name[0] == 'c' ? n : side);
    study.axes.push_back(std::move(a));
  }
  ex::Quantity declared;
  declared.name = "declared";
  declared.units = "1";
  declared.axes = {"a", "b"};
  study.quantities.push_back(declared);

  ex::Quantity late;
  late.name = "late";
  late.units = "Pa";
  late.axes = {"c"};
  ex::QuantitySupply supply(study, late);
  CHECK(supply.expected() == n);
  const std::vector<double> ones(n, 1);
  const Codes zeros(n, GAMUT_EXCHANGE_PRESENT);
  CHECK(rule_of([&] {
          supply.check_block(0, 10, 10);
          supply.append(ones.data(), 10, zeros.data());
        }) == "ok");
  const double hole[] = {kNan};
  const uint8_t failed[] = {GAMUT_EXCHANGE_FAILED};
  CHECK(rule_of([&] { supply.append(hole, 1, failed); }) == "X11");
  CHECK(supply.written() == 10 && supply.quantity().reasons.empty());
  CHECK(rule_of([&] {
          supply.check_block(10, n - 10, 0);
          supply.append(ones.data() + 10, n - 10, nullptr);
          supply.add_to(study);
        }) == "ok");
  CHECK(study.quantities.size() == 2 && study.quantities.back().reasons.empty());
}

ex::Axis coordinate_axis(const char* name, std::size_t n) {
  ex::Axis a;
  a.name = name;
  a.units = "m";
  a.coordinates = positions(n);
  return a;
}

// One row, axes a and b of 16382 positions, and a quantity on [row, a, b]
// declared without values. The budget counts its shape, so with the row
// and the axes the study holds 8 x 16383^2 bytes, 262136 below 2^31,
// without allocating them.
const std::uint64_t kBulkBytes = std::uint64_t(8) * 16383 * 16383;

ex::Study bulk() {
  ex::Study study;
  study.rows = {1};
  for (const char* name : {"a", "b"}) study.axes.push_back(coordinate_axis(name, 16382));
  ex::Quantity declared;
  declared.name = "declared";
  declared.units = "1";
  declared.axes = {"a", "b"};
  study.quantities.push_back(declared);
  return study;
}

// Every value of `supply`, all present, as the one-shot builder gives them.
void fill(ex::QuantitySupply& supply, const std::vector<double>& values) {
  supply.check_whole(values.size(), 0);
  supply.append(values.data(), values.size(), nullptr);
}

ex::Quantity scalar(const std::string& name) {
  ex::Quantity q;
  q.name = name;
  q.units = "Pa";
  return q;
}

// The bytes read in total bound adding a support, an axis of either kind or
// a correspondence, decided from its count before any array is copied: a
// site is 24 bytes (an ID and a point), an axis position 8 (a coordinate, or
// a label's position, whatever its text), a pair 16 (two IDs). Each at its
// boundary and one past it, and at a full study; no count wraps. The rows
// are decided in place of the study's own, never added to them.
void test_builder_bytes() {
  const gamut_test::Writing old("3.0");
  ex::Study study = bulk();
  CHECK(ex::kMaxTotalBytes - kBulkBytes == 262136);
  // A coordinate axis of 32667 positions leaves 800 bytes.
  study.axes.push_back(coordinate_axis("pad", 32667));
  const auto with = [&](ex::Piece piece, std::uint64_t n) {
    return rule_of([&] { ex::check_bytes_with(study, piece, n); });
  };
  CHECK(with(ex::Piece::Support, 33) == "ok");
  CHECK(with(ex::Piece::Support, 34) == "X11");
  CHECK(with(ex::Piece::Axis, 100) == "ok");
  CHECK(with(ex::Piece::Axis, 101) == "X11");
  CHECK(with(ex::Piece::Correspondence, 50) == "ok");
  CHECK(with(ex::Piece::Correspondence, 51) == "X11");
  const std::uint64_t top = std::numeric_limits<std::uint64_t>::max();
  for (const ex::Piece piece : {ex::Piece::Support, ex::Piece::Axis, ex::Piece::Correspondence}) {
    CHECK(with(piece, top) == "X11");
  }
  std::string said;
  try {
    ex::check_bytes_with(study, ex::Piece::Axis, 101);
  } catch (const gamut_core::Error& e) {
    said = e.what();
  }
  CHECK(said.find("bytes of values; 101 axis positions") != std::string::npos);

  // Exactly full: an empty piece still fits, one element does not.
  study.axes.back().coordinates = positions(32767);
  for (const ex::Piece piece : {ex::Piece::Support, ex::Piece::Axis, ex::Piece::Correspondence}) {
    CHECK(with(piece, 0) == "ok");
    CHECK(with(piece, 1) == "X11");
  }

  // Holding three rows, the study is decided with the one that replaces
  // them, not four; with two, the declared quantity alone doubles.
  ex::Study rows = bulk();
  rows.rows = {1, 2, 3};
  CHECK(rule_of([&] { ex::check_row_limits(rows, 1); }) == "ok");
  CHECK(rule_of([&] { ex::check_row_limits(rows, 2); }) == "X11");
}

// Supplies declared against one study through the internal API: once one
// is added, another is decided against the study as it is now. A name the
// first took, the last place for a quantity, or the bytes the first spent
// refuse it, and leave the study and the refused supply as they were.
void test_stale_supply() {
  const gamut_test::Writing old("3.0");
  ex::Study named;
  named.rows = {1, 2};
  const std::vector<double> two = {1, 2};
  ex::QuantitySupply first(named, scalar("q"));
  ex::QuantitySupply again(named, scalar("q"));
  CHECK(rule_of([&] { fill(first, two); first.add_to(named); }) == "ok");
  CHECK(rule_of([&] { fill(again, two); again.add_to(named); }) == "X3");
  CHECK(named.quantities.size() == 1 && again.written() == 2);

  // No rows, so no quantity holds values.
  ex::Study crowded;
  for (std::size_t k = 0; k + 1 < ex::kMaxQuantities; ++k) {
    crowded.quantities.push_back(scalar("q" + std::to_string(k)));
  }
  ex::QuantitySupply last(crowded, scalar("last"));
  ex::QuantitySupply over(crowded, scalar("over"));
  CHECK(rule_of([&] { last.add_to(crowded); }) == "ok");
  CHECK(rule_of([&] { over.add_to(crowded); }) == "X11");
  CHECK(crowded.quantities.size() == ex::kMaxQuantities);

  // An axis c of 16000 positions leaves 134136 bytes: room for one [row, c]
  // of 128000, not two.
  ex::Study spent = bulk();
  spent.axes.push_back(coordinate_axis("c", 16000));
  ex::Quantity p = scalar("p");
  p.axes = {"c"};
  ex::Quantity r = scalar("r");
  r.axes = {"c"};
  ex::QuantitySupply on_p(spent, p);
  ex::QuantitySupply on_r(spent, r);
  const std::vector<double> ones(16000, 1);
  CHECK(rule_of([&] { fill(on_p, ones); on_p.add_to(spent); }) == "ok");
  CHECK(rule_of([&] { fill(on_r, ones); }) == "ok");
  CHECK(rule_of([&] { on_r.add_to(spent); }) == "X11");
  CHECK(spent.quantities.size() == 2 && on_r.written() == 16000);
}

}  // namespace

int main() {
  H5Eset_auto2(H5E_DEFAULT, nullptr, nullptr);
  const gamut_test::ScratchDir dir("exchange_parts_files");
  g_dir = &dir;
  test_roundtrip();
  test_refusals();
  test_pending();
  test_declaration();
  test_zero_extent();
  test_validation_budget();
  test_byte_preflight();
  test_late_plane();
  test_builder_bytes();
  test_stale_supply();
  std::printf("exchange_parts_tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
