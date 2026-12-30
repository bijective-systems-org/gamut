// Tests of the gamut/2 C++ interface, include/gamut/exchange.hpp,
// linked to the shared library as a program using it would be: a first
// study read back exactly, the shapes the core plans and the header holds
// values to, zero and mixed shapes, refusals that change nothing, moving
// and changing geometry with its cells and fields, the declarations a study
// makes about its quantities, labels on sites and cells, and a model
// contract inspected and applied, with the lifetimes of what each object
// owns.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include <gamut/exchange.hpp>
#include <gamut/study.hpp>

#include "scratch_dir.hpp"

namespace {

namespace gx = gamut::exchange;

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                                 \
  do {                                                                              \
    ++g_checks;                                                                     \
    if (!(cond)) {                                                                  \
      ++g_failures;                                                                 \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
    }                                                                               \
  } while (0)

// The rule a call is refused with ("error" when it names none), or "" when
// it succeeds.
template <class F>
std::string refused(F f) {
  try {
    f();
  } catch (const gamut::Error& e) {
    return e.rule().empty() ? std::string("error") : e.rule();
  }
  return std::string();
}

const char kMarking[] = "Example data for the design team";
const int64_t kLargeRow = (int64_t(1) << 53) + 1;   // not a float64
const double kNan = std::numeric_limits<double>::quiet_NaN();

template <class T>
bool same_bits(const std::vector<T>& a, const std::vector<T>& b) {
  return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(T)) == 0);
}

bool published_notice(const std::string& notice) {
  return notice.empty() || notice.rfind("published; ", 0) == 0;
}

// --- lifetimes, decided at compile time ---------------------------------------

template <class T, class = void>
struct GivesLayout : std::false_type {};
template <class T>
struct GivesLayout<T, std::void_t<decltype(std::declval<T>().layout())>> : std::true_type {};
template <class T, class = void>
struct GivesNumbers : std::false_type {};
template <class T>
struct GivesNumbers<T, std::void_t<decltype(std::declval<T>().numbers(std::string()))>> : std::true_type {};
template <class T, class = void>
struct GivesInputs : std::false_type {};
template <class T>
struct GivesInputs<T, std::void_t<decltype(std::declval<T>().inputs())>> : std::true_type {};

template <class T, class = void>
struct GivesHandle : std::false_type {};
template <class T>
struct GivesHandle<T, std::void_t<decltype(std::declval<T>().handle())>> : std::true_type {};
static_assert(GivesHandle<gx::Study&>::value && GivesHandle<const gx::Numbers&>::value &&
                  !GivesHandle<gx::Study>::value && !GivesHandle<gx::Numbers>::value &&
                  !GivesHandle<gx::Contract>::value && !GivesHandle<gx::Request>::value,
              "a temporary owner cannot lend its handle");
static_assert(GivesLayout<const gx::Contract&>::value && !GivesLayout<gx::Contract>::value,
              "a view of a temporary contract's layout would dangle");
static_assert(GivesNumbers<const gx::Contract&>::value && !GivesNumbers<gx::Contract>::value,
              "a view of a temporary contract's numbers would dangle");
static_assert(GivesInputs<const gx::Request&>::value && !GivesInputs<gx::Request>::value,
              "a view of a temporary request's inputs would dangle");
static_assert(std::is_constructible_v<gx::StudyView, gx::Study&> &&
                  !std::is_constructible_v<gx::StudyView, gx::Study&&>,
              "a study that lives can be viewed, a temporary one cannot");
static_assert(!std::is_constructible_v<gx::NumbersView, gx::Numbers&&>,
              "a temporary dictionary cannot be viewed");
static_assert(!std::is_assignable_v<gx::StudyView&, const gx::StudyView&> &&
                  !std::is_assignable_v<gx::NumbersView&, const gx::NumbersView&>,
              "a view must not rebind an owner's handle");
static_assert(!std::is_constructible_v<gx::StudyView, const gx::Study&&> &&
                  !std::is_constructible_v<gx::NumbersView, const gx::Numbers&&>,
              "a const temporary cannot back a view");
static_assert(!std::is_constructible_v<gx::Study, const gamut_exchange*>,
              "a viewed handle is never owned");
static_assert(!std::is_copy_constructible_v<gx::Study> && std::is_nothrow_move_constructible_v<gx::Study> &&
                  !std::is_copy_constructible_v<gx::Contract> &&
                  std::is_nothrow_move_constructible_v<gx::Contract> &&
                  !std::is_copy_constructible_v<gx::Request> &&
                  std::is_nothrow_move_constructible_v<gx::Request> &&
                  !std::is_copy_constructible_v<gx::Numbers> && std::is_nothrow_move_constructible_v<gx::Numbers>,
              "each owner has one owner");

// --- a first study --------------------------------------------------------------

// Every kind this header writes, in one study of three rows: row values of
// each element type, missing reasons, a status label, a fixed support with
// a cell, a label axis, an empty coordinate axis, constants, and a changing
// support.
void test_first_study() {
  const gamut_test::ScratchDir scratch("exchange_header_first");
  const std::string path = scratch.file("bench.nc");
  const std::vector<int64_t> rows = {42, 7, kLargeRow};
  const std::vector<double> speed = {-0.0, 2.5, 3.25};
  const std::vector<int64_t> counts = {1, 2, kLargeRow};
  std::vector<float> wall;   // [row, site, station]: 100 row + 10 site + station
  for (int r = 0; r < 3; ++r)
    for (int s = 0; s < 3; ++s)
      for (int k = 0; k < 2; ++k) wall.push_back(static_cast<float>(100 * r + 10 * s + k));
  {
    gx::Study s;
    s.set_text("file_id", "bench");
    s.set_revision(1);
    s.set_text("marking", kMarking);
    s.set_text("title", "Probe bench");
    s.set_text("note", "replaced");
    s.set_text("note", std::nullopt);
    s.set_rows(rows);
    s.add_row_label("status", "status", {"converged", "failed"}, std::vector<int32_t>{0, 1, 0});
    s.add_typed_quantity("speed", "m/s", {3}, speed);
    s.add_typed_quantity("drag", "N", {3}, std::vector<double>{1.25, kNan, 1.5}, {}, "", {0, GAMUT_EXCHANGE_WITHHELD, 0});
    s.add_typed_quantity("count", "1", {3}, counts);
    s.add_support("face", "m", 2, {3, 9, 11}, {0, 0, 1, 0, 0, 1});
    s.set_cells("face", {7}, {5}, {0, 3}, {3, 9, 11});
    s.add_label_axis("station", {"inlet", "outlet"});
    s.add_typed_quantity("wall", "K", {3, 3, 2}, wall, {"station"}, "face");
    s.add_cell_quantity("flux", "W m-2", {3, 1}, std::vector<double>{1.5, 2.5, 3.5}, "face");
    s.add_coordinate_axis("band", "Hz", {});
    s.add_typed_quantity("spectrum", "Pa", {3, 0}, std::vector<double>{}, {"band"});
    s.add_constant("area", "m2", 12.5);
    s.add_constant("seed", "1", kLargeRow);

    // Rows 42, 7 and 2^53 + 1 select catalog positions 1, 0, 0, so
    // 1 + 2 + 2 sampled sites.
    s.add_changing_support("probes", "m", 1, {4, 9}, {0, 2, 3}, {10, 11, 20}, {0.0, 1.0, 0.5}, {1, 0, 0});
    const gx::Plan probes = s.plan("p_probe", "kPa", "probes", {}, GAMUT_FLOAT64, GAMUT_EXCHANGE_SITE_VALUES);
    CHECK(probes.shape == std::vector<int64_t>{5} &&
          probes.roles == std::vector<int>{GAMUT_EXCHANGE_SAMPLE_DIMENSION});
    s.add_typed_quantity("p_probe", "kPa", {5}, std::vector<double>{99.5, 101.0, 101.5, 102.0, 102.5}, {}, "probes");

    CHECK(published_notice(s.create(path)));
    CHECK(refused([&] { s.create(path); }) != "");   // never replaced
  }
  CHECK(gx::identify(path) == GAMUT_EXCHANGE_STUDY);
  CHECK(gx::format() == "gamut/2");

  gx::Study opened = gx::open(path);
  const gx::StudyView s = opened;
  CHECK(s.text("marking") == std::optional<std::string>(kMarking));
  CHECK(s.text("title") == std::optional<std::string>("Probe bench"));
  CHECK(!s.text("note"));
  CHECK(s.revision().first == std::optional<int64_t>(1) && !s.revision().second);
  CHECK(s.rows() == rows && s.row_count() == 3);
  CHECK(!s.attribution());
  CHECK((s.names(GAMUT_EXCHANGE_QUANTITIES) ==
         std::vector<std::string>{"speed", "drag", "count", "wall", "flux", "spectrum", "area", "seed", "p_probe"}));
  CHECK((s.names(GAMUT_EXCHANGE_SUPPORTS) == std::vector<std::string>{"face", "probes"}));

  // Exact: the sign of a zero, an int64 above 2^53, a float32.
  const gx::Block<double> v = s.typed_values<double>("speed");
  CHECK(same_bits(v.values, speed) && std::signbit(v.values.at(0)) && v.shape == std::vector<int64_t>{3});
  CHECK(v.n_missing == 0 && v.reasons == std::vector<uint8_t>(3, 0));
  CHECK(s.typed_values<int64_t>("count").values == counts);
  CHECK(same_bits(s.typed_values<float>("wall").values, wall));
  CHECK(s.constant<double>("area") == 12.5 && s.constant<int64_t>("seed") == kLargeRow);
  CHECK(s.describe("area").dimensions.empty() && s.describe("area").support.empty());
  // Never read as another type, or a quantity as a constant.
  CHECK(refused([&] { s.typed_values<float>("speed"); }) != "");
  CHECK(refused([&] { s.constant<double>("speed"); }) == "error");
  CHECK(refused([&] { s.block<double>("wall", rows); }) != "");

  const gx::Description d = s.describe("wall");
  CHECK(d.dtype == GAMUT_FLOAT32 && d.units == "K" && d.support == "face");
  CHECK(d.shape() == (std::vector<int64_t>{3, 3, 2}) && d.dimensions.size() == 3);
  if (d.dimensions.size() == 3) {
    CHECK(d.dimensions[0].role == GAMUT_EXCHANGE_ROW_DIMENSION && d.dimensions[0].name == "row");
    CHECK(d.dimensions[1].role == GAMUT_EXCHANGE_SITE_DIMENSION && d.dimensions[1].name == "face");
    CHECK(d.dimensions[2].role == GAMUT_EXCHANGE_AXIS_DIMENSION && d.dimensions[2].name == "station");
  }

  // Rows by ID in the caller's order; spans keep every dimension.
  const gx::Block<float> b = s.block<float>("wall", {kLargeRow, 42}, {{"station", 1, 1}, {"face", 2, 1}});
  CHECK(b.shape == (std::vector<int64_t>{2, 1, 1}) && b.values == (std::vector<float>{221, 21}));
  CHECK(s.block<float>("wall", {}).shape == (std::vector<int64_t>{0, 3, 2}));
  CHECK(s.block<float>("wall", {}).values.empty());
  CHECK(refused([&] { s.block<float>("wall", {42}, {{"depth", 0, 1}}); }) != "");
  CHECK(refused([&] { s.block<float>("wall", {5}); }) != "");
  try {
    s.block<double>("wall", {42});
    CHECK(false);
  } catch (const gamut::Error& e) {
    CHECK(std::string(e.what()) ==
          "wall is stored as float32, and was asked for as float64; read it in its stored type");
  }

  // A dimension of extent zero still has its place.
  CHECK(s.describe("spectrum").shape() == (std::vector<int64_t>{3, 0}));
  CHECK(s.block<double>("spectrum", {7}).shape == (std::vector<int64_t>{1, 0}));
  CHECK(s.typed_values<double>("spectrum").values.empty());
  const gx::Axis band = s.axis("band");
  CHECK(band.kind == GAMUT_EXCHANGE_COORDINATES && band.length == 0 && band.units == "Hz");
  const gx::Axis station = s.axis("station");
  CHECK(station.kind == GAMUT_EXCHANGE_LABELS && station.labels == (std::vector<std::string>{"inlet", "outlet"}));

  // A missing value: NaN beside its reason.
  const gx::Block<double> drag = s.block<double>("drag", {7, 42});
  CHECK(drag.n_missing == 1 && std::isnan(drag.values.at(0)) && drag.values.at(1) == 1.25);
  CHECK(drag.reasons == (std::vector<uint8_t>{GAMUT_EXCHANGE_WITHHELD, GAMUT_EXCHANGE_PRESENT}));

  const gx::Block<double> flux = s.cell_block<double>("flux", "face", {42});
  CHECK(flux.shape == (std::vector<int64_t>{1, 1}) && flux.values == std::vector<double>{1.5});
  CHECK(refused([&] { s.cell_block<double>("flux", "probes", {42}); }) != "");
  CHECK(refused([&] { s.block<double>("flux", {42}); }) != "");

  const gx::ChangingBlock<double> c = s.changing_block<double>("p_probe", "probes", {7, 42});
  CHECK(c.shape == std::vector<int64_t>{3} && c.values == (std::vector<double>{101.0, 101.5, 99.5}));
  CHECK(c.instance_ids == (std::vector<int64_t>{4, 9}) && c.row_offsets == (std::vector<int64_t>{0, 2, 3}));
  const gx::ChangingBlock<double> none = s.changing_block<double>("p_probe", "probes", {});
  CHECK(none.shape == std::vector<int64_t>{0} && none.values.empty() && none.instance_ids.empty() &&
        none.row_offsets == std::vector<int64_t>{0});
  CHECK(refused([&] { s.changing_block<double>("p_probe", "face", {7}); }) != "");
  CHECK(refused([&] { s.block<double>("p_probe", {7}); }) != "");

  const gx::Support face = s.support("face");
  CHECK(face.units == "m" && face.dimensions == 2 && face.site_ids == (std::vector<int64_t>{3, 9, 11}));
  CHECK(face.points == (std::vector<double>{0, 0, 1, 0, 0, 1}));
  CHECK(refused([&] { s.support("probes"); }) != "");   // a changing support is not fixed

  const gx::RowLabel status = s.row_label("status");
  CHECK(status.role == "status" && status.categories == (std::vector<std::string>{"converged", "failed"}));
  CHECK(std::get_if<std::vector<int32_t>>(&status.codes) &&
        std::get<std::vector<int32_t>>(status.codes) == (std::vector<int32_t>{0, 1, 0}));

  // A study read from a file is not changed by a builder.
  CHECK(refused([&] { opened.set_text("title", "edited"); }) == "error");
  CHECK(opened.text("title") == std::optional<std::string>("Probe bench"));
}

