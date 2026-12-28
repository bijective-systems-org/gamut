// Tests of gamut/study.hpp and of the C interface under it (gamut/study.h), linked
// to the shared library as a program using them is.  What is written is read back
// in both formats, and what cannot be stored or answered is refused.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// As <windows.h> defines them unless told not to.
#define min(a, b) (((a) < (b)) ? (a) : (b))
#define max(a, b) (((a) > (b)) ? (a) : (b))
#include <gamut/study.hpp>
#undef min
#undef max

namespace {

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

// Whether a call is refused with a message that has `words`.
template <class F>
bool refused(const std::string& words, F f) {
  try {
    f();
  } catch (const gamut::Error& e) {
    if (std::string(e.what()).find(words) != std::string::npos) return true;
    std::fprintf(stderr, "refused with: %s\n", e.what());
    return false;
  }
  std::fprintf(stderr, "not refused, expected: %s\n", words.c_str());
  return false;
}

using Ints = std::vector<int64_t>;
using Reals = std::vector<double>;
using Texts = std::vector<std::string>;

// Two triangles, their third coordinate moved.
gamut::Mesh wing(double moved, double pressure) {
  gamut::Mesh m;
  m.points = {0, 0, moved, 1, 0, moved, 0, 1, moved, 1, 1, moved};
  m.celltypes = {5, 5};
  m.cell_offsets = {0, 3, 6};
  m.cell_connectivity = {0, 1, 2, 1, 3, 2};
  m.cell_data["pressure"] = Reals{pressure, pressure + 1};
  m.point_data["velocity"] = gamut::Array<double>{{4, 2}, {1, 2, 3, 4, 5, 6, 7, 8}};
  return m;
}

std::string fresh(const std::string& name) {
  std::filesystem::remove(name);
  return name;
}

void declare(gamut::NewStudy& s, const std::string& format, const std::string& mesh, const char* varies) {
  if (format == "gamut/1") s.set("writer", "study tests");
  s.set("title", "Wing");
  s.input("angle", {{"units", "degree"}, {"role", "condition"}, {"lower", 0.0}, {"upper", 9.0}});
  s.input("count", {{"units", "1"}, {"dtype", "int64"}});
  s.result("cl", "1");
  s.result("cl_high", {{"units", "1"}, {"of", "cl"}, {"statistic", "quantile"}, {"q", 0.95}, {"method", "m"}});
  s.result("pressure", {{"units", "Pa"}, {"at", "cell"}});
  s.result("velocity", {{"units", "m s-1"}, {"at", "node"}, {"vector", {"x", "y"}}});
  s.label("status", {{"role", "status"}, {"categories", {"converged"}}});
  s.constant("area", 2.5, "m2");
  s.mesh(mesh, varies == nullptr ? gamut::Entries("m") : gamut::Entries{{"units", "m"}, {"varies", varies}});
  s.note("solver", "a");
}

void test_runs(const std::string& format) {
  const std::string mesh = format == "gamut/1" ? "mesh" : "wing", path = fresh("runs.gamut");
  {
    gamut::NewStudy s = gamut::create_study(path, format);
    declare(s, format, mesh, "points");
    for (int k = 0; k < 3; ++k) {
      gamut::Run run{{"angle", 1.0 + k}, {"count", k}, {"cl", 0.1 * k}, {"cl_high", 0.2 * k}, {"status", "converged"}};
      if (k == 1) run.insert_or_assign("cl", format == "gamut/1" ? "unspecified" : "failed");
      CHECK(s.add_run(run, wing(0.5 * k, 10.0 * k)) == k);
    }
    const gamut::Run run{{"angle", 1.0}, {"count", 1}, {"cl", 0.1}, {"cl_high", 0.2}, {"status", "converged"}};
    CHECK(refused("run 3", [&] { s.add_run(run); }));                       // its mesh moves
    CHECK(refused("mach", [&] {
      gamut::Run more = run;
      more.emplace("mach", 0.3);
      s.add_run(more, wing(0, 0));
    }));
    CHECK(refused("given twice", [&] {
      gamut::Run more = run;
      more.emplace("pressure", Reals{1, 2});
      s.add_run(more, wing(0, 0));
    }));
    gamut::Mesh extra = wing(0, 0);
    extra.cell_data["Normals"] = Reals{0, 0};
    s.add_run(run, extra);
    if (format == "gamut/1") CHECK(refused("NaN", [&] { gamut::Run r = run; r.insert_or_assign("cl", "failed"); s.add_run(r, wing(0, 0)); }));
    CHECK(s.remarks().size() == 1 && s.remarks()[0].find("Normals") != std::string::npos);
    s.close();
    s.close();
    CHECK(refused("closed", [&] { s.add_run(run); }));
  }
  const gamut::OpenStudy s = gamut::open_study(path);
  CHECK(s.format() == format && s.n_rows() == 4 && s.row_ids() == (Ints{0, 1, 2, 3}));
  CHECK(s.names("inputs") == (Texts{"angle", "count"}) && s.names("meshes") == Texts{mesh});
  CHECK(s.values("angle").values == (Reals{1, 2, 3, 1}) && s.values("angle").shape == Ints{4});
  CHECK(s.values("angle", gamut::row(1)).shape.empty() && s.values("angle", gamut::row(1))[0] == 2);
  CHECK(s.values<int64_t>("count", gamut::rows({2, 0})).values == (Ints{2, 0}));
  CHECK(s.values("count").values == (Reals{0, 1, 2, 1}));
  CHECK(refused("read them as double", [&] { s.values<int64_t>("cl"); }));
  CHECK(refused("text", [&] { s.values("status"); }));
  CHECK(s.values<std::string>("status", gamut::rows({0, 1})).values == (Texts{"converged", "converged"}));
  CHECK(s.values("area")[0] == 2.5 && s.values("area").shape.empty());
  CHECK(std::isnan(s.values("cl")[1]));
  const gamut::Array<uint8_t> why = s.reasons("cl");
  CHECK(why[0] == 0 && std::string(gamut::reason_word(why[1])) == (format == "gamut/1" ? "unspecified" : "failed"));
  CHECK(s.values("pressure").shape == (Ints{4, 2}) && s.values("pressure", gamut::row(2).cell(1))[0] == 21);
  CHECK(s.values("pressure", gamut::rows({2, 1}).cells({1, 0})).values == (Reals{21, 20, 11, 10}));
  CHECK(s.values("velocity", gamut::row(0).node(3)).values == (Reals{7, 8}));
  CHECK(s.values("velocity").shape == (Ints{4, 4, 2}) && s.values("pressure", gamut::rows({})).shape == (Ints{0, 2}));

  const gamut::Mesh m = s.mesh("", gamut::row(1));
  const gamut::Mesh want = wing(0.5, 10);
  CHECK(m.points == want.points && m.dimensions == 3 && m.celltypes == want.celltypes && m.name == mesh);
  CHECK(m.cell_offsets == want.cell_offsets && m.cell_connectivity == want.cell_connectivity && m.units == "m");
  CHECK(m.cell_data.at("pressure").as<double>().values == (Reals{10, 11}) && m.point_data.at("velocity").shape == (Ints{4, 2}));
  CHECK(s.mesh(mesh, gamut::row(1).without_data()).cell_data.empty());

  const gamut::Info angle = s.describe("angle"), high = s.describe("cl_high"), p = s.describe("pressure"), g = s.describe(mesh);
  CHECK(angle.role == "condition" && angle.bounds && angle.bounds->second == 9 && angle.at == "row" && angle.units == "degree");
  CHECK(high.of == "cl" && high.statistic == "quantile" && high.q == 0.95 && high.method == "m" && high.role == "result");
  CHECK(p.at == "cell" && p.mesh == mesh && p.of.empty() && !p.q && !p.length);
  CHECK(g.varies == "points" && g.n_points == 4 && g.n_cells == 2 && g.dimensions == 3 && !g.has_reference);
  CHECK(s.describe("velocity").components == (Texts{"velocity_x", "velocity_y"}) && s.describe("velocity_y").component == "y");
  CHECK(s.describe("status").categories == Texts{"converged"} && s.about().at("title") == "Wing");
  std::ostringstream shown;
  shown << s;
  CHECK(shown.str() == s.summary() && shown.str().find("cl_high") != std::string::npos);

  CHECK(refused("nope", [&] { s.values("nope"); }));
  CHECK(refused("9", [&] { s.values("cl", gamut::row(9)); }));
  CHECK(refused("cell", [&] { s.values("pressure", gamut::node(0)); }));
  CHECK(refused("row", [&] { s.mesh(); }));
  CHECK(refused("one row", [&] { s.mesh("", gamut::rows({0, 1})); }));
  CHECK(refused("not both", [&] { s.values("cl", gamut::row(0).row_id(0)); }));
  CHECK(refused("given twice", [&] { gamut::row(0).row(1); }));

  // Several threads on one study.
  std::vector<std::thread> threads;
  std::vector<double> sums(4);
  for (size_t t = 0; t < sums.size(); ++t) {
    threads.emplace_back([&, t] {
      for (int k = 0; k < 20; ++k) {
        for (const double v : s.values("pressure")) sums[t] += v;
      }
    });
  }
  for (std::thread& t : threads) t.join();
  for (const double v : sums) CHECK(v == sums[0] && v > 0);
}

void test_given_up(const std::string& format) {
  const std::string path = fresh("given_up.gamut");
  {
    gamut::NewStudy s(path, format);
    if (format == "gamut/1") s.set("writer", "study tests");
    s.input("a", "1");
    s.add_run({{"a", 1.0}});
  }
  CHECK(std::filesystem::exists(path) == (format == "gamut/1"));
  if (format == "gamut/1") CHECK(gamut::open_study(path).values("a").values == Reals{1});
  CHECK(refused("format", [&] { gamut::create_study("x.gamut", "gamut/3"); }));
  CHECK(refused("\"unit\" is none of", [&] { gamut::create_study("x.gamut", format).input("a", {{"unit", "1"}}); }));
}

void test_ids_and_shapes() {
  const std::string path = fresh("ids.gamut");
  gamut::NewStudy s = gamut::create_study(path, "gamut/2");
  s.result("pressure", {{"units", "Pa"}, {"at", "cell"}, {"mesh", "wing"}});
  s.mesh("wing", {{"units", "m"}, {"varies", "points"}});
  s.mesh("duct", {{"units", "m"}, {"varies", "mesh"}, {"long_name", "Duct"}});
  s.mesh_label("zone", {{"mesh", "duct"}, {"at", "cell"}, {"categories", {"in", "out"}}});
  gamut::Mesh duct = wing(0, 0);
  duct.point_data.clear();
  duct.cell_data = {{"zone", Texts{"in", "out"}}};
  gamut::Mesh plain;
  plain.dimensions = 2;
  for (int64_t k = 0; k < 3; ++k) {
    gamut::Mesh w = wing(k == 1 ? 1 : 0, double(k));
    w.point_data.clear();
    if (k == 2) {
      duct.points.resize(9);                        // one triangle
      duct.celltypes = {5};
      duct.cell_offsets = {0, 3};
      duct.cell_connectivity = {0, 1, 2};
      duct.cell_data = {{"zone", Texts{"out"}}};
    }
    CHECK(s.add_run({}, {{"wing", w}, {"duct", duct}}, {30 - k, {{"wing", k == 1 ? 9 : 7}, {"duct", k}}}) == 30 - k);
  }
  CHECK(refused("coordinates", [&] {
    plain.points = {0, 0};
    s.add_run({}, {{"wing", wing(0, 0)}, {"duct", plain}}, {40, {{"wing", 7}, {"duct", 4}}});
  }));
  CHECK(refused("differs from the shape 7", [&] {
    s.add_run({}, {{"wing", wing(5, 0)}, {"duct", duct}}, {40, {{"wing", 7}, {"duct", 4}}});
  }));
  CHECK(refused("tail", [&] { s.add_run({}, {{"wing", wing(0, 0)}}, {40, {{"tail", 7}}}); }));
  CHECK(refused("cell_offsets", [&] {
    gamut::Mesh bad = wing(0, 0);
    bad.cell_offsets.pop_back();
    s.add_run({}, bad);
  }));
  s.close();
  const gamut::OpenStudy r = gamut::open_study(path);
  CHECK(r.row_ids() == (Ints{30, 29, 28}) && r.find_rows({28}) == Ints{2});
  CHECK(r.describe("wing").n_shapes == 2 && r.mesh("wing", gamut::row_id(29)).shape_id == 9);
  CHECK(r.mesh("wing", gamut::shape_id(9)).points[2] == 1 && r.mesh("wing", gamut::shape_id(9)).cell_data.empty());
  CHECK(r.values("pressure", gamut::row_id(28)).values == (Reals{2, 3}));
  CHECK(r.mesh("duct", gamut::row(2)).n_points() == 3 && !r.describe("duct").n_points && r.describe("duct").long_name == "Duct");
  CHECK(r.values<std::string>("zone", gamut::row(0).cell(1)).values == Texts{"out"});
  CHECK(r.values<std::string>("zone", gamut::row(0).cell(1)).shape.empty());
  CHECK(r.mesh("duct", gamut::row(2)).cell_data.at("zone").as<std::string>().values == Texts{"out"});
  CHECK(refused("wing and duct", [&] { r.mesh("", gamut::row(0)); }));
}

void test_columns() {
  const std::string path = fresh("columns.gamut");
  const double nan = std::numeric_limits<double>::quiet_NaN();
  gamut::NewStudy s = gamut::create_study(path, "gamut/2");
  s.row_ids({7, 3, 5});
  s.axis("frequency", {{"coordinates", Reals{10, 20}}, {"units", "Hz"}});
  s.axis("part", {{"labels", {"re", "im"}}});
  s.add_mesh("wing", wing(0, 0), "m");
  s.add_quantity("angle", {{"units", "degree"}, {"role", "design"}}, Reals{1, 2, 3});
  s.add_quantity("n", {{"units", "1"}}, Ints{1, 2, 3});
  s.add_quantity("cl", {{"units", "1"}, {"role", "result"}}, Reals{1, nan, 3}, {0, GAMUT_EXCHANGE_FAILED, 0});
  int64_t row = 0;
  s.add_quantity<float>("p", {{"units", "Pa"}, {"mesh", "wing"}, {"at", "cell"}, {"role", "result"}},
                        [&](gamut::Array<float>& part, std::vector<uint8_t>&) {
                          if (row == 3) return false;
                          part = {{2}, {float(row), 0.5f}};
                          ++row;
                          return true;
                        });
  s.add_quantity("spectrum", {{"units", "Pa"}, {"axes", {"frequency", "part"}}},
                 gamut::Array<double>{{3, 2, 2}, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11}});
  s.add_mesh("jet", {wing(0, 0), wing(1, 0)}, {{"units", "m"}, {"varies", "mesh"}}, {{40, 30}, {1, 0, 1}});
  s.add_mesh("tail", 3, [](int64_t k) { return wing(double(k), 0); }, {{"units", "m"}, {"varies", "points"}});
  s.add_mesh("late", wing(0, 0), {{"units", "m"}, {"positions", "at"}});
  s.add_quantity("at", {{"units", "m"}, {"mesh", "late"}, {"vector", {"x", "y", "z"}}, {"role", "result"}},
                 gamut::Array<double>{{3, 4, 3}, Reals(36, 0.25)});
  s.add_label("case", Texts{"a", "a", "b"}, {{"role", "group"}});
  s.add_label("patch", Ints{4, 5}, {{"mesh", "wing"}, {"at", "cell"}});
  CHECK(refused("Give reasons", [&] { s.add_quantity("x", {{"units", "1"}}, Reals{1, nan, 3}); }));
  CHECK(refused("rows", [&] { s.add_quantity("x", {{"units", "1"}}, Reals{1, 2}); }));
  CHECK(refused("shape", [&] { s.add_quantity("x", {{"units", "1"}}, gamut::Array<double>{{3}, {1}}); }));
  CHECK(refused("add it first", [&] { s.add_quantity("x", {{"units", "1"}, {"of", "cd"}, {"statistic", "std"}}, Reals{1, 2, 3}); }));
  CHECK(refused("2 shapes for 3 rows", [&] { s.add_mesh("x", {wing(0, 0), wing(1, 0)}, {{"units", "m"}, {"varies", "points"}}); }));
  CHECK(refused("column", [&] { s.add_run({}); }));
  s.add_quantity("x", {{"units", "1"}}, Reals{1, 2, 3});
  s.close();
  const gamut::OpenStudy r = gamut::open_study(path);
  CHECK(r.values("angle", gamut::row_id(3))[0] == 2 && r.data("p").values.index() == 1 && r.values("p").values[4] == 2);
  CHECK(r.reasons("cl").values == (std::vector<uint8_t>{0, GAMUT_EXCHANGE_FAILED, 0}));
  CHECK(r.values("spectrum", gamut::row(1)).shape == (Ints{2, 2}) && r.describe("spectrum").axes == (Texts{"frequency", "part"}));
  CHECK(r.values("frequency").values == (Reals{10, 20}) && r.values<std::string>("part").values == (Texts{"re", "im"}));
  CHECK(r.mesh("jet", gamut::row(0)).shape_id == 30 && r.mesh("tail", gamut::row(2)).points[2] == 2);
  CHECK(r.mesh("late", gamut::row(0)).points[0] == 0.25 && r.mesh("late", gamut::reference()).points[3] == 1);
  CHECK(r.values<int64_t>("patch").values == (Ints{4, 5}) && r.values<std::string>("case", gamut::row(2))[0] == "b");
}

