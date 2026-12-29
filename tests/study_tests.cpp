// Tests of gamut/study.hpp and of the C interface under it (gamut/study.h), linked
// to the shared library as a program using them is.  What is written is read back
// in both formats, and what cannot be stored or answered is refused.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <locale>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

// As <windows.h> defines them unless told not to, after the headers of the standard library,
// which do without them.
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

void declare(gamut::NewStudy& s, const std::string& mesh, const char* varies) {
  s.set("source", "study tests");
  s.set("title", "Wing");
  s.input("angle", {{"units", "degree"}, {"role", "condition"}, {"lower", 0.0}, {"upper", 9.0}});
  s.input("count", {{"units", "1"}, {"role", "design"}, {"dtype", "int64"}});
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
    declare(s, mesh, "points");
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
  CHECK(high.relation && high.relation->of == "cl" && high.relation->statistic == "quantile" && high.relation->q == 0.95 &&
        high.relation->method == "m" && high.role == "result");
  CHECK(p.at == "cell" && p.mesh == mesh && !p.relation && !p.length);
  CHECK(g.varies == "points" && g.n_points == 4 && g.n_cells == 2 && g.dimensions == 3 && !g.has_reference);
  CHECK(s.describe("velocity").components == (Texts{"velocity_x", "velocity_y"}) && s.describe("velocity_y").component == "y");
  CHECK(s.describe("status").categories == Texts{"converged"} && s.describe().title == "Wing");
  const gamut::Info file = s.describe();
  CHECK(file.kind == "study" && file.format == format && file.n_rows == 4 && file.source == "study tests" && file.name.empty());
  CHECK((file.revision == 1) == (format == "gamut/2") && !file.parent_revision && !file.model && !file.file_id.empty());
  CHECK(std::get<std::string>(s.notes().at("solver")) == "a" && s.notes().size() == 1);
  for (const char* kind : {"results", "other", "labels", "constants", "mesh_labels", "axes", "vectors", "correspondences"}) {
    const Texts names = kind == std::string("results") ? Texts{"cl", "cl_high", "pressure", "velocity_x", "velocity_y"}
                       : kind == std::string("labels")    ? Texts{"status"}
                       : kind == std::string("constants") ? Texts{"area"}
                       : kind == std::string("vectors")   ? Texts{"velocity"}
                                                          : Texts{};
    Texts held = s.names(kind);
    std::sort(held.begin(), held.end());
    CHECK(held == names);
  }
  CHECK(refused("quantities", [&] { s.names("quantities"); }));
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
    s.input("a", {{"units", "1"}, {"role", "design"}});
    s.add_run({{"a", 1.0}});
  }
  CHECK(std::filesystem::exists(path) == (format == "gamut/1"));
  if (format == "gamut/1") CHECK(gamut::open_study(path).values("a").values == Reals{1});
  CHECK(refused("format", [&] { gamut::create_study("x.gamut", "gamut/3"); }));
  CHECK(refused("\"unit\" is none of", [&] { gamut::create_study("x.gamut", format).input("a", {{"unit", "1"}, {"role", "design"}}); }));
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

// The reasons of one name, in words.
Texts why(const gamut::OpenStudy& s, const std::string& name, const gamut::At& at = {}) {
  Texts out;
  for (const uint8_t code : s.reasons(name, at)) out.push_back(gamut::reason_word(code));
  return out;
}

// What the notices say while f runs.
template <class F>
Texts noticed(F f) {
  Texts said;
  gamut::set_marking_notice([&](const std::string&, const std::string& text) { said.push_back(text); });
  f();
  gamut::set_marking_notice(nullptr);
  return said;
}