// New rows make a new revision of a study read from a file.
void test_revision() {
  const gamut_test::ScratchDir scratch("exchange_header_revision");
  const std::string first = scratch.file("r1.nc"), second = scratch.file("r2.nc");
  {
    gx::Study s;
    s.set_text("file_id", "quickstart");
    s.set_revision(1);
    s.set_text("marking", kMarking);
    s.set_rows({7, 12});
    s.add_typed_quantity("inlet_pressure", "kPa", {2}, std::vector<double>{101.3, 100.4});
    s.create(first);
  }
  const gx::Study base = gx::open(first);
  gx::Study batch;
  batch.set_text("marking", kMarking);
  batch.set_rows({kLargeRow});
  batch.add_typed_quantity("inlet_pressure", "kPa", {1}, std::vector<double>{99.8});
  CHECK(refused([&] { base.create_revision(batch, 1, second); }) != "");   // not after the base
  const auto [appended, notice] = base.create_revision(batch, 2, second);
  CHECK(appended == 1 && published_notice(notice));
  const gx::Study r2 = gx::open(second);
  CHECK(r2.rows() == (std::vector<int64_t>{7, 12, kLargeRow}));
  CHECK(r2.revision().first == std::optional<int64_t>(2) && r2.revision().second == std::optional<int64_t>(1));
  CHECK(r2.typed_values<double>("inlet_pressure").values == (std::vector<double>{101.3, 100.4, 99.8}));
}

// The shape a caller supplies is the plan's, or nothing reaches C; the
// core decides every count and value.  A refusal changes nothing.
void test_shapes() {
  gx::Study s;
  s.set_rows({1, 2});
  s.add_support("face", "m", 2, {3, 9, 11}, {0, 0, 1, 0, 0, 1});
  s.add_index_axis("k", 2);

  const gx::Plan site = s.plan("w", "K", "face", {"k"}, GAMUT_FLOAT64, GAMUT_EXCHANGE_SITE_VALUES);
  CHECK(site.shape == (std::vector<int64_t>{2, 3, 2}) && site.n_values == 12);
  CHECK(site.roles == (std::vector<int>{GAMUT_EXCHANGE_ROW_DIMENSION, GAMUT_EXCHANGE_SITE_DIMENSION,
                                        GAMUT_EXCHANGE_AXIS_DIMENSION}));
  CHECK(s.plan("w", "K", "", {"k"}, GAMUT_INT64, GAMUT_EXCHANGE_ROW_VALUES).shape == (std::vector<int64_t>{2, 2}));
  const gx::Plan constant = s.plan("c", "K", "", {}, GAMUT_FLOAT32, GAMUT_EXCHANGE_CONSTANT);
  CHECK(constant.shape.empty() && constant.roles.empty() && constant.n_values == 1);
  CHECK(refused([&] { s.plan("w", "K", "face", {}, GAMUT_FLOAT64, GAMUT_EXCHANGE_ROW_VALUES); }) != "");
  CHECK(refused([&] { s.plan("w", "K", "face", {}, GAMUT_FLOAT64, GAMUT_EXCHANGE_CELL_VALUES); }) != "");
  CHECK(refused([&] { s.plan("w", "K", "face", {}, GAMUT_FLOAT64, 99); }) == "error");
  CHECK(refused([&] { s.plan("w", "K", "face", {}, GAMUT_INT32, GAMUT_EXCHANGE_SITE_VALUES); }) != "");

  const std::vector<double> twelve(12, 300.0);
  const auto quantities = [&] { return s.count(GAMUT_EXCHANGE_QUANTITIES); };
  // Twelve values in another arrangement of the same count.
  CHECK(refused([&] { s.add_typed_quantity("w", "K", {2, 2, 3}, twelve, {"k"}, "face"); }) == "error");
  CHECK(refused([&] { s.add_typed_quantity("w", "K", {12}, twelve, {"k"}, "face"); }) == "error");
  CHECK(refused([&] { s.add_cell_quantity("w", "K", {2, 3, 2}, twelve, "face", {"k"}); }) != "");
  // The right shape with the wrong count, or reasons for some values only.
  CHECK(refused([&] { s.add_typed_quantity("w", "K", {2, 3, 2}, std::vector<double>(11, 300.0), {"k"}, "face"); }) !=
        "");
  CHECK(refused([&] {
          s.add_typed_quantity("w", "K", {2, 3, 2}, twelve, {"k"}, "face", std::vector<uint8_t>(5, 0));
        }) != "");
  CHECK(quantities() == 0);
  s.add_typed_quantity("w", "K", {2, 3, 2}, twelve, {"k"}, "face");
  CHECK(quantities() == 1);

  // A missing value is NaN beside its code; an int64 is never missing.
  CHECK(refused([&] { s.add_typed_quantity("p", "Pa", {2}, std::vector<double>{1.0, kNan}); }) != "");
  CHECK(refused([&] { s.add_typed_quantity("p", "Pa", {2}, std::vector<double>{1.0, 2.0}, {}, "", {0, 1}); }) != "");
  CHECK(refused([&] { s.add_typed_quantity("n", "1", {2}, std::vector<int64_t>{1, 2}, {}, "", {0, 1}); }) == "X12");
  s.add_typed_quantity("p", "Pa", {2}, std::vector<double>{1.0, kNan}, {}, "", {0, GAMUT_EXCHANGE_FAILED});
  CHECK(quantities() == 2 && s.typed_values<double>("p").n_missing == 1);

  // Strings go to C whole, or not at all.
  const std::string nul_name("k\0x", 3), nul_text("a\0b", 3);
  CHECK(refused([&] { s.add_index_axis(nul_name, 2); }) == "error");
  CHECK(s.count(GAMUT_EXCHANGE_AXES) == 1);
  CHECK(refused([&] { s.set_text("title", nul_text); }) == "error");
  CHECK(refused([&] { s.set_text(nul_name, "x"); }) == "error");
  CHECK(!s.text("title"));
  CHECK(refused([&] { s.add_label_axis("labels", {nul_text}); }) == "error");
  CHECK(refused([&] { s.add_typed_quantity(nul_name, "K", {2}, std::vector<double>{1, 2}); }) == "error");
  CHECK(refused([&] { s.block<double>("w", {1}, {{nul_name, 0, 1}}); }) == "error");
  CHECK(refused([&] { s.create(nul_name); }) == "error");
  CHECK(quantities() == 2);

  // A moved study is empty; the core refuses its NULL handle.
  gx::Study moved = std::move(s);
  CHECK(moved.count(GAMUT_EXCHANGE_QUANTITIES) == 2);
  CHECK(refused([&] { s.row_count(); }) == "error");   // NOLINT(bugprone-use-after-move)
}

