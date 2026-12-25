// Tests of the C++ interface, include/gamut/gamut.hpp, linked to the shared
// library as a program using it would be: every declaration, the three mesh
// arrangements, appending, reads, selections, the file copies, validation,
// the errors, and calls from several threads at once.
#include <algorithm>
#include <cfenv>
#include <chrono>
#include <clocale>
#include <cmath>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <limits>
#include <locale>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <cstdint>
#include <cstdio>
#include <string>
#include <memory>
#include <thread>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

// As <windows.h> defines them unless told not to.
#define min(a, b) (((a) < (b)) ? (a) : (b))
#define max(a, b) (((a) > (b)) ? (a) : (b))
#include <gamut/gamut.hpp>
#undef min
#undef max

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                                         \
  do {                                                                                      \
    ++g_checks;                                                                             \
    if (!(cond)) {                                                                          \
      ++g_failures;                                                                         \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);         \
    }                                                                                       \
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

// A ring of n quadrilaterals around a square hole: 2n nodes, n cells.
std::vector<double> ring_points(int n, double scale) {
  std::vector<double> p;
  for (int ring = 1; ring <= 2; ++ring)
    for (int k = 0; k < n; ++k) {
      const double a = 2 * std::acos(-1.0) * k / n;
      p.insert(p.end(), {scale * ring * std::cos(a), scale * ring * std::sin(a)});
    }
  return p;
}

gamut::Cells ring_cells(int n) {
  gamut::Cells c;
  c.offsets.push_back(0);
  for (int64_t k = 0; k < n; ++k) {
    const int64_t next = (k + 1) % n;
    c.types.push_back(9);
    c.connectivity.insert(c.connectivity.end(), {k, next, next + n, k + n});
    c.offsets.push_back(4 * (k + 1));
  }
  return c;
}

void test_table() {
  {
    auto s = gamut::create("table.gamut", "header tests");
    s.declare_parameter("mach", "condition", "1");
    s.declare_parameter("alpha", "condition", "degree", -10.0, 10.0);
    s.declare_label("status", "status", {"converged", "failed"});
    s.declare_label("split", "split", {"train", "test"});
    s.declare_scalar("cl", "1");
    s.declare_scalar("cl_std", "1", gamut::std_of("cl"));
    s.declare_scalar("cl_p95", "1", gamut::quantile_of("cl", 0.95));
    s.declare_scalar("dcl_dalpha", "degree-1", gamut::derivative_of("cl", "alpha"));
    s.set_constant("reference_area", 12.5, "m2");
    s.set_attribute("title", "Wing A polar");
    for (int k = 0; k < 6; ++k) {
      const double alpha = 2.0 * k - 4.0;
      const int64_t id = s.add_run({{"mach", 0.5 + 0.1 * (k % 2)}, {"alpha", alpha},
                                    {"status", k == 5 ? "failed" : "converged"},
                                    {"split", k % 3 == 0 ? "test" : "train"},
                                    {"cl", 0.1 * alpha}, {"cl_std", 0.01}, {"cl_p95", 0.1 * alpha + 0.02},
                                    {"dcl_dalpha", 0.1}});
      CHECK(id == k);
    }
    CHECK(refused([&] { s.row_count(); }) == "error");          // a writer does not read
    s.close();
    CHECK(refused([&] { s.close(); }).empty());                  // closing twice is harmless
  }
  const auto s = gamut::open("table.gamut");
  CHECK(s.row_count() == 6);
  CHECK(s.type() == "table");
  CHECK(s.describe()["title"] == "Wing A polar");
  CHECK(s.describe("alpha")["units"] == "degree");
  CHECK(s.describe("cl_std")["statistic"] == "std");
  CHECK(s.describe("dcl_dalpha")["with_respect_to"] == "alpha");
  CHECK(std::fabs(std::stod(s.describe("cl_p95")["q"]) - 0.95) < 1e-12);
  const gamut::Related rel = s.related("cl");                     // what describes cl
  CHECK(rel.std_dev == "cl_std");
  CHECK(rel.quantiles == (std::map<double, std::string>{{0.95, "cl_p95"}}));
  CHECK(rel.derivatives == (std::map<std::string, std::string>{{"alpha", "dcl_dalpha"}}));
  CHECK(rel.vector.empty());
  CHECK(s.related("alpha").std_dev.empty() && s.related("alpha").derivatives.empty());
  CHECK(refused([&] { s.related("nothing"); }) != "");
  {                                                               // a subnormal q reads back exactly
    auto t = gamut::create("subnormal.gamut", "header tests");
    t.declare_parameter("x", "condition", "1");
    t.declare_scalar("y", "1");
    t.declare_scalar("y_q", "1", gamut::quantile_of("y", 1e-310));
    t.add_run({{"x", 1.0}, {"y", 2.0}, {"y_q", 1.5}});
    t.close();
    CHECK(gamut::open("subnormal.gamut").related("y").quantiles == (std::map<double, std::string>{{1e-310, "y_q"}}));
  }
  CHECK(s.names("parameters").size() == 2);
  CHECK(s.categories("status") == (std::vector<std::string>{"converged", "failed"}));
  CHECK(s.get_label("status", {5}) == std::vector<std::string>{"failed"});
  CHECK(s.get_parameter<double>("alpha", gamut::Selection::range(1, 3)) == (std::vector<double>{-2.0, 0.0}));
  CHECK(std::fabs(s.get_constant<double>("reference_area") - 12.5) < 1e-12);
  try {                                                           // never the first run's value
    s.get_constant<double>("alpha");
    CHECK(false);
  } catch (const gamut::Error& e) {
    CHECK(std::string(e.what()) == "alpha is not a constant; read it with get_parameter");
  }
  CHECK(refused([&] { s.get_constant<double>("row"); }) != "");
  CHECK(refused([&] { s.get_parameter<int64_t>("alpha"); }) == "error");   // float64 is not truncated
  CHECK(s.get_row_ids() == (std::vector<int64_t>{0, 1, 2, 3, 4, 5}));
  CHECK(s.select("alpha > 0 and status == converged") == (std::vector<int64_t>{3, 4}));
  CHECK(s.select("mach > 9").empty());
  CHECK(refused([&] { s.select("alpha >> 0"); }) != "");
  CHECK(refused([&] { s.get_scalar("nothing"); }) != "");
  const gamut::Report r = gamut::validate("table.gamut");
  CHECK(r.ok);
  CHECK(!r.warnings.empty());                                     // the failed run is reported
}

// How far each row lies outside its parameter's bounds, and the core's
// refusals: no bounds, not a parameter, a row that does not exist.
void test_outside_bounds() {
  {
    auto s = gamut::create("bounds.gamut", "header tests");
    s.declare_parameter("x", "design", "m", 0.0, 1.0);
    s.declare_parameter("mach", "condition", "1");
    s.declare_scalar("cl", "1");
    for (double x : {-0.5, 0.0, 0.25, 1.0, 1.5}) s.add_run({{"x", x}, {"mach", 0.5}, {"cl", 0.0}});
    s.close();
  }
  const auto s = gamut::open("bounds.gamut");
  CHECK(s.outside("x") == (std::vector<double>{-0.5, 0.0, 0.0, 0.0, 0.5}));
  CHECK(s.outside("x", {0, 4}) == (std::vector<double>{-0.5, 0.5}));
  CHECK(s.outside("x", gamut::Selection::range(1, 4)) == (std::vector<double>{0.0, 0.0, 0.0}));
  std::string why;
  try {
    s.outside("mach");
  } catch (const gamut::Error& e) {
    why = e.what();
  }
  CHECK(why.find("mach declares no bounds") != std::string::npos);
  CHECK(refused([&] { s.outside("cl"); }) == "error");
  CHECK(refused([&] { s.outside("x", {5}); }) == "error");
  std::remove("bounds.gamut");
}