// NaN in what a run gives, with and without a reason.
void test_missing_values() {
  const std::string path = fresh("missing.gamut");
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const auto declared = [](const std::string& where) {
    gamut::NewStudy s = gamut::create_study(fresh(where), "gamut/2");
    s.input("a", {{"units", "1"}, {"role", "design"}});
    s.result("cl", "1");
    s.result("cp", {{"units", "1"}, {"at", "node"}});
    s.result("u", {{"units", "m s-1"}, {"at", "node"}, {"vector", {"x", "y"}}});
    s.mesh("wing", "m");
    return s;
  };
  gamut::Mesh m = wing(0, 0);
  m.point_data.clear();
  m.cell_data.clear();
  const Reals cp{0, nan, 2, nan};
  const gamut::Array<double> u{{4, 2}, {0, 1, 2, 3, 4, nan, 6, 7}};
  const gamut::Run run{{"a", 1.0}, {"cl", nan}, {"cp", cp}, {"u", u}};

  gamut::NewStudy s = declared(path);
  const Texts said = noticed([&] {
    s.add_run(run, m);
    s.add_run({{"a", 2.0}, {"cl", 1.0}, {"cp", nan}, {"u", u}});
    s.close();
  });
  CHECK(said.size() == 1 && s.remarks().empty());
  CHECK(said.at(0).find("9 values of cl, cp and u are NaN without a reason, first in run 0") != std::string::npos);
  const std::string x = "unspecified", f = "failed", none;
  CHECK(why(gamut::open_study(path), "cp") == (Texts{none, x, none, x, x, x, x, x}));

  s = declared(path);
  CHECK(noticed([&] {
    s.add_run(run, m, {}, {{"cl", "not applicable"}, {"cp", {"", "failed", "", "withheld"}}, {"u", "not observed"}});
    s.add_run(run, gamut::RunIds{}, {{"cl", f}, {"cp", {0, GAMUT_EXCHANGE_FAILED, 0, GAMUT_EXCHANGE_NOT_APPLICABLE}},
                       {"u", gamut::Array<std::string>{{4, 2}, {"", "", "", "", "", "failed", "", ""}}}});
    m.point_data["cp"] = cp;
    s.add_run({{"a", 1.0}, {"cl", 2.0}, {"u", u}}, {{"wing", m}}, {}, {{"cp", f}, {"u", gamut::Array<uint8_t>{{4, 2}, {0, 0, 0, 0, 0, 3, 0, 0}}}});
    m.point_data.clear();
    s.close();
  }).empty());
  {                                                   // closed again, since Windows removes no file that is open
  const gamut::OpenStudy r = gamut::open_study(path);
  CHECK(why(r, "cl") == (Texts{"not applicable", f, none}) && r.reasons("cl")[0] == GAMUT_EXCHANGE_NOT_APPLICABLE);
  CHECK(why(r, "cp") == (Texts{none, f, none, "withheld", none, f, none, "not applicable", none, f, none, f}));
  CHECK(why(r, "u", gamut::row(0)) == (Texts{none, none, none, none, none, "not observed", none, none}));
  CHECK(why(r, "u", gamut::row(1))[5] == f && why(r, "u", gamut::row(2))[5] == "withheld");
  CHECK(std::isnan(r.values("cp", gamut::row(0).node(1))[0]) && r.values("cp", gamut::row(0).node(2))[0] == 2);
  }

  s = declared(path);
  const auto wrong = [&](const std::string& words, const gamut::Named<gamut::Reasons>& reasons) {
    CHECK(refused(words, [&] { s.add_run(run, m, {}, reasons); }));
  };
  wrong("its reasons have none there", {{"cp", {"", "", "", "failed"}}});
  wrong("A missing value is NaN", {{"cp", {"failed", "failed", "", "failed"}}});
  wrong("its reasons are an array of 3 numbers and its values an array of 4 numbers", {{"cp", {"", "failed", ""}}});
  wrong("its reasons are an array of 2 x 4 and its values an array of 4 x 2", {{"u", gamut::Array<uint8_t>{{2, 4}, std::vector<uint8_t>(8)}}});
  wrong("does not hold", {{"u", gamut::Array<uint8_t>{{4, 2}, {0}}}});
  wrong("not \"lost\"", {{"cp", "lost"}});
  wrong("a is an input", {{"a", "failed"}});
  wrong("cq has reasons and is no declared result", {{"cq", "failed"}});
  CHECK(refused("the reason \"lost\" is none of \"\", \"not observed\"", [] { gamut::Reasons({"", "lost"}); }));
  CHECK(refused("cp is given twice", [&] { s.add_run(run, m, {}, {{"cp", "failed"}, {"cp", "withheld"}}); }));
  CHECK(refused("a holds NaN, and an input is a number", [&] { s.add_run({{"a", nan}, {"cl", 1.0}, {"cp", cp}, {"u", u}}, m); }));
  s.add_run(run, m, {}, {{"cl", "failed"}, {"cp", "failed"}, {"u", "failed"}});
  s.close();
  gamut::NewStudy one = gamut::create_study("x.gamut");
  one.result("cl", "1");
  CHECK(refused("gamut/1 has no place for why a value is missing", [&] { one.add_run({{"cl", nan}}, {}, {{"cl", "failed"}}); }));

  // By column.
  gamut::NewStudy c = gamut::create_study(fresh(path), "gamut/2");
  c.n_rows(2);
  c.axis("k", {{"length", 2}});
  const gamut::Entries on{{"units", "1"}, {"axes", {"k"}}, {"role", "result"}};
  const gamut::Array<double> two{{2, 2}, {0, nan, nan, nan}};
  const auto parts = [&](bool codes) {
    return [&, codes, k = size_t(0)](gamut::Array<double>& part, std::vector<uint8_t>& reasons) mutable {
      if (k == 2) return false;
      part = {{2}, {two.values[2 * k], two.values[2 * k + 1]}};
      if (codes && k == 1) reasons = {GAMUT_EXCHANGE_WITHHELD, GAMUT_EXCHANGE_NOT_OBSERVED};
      ++k;
      return true;
    };
  };
  CHECK(noticed([&] { c.add_quantity("b", on, two); }).empty());        // close says it of all
  CHECK(noticed([&] {
    c.add_quantity("c", on, two, "failed");
    c.add_quantity("d", on, two, gamut::Array<std::string>{{2, 2}, {"", "failed", "withheld", "not applicable"}});
    c.add_quantity<double>("e", on, parts(true), "failed");
    CHECK(refused("not \"lost\"", [&] { c.add_quantity("f", on, two, "lost"); }));
    CHECK(refused("its reasons have none there", [&] { c.add_quantity("f", on, two, {0, 0, GAMUT_EXCHANGE_FAILED, 0}); }));
    CHECK(refused("in their shape", [&] { c.add_quantity("f", on, two, gamut::Array<uint8_t>{{1, 4}, {0, 2, 2, 2}}); }));
    CHECK(refused("a reason for each value", [&] { c.add_quantity("f", on, two, {0, GAMUT_EXCHANGE_FAILED}); }));
    CHECK(refused("an input is a number", [&] { c.add_quantity("f", {{"units", "1"}, {"role", "design"}}, Reals{1, nan}); }));
    c.add_quantity("f", {{"units", "1"}}, Reals{1, nan}, "not applicable");
  }).empty());
  const Texts column = noticed([&] { c.close(); });
  CHECK(column.size() == 1 && column[0].find("3 values of b are NaN without a reason, and stored") != std::string::npos);
  const gamut::OpenStudy q = gamut::open_study(path);
  CHECK(why(q, "b") == (Texts{none, x, x, x}) && why(q, "c") == (Texts{none, f, f, f}) && why(q, "f") == (Texts{none, "not applicable"}));
  CHECK(why(q, "d") == (Texts{none, f, "withheld", "not applicable"}) && why(q, "e") == (Texts{none, f, "withheld", "not observed"}));
}