// --- moving and changing geometry ------------------------------------------------

// Three rows on a moving beam (two instances, four sites, three
// coordinates, two cells), a changing pipe (instances of two and three
// sites, one and two line cells) and changing probes whose one instance
// every row selects.  No two extents a transposition could swap are equal,
// instances are reused, and IDs above 2^53 stay exact.
void test_geometry() {
  const gamut_test::ScratchDir scratch("exchange_header_geometry");
  const std::string path = scratch.file("geometry.nc");
  const std::vector<int64_t> rows = {kLargeRow, 3, 8};
  std::vector<double> beam_points;   // catalog position i, site j, coordinate d: 100 i + 10 j + d
  for (int i = 0; i < 2; ++i)
    for (int j = 0; j < 4; ++j)
      for (int d = 0; d < 3; ++d) beam_points.push_back(100.0 * i + 10.0 * j + d);
  std::vector<double> temperature;   // row r, site j: 300 + 10 r + j
  for (int r = 0; r < 3; ++r)
    for (int j = 0; j < 4; ++j) temperature.push_back(300.0 + 10.0 * r + j);
  std::vector<float> t_pipe;   // sample n, station k: 10 n + k
  for (int n = 0; n < 8; ++n)
    for (int k = 0; k < 2; ++k) t_pipe.push_back(static_cast<float>(10 * n + k));
  const std::vector<float> stress = {1.5f, 2.5f, 3.5f, 4.5f, 5.5f, 6.5f};
  const std::vector<double> pressure = {108, 103, kNan, 114, 106};
  const std::vector<double> pipe_points = {0, 2, 0, 1, 2};
  {
    gx::Study s;
    s.set_text("marking", kMarking);
    s.set_rows(rows);
    s.add_row_label("shape", "group", {"straight", "bent"}, std::vector<int64_t>{1, 0, 1});
    s.add_index_axis("k", 2);
    const auto supports = [&] { return s.count(GAMUT_EXCHANGE_SUPPORTS); };
    const auto quantities = [&] { return s.count(GAMUT_EXCHANGE_QUANTITIES); };

    // The header holds the points' arrangement; the core, their count.
    const auto add_beam = [&](const std::vector<int64_t>& shape, const std::vector<double>& points) {
      s.add_moving_support("beam", "m", shape, {1, 0}, {10, 15, 20, kLargeRow}, points, {0, 1, 0}, "shape");
    };
    CHECK(refused([&] { add_beam({4, 2, 3}, beam_points); }) == "error");
    CHECK(refused([&] { add_beam({2, 12}, beam_points); }) == "error");
    CHECK(refused([&] { add_beam({2, 4, 2}, beam_points); }) != "");
    CHECK(refused([&] { add_beam({2, 4, 3}, std::vector<double>(beam_points.begin(), beam_points.end() - 1)); }) !=
          "");
    CHECK(supports() == 0);
    add_beam({2, 4, 3}, beam_points);
    CHECK(!s.cells("beam"));
    s.set_cells("beam", {5, kLargeRow}, {3, 1}, {0, 2, 3}, {20, 10, kLargeRow});

    // Rows kLargeRow, 3 and 8 select pipe instances 4, kLargeRow, 4: 3 + 2 + 3
    // sampled sites, 2 + 1 + 2 sampled cells.
    const auto add_pipe = [&](const std::vector<int64_t>& geometry, const std::vector<double>& points,
                              const std::vector<int64_t>& selectors) {
      s.add_changing_support("pipe", "m", 1, {kLargeRow, 4}, geometry, {1, 2, 1, 2, 3}, points, selectors);
    };
    CHECK(refused([&] { add_pipe({0, 5}, pipe_points, {1, 0, 1}); }) != "");
    CHECK(refused([&] { add_pipe({0, 2, 5}, {0, 2, 0, 1}, {1, 0, 1}); }) != "");
    CHECK(refused([&] { add_pipe({0, 2, 5}, pipe_points, {1, 0}); }) != "");
    CHECK(supports() == 1);
    add_pipe({0, 2, 5}, pipe_points, {1, 0, 1});
    const auto set_pipe_cells = [&](const std::vector<int64_t>& instance_offsets, const std::vector<uint8_t>& types) {
      s.set_changing_cells("pipe", instance_offsets, {4, 4, 9}, types, {0, 2, 4, 6}, {1, 2, 1, 2, 2, 3});
    };
    CHECK(refused([&] { set_pipe_cells({0, 3}, {3, 3, 3}); }) != "");
    CHECK(refused([&] { set_pipe_cells({0, 1, 3}, {3, 3}); }) != "");
    CHECK(refused([&] { s.set_cells("pipe", {4}, {3}, {0, 2}, {1, 2}); }) != "");
    CHECK(!s.changing_cells("pipe"));
    set_pipe_cells({0, 1, 3}, {3, 3, 3});
    s.add_changing_support("probes", "m", 2, {0}, {0, 1}, {kLargeRow}, {0.5, 0.25}, {0, 0, 0});

    // Packed values have no row dimension: samples or cell samples, then axes.
    const gx::Plan cell_samples = s.plan("pressure", "kPa", "pipe", {}, GAMUT_FLOAT64, GAMUT_EXCHANGE_CELL_VALUES);
    CHECK(cell_samples.shape == std::vector<int64_t>{5} &&
          cell_samples.roles == std::vector<int>{GAMUT_EXCHANGE_CELL_SAMPLE_DIMENSION});
    CHECK(s.plan("T_pipe", "K", "pipe", {"k"}, GAMUT_FLOAT32, GAMUT_EXCHANGE_SITE_VALUES).shape ==
          (std::vector<int64_t>{8, 2}));
    CHECK(refused([&] { s.add_typed_quantity("T_pipe", "K", {2, 8}, t_pipe, {"k"}, "pipe"); }) == "error");
    CHECK(refused([&] {
            s.add_typed_quantity("T_pipe", "K", {8, 2}, std::vector<float>(t_pipe.begin(), t_pipe.end() - 1), {"k"},
                                 "pipe");
          }) != "");
    CHECK(refused([&] { s.add_cell_quantity("pressure", "kPa", {8}, std::vector<double>(8, 1.0), "pipe"); }) ==
          "error");
    CHECK(refused([&] { s.add_cell_quantity("pressure", "kPa", {5}, pressure, "pipe"); }) != "");
    CHECK(refused([&] { s.add_typed_quantity("temperature", "K", {4, 3}, temperature, {}, "beam"); }) == "error");
    CHECK(refused([&] { s.add_cell_quantity("stress", "Pa", {2, 3}, stress, "beam"); }) == "error");
    CHECK(quantities() == 0);
    s.add_typed_quantity("temperature", "K", {3, 4}, temperature, {}, "beam");
    s.add_cell_quantity("stress", "Pa", {3, 2}, stress, "beam");
    s.add_typed_quantity("T_pipe", "K", {8, 2}, t_pipe, {"k"}, "pipe");
    s.add_cell_quantity("pressure", "kPa", {5}, pressure, "pipe", {}, {0, 0, GAMUT_EXCHANGE_FAILED, 0, 0});
    CHECK(published_notice(s.create(path)));
  }

  const gx::Study opened = gx::open(path);
  const gx::StudyView s = opened;
  const gx::SupportInfo beam_info = s.support_info("beam");
  CHECK(beam_info.kind == GAMUT_EXCHANGE_MOVING_SUPPORT && beam_info.units == "m" && beam_info.dimensions == 3);
  CHECK(beam_info.n_instances == 2 && beam_info.n_sites == 4 && beam_info.n_samples == 0);
  const gx::SupportInfo pipe_info = s.support_info("pipe");
  CHECK(pipe_info.kind == GAMUT_EXCHANGE_CHANGING_SUPPORT && pipe_info.dimensions == 1);
  CHECK(pipe_info.n_instances == 2 && pipe_info.n_sites == 5 && pipe_info.n_samples == 8);

  const gx::MovingSupport beam = s.moving_support("beam");
  CHECK(beam.units == "m" && beam.shape == (std::vector<int64_t>{2, 4, 3}));
  CHECK(beam.instance_ids == (std::vector<int64_t>{1, 0}) &&
        beam.site_ids == (std::vector<int64_t>{10, 15, 20, kLargeRow}));
  CHECK(same_bits(beam.points, beam_points) && beam.selectors == (std::vector<int64_t>{0, 1, 0}));
  CHECK(beam.group == std::optional<std::string>("shape"));
  CHECK(refused([&] { s.moving_support("pipe"); }) != "");
  CHECK(refused([&] { s.catalog("beam"); }) != "");
  CHECK(refused([&] { s.support("beam"); }) != "");

  const gx::Catalog pipe = s.catalog("pipe");
  CHECK(pipe.units == "m" && pipe.dimensions == 1 && !pipe.group);
  CHECK(pipe.instance_ids == (std::vector<int64_t>{kLargeRow, 4}) && pipe.geometry == (std::vector<int64_t>{0, 2, 5}));
  CHECK(pipe.site_ids == (std::vector<int64_t>{1, 2, 1, 2, 3}) && pipe.points == pipe_points);
  const gx::Catalog probes = s.catalog("probes");
  CHECK(probes.dimensions == 2 && probes.site_ids == std::vector<int64_t>{kLargeRow} &&
        probes.points == (std::vector<double>{0.5, 0.25}));

  // The geometry of rows in the caller's order, with or without a field.
  const gx::Selection picked = s.selection("pipe", {3, 8});
  CHECK(picked.instance_ids == (std::vector<int64_t>{kLargeRow, 4}) &&
        picked.row_offsets == (std::vector<int64_t>{0, 2, 5}));
  const gx::Selection every = s.selection("probes", rows);
  CHECK(every.instance_ids == (std::vector<int64_t>{0, 0, 0}) &&
        every.row_offsets == (std::vector<int64_t>{0, 1, 2, 3}));
  const gx::Selection none = s.selection("pipe", {});
  CHECK(none.instance_ids.empty() && none.row_offsets == std::vector<int64_t>{0});
  CHECK(refused([&] { s.selection("pipe", {3, 3}); }) != "");
  CHECK(refused([&] { s.selection("pipe", {5}); }) != "");
  CHECK(refused([&] { s.selection("beam", {3}); }) != "");

  const std::optional<gx::Cells> beam_cells = s.cells("beam");
  CHECK(beam_cells.has_value());
  if (beam_cells) {
    CHECK(beam_cells->ids == (std::vector<int64_t>{5, kLargeRow}) && beam_cells->types == (std::vector<uint8_t>{3, 1}));
    CHECK(beam_cells->offsets == (std::vector<int64_t>{0, 2, 3}) &&
          beam_cells->node_ids == (std::vector<int64_t>{20, 10, kLargeRow}));
  }
  const std::optional<gx::ChangingCells> pipe_cells = s.changing_cells("pipe");
  CHECK(pipe_cells.has_value());
  if (pipe_cells) {
    CHECK(pipe_cells->instance_offsets == (std::vector<int64_t>{0, 1, 3}) &&
          pipe_cells->ids == (std::vector<int64_t>{4, 4, 9}));
    CHECK(pipe_cells->types == (std::vector<uint8_t>{3, 3, 3}) &&
          pipe_cells->offsets == (std::vector<int64_t>{0, 2, 4, 6}));
    CHECK(pipe_cells->node_ids == (std::vector<int64_t>{1, 2, 1, 2, 2, 3}));
  }
  CHECK(!s.changing_cells("probes"));
  CHECK(refused([&] { s.cells("pipe"); }) != "");
  CHECK(refused([&] { s.changing_cells("beam"); }) != "");

  // Fields in their support's order; a packed block carries its own offsets.
  const gx::Block<double> tip = s.block<double>("temperature", {8, kLargeRow}, {{"beam", 3, 1}});
  CHECK(tip.shape == (std::vector<int64_t>{2, 1}) && tip.values == (std::vector<double>{323, 303}));
  const gx::Block<float> load = s.cell_block<float>("stress", "beam", {3}, {{"beam", 1, 1}});
  CHECK(load.shape == (std::vector<int64_t>{1, 1}) && load.values == std::vector<float>{4.5f});
  const gx::ChangingBlock<float> wall = s.changing_block<float>("T_pipe", "pipe", {3, 8}, {{"k", 1, 1}});
  CHECK(wall.shape == (std::vector<int64_t>{5, 1}) && wall.values == (std::vector<float>{31, 41, 51, 61, 71}));
  CHECK(wall.instance_ids == picked.instance_ids && wall.row_offsets == picked.row_offsets);
  const gx::ChangingBlock<double> drop = s.changing_cell_block<double>("pressure", "pipe", {8, 3});
  CHECK(drop.shape == std::vector<int64_t>{3} && drop.n_missing == 1 && drop.values.size() == 3);
  if (drop.values.size() == 3)
    CHECK(drop.values[0] == 114 && drop.values[1] == 106 && std::isnan(drop.values[2]));
  CHECK(drop.reasons == (std::vector<uint8_t>{0, 0, GAMUT_EXCHANGE_FAILED}));
  CHECK(drop.instance_ids == (std::vector<int64_t>{4, kLargeRow}) && drop.row_offsets == (std::vector<int64_t>{0, 2, 3}));
  CHECK(refused([&] { s.changing_block<float>("T_pipe", "pipe", {3}, {{"pipe", 0, 1}}); }) != "");
  CHECK(refused([&] { s.changing_block<double>("pressure", "pipe", {3}); }) != "");
  CHECK(refused([&] { s.changing_cell_block<float>("T_pipe", "pipe", {3}); }) != "");
  CHECK(refused([&] { s.changing_cell_block<double>("pressure", "probes", {3}); }) != "");
  CHECK(refused([&] { s.cell_block<double>("pressure", "pipe", {3}); }) != "");

  // What a reader gives, the builder takes.
  gx::Study again;
  again.set_rows(rows);
  again.add_row_label("shape", "group", {"straight", "bent"}, std::vector<int64_t>{1, 0, 1});
  again.add_moving_support("beam", beam.units, beam.shape, beam.instance_ids, beam.site_ids, beam.points,
                           beam.selectors, beam.group);
  CHECK(same_bits(again.moving_support("beam").points, beam_points));

  // An empty catalog, which only a study of no rows holds: empty buffers
  // still reach C.
  gx::Study empty;
  empty.set_rows({});
  empty.add_changing_support("none", "m", 2, {}, {0}, {}, {}, {});
  const gx::Catalog nothing = empty.catalog("none");
  CHECK(nothing.instance_ids.empty() && nothing.geometry == std::vector<int64_t>{0} && nothing.site_ids.empty() &&
        nothing.points.empty());
  CHECK(empty.selection("none", {}).row_offsets == std::vector<int64_t>{0});
}