void test_shared_fixed_and_append() {
  const std::vector<double> points = ring_points(8, 1.0);
  const gamut::Cells cells = ring_cells(8);
  std::vector<int64_t> wall(16, 0);
  for (int k = 0; k < 8; ++k) wall[static_cast<size_t>(k)] = 1;
  {
    auto s = gamut::create("shared.gamut", "header tests", "shared", "fixed");
    s.declare_coordinates("m", 2);
    s.declare_parameter("gamma", "design", "m2 s-1");
    s.declare_mesh_label("surface", "node", {"field", "wall"});
    s.declare_field("p", "node", "Pa");
    s.declare_field("q", "cell", "W m-2");
    s.set_mesh(points, cells, {{"surface", wall}});
    for (int k = 0; k < 3; ++k)
      s.add_run({{"gamma", double(k)}}, {{"p", std::vector<double>(16, 100.0 * k)},
                                         {"q", std::vector<double>(8, double(k))}});
    s.close();
  }
  {
    auto s = gamut::open("shared.gamut", "a");
    s.add_run({{"gamma", 3.0}}, {{"p", std::vector<double>(16, 300.0)}, {"q", std::vector<double>(8, 3.0)}});
    CHECK(refused([&] { s.add_run({{"gamma", 4.0}}, {{"p", std::vector<double>(5, 0.0)}}); }) != "");
    s.close();
  }
  auto s = gamut::open("shared.gamut", "r", 2);
  CHECK(s.row_count() == 4);
  const gamut::Array<double> block = s.get_field("p");
  CHECK((block.shape == std::vector<int64_t>{4, 16}));
  CHECK(block(3, 15) == 300.0);
  const gamut::Array<double> node = s.get_field("p", gamut::all, {2});
  CHECK((node.values == std::vector<double>{0.0, 100.0, 200.0, 300.0}));
  CHECK((s.get_field("q", {1, 2}, gamut::Selection::range(0, 2)).shape == std::vector<int64_t>{2, 2}));
  const gamut::Array<double> p = s.get_points();
  CHECK((p.shape == std::vector<int64_t>{16, 2}));
  CHECK(p.values == points);
  CHECK(s.get_cells().connectivity == cells.connectivity);
  CHECK(s.get_mesh_label("surface") == wall);
  CHECK(refused([&] { s.get_mesh_label("p"); }) == "error");        // a field's values are not cut to codes
  CHECK(refused([&] { s.get_mesh_label("gamma"); }) == "error");
  CHECK(s.categories("surface")[1] == "wall");
  CHECK(gamut::validate("shared.gamut").ok);
  // A reader does not write.
  CHECK(refused([&] { s.add_run({{"gamma", 5.0}}); }) == "error");
  // A field declared float32 through the C interface takes doubles.
  {
    auto w = gamut::create("float32.gamut", "header tests", "shared", "fixed");
    w.declare_coordinates("m", 2);
    gamut_error e{};
    CHECK(gamut_declare_result(w.handle(), "p", "node", "Pa", GAMUT_FLOAT32, "", "", 0, 0.0, "", "", "", "",
                               -1, "", "", &e) == 0);
    w.set_mesh(points, cells);
    w.add_run({}, {{"p", std::vector<double>(16, 0.1)}});
    w.close();
  }
  auto f = gamut::open("float32.gamut");
  CHECK(f.describe("p").at("dtype") == "float32");
  CHECK(f.get_field("p")(0, 15) == double(0.1f));
}

void test_family_and_changing() {
  {
    auto s = gamut::create("family.gamut", "header tests", "shared", "group:member");
    s.declare_coordinates("m", 2);
    s.declare_label("member", "group");
    s.set_generalisation_group("member");
    s.declare_parameter("gamma", "condition", "m2 s-1");
    s.declare_field("p", "node", "Pa");
    s.set_mesh(16, ring_cells(8));
    for (int m = 0; m < 2; ++m)
      for (int k = 0; k < 2; ++k) {
        gamut::Geometry g{ring_points(8, 1.0 + m), std::nullopt, {}};
        s.add_run({{"member", m == 0 ? "slim" : "wide"}, {"gamma", double(k)}},
                  {{"p", std::vector<double>(16, double(m))}}, g);
      }
    // A geometry needs its member by name.
    CHECK(refused([&] { s.add_run({{"gamma", 9.0}}, {{"p", std::vector<double>(16, 0.0)}},
                                  gamut::Geometry{ring_points(8, 3.0), std::nullopt, {}}); }) == "E2");
    s.close();
  }
  const auto f = gamut::open("family.gamut");
  CHECK(f.row_count() == 4);
  CHECK(std::fabs(f.get_points(2).values[0] - 2.0) < 1e-12);    // the wide member's first node
  CHECK(f.get_label("member") == (std::vector<std::string>{"slim", "slim", "wide", "wide"}));

  {
    auto s = gamut::create("changing.gamut", "header tests", "changing", "run");
    s.declare_coordinates("m", 2);
    s.declare_parameter("n", "design", "1");
    s.declare_field("q", "cell", "1");
    for (int n : {4, 8}) {
      gamut::Geometry g{ring_points(n, 1.0), ring_cells(n), {}};
      s.add_run({{"n", double(n)}}, {{"q", std::vector<double>(static_cast<size_t>(n), 1.0)}}, g);
    }
    s.close();
  }
  const auto c = gamut::open("changing.gamut");
  CHECK(c.type() == "changing");
  CHECK(c.get_cells(1).types.size() == 8);
  CHECK(c.get_field("q", {1}).size() == 8);
  CHECK(refused([&] { c.get_field("q"); }) != "");              // across runs needs a shared mesh
}

void test_copies_and_errors() {
  gamut::write_copy("table.gamut", "table_again.gamut");
  CHECK(refused([] { gamut::append("table.gamut", "table.gamut"); }) != "");   // one file
  CHECK(gamut::append("table.gamut", "table_again.gamut") == 6);
  gamut::extract("table.gamut", "subset.gamut", {0, 7});
  CHECK(gamut::open("subset.gamut").get_row_ids() == (std::vector<int64_t>{0, 7}));
  gamut::write_copy("subset.gamut", "subset_copy.gamut");
  CHECK(gamut::open("subset_copy.gamut").describe()["file_id"] ==
        gamut::open("subset.gamut").describe()["file_id"]);
  // Several sources in one append: all of their runs, or none.
  gamut::write_copy("subset.gamut", "many.gamut");
  CHECK(gamut::append_files("many.gamut", {"subset.gamut", "subset_copy.gamut"}) == 4);
  CHECK(refused([] { gamut::append_files("many.gamut", {"subset.gamut", "subset.gamut"}); }) != "");
  CHECK(gamut::open("many.gamut").get_row_ids().size() == 6);
  CHECK(refused([] { gamut::open("no such file.gamut"); }) != "");
  CHECK(refused([] { gamut::open("table.gamut", "w"); }) == "error");
  std::string mode;
  try {
    gamut::open("table.gamut", "w");
  } catch (const gamut::Error& e) {
    mode = e.what();
  }
  CHECK(mode == "mode is \"r\" or \"a\", not \"w\"");
  CHECK(refused([] {
          auto s = gamut::create("bad.gamut", "header tests");
          s.declare_parameter("speed", "condition", "m//s");
        }) != "");
  // A shared mesh never set refuses to close; leaving scope then discards
  // the file instead of leaving half of one.
  {
    auto s = gamut::create("unfinished.gamut", "header tests", "shared", "fixed");
    s.declare_coordinates("m", 2);
    CHECK(refused([&] { s.close(); }) != "");
  }
  CHECK(refused([] { gamut::open("unfinished.gamut"); }) != "");
  CHECK(gamut::format() == "gamut/1");
  // The library named for a major version reports that major version.
  CHECK(gamut::version().rfind(std::to_string(GAMUT_TEST_MAJOR) + ".", 0) == 0);
}