// A mesh of its own in every run, or why there is none.
void test_runs_without_a_mesh() {
  const std::string path = fresh("failed.gamut");
  const auto declared = [](const std::string& where, const char* varies) {
    gamut::NewStudy s = gamut::create_study(fresh(where), "gamut/2");
    s.result("mass", "kg");
    s.result("pressure", {{"units", "Pa"}, {"mesh", "part"}, {"at", "cell"}});
    s.mesh("part", varies == nullptr ? gamut::Entries("m") : gamut::Entries{{"units", "m"}, {"varies", varies}});
    return s;
  };
  const auto solved = [](double p) {
    gamut::Mesh m = wing(0, p);
    m.point_data.clear();
    return m;
  };
  gamut::NewStudy s = declared(path, "mesh");
  const std::string withheld = "withheld";
  CHECK(s.add_run({{"mass", "failed"}}, "failed", {10, {{"", 1}}}) == 10);     // nothing is known of the mesh yet
  CHECK(s.add_run({{"mass", 2.0}}, solved(5), {11, {{"", 2}}}) == 11);
  CHECK(s.add_run({{"mass", 3.0}}, {{"part", "not observed"}}, {12, {{"part", 3}}}) == 12);
  CHECK(s.add_run({{"mass", 4.0}}, {{"part", withheld}}, {13, {{"part", 4}}}) == 13);
  CHECK(s.add_run({{"mass", "failed"}}, "failed", {14, {{"", 1}}}) == 14);
  const gamut::Run run{{"mass", 1.0}};
  CHECK(refused("not \"meshing failed\"", [&] { s.add_run(run, "meshing failed", {15, {{"", 5}}}); }));
  CHECK(refused("the shape 1 has points in this run, and is \"failed\"", [&] { s.add_run(run, solved(0), {15, {{"", 1}}}); }));
  CHECK(refused("pressure is given, and the run has no part", [&] {
    s.add_run({{"mass", 1.0}, {"pressure", Reals{1, 2}}}, "failed", {15, {{"", 5}}});
  }));
  CHECK(refused("has no points", [&] { s.add_run(run, "", {15, {{"", 5}}}); }));
  CHECK(refused("give one of the two", [&] {
    gamut::Mesh both = solved(0);
    both.missing = "failed";
    s.add_run(run, both, {15, {{"", 5}}});
  }));
  CHECK(refused("NULL", [&] { s.add_run(run, static_cast<const char*>(nullptr)); }));
  s.close();
  {
  const gamut::OpenStudy r = gamut::open_study(path);
  CHECK(why(r, "part") == (Texts{"failed", "", "not observed", "withheld", "failed"}) && r.describe("part").n_shapes == 4);
  CHECK(r.reasons("part", gamut::row(2)).shape.empty() && r.reasons("part", gamut::row_id(12))[0] == GAMUT_EXCHANGE_NOT_OBSERVED);
  CHECK(r.values("pressure", gamut::row(0)).shape == Ints{0} && r.values("pressure", gamut::row(1)).values == (Reals{5, 6}));
  CHECK(r.mesh("part", gamut::row(1)).missing.empty());
  CHECK(refused("row 0 (ID 10) has no part, for the reason \"failed\"", [&] { r.mesh("part", gamut::row(0)); }));
  }

  CHECK(refused("the same in every run", [&] { declared("x.gamut", nullptr).add_run(run, "failed"); }));
  CHECK(refused("Declare varies as \"mesh\"", [&] { declared("x.gamut", "points").add_run(run, "failed"); }));
  gamut::NewStudy one = gamut::create_study("x.gamut");
  one.mesh("mesh", {{"units", "m"}, {"varies", "mesh"}});
  CHECK(refused("gamut/1 has no place for a run without a mesh", [&] { one.add_run({}, "failed"); }));

  // By column, in a list or as they are made, also of points with two coordinates.
  gamut::Mesh flat = solved(0);
  flat.dimensions = 2;
  flat.points = {0, 0, 1, 0, 0, 1, 1, 1};
  flat.cell_data.clear();
  const gamut::Entries varies{{"units", "m"}, {"varies", "mesh"}};
  for (const bool made : {false, true}) {
    gamut::NewStudy c = gamut::create_study(fresh(path), "gamut/2");
    c.n_rows(4);
    if (made) {
      c.add_mesh("part", 4, [&](int64_t k) -> gamut::Mesh {
        if (k == 1) return flat;
        return k == 0 ? "failed" : "withheld";
      }, varies, {}, {{0, 4, 0, 0}, {0, 2, 0, 0}, 6});
    } else {
      c.add_mesh("part", {"failed", flat, "withheld", withheld}, varies);
    }
    c.close();
    const gamut::OpenStudy q = gamut::open_study(path);
    CHECK(why(q, "part") == (Texts{"failed", "", "withheld", "withheld"}) && q.mesh("part", gamut::row(1)).points == flat.points);
    CHECK(q.describe("part").dimensions == 2);
  }
  gamut::NewStudy c = gamut::create_study(fresh(path), "gamut/2");
  c.n_rows(2);
  CHECK(refused("all its shapes have the same points", [&] { c.add_mesh("part", "failed", "m"); }));
  CHECK(refused("have the same points", [&] { c.add_mesh("part", {"failed", flat}, {{"units", "m"}, {"varies", "points"}}); }));
  CHECK(refused("not \"lost\"", [&] { c.add_mesh("part", {flat, "lost"}, varies); }));
  c.add_mesh("part", {"failed", "failed"}, varies);
  c.close();
  CHECK(why(gamut::open_study(path), "part") == (Texts{"failed", "failed"}) && gamut::open_study(path).describe("part").dimensions == 3);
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
  CHECK(refused("infinity in row 1", [&] { s.add_quantity("x", {{"units", "1"}}, Reals{1, HUGE_VAL, 3}); }));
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
  CHECK(gamut_writer_shape(w, "m", 3, 2, GAMUT_FLOAT64, points, nullptr, 1, &type, starts, 3, joined, nullptr, &e) == 0);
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

// Every other name of a list in braces, which a std::map would drop.
void test_given_twice(const std::string& format) {
  gamut::NewStudy s = gamut::create_study(fresh("twice.gamut"), format);
  const std::string mesh = format == "gamut/1" ? "mesh" : "wing";
  CHECK(refused("units is given twice", [&] { s.input("a", {{"units", "1"}, {"units", "m"}}); }));
  s.input("a", {{"units", "1"}, {"role", "design"}});
  s.mesh(mesh, {{"units", "m"}, {"varies", "points"}});
  CHECK(refused("a is given twice", [&] { s.add_run({{"a", 1.0}, {"a", 2.0}}, wing(0, 0)); }));
  CHECK(refused("is given twice", [&] { s.add_run({{"a", 1.0}}, {{mesh, wing(0, 0)}, {mesh, wing(1, 0)}}); }));
  CHECK(refused("is given twice", [&] { s.add_run({{"a", 1.0}}, {{mesh, wing(0, 0)}, {"", wing(1, 0)}}); }));
  CHECK(refused("is given twice", [&] { s.add_run({{"a", 1.0}}, wing(0, 0), {{}, {{"", 7}, {"", 8}}}); }));
  CHECK(refused("p is given twice", [&] {
    gamut::Mesh m = wing(0, 0);
    m.point_data = {{"p", Reals(4)}, {"p", Reals(4)}};
  }));
  // A map of the caller's own is taken as it is.
  const std::map<std::string, gamut::Mesh> own{{mesh, wing(0, 0)}};
  CHECK(s.add_run({{"a", 1.0}}, own) == 0);
  s.close();
}

void test_declarations(const std::string& format) {
  // What the declarations say together is checked before the first run.
  gamut::NewStudy wrong = gamut::create_study("x.gamut", format);
  wrong.result("cl_std", {{"units", "1"}, {"of", "cl"}, {"statistic", "std"}});
  CHECK(refused("cl", [&] { wrong.start(); }));

  const std::string path = fresh("constants.gamut");
  gamut::NewStudy s = gamut::create_study(path, format);
  CHECK(refused("a: say its role: \"design\" for what is built", [&] { s.input("a", "1"); }));
  s.input("a", {{"units", "1"}, {"role", "design"}});
  const gamut::Entries words{{"units", "m"}, {"long_name", "Chord"}, {"description", "at the root"}};
  const bool named = format == "gamut/2";
  if (!named) CHECK(refused("no place for a long_name", [&] { s.constant("chord", 0.1f, words); }));
  s.constant("chord", 0.1f, named ? words : "m");
  s.constant("span", 0.1f, {{"units", "m"}, {"dtype", "float64"}});
  s.constant("area", 0.1, "m2");
  s.constant("blades", 3, "1");            // a number as any other: float64 unless asked
  s.constant("seed", 7, {{"units", "1"}, {"dtype", "int64"}});
  CHECK(refused("given twice", [&] { s.constant("x", 1.0, {{"units", "1"}, {"value", 2.0}}); }));
  CHECK(refused("above", [&] { s.constant("x", std::numeric_limits<uint64_t>::max(), "1"); }));
  s.note("solver", "a");
  s.note("cells", 4000000000u);
  s.note("cfl", 0.5);
  s.start();
  s.start();
  CHECK(refused("b", [&] { s.input("b", {{"units", "1"}, {"role", "design"}}); }));
  s.add_run({{"a", static_cast<short>(1)}});
  CHECK(refused("NULL", [&] { s.add_run({{"a", static_cast<const char*>(nullptr)}}); }));
  CHECK(refused("NULL", [&] { gamut::Entry(static_cast<const char*>(nullptr)); }));
  s.close();
  const gamut::OpenStudy r = gamut::open_study(path);
  CHECK(r.data("chord").values.index() == 1 && r.values<float>("chord")[0] == 0.1f && r.describe("chord").dtype == "float32");
  if (named) CHECK(r.describe("chord").long_name == "Chord" && r.describe("chord").description == "at the root");
  CHECK(r.values("span")[0] == double(0.1f) && r.describe("span").dtype == "float64" && r.values("area")[0] == 0.1);
  CHECK(r.values("blades")[0] == 3 && r.values<int64_t>("seed")[0] == 7);
  const auto notes = r.notes();
  CHECK(std::get<std::string>(notes.at("solver")) == "a" && std::get<int64_t>(notes.at("cells")) == 4000000000 &&
        std::get<double>(notes.at("cfl")) == 0.5);
}

void test_opening() {
  gamut::exchange::Options all;
  all.check = "all";
  all.memory = int64_t(1) << 28;
  for (const std::string format : {"gamut/1", "gamut/2"}) {
    const std::string path = fresh("opening.gamut");
    gamut::NewStudy s = gamut::create_study(path, format);
    if (format == "gamut/2") {
      s.set("file_id", "cone");
      s.set("revision", "2");
      s.set("parent_revision", "1");
    }
    s.input("a", {{"units", "1"}, {"role", "design"}});
    s.add_run({{"a", 1.0}});
    s.close();
    if (format == "gamut/1") {
      CHECK(refused("gamut/2", [&] { gamut::open_study(path, all); }));
      continue;
    }
    CHECK(gamut::open_study(path, all).values("a").values == Reals{1});
    gamut::exchange::Options some;
    some.check = "some";
    CHECK(refused("check", [&] { gamut::open_study(path, some); }));
    const gamut::OpenStudy r = gamut::open_study(path);
    CHECK(r.describe().file_id == "cone" && r.describe().revision == 2 && r.describe().parent_revision == 1);
    CHECK(r.summary().find("cone revision 2") != std::string::npos);
    // A damaged file is refused as what it is, not as no gamut/1.
    std::ifstream in(path, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), {});
    std::ofstream("cut.gamut", std::ios::binary) << bytes.substr(0, bytes.size() / 2);
    CHECK(refused("cut.gamut", [&] { gamut::open_study("cut.gamut"); }));
    CHECK(refused("create_revision", [&] { gamut::add_to_study(path); }));
  }
  CHECK(refused("nowhere.gamut", [&] { gamut::open_study("nowhere.gamut"); }));
  CHECK(refused("nowhere.gamut", [&] { gamut::add_to_study("nowhere.gamut"); }));
}