// --- declarations -----------------------------------------------------------------

// Keyed notes, declared precision, relations, vector components, group
// links and a correspondence: absent until declared, an empty string never
// taken for absence, refused whole, cleared, and read back exactly.  Both
// supports hold three sites and the axis three positions, so no declaration
// can be matched by its size.
void test_declarations() {
  const gamut_test::ScratchDir scratch("exchange_header_declarations");
  const std::string path = scratch.file("declared.nc");
  const std::vector<double> three = {1.0, 2.0, 3.0};
  const std::vector<double> nine = {0, 1, 2, 3, 4, 5, 6, 7, 8};
  const std::map<std::string, gx::Note> notes = {{"count", kLargeRow},
                                                 {"empty", std::string()},
                                                 {"gain", 0.1},
                                                 {"marking", std::string("a key, not the marking")},
                                                 {"operator", std::string("rig 2")}};
  // Pairs by ID: inner's 2^53 + 1 is outer's 4, never its first site.
  const std::vector<int64_t> from = {kLargeRow, 1, 2}, to = {4, 6, kLargeRow};
  {
    gx::Study s;
    s.set_text("marking", kMarking);
    s.set_rows({5, kLargeRow, 9});
    s.add_row_label("batch", "group", {"a", "b"}, std::vector<int32_t>{0, 1, 0});
    s.add_row_label("outcome", "status", {"ok"}, std::vector<int32_t>{0, 0, 0});
    s.add_support("inner", "m", 2, {1, 2, kLargeRow}, {0, 0, 1, 0, 0, 1});
    s.add_support("outer", "m", 2, {kLargeRow, 4, 6}, {0, 0, 2, 0, 0, 2});
    s.add_index_axis("k", 3);
    s.add_typed_quantity("time", "s", {3}, three);
    s.declare_input("time", "time");
    s.add_typed_quantity("speed", "m/s", {3}, three);
    s.declare_input("speed", "condition");
    s.add_typed_quantity("p", "Pa", {3, 3}, nine, {"k"});
    s.add_typed_quantity("p_node", "Pa", {3, 3}, nine, {}, "inner");
    s.add_typed_quantity("p_std", "Pa", {3, 3}, nine, {"k"});
    s.add_typed_quantity("p_q90", "Pa", {3, 3}, nine, {"k"});
    s.add_typed_quantity("dp_dspeed", "Pa s m-1", {3, 3}, nine, {"k"});
    s.add_typed_quantity("u", "m/s", {3, 3}, nine, {}, "inner");
    s.add_typed_quantity("v", "m/s", {3, 3}, nine, {}, "inner");

    CHECK(s.notes().empty() && !s.round_bits("p") && !s.relation("p_std") && !s.component("u"));
    CHECK(!s.run_group("time") && !s.generalisation_group() && s.count(GAMUT_EXCHANGE_CORRESPONDENCES) == 0);

    s.set_notes({{"old", int64_t{1}}});
    s.set_notes(notes);   // the whole set replaced
    CHECK(refused([&] { s.set_notes({{"gamut_note", std::string("x")}}); }) == "X3");
    CHECK(refused([&] { s.set_notes({{"bad", std::string("a\0b", 3)}}); }) == "error");
    CHECK(s.notes() == notes && s.text("marking") == std::optional<std::string>(kMarking));

    CHECK(refused([&] { s.set_round_bits("p", 52); }) == "X2");       // float64 keeps 51 at most
    CHECK(refused([&] { s.set_round_bits("speed", 20); }) == "X2");   // an input
    s.set_round_bits("p_node", 12);
    s.set_round_bits("p_node", std::nullopt);
    s.set_round_bits("p", 20);
    CHECK(s.round_bits("p") == std::optional<int64_t>(20) && !s.round_bits("p_node") && !s.round_bits("speed"));

    // The same extents on sites, not on the axis k, describe nothing.
    CHECK(refused([&] { s.set_relation("p_std", gx::Relation{"p_node", "std"}); }) == "X3");
    CHECK(refused([&] { s.set_relation("p_std", gx::Relation{"p", ""}); }) == "X2");
    CHECK(refused([&] { s.set_relation("p_q90", gx::Relation{"p", "quantile"}); }) == "X2");   // no q
    CHECK(!s.relation("p_std") && !s.relation("p_q90"));
    s.set_relation("p_std", gx::Relation{"p", "std"});
    s.set_relation("p_std", std::nullopt);
    CHECK(!s.relation("p_std"));
    s.set_relation("p_std", gx::Relation{"p", "std"});
    s.set_relation("p_q90", gx::Relation{"p", "quantile", 0.9, "bootstrap"});
    s.set_relation("dp_dspeed", gx::Relation{"p", std::nullopt, std::nullopt, std::nullopt, "speed"});

    CHECK(refused([&] { s.set_component("u", gx::Component{"velocity", "z"}); }) == "X3");   // a plane support
    CHECK(refused([&] { s.set_component("u", gx::Component{"velocity", ""}); }) == "X2");
    CHECK(refused([&] { s.set_component("p", gx::Component{"velocity", "x"}); }) == "X2");   // not a field
    s.set_component("p_node", gx::Component{"pressure", "x"});
    s.set_component("p_node", std::nullopt);
    s.set_component("u", gx::Component{"velocity", "x"});
    s.set_component("v", gx::Component{"velocity", "y"});
    CHECK(!s.component("p_node"));

    CHECK(refused([&] { s.set_run_group("speed", "batch"); }) == "X2");   // not a time input
    CHECK(refused([&] { s.set_run_group("time", "outcome"); }) == "X3");  // not a group label
    CHECK(refused([&] { s.set_generalisation_group(""); }) == "X3");
    s.set_run_group("time", "batch");
    s.set_generalisation_group("batch");
    s.set_generalisation_group(std::nullopt);
    CHECK(!s.generalisation_group());
    s.set_generalisation_group("batch");

    CHECK(refused([&] { s.add_correspondence("same", "inner", "outer", from, {4, 6}); }) == "error");
    CHECK(refused([&] { s.add_correspondence("same", "inner", "outer", {7}, {4}); }) == "X7");
    CHECK(refused([&] { s.add_correspondence("same", "inner", "inner", from, from); }) == "X7");
    CHECK(s.count(GAMUT_EXCHANGE_CORRESPONDENCES) == 0);
    s.add_correspondence("same", "inner", "outer", from, to);
    CHECK(published_notice(s.create(path)));
  }

  gx::Study opened = gx::open(path);
  const gx::StudyView s = opened;
  CHECK(s.notes() == notes && s.text("marking") == std::optional<std::string>(kMarking) && !s.text("note"));
  CHECK(s.round_bits("p") == std::optional<int64_t>(20) && !s.round_bits("p_node") && !s.round_bits("p_std"));

  const std::optional<gx::Relation> spread = s.relation("p_std");
  CHECK(spread && spread->of == "p" && spread->statistic == std::optional<std::string>("std"));
  CHECK(spread && !spread->q && !spread->method && !spread->with_respect_to);
  const std::optional<gx::Relation> q90 = s.relation("p_q90");
  CHECK(q90 && q90->of == "p" && q90->statistic == std::optional<std::string>("quantile"));
  CHECK(q90 && q90->q == std::optional<double>(0.9) && q90->method == std::optional<std::string>("bootstrap") &&
        !q90->with_respect_to);
  const std::optional<gx::Relation> slope = s.relation("dp_dspeed");
  CHECK(slope && slope->of == "p" && !slope->statistic && !slope->q && !slope->method);
  CHECK(slope && slope->with_respect_to == std::optional<std::string>("speed"));
  CHECK(!s.relation("p") && !s.relation("p_node"));

  const std::optional<gx::Component> u = s.component("u"), v = s.component("v");
  CHECK(u && u->vector == "velocity" && u->axis == "x");
  CHECK(v && v->vector == "velocity" && v->axis == "y");
  CHECK(!s.component("p_node") && !s.component("p"));

  CHECK(s.run_group("time") == std::optional<std::string>("batch") && !s.run_group("speed"));
  CHECK(s.generalisation_group() == std::optional<std::string>("batch"));

  CHECK(s.names(GAMUT_EXCHANGE_CORRESPONDENCES) == std::vector<std::string>{"same"});
  const gx::Correspondence same = s.correspondence("same");
  CHECK(same.from_support == "inner" && same.to_support == "outer");
  CHECK(same.from_sites == from && same.to_sites == to);
  CHECK(refused([&] { s.correspondence("inner"); }) != "");

  // A study read from a file is not changed by a builder.
  CHECK(refused([&] { opened.set_round_bits("p", 10); }) == "error");
  CHECK(refused([&] { opened.set_notes({}); }) == "error");
  CHECK(opened.round_bits("p") == std::optional<int64_t>(20) && opened.notes() == notes);
}