void test_integers_batches_and_reads() {
  {
    auto s = gamut::create("batches.gamut", "header tests");
    s.declare_label("run", "group");
    s.declare_parameter("t", "time", "s", "run");
    s.declare_parameter<int64_t>("n", "design", "1");
    s.declare_scalar("cl", "1");
    CHECK(s.handle() != nullptr);
    gamut::Study moved = std::move(s);                            // the file moves with the study
    CHECK(s.handle() == nullptr);
    CHECK(moved.add_run({{"run", "a"}, {"t", 0.0}, {"n", int64_t{3}}, {"cl", 0.5}}) == 0);
    const std::vector<int64_t> ids = moved.add_runs(
        {{"run", std::vector<std::string>{"a", "b", "b"}}, {"t", std::vector<double>{1.0, 0.0, 1.0}},
         {"n", std::vector<int64_t>{3, 4, 4}}, {"cl", std::vector<double>{0.6, 0.7, 0.8}}});
    CHECK((ids == std::vector<int64_t>{1, 2, 3}));
    CHECK(refused([&] { moved.add_runs({{"t", std::vector<double>{1.0}}, {"n", std::vector<int64_t>{}}}); }) == "E5");
    moved.close();
  }
  {
    // Integers given to an undeclared parameter are float64: it takes 2.5 later.
    auto w = gamut::create("whole.gamut", "header tests");
    w.declare_parameter("k", "design", "1");
    w.add_run({{"k", int64_t{2}}});
    w.add_run({{"k", 2.5}});
    w.close();
    const auto r = gamut::open("whole.gamut");
    CHECK(r.describe("k")["dtype"] == "float64");
    CHECK((r.get_parameter<double>("k", gamut::all) == std::vector<double>{2.0, 2.5}));
  }
  {
    auto s = gamut::open("batches.gamut", "a");                    // a table, no mesh
    s.add_run({{"run", "c"}, {"t", 0.0}, {"n", int64_t{5}}, {"cl", 0.9}});
    s.close();
  }
  const auto s = gamut::open("batches.gamut");
  CHECK(s.row_count() == 5);
  CHECK(s.describe("n")["dtype"] == "int64");
  CHECK(s.describe("t")["dtype"] == "float64");
  CHECK((s.get_parameter<int64_t>("n") == std::vector<int64_t>{3, 3, 4, 4, 5}));
  CHECK(refused([&] { s.get_parameter<double>("n"); }) == "error");       // int64 is not rounded
  CHECK((s.read<int64_t>("n", gamut::all, gamut::all).values == std::vector<int64_t>{3, 3, 4, 4, 5}));
  CHECK((s.read<int32_t>("n", {4}, gamut::all).values == std::vector<int32_t>{5}));
  CHECK(std::fabs(s.read<float>("cl", {1}, gamut::all).values[0] - 0.6f) < 1e-6f);
  CHECK((s.get_scalar("cl", std::vector<int64_t>{0, 3}) == std::vector<double>{0.5, 0.8}));
  CHECK(s.get_scalar("cl", std::vector<int64_t>{}).empty());       // no positions, no values
  CHECK(s.describe("t")["run_group"] == "run");
  CHECK((s.select("run == b") == std::vector<int64_t>{2, 3}));
  CHECK((s.get_scalar("n", {4}) == std::vector<double>{5}));       // an exact integer as a double
  CHECK((s.get_scalar("row", {0, 1}) == std::vector<double>{0, 1}));
  {
    auto w = gamut::create("wide.gamut", "header tests");
    w.declare_parameter<int64_t>("n", "design", "1");
    w.add_runs({{"n", std::vector<int64_t>{(int64_t{1} << 53) + 1, int64_t{1} << 60, INT64_MAX}}});
    w.close();
    const auto wide = gamut::open("wide.gamut");
    CHECK(refused([&] { wide.get_scalar("n"); }) == "E4");         // refused, never rounded
    CHECK(refused([&] { wide.get_scalar("n", {2}); }) == "E4");
    CHECK((wide.get_scalar("n", {1}) == std::vector<double>{std::ldexp(1.0, 60)}));
  }
  const gamut::Array<double> cl = s.get_field("cl");               // any name reads as an array
  double total = 0;
  for (double v : cl) total += v;
  CHECK(std::fabs(total - 3.5) < 1e-12 && cl[4] == 0.9);
}

void test_geometry_per_run_and_members() {
  {
    auto s = gamut::create("per_run.gamut", "header tests", "shared", "run");
    s.declare_coordinates("m", 2);
    s.declare_parameter("k", "condition", "1");
    s.declare_field("p", "node", "Pa");
    s.set_mesh(16, ring_cells(8));
    for (int k = 0; k < 2; ++k)
      s.add_run({{"k", double(k)}}, {{"p", std::vector<double>(16, 0.0)}},
                gamut::Geometry{ring_points(8, 1.0 + k), std::nullopt, {}});
    s.close();
  }
  const auto r = gamut::open("per_run.gamut");
  CHECK(refused([&] { r.get_points(); }) == "error");            // the geometry changes: give the row
  const gamut::Array<double> p = r.get_points(1);
  CHECK((p.shape == std::vector<int64_t>{16, 2}) && std::fabs(p(0, 0) - 2.0) < 1e-12);

  {
    auto s = gamut::open("family.gamut", "a");
    s.add_run({{"member", "slim"}, {"gamma", 5.0}}, {{"p", std::vector<double>(16, 0.0)}});
    s.add_run({{"member", "huge"}, {"gamma", 5.0}}, {{"p", std::vector<double>(16, 9.0)}},
              gamut::Geometry{ring_points(8, 4.0), std::nullopt, {}});
    s.close();
  }
  const auto f = gamut::open("family.gamut");
  CHECK(f.row_count() == 6);
  CHECK(std::fabs(f.get_points(5)(0, 0) - 4.0) < 1e-12);
  CHECK(gamut::validate("family.gamut").ok);
}

void test_refusals_before_the_library() {
  auto s = gamut::create("cells.gamut", "header tests", "shared", "fixed");
  s.declare_coordinates("m", 2);
  gamut::Cells short_offsets = ring_cells(8);
  short_offsets.offsets.pop_back();
  CHECK(refused([&] { s.set_mesh(ring_points(8, 1.0), short_offsets); }) == "E5");
  CHECK(refused([&] { s.set_mesh(std::vector<double>(5, 0.0), ring_cells(8)); }) == "E5");
  s.abandon();
  CHECK(refused([] { gamut::open("cells.gamut"); }) != "");          // abandoned and removed
  {
    auto cloud = gamut::create("cloud.gamut", "header tests", "shared", "fixed");   // probes, no cells
    cloud.declare_coordinates("m", 3);
    cloud.declare_field("p", "node", "Pa");
    cloud.set_mesh({0, 0, 0, 1, 0, 0, 0, 1, 0}, gamut::Cells{});
    cloud.add_run({}, {{"p", {1.0, 2.0, 3.0}}});
    cloud.close();
  }
  CHECK((gamut::open("cloud.gamut").get_field("p").values == std::vector<double>{1.0, 2.0, 3.0}));
  std::FILE* text = std::fopen("not_a_study.gamut", "w");
  std::fputs("not HDF5\n", text);
  std::fclose(text);
  const gamut::Report report = gamut::validate("not_a_study.gamut");
  CHECK(!report.ok && !report.errors.empty() && report.errors[0].rule == "E1");
}