// One shape for the runs of each member of a group.
void test_shapes_of_a_group(const std::string& format) {
  const bool one = format == "gamut/1";
  for (const std::string varies : {"points", "mesh"}) {
    const std::string path = fresh("family.gamut");
    const auto shape = [&](const std::string& member) {
      gamut::Mesh m = wing(member[0] - 'a', 0);
      m.point_data.clear();
      m.cell_data.clear();
      if (varies == "mesh" && member == "b") {
        m.points.resize(9);
        m.celltypes = {5};
        m.cell_offsets = {0, 3};
        m.cell_connectivity = {0, 1, 2};
      }
      return m;
    };
    const auto run = [&](const std::string& member, double alpha) {
      return gamut::Run{{"alpha", alpha}, {"member", member},
                        {"cp", Reals(static_cast<size_t>(shape(member).n_points()), alpha)}};
    };
    gamut::NewStudy s = gamut::create_study(path, format);
    s.input("alpha", {{"units", "degree"}, {"role", "condition"}});
    s.result("cp", {{"units", "1"}, {"at", "node"}});
    s.label("member", {{"role", "group"}});
    s.mesh("mesh", {{"units", "m"}, {"varies", varies}, {"group", "member"}});
    std::string order = "baba";
    for (const char c : order) s.add_run(run({c}, 1), shape({c}));
    gamut::Mesh other = shape("a");
    other.points[0] = 1e-9;
    CHECK(refused(one ? "one geometry" : "one shape", [&] { s.add_run(run("a", 2), other); }));
    CHECK(refused("give the mesh of its member with every run", [&] { s.add_run(run("a", 2)); }));
    CHECK(refused("the label member says which shape each run has", [&] { s.add_run(run("a", 2), shape("a"), {{}, {{"", 0}}}); }));
    s.close();
    if (one) {
      gamut::NewStudy more = gamut::add_to_study(path);
      more.add_run(run("b", 2), shape("b"));
      more.add_run(run("c", 2), shape("c"));                  // a new member brings its shape
      CHECK(refused("already has other geometry", [&] { more.add_run(run("a", 2), other); }));
      more.close();
      order += "bc";
    }
    const gamut::OpenStudy r = gamut::open_study(path);
    CHECK(r.describe("mesh").group == "member" && r.describe("mesh").n_shapes == (one ? 3 : 2));
    for (size_t k = 0; k < order.size(); ++k) {
      const gamut::Mesh got = r.mesh("mesh", gamut::row(static_cast<int64_t>(k))), want = shape({order[k]});
      CHECK(got.points == want.points && got.cell_connectivity == want.cell_connectivity);
    }
    CHECK(gamut::validate(path).ok);
  }
}