// --- mesh labels ------------------------------------------------------------------

// Codes on the sites and cells of a fixed and a changing support, each with
// more sites than cells: signed identifiers and dictionary positions in
// both widths, kept exactly and in the width given, refused whole, and the
// labels of an empty catalog, which have no codes.
void test_mesh_labels() {
  using Codes = std::variant<std::vector<int32_t>, std::vector<int64_t>>;
  const gamut_test::ScratchDir scratch("exchange_header_mesh_labels");
  const std::string path = scratch.file("labelled.nc");
  const std::string empty_path = scratch.file("empty.nc");
  const int64_t most = std::numeric_limits<int64_t>::max();
  const int32_t most32 = std::numeric_limits<int32_t>::max(), least32 = std::numeric_limits<int32_t>::min();
  const std::vector<std::string> zones = {"inlet", "wall", "unused"};
  {
    gx::Study s;
    s.set_text("marking", kMarking);
    s.set_rows({kLargeRow, 3});
    s.add_support("plate", "m", 2, {kLargeRow, 4, 9}, {0, 0, 1, 0, 0, 1});
    s.set_cells("plate", {7, 2}, {3, 3}, {0, 2, 4}, {kLargeRow, 4, 4, 9});
    // Both rows select instance 4; the unused first instance keeps its codes.
    s.add_changing_support("pipe", "m", 1, {kLargeRow, 4}, {0, 2, 5}, {1, 2, 1, 2, 3}, {0, 2, 0, 1, 2}, {1, 1});
    s.set_changing_cells("pipe", {0, 1, 3}, {4, 4, 9}, {3, 3, 3}, {0, 2, 4, 6}, {1, 2, 1, 2, 2, 3});
    const auto labels = [&] { return s.count(GAMUT_EXCHANGE_MESH_LABELS); };
    const auto zone = [&](const std::vector<int32_t>& codes) {
      s.add_mesh_label("zone", "plate", GAMUT_EXCHANGE_CELL_DIMENSION, codes, zones);
    };
    CHECK(refused([&] { zone({1, 0, 2}); }) == "X5");   // a code per site, not per cell
    CHECK(refused([&] { zone({1, 3}); }) == "X7");      // past the dictionary
    CHECK(refused([&] {
            s.add_mesh_label("zone", "plate", GAMUT_EXCHANGE_CELL_DIMENSION, std::vector<int32_t>{1, 0},
                             std::vector<std::string>{});
          }) == "error");
    CHECK(refused([&] {
            s.add_mesh_label("plate", "plate", GAMUT_EXCHANGE_SITE_DIMENSION, std::vector<int64_t>{1, 2, 3});
          }) == "X3");
    CHECK(refused([&] {
            s.add_mesh_label("tag", "plate", GAMUT_EXCHANGE_SITE_DIMENSION, std::vector<int32_t>{0, -2147483647, 0});
          }) == "X8");   // netCDF's int32 fill value
    CHECK(labels() == 0);
    zone({1, 0});
    s.add_mesh_label("region", "plate", GAMUT_EXCHANGE_SITE_DIMENSION, std::vector<int64_t>{most, kLargeRow, -5});
    s.add_mesh_label("station", "pipe", GAMUT_EXCHANGE_SITE_DIMENSION,
                     std::vector<int32_t>{-1, -1, 7, most32, least32});
    const auto material = [&](const std::vector<int64_t>& codes) {
      s.add_mesh_label("material", "pipe", GAMUT_EXCHANGE_CELL_DIMENSION, codes,
                       std::vector<std::string>{"steel", "copper"});
    };
    CHECK(refused([&] { material({1, 0, 1, 0, 1}); }) == "X5");
    CHECK(labels() == 3);
    material({1, 0, 1});
    CHECK(published_notice(s.create(path)));
  }
  {
    gx::Study s;
    s.set_text("marking", kMarking);
    s.set_rows({});
    s.add_changing_support("none", "m", 2, {}, {0}, {}, {}, {});
    s.set_changing_cells("none", {0}, {}, {}, {0}, {});
    s.add_mesh_label("tag", "none", GAMUT_EXCHANGE_SITE_DIMENSION, std::vector<int32_t>{});
    s.add_mesh_label("kind", "none", GAMUT_EXCHANGE_CELL_DIMENSION, std::vector<int64_t>{},
                     std::vector<std::string>{"only"});
    CHECK(published_notice(s.create(empty_path)));
  }

  const gx::Study opened = gx::open(path);
  const gx::StudyView s = opened;
  CHECK(s.names(GAMUT_EXCHANGE_MESH_LABELS) == (std::vector<std::string>{"zone", "region", "station", "material"}));
  const gx::MeshLabel zone = s.mesh_label("zone");
  CHECK(zone.support == "plate" && zone.dimension == GAMUT_EXCHANGE_CELL_DIMENSION && zone.categories == zones);
  CHECK(zone.codes == Codes(std::vector<int32_t>{1, 0}));
  const gx::MeshLabel region = s.mesh_label("region");
  CHECK(region.support == "plate" && region.dimension == GAMUT_EXCHANGE_SITE_DIMENSION && !region.categories);
  CHECK(region.codes == Codes(std::vector<int64_t>{most, kLargeRow, -5}));
  const gx::MeshLabel station = s.mesh_label("station");
  CHECK(station.support == "pipe" && station.dimension == GAMUT_EXCHANGE_SITE_DIMENSION && !station.categories);
  CHECK(station.codes == Codes(std::vector<int32_t>{-1, -1, 7, most32, least32}));
  const gx::MeshLabel material = s.mesh_label("material");
  CHECK(material.support == "pipe" && material.dimension == GAMUT_EXCHANGE_CELL_DIMENSION);
  CHECK(material.categories == (std::vector<std::string>{"steel", "copper"}));
  CHECK(material.codes == Codes(std::vector<int64_t>{1, 0, 1}));
  CHECK(refused([&] { s.mesh_label("plate"); }) != "");
  CHECK(refused([&] { s.row_label("zone"); }) != "");

  const gx::Study none = gx::open(empty_path);
  const gx::MeshLabel tag = none.mesh_label("tag"), kind = none.mesh_label("kind");
  CHECK(tag.support == "none" && tag.dimension == GAMUT_EXCHANGE_SITE_DIMENSION && !tag.categories);
  CHECK(tag.codes == Codes(std::vector<int32_t>{}));
  CHECK(kind.support == "none" && kind.dimension == GAMUT_EXCHANGE_CELL_DIMENSION);
  CHECK(kind.categories == std::vector<std::string>{"only"} && kind.codes == Codes(std::vector<int64_t>{}));
}