// C alone: positions from 1, an open study of the other headers, NULL for what is
// not asked.
void test_c() {
  gamut_error e{};
  gamut_exchange* two = nullptr;
  CHECK(gamut_exchange_open("columns.gamut", &two, &e) == 0);
  gamut_study* s = nullptr;
  CHECK(gamut_study_of(nullptr, two, "columns.gamut", &s, &e) == 0 && gamut_study_exchange(s) == two && gamut_study_file(s) == nullptr);
  CHECK(gamut_study_count_from(s, 2, &e) != 0 && gamut_study_count_from(s, 1, &e) == 0);
  const int64_t first = 1, cell = 2;
  double v = 0;
  float p = 0;
  CHECK(gamut_study_values(s, "angle", &first, 1, nullptr, nullptr, 0, GAMUT_FLOAT64, &v, nullptr, 1, &e) == 0 && v == 1);
  CHECK(gamut_study_values(s, "p", &first, 1, "cell", &cell, 1, GAMUT_FLOAT32, &p, nullptr, 1, &e) == 0 && p == 0.5f);
  CHECK(gamut_study_values(s, "p", &first, 1, "cell", &cell, 1, GAMUT_FLOAT64, &v, nullptr, 1, &e) != 0);
  CHECK(gamut_study_values(s, "p", &first, 1, "cell", &cell, 1, GAMUT_FLOAT32, &p, nullptr, 0, &e) != 0);
  int64_t offsets[3] = {}, corners[6] = {}, n = 0, rows = 0;
  CHECK(gamut_study_mesh(s, "wing", GAMUT_MESH_OF_ALL, 0, 4, 3, 2, 6, nullptr, nullptr, nullptr, offsets, corners, nullptr, &e) == 0);
  CHECK(offsets[0] == 1 && offsets[2] == 7 && corners[0] == 1 && corners[5] == 3);
  CHECK(gamut_study_mesh(s, "wing", GAMUT_MESH_OF_ALL, 0, 3, 3, 2, 6, nullptr, nullptr, nullptr, offsets, corners, nullptr, &e) != 0);
  CHECK(gamut_study_find_rows(s, &offsets[2], 1, &rows, &e) == 0 && rows == 1);              // the ID 7
  CHECK(gamut_study_row_ids(s, nullptr, 0, &n, &e) == 0 && n == 3);
  const int64_t zero = 0;
  CHECK(gamut_study_values(s, "angle", &zero, 1, nullptr, nullptr, 0, GAMUT_FLOAT64, &v, nullptr, 1, &e) != 0 &&
        std::string(e.message).find("from 1") != std::string::npos);
  gamut_study* none = nullptr;
  CHECK(gamut_study_of(nullptr, nullptr, "x", &none, &e) != 0 && none == nullptr);
  gamut_study_close(s);
  gamut_study_close(nullptr);
  int64_t still = 0;
  CHECK(gamut_exchange_rows(two, nullptr, 0, &still, &e) == 0 && still == 3);
  gamut_exchange_release(two);
  gamut_writer_free(nullptr);

  // A writer that counts from 1, over a study another header builds.
  gamut_exchange* built = nullptr;
  gamut_writer* w = nullptr;
  const int64_t ids[2] = {4, 6};
  CHECK(gamut_exchange_new(&built, &e) == 0 && gamut_exchange_set_rows(built, ids, 2, &e) == 0);
  CHECK(gamut_writer_of(built, &w, &e) == 0 && gamut_writer_count_from(w, 1, &e) == 0);
  gamut_tree* t = nullptr;
  CHECK(gamut_tree_new(&t, &e) == 0 && gamut_tree_set_string(t, "units", "m", &e) == 0);
  const double points[] = {0, 0, 1, 0, 0, 1};
  const uint8_t type = 5;
  const int64_t starts[] = {1, 4}, joined[] = {1, 2, 3};
  CHECK(gamut_writer_begin_mesh(w, "wing", t, 2, 1, nullptr, nullptr, 0, nullptr, nullptr, 0, &e) == 0);
  CHECK(gamut_writer_shape(w, 3, 2, GAMUT_FLOAT64, points, nullptr, 1, &type, starts, 3, joined, nullptr, &e) == 0);
  CHECK(gamut_writer_end(w, &e) == 0);
  CHECK(gamut_writer_finish(w, &e) != 0);                                                    // its owner does
  gamut_writer_free(w);
  gamut_tree_free(t);
  CHECK(gamut_study_of(nullptr, built, "built", &s, &e) == 0);
  CHECK(gamut_study_mesh(s, "wing", GAMUT_MESH_OF_ALL, 0, 3, 2, 1, 3, nullptr, nullptr, nullptr, offsets, corners, nullptr, &e) == 0 &&
        corners[0] == 0 && corners[2] == 2);
  gamut_study_close(s);
  gamut_exchange_release(built);
}

}  // namespace

int main() {
  gamut::set_marking_notice(nullptr);
  const std::filesystem::path folder = std::filesystem::temp_directory_path() / ("gamut_study_tests_" + std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id()) ^ static_cast<size_t>(std::chrono::steady_clock::now().time_since_epoch().count())));
  std::filesystem::create_directories(folder);
  std::filesystem::current_path(folder);
  for (const char* format : {"gamut/1", "gamut/2"}) {
    test_runs(format);
    test_given_up(format);
  }
  test_ids_and_shapes();
  test_columns();
  test_c();
  std::filesystem::current_path(folder.parent_path());
  std::filesystem::remove_all(folder);
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