// The notes of a file that joins two studies.
void test_notes_of_a_joined_file() {
  namespace ex = gamut::exchange;
  using Notes = std::map<std::string, ex::Note>;
  const auto study = [](const std::string& path, const Ints& ids, const Notes& notes, const std::string& from = "") {
    gamut::NewStudy s = gamut::create_study(fresh(path), "gamut/2");
    for (const auto& [key, value] : notes) std::visit([&, &k = key](const auto& v) { s.note(k, v); }, value);
    if (!from.empty()) s.set("computed_from_version_id", from);
    s.row_ids(ids);
    const Reals x(ids.begin(), ids.end());
    s.add_quantity("a", {{"units", "1"}, {"role", "design"}}, x);
    if (!from.empty()) s.add_quantity("y", {{"units", "N"}, {"role", "result"}}, x);
    s.close();
    return ex::open(path);
  };
  const auto base = study("base.gamut", {0, 1}, {{"solver", "v1"}, {"tolerance", 0.5}, {"cores", int64_t(8)}});
  const auto more = study("more.gamut", {2, 3}, {{"solver", "v2"}, {"tolerance", 0.5}});
  CHECK(refused("of the file that is added says \"v2\", and that of the study \"v1\"", [&] {
    base.create_revision(more, 2, fresh("joined.gamut"));
  }));
  ex::Options options;
  options.notes = {{"checked_by", "L"}};
  CHECK(refused("says \"v2\"", [&] { base.create_revision(more, 2, "joined.gamut", options); }));
  options.notes = {{"solver", "v2 from run 2"}, {"checked_by", "L"}, {"cores", int64_t(16)}, {"cfl", 0.25}};
  const Texts said = noticed([&] { CHECK(base.create_revision(more, 2, "joined.gamut", options).first == 2); });
  CHECK(std::any_of(said.begin(), said.end(), [](const std::string& x) { return x.find("is now \"v2 from run 2\"") != std::string::npos; }));
  CHECK(ex::open("joined.gamut").notes() ==
        (Notes{{"solver", "v2 from run 2"}, {"tolerance", 0.5}, {"cores", int64_t(16)}, {"checked_by", "L"}, {"cfl", 0.25}}));

  const auto late = study("late.gamut", {1, 0}, {{"solver", "C"}}, gamut::open_study("base.gamut").describe().version_id);
  options.notes = {{"solver", "v1, loads by C"}};
  CHECK(refused("says \"C\"", [&] { base.add_results(late, 2, fresh("loads.gamut")); }));
  base.add_results(late, 2, "loads.gamut", false, 0, {}, options);
  CHECK(ex::open("loads.gamut").notes().at("solver") == ex::Note("v1, loads by C"));
  CHECK(gamut::open_study("loads.gamut").values("y").values == (Reals{0, 1}));
  options.notes = {{std::string("a\0b", 3), "x"}};
  CHECK(refused("NUL", [&] { base.create_revision(more, 2, "no.gamut", options); }));
  options.notes = {{"solver", "x"}};
  CHECK(refused("an option of a call that joins two studies", [&] { base.create("no.gamut", options); }));
}

// The units of a mesh from a study go with it.
void test_units() {
  const std::string path = fresh("mm.gamut");
  gamut::NewStudy s = gamut::create_study(path, "gamut/2");
  s.result("cl", "1");
  s.mesh("wing", "mm");
  s.add_run({{"cl", 1.0}}, wing(0, 0));
  s.close();
  const gamut::Mesh in_mm = gamut::open_study(path).mesh("wing");
  for (const std::string format : {"gamut/1", "gamut/2"}) {
    gamut::NewStudy in_m = gamut::create_study(fresh("m.gamut"), format);
    in_m.result("cl", "1");
    in_m.mesh("mesh", "m");
    CHECK(refused("its points are in mm, and it is declared in m", [&] { in_m.add_run({{"cl", 1.0}}, in_mm); }));
    in_m.add_run({{"cl", 1.0}}, wing(0, 0));
    in_m.close();
  }
  gamut::NewStudy columns = gamut::create_study("x.gamut", "gamut/2");
  columns.n_rows(1);
  CHECK(refused("in mm", [&] { columns.add_mesh("wing", in_mm, "m"); }));
  CHECK(refused("in mm", [&] { columns.add_mesh("wing", std::vector<gamut::Mesh>{in_mm}, {{"units", "m"}, {"varies", "mesh"}}); }));
  columns.add_mesh("wing", in_mm, "mm");
  columns.close();
  std::filesystem::remove("x.gamut");
}