// --- a model contract -------------------------------------------------------------

// A duct model: wall (float32, three stations) and speed in that order
// give heat_flux on three outlet sites and an int64 count per row.
void write_contract(const std::string& path) {
  gx::Study layout;
  layout.set_text("marking", kMarking);
  layout.add_support("outlet", "m", 2, {81, 14, 62}, {0, 0, 1, 0, 2, 0});
  layout.add_index_axis("station", 3);
  layout.add_typed_quantity("speed", "m/s", {0}, std::vector<double>{});
  layout.declare_input("speed", "condition", 1.0, 50.0);
  layout.add_typed_quantity("wall", "K", {0, 3}, std::vector<float>{}, {"station"});
  layout.declare_input("wall", "condition", 280.0, 500.0);
  layout.add_typed_quantity("heat_flux", "W m-2", {0, 3}, std::vector<double>{}, {}, "outlet");
  layout.add_typed_quantity("cycles", "1", {0}, std::vector<int64_t>{});
  layout.add_constant("diameter", "m", 0.05);
  // Zero rows keep every other dimension.
  CHECK(layout.plan("probe", "K", "outlet", {}, GAMUT_FLOAT64, GAMUT_EXCHANGE_SITE_VALUES).shape ==
        (std::vector<int64_t>{0, 3}));
  CHECK(layout.block<double>("heat_flux", {}).shape == (std::vector<int64_t>{0, 3}));

  gx::Numbers numbers;
  numbers.set_int("order", 2);
  numbers.set_float("scale", 0.5);
  numbers.set_bool("damped", false);
  numbers.set_string("method", "table");
  numbers.set_strings("names", {"mean", "std"});
  numbers.set_strings("no_names", {});
  numbers.set_null("nothing");
  CHECK(numbers.get_strings("names") == (std::vector<std::string>{"mean", "std"}));
  CHECK(numbers.get_strings("no_names").empty() && numbers.kind("nothing") == GAMUT_TREE_NULL);
  numbers.set_dict("solver");
  numbers.set_float("solver/tolerance", 1e-9);
  numbers.set_array("calibration", {4}, std::vector<uint8_t>{0, 7, 128, 255});
  numbers.set_array("weights", {2, 2}, std::vector<double>{1.5, -0.0, 0.0, 2.5});
  gx::Operation cooling{"cooling", "duct.table/1", {"wall", "speed"},
                              {{"heat_flux", "flux"}, {"cycles", "n"}}, &numbers, "a table in station order"};

  gx::Operation unnamed = cooling;
  unnamed.type = std::string("duct\0table", 10);
  CHECK(refused([&] { layout.create_contract("duct-model", 2, {unnamed}, path); }) == "error");
  gx::Operation partial = cooling;
  partial.results.pop_back();
  CHECK(refused([&] { layout.create_contract("duct-model", 2, {partial}, path); }) == "M6");
  CHECK(!std::filesystem::exists(path));
  gx::Numbers held = std::move(numbers);
  CHECK(refused([&] { layout.create_contract("duct-model", 2, {cooling}, path); }) == "error");
  CHECK(!std::filesystem::exists(path));
  cooling.numbers = &held;
  CHECK(published_notice(layout.create_contract("duct-model", 2, {cooling}, path)));
  try {
    gamut::open_study(path);
    CHECK(false);
  } catch (const gamut::Error& error) {
    CHECK(std::string(error.what()).find("is a model of gamut/2") != std::string::npos);
  }
}

void write_query(const std::string& path) {
  gx::Study q;
  q.set_text("file_id", "duct-runs");
  q.set_revision(5);
  q.set_text("marking", kMarking);
  q.set_rows({40, 41, 42});
  q.add_index_axis("station", 3);
  // Row 41 misses its speed; the query declares no input roles.
  q.add_typed_quantity("speed", "m/s", {3}, std::vector<double>{2.0, kNan, 3.0}, {}, "",
                       {0, GAMUT_EXCHANGE_NOT_OBSERVED, 0});
  q.add_typed_quantity("wall", "K", {3, 3}, std::vector<float>{300, 301, 302, 303, 304, 305, 306, 307, 308},
                       {"station"});
  q.create(path);
}

void test_contract_inspection(const std::string& model_path, const std::string& query_path,
                              const gamut_test::ScratchDir& scratch) {
  CHECK(gx::identify(model_path) == GAMUT_EXCHANGE_CONTRACT);
  CHECK(refused([&] { gx::open(model_path); }) != "");
  CHECK(refused([&] { gx::open_contract(query_path); }) != "");

  const gx::Contract model = gx::open_contract(model_path);
  CHECK(model.identity().file_id == "duct-model" && model.identity().revision == 2 && !model.parent_revision());
  const std::vector<gx::Operation> ops = model.operations();
  CHECK(ops.size() == 1);
  if (ops.size() == 1) {
    CHECK(ops[0].name == "cooling" && ops[0].type == "duct.table/1" && ops[0].numbers == nullptr);
    CHECK(ops[0].repr == std::optional<std::string>("a table in station order"));
    CHECK(ops[0].inputs == (std::vector<std::string>{"wall", "speed"}));   // the operation's order
    CHECK((ops[0].results == std::vector<std::pair<std::string, std::string>>{{"cycles", "n"}, {"heat_flux", "flux"}}));
  }

  const gx::NumbersView numbers = model.numbers("cooling");
  CHECK(numbers.keys().size() == 10);
  CHECK(numbers.kind("calibration") == GAMUT_TREE_NUMBERS && numbers.kind("solver") == GAMUT_TREE_DICT);
  CHECK(numbers.get_int("order") == 2 && numbers.get_float("scale") == 0.5 && !numbers.get_bool("damped"));
  CHECK(numbers.get_string("method") == "table" && numbers.get_float("solver/tolerance") == 1e-9);
  const gamut::Array<uint8_t> bytes = numbers.get_array<uint8_t>("calibration");
  CHECK(bytes.shape == std::vector<int64_t>{4} && bytes.values == (std::vector<uint8_t>{0, 7, 128, 255}));
  const gamut::Array<double> weights = numbers.get_array<double>("weights");
  CHECK(weights.shape == (std::vector<int64_t>{2, 2}) && std::signbit(weights.values.at(1)) &&
        weights(1, 1) == 2.5);
  CHECK(refused([&] { numbers.get_array<int64_t>("weights"); }) == "error");
  CHECK(refused([&] { numbers.get_int("scale"); }) == "error");
  CHECK(refused([&] { numbers.get_string("solver"); }) == "error");
  CHECK(refused([&] { model.numbers("heating"); }) == "error");

  const gx::StudyView layout = model.layout();
  CHECK(layout.row_count() == 0 && layout.text("marking") == std::optional<std::string>(kMarking));
  const gx::Description wall = layout.describe("wall");
  CHECK(wall.dtype == GAMUT_FLOAT32 && wall.shape() == (std::vector<int64_t>{0, 3}));
  const std::optional<gx::Input> input = layout.input("wall");
  CHECK(input && input->role == "condition" && input->bounds == std::make_pair(280.0, 500.0));
  CHECK(!layout.input("heat_flux"));
  CHECK(layout.support("outlet").site_ids == (std::vector<int64_t>{81, 14, 62}));
  CHECK(layout.constant<double>("diameter") == 0.05);
  // The C view, for what this header does not cover.
  CHECK(model.view().n_operations == 1 && model.view().layout == layout.handle());

  const std::string copy = scratch.file("copy.nc");
  CHECK(published_notice(model.copy(copy)));
  CHECK(gx::open_contract(copy).identity().file_id == "duct-model");
  CHECK(refused([&] { model.copy(copy); }) != "");

  gx::Contract first = gx::open_contract(model_path);
  const gx::Contract second = std::move(first);
  CHECK(second.identity().revision == 2);
  CHECK(refused([&] { first.layout(); }) == "error");   // NOLINT(bugprone-use-after-move)
}