// Text holding a NUL would reach the C interface cut short there, making two
// labels one, so it is refused wherever a name or text is given.
void test_text_with_a_nul() {
  const std::string cut("ab\0cd", 5);
  // "nul" itself is a device to Windows, with any ending.
  auto s = gamut::create("with_nul.gamut", "header tests");
  s.declare_parameter("x", "design", "1");
  s.declare_label("g", "categorical");
  CHECK(refused([&] { s.set_attribute("title", cut); }) == "error");
  CHECK(refused([&] { s.declare_scalar(cut, "1"); }) == "error");
  CHECK(refused([&] { s.declare_label("h", "categorical", {"a", cut}); }) == "error");
  CHECK(refused([&] { s.add_run({{"x", 1.0}, {"g", cut}}); }) == "error");
  CHECK(refused([&] {
          s.add_runs({{"x", std::vector<double>{1, 2}},
                      {"g", std::vector<std::string>{std::string("A\0" "1", 3), std::string("A\0" "2", 3)}}});
        }) == "error");
  s.add_run({{"x", 1.0}, {"g", "A"}});                              // the refused batches left nothing
  s.close();
  const auto r = gamut::open("with_nul.gamut");
  CHECK(r.row_count() == 1 && r.categories("g") == std::vector<std::string>{"A"});
  CHECK(refused([&] { r.get_parameter<double>(std::string("x\0y", 3)); }) == "error");
  CHECK(refused([&] { r.select(std::string("x > 0\0 and x > 5", 17)); }) == "error");
  CHECK(refused([&] { gamut::create(std::string("cut.gamut\0x", 11), "header tests"); }) == "error");
  CHECK(!std::filesystem::exists("cut.gamut"));
  // A fixed-width field, padded with them, names what it did.
  auto padded = gamut::create("with_nul.gamut2", std::string("tests\0\0\0", 8));
  padded.declare_label("g", "categorical", {std::string("A\0\0\0", 4)});
  padded.close();
  CHECK(gamut::open("with_nul.gamut2").categories("g") == std::vector<std::string>{"A"});
}

// The library's numbers read alike whatever locale the program set, one with a
// decimal comma included, and the comma an older library wrote reads too.
void test_numbers_in_a_comma_locale() {
  auto numbers = [] {
    using gamut::detail::number;
    const double inf = std::numeric_limits<double>::infinity();
    CHECK(number("0.975") == 0.975 && number("0,975") == 0.975 && number("-2.5e-3") == -0.0025);
    CHECK(number("0") == 0.0 && number("1") == 1.0 && number("1234567.5") == 1234567.5);
    CHECK(number("inf") == inf && number("-inf") == -inf && std::isnan(number("nan")));
    CHECK(number("4.9406564584124654e-324") == std::numeric_limits<double>::denorm_min());
    CHECK(number("1.7976931348623157e+308") == std::numeric_limits<double>::max());
    for (const char* bad : {"", "-", "x", "0.975x", "1.234.5", "1e999"})
      CHECK(refused([&] { number(bad); }) == "error");
  };
  numbers();
  const std::string before = std::setlocale(LC_ALL, nullptr);
  const char* set = nullptr;
  for (const char* name : {"de_DE.UTF-8", "de_DE.utf8", "fr_FR.UTF-8", "de-DE", "German_Germany.1252"})
    if (!set) set = std::setlocale(LC_ALL, name);
  if (!set || std::localeconv()->decimal_point[0] != ',') {
    std::printf("SKIPPED: the comma-locale test, as this machine has no de_DE or fr_FR locale\n");
    std::setlocale(LC_ALL, before.c_str());
    return;
  }
  const std::locale global = std::locale::global(std::locale(set));    // C++ streams' default too
  numbers();
  {
    auto s = gamut::create("comma.gamut", "header tests");
    s.declare_scalar("cl", "1");
    s.declare_scalar("cl_p97", "1", gamut::quantile_of("cl", 0.975));
    s.declare_scalar("cl_low", "1", gamut::quantile_of("cl", 1e-310));
    s.add_run({{"cl", 1.5}, {"cl_p97", 2.5}, {"cl_low", 0.5}});
    s.close();
  }
  const auto related = gamut::open("comma.gamut").related("cl");
  CHECK((related.quantiles == std::map<double, std::string>{{0.975, "cl_p97"}, {1e-310, "cl_low"}}));
  std::locale::global(global);
  std::setlocale(LC_ALL, before.c_str());
}

}  // namespace

// Threads that write and read their own files and read a shared one at the
// same time: HDF5 is not thread-safe, so the library makes the calls take
// turns.  Without that, this crashes inside HDF5.
void test_calls_from_several_threads() {
  {
    auto s = gamut::create("threads_shared.gamut", "header tests");
    s.declare_parameter("x", "design", "1");
    s.declare_scalar("y", "1");
    for (int k = 0; k < 50; ++k) s.add_run({{"x", double(k)}, {"y", 2.0 * k}});
    s.close();
  }
  const std::size_t threads = 8;
  std::vector<int> wrong(threads, 0);
  std::vector<std::thread> pool;
  for (std::size_t t = 0; t < threads; ++t) {
    pool.emplace_back([t, &wrong] {
      try {
        for (int round = 0; round < 20; ++round) {
          const std::string own = "thread" + std::to_string(t) + "_" +
                                  std::to_string(round) + ".gamut";
          {
            auto w = gamut::create(own, "header tests");
            w.declare_parameter("x", "design", "1");
            w.declare_scalar("y", "1");
            for (int k = 0; k < 10; ++k) w.add_run({{"x", double(k)}, {"y", static_cast<double>(t)}});
            w.close();
          }
          const auto mine = gamut::open(own);
          if (mine.get_scalar("y") != std::vector<double>(10, static_cast<double>(t))) ++wrong[t];
          const auto shared = gamut::open("threads_shared.gamut");
          const std::vector<double> y = shared.get_scalar("y");
          if (y.size() != 50 || y[49] != 98.0) ++wrong[t];
        }
      } catch (...) {
        ++wrong[t];
      }
    });
  }
  for (auto& th : pool) th.join();
  for (std::size_t t = 0; t < threads; ++t) {
    CHECK(wrong[t] == 0);
    for (int round = 0; round < 20; ++round)
      std::remove(("thread" + std::to_string(t) + "_" +
                   std::to_string(round) + ".gamut").c_str());
  }
  std::remove("threads_shared.gamut");
}

// Threads that add runs to one study through the C interface: a batch is
// built and committed under the caller's turn, and each run goes in whole.
void test_threads_that_share_one_study() {
  {
    auto s = gamut::create("one_study.gamut", "header tests");
    s.declare_parameter("x", "design", "1");
    s.declare_scalar("y", "1");
    std::mutex turn;
    std::string failed;
    std::vector<std::thread> pool;
    for (int t = 0; t < 6; ++t)
      pool.emplace_back([t, &s, &turn, &failed] {
        for (int k = 0; k < 40; ++k) {
          const std::lock_guard<std::mutex> mine(turn);
          try {
            s.add_run({{"x", 100.0 * t + k}, {"y", -(100.0 * t + k)}});
          } catch (const std::exception& e) {
            failed = e.what();
          }
        }
      });
    for (auto& t : pool) t.join();
    CHECK(failed == "");
    s.close();
  }
  const auto f = gamut::open("one_study.gamut");
  const std::vector<double> x = f.get_parameter<double>("x"), y = f.get_scalar("y");
  CHECK(x.size() == 240);
  for (std::size_t i = 0; i < x.size(); ++i) CHECK(y[i] == -x[i]);
}