// A run that is refused here, before the core sees it whole, does not hold up the
// study, whose file can be finished after it.
void test_refused_runs(const std::string& format) {
  const std::string path = fresh("refused.gamut");
  gamut::NewStudy s = gamut::create_study(path, format);
  s.result("cl", "1");
  s.result("pressure", {{"units", "Pa"}, {"at", "cell"}});
  s.mesh("mesh", "m");
  s.mesh_label("zone", {{"at", "cell"}, {"categories", {"in", "out"}}});
  const auto good = [] {
    gamut::Mesh m = wing(0, 3);
    m.point_data.clear();
    m.cell_data["zone"] = Texts{"in", "out"};
    return m;
  };
  const auto bad = [&](const std::string& words, const std::function<void(gamut::Mesh&)>& change) {
    gamut::Mesh m = good();
    change(m);
    CHECK(refused(words, [&] { s.add_run({{"cl", 1.0}}, m); }));
  };
  for (int k = 0; k < 2; ++k) {
    bad("cell_offsets", [](gamut::Mesh& m) { m.cell_offsets.pop_back(); });
    bad("ID for every point", [](gamut::Mesh& m) { m.point_ids = {1}; });
    bad("ID for every cell", [](gamut::Mesh& m) { m.cell_ids = {1}; });
    bad("n_points x dimensions", [](gamut::Mesh& m) { m.points.pop_back(); });
    bad("n_points x dimensions", [](gamut::Mesh& m) { m.dimensions = 0; });
    bad("mesh", [](gamut::Mesh& m) { m.cell_connectivity.back() = 4; });
    bad("mesh", [](gamut::Mesh& m) { m.cell_offsets.back() = 60; });
    bad("shape", [](gamut::Mesh& m) { m.cell_data["pressure"] = gamut::Array<double>{{2}, {1}}; });
    bad("shape", [](gamut::Mesh& m) { m.cell_data["pressure"] = gamut::Array<double>{{-1, -2}, {1, 2}}; });
    bad("shape", [](gamut::Mesh& m) { m.cell_data["zone"] = gamut::Data{Ints{3}, Texts{"in", "out"}}; });
    bad(k == 0 ? "sky" : "zone", [](gamut::Mesh& m) { m.cell_data["zone"] = Texts{"in", "sky"}; });
    CHECK(refused("shape", [&] { s.add_run({{"cl", gamut::Data{Ints{2}, Reals{1}}}}, good()); }));
    CHECK(refused("NUL", [&] { s.add_run({{std::string("cl\0x", 4), 1.0}}, good()); }));
    CHECK(refused("one category", [&] { s.add_run({{"cl", Texts{"failed", "failed"}}}, good()); }));
    CHECK(refused("tail", [&] { s.add_run({{"cl", 1.0}}, good(), {{}, {{"tail", 1}}}); }));
    s.add_run({{"cl", 1.0 + k}}, good());
  }
  s.close();
  const gamut::OpenStudy r = gamut::open_study(path);
  CHECK(r.values("cl").values == (Reals{1, 2}) && r.values("pressure").values == (Reals{3, 4, 3, 4}));
  CHECK(r.values<std::string>("zone").values == (Texts{"in", "out"}) && r.names("mesh_labels") == Texts{"zone"});
}

// The runs of `which`, on a mesh that varies as said.
void add_runs(gamut::NewStudy& s, const char* varies, const std::vector<int>& which) {
  for (const int k : which) {
    gamut::Mesh m = wing(varies == nullptr ? 0 : k, k);
    m.point_data["velocity"] = gamut::Array<double>{{4, 2}, Reals(8, k)};
    if (varies != nullptr && varies == std::string("mesh") && k % 2 == 1) {
      m.celltypes.pop_back();
      m.cell_offsets.pop_back();
      m.cell_connectivity.resize(3);
      m.cell_data["pressure"] = Reals{double(k)};
    }
    s.add_run({{"angle", double(k)}, {"count", k}, {"cl", k == 3 ? gamut::RunValue("unspecified") : gamut::RunValue(0.5 * k)},
               {"cl_high", 1.0}, {"status", k < 2 ? "converged" : "stalled"}}, m);
  }
}

void test_adding_runs() {
  for (const char* varies : {static_cast<const char*>(nullptr), "points", "mesh"}) {
    const std::string path = fresh("grown.gamut"), whole = fresh("whole.gamut");
    {
      gamut::NewStudy s = gamut::create_study(path);
      declare(s, "mesh", varies);
      add_runs(s, varies, {0, 1});
      s.close();
    }
    gamut::NewStudy more = gamut::add_to_study(path);
    CHECK(refused("", [&] { more.input("late", {{"units", "1"}, {"role", "design"}}); }));
    add_runs(more, varies, {2});
    CHECK(refused("run 3", [&] { more.add_run({{"angle", 1.0}}); }));
    if (varies == nullptr) {
      CHECK(refused("moved", [&] { more.add_run({{"angle", 1.0}, {"count", 1}, {"cl", 1.0}, {"cl_high", 1.0}, {"status", "converged"}}, wing(1, 0)); }));
      // The mesh is there.
      more.add_run({{"angle", 3.0}, {"count", 3}, {"cl", "unspecified"}, {"cl_high", 1.0}, {"status", "stalled"},
                    {"pressure", Reals{3, 4}}, {"velocity", gamut::Array<double>{{4, 2}, Reals(8, 3)}}});
    } else {
      add_runs(more, varies, {3});
    }
    more.close();
    CHECK(refused("closed", [&] { more.add_run({}); }));
    {
      gamut::NewStudy s = gamut::create_study(whole);
      declare(s, "mesh", varies);
      add_runs(s, varies, {0, 1, 2, 3});
    }                                                  // not closed, and keeps its runs
    const gamut::OpenStudy a = gamut::open_study(path), b = gamut::open_study(whole);
    CHECK(a.n_rows() == 4 && b.n_rows() == 4 && a.values("angle").values == b.values("angle").values);
    CHECK(a.values<std::string>("status").values == (Texts{"converged", "converged", "stalled", "stalled"}));
    CHECK(std::isnan(a.values("cl")[3]) && a.describe("status").categories == b.describe("status").categories);
    for (int64_t k = 0; k < 4; ++k) {
      const gamut::Mesh x = a.mesh("", gamut::row(k)), y = b.mesh("", gamut::row(k));
      CHECK(x.points == y.points && x.celltypes == y.celltypes && x.cell_connectivity == y.cell_connectivity);
      CHECK(x.cell_data.at("pressure").as<double>().values == y.cell_data.at("pressure").as<double>().values);
      CHECK(x.point_data.at("velocity").as<double>().values == Reals(8, double(k)));
    }
    CHECK(gamut::validate(path).ok);
  }
}