void test_contract_request() {
  const gamut_test::ScratchDir scratch("exchange_header_contract");
  const std::string model_path = scratch.file("model.nc");
  const std::string query_path = scratch.file("query.nc");
  const std::string path = scratch.file("prediction.nc");
  write_contract(model_path);
  write_query(query_path);
  test_contract_inspection(model_path, query_path, scratch);

  // The request outlives the contract and the query.
  std::optional<gx::Request> held;
  std::vector<int64_t> outlet;
  {
    const gx::Contract model = gx::open_contract(model_path);
    const gx::Study query = gx::open(query_path);
    CHECK(refused([&] { model.prepare_request(query, {41}, "duct-flux", 1); }) == "P8");
    CHECK(refused([&] { model.prepare_request(query, {}, "duct-flux", 1); }) == "P3");
    CHECK(refused([&] { model.prepare_request(query, {42, 42}, "duct-flux", 1); }) == "P3");
    CHECK(refused([&] { model.prepare_request(query, {42}, "duct-runs", 1); }) == "P5");
    outlet = model.layout().support("outlet").site_ids;
    held.emplace(model.prepare_request(query, {42, 40}, "duct-flux", 1));
  }
  const gx::Request& request = *held;
  CHECK(request.rows() == (std::vector<int64_t>{42, 40}));
  CHECK(request.model().file_id == "duct-model" && request.model().revision == 2);
  CHECK(request.query().file_id == "duct-runs" && request.query().revision == 5);
  CHECK(request.result().file_id == "duct-flux" && request.result().revision == 1);

  // The selected inputs, in the request's order, read-only and without identity.
  const gx::StudyView inputs = request.inputs();
  CHECK(!inputs.text("file_id") && inputs.rows() == request.rows());
  CHECK(inputs.typed_values<double>("speed").values == (std::vector<double>{3.0, 2.0}));
  CHECK(inputs.typed_values<float>("wall").values == (std::vector<float>{306, 307, 308, 300, 301, 302}));
  CHECK(inputs.constant<double>("diameter") == 0.05);
  {
    gamut_error e{};
    CHECK(gamut_exchange_set_text(const_cast<gamut_exchange*>(inputs.handle()), "title", "x", &e) != 0);
  }

  const std::vector<gx::Expected> expected = request.expected();
  CHECK(expected.size() == 2);
  for (const gx::Expected& x : expected) {
    if (x.result == "heat_flux") {
      CHECK(x.units == "W m-2" && x.dtype == GAMUT_FLOAT64 && x.n_values == 6 && x.entities == outlet);
      CHECK(x.shape() == (std::vector<int64_t>{2, 3}) && x.dimensions.at(1).role == GAMUT_EXCHANGE_SITE_DIMENSION &&
            x.dimensions.at(1).name == "outlet");
    } else {
      CHECK(x.result == "cycles" && x.dtype == GAMUT_INT64 && x.entities.empty() &&
            x.shape() == std::vector<int64_t>{2});
    }
  }

  // The application's answers, each declaring its own shape and order.
  const std::vector<double> flux = {1, 2, 3, 4, 5, 6};
  const gx::Dimension row{GAMUT_EXCHANGE_ROW_DIMENSION, "row", 2};
  const gx::Dimension sites{GAMUT_EXCHANGE_SITE_DIMENSION, "outlet", 3};
  const std::vector<gx::Answer> answers = {{"heat_flux", "W m-2", {row, sites}, outlet, flux},
                                           {"cycles", "1", {row}, {}, std::vector<int64_t>{3, 4}}};
  const auto published = [&](const std::vector<int64_t>& rows, const std::vector<gx::Answer>& given) {
    const std::string rule = refused([&] { request.publish(rows, given, path); });
    if (!rule.empty()) CHECK(!std::filesystem::exists(path));
    return rule;
  };
  const auto changed = [&](auto change) {
    std::vector<gx::Answer> given = answers;
    change(given[0]);
    return published(request.rows(), given);
  };
  CHECK(published({40, 42}, answers) == "P9");
  CHECK(published(request.rows(), {answers[0]}) == "P9");
  CHECK(changed([&](gx::Answer& a) { a.entities = {62, 14, 81}; }) == "P9");
  CHECK(changed([&](gx::Answer& a) { a.dimensions[1].role = GAMUT_EXCHANGE_AXIS_DIMENSION; }) == "P9");
  CHECK(changed([&](gx::Answer& a) { a.dimensions = {{row.role, "row", 3}, {sites.role, "outlet", 2}}; }) == "P9");
  CHECK(changed([&](gx::Answer& a) { a.values = std::vector<double>(5, 1.0); }) == "P9");
  CHECK(changed([&](gx::Answer& a) { a.values = std::vector<float>(6, 1.0f); }) == "P9");
  CHECK(changed([&](gx::Answer& a) { a.units = "W/m2"; }) == "P9");
  CHECK(changed([&](gx::Answer& a) { std::get<std::vector<double>>(a.values)[4] = kNan; }) == "P6");
  CHECK(changed([&](gx::Answer& a) { a.result = std::string("heat\0flux", 9); }) == "error");

  CHECK(published_notice(request.publish(request.rows(), answers, path)));
  CHECK(refused([&] { request.publish(request.rows(), answers, path); }) != "");   // never replaced

  gx::Study prediction = gx::open(path);
  CHECK(prediction.rows() == (std::vector<int64_t>{42, 40}));
  CHECK(prediction.text("file_id") == std::optional<std::string>("duct-flux"));
  const gx::Block<double> read = prediction.typed_values<double>("heat_flux");
  CHECK(read.values == flux && read.shape == (std::vector<int64_t>{2, 3}));
  CHECK(prediction.typed_values<int64_t>("cycles").values == (std::vector<int64_t>{3, 4}));
  const std::optional<gx::Attribution> claim = prediction.attribution();
  CHECK(claim.has_value());
  if (claim) {
    CHECK(claim->model.file_id == "duct-model" && claim->model.revision == 2);
    CHECK(claim->query.file_id == "duct-runs" && claim->query.revision == 5);
    CHECK(claim->operations.size() == 1);
    if (claim->operations.size() == 1) {
      const gx::Operation& op = claim->operations[0];
      CHECK(op.name == "cooling" && op.type == "duct.table/1" && !op.repr && op.numbers == nullptr);
      CHECK(op.inputs == (std::vector<std::string>{"wall", "speed"}) && op.results.size() == 2);
    }
  }
  CHECK(refused([&] { prediction.set_text("title", "edited"); }) == "P7");
}