// A float32 constant the type cannot hold is refused; it was stored as infinity.
void test_constant_beyond_float32() {
  gamut_file* f = nullptr;
  gamut_error e{};
  CHECK(gamut_create("constant.gamut", "header tests", "", "", &f, &e) == 0);
  CHECK(gamut_set_constant(f, "k", "1", GAMUT_FLOAT32, 1e300, 0, &e) != 0);
  CHECK(std::string(e.rule) == "E4");
  CHECK(gamut_set_constant(f, "k", "1", GAMUT_FLOAT32, 1e30, 0, &e) == 0);
  // Text in another encoding is refused when given; the file it made was invalid.
  const char* const latin = "\xB0" "C";
  CHECK(gamut_units_valid(latin) == 0 && gamut_units_valid("\xC2\xB0" "C") == 1);
  CHECK(gamut_set_constant(f, "t", latin, GAMUT_FLOAT64, 1.0, 0, &e) != 0);
  CHECK(std::string(e.rule) == "E7");
  gamut_file* g = nullptr;
  CHECK(gamut_create("latin.gamut", latin, "", "", &g, &e) != 0);
  CHECK(std::string(e.rule) == "E3" && !std::filesystem::exists("latin.gamut"));
  gamut_abandon(f, 1);
}

// The core's evaluation, driven through the C interface as a binding drives
// it: a model of a registered type (here, this program) asked for its
// answers, the W4 finding, and the refusals of an evaluation used wrongly.
void test_evaluation_through_the_c_interface() {
  gamut_error e;
  auto ok = [&](int status) {
    if (status != 0) std::fprintf(stderr, "%s: %s\n", e.rule, e.message);
    return status == 0;
  };
  const double slope = 0.11;
  {
    gamut_file* f = nullptr;
    CHECK(ok(gamut_create_model("lift_model.gamut", "header tests", nullptr, nullptr, &f, &e)));
    CHECK(ok(gamut_declare_parameter(f, "alpha", "design", "degree", GAMUT_FLOAT64, 1, 0.0, 6.0, "", &e)));
    CHECK(ok(gamut_declare_result(f, "cl", "scalar", "1", GAMUT_FLOAT64, "", "", 0, 0.0, "", "", "", "",
                                  -1, "fit", "cl", &e)));
    gamut_tree* numbers = nullptr;
    CHECK(ok(gamut_tree_new(&numbers, &e)));
    CHECK(ok(gamut_tree_set_float(numbers, "slope", slope, &e)));
    const char* reads[] = {"alpha"};
    CHECK(ok(gamut_add_model(f, "fit", "linear", reads, 1, numbers, "", &e)));
    gamut_tree_free(numbers);
    // An int8 array is read back as booleans, so it holds no other number.
    const signed char counts[] = {0, 3};
    const std::int64_t shape[] = {2};
    gamut_tree* small = nullptr;
    CHECK(ok(gamut_tree_new(&small, &e)));
    if (gamut_tree_set_array(small, "counts", GAMUT_INT8, counts, 2, 1, shape, &e) == 0) {
      CHECK(gamut_add_model(f, "small", "linear", reads, 1, small, "", &e) != 0);
    }
    CHECK(std::string(e.rule) == "E18");
    gamut_tree_free(small);
    CHECK(ok(gamut_close(f, &e)));
  }
  const gamut::Study model = gamut::open("lift_model.gamut");
  const double alpha[] = {1.0, 5.0, 8.0};

  // Every request answered: the data file holds the inputs and the answers.
  {
    gamut_evaluation* ev = nullptr;
    CHECK(ok(gamut_evaluation_begin_external(model.handle(), 3, "answer.gamut", &ev, &e)));
    CHECK(ok(gamut_evaluation_values(ev, "alpha", GAMUT_FLOAT64, alpha, 3, &e)));
    gamut::detail::Strings warnings, models;
    CHECK(ok(gamut_evaluation_ready(ev, &warnings.s, &models.s, &e)));
    const auto found = warnings.take();
    CHECK(found.size() == 1 && found[0].find("alpha is outside") != std::string::npos &&
          found[0].find("1 of 3 rows") != std::string::npos);
    CHECK(models.take() == std::vector<std::string>{"fit"});
    gamut::detail::Strings outputs, kinds, keys;
    CHECK(ok(gamut_evaluation_requests(ev, "fit", &outputs.s, &kinds.s, &keys.s, &e)));
    CHECK(outputs.take() == std::vector<std::string>{"cl"});
    CHECK(kinds.take() == std::vector<std::string>{"values"});
    int dtype = 0, rank = 0;
    int64_t shape[3] = {0, 0, 0};
    CHECK(ok(gamut_evaluation_input_info(ev, "alpha", &dtype, &rank, shape, 3, &e)));
    CHECK(dtype == GAMUT_FLOAT64 && rank == 1 && shape[0] == 3);
    int dtype_kept = 77, rank_kept = 88;
    int64_t shape_kept[3] = {99, 99, 99};
    CHECK(gamut_evaluation_input_info(ev, "alpha", &dtype_kept, &rank_kept, shape_kept, 0, &e) != 0);
    CHECK(dtype_kept == 77 && rank_kept == 88 && shape_kept[0] == 99);   // a refusal changes no output
    double read[3] = {0, 0, 0};
    CHECK(ok(gamut_evaluation_input(ev, "alpha", read, sizeof read, &e)));
    double lift[3];
    for (int i = 0; i < 3; ++i) lift[i] = slope * read[i];
    CHECK(gamut_evaluation_answer_array(ev, "fit", "cl", "values", "", GAMUT_FLOAT64, lift, 2, 1,
                                        shape, &e) != 0 &&
          std::string(e.rule) == "E5");
    // An array answer's shape is refused (E5) before its values are read:
    // values is NULL here, and NULL is reported only for a good shape.
    const int64_t transposed[2] = {1, 3}, column_shape[3] = {3, 1, 1};
    CHECK(gamut_evaluation_answer_array(ev, "fit", "cl", "values", "", GAMUT_FLOAT64, nullptr, 3, 2,
                                        transposed, &e) != 0 && std::string(e.rule) == "E5");
    CHECK(gamut_evaluation_answer_array(ev, "fit", "cl", "values", "", GAMUT_FLOAT64, nullptr, 3, 4,
                                        column_shape, &e) != 0 && std::string(e.rule) == "E5");
    CHECK(gamut_evaluation_answer_array(ev, "fit", "cl", "values", "", GAMUT_FLOAT64, nullptr, 3, -1,
                                        column_shape, &e) != 0 && std::string(e.rule) == "E5");
    CHECK(gamut_evaluation_answer_array(ev, "fit", "cl", "values", "", GAMUT_FLOAT64, nullptr, 3, 2,
                                        nullptr, &e) != 0 && std::string(e.rule) == "E5");
    CHECK(gamut_evaluation_answer_array(ev, "fit", "cl", "values", "", GAMUT_FLOAT64, nullptr, 2, 1,
                                        column_shape, &e) != 0 && std::string(e.rule) == "E5");
    CHECK(gamut_evaluation_finish(ev, &e) != 0);            // cl is not answered yet
    CHECK(ok(gamut_evaluation_answer_array(ev, "fit", "cl", "values", "", GAMUT_FLOAT64, lift, 3, 3,
                                           column_shape, &e)));
    CHECK(ok(gamut_evaluation_finish(ev, &e)));
    gamut_evaluation_free(ev);
    const auto answer = gamut::open("answer.gamut");
    CHECK(answer.get_scalar("cl") == (std::vector<double>{0.11, 0.11 * 5.0, 0.11 * 8.0}));
  }

  // The inputs are checked before any model runs.
  auto ready = [&](const std::string& name, int64_t rows, int64_t count) {
    gamut_evaluation* ev = nullptr;
    std::string rule;
    if (gamut_evaluation_begin_external(model.handle(), rows, "refused.gamut", &ev, &e) != 0) return std::string(e.rule);
    gamut_strings* warnings = nullptr;
    gamut_strings* models = nullptr;
    if (gamut_evaluation_values(ev, name.c_str(), GAMUT_FLOAT64, alpha, count, &e) != 0 ||
        gamut_evaluation_ready(ev, &warnings, &models, &e) != 0)
      rule = e.rule;
    gamut_strings_free(warnings);
    gamut_strings_free(models);
    gamut_evaluation_free(ev);                               // not finished: no file is left
    return rule;
  };
  CHECK(ready("alpha", 3, 2) == "E5");
  CHECK(ready("beta", 3, 3) == "E2");
  CHECK(ready("alpha", -1, 0) == "E5");
  CHECK(!std::filesystem::exists("refused.gamut"));
  {
    gamut_evaluation* ev = nullptr;
    CHECK(gamut_evaluation_begin_external(model.handle(), 3, "answer.gamut", &ev, &e) != 0);   // it exists
    CHECK(ev == nullptr);
  }
  std::remove("answer.gamut");
  std::remove("lift_model.gamut");
}