void test_vectors_in_parts() {
  const std::string path = fresh("vectors.gamut");
  gamut::Mesh small = wing(1, 0);
  small.points.resize(9);
  small.celltypes.pop_back();
  small.cell_offsets.pop_back();
  small.cell_connectivity.resize(3);
  gamut::NewStudy s = gamut::create_study(path, "gamut/2");
  s.n_rows(2);
  s.add_mesh("own", {wing(0, 0), small}, {{"units", "m"}, {"varies", "mesh"}});
  s.add_mesh("same", wing(0, 0), "m");
  const auto parts = [](std::vector<gamut::Array<double>> all, uint8_t last) {
    return [all = std::move(all), last, k = size_t(0)](gamut::Array<double>& part, std::vector<uint8_t>& reasons) mutable {
      if (k == all.size()) return false;
      part = all[k++];
      if (k == all.size() && last != 0) {
        reasons.assign(part.size(), 0);
        reasons.back() = last;
        part.values.back() = std::numeric_limits<double>::quiet_NaN();
      }
      return true;
    };
  };
  const gamut::Array<double> four{{4, 2}, {0, 1, 2, 3, 4, 5, 6, 7}}, three{{3, 2}, {10, 11, 12, 13, 14, 15}};
  const gamut::Entries on_own{{"units", "m s-1"}, {"mesh", "own"}, {"vector", {"x", "y"}}, {"role", "result"}};
  CHECK(refused("4 x 2", [&] { s.add_quantity<double>("u", on_own, parts({three, four}, 0)); }));
  // What the caller's own function throws comes through, and the name is free again.
  bool thrown = false;
  try {
    s.add_quantity<double>("u", on_own, [&](gamut::Array<double>& part, std::vector<uint8_t>&) -> bool {
      if (part.size() == 0) throw std::range_error("no more");
      return true;
    });
  } catch (const std::range_error&) {
    thrown = true;
  }
  CHECK(thrown);
  // As does one from inside a mesh, or a call of the study in the middle of a part.
  CHECK(refused("mine", [&] {
    s.add_mesh("late", 2, [](int64_t k) { return k == 0 ? wing(0, 0) : throw gamut::Error("", "mine"); },
               {{"units", "m"}, {"varies", "points"}});
  }));
  CHECK(refused("u", [&] {
    s.add_quantity<double>("u", on_own, [&](gamut::Array<double>&, std::vector<uint8_t>&) -> bool {
      s.close();
      return true;
    });
  }));
  s.add_quantity<double>("u", on_own, parts({four, three}, GAMUT_EXCHANGE_FAILED));
  s.add_quantity<double>("v", {{"units", "m s-1"}, {"mesh", "same"}, {"vector", {"x", "y"}}},
                         parts({gamut::Array<double>{{1, 4, 2}, four.values}, four}, 0));
  s.close();
  gamut::exchange::Options all;
  all.check = "all";
  const gamut::OpenStudy r = gamut::open_study(path, all);
  CHECK(r.names("vectors") == (Texts{"u", "v"}) && r.names("meshes") == (Texts{"own", "same"}));
  CHECK(r.values("u", gamut::row(0)).values == four.values && r.values("u", gamut::row(1)).shape == (Ints{3, 2}));
  CHECK(r.values("u", gamut::row(1))[4] == 14 && r.reasons("u", gamut::row(1)).values.back() == GAMUT_EXCHANGE_FAILED);
  CHECK(r.values("v", gamut::row(1)).values == four.values);
}

void test_types_of_a_mesh() {
  const double tenth = 0.1;
  for (const char* dtype : {"float32", "float64"}) {
    const std::string path = fresh("points.gamut");
    gamut::NewStudy s = gamut::create_study(path);
    s.result("cl", "1");
    s.mesh("mesh", {{"units", "m"}, {"varies", "points"}, {"dtype", dtype}});
    s.add_run({{"cl", 1.0}}, wing(tenth, 0));
    s.close();
    const double want = dtype == std::string("float32") ? double(float(tenth)) : tenth;
    CHECK(gamut::open_study(path).mesh("", gamut::row(0)).points[2] == want);
  }
  CHECK(refused("float64", [&] {
    gamut::create_study("x.gamut", "gamut/2").mesh("wing", {{"units", "m"}, {"dtype", "float32"}});
  }));
}