// What version 3.1 added: options, names for people, values and geometry
// supplied in parts, reading without loading, results added later, remarks
// on a request, and a file written again.
void test_version_3_1() {
  const gamut_test::ScratchDir dir("exchange_header_3_1");
  const std::string path = dir.file("parts.gamut");
  gx::Options quick;
  quick.compression = 1;
  gx::Study s;
  s.set_text("file_id", "parts");
  s.set_revision(1);
  s.set_rows({5, 9});
  s.add_row_label<int32_t>("status", "status", {"converged", "stopped, limit (k-omega SST)"}, {0, 1});
  s.add_typed_quantity<double>("lift_to_drag", "1", {2}, {10.0, 12.0});
  s.set_long_name("lift_to_drag", "L/D");
  s.set_description("lift_to_drag", "trimmed\npositive nose up");
  CHECK(refused([&] { s.set_long_name("lift_to_drag", "a\nb"); }) == "X3");
  // Two meshes of their own: a triangle, and two points without cells.
  const auto mesh = [](int64_t k) {
    gamut::Mesh g;
    g.dimensions = 2;
    if (k == 0) {
      g.point_ids = {7, 8, 9};
      g.points = {0, 0, 1, 0, 0, 1};
      g.celltypes = {5};
      g.cell_offsets = {0, 3};
      g.cell_connectivity = {0, 1, 2};
      g.cell_ids = {4};
    } else {
      g.point_ids = {7, 1};
      g.points = {5, 5, 6, 6};
    }
    return g;
  };
  {
    gamut::NewStudy columns(s.handle());
    const gamut::Entries varies{{"units", "m"}, {"varies", "mesh"}};
    CHECK(refused([&] { columns.add_mesh("mesh", 2, mesh, varies, {{20, 30}, {1, 0}}, {{3, 3}, {1, 0}, 3}); }) == "error");
    CHECK(s.count(GAMUT_EXCHANGE_SUPPORTS) == 0);
    columns.add_mesh("mesh", 2, mesh, varies, {{20, 30}, {1, 0}}, {{3, 2}, {1, 0}, 3});
    gamut::Mesh wing;
    wing.dimensions = 1;
    wing.point_ids = {3, 4};
    wing.points = {0.5, 1.5};
    gamut::Mesh moved = wing;
    moved.points = {0.5, 2.5};
    columns.add_mesh("wing", {wing, moved}, {{"units", "m"}, {"varies", "points"}});
    int row = 0;
    columns.add_quantity<float>("p", {{"units", "Pa"}, {"mesh", "mesh"}},
                                [&](gamut::Array<float>& part, std::vector<uint8_t>& reasons) {
                                  if (row == 2) return false;
                                  if (row == 0) part = {{2}, {0.0f, 1.0f}};
                                  if (row == 1) part = {{3}, {2.0f, std::numeric_limits<float>::quiet_NaN(), 4.0f}};
                                  if (row == 1) reasons = {0, GAMUT_EXCHANGE_FAILED, 0};
                                  ++row;
                                  return true;
                                });
  }
  s.create(path, quick);

  gx::Options all;
  all.check = "all";
  CHECK(gx::open(path, all).checked());
  gx::Study read = gx::open(path);
  CHECK(!read.checked() && read.text("format_version") == std::optional<std::string>("3.1"));
  {
    const gamut::OpenStudy view(read.handle());
    const gamut::Mesh g = view.mesh("mesh", gamut::shape_id(20));
    CHECK(g.shape_id == std::optional<int64_t>(20) && g.point_ids == (std::vector<int64_t>{7, 8, 9}));
    CHECK(g.cell_offsets == (std::vector<int64_t>{0, 3}) && g.cell_ids == std::vector<int64_t>{4});
    CHECK(view.mesh("wing", gamut::row(1)).points == (std::vector<double>{0.5, 2.5}));
    CHECK(view.mesh("wing", gamut::shape_id(9)).n_cells() == 0);
    CHECK(refused([&] { view.mesh("mesh", gamut::shape_id(21)); }) != "");
  }
  const gx::ChangingBlock<float> p = read.changing_block<float>("p", "mesh", {5, 9});
  CHECK(p.n_missing == 1 && p.values.at(4) == 4.0f && p.reasons.at(3) == GAMUT_EXCHANGE_FAILED);
  CHECK(read.row_label("status").categories.at(1) == "stopped, limit (k-omega SST)");
  read.validate();
  CHECK(read.checked());

  // The value that failed arrives later, with a new quantity.
  gx::Study late;
  late.set_text("computed_from_version_id", read.text("version_id"));
  late.set_rows({9});
  late.add_changing_support("mesh", "m", 2, {20}, {0, 3}, {7, 8, 9}, {0, 0, 1, 0, 0, 1}, {0});
  late.set_changing_cells("mesh", {0, 1}, {4}, {5}, {0, 3}, {7, 8, 9});
  late.add_typed_quantity<float>("p", "Pa", {3}, {2.0f, 33.0f, 4.0f}, {}, "mesh");
  late.add_typed_quantity<double>("drag", "N", {1}, {0.5});
  const std::string second = dir.file("second.gamut");
  CHECK(refused([&] { read.add_results(late, 2, second); }) == "R5");   // no reason for row 5
  const gx::Added added = read.add_results(late, 2, second, false, GAMUT_EXCHANGE_NOT_OBSERVED, {{9, "converged"}});
  CHECK(added.values == 2 && added.repeated == 2 && added.compared == 0);
  {
    const gamut::OpenStudy view(read.handle());
    CHECK(view.describe("lift_to_drag").long_name == "L/D");
    CHECK(view.describe("lift_to_drag").description == "trimmed\npositive nose up");
    CHECK(view.describe("status").description.empty());
  }
  const gx::Study whole = gx::open(second);
  CHECK(whole.changing_block<float>("p", "mesh", {9}).values == (std::vector<float>{2.0f, 33.0f, 4.0f}));
  CHECK(std::get<std::vector<int32_t>>(whole.row_label("status").codes) == (std::vector<int32_t>{0, 0}));
  CHECK(whole.text("ancestor_version_ids") == read.text("version_id"));

  // Written again for a reader of version 3.0, which cannot hold this status.
  gx::Options old;
  old.for_reader = "3.0";
  CHECK(refused([&] { gx::repack(second, dir.file("old.gamut"), {}, old); }) == "X3");
  CHECK(refused([&] { gx::Study().create(dir.file("old.gamut"), old); }) == "error");
  gx::Study plain;
  plain.set_rows({1});
  plain.add_typed_quantity<double>("p", "Pa", {1}, {1.5});
  plain.create(dir.file("plain.gamut"));
  gx::repack(dir.file("plain.gamut"), dir.file("old.gamut"), {}, old);
  CHECK(gx::open(dir.file("old.gamut")).text("format_version") == std::optional<std::string>("3.0"));
  gx::Options wrong;
  wrong.compression = 10;
  CHECK(refused([&] { plain.create(dir.file("x.gamut"), wrong); }) == "error");

  // A model of another reference area than the query's.
  gx::Study layout;
  layout.add_constant<double>("area", "m2", 2.0);
  layout.add_typed_quantity<double>("mach", "1", {0}, {});
  layout.declare_input("mach", "condition", 0.0, 1.0);
  layout.add_typed_quantity<double>("cl", "1", {0}, {});
  layout.create_contract("model", 1, {{"m", "example/1", {"mach"}, {{"cl", "y"}}}}, dir.file("model.gamut"));
  gx::Study query;
  query.set_text("file_id", "query");
  query.set_revision(1);
  query.set_rows({1});
  query.add_constant<double>("area", "m2", 3.0);
  query.add_typed_quantity<double>("mach", "1", {1}, {0.5});
  const gx::Contract model = gx::open_contract(dir.file("model.gamut"));
  CHECK(refused([&] { model.prepare_request(query, {1}, "answer", 1); }) == "P2");
  gx::Options own;
  own.use_model_constants = true;
  CHECK(model.prepare_request(query, {1}, "answer", 1, own).remarks().size() == 1);
  own.strict = true;   // of what the caller accepted there is nothing left to refuse
  CHECK(model.prepare_request(query, {1}, "answer", 1, own).remarks().size() == 1);
}

void test_position_fields() {
  const gamut_test::ScratchDir dir("exchange_header_position_fields");
  const std::vector<double> flat = {0, 0, 1, 0, 0, 1};
  // A model that computes a shape with a standard deviation.
  gx::Study layout;
  layout.add_typed_quantity<double>("load", "N", {0}, {});
  layout.declare_input("load", "condition", 0.0, 1.0);
  gamut::Mesh wing;
  wing.dimensions = 2;
  wing.points = flat;
  wing.point_ids = {7, 8, 9};
  wing.celltypes = {5};
  wing.cell_offsets = {0, 3};
  wing.cell_connectivity = {0, 1, 2};
  wing.cell_ids = {4};
  gamut::NewStudy(layout.handle()).add_mesh("wing", wing, {{"units", "m"}, {"positions", "position"}});
  std::map<std::string, std::string> results;
  for (const char* axis : {"x", "y"}) {
    const std::string name = std::string(axis) + "_wing";
    layout.add_typed_quantity<double>(name, "m", {0, 3}, {}, {}, "wing");
    layout.set_component(name, gx::Component{"position", axis});
    results[name] = axis;
  }
  layout.add_typed_quantity<double>("y_std", "m", {0, 3}, {}, {}, "wing");
  gx::Relation std_of;
  std_of.of = "y_wing";
  std_of.statistic = "std";
  layout.set_relation("y_std", std_of);
  results["y_std"] = "std";
  gx::Operation op;
  op.name = "shape";
  op.type = "example/1";
  op.inputs = {"load"};
  for (const auto& r : results) op.results.emplace_back(r.first, r.second);
  layout.create_contract("shape", 1, {op}, dir.file("model.gamut"));

  gx::Study query;
  query.set_text("file_id", "loads");
  query.set_revision(1);
  query.set_rows({1, 2});
  query.add_typed_quantity<double>("load", "N", {2}, {0.25, 0.5});
  const gx::Contract model = gx::open_contract(dir.file("model.gamut"));
  const gx::Request request = model.prepare_request(query, {2}, "shapes", 1);
  const auto on = [](const std::string& name, const std::vector<double>& v) {
    return gx::Answer{name, "m",
                      {{GAMUT_EXCHANGE_ROW_DIMENSION, "row", 1}, {GAMUT_EXCHANGE_SITE_DIMENSION, "wing", 3}},
                      {7, 8, 9}, v};
  };
  request.publish({2}, {on("x_wing", {0, 1, 0}), on("y_wing", {0, 0.5, 1}), on("y_std", {0, 0.1, 0})},
                  dir.file("out.gamut"));

  const gx::Study read = gx::open(dir.file("out.gamut"));
  CHECK(read.support_info("wing").kind == GAMUT_EXCHANGE_POSITION_FIELD_SUPPORT);
  {
    const gamut::OpenStudy view(read.handle());
    CHECK(view.describe("wing").units == "m" && view.describe("wing").positions == "position");
    CHECK(view.mesh("wing", gamut::reference()).points == flat);
    const gamut::Mesh g = view.mesh("wing", gamut::row_id(2));
    CHECK(!g.shape_id && g.point_ids == (std::vector<int64_t>{7, 8, 9}) && g.dimensions == 2);
    CHECK(g.points == (std::vector<double>{0, 0, 1, 0.5, 0, 1}) && g.cell_ids == std::vector<int64_t>{4});
    CHECK(refused([&] { view.mesh("wing"); }) == "error");
    CHECK(refused([&] { view.mesh("wing", gamut::shape_id(0)); }) == "error");
  }
  CHECK(refused([&] { read.support("wing"); }) == "error");
  CHECK(refused([&] { read.catalog("wing"); }) == "error");
  CHECK(read.relation("y_std")->of == "y_wing");

  gx::Study plain;
  plain.set_rows({1});
  gamut::Mesh probe;
  probe.points = {0, 0, 0};
  gamut::NewStudy(plain.handle()).add_mesh("wing", probe, {{"units", "m"}, {"positions", "position"}, {"reference", false}});
  {
    const gamut::OpenStudy view(plain.handle());
    CHECK(!view.describe("wing").has_reference);
    CHECK(refused([&] { view.mesh("wing", gamut::row(0)); }) != "");
  }
  CHECK(refused([&] { plain.create(dir.file("no.gamut")); }) == "X3");
  plain.add_support("floor", "m", 1, {1}, {2.5});
  CHECK(gamut::OpenStudy(plain.handle()).mesh("floor", gamut::row(0)).points == (std::vector<double>{2.5}));
}

}  // namespace

int main() {
  try {
    test_first_study();
    test_revision();
    test_shapes();
    test_geometry();
    test_declarations();
    test_mesh_labels();
    test_contract_request();
    test_version_3_1();
    test_position_fields();
  } catch (const std::exception& e) {
    ++g_failures;
    std::fprintf(stderr, "unexpected exception: %s\n", e.what());
  }
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