// The library validates a saved nearest table. The application supplies
// every answer, including those for the table.
void test_nearest_through_the_c_interface() {
  gamut_error e;
  auto ok = [&](int status) {
    if (status != 0) std::fprintf(stderr, "%s: %s\n", e.rule, e.message);
    return status == 0;
  };
  // Two points of alpha in [0, 6], each with one value of cl.
  gamut_tree* numbers = nullptr;
  CHECK(ok(gamut_tree_new(&numbers, &e)));
  const char* columns[] = {"alpha"};
  const double lower[] = {0.0}, upper[] = {6.0}, x[] = {1.0, 5.0}, stored[] = {0.1, 0.5};
  const int64_t one[] = {1}, points_by_one[] = {2, 1}, points[] = {2};
  CHECK(ok(gamut_tree_set_strings(numbers, "columns", columns, 1, &e)));
  CHECK(ok(gamut_tree_set_array(numbers, "lower", GAMUT_FLOAT64, lower, 1, 1, one, &e)));
  CHECK(ok(gamut_tree_set_array(numbers, "upper", GAMUT_FLOAT64, upper, 1, 1, one, &e)));
  CHECK(ok(gamut_tree_set_array(numbers, "x", GAMUT_FLOAT64, x, 2, 2, points_by_one, &e)));
  CHECK(ok(gamut_tree_set_dict(numbers, "outputs", &e)));
  CHECK(ok(gamut_tree_set_array(numbers, "outputs/cl", GAMUT_FLOAT64, stored, 2, 1, points, &e)));

  // The format's checks.
  CHECK(ok(gamut_nearest_check(numbers, &e)));
  int64_t per_row = -1;
  CHECK(ok(gamut_nearest_output_size(numbers, "cl", &per_row, &e)) && per_row == 1);
  per_row = -1;
  CHECK(gamut_nearest_output_size(numbers, "cd", &per_row, &e) != 0 && std::string(e.rule) == "E17" &&
        per_row == -1);
  CHECK(gamut_nearest_output_size(numbers, "cl", nullptr, &e) != 0);
  {
    gamut_tree* broken = nullptr;
    CHECK(ok(gamut_tree_new(&broken, &e)));
    CHECK(ok(gamut_tree_set_strings(broken, "columns", columns, 1, &e)));
    CHECK(gamut_nearest_check(broken, &e) != 0 && std::string(e.rule) == "E17");
    per_row = -1;
    CHECK(gamut_nearest_output_size(broken, "cl", &per_row, &e) != 0 && per_row == -1);
    gamut_tree_free(broken);
  }

  // A model file: cl from the nearest model, cd from a model of the caller's.
  {
    gamut_file* f = nullptr;
    CHECK(ok(gamut_create_model("nearest_model.gamut", "header tests", nullptr, nullptr, &f, &e)));
    CHECK(ok(gamut_declare_parameter(f, "alpha", "design", "degree", GAMUT_FLOAT64, 1, 0.0, 6.0, "", &e)));
    CHECK(ok(gamut_declare_result(f, "cl", "scalar", "1", GAMUT_FLOAT64, "", "", 0, 0.0, "", "", "", "",
                                  -1, "nn", "cl", &e)));
    CHECK(ok(gamut_declare_result(f, "cd", "scalar", "1", GAMUT_FLOAT64, "", "", 0, 0.0, "", "", "", "",
                                  -1, "drag", "cd", &e)));
    const char* reads[] = {"alpha"};
    CHECK(ok(gamut_add_model(f, "nn", "nearest", reads, 1, numbers, "", &e)));
    gamut_tree* own = nullptr;
    CHECK(ok(gamut_tree_new(&own, &e)));
    CHECK(ok(gamut_tree_set_float(own, "k", 0.01, &e)));
    CHECK(ok(gamut_add_model(f, "drag", "quadratic", reads, 1, own, "", &e)));
    gamut_tree_free(own);
    CHECK(ok(gamut_close(f, &e)));
  }
  gamut_tree_free(numbers);
  CHECK(gamut::validate("nearest_model.gamut").ok);
  const gamut::Study model = gamut::open("nearest_model.gamut");
  const double alpha[] = {1.2, 4.9, 3.0};
  const double cl[] = {10.0, 20.0, 30.0}, cd[] = {0.25, 0.5, 0.75};

  // Begun and readied: both models are the caller's to run.  Returns the
  // evaluation, or NULL.
  auto readied = [&](const char* path) -> gamut_evaluation* {
    gamut_evaluation* ev = nullptr;
    if (!ok(gamut_evaluation_begin_external(model.handle(), 3, path, &ev, &e))) return nullptr;
    gamut::detail::Strings warnings, models;
    CHECK(ok(gamut_evaluation_values(ev, "alpha", GAMUT_FLOAT64, alpha, 3, &e)));
    CHECK(ok(gamut_evaluation_ready(ev, &warnings.s, &models.s, &e)));
    CHECK(warnings.take().empty());
    std::vector<std::string> listed = models.take();
    std::sort(listed.begin(), listed.end());
    CHECK(listed == (std::vector<std::string>{"drag", "nn"}));
    gamut::detail::Strings outputs, kinds, keys;
    CHECK(ok(gamut_evaluation_requests(ev, "nn", &outputs.s, &kinds.s, &keys.s, &e)));
    CHECK(outputs.take() == std::vector<std::string>{"cl"});
    CHECK(kinds.take() == std::vector<std::string>{"values"});
    CHECK(keys.take() == std::vector<std::string>{""});
    return ev;
  };

  const int64_t scalar_shape[] = {3};
  // Unanswered, answered short or long, or answered for one model only:
  // nothing is written, and the file goes with the evaluation.
  {
    gamut_evaluation* ev = readied("nearest_refused.gamut");
    CHECK(ev != nullptr);
    if (ev == nullptr) return;
    CHECK(gamut_evaluation_finish(ev, &e) != 0);
    CHECK(gamut_evaluation_answer_array(ev, "nn", "cl", "values", "", GAMUT_FLOAT64, cl, 2, 1,
                                        scalar_shape, &e) != 0 &&
          std::string(e.rule) == "E5");
    const double four[] = {1, 2, 3, 4};
    CHECK(gamut_evaluation_answer_array(ev, "nn", "cl", "values", "", GAMUT_FLOAT64, four, 4, 1,
                                        scalar_shape, &e) != 0 &&
          std::string(e.rule) == "E5");
    CHECK(gamut_evaluation_finish(ev, &e) != 0);
    CHECK(gamut_evaluation_answer_array(ev, "nn", "cl", "std", "", GAMUT_FLOAT64, cl, 3, 1,
                                        scalar_shape, &e) != 0);
    CHECK(ok(gamut_evaluation_answer_array(ev, "nn", "cl", "values", "", GAMUT_FLOAT64, cl, 3, 1,
                                           scalar_shape, &e)));
    CHECK(gamut_evaluation_finish(ev, &e) != 0 && std::string(e.message).find("drag") != std::string::npos);
    gamut_evaluation_free(ev);
    CHECK(!std::filesystem::exists("nearest_refused.gamut"));
  }

  // Every request answered: the rows, in order, with the caller's answers.
  {
    gamut_evaluation* ev = readied("nearest_answer.gamut");
    CHECK(ev != nullptr);
    if (ev == nullptr) return;
    CHECK(ok(gamut_evaluation_answer_array(ev, "drag", "cd", "values", "", GAMUT_FLOAT64, cd, 3, 1,
                                           scalar_shape, &e)));
    CHECK(ok(gamut_evaluation_answer_array(ev, "nn", "cl", "values", "", GAMUT_FLOAT64, cl, 3, 1,
                                           scalar_shape, &e)));
    CHECK(ok(gamut_evaluation_finish(ev, &e)));
    gamut_evaluation_free(ev);
    const auto answer = gamut::open("nearest_answer.gamut");
    CHECK(answer.get_row_ids() == (std::vector<int64_t>{0, 1, 2}));
    CHECK(answer.get_parameter<double>("alpha") == (std::vector<double>(alpha, alpha + 3)));
    CHECK(answer.get_scalar("cl") == (std::vector<double>(cl, cl + 3)));
    CHECK(answer.get_scalar("cd") == (std::vector<double>(cd, cd + 3)));
    CHECK(gamut::validate("nearest_answer.gamut").ok);
  }

  for (const char* p : {"nearest_answer.gamut", "nearest_model.gamut"}) std::remove(p);
}