// Threads that use one study while another closes it, and that add runs to one.
void test_threads() {
  for (const std::string format : {"gamut/1", "gamut/2"}) {
    const std::string path = fresh("threads.gamut");
    gamut::NewStudy s = gamut::create_study(path, format);
    s.input("a", {{"units", "1"}, {"role", "design"}});
    s.input("b", {{"units", "1"}, {"role", "design"}});
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
      threads.emplace_back([&, t] {
        for (int k = 0; k < 25; ++k) s.add_run({{"a", 100.0 * t + k}, {"b", 200.0 * t + 2 * k}});
      });
    }
    for (std::thread& t : threads) t.join();
    s.close();
    gamut::OpenStudy r = gamut::open_study(path);
    const Reals a = r.values("a").values, b = r.values("b").values;
    CHECK(a.size() == 100);
    for (size_t k = 0; k < a.size(); ++k) CHECK(b[k] == 2 * a[k]);

    std::atomic<int> reads{0}, ended{0};
    threads.clear();
    for (int t = 0; t < 4; ++t) {
      threads.emplace_back([&] {
        try {
          for (;;) {
            if (r.values("a").size() == 100) ++reads;
          }
        } catch (const gamut::Error& e) {
          if (std::string(e.what()).find("closed") != std::string::npos) ++ended;
        }
      });
    }
    while (reads < 20) std::this_thread::yield();
    r.close();
    for (std::thread& t : threads) t.join();
    CHECK(ended == 4 && r.handle() == nullptr);
    r.close();
  }
}

void test_moved() {
  static_assert(!std::is_copy_constructible_v<gamut::OpenStudy> && !std::is_copy_constructible_v<gamut::NewStudy>);
  static_assert(std::is_nothrow_move_constructible_v<gamut::OpenStudy> && std::is_nothrow_move_assignable_v<gamut::NewStudy>);
  const std::string path = fresh("moved.gamut"), other = fresh("other.gamut");
  gamut::NewStudy a = gamut::create_study(path, "gamut/2"), c = gamut::create_study(other);
  a.input("a", {{"units", "1"}, {"role", "design"}});
  gamut::NewStudy b = std::move(a);
  CHECK(refused("closed", [&] { a.add_run({{"a", 1.0}}); }));        // NOLINT: what was moved from is refused
  a.close();
  b.add_run({{"a", 1.0}});
  c.input("a", {{"units", "1"}, {"role", "design"}});
  c.add_run({{"a", 2.0}});
  b.close();
  b = std::move(c);
  b.add_run({{"a", 3.0}});
  b.close();
  gamut::OpenStudy r = gamut::open_study(path), q = gamut::open_study(other);
  r = std::move(q);
  CHECK(r.values("a").values == (Reals{2, 3}) && refused("closed", [&] { q.values("a"); }) && refused("closed", [&] { q.describe(); }));
  gamut::OpenStudy& self = r;
  r = std::move(self);
  CHECK(r.n_rows() == 2);
}

// What is said on stderr where nobody would hear of it otherwise.  This takes
// stderr away, so it comes last.
void test_said() {
  if (std::freopen("said.txt", "w", stderr) == nullptr) return;
  const auto add = [](const std::string& path, const std::string& format) {
    gamut::NewStudy s = gamut::create_study(fresh(path), format);
    s.input("a", {{"units", "1"}, {"role", "design"}});
    s.add_run({{"a", 1.0}});
    return s;
  };
  { const gamut::NewStudy s = add("lost.gamut", "gamut/2"); }
  { const gamut::NewStudy s = add("kept.gamut", "gamut/1"); }
  add("closed.gamut", "gamut/2").close();
  { gamut::NewStudy declared = gamut::create_study("empty.gamut", "gamut/2"); }
  {
    gamut::NewStudy s = add("moved_to.gamut", "gamut/2");
    s.move_to("lost_too.gamut");
    s = add("closed_too.gamut", "gamut/2");
    s.close();
  }
  {
    gamut::NewStudy s = gamut::create_study("lost_columns.gamut", "gamut/2");
    s.n_rows(1);
  }
  {
    // Its caller was told by close.
    gamut::NewStudy s = add("taken.gamut", "gamut/2");
    std::ofstream("taken.gamut") << "x";
    CHECK(refused("taken.gamut", [&] { s.close(); }));
  }
  {
    gamut::NewStudy s = gamut::create_study(fresh("missing.gamut"), "gamut/2");
    s.result("cl", "1");
    s.add_run({{"cl", std::numeric_limits<double>::quiet_NaN()}});
    s.close();
  }
  std::fflush(stderr);
  std::ifstream in("said.txt");
  const std::string said((std::istreambuf_iterator<char>(in)), {});
  const auto lines = std::count(said.begin(), said.end(), '\n');
  CHECK(lines == 4 && said.find("1 value of cl is NaN without a reason, in run 0") != std::string::npos);
  CHECK(said.find("lost.gamut was not written") != std::string::npos);
  CHECK(said.find("lost_too.gamut was not written") != std::string::npos);
  CHECK(said.find("lost_columns.gamut was not written") != std::string::npos);
  if (g_failures != 0) std::printf("on stderr:\n%s", said.c_str());
}

}  // namespace

// What a test let through ends the program with its words, which some systems would not print.
const char* g_test = "";
#define RUN(test) (g_test = #test, test)

int run_all();

int main() {
  try {
    return run_all();
  } catch (const std::exception& e) {
    std::printf("%s was stopped by: %s\n", g_test, e.what());
  }
  return 1;
}

int run_all() {
  gamut::set_marking_notice(nullptr);
  const std::filesystem::path folder = std::filesystem::temp_directory_path() / ("gamut_study_tests_" + std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id()) ^ static_cast<size_t>(std::chrono::steady_clock::now().time_since_epoch().count())));
  std::filesystem::create_directories(folder);
  std::filesystem::current_path(folder);
  for (const char* format : {"gamut/1", "gamut/2"}) {
    RUN(test_runs(format));
    RUN(test_given_up(format));
    RUN(test_given_twice(format));
    RUN(test_declarations(format));
    RUN(test_refused_runs(format));
    RUN(test_shapes_of_a_group(format));
  }
  RUN(test_ids_and_shapes());
  RUN(test_missing_values());
  RUN(test_runs_without_a_mesh());
  RUN(test_columns());
  RUN(test_c());
  RUN(test_opening());
  RUN(test_notes_of_a_joined_file());
  RUN(test_units());
  RUN(test_adding_runs());
  RUN(test_vectors_in_parts());
  RUN(test_types_of_a_mesh());
  RUN(test_threads());
  RUN(test_moved());
  RUN(test_said());
  std::filesystem::current_path(folder.parent_path());
  std::fclose(stderr);                                 // a file in the folder by now, which Windows would keep
  std::filesystem::remove_all(folder);
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