// Arrays through the C++ layer: declared, added one run and many at a time,
// read back by run and by value, measured against their bounds; and an
// array input through the C interface's evaluation, rows first.
void test_arrays() {
  {
    auto s = gamut::create("arrays.gamut", "header tests");
    s.declare_parameter("mach", "condition", "1");
    s.declare_array("wall_t", "condition", "K", 3, 200.0, 400.0);
    s.declare_array<int64_t>("plies", "design", "1", 2);
    CHECK(refused([&] { s.declare_array("bad", "time", "s", 3); }) == "error");
    CHECK(s.add_run({{"mach", 0.5}, {"wall_t", std::vector<double>{300, 310, 320}},
                     {"plies", std::vector<int64_t>{4, 5}}}) == 0);
    gamut::Array<double> wall{{2, 3}, {330, 340, 350, 150, 300, 450}};
    gamut::Array<int64_t> plies{{2, 2}, {6, 7, 8, 9}};
    CHECK(s.add_runs({{"mach", std::vector<double>{0.6, 0.7}}, {"wall_t", wall}, {"plies", plies}}) ==
          (std::vector<int64_t>{1, 2}));
    // An array given values x runs is refused: its first axis is not the runs.
    gamut::Array<double> sideways{{3, 2}, {1, 2, 3, 4, 5, 6}};
    CHECK(refused([&] {
            s.add_runs({{"mach", std::vector<double>{0.8, 0.9}}, {"wall_t", sideways}, {"plies", plies}});
          }) != "");
    // So is one whose shape does not hold its values, though the runs and the count fit.
    for (const std::vector<int64_t>& shape : {std::vector<int64_t>{2, 2}, {2, -3}, {2, 3, 2}}) {
      gamut::Array<double> misshapen{shape, {1, 2, 3, 4, 5, 6}};
      CHECK(refused([&] {
              s.add_runs({{"mach", std::vector<double>{0.8, 0.9}}, {"wall_t", misshapen}, {"plies", plies}});
            }) == "E5");
    }
  }
  const auto s = gamut::open("arrays.gamut");
  CHECK(s.names("arrays") == (std::vector<std::string>{"plies", "wall_t"}));
  CHECK(s.describe("wall_t")["kind"] == "array" && s.describe("wall_t")["length"] == "3");
  const auto wall = s.get_array<double>("wall_t");
  CHECK(wall.shape == (std::vector<int64_t>{3, 3}) && wall(2, 0) == 150.0 && wall(1, 2) == 350.0);
  const auto last = s.get_array<double>("wall_t", gamut::Selection{2}, gamut::Selection{0, 2});
  CHECK(last.shape == (std::vector<int64_t>{1, 2}) && last.values == (std::vector<double>{150, 450}));
  CHECK(s.get_array<int64_t>("plies").values == (std::vector<int64_t>{4, 5, 6, 7, 8, 9}));
  CHECK(refused([&] { s.get_array<double>("plies"); }) == "error");
  CHECK(s.outside("wall_t") == (std::vector<double>{0, 0, 0, 0, 0, 0, -50, 0, 50}));

  gamut_error e;
  auto ok = [&](int status) {
    if (status != 0) std::fprintf(stderr, "%s: %s\n", e.rule, e.message);
    return status == 0;
  };
  {
    gamut_file* f = nullptr;
    CHECK(ok(gamut_create_model("array_model.gamut", "header tests", nullptr, nullptr, &f, &e)));
    CHECK(ok(gamut_declare_array(f, "prof", "design", "m", 2, GAMUT_FLOAT64, 1, 0.0, 10.0, &e)));
    CHECK(ok(gamut_declare_result(f, "q", "scalar", "1", GAMUT_FLOAT64, "", "", 0, 0.0, "", "", "", "",
                                  -1, "sum", "q", &e)));
    gamut_tree* numbers = nullptr;
    CHECK(ok(gamut_tree_new(&numbers, &e)));
    CHECK(ok(gamut_tree_set_float(numbers, "scale", 1.0, &e)));
    const char* reads[] = {"prof"};
    CHECK(ok(gamut_add_model(f, "sum", "summing", reads, 1, numbers, "", &e)));
    gamut_tree_free(numbers);
    CHECK(ok(gamut_close(f, &e)));
  }
  const gamut::Study model = gamut::open("array_model.gamut");
  const double prof[] = {1, 2, 3, 4, 5, 60};   // 3 rows x 2
  gamut_evaluation* ev = nullptr;
  CHECK(ok(gamut_evaluation_begin_external(model.handle(), 3, "array_answer.gamut", &ev, &e)));
  CHECK(gamut_evaluation_array(ev, "prof", GAMUT_FLOAT64, prof, 2, 6, &e) != 0 &&
        std::string(e.rule) == "E5");
  CHECK(ok(gamut_evaluation_array(ev, "prof", GAMUT_FLOAT64, prof, 3, 6, &e)));
  gamut::detail::Strings warnings, models;
  CHECK(ok(gamut_evaluation_ready(ev, &warnings.s, &models.s, &e)));
  const auto found = warnings.take();
  CHECK(found.size() == 1 && found[0].find("prof is outside") != std::string::npos &&
        found[0].find("1 of 3 rows (1 value)") != std::string::npos);
  int dtype = 0, rank = 0;
  int64_t shape[3] = {0, 0, 0};
  CHECK(ok(gamut_evaluation_input_info(ev, "prof", &dtype, &rank, shape, 3, &e)));
  CHECK(dtype == GAMUT_FLOAT64 && rank == 2 && shape[0] == 3 && shape[1] == 2);
  double read[6] = {};
  CHECK(ok(gamut_evaluation_input(ev, "prof", read, sizeof read, &e)));
  double q[3];
  for (int i = 0; i < 3; ++i) q[i] = read[2 * i] + read[2 * i + 1];
  const int64_t scalar_shape[] = {3};
  CHECK(ok(gamut_evaluation_answer_array(ev, "sum", "q", "values", "", GAMUT_FLOAT64, q, 3, 1,
                                         scalar_shape, &e)));
  CHECK(ok(gamut_evaluation_finish(ev, &e)));
  gamut_evaluation_free(ev);
  const auto answer = gamut::open("array_answer.gamut");
  CHECK(answer.get_scalar("q") == (std::vector<double>{3, 7, 65}));
  CHECK(answer.get_array<double>("prof").values == (std::vector<double>(prof, prof + 6)));
  CHECK(answer.describe("prof")["upper"] != "");
}

// A marked source into an unmarked file is refused (E27) and the file left
// as it was; the stated marking appends and marks the result.  The notice
// reaches a std::function sink once per file, and again once a sink is set.
void test_marking() {
  for (const char* p : {"marked.gamut", "plain.gamut"}) {
    auto s = gamut::create(p, "header tests");
    if (std::string(p) == "marked.gamut") s.set_attribute("portion_marking", "PLACEHOLDER-A");
    s.declare_parameter("x", "design", "1");
    s.add_run({{"x", 1.0}});
  }
  std::vector<std::string> shown;
  gamut::set_marking_notice([&](const std::string& path, const std::string& text) {
    shown.push_back(path + "|" + text);
  });
  CHECK(refused([] { gamut::append("plain.gamut", "marked.gamut"); }) == "E27");
  CHECK(shown.size() == 1 && shown[0].rfind("marked.gamut|gamut: marked.gamut carries", 0) == 0 &&
        shown[0].find("\nPLACEHOLDER-A\n") != std::string::npos);
  CHECK(gamut::open("plain.gamut").row_count() == 1);
  CHECK(gamut::append("plain.gamut", "marked.gamut", "PLACEHOLDER-B") == 1);
  CHECK(gamut::open("plain.gamut").describe()["portion_marking"] == "PLACEHOLDER-B");
  CHECK(shown.size() == 2);                    // plain.gamut, opened marked B
  gamut::open("marked.gamut");
  CHECK(shown.size() == 2);
  gamut::set_marking_notice([](const std::string&, const std::string&) { throw 1; });
  gamut::open("marked.gamut");                 // a throwing sink is not let through
  gamut::set_marking_notice([](const std::string&, const std::string&) {});
  gamut::open("marked.gamut");
  // A sink holding something whose destructor sets a sink: replacing it
  // destroys it outside the lock, so the nested call does not deadlock.
  struct SetsOnDestruction {
    bool* ran;
    ~SetsOnDestruction() {
      gamut::set_marking_notice([](const std::string&, const std::string&) {});
      *ran = true;
    }
  };
  bool ran = false;
  std::shared_ptr<SetsOnDestruction> held(new SetsOnDestruction{&ran});
  gamut::set_marking_notice([held](const std::string&, const std::string&) {});
  held.reset();
  gamut::set_marking_notice(nullptr);          // the last reference goes: it sets a sink
  CHECK(ran);
  gamut::set_marking_notice(nullptr);
}

// A program may trap invalid operations, round another way or keep its own
// flags. The library computes in the default environment, where comparing a
// missing value is no error, and hands the caller's back as it was.
void test_floating_point_environment() {
  std::fenv_t before;
  std::fegetenv(&before);
  const double nan = std::numeric_limits<double>::quiet_NaN();
  double low = 0.0, wall = 0.0, p = 0.0;
  std::string rule;
  bool ok = true;
  std::feclearexcept(FE_ALL_EXCEPT);
  std::feraiseexcept(FE_DIVBYZERO);
  std::fesetround(FE_UPWARD);
  const int raised = std::fetestexcept(FE_ALL_EXCEPT);   // a compiler may leave out what raises it
#if defined(__GLIBC__)
  feenableexcept(FE_INVALID);   // glibc's own: the program ends at a trap that comes
#endif
  {
    auto s = gamut::create("environment.gamut", "header tests");
    s.declare_parameter("mach", "condition", "1", 0.0, 1.0);
    s.declare_scalar("cl", "1");
    gamut_error e;
    ok = gamut_set_constant(s.handle(), "p", "Pa", GAMUT_FLOAT32, 0.1, 0, &e) == 0;
    s.add_run({{"mach", 0.5}, {"cl", nan}});
    s.add_run({{"mach", 0.7}, {"cl", 1.0}});
    rule = refused([&] { s.add_run({{"mach", nan}}); });
    s.close();
  }
  {
    const auto s = gamut::open("environment.gamut");
    low = s.get_scalar("cl")[1];
    wall = s.get_parameter<double>("mach")[1];
    p = s.get_constant<double>("p");
    ok = ok && s.select("cl > 0") == std::vector<int64_t>{1} && gamut::validate("environment.gamut").ok;
  }
  const int flags = std::fetestexcept(FE_ALL_EXCEPT), rounding = std::fegetround();
#if defined(__GLIBC__)
  const int trapped = fegetexcept();
#endif
  std::fesetenv(&before);
  CHECK(ok && low == 1.0 && wall == 0.7 && p == double(0.1f) && rule == "E5");
  CHECK(flags == raised && rounding == FE_UPWARD);
#if defined(__GLIBC__) && defined(__x86_64__)
  CHECK(trapped == FE_INVALID);
#endif
}

// A private record may hold nothing.
void test_empty_private_record() {
  gamut_error e;
  gamut_file* f = nullptr;
  CHECK(gamut_create("empty_record.gamut", "header tests", nullptr, nullptr, &f, &e) == 0);
  CHECK(gamut_set_private(f, "nothing", nullptr, 0, &e) == 0);
  CHECK(gamut_close(f, &e) == 0);
  CHECK(gamut_open("empty_record.gamut", &f, &e) == 0);
  char out[4] = {'a', 'b', 'c', 'd'};
  int64_t n = -1;
  CHECK(gamut_get_private(f, "nothing", out, sizeof out, &n, &e) == 0);
  CHECK(n == 0 && std::string(out, 4) == "abcd");
  CHECK(gamut_close(f, &e) == 0);
}

int main() {
  namespace fs = std::filesystem;
  const auto original = fs::current_path();
  const auto directory = fs::temp_directory_path() /
      ("gamut-header-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  if (!fs::create_directory(directory)) throw std::runtime_error("test directory already exists");
  fs::current_path(directory);
  const std::pair<const char*, void (*)()> tests[] = {
      {"table", test_table},
      {"outside_bounds", test_outside_bounds},
      {"shared_fixed_and_append", test_shared_fixed_and_append},
      {"family_and_changing", test_family_and_changing},
      {"copies_and_errors", test_copies_and_errors},
      {"integers_batches_and_reads", test_integers_batches_and_reads},
      {"geometry_per_run_and_members", test_geometry_per_run_and_members},
      {"refusals_before_the_library", test_refusals_before_the_library},
      {"text_with_a_nul", test_text_with_a_nul},
      {"numbers_in_a_comma_locale", test_numbers_in_a_comma_locale},
      {"calls_from_several_threads", test_calls_from_several_threads},
      {"threads_that_share_one_study", test_threads_that_share_one_study},
      {"constant_beyond_float32", test_constant_beyond_float32},
      {"evaluation_through_the_c_interface", test_evaluation_through_the_c_interface},
      {"nearest_through_the_c_interface", test_nearest_through_the_c_interface},
      {"arrays", test_arrays},
      {"marking", test_marking},
      {"floating_point_environment", test_floating_point_environment},
      {"empty_private_record", test_empty_private_record},
  };
  for (const auto& t : tests) {
    try {
      t.second();
    } catch (const std::exception& e) {
      ++g_failures;
      std::fprintf(stderr, "%s: unexpected exception: %s\n", t.first, e.what());
    }
  }
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  fs::current_path(original);
  std::error_code left;
  fs::remove_all(directory, left);   // a file still open cannot go on Windows
  if (left) {
    ++g_failures;
    std::fprintf(stderr, "cannot remove %s: %s\n", directory.string().c_str(), left.message().c_str());
  }
  return g_failures == 0 ? 0 : 1;
}
