// Writer and reader of the core, end to end on real files: every file type,
// appends in one session and across reopenings, and refusals by rule.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#if !defined(_WIN32)
#include <signal.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <hdf5.h>
#include <hdf5_hl.h>
#include <zlib.h>

#include "gamut/gamut.h"
#include "chunk.hpp"
#include "copy.hpp"
#include "evaluate.hpp"
#include "nearest.hpp"
#include "select.hpp"
#include "session.hpp"
#include "h5.hpp"
#include "notice.hpp"
#include "reader.hpp"
#include "types.hpp"
#include "validate.hpp"
#include "writer.hpp"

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

template <class F>
std::string rule_of(F f) {
  try {
    f();
  } catch (const gamut_core::Error& e) {
    return e.rule().empty() ? std::string("error") : e.rule();
  }
  return std::string();
}

using gamut_core::AttrValue;
using gamut_core::DType;
using gamut_core::FilterStep;
using gamut_core::Selection;
using namespace gamut_core::internal;

Column f64(const std::vector<double>& v) {
  return Column::of(DType::Float64, v.data(), static_cast<std::int64_t>(v.size()));
}
Column f32(const std::vector<float>& v) {
  return Column::of(DType::Float32, v.data(), static_cast<std::int64_t>(v.size()));
}

Parameter param(const std::string& name, const std::string& role,
                const std::string& units) {
  Parameter p;
  p.name = name;
  p.role = role;
  p.units = units;
  return p;
}

Result scalar(const std::string& name, const std::string& units,
              DType t = DType::Float64) {
  Result r;
  r.name = name;
  r.where = "scalar";
  r.units = units;
  r.dtype = t;
  return r;
}

Result field(const std::string& name, const std::string& where,
             const std::string& units, DType t = DType::Float64) {
  Result r = scalar(name, units, t);
  r.where = where;
  return r;
}

std::vector<double> read_f64(const Reader& r, const std::string& path,
                             const Selection& rows = Selection::all(),
                             const Selection& sites = Selection::all()) {
  const auto shape = r.shape(path, rows, sites);
  std::int64_t n = 1;
  for (auto x : shape) n *= x;
  std::vector<double> out(static_cast<std::size_t>(n));
  r.read(path, rows, sites, DType::Float64, out.data(), out.size() * 8);
  return out;
}

std::vector<std::int64_t> read_i64(const Reader& r, const std::string& path,
                                   const Selection& rows = Selection::all(),
                                   const Selection& sites = Selection::all()) {
  const auto shape = r.shape(path, rows, sites);
  std::int64_t n = 1;
  for (auto x : shape) n *= x;
  std::vector<std::int64_t> out(static_cast<std::size_t>(n));
  r.read(path, rows, sites, DType::Int64, out.data(), out.size() * 8);
  return out;
}

// A quad grid of nx x ny nodes.
Geometry grid(int nx, int ny, double scale = 1.0, bool with_cells = true) {
  Geometry g;
  std::vector<double> pts;
  for (int j = 0; j < ny; ++j) {
    for (int i = 0; i < nx; ++i) {
      pts.push_back(i * scale);
      pts.push_back(j * scale);
    }
  }
  g.n_nodes = nx * ny;
  g.axes = 2;
  g.points = f64(pts);
  if (with_cells) {
    g.offsets.push_back(0);
    for (int j = 0; j + 1 < ny; ++j) {
      for (int i = 0; i + 1 < nx; ++i) {
        const std::int64_t a = j * nx + i;
        g.types.push_back(9);
        for (const std::int64_t v : {a, a + 1, a + nx + 1, a + nx}) g.connectivity.push_back(v);
        g.offsets.push_back(static_cast<std::int64_t>(g.connectivity.size()));
      }
    }
  }
  return g;
}

void test_table_run_at_a_time() {
  const std::string path = "wr_table.gamut";
  {
    auto w = Writer::create(path, "tests", "", "fixed");
    w->set_attribute("title", "polar");
    w->declare_parameter(param("mach", "condition", "1"));
    w->declare_parameter(param("alpha", "condition", "degree"));
    w->declare_label("status", "status", {"converged", "failed"});
    w->declare_result(scalar("cl", "1"));
    w->declare_result(scalar("cd", "1", DType::Float32));
    gamut_core::internal::Constant c;
    c.name = "s_ref";
    c.units = "m2";
    c.f = 12.5;
    w->set_constant(c);
    for (int i = 0; i < 1000; ++i) {
      Batch b;
      b.runs = 1;
      b.values["mach"] = f64({0.3 + 0.001 * i});
      b.values["alpha"] = f64({static_cast<double>(i % 9)});
      b.names["status"] = {i % 100 == 99 ? "failed" : "converged"};
      b.values["cl"] = f64({0.1 * (i % 9)});
      if (i % 2 == 0) b.values["cd"] = f32({0.01f});   // odd runs leave cd missing
      CHECK(w->add_runs(b) == i);
    }
    w->close();
  }
  auto file_size = [&]() {
    FILE* fp = std::fopen(path.c_str(), "rb");
    std::fseek(fp, 0, SEEK_END);
    const long size = std::ftell(fp);
    std::fclose(fp);
    return size;
  };
  std::printf("table file after 1000 appends in one session: %ld bytes\n", file_size());
  {
    auto r = Reader::open(path);
    CHECK(r->schema().rows == 1000);
    CHECK(r->schema().type() == "table");
    CHECK(read_i64(*r, "row")[999] == 999);
    const auto mach = read_f64(*r, "mach", Selection::range(10, 12));
    CHECK(mach.size() == 2 && std::fabs(mach[0] - 0.31) < 1e-12);
    const auto cd = read_f64(*r, "cd", Selection::list({0, 1}));
    CHECK(cd[0] == static_cast<double>(0.01f) && std::isnan(cd[1]));
    const auto names = r->label_names("status", Selection::list({98, 99}));
    CHECK(names[0] == "converged" && names[1] == "failed");
    // The run table's chunk is the capped leading chunk, not one entry.
    const auto info = r->file().dataset_info("/cl");
    CHECK(info.chunked && info.chunk[0] == 512);
    CHECK(r->names("scalars") == std::vector<std::string>({"cd", "cl"}));
    bool constant_ok = false;
    for (const auto& kv : r->describe("s_ref")) constant_ok = constant_ok || (kv.first == "kind" && kv.second == "constant");
    CHECK(constant_ok);
  }
  // Reopen and append; ids continue.  Reopening per append keeps the file
  // at the size of its data (persistent free space).
  for (int k = 0; k < 50; ++k) {
    auto w = Writer::open_append(path);
    Batch b;
    b.runs = 1;
    b.values["mach"] = f64({0.9});
    b.values["alpha"] = f64({1.0});
    b.names["status"] = {"converged"};
    b.values["cl"] = f64({0.5});
    CHECK(w->add_runs(b) == 1000 + k);
    w->close();
    if (k == 0 || k == 9 || k == 49) std::printf("  after reopen %d: %ld bytes\n", k + 1, file_size());
  }
  {
    auto r = Reader::open(path);
    CHECK(r->schema().rows == 1050);
    CHECK(read_i64(*r, "row")[1049] == 1049);
    FILE* fp = std::fopen(path.c_str(), "rb");
    std::fseek(fp, 0, SEEK_END);
    const long size = std::ftell(fp);
    std::fclose(fp);
    std::printf("table file after 1000 + 50 reopened appends: %ld bytes\n", size);
    CHECK(size < 200000);
  }
  if (!std::getenv("GAMUT_KEEP")) std::remove(path.c_str());
}

void test_shared_fixed() {
  const std::string path = "wr_shared.gamut";
  {
    auto w = Writer::create(path, "tests", "shared", "fixed");
    w->declare_parameter(param("mach", "condition", "1"));
    w->declare_coordinates("m", DType::Float64, 2);
    MeshLabel zone;
    zone.name = "zone";
    zone.where = "cell";
    w->declare_mesh_label(zone, {"inlet", "wall"});
    w->declare_result(field("p", "node", "Pa", DType::Float32));
    Result ux = field("u_x", "cell", "m s-1");
    ux.vector = "velocity";
    ux.axis = "x";
    Result uy = field("u_y", "cell", "m s-1");
    uy.vector = "velocity";
    uy.axis = "y";
    w->declare_result(ux);
    w->declare_result(uy);
    Geometry g = grid(4, 3);
    g.labels["zone"] = {0, 0, 0, 1, 1, 1};
    w->set_mesh(g);
    Batch b;
    b.runs = 6;
    b.values["mach"] = f64({0.1, 0.2, 0.3, 0.4, 0.5, 0.6});
    std::vector<float> p(6 * 12);
    for (std::size_t i = 0; i < p.size(); ++i) p[i] = static_cast<float>(i);
    b.values["p"] = f32(p);
    b.values["u_x"] = f64(std::vector<double>(36, 1.0));
    b.values["u_y"] = f64(std::vector<double>(36, 2.0));
    w->add_runs(b);
    w->close();
  }
  auto r = Reader::open(path);
  CHECK(r->schema().type() == "shared");
  CHECK(r->schema().mesh.n_nodes == 12 && r->schema().mesh.n_cells == 6);
  const auto region = read_f64(*r, "node_fields/p", Selection::all(), Selection::range(2, 4));
  CHECK(region.size() == 12 && region[0] == 2.0 && region[1] == 3.0 && region[2] == 14.0);
  const auto one = read_f64(*r, "node_fields/p", Selection::list({5}));
  CHECK(one.size() == 12 && one[11] == 71.0);
  // A buffer is a capacity: filled from the start, the rest left alone.
  std::vector<double> roomy(20, -1.0);
  r->read("node_fields/p", Selection::list({5}), Selection::range(0, 2), DType::Float64,
          roomy.data(), roomy.size() * sizeof(double));
  CHECK(roomy[0] == 60.0 && roomy[1] == 61.0 && roomy[2] == -1.0);
  double tight = 0.0;
  CHECK(!rule_of([&] {
           r->read("node_fields/p", Selection::list({5}), Selection::range(0, 2),
                   DType::Float64, &tight, sizeof tight);
         }).empty());
  const auto coords = read_f64(*r, "coordinates");
  CHECK(coords.size() == 24 && coords[2] == 1.0);
  const auto zone = read_i64(*r, "cell_labels/zone");
  CHECK(zone.size() == 6 && zone[3] == 1);
  const auto types = read_i64(*r, "cells/types");
  CHECK(types.size() == 6 && types[0] == 9);
  CHECK(r->schema().mesh.support_id.size() == 64);
  if (!std::getenv("GAMUT_KEEP")) std::remove(path.c_str());
}

void test_shared_per_group_out_of_order() {
  // Categories declared up front, runs arriving out of code order.
  const std::string path = "wr_group.gamut";
  {
    auto w = Writer::create(path, "tests", "shared", "group:member");
    w->declare_label("member", "group", {"a", "b", "c"});
    w->declare_parameter(param("mach", "condition", "1"));
    w->declare_coordinates("m", DType::Float32, 2);
    w->declare_result(field("p", "node", "Pa"));
    Geometry cells = grid(3, 3);
    cells.points = Column();
    w->set_mesh(cells);
    Batch b;
    b.runs = 3;
    b.names["member"] = {"c", "c", "a"};
    b.values["mach"] = f64({5, 8, 5});
    b.values["p"] = f64(std::vector<double>(27, 1.0));
    Geometry gc = grid(3, 3, 3.0, false);
    Geometry ga = grid(3, 3, 1.0, false);
    b.member_geometry["c"] = gc;
    b.member_geometry["a"] = ga;
    w->add_runs(b);
    w->close();
  }
  {
    auto w = Writer::open_append(path);
    Batch b;
    b.runs = 2;
    b.names["member"] = {"a", "b"};
    b.values["mach"] = f64({8, 5});
    b.member_geometry["b"] = grid(3, 3, 2.0, false);
    w->add_runs(b);   // p missing: NaN
    w->close();
  }
  auto r = Reader::open(path);
  CHECK(r->schema().rows == 5);
  CHECK(r->schema().mesh.n_instances == 3);
  CHECK(read_i64(*r, "row").size() == 5);
  // Row 0 is member c, whose geometry is scaled by 3; row 2 is member a.
  const auto c0 = read_f64(*r, "coordinates", Selection::list({0}));
  const auto c2 = read_f64(*r, "coordinates", Selection::list({2}));
  const auto c4 = read_f64(*r, "coordinates", Selection::list({4}));
  CHECK(c0.size() == 18 && c0[2] == 3.0 && c2[2] == 1.0 && c4[2] == 2.0);
  const auto both = read_f64(*r, "coordinates", Selection::list({1, 3}));
  CHECK(both.size() == 36 && both[2] == 3.0 && both[18 + 2] == 1.0);
  const auto p = read_f64(*r, "node_fields/p", Selection::list({4}));
  CHECK(std::isnan(p[0]));
  if (!std::getenv("GAMUT_KEEP")) std::remove(path.c_str());
}

void test_changing_per_run_and_group() {
  const std::string path = "wr_changing.gamut";
  {
    auto w = Writer::create(path, "tests", "changing", "group:member");
    w->declare_label("member", "group", {});
    w->declare_parameter(param("mach", "condition", "1"));
    w->declare_coordinates("m", DType::Float64, 2);
    MeshLabel patch;
    patch.name = "patch";
    patch.where = "cell";
    w->declare_mesh_label(patch, {});
    w->declare_result(field("p", "node", "Pa"));
    w->declare_result(field("t", "cell", "K"));
    Batch b;
    b.runs = 3;
    b.names["member"] = {"big", "small", "big"};
    b.values["mach"] = f64({1, 2, 3});
    Geometry big = grid(4, 4);
    big.labels["patch"] = std::vector<std::int64_t>(9, 7);
    Geometry small = grid(2, 2);
    small.labels["patch"] = {3};
    b.member_geometry["big"] = big;
    b.member_geometry["small"] = small;
    std::vector<double> p;
    for (int i = 0; i < 16; ++i) p.push_back(i);
    for (int i = 0; i < 4; ++i) p.push_back(100 + i);
    for (int i = 0; i < 16; ++i) p.push_back(200 + i);
    b.values["p"] = f64(p);
    b.values["t"] = f64(std::vector<double>(9 + 1 + 9, 300.0));
    w->add_runs(b);
    w->close();
  }
  auto r = Reader::open(path);
  CHECK(r->schema().type() == "changing");
  const auto p1 = read_f64(*r, "node_fields/p", Selection::list({1}));
  CHECK(p1.size() == 4 && p1[0] == 100.0);
  const auto p2 = read_f64(*r, "node_fields/p", Selection::list({2}), Selection::range(3, 5));
  CHECK(p2.size() == 2 && p2[0] == 203.0);
  const auto conn = read_i64(*r, "cells/connectivity", Selection::list({1}));
  CHECK(conn.size() == 4 && conn[2] == 3);
  const auto offs = read_i64(*r, "cells/offsets", Selection::list({2}));
  CHECK(offs.size() == 10 && offs[0] == 0 && offs[9] == 36);
  const auto patch = read_i64(*r, "cell_labels/patch", Selection::list({1}));
  CHECK(patch.size() == 1 && patch[0] == 3);
  // Across runs is a shared-mesh operation.
  CHECK(!rule_of([&] { read_f64(*r, "node_fields/p"); }).empty());
  if (!std::getenv("GAMUT_KEEP")) std::remove(path.c_str());
}

void test_refusals() {
  const std::string path = "wr_refuse.gamut";
  auto w = Writer::create(path, "tests", "shared", "fixed");
  w->declare_parameter(param("mach", "condition", "1"));
  CHECK(rule_of([&] { w->declare_parameter(param("bad name", "design", "1")); }) == "E8");
  CHECK(rule_of([&] { w->declare_parameter(param("x", "design", "m//s")); }) == "E7");
  CHECK(rule_of([&] { w->declare_parameter(param("row", "design", "1")); }) == "E8");
  w->declare_result(scalar("p", "Pa"));
  CHECK(rule_of([&] { w->declare_result(field("p", "node", "Pa")); }) == "E8");
  Result q = field("q", "node", "Pa");
  q.relation.statistic = "quantile";
  q.relation.of = "p_field";
  CHECK(rule_of([&] { w->declare_result(q); }) == "E12");   // no q
  CHECK(rule_of([] { Writer::create("wr_bad.gamut", "t", "changing", "fixed"); }) == "E6");
  CHECK(rule_of([] { Writer::create("wr_bad.gamut", "t", "shared", ""); }) == "E6");   // a mesh needs per
  w.reset();
  if (!std::getenv("GAMUT_KEEP")) std::remove(path.c_str());
  std::remove("wr_bad.gamut");
}

// The category tables are read when a file opens, under one budget (spec
// section 9.6). A writer refuses names that would pass it (E26), before the
// batch's first write, rather than finish a file no reader opens; the refused
// batch leaves nothing behind and the writer goes on.
void test_category_table_budget() {
  const std::string path = "wr_tables.gamut";
  {
    auto w = Writer::create(path, "tests", "", "fixed");
    w->declare_parameter(param("a", "design", "1"));
    {
      const std::vector<std::string> wide{std::string(kMaxTableBytes + 1, 'x')};
      CHECK(rule_of([&] { w->declare_label("too_wide", "categorical", wide); }) == "E26");
    }
    w->declare_label("case", "categorical", {"a"});
    Batch b;
    b.runs = 1;
    b.values["a"] = f64({1.0});
    // Two names as wide as this one pass the budget between them.
    b.names["case"] = {std::string(kMaxTableBytes / 2 + 1, 'y')};
    CHECK(rule_of([&] { w->add_runs(b); }) == "E26");
    b.names["case"] = {"b"};
    CHECK(w->add_runs(b) == 0);
    Batch many;
    many.runs = 3;
    many.values["a"] = f64({2.0, 3.0, 4.0});
    many.names["case"] = {"c", "b", "c"};   // a new name, a known one, and the new one again
    CHECK(w->add_runs(many) == 1);
    w->close();
  }
  auto r = Reader::open(path);
  CHECK(r->schema().rows == 4);
  CHECK((r->schema().tables.at("case") == std::vector<std::string>{"a", "b", "c"}));
  CHECK((read_i64(*r, "case") == std::vector<std::int64_t>{1, 2, 1, 2}));
  CHECK(r->schema().label("too_wide") == nullptr);
  r.reset();
  if (!std::getenv("GAMUT_KEEP")) std::remove(path.c_str());
}

// A name wider than a chunk (spec section 11.4: one entry per chunk) makes
// the table wider, in a create session and in an append session, and the
// tables still stay within the budget they are opened with. A wider table
// that cannot be made leaves the old one.
void test_names_wider_than_a_chunk() {
  const std::string path = "wr_long_names.gamut";
  std::remove(path.c_str());
  const std::string longer(300000, 'n');
  auto add = [](Writer& w, const std::vector<std::string>& names) {
    Batch b;
    b.runs = static_cast<std::int64_t>(names.size());
    b.values["a"] = f64(std::vector<double>(names.size(), 1.0));
    b.names["case"] = names;
    return w.add_runs(b);
  };
  {
    auto w = Writer::create(path, "tests", "", "fixed");
    w->declare_parameter(param("a", "design", "1"));
    w->declare_label("case", "categorical", {});
    add(*w, {"ok"});
    add(*w, {longer});
    add(*w, {"ok"});
    w->close();
  }
  CHECK(validate_file(path).findings.empty());
  {
    auto w = Writer::open_append(path);
    add(*w, {longer + "n"});
    // At this width 892 more names would pass the budget.
    std::vector<std::string> many;
    for (int i = 0; i < 892; ++i) many.push_back(std::to_string(i));
    CHECK(rule_of([&] { add(*w, many); }) == "E26");
    w->close();
  }
  CHECK(validate_file(path).findings.empty());
  {
    // The place the wider table is written to first, taken.
    File f = File::open_write(path);
    f.make_group("/categories/.case");
  }
  {
    auto w = Writer::open_append(path);
    CHECK(rule_of([&] { add(*w, {longer + "nn"}); }) == "error");
    add(*w, {"ok"});
    w->close();
  }
  const Report rep = validate_file(path);
  CHECK(rep.findings.size() == 1 && rep.findings[0].rule == "W5");   // the group
  auto r = Reader::open(path);
  CHECK((r->schema().tables.at("case") == std::vector<std::string>{"ok", longer, longer + "n"}));
  CHECK((read_i64(*r, "case") == std::vector<std::int64_t>{0, 1, 0, 2, 0}));
  r.reset();
  if (!std::getenv("GAMUT_KEEP")) std::remove(path.c_str());
}

// The portion marking (spec section 8): a root attribute read as written,
// absent when not set, kept by extract and write_copy, and accepted by the
// validator.  HDF5 holds a root attribute in compact storage at the
// writer's libver bounds, so one past max_root_text_bytes is refused and
// nothing is written (HDF5 itself refuses or damages the header near 64 KiB).
void test_portion_marking() {
  const std::string path = "wr_marked.gamut", plain = "wr_plain.gamut";
  const std::string copy = "wr_marked_copy.gamut", part = "wr_marked_part.gamut";
  const std::string marking = "Example marking: for the study team only";
  for (const std::string& p : {path, plain}) {
    auto w = Writer::create(p, "tests", "", "fixed");
    if (p == path) w->set_attribute("portion_marking", marking);
    CHECK(rule_of([&] { w->set_attribute("marking", "x"); }) == "error");   // not a root attribute
    w->declare_parameter(param("x", "design", "1"));
    w->declare_result(scalar("y", "1"));
    for (int i = 0; i < 3; ++i) {
      Batch b;
      b.runs = 1;
      b.values["x"] = f64({static_cast<double>(i)});
      b.values["y"] = f64({2.0 * i});
      w->add_runs(b);
    }
    w->close();
  }
  CHECK(Reader::open(path)->schema().portion_marking == marking);
  CHECK(Reader::open(plain)->schema().portion_marking.empty());
  CHECK(validate_file(path).findings.empty());
  write_copy_file(path, copy);
  CHECK(Reader::open(copy)->schema().portion_marking == marking);
  extract_file(path, part, Selection::list({1}));
  CHECK(Reader::open(part)->schema().portion_marking == marking);
  CHECK(Reader::open(part)->schema().rows == 1);
  {
    auto w = Writer::create("wr_long.gamut", "tests", "", "fixed");
    w->set_attribute("portion_marking", std::string(60000, 'm'));
    CHECK(rule_of([&] { w->set_attribute("portion_marking", std::string(65536, 'm')); }) == "error");
    // HDF5 1.14.6 writes 65,490 bytes and cannot open the header again.
    CHECK(rule_of([&] { w->set_attribute("portion_marking", std::string(65490, 'm')); }) == "error");
    w->set_attribute("portion_marking", "short again");
    w->declare_parameter(param("x", "design", "1"));
    Batch b;
    b.runs = 1;
    b.values["x"] = f64({1.0});
    w->add_runs(b);
    w->close();
    CHECK(Reader::open("wr_long.gamut")->schema().portion_marking == "short again");
  }
  if (!std::getenv("GAMUT_KEEP")) {
    for (const char* p : {"wr_marked.gamut", "wr_plain.gamut", "wr_marked_copy.gamut",
                          "wr_marked_part.gamut", "wr_long.gamut"}) {
      std::remove(p);
    }
  }
}

std::string file_bytes(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// A table of x and y, marked `marking` unless it is empty (or `set_empty`
// writes the empty attribute), for the marking rules.
void marked_table(const std::string& path, const std::string& marking, bool set_empty = false) {
  std::remove(path.c_str());
  auto w = Writer::create(path, "tests", "", "fixed");
  if (!marking.empty() || set_empty) w->set_attribute("portion_marking", marking);
  w->declare_parameter(param("x", "design", "1"));
  w->declare_result(scalar("y", "1"));
  Batch b;
  b.runs = 2;
  b.values["x"] = f64({1.0, 2.0});
  b.values["y"] = f64({3.0, 4.0});
  w->add_runs(b);
  w->close();
}

// Appending and the portion marking (spec section 11.5, E27): a marked
// source whose marking is not the destination's is refused before the
// destination is opened to write, so its bytes stay as they were; an
// unmarked source, or an empty marking, takes the destination's; a stated
// marking appends whatever the two carry and marks the result, and is
// never empty.
void test_append_marking() {
  const std::string a = "wr_mark_a.gamut", b = "wr_mark_b.gamut", u = "wr_mark_u.gamut";
  const std::string e = "wr_mark_e.gamut", a2 = "wr_mark_a2.gamut";
  auto rows = [](const std::string& p) { return Reader::open(p)->schema().rows; };
  auto marking = [](const std::string& p) { return Reader::open(p)->schema().portion_marking; };
  auto refused = [&](const std::string& dst, const std::string& src,
                     const std::optional<std::string>& stated) {
    const std::string before = file_bytes(dst);
    const std::string rule = rule_of([&] { append_file(dst, src, stated); });
    CHECK(file_bytes(dst) == before);
    return rule;
  };
  marked_table(a, "PLACEHOLDER-A");
  marked_table(b, "PLACEHOLDER-B");
  marked_table(u, "");
  marked_table(e, "", true);
  marked_table(a2, "PLACEHOLDER-A");
  CHECK(refused(u, a, std::nullopt) == "E27");   // marked into unmarked
  CHECK(refused(a, b, std::nullopt) == "E27");   // two markings
  CHECK(refused(e, a, std::nullopt) == "E27");   // an empty marking is none
  CHECK(refused(a, b, std::string()) == "error");             // a stated marking is never empty
  CHECK(refused(a, b, std::string("\xff")) == "E3");
  const std::size_t most = max_root_text_bytes("portion_marking");
  CHECK(refused(a, b, std::string(most + 1, 'm')) == "error");   // too long to store
  CHECK(refused(u, a, std::string(65490, 'm')) == "error");   // HDF5 would damage the header
  CHECK(append_file(a, a2) == 2);                // equal markings
  CHECK(marking(a) == "PLACEHOLDER-A" && rows(a) == 4);
  CHECK(append_file(a, u) == 2);                 // unmarked into marked
  CHECK(append_file(a, e) == 2);
  CHECK(marking(a) == "PLACEHOLDER-A" && rows(a) == 8);
  CHECK(append_file(u, e) == 2);
  CHECK(marking(u).empty() && rows(u) == 4);
  CHECK(append_file(a, b, std::string("PLACEHOLDER-C")) == 2);   // stated: marked, appended
  CHECK(marking(a) == "PLACEHOLDER-C" && rows(a) == 10);
  CHECK(append_file(u, e, std::string("PLACEHOLDER-C")) == 2);   // whatever the two carry
  CHECK(marking(u) == "PLACEHOLDER-C" && rows(u) == 6);
  CHECK(validate_file(a).findings.empty() && validate_file(u).findings.empty());
  // The longest marking stated is stored, and the file opens again.
  CHECK(append_file(u, e, std::string(most, 'm')) == 2);
  CHECK(marking(u).size() == most && validate_file(u).findings.empty());
  // Rows from elsewhere meet the same rule.
  CHECK(rule_of([] { check_marking("", "PLACEHOLDER-A"); }) == "E27");
  CHECK(rule_of([] { check_marking("PLACEHOLDER-B", "PLACEHOLDER-A"); }) == "E27");
  CHECK(rule_of([] { check_marking("PLACEHOLDER-A", ""); }).empty());
  CHECK(rule_of([] { check_marking("PLACEHOLDER-A", "PLACEHOLDER-A"); }).empty());
  CHECK(rule_of([] { check_marking("", "PLACEHOLDER-A", std::string("PLACEHOLDER-C")); }).empty());
  CHECK(rule_of([] { check_marking("", "", std::string()); }) == "error");
  CHECK(rule_of([] { check_marking("", "", std::string("\xff")); }) == "E3");
  CHECK(rule_of([&] { check_marking("", "", std::string(most + 1, 'm')); }) == "error");
  if (!std::getenv("GAMUT_KEEP")) {
    for (const auto& p : {a, b, u, e, a2}) std::remove(p.c_str());
  }
}

// The largest root text attribute HDF5 writes in a header that opens again
// (max_root_text_bytes): for each name the writer sets, a value at the edge
// is written, read back, validated and copied, and one past it is refused
// with nothing written.  Data files take every name but trained_on, which a
// model file takes.
void test_root_text_edges() {
  gamut_error e{};
  gamut_set_marking_notice([](const char*, const char*, void*) {}, nullptr);   // 65 KB of m
  for (const std::string name : {"title", "license", "references", "source", "portion_marking",
                                 "evaluated_from", "trained_on"}) {
    const std::size_t most = max_root_text_bytes(name);
    const std::string path = "wr_edge.gamut", copy = "wr_edge_copy.gamut";
    std::remove(path.c_str());
    std::remove(copy.c_str());
    const bool model = name == "trained_on";
    gamut_file* f = nullptr;
    CHECK((model ? gamut_create_model(path.c_str(), "tests", nullptr, nullptr, &f, &e)
                 : gamut_create(path.c_str(), "tests", nullptr, nullptr, &f, &e)) == 0);
    CHECK(gamut_set_attribute(f, name.c_str(), std::string(most + 1, 'm').c_str(), &e) != 0);
    CHECK(gamut_set_attribute(f, name.c_str(), std::string(most, 'm').c_str(), &e) == 0);
    CHECK(gamut_declare_parameter(f, "x", "design", "1", GAMUT_FLOAT64, 1, 0.0, 1.0, "", &e) == 0);
    if (model) {
      CHECK(gamut_declare_result(f, "y", "scalar", "1", GAMUT_FLOAT64, "", "", 0, 0.0, "", "", "", "",
                                 -1, "fit", "y", &e) == 0);
      gamut_tree* numbers = nullptr;
      gamut_tree_new(&numbers, &e);
      gamut_tree_set_float(numbers, "slope", 1.0, &e);
      const char* reads[] = {"x"};
      CHECK(gamut_add_model(f, "fit", "linear", reads, 1, numbers, "", &e) == 0);
      gamut_tree_free(numbers);
    }
    CHECK(gamut_close(f, &e) == 0);
    {
      gamut_file* g = nullptr;
      CHECK(gamut_open(path.c_str(), &g, &e) == 0);
      gamut_strings* got = nullptr;
      CHECK(gamut_info(g, name.c_str(), &got, &e) == 0 &&
            std::strlen(gamut_strings_get(got, 0)) == most);
      gamut_strings_free(got);
      gamut_close(g, &e);
    }
    CHECK(validate_file(path).findings.empty());
    CHECK(gamut_write_copy(path.c_str(), copy.c_str(), &e) == 0);   // a file at the edge copies
    CHECK(validate_file(copy).findings.empty());
    if (!std::getenv("GAMUT_KEEP")) {
      std::remove(path.c_str());
      std::remove(copy.c_str());
    }
  }
  gamut_set_marking_notice(nullptr, nullptr);
}

// What a capturing sink receives.
struct Captured {
  std::vector<std::pair<std::string, std::string>> notices;
};

void capture(const char* path, const char* text, void* context) {
  static_cast<Captured*>(context)->notices.emplace_back(path, text);
}

// The notice on opening a marked file (spec section 8): composed in the
// core, the marking whole and sanitised; once per file (its file_id with
// its marking) per process, forgotten when a sink is set; delivered after
// the call releases the core's lock, on a failed call too.
void test_marking_notice() {
  const std::string a = "wr_notice_a.gamut", u = "wr_notice_u.gamut";
  const std::string copy = "wr_notice_copy.gamut", odd = "wr_notice_odd.gamut";
  const std::string marking = "Example marking: for the study team only\n\nA second paragraph,\n"
                              "\tindented, shown whole.";
  marked_table(a, marking);
  marked_table(u, "");
  std::remove(copy.c_str());
  Captured got;
  gamut_set_marking_notice(capture, &got);
  gamut_file* f = nullptr;
  gamut_error err{};
  auto open_close = [&](const std::string& p) {
    CHECK(gamut_open(p.c_str(), &f, &err) == 0);
    gamut_close(f, &err);
  };
  open_close(a);
  CHECK(got.notices.size() == 1);
  const Schema s = Reader::open(a)->schema();
  const std::string expected = "gamut: " + a + " carries a portion marking\n  created " +
                               s.created + " by tests, file_id " + s.file_id +
                               "\n---- portion marking ----\n" + marking +
                               "\n---- end of portion marking ----";
  CHECK(!got.notices.empty() && got.notices[0].first == a && got.notices[0].second == expected);
  open_close(a);                                     // shown once
  CHECK(gamut_open_append(a.c_str(), &f, &err) == 0);
  gamut_close(f, &err);
  CHECK(gamut_write_copy(a.c_str(), copy.c_str(), &err) == 0);   // one file_id, one marking
  open_close(copy);
  open_close(u);                                     // unmarked: nothing
  CHECK(got.notices.size() == 1);
  gamut_set_marking_notice(capture, &got);           // forgotten
  open_close(a);
  CHECK(got.notices.size() == 2);
  // A file evaluated from a model is known by the model file's id: the
  // answers of a loop of evaluations show what the model file showed once.
  const std::string answer = "wr_notice_answer.gamut", other = "wr_notice_other.gamut";
  for (const auto& p : {answer, other}) {
    std::remove(p.c_str());
    auto w = Writer::create(p, "tests", "", "fixed");
    w->set_attribute("portion_marking", p == answer ? marking : std::string("PLACEHOLDER-B"));
    w->set_attribute("evaluated_from", s.file_id);
    w->declare_parameter(param("x", "design", "1"));
    w->close();
  }
  open_close(answer);
  CHECK(got.notices.size() == 2);
  open_close(other);                                 // another marking from the same model
  CHECK(got.notices.size() == 3 && got.notices[2].first == other);
  got.notices.clear();
  // A file refused for its structure after its root is read (a soft link,
  // E22) still shows its marking.
  const std::string linked = "wr_notice_linked.gamut";
  marked_table(linked, "PLACEHOLDER-D");
  {
    File h = File::open_write(linked);
    CHECK(H5Lcreate_soft("/x", h.get(), "/elsewhere", H5P_DEFAULT, H5P_DEFAULT) >= 0);
  }
  got.notices.clear();
  CHECK(gamut_open(linked.c_str(), &f, &err) != 0 && std::string(err.rule) == "E22");
  CHECK(got.notices.size() == 1 && got.notices[0].first == linked);
  got.notices.clear();
  // A refused append still opened both files: both are shown.
  marked_table(odd, "PLACEHOLDER-B");
  gamut_set_marking_notice(capture, &got);
  CHECK(gamut_append(u.c_str(), odd.c_str(), nullptr, &err) != 0 &&
        std::string(err.rule) == "E27");
  CHECK(got.notices.size() == 1 && got.notices[0].first == odd);
  // Sanitised: ESC, CR, a C1 control, a bidi override and an invalid byte
  // become U+FFFD; CRLF and CR become LF; LF and TAB stay.
  const std::string fffd = "\xEF\xBF\xBD";
  CHECK(shown_text("a\x1b[2Jb") == "a" + fffd + "[2Jb");
  CHECK(shown_text("a\r\nb\rc\n\td") == "a\nb\nc\n\td");
  CHECK(shown_text("a\xC2\x85" "b\xE2\x80\xAE" "c\xE2\x81\xA6" "d\xff" "e\x7f") ==
        "a" + fffd + "b" + fffd + "c" + fffd + "d" + fffd + "e" + fffd);
  CHECK(shown_text("\xC0\xAF\xED\xA0\x80") == fffd + fffd + fffd + fffd + fffd);  // overlong, surrogate
  CHECK(shown_text("caf\xC3\xA9 \xE2\x80\x94 \xF0\x9F\x99\x82") == "caf\xC3\xA9 \xE2\x80\x94 \xF0\x9F\x99\x82");
  // Delivered after the lock: a sink whose other thread opens a file would
  // wait forever for a lock still held.
  struct Probe {
    std::string path;
    bool opened = false;
  } probe{u};
  gamut_set_marking_notice(
      [](const char*, const char*, void* c) {
        auto* p = static_cast<Probe*>(c);
        std::thread t([p] {
          gamut_file* g = nullptr;
          gamut_error e{};
          p->opened = gamut_open(p->path.c_str(), &g, &e) == 0;
          gamut_close(g, &e);
        });
        t.join();
      },
      &probe);
  open_close(a);
  CHECK(probe.opened);
  gamut_set_marking_notice(nullptr, nullptr);
  if (!std::getenv("GAMUT_KEEP")) {
    for (const auto& p : {a, u, copy, odd, answer, other, linked}) std::remove(p.c_str());
  }
}

// How far each row lies outside its parameter's bounds: zero inside and on
// a bound, the signed distance past the bound outside, NaN for a missing
// value.  A parameter without bounds, or with bounds the validator rejects,
// is refused rather than reported as inside; so are other names and bad
// selections.
// An int64 parameter is measured as an integer: as a double it loses bits
// past 2^53, which would mark a row one past its bound as inside.
void test_outside_large_integers() {
  const std::string path = "wr_bounds_int.gamut";
  const std::int64_t big = std::int64_t(1) << 53;
  {
    auto w = Writer::create(path, "tests", "", "fixed");
    auto declare = [&](const char* name, double lower, double upper) {
      Parameter p = param(name, "design", "1");
      p.dtype = DType::Int64;
      p.lower = lower;
      p.upper = upper;
      w->declare_parameter(p);
    };
    const double top = 9223372036854775808.0;   // 2^63, past every int64
    declare("up", static_cast<double>(big), static_cast<double>(big));
    declare("down", -static_cast<double>(big), -static_cast<double>(big));
    declare("half", 0.5, 10.0);
    declare("edge", top, top + 2048);
    declare("floor", -top - 2048, -top - 2048);
    declare("tiny", -1e-20, -1e-20);
    declare("tenth", -0.1, -0.1);
    declare("gap", 0.5, 0.5);
    const std::int64_t max = INT64_MAX, min = INT64_MIN;
    const std::vector<std::int64_t> up = {big - 1, big, big + 1, big + 3};
    const std::vector<std::int64_t> down = {-big - 3, -big, -big + 1, -big};
    const std::vector<std::int64_t> half = {0, 1, 10, 11};
    const std::vector<std::int64_t> edge = {max, max - 1, 0, max};
    const std::vector<std::int64_t> floor = {min + 1, min, 0, min + 1};
    const std::vector<std::int64_t> tiny = {0, -1, 0, 1};
    const std::vector<std::int64_t> tenth = {0, 0, 0, 0};
    const std::vector<std::int64_t> gap = {big + 3, 0, 1, big + 3};
    Batch b;
    b.runs = 4;
    b.values["up"] = Column::of(DType::Int64, up.data(), 4);
    b.values["down"] = Column::of(DType::Int64, down.data(), 4);
    b.values["half"] = Column::of(DType::Int64, half.data(), 4);
    b.values["edge"] = Column::of(DType::Int64, edge.data(), 4);
    b.values["floor"] = Column::of(DType::Int64, floor.data(), 4);
    b.values["tiny"] = Column::of(DType::Int64, tiny.data(), 4);
    b.values["tenth"] = Column::of(DType::Int64, tenth.data(), 4);
    b.values["gap"] = Column::of(DType::Int64, gap.data(), 4);
    w->add_runs(b);
    w->close();
  }
  auto r = Reader::open(path);
  auto outside = [&](const std::string& name) {
    std::vector<double> out(4);
    r->outside(name, Selection::all(), out.data(), out.size() * sizeof(double));
    return out;
  };
  CHECK(outside("up") == std::vector<double>({-1, 0, 1, 3}));
  CHECK(outside("down") == std::vector<double>({-3, 0, 1, 0}));
  CHECK(outside("half") == std::vector<double>({-0.5, 0, 0, 1}));
  // Bounds past every int64, and fractions far below one.
  CHECK(outside("edge") == std::vector<double>({-1, -2, -9223372036854775808.0, -1}));
  CHECK(outside("floor") == std::vector<double>({2049, 2048, 9223372036854777856.0, 2049}));
  CHECK(outside("tiny") == std::vector<double>({1e-20, -1 + 1e-20, 1e-20, 1 + 1e-20}));
  CHECK(outside("tenth") == std::vector<double>({0.1, 0.1, 0.1, 0.1}));
  // A large gap from a fractional bound: 2^53 + 3 - 0.5 lies between the
  // doubles 2^53 + 2 and 2^53 + 4, nearer the first.
  CHECK(outside("gap") == std::vector<double>({9007199254740994.0, -0.5, 0.5, 9007199254740994.0}));
  // A buffer larger than the selection is filled as far as it needs, as
  // every read does; an empty selection writes nothing.
  std::vector<double> roomy(6, 7.0);
  r->outside("up", Selection::all(), roomy.data(), roomy.size() * sizeof(double));
  CHECK(roomy[2] == 1 && roomy[4] == 7.0 && roomy[5] == 7.0);
  r->outside("up", Selection::range(1, 1), roomy.data(), roomy.size() * sizeof(double));
  CHECK(roomy[0] == -1);
  r.reset();
  std::remove(path.c_str());
}

void test_outside_bounds() {
  const std::string path = "wr_bounds.gamut";
  {
    auto w = Writer::create(path, "tests", "", "fixed");
    Parameter x = param("x", "design", "m");
    x.lower = 0.0;
    x.upper = 1.0;
    w->declare_parameter(x);
    Parameter n = param("n", "design", "1");
    n.dtype = DType::Int64;
    n.lower = 2.0;
    n.upper = 4.0;
    w->declare_parameter(n);
    w->declare_parameter(param("mach", "condition", "1"));
    w->declare_result(scalar("cl", "1"));
    const std::vector<std::int64_t> counts = {1, 2, 3, 4, 5, 6};
    Batch b;
    b.runs = 6;
    b.values["x"] = f64({-0.5, 0.0, 0.25, 1.0, 1.5, 0.5});
    b.values["n"] = Column::of(DType::Int64, counts.data(), 6);
    b.values["mach"] = f64({0.1, 0.2, 0.3, 0.4, 0.5, 0.6});
    b.values["cl"] = f64({0, 0, 0, 0, 0, 0});
    w->add_runs(b);
    w->close();
  }
  {
    // The writer never stores a missing parameter (E5); a file may hold one.
    File f = File::open_write(path);
    const double missing = std::nan("");
    f.write("/x", DType::Float64, {5}, {1}, &missing);
  }
  auto r = Reader::open(path);
  auto outside = [&](const std::string& name, const Selection& rows) {
    std::vector<double> out(static_cast<std::size_t>(r->shape(name, rows, Selection::all()).at(0)));
    r->outside(name, rows, out.data(), out.size() * sizeof(double));
    return out;
  };
  const auto x = outside("x", Selection::all());
  CHECK(x.size() == 6 && x[0] == -0.5 && x[1] == 0.0 && x[2] == 0.0 && x[3] == 0.0 &&
        x[4] == 0.5 && std::isnan(x[5]));
  CHECK(outside("x", Selection::list({0, 4})) == std::vector<double>({-0.5, 0.5}));
  CHECK(outside("x", Selection::range(1, 4)) == std::vector<double>({0.0, 0.0, 0.0}));
  CHECK(outside("x", Selection::range(2, 2)).empty());
  CHECK(outside("n", Selection::all()) == std::vector<double>({-1, 0, 0, 0, 1, 2}));
  double buf[8] = {};
  auto refused = [&](const std::string& name, const Selection& rows, std::size_t bytes) {
    try {
      r->outside(name, rows, buf, bytes);
    } catch (const gamut_core::Error& e) {
      return (e.rule().empty() ? std::string("error") : e.rule()) + ": " + e.what();
    }
    return std::string();
  };
  CHECK(refused("mach", Selection::all(), sizeof buf).find("mach declares no bounds") !=
        std::string::npos);
  CHECK(refused("cl", Selection::all(), sizeof buf).find("no parameter or array \"cl\"") !=
        std::string::npos);
  CHECK(refused("nothing", Selection::all(), sizeof buf).find("no parameter") != std::string::npos);
  CHECK(refused("x", Selection::list({6}), sizeof buf).find("outside the 6 positions") !=
        std::string::npos);
  CHECK(refused("x", Selection::list({3, 1}), sizeof buf).find("strictly increasing") !=
        std::string::npos);
  CHECK(refused("x", Selection::range(4, 9), sizeof buf).find("outside the 6 positions") !=
        std::string::npos);
  CHECK(refused("x", Selection::all(), sizeof(double)).find("the buffer holds 8 bytes") !=
        std::string::npos);
  r.reset();
  {
    File f = File::open_write(path);
    f.replace_attr("/x", "upper", AttrValue::real(-1.0));     // below lower
    f.replace_attr("/n", "upper", AttrValue::text("4"));      // a bound that is not a number
  }
  r = Reader::open(path);
  CHECK(refused("x", Selection::all(), sizeof buf).compare(0, 5, "E16: ") == 0);
  CHECK(refused("n", Selection::all(), sizeof buf).compare(0, 5, "E16: ") == 0);
  r.reset();
  if (!std::getenv("GAMUT_KEEP")) std::remove(path.c_str());
}

Array array(const std::string& name, const std::string& role, const std::string& units,
            std::int64_t length) {
  Array a;
  a.name = name;
  a.role = role;
  a.units = units;
  a.length = length;
  return a;
}

std::vector<std::string> rules_of(const Report& rep) {
  std::vector<std::string> out;
  for (const auto& f : rep.findings) out.push_back(f.rule + " " + f.path + ": " + f.message);
  return out;
}

bool has_rule(const Report& rep, const std::string& rule, const std::string& path) {
  for (const auto& f : rep.findings) {
    if (f.rule == rule && f.path == path) return true;
  }
  return false;
}

// Arrays (spec section 3.9): written in batches and appended, read by row
// and by value, measured against their bounds, copied, and checked.
void test_arrays_in_a_data_file() {
  const std::string path = "wr_arrays.gamut";
  std::remove(path.c_str());
  {
    auto w = Writer::create(path, "tests", "", "fixed");
    w->declare_parameter(param("mach", "condition", "1"));
    Array wall = array("wall_t", "condition", "K", 3);
    wall.lower = 200.0;
    wall.upper = 400.0;
    w->declare_array(wall);
    Array plies = array("plies", "design", "1", 2);
    plies.dtype = DType::Int64;
    w->declare_array(plies);
    w->declare_result(scalar("q", "W m-2"));
    // Refusals before any run: names, roles, lengths, dtypes, bounds.
    CHECK(rule_of([&] { w->declare_array(array("mach", "design", "1", 2)); }) == "E8");
    CHECK(rule_of([&] { w->declare_array(array("gamut_x", "design", "1", 2)); }) == "E8");
    CHECK(rule_of([&] { w->declare_array(array("t", "time", "s", 2)); }) == "error");
    CHECK(rule_of([&] { w->declare_array(array("z", "design", "1", 0)); }) == "E5");
    CHECK(rule_of([&] { w->declare_array(array("z", "design", "1", std::int64_t(1) << 62)); }) == "E26");
    CHECK(rule_of([&] { w->declare_array(array("z", "design", "1", std::int64_t(1) << 30)); }) == "E26");
    CHECK(rule_of([&] { w->declare_array(array("z", "design", "parsec^", 2)); }) == "E7");
    Array f32a = array("z", "design", "1", 2);
    f32a.dtype = DType::Float32;
    CHECK(rule_of([&] { w->declare_array(f32a); }) == "E4");
    Array half = array("z", "design", "1", 2);
    half.lower = 0.0;
    CHECK(rule_of([&] { w->declare_array(half); }) == "E16");
    Batch b;
    b.runs = 2;
    b.values["mach"] = f64({0.5, 0.6});
    b.values["wall_t"] = f64({300, 310, 320, 330, 340, 350});
    const std::vector<std::int64_t> p = {4, 5, 6, 7};
    b.values["plies"] = Column::of(DType::Int64, p.data(), 4);
    b.values["q"] = f64({1.0, 2.0});
    // A count that is not runs x length, a missing value and text are
    // refused, and the refused batch writes nothing.
    Batch short_b = b;
    short_b.values["wall_t"] = f64({300, 310, 320, 330, 340});
    CHECK(rule_of([&] { w->add_runs(short_b); }) == "E5");
    Batch nan_b = b;
    nan_b.values["wall_t"] = f64({300, 310, 320, 330, std::nan(""), 350});
    CHECK(rule_of([&] { w->add_runs(nan_b); }) == "E5");
    Batch none_b = b;
    none_b.values.erase("plies");
    CHECK(rule_of([&] { w->add_runs(none_b); }) == "E2");
    Batch text_b = none_b;
    text_b.names["plies"] = {"a", "b"};
    CHECK(rule_of([&] { w->add_runs(text_b); }) == "E2");
    CHECK(w->add_runs(b) == 0);
    // A second batch, one run, outside the bounds.
    Batch c;
    c.runs = 1;
    c.values["mach"] = f64({0.7});
    c.values["wall_t"] = f64({150, 300, 450});
    const std::vector<std::int64_t> p1 = {8, 9};
    c.values["plies"] = Column::of(DType::Int64, p1.data(), 2);
    c.values["q"] = f64({3.0});
    w->add_runs(c);
    w->close();
  }
  {
    // On disk: the role word and the values' own fixed scale.
    File f = File::open_read(path);
    for (const auto& a : f.attributes("/wall_t")) {
      if (a.name == "role") CHECK(a.value.as_text() == "condition_array");
    }
    const DsetInfo d = f.dataset_info("/wall_t", false);
    CHECK(d.shape.size() == 2 && d.shape[0] == 3 && d.shape[1] == 3);
    CHECK(d.maxshape.size() == 2 && d.maxshape[0] == H5S_UNLIMITED && d.maxshape[1] == 3);
    const DsetInfo s = f.dataset_info("/gamut_wall_t_d1");
    CHECK(s.is_scale && s.shape.size() == 1 && s.shape[0] == 3 && s.maxshape[0] == 3);
  }
  const Report clean = validate_file(path);
  CHECK(clean.errors() == 0);
  CHECK(has_rule(clean, "W4", "wall_t"));
  for (const auto& x : clean.findings) {
    if (x.rule == "W4") CHECK(x.message == "row 2, value 0 is outside the bounds [200, 400]");
  }
  if (clean.errors() != 0) {
    for (const auto& line : rules_of(clean)) std::fprintf(stderr, "  %s\n", line.c_str());
  }
  {
    auto r = Reader::open(path);
    CHECK(r->names("arrays") == std::vector<std::string>({"plies", "wall_t"}));
    CHECK(r->names("parameters") == std::vector<std::string>({"mach"}));
    std::map<std::string, std::string> d;
    for (const auto& kv : r->describe("wall_t")) d[kv.first] = kv.second;
    CHECK(d["kind"] == "array" && d["role"] == "condition" && d["units"] == "K" &&
          d["length"] == "3" && d["dtype"] == "float64" && d["lower"] == "200" &&
          d["upper"] == "400");
    CHECK(r->shape("wall_t", Selection::all(), Selection::all()) == std::vector<std::int64_t>({3, 3}));
    CHECK(read_f64(*r, "wall_t") ==
          std::vector<double>({300, 310, 320, 330, 340, 350, 150, 300, 450}));
    CHECK(read_f64(*r, "wall_t", Selection::list({0, 2}), Selection::list({2})) ==
          std::vector<double>({320, 450}));
    CHECK(read_i64(*r, "plies", Selection::range(1, 3)) == std::vector<std::int64_t>({6, 7, 8, 9}));
    std::vector<double> out(9);
    r->outside("wall_t", Selection::all(), out.data(), out.size() * 8);
    CHECK(out == std::vector<double>({0, 0, 0, 0, 0, 0, -50, 0, 50}));
    CHECK(rule_of([&] { r->outside("plies", Selection::all(), out.data(), out.size() * 8); }) ==
          "error");
    // where compares one number per run; an array is refused by name.
    std::string msg;
    try {
      select_rows(*r, "wall_t > 3");
    } catch (const gamut_core::Error& e) {
      msg = e.what();
    }
    CHECK(msg.find("is an array") != std::string::npos);
  }
  // Appending in a session grows the array with the rows; a file whose
  // array differs is refused.
  {
    auto w = Writer::open_append(path);
    Batch c;
    c.runs = 1;
    c.values["mach"] = f64({0.8});
    c.values["wall_t"] = f64({301, 302, 303});
    const std::vector<std::int64_t> p1 = {10, 11};
    c.values["plies"] = Column::of(DType::Int64, p1.data(), 2);
    c.values["q"] = f64({4.0});
    CHECK(w->add_runs(c) == 3);
    w->close();
  }
  {
    auto r = Reader::open(path);
    CHECK(read_f64(*r, "wall_t", Selection::list({3})) == std::vector<double>({301, 302, 303}));
  }
  CHECK(validate_file(path).errors() == 0);
  const std::string copy = "wr_arrays_copy.gamut", part = "wr_arrays_part.gamut",
                    other = "wr_arrays_other.gamut";
  for (const auto& p : {copy, part, other}) std::remove(p.c_str());
  write_copy_file(path, copy);
  extract_file(path, part, Selection::list({1, 3}));
  {
    auto r = Reader::open(part);
    CHECK(read_f64(*r, "wall_t") == std::vector<double>({330, 340, 350, 301, 302, 303}));
    CHECK(read_i64(*r, "row") == std::vector<std::int64_t>({1, 3}));
    auto c = Reader::open(copy);
    CHECK(read_i64(*c, "plies") == read_i64(*Reader::open(path), "plies"));
  }
  CHECK(validate_file(copy).errors() == 0 && validate_file(part).errors() == 0);
  CHECK(append_file(copy, part) == 2);
  {
    auto w = Writer::create(other, "tests", "", "fixed");
    w->declare_parameter(param("mach", "condition", "1"));
    w->declare_array(array("wall_t", "condition", "K", 4));
    Array plies = array("plies", "design", "1", 2);
    plies.dtype = DType::Int64;
    w->declare_array(plies);
    w->declare_result(scalar("q", "W m-2"));
    w->close();
  }
  std::string why;
  try {
    append_file(path, other);
  } catch (const gamut_core::Error& e) {
    why = e.what();
  }
  CHECK(why.find("the array wall_t") != std::string::npos);
  if (!std::getenv("GAMUT_KEEP")) {
    for (const auto& p : {path, copy, part, other}) std::remove(p.c_str());
  }
}

// A file broken by hand: every new rule reports where it should.
void test_array_rules() {
  const std::string path = "wr_array_rules.gamut";
  std::remove(path.c_str());
  {
    auto w = Writer::create(path, "tests", "", "fixed");
    w->declare_parameter(param("mach", "condition", "1"));
    Array a = array("prof", "design", "m", 2);
    a.lower = 0.0;
    a.upper = 1.0;
    w->declare_array(a);
    Result d = scalar("dq", "1");
    d.relation.of = "q";
    d.relation.with_respect_to = "prof";
    w->declare_result(scalar("q", "1"));
    w->declare_result(d);
    CHECK(rule_of([&] { w->add_runs(Batch{}); }) == "E12");
    w->abandon(true);
  }
  {
    auto w = Writer::create(path, "tests", "", "fixed");
    w->declare_parameter(param("mach", "condition", "1"));
    Array a = array("prof", "design", "m", 2);
    a.lower = 0.0;
    a.upper = 1.0;
    w->declare_array(a);
    Batch b;
    b.runs = 2;
    b.values["mach"] = f64({0.1, 0.2});
    b.values["prof"] = f64({0.1, 0.2, 0.3, 0.4});
    w->add_runs(b);
    w->close();
  }
  CHECK(validate_file(path).findings.empty());
  {
    File f = File::open_write(path);
    const double missing = std::nan("");
    f.write("/prof", DType::Float64, {1, 1}, {1, 1}, &missing);
    f.write_attr("/prof", "run_group", AttrValue::text("x"));
  }
  Report rep = validate_file(path);
  CHECK(has_rule(rep, "E5", "prof"));
  CHECK(has_rule(rep, "E15", "prof"));
  {
    File f = File::open_write(path);
    f.replace_attr("/prof", "role", AttrValue::text("time_array"));
  }
  rep = validate_file(path);
  CHECK(has_rule(rep, "W5", "prof") && rep.errors() == 0);
  {
    // A reader of this version ignores an unknown role, as one of an earlier
    // version ignores an array.
    auto r = Reader::open(path);
    CHECK(r->names("arrays").empty());
  }
  {
    File f = File::open_write(path);
    f.replace_attr("/prof", "role", AttrValue::text("design_array"));
  }
  {
    hid_t h = H5Fopen(path.c_str(), H5F_ACC_RDWR, H5P_DEFAULT);
    CHECK(H5Adelete_by_name(h, "/prof", "run_group", H5P_DEFAULT) >= 0);
    H5Fclose(h);
  }
  {
    // What a library before arrays leaves when it appends: the array one
    // row short. Reading it and appending to it are refused (E5), by name.
    hid_t h = H5Fopen(path.c_str(), H5F_ACC_RDWR, H5P_DEFAULT);
    hid_t d = H5Dopen2(h, "/prof", H5P_DEFAULT);
    const hsize_t shorter[2] = {1, 2};
    CHECK(H5Dset_extent(d, shorter) >= 0);
    H5Dclose(d);
    H5Fclose(h);
    auto r = Reader::open(path);
    std::string why;
    try {
      read_f64(*r, "prof");
    } catch (const gamut_core::Error& e) {
      why = e.rule() + ": " + e.what();
    }
    CHECK(why.find("E5: prof holds 1 rows and the file 2") == 0);
    r.reset();
    CHECK(rule_of([&] { Writer::open_append(path); }) == "E5");
  }
  if (!std::getenv("GAMUT_KEEP")) std::remove(path.c_str());
}

// A model of an array: nearest reads it value by value; evaluation takes it
// as rows x length, reports values outside the domain, and writes it back.
void test_array_model_and_evaluation() {
  const std::string model = "wr_array_model.gamut", out = "wr_array_eval.gamut";
  for (const auto& p : {model, out}) std::remove(p.c_str());
  Nearest nm;
  nm.columns = {"mach", "prof"};
  nm.widths = {1, 2};
  nm.widths_stored = true;
  nm.lower = {0.0, 0.0};
  nm.upper = {1.0, 10.0};
  nm.points = 2;
  nm.values = 3;
  nm.x = {0.5, 0.0, 0.0,     // point 0
          0.5, 10.0, 10.0};  // point 1
  std::vector<unsigned char> o(16);
  const double ov[2] = {1.0, 2.0};
  std::memcpy(o.data(), ov, 16);
  nm.outputs["q"] = Value::numbers(DType::Float64, {2}, o);
  {
    auto w = Writer::create_model(model, "tests", "", "fixed");
    Parameter mach = param("mach", "condition", "1");
    mach.lower = 0.0;
    mach.upper = 1.0;
    w->declare_parameter(mach);
    Array prof = array("prof", "design", "m", 2);
    CHECK(rule_of([&] { w->declare_array(prof); }) == "E16");
    prof.lower = 0.0;
    prof.upper = 10.0;
    w->declare_array(prof);
    Result q = scalar("q", "1");
    q.model = "nn";
    q.output = "q";
    w->declare_result(q);
    Nearest wrong = nm;
    wrong.widths = {1, 1};
    wrong.values = 2;
    wrong.x = {0.5, 0.0, 0.5, 10.0};
    CHECK(rule_of([&] { w->add_model("nn", "nearest", {"mach", "prof"}, nearest_numbers(wrong), ""); }) ==
          "E17");
    w->add_model("nn", "nearest", {"mach", "prof"}, nearest_numbers(nm), "");
    w->close();
  }
  const Report mrep = validate_file(model);
  CHECK(mrep.errors() == 0);
  if (mrep.errors() != 0) {
    for (const auto& line : rules_of(mrep)) std::fprintf(stderr, "  %s\n", line.c_str());
  }
  {
    auto r = Reader::open(model);
    Evaluation ev(*r, 3, out);
    ev.values("mach", f64({0.5, 0.5, 0.5}));
    // length x rows is refused: 2 x 3 is not 3 x 2.
    CHECK(rule_of([&] { ev.values("prof", f64({1, 2, 3, 4, 5, 6}), 2); }) == "E5");
    CHECK(rule_of([&] { ev.values("prof", f64({1, 2, 3, 4, 5})); }) == "E5");
    ev.values("prof", f64({1, 2, 9, 9, 4, 12}), 3);
    ev.ready();
    CHECK(ev.warnings().size() == 1 &&
          ev.warnings()[0].find("prof is outside the model's domain [0, 10] in 1 of 3 rows (1 value)") !=
              std::string::npos);
    CHECK(ev.input_shape("prof") == std::vector<std::int64_t>({3, 2}));
    ev.finish();
  }
  {
    auto r = Reader::open(out);
    CHECK(read_f64(*r, "q") == std::vector<double>({1.0, 2.0, 2.0}));
    CHECK(read_f64(*r, "prof") == std::vector<double>({1, 2, 9, 9, 4, 12}));
    std::map<std::string, std::string> d;
    for (const auto& kv : r->describe("prof")) d[kv.first] = kv.second;
    CHECK(d["kind"] == "array" && d["length"] == "2" && !d["upper"].empty());
  }
  const Report erep = validate_file(out);
  CHECK(erep.errors() == 0 && has_rule(erep, "W4", "prof"));
  // Nearest's numbers without widths read as one value per column.
  Nearest flat = nm;
  flat.columns = {"a", "b"};
  flat.widths_stored = false;
  flat.widths = {1, 1};
  flat.values = 2;
  flat.x = {0.0, 0.0, 1.0, 1.0};
  CHECK(nearest_from(nearest_numbers(flat)).widths == std::vector<std::int64_t>({1, 1}));
  CHECK(nearest_numbers(flat).count("widths") == 0);
  Nearest zero = nm;
  zero.widths = {1, 0};
  CHECK(rule_of([&] { nearest_from(nearest_numbers(zero)); }) == "E17");
  if (!std::getenv("GAMUT_KEEP")) {
    for (const auto& p : {model, out}) std::remove(p.c_str());
  }
}

// A file of another major format version is refused by reading and by
// appending alike (spec section 17), and appending changes nothing first.
void test_other_major_version() {
  const std::string path = "wr_major.gamut";
  {
    auto w = Writer::create(path, "tests", "", "fixed");
    w->declare_result(scalar("cl", "1"));
    w->close();
  }
  {
    File f = File::open_write(path);
    f.replace_attr("/", "format", AttrValue::text("gamut/2"));
  }
  const std::string before = file_bytes(path);
  CHECK(rule_of([&] { Reader::open(path); }) == "E1");
  CHECK(rule_of([&] { Writer::open_append(path); }) == "E1");
  CHECK(file_bytes(path) == before);
  std::remove(path.c_str());
}

bool exists(const std::string& path) { return std::ifstream(path).good(); }

void detach_row_scale(const File& f, const char* path) {
  const hid_t d = H5Dopen2(f.get(), path, H5P_DEFAULT);
  const hid_t row = H5Dopen2(f.get(), "/row", H5P_DEFAULT);
  CHECK(H5DSdetach_scale(d, row, 0) >= 0);
  H5Dclose(row);
  H5Dclose(d);
}

// A table whose scalar result keeps its values in a file outside it
// (HDF5 external storage), as a crafted file could: nothing reads that
// file, and appending neither creates nor changes it, nor the table.
void test_values_stored_outside() {
  const std::string path = "wr_outside.gamut";
  const std::string outside = "wr_outside.raw";
  std::remove(outside.c_str());
  {
    auto w = Writer::create(path, "tests", "", "fixed");
    w->declare_parameter(param("x", "design", "1"));
    w->declare_result(scalar("y", "1"));
    w->close();
  }
  {
    File f = File::open_write(path);
    detach_row_scale(f, "/y");
    CHECK(H5Ldelete(f.get(), "/y", H5P_DEFAULT) >= 0);
    const hsize_t zero = 0, unlimited = H5S_UNLIMITED;
    const hid_t space = H5Screate_simple(1, &zero, &unlimited);
    const hid_t dcpl = H5Pcreate(H5P_DATASET_CREATE);
    H5Pset_external(dcpl, outside.c_str(), 0, H5F_UNLIMITED);
    const hid_t d = H5Dcreate2(f.get(), "/y", H5T_IEEE_F64LE, space, H5P_DEFAULT, dcpl,
                               H5P_DEFAULT);
    CHECK(d >= 0);
    const hid_t row = H5Dopen2(f.get(), "/row", H5P_DEFAULT);
    CHECK(H5DSattach_scale(d, row, 0) >= 0);
    H5Dclose(row);
    H5Dclose(d);
    H5Pclose(dcpl);
    H5Sclose(space);
    f.write_attr("/y", "role", AttrValue::text("scalar"));
    f.write_attr("/y", "units", AttrValue::text("1"));
  }
  const std::string before = file_bytes(path);
  CHECK(rule_of([&] { Writer::open_append(path); }) == "E22");
  CHECK(file_bytes(path) == before);
  CHECK(!exists(outside));
  const Report report = validate_file(path);
  bool e22 = false;
  for (const auto& finding : report.findings) e22 = e22 || finding.rule == "E22";
  CHECK(e22);
  CHECK(rule_of([&] { Reader::open(path); }) == "E22");
  CHECK(!exists(outside));
  std::remove(path.c_str());
}

// The validator looks for values stored outside the file under /private
// too, since copying a file reads its private records.
void test_private_values_stored_outside() {
  const std::string path = "wr_outside_private.gamut";
  const std::string outside = "wr_outside_private.raw";
  std::remove(outside.c_str());
  {
    auto w = Writer::create(path, "tests", "", "fixed");
    w->declare_parameter(param("x", "design", "1"));
    w->close();
  }
  {
    File f = File::open_write(path);
    const hid_t g = H5Gcreate2(f.get(), "/private", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    const hsize_t four = 4;
    const hid_t space = H5Screate_simple(1, &four, nullptr);
    const hid_t dcpl = H5Pcreate(H5P_DATASET_CREATE);
    H5Pset_external(dcpl, outside.c_str(), 0, H5F_UNLIMITED);
    const hid_t d = H5Dcreate2(g, "record", H5T_STD_U8LE, space, H5P_DEFAULT, dcpl, H5P_DEFAULT);
    CHECK(d >= 0);
    H5Dclose(d);
    H5Pclose(dcpl);
    H5Sclose(space);
    H5Gclose(g);
  }
  bool e22 = false;
  for (const auto& finding : validate_file(path).findings) {
    e22 = e22 || (finding.rule == "E22" && finding.path.find("private") != std::string::npos);
  }
  CHECK(e22);
  CHECK(!exists(outside));
  std::remove(path.c_str());
}

// A run-table column grows with each run, so appending refuses one that
// cannot grow (E25) before writing anything.
// What is left beside a file by its append sessions: the lock file and
// the copies.
std::vector<std::string> beside(const std::string& path) {
  std::vector<std::string> out;
  const std::filesystem::path p = std::filesystem::absolute(path);
  const std::string prefix = p.filename().string() + ".appending";
  for (const auto& e : std::filesystem::directory_iterator(p.parent_path())) {
    const std::string name = e.path().filename().string();
    if (name.compare(0, prefix.size(), prefix) == 0) out.push_back(name);
  }
  return out;
}

void test_append_needs_growable_columns() {
  const std::string path = "wr_fixed.gamut";
  {
    auto w = Writer::create(path, "tests", "", "fixed");
    w->declare_result(scalar("y", "1"));
    w->close();
  }
  {
    File f = File::open_write(path);
    detach_row_scale(f, "/y");
    CHECK(H5Ldelete(f.get(), "/y", H5P_DEFAULT) >= 0);
    f.create_dataset("/y", DType::Float64, 0, {0}, {0}, {}, {});
    const hid_t d = H5Dopen2(f.get(), "/y", H5P_DEFAULT);
    const hid_t row = H5Dopen2(f.get(), "/row", H5P_DEFAULT);
    CHECK(H5DSattach_scale(d, row, 0) >= 0);
    H5Dclose(row);
    H5Dclose(d);
    f.write_attr("/y", "role", AttrValue::text("scalar"));
    f.write_attr("/y", "units", AttrValue::text("1"));
  }
  const std::string before = file_bytes(path);
  CHECK(rule_of([&] { Writer::open_append(path); }) == "E25");
  CHECK(file_bytes(path) == before);
  CHECK(beside(path).empty());   // a refusal makes no copy and keeps no lock
  std::remove(path.c_str());
}

void add_xy(Writer& w, double x) {
  Batch b;
  b.runs = 1;
  b.values["x"] = f64({x});
  b.values["y"] = f64({2 * x});
  w.add_runs(b);
}

// Spec section 11.5: an append session writes a copy that replaces the file
// on close; until then the file is as it was and readable, a second session
// is refused, and a session given up leaves nothing behind.
void test_append_sessions() {
  const std::string path = "wr_session.gamut";
  std::remove(path.c_str());
  {
    auto w = Writer::create(path, "tests", "", "fixed");
    w->declare_parameter(param("x", "design", "1"));
    w->declare_result(scalar("y", "1"));
    add_xy(*w, 1.0);
    add_xy(*w, 2.0);
    w->close();
  }
  const std::string before = file_bytes(path);
  {
    auto w = Writer::open_append(path);
    add_xy(*w, 3.0);
    w->flush();
    CHECK(file_bytes(path) == before);
    CHECK(Reader::open(path)->schema().rows == 2);   // readers keep the file
    std::string message;
    try {
      Writer::open_append(path);
    } catch (const gamut_core::Error& e) {
      message = e.what();
    }
    CHECK(message.find("being appended to by another session") != std::string::npos);
    w->close();
  }
  CHECK(Reader::open(path)->schema().rows == 3);
  CHECK(beside(path).empty());
  CHECK(validate_file(path).findings.empty());

  // Given up: the file as it was, and nothing beside it.
  const std::string three = file_bytes(path);
  {
    auto w = Writer::open_append(path);
    add_xy(*w, 4.0);
    w->abandon(false);
  }
  CHECK(file_bytes(path) == three);
  CHECK(beside(path).empty());

  // What a stopped session left goes with the next session; other names stay.
  for (const char* name : {".appending", ".appending-0123abcd", ".appending-keep"}) {
    std::ofstream(path + name) << "left";
  }
  {
    auto w = Writer::open_append(path);
    add_xy(*w, 5.0);
    w->close();
  }
  CHECK(beside(path) == std::vector<std::string>({path + ".appending-keep"}));
  CHECK(Reader::open(path)->schema().rows == 4);
  std::remove((path + ".appending-keep").c_str());

#if !defined(_WIN32)
  // Through a symbolic link: the file it names is replaced, the link kept.
  const std::string link = "wr_session_link.gamut";
  std::remove(link.c_str());
  std::filesystem::create_symlink(path, link);
  {
    auto w = Writer::open_append(link);
    add_xy(*w, 6.0);
    w->close();
  }
  CHECK(std::filesystem::is_symlink(link));
  CHECK(Reader::open(path)->schema().rows == 5);
  CHECK(beside(path).empty() && beside(link).empty());
  std::remove(link.c_str());
  // The file keeps its permissions.
  std::filesystem::permissions(path, std::filesystem::perms::owner_read |
                                         std::filesystem::perms::owner_write |
                                         std::filesystem::perms::group_read);
  {
    auto w = Writer::open_append(path);
    add_xy(*w, 7.0);
    w->close();
  }
  CHECK(std::filesystem::status(path).permissions() ==
        (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write |
         std::filesystem::perms::group_read));

  // A rename that fails (here a folder made read-only before the close)
  // leaves the file as it was; closing again retries, and giving up removes
  // the copy.
  namespace sfs = std::filesystem;
  const sfs::path folder = sfs::absolute("wr_session_dir");
  sfs::remove_all(folder);
  sfs::create_directory(folder);
  const std::string inner = (folder / "s.gamut").string();
  sfs::copy_file(path, inner);
  const sfs::perms open_folder = sfs::status(folder).permissions();
  const sfs::perms shut = sfs::perms::owner_read | sfs::perms::owner_exec;
  bool writable_anyway = false;
  for (const bool retry : {true, false}) {
    const std::string before_close = file_bytes(inner);
    auto w = Writer::open_append(inner);
    add_xy(*w, 8.0);
    sfs::permissions(folder, shut);
    writable_anyway = ::access(folder.string().c_str(), W_OK) == 0;   // root ignores modes
    std::string message;
    try {
      w->close();
    } catch (const gamut_core::Error& e) {
      message = e.what();
    }
    sfs::permissions(folder, open_folder);
    if (writable_anyway) break;
    CHECK(message.find("is unchanged: close again to retry") != std::string::npos);
    CHECK(file_bytes(inner) == before_close);
    CHECK(rule_of([&] { add_xy(*w, 9.0); }) == "error");   // finished: no more runs
    if (retry) {
      w->close();
      CHECK(Reader::open(inner)->schema().rows == 7);
    } else {
      w->abandon(false);
      CHECK(file_bytes(inner) == before_close);
    }
    CHECK(beside(inner).empty());
  }
  sfs::remove_all(folder);
#endif
  std::remove(path.c_str());
}

// The threaded reader given more selections than a dataset has axes falls
// back to the serial read, which refuses it, rather than index past them.
// Many sources in one session (append_files): the result of appending
// them one by one, one copy of the destination, all or none, and an error
// that names its source.
void xy_table(const std::string& path, std::vector<double> xs, const std::string& model = "") {
  std::remove(path.c_str());
  auto w = Writer::create(path, "tests", "", "fixed");
  if (!model.empty()) w->set_attribute("evaluated_from", model);
  w->declare_parameter(param("x", "design", "1"));
  w->declare_result(scalar("y", "1"));
  for (const double x : xs) add_xy(*w, x);
  w->close();
}

// A mesh per member: rows of `members`, each new member with geometry
// scaled by `scales`.
void member_file(const std::string& path, std::vector<std::string> members,
                 std::vector<double> scales) {
  std::remove(path.c_str());
  auto w = Writer::create(path, "tests", "shared", "group:member");
  w->declare_label("member", "group", {});
  w->declare_parameter(param("mach", "condition", "1"));
  w->declare_coordinates("m", DType::Float64, 2);
  w->declare_result(field("p", "node", "Pa"));
  Geometry cells = grid(3, 3);
  cells.points = Column();
  w->set_mesh(cells);
  Batch b;
  b.runs = static_cast<std::int64_t>(members.size());
  b.names["member"] = members;
  b.values["mach"] = f64(std::vector<double>(members.size(), 5.0));
  b.values["p"] = f64(std::vector<double>(9 * members.size(), 1.0));
  for (std::size_t i = 0; i < members.size(); ++i) {
    if (!b.member_geometry.count(members[i])) {
      b.member_geometry[members[i]] = grid(3, 3, scales[i], false);
    }
  }
  w->add_runs(b);
  w->close();
}

std::string refusal(const std::function<void()>& f) {
  try {
    f();
  } catch (const gamut_core::Error& e) {
    return e.what();
  }
  return "";
}

#if !defined(_WIN32)
// One run of a parameter and an array of 4096 values that do not compress.
void add_wide_run(Writer& w, std::uint64_t& seed) {
  std::vector<double> values(4096);
  for (double& v : values) {
    seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
    v = static_cast<double>(seed >> 11);
  }
  Batch b;
  b.runs = 1;
  b.values["x"] = f64({1.0});
  b.values["w"] = f64(values);
  w.add_runs(b);
}

// The tests below each run a writer that fails in a process of its own:
// this program started again with the arguments `--child NAME ARGS`.
// HDF5 cannot free a file whose last close failed: its metadata cache stays
// allocated (about 0.7 MB for these files) until the process ends. A leak
// checker run on these children is therefore told to pass over memory
// allocated inside HDF5, and only there; in every other process of this
// program it reports all of it.
// This program's file, asked of the system: the name it was started by may
// have been found on PATH. Empty where there is no way to ask.
std::string this_program() {
#if defined(__APPLE__)
  std::uint32_t size = 0;
  _NSGetExecutablePath(nullptr, &size);
  std::string path(size, '\0');
  if (_NSGetExecutablePath(path.data(), &size) != 0) return std::string();
  path.resize(std::strlen(path.c_str()));
  return path;
#else
  std::error_code ec;
  const std::filesystem::path path = std::filesystem::read_symlink("/proc/self/exe", ec);
  return ec ? std::string() : path.string();
#endif
}

extern "C" char** environ;

int run_child(const std::vector<std::string>& args) {
  const std::string program = this_program();
  const std::string rules = std::filesystem::absolute("wr_child_leaks.supp").string();
  std::ofstream(rules) << "leak:^H5\n";
  // The child's arguments and environment are made before the fork: between
  // fork and exec a process may call only what is safe in a signal handler.
  std::vector<std::string> all = {program, "--child"};
  all.insert(all.end(), args.begin(), args.end());
  std::vector<char*> argv;
  for (std::string& a : all) argv.push_back(a.data());
  argv.push_back(nullptr);
  const char* given = std::getenv("LSAN_OPTIONS");
  std::string options = std::string("LSAN_OPTIONS=") + (given ? std::string(given) + ":" : "") +
                        "suppressions=" + rules + ":print_suppressions=0";
  std::vector<char*> envp;
  for (char** e = environ; *e != nullptr; ++e) {
    if (std::strncmp(*e, "LSAN_OPTIONS=", 13) != 0) envp.push_back(*e);
  }
  envp.push_back(options.data());
  envp.push_back(nullptr);
  std::fflush(stdout);
  std::fflush(stderr);
  const pid_t child = fork();
  if (child == 0) {
    execve(program.c_str(), argv.data(), envp.data());
    _exit(7);
  }
  int status = -1;
  if (child > 0) waitpid(child, &status, 0);
  std::remove(rules.c_str());
  return status;
}

// A process may not grow a file past `limit` bytes, as on a full disk.
void limit_file_size(rlim_t limit) {
  signal(SIGXFSZ, SIG_IGN);   // a write past the limit fails with EFBIG
  const struct rlimit rl = {limit, limit};
  if (setrlimit(RLIMIT_FSIZE, &rl) != 0) std::_Exit(6);
}

// The child `write`: under a limit, creates `path`, or appends to it, with
// 40 runs of 32 KB each. Leaves with 0 when the file was written, 3 after
// an Error that says what became of the file, 4 after an Error that does
// not, and 5 after anything else thrown.
int child_write(const std::string& path, bool append, rlim_t limit) {
  limit_file_size(limit);
  int code = 0;
  try {
    std::unique_ptr<Writer> w;
    try {
      if (append) {
        w = Writer::open_append(path);
      } else {
        w = Writer::create(path, "tests", "", "fixed");
        w->declare_parameter(param("x", "condition", "1"));
        w->declare_array(array("w", "condition", "1", 4096));
      }
      std::uint64_t seed = 1;
      for (int i = 0; i < 40; ++i) add_wide_run(*w, seed);
      w->close();
    } catch (const gamut_core::Error& e) {
      const std::string said = e.what();
      const bool tells = append ? said.find("is unchanged") != std::string::npos
                                : said.find("was removed") != std::string::npos;
      code = tells ? 3 : 4;
      if (!tells) std::fprintf(stderr, "limit %lld: %s\n", static_cast<long long>(limit), e.what());
    }
    // The writer goes here, as a program that caught the error would let it.
  } catch (...) {
    code = 5;
  }
  return code;   // HDF5 releases what it still holds as the process ends
}

int write_under_limit(const std::string& path, bool append, rlim_t limit) {
  return run_child({"write", path, append ? "append" : "new", std::to_string(limit)});
}

// A write the disk has no room for is refused with an Error, the process
// goes on, and the destination is as it was: no new file, or the file
// appended to with its bytes unchanged and nothing left beside it.
void test_write_without_room() {
  const std::string path = "wr_no_room.gamut";
  const std::vector<rlim_t> limits = {0, 1 << 10, 4 << 10, 16 << 10, 64 << 10, 256 << 10, 1 << 20, 8 << 20};
  for (const rlim_t limit : limits) {
    const bool room = limit >= (8 << 20);   // the whole file is about 1.3 MB
    std::remove(path.c_str());
    int status = write_under_limit(path, false, limit);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == (room ? 0 : 3));
    CHECK(std::filesystem::exists(path) == room);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != (room ? 0 : 3)) {
      std::fprintf(stderr, "new file, limit %lld: wait status 0x%x\n",
                   static_cast<long long>(limit), static_cast<unsigned>(status));
    }

    std::remove(path.c_str());
    {
      auto w = Writer::create(path, "tests", "", "fixed");
      w->declare_parameter(param("x", "condition", "1"));
      w->declare_array(array("w", "condition", "1", 4096));
      std::uint64_t seed = 7;
      add_wide_run(*w, seed);
      w->close();
    }
    const std::string before = file_bytes(path);
    status = write_under_limit(path, true, limit);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == (room ? 0 : 3));
    CHECK(beside(path).empty());
    if (room) {
      CHECK(Reader::open(path)->schema().rows == 41);
    } else {
      CHECK(file_bytes(path) == before);
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != (room ? 0 : 3)) {
      std::fprintf(stderr, "append, limit %lld: wait status 0x%x\n",
                   static_cast<long long>(limit), static_cast<unsigned>(status));
    }
  }
  std::remove(path.c_str());
}

// In the folder wr_made/a of `home`, creates rel.gamut by that name, then
// moves to wr_made/b, which holds an unrelated file of the same name.
const char kUnrelated[] = "an unrelated file the writer never made\n";
std::unique_ptr<Writer> create_then_move(const std::filesystem::path& home) {
  namespace fs = std::filesystem;
  fs::remove_all(home / "wr_made");
  fs::create_directories(home / "wr_made" / "a");
  fs::create_directories(home / "wr_made" / "b");
  std::ofstream(home / "wr_made" / "b" / "rel.gamut") << kUnrelated;
  fs::current_path(home / "wr_made" / "a");
  auto w = Writer::create("rel.gamut", "tests", "", "fixed");
  w->declare_parameter(param("x", "condition", "1"));
  w->declare_array(array("w", "condition", "1", 4096));
  fs::current_path(home / "wr_made" / "b");
  return w;
}

// The child `moved`: the file is given up because the disk has no room.
// Leaves with 2 when the error names the file made, 3 when it names another.
int child_moved(const std::filesystem::path& home) {
  int code = 0;
  try {
    auto w = create_then_move(home);
    limit_file_size(256 << 10);
    try {
      std::uint64_t seed = 1;
      for (int i = 0; i < 40; ++i) add_wide_run(*w, seed);
      w->close();
    } catch (const gamut_core::Error& e) {
      const std::string made = (home / "wr_made" / "a" / "rel.gamut").string();
      code = std::string(e.what()).find("\"" + made + "\" was removed") != std::string::npos ? 2 : 3;
    }
  } catch (...) {
    code = 5;
  }
  return code;
}

// A new file that is given up is the file the writer made, also when it
// was named relative to a folder the program has since left, and a file of
// the same name in the folder it is in now stays.
void test_given_up_file_is_the_one_created() {
  namespace fs = std::filesystem;
  const fs::path home = fs::current_path();
  // Given up on purpose.
  {
    auto w = create_then_move(home);
    w->abandon(true);
    fs::current_path(home);
  }
  CHECK(!fs::exists("wr_made/a/rel.gamut"));
  CHECK(file_bytes("wr_made/b/rel.gamut") == kUnrelated);

  const int status = run_child({"moved", home.string()});
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 2);
  CHECK(!fs::exists("wr_made/a/rel.gamut"));
  CHECK(file_bytes("wr_made/b/rel.gamut") == kUnrelated);
  fs::remove_all("wr_made");
}

int child_main(int argc, char** argv) {
  const std::string name = argc > 2 ? argv[2] : "";
  if (name == "write" && argc == 6) {
    return child_write(argv[3], std::string(argv[4]) == "append",
                       static_cast<rlim_t>(std::stoull(argv[5])));
  }
  if (name == "moved" && argc == 4) return child_moved(argv[3]);
  return 8;
}
#endif

void test_append_predictions() {
  const std::string dst = "am_answers.gamut", same = "am_same.gamut";
  const std::string other = "am_other.gamut", plain = "am_plain.gamut";
  xy_table(dst, {1}, "a");
  xy_table(same, {2}, "a");
  xy_table(other, {3}, "b");
  xy_table(plain, {4});
  const auto copies = AppendSession::copies_made();
  const std::string answers = file_bytes(dst), study = file_bytes(plain);
  const std::string error = refusal([&] { append_files(dst, {same, other}, "PLACEHOLDER"); });
  CHECK(error.find("source 2 of 2") != std::string::npos &&
        error.find("evaluated_from") != std::string::npos);
  CHECK(refusal([&] { append_file(dst, plain); }).find("evaluated_from") != std::string::npos);
  CHECK(refusal([&] { append_file(plain, dst); }).find("evaluated_from") != std::string::npos);
  CHECK(AppendSession::copies_made() == copies);
  CHECK(file_bytes(dst) == answers && file_bytes(plain) == study);

  CHECK(append_file(dst, same) == 1);
  {
    auto r = Reader::open(dst);
    CHECK(r->schema().evaluated_from == "a");
    CHECK(read_f64(*r, "x", Selection::all()) == std::vector<double>({1, 2}));
  }
  if (!std::getenv("GAMUT_KEEP")) {
    for (const auto& path : {dst, same, other, plain}) std::remove(path.c_str());
  }
}

void test_append_many() {
  xy_table("am_dst.gamut", {1, 2});
  xy_table("am_a.gamut", {10});
  xy_table("am_b.gamut", {20, 21});
  xy_table("am_c.gamut", {30});
  xy_table("am_seq.gamut", {1, 2});
  const long long c0 = AppendSession::copies_made();
  for (const char* src : {"am_a.gamut", "am_b.gamut", "am_c.gamut"}) append_file("am_seq.gamut", src);
  const long long c1 = AppendSession::copies_made();
  CHECK(append_files("am_dst.gamut", {"am_a.gamut", "am_b.gamut", "am_c.gamut"}) == 4);
  CHECK(c1 - c0 == 3 && AppendSession::copies_made() - c1 == 1);
  {
    auto r = Reader::open("am_dst.gamut");
    auto q = Reader::open("am_seq.gamut");
    CHECK(read_f64(*r, "x", Selection::all()) == read_f64(*q, "x", Selection::all()));
    CHECK(read_f64(*r, "y", Selection::all()) == read_f64(*q, "y", Selection::all()));
    CHECK(read_i64(*r, "row") == read_i64(*q, "row"));
  }
  CHECK(validate_file("am_dst.gamut").findings.empty());
  CHECK(beside("am_dst.gamut").empty());

  // Refused before a copy is made.
  const std::string six = file_bytes("am_dst.gamut");
  const long long c2 = AppendSession::copies_made();
  CHECK(refusal([] { append_files("am_dst.gamut", {}); }).find("no source file") !=
        std::string::npos);
  CHECK(refusal([] { append_files("am_dst.gamut", {"am_a.gamut", "am_a.gamut"}); })
            .find("source 2 of 2, \"am_a.gamut\": it is source 1 too") != std::string::npos);
  CHECK(refusal([] { append_files("am_dst.gamut", {"am_a.gamut", "am_dst.gamut"}); })
            .find("source 2 of 2") != std::string::npos);
  CHECK(refusal([] { append_files("am_dst.gamut", {"am_a.gamut", "am_none.gamut"}); })
            .find("source 2 of 2, \"am_none.gamut\"") != std::string::npos);
  member_file("am_m.gamut", {"a"}, {1});
  CHECK(refusal([] { append_files("am_dst.gamut", {"am_a.gamut", "am_m.gamut"}); })
            .find("source 2 of 2, \"am_m.gamut\": the files differ") != std::string::npos);
  CHECK(AppendSession::copies_made() == c2);
  CHECK(file_bytes("am_dst.gamut") == six);

  // One new member, two geometries from two sources: refused while
  // writing, and the destination as it was.
  member_file("am_mdst.gamut", {"a"}, {1});
  member_file("am_m1.gamut", {"b", "a"}, {2, 1});
  member_file("am_m2.gamut", {"b"}, {3});
  member_file("am_m3.gamut", {"b", "c"}, {2, 4});
  const std::string one = file_bytes("am_mdst.gamut");
  const std::string m = refusal([] {
    append_files("am_mdst.gamut", {"am_m1.gamut", "am_m2.gamut"});
  });
  CHECK(m.find("source 2 of 2, \"am_m2.gamut\"") != std::string::npos &&
        m.find("already has other geometry") != std::string::npos);
  CHECK(file_bytes("am_mdst.gamut") == one);
  CHECK(beside("am_mdst.gamut").empty());
  // The same geometry is the same member.
  CHECK(append_files("am_mdst.gamut", {"am_m1.gamut", "am_m3.gamut"}) == 4);
  {
    auto r = Reader::open("am_mdst.gamut");
    CHECK(r->schema().rows == 5 && r->schema().mesh.n_instances == 3);
    const auto c4 = read_f64(*r, "coordinates", Selection::list({4}));
    CHECK(c4.size() == 18 && c4[2] == 4.0);
  }
  CHECK(validate_file("am_mdst.gamut").findings.empty());
  // A member the destination's table names but no run of it uses has no
  // geometry there, so a source's runs of it bring theirs.
  member_file("am_ab.gamut", {"a", "b"}, {1, 2});
  std::remove("am_a_only.gamut");
  extract_file("am_ab.gamut", "am_a_only.gamut", Selection::list({0}));
  member_file("am_b.gamut", {"b"}, {2});
  CHECK(append_file("am_a_only.gamut", "am_b.gamut") == 1);
  std::remove("am_a_only.gamut");
  extract_file("am_ab.gamut", "am_a_only.gamut", Selection::list({0}));
  CHECK(append_files("am_a_only.gamut", {"am_b.gamut", "am_m1.gamut"}) == 3);
  CHECK(validate_file("am_a_only.gamut").findings.empty());
  if (!std::getenv("GAMUT_KEEP")) {
    for (const char* p : {"am_dst", "am_a", "am_b", "am_c", "am_seq", "am_m", "am_mdst", "am_m1",
                          "am_m2", "am_m3", "am_ab", "am_a_only"}) {
      std::remove((std::string(p) + ".gamut").c_str());
    }
  }
}

void test_threaded_read_of_fewer_axes() {
  const std::string path = "wr_rank.gamut";
  {
    File f = File::create(path);
    f.create_dataset("/x", DType::Float64, 0, {16}, {H5S_UNLIMITED}, {4}, {});
    const std::vector<double> x(16, 1.0);
    f.write("/x", DType::Float64, {0}, {16}, x.data());
  }
  const File f = File::open_read(path);
  double out[4] = {0, 0, 0, 0};
  const std::vector<Selection> two = {Selection::all(), Selection::range(0, 1)};
  CHECK(!rule_of([&] { f.read("/x", DType::Float64, two, out, sizeof out, 4); }).empty());
  CHECK(!rule_of([&] { f.read("/x", DType::Float64, two, out, sizeof out); }).empty());
  std::remove(path.c_str());
}

// A read is refused before any buffer is sized when it would return more
// than 2^30 values (8 GiB at 8 bytes a value), however few are stored.
void test_read_limit_before_allocation() {
  const std::string path = "wr_huge.gamut";
  {
    auto w = Writer::create(path, "tests", "", "fixed");
    w->declare_result(scalar("y", "1"));
    w->close();
  }
  {
    File f = File::open_write(path);
    f.set_extent("/row", {(hsize_t(1) << 30) + 1});
    f.set_extent("/y", {(hsize_t(1) << 30) + 1});
  }
  const auto r = Reader::open(path);
  CHECK(rule_of([&] { r->shape("y", Selection::all(), Selection::all()); }) == "E26");
  CHECK(r->shape("y", Selection::range(0, 8), Selection::all()) ==
        std::vector<std::int64_t>{8});
  std::remove(path.c_str());
}

// An unfiltered chunk stored in fewer bytes than it holds, as a damaged
// filter message leaves a compressed one: reading or writing it is refused
// rather than letting HDF5 read past its buffer.
void test_short_unfiltered_chunk() {
  const std::string path = "wr_short_chunk.gamut";
  {
    // Three chunks of four; the middle one stored in 20 bytes, not 32.
    File f = File::create(path);
    f.create_dataset("/x", DType::Float64, 0, {12}, {H5S_UNLIMITED}, {4}, {});
    const hid_t d = H5Dopen2(f.get(), "/x", H5P_DEFAULT);
    const hsize_t origin = 4;
    const unsigned char bytes[20] = {};
    CHECK(H5Dwrite_chunk(d, H5P_DEFAULT, 0, &origin, sizeof bytes, bytes) >= 0);
    H5Dclose(d);
  }
  {
    const File f = File::open_read(path);
    double out[12] = {};
    CHECK(rule_of([&] { f.read("/x", DType::Float64, {}, out, sizeof out); }) == "E23");
    CHECK(rule_of([&] {
            f.read("/x", DType::Float64, {}, out, sizeof out, 4);
          }) == "E23");
    // Chunks never written read as zeros, and positions 0 and 11 touch only
    // the first and last chunks.
    CHECK(rule_of([&] {
            f.read("/x", DType::Float64, {Selection::range(8, 12)}, out, 4 * sizeof(double));
          }).empty());
    CHECK(rule_of([&] {
            f.read("/x", DType::Float64, {Selection::list({0, 11})}, out, 2 * sizeof(double));
          }).empty());
  }
  {
    File f = File::open_write(path);
    const double one[2] = {1.0, 2.0};
    CHECK(rule_of([&] { f.write("/x", DType::Float64, {5}, {2}, one); }) == "E23");
    CHECK(rule_of([&] { f.write("/x", DType::Float64, {9}, {2}, one); }).empty());
  }
  if (!std::getenv("GAMUT_KEEP")) std::remove(path.c_str());
}


// --- the core's own reading of chunked datasets ------------------------

// One selection per axis: everything, an inner range, or scattered points.
Selection axis_selection(int kind, hsize_t length) {
  const auto n = static_cast<std::int64_t>(length);
  if (kind == 1) return Selection::range(1, n - 1);
  if (kind == 2) return Selection::list(n > 2 ? std::vector<std::int64_t>{0, 2, n - 1}
                                              : std::vector<std::int64_t>{0});
  return Selection::all();
}

// HDF5's own read of `sel`: the reference the core's chunk reading must
// give byte for byte.
std::vector<unsigned char> hdf5_read(hid_t file, const char* name, hid_t mem, std::size_t size,
                                     const std::vector<hsize_t>& shape,
                                     const std::vector<Selection>& sel) {
  const hid_t d = H5Dopen2(file, name, H5P_DEFAULT);
  const hid_t space = H5Dget_space(d);
  const std::size_t rank = shape.size();
  std::vector<std::vector<std::pair<std::int64_t, std::int64_t>>> runs(rank);
  std::vector<hsize_t> count(rank);
  std::size_t n = 1;
  for (std::size_t a = 0; a < rank; ++a) {
    runs[a] = sel[a].runs(static_cast<std::int64_t>(shape[a]), name);
    count[a] = static_cast<hsize_t>(sel[a].count(static_cast<std::int64_t>(shape[a]), name));
    n *= static_cast<std::size_t>(count[a]);
  }
  std::vector<std::size_t> at(rank, 0);
  std::vector<hsize_t> start(rank), block(rank);
  bool first = true;
  while (true) {
    for (std::size_t a = 0; a < rank; ++a) {
      start[a] = static_cast<hsize_t>(runs[a][at[a]].first);
      block[a] = static_cast<hsize_t>(runs[a][at[a]].second);
    }
    H5Sselect_hyperslab(space, first ? H5S_SELECT_SET : H5S_SELECT_OR, start.data(), nullptr,
                        block.data(), nullptr);
    first = false;
    std::size_t a = rank;
    bool done = true;
    while (a > 0) {
      --a;
      if (++at[a] < runs[a].size()) {
        done = false;
        break;
      }
      at[a] = 0;
    }
    if (done) break;
  }
  const hid_t memspace = H5Screate_simple(static_cast<int>(rank), count.data(), nullptr);
  std::vector<unsigned char> out(n * size);
  CHECK(H5Dread(d, mem, memspace, space, H5P_DEFAULT, out.data()) >= 0);
  H5Sclose(memspace);
  H5Sclose(space);
  H5Dclose(d);
  return out;
}

// Every read the core makes of a chunked dataset equals HDF5's: element
// types big- and little-endian, each filter combination, a user fill
// value and chunks never written, edge chunks, one to three axes, ranges
// and scattered points, conversions (narrowing too), one and four threads.
void test_chunk_reads_equal_hdf5() {
  const std::string path = "wr_chunk_reads.gamut";
  struct Case {
    const char* name;
    hid_t type;
    std::vector<hsize_t> shape, chunk;
    int filters;   // 0 none, 1 shuffle and gzip, 2 gzip, 3 shuffle, 4 gzip then shuffle
    bool fill;
    hsize_t written;   // rows written along the first axis; the rest never are
  };
  const std::vector<Case> cases = {
      {"/a", H5T_IEEE_F64LE, {37}, {8}, 1, false, 37},
      {"/b", H5T_IEEE_F32LE, {37}, {8}, 2, true, 30},
      {"/c", H5T_STD_I32LE, {37}, {5}, 3, false, 37},
      {"/d", H5T_IEEE_F64BE, {9, 13}, {4, 5}, 1, true, 7},
      {"/e", H5T_STD_I64LE, {9, 13}, {4, 5}, 4, false, 9},
      {"/f", H5T_IEEE_F64LE, {5, 4, 6}, {2, 3, 4}, 1, false, 3},
      {"/g", H5T_STD_U8LE, {5, 4, 6}, {2, 3, 4}, 2, true, 5},
      {"/h", H5T_IEEE_F64LE, {9, 13}, {4, 5}, 0, true, 6},
  };
  {
    File f = File::create(path);
    for (const Case& c : cases) {
      const int rank = static_cast<int>(c.shape.size());
      const hid_t space = H5Screate_simple(rank, c.shape.data(), nullptr);
      const hid_t dcpl = H5Pcreate(H5P_DATASET_CREATE);
      H5Pset_chunk(dcpl, rank, c.chunk.data());
      if (c.filters == 1 || c.filters == 3) H5Pset_shuffle(dcpl);
      if (c.filters == 1 || c.filters == 2 || c.filters == 4) H5Pset_deflate(dcpl, 1);
      if (c.filters == 4) H5Pset_shuffle(dcpl);
      if (c.fill) {
        const double fill = -7.0;
        H5Pset_fill_value(dcpl, H5T_NATIVE_DOUBLE, &fill);
      }
      const hid_t d = H5Dcreate2(f.get(), c.name, c.type, space, H5P_DEFAULT, dcpl, H5P_DEFAULT);
      CHECK(d >= 0);
      std::vector<hsize_t> count = c.shape;
      count[0] = c.written;
      std::size_t n = 1;
      for (const hsize_t x : count) n *= static_cast<std::size_t>(x);
      std::vector<double> values(n);
      for (std::size_t i = 0; i < n; ++i) values[i] = static_cast<double>((i * 37) % 251) - 60.5;
      const std::vector<hsize_t> start(c.shape.size(), 0);
      const hid_t fs = H5Dget_space(d);
      H5Sselect_hyperslab(fs, H5S_SELECT_SET, start.data(), nullptr, count.data(), nullptr);
      const hid_t ms = H5Screate_simple(rank, count.data(), nullptr);
      CHECK(H5Dwrite(d, H5T_NATIVE_DOUBLE, ms, fs, H5P_DEFAULT, values.data()) >= 0);
      H5Sclose(ms);
      H5Sclose(fs);
      H5Dclose(d);
      H5Pclose(dcpl);
      H5Sclose(space);
    }
  }
  const File f = File::open_read(path);
  const std::vector<DType> mems = {DType::Float64, DType::Float32, DType::Int64, DType::Int32};
  for (const Case& c : cases) {
    const std::size_t rank = c.shape.size();
    std::size_t combos = 1;
    for (std::size_t a = 0; a < rank; ++a) combos *= 3;
    for (std::size_t k = 0; k < combos; ++k) {
      std::vector<Selection> sel;
      std::size_t code = k;
      for (std::size_t a = 0; a < rank; ++a) {
        sel.push_back(axis_selection(static_cast<int>(code % 3), c.shape[a]));
        code /= 3;
      }
      for (const DType mem : mems) {
        const std::vector<unsigned char> want =
            hdf5_read(f.get(), c.name, memory_type(mem), dtype_size(mem), c.shape, sel);
        for (const int threads : {1, 4}) {
          std::vector<unsigned char> got(want.size(), 0xAB);
          const std::string rule = rule_of(
              [&] { f.read(c.name, mem, sel, got.data(), got.size(), threads); });
          CHECK(rule.empty());
          CHECK(got == want);
          if (!rule.empty() || got != want) {
            std::fprintf(stderr, "  %s, selection %zu, mem %d, %d threads\n", c.name, k,
                         static_cast<int>(mem), threads);
          }
        }
      }
    }
  }
  if (!std::getenv("GAMUT_KEEP")) std::remove(path.c_str());
}

// A dataset of more chunks than one batch: four threads read what one does.
void test_threaded_reads_across_batches() {
  const std::string path = "wr_batches.gamut";
  std::vector<double> x(3001);
  for (std::size_t i = 0; i < x.size(); ++i) x[i] = std::sin(static_cast<double>(i));
  {
    File f = File::create(path);
    f.create_dataset("/x", DType::Float64, 0, {3001}, {H5S_UNLIMITED}, {8},
                     {FilterStep::shuffle(), FilterStep::gzip(1)});
    f.write("/x", DType::Float64, {0}, {3001}, x.data());
  }
  const File f = File::open_read(path);
  std::vector<double> one(x.size()), four(x.size());
  f.read("/x", DType::Float64, {}, one.data(), one.size() * 8, 1);
  f.read("/x", DType::Float64, {}, four.data(), four.size() * 8, 4);
  CHECK(one == x);
  CHECK(four == x);
  std::remove(path.c_str());
}

// Writes and reads in one open file: the core keeps what it knows of the
// stored chunks current as the dataset grows and chunks are rewritten.
void test_reads_after_writes_in_one_file() {
  const std::string path = "wr_grow.gamut";
  File f = File::create(path);
  f.create_dataset("/x", DType::Float64, 0, {0}, {H5S_UNLIMITED}, {4},
                   {FilterStep::shuffle(), FilterStep::gzip(1)});
  std::vector<double> want;
  for (int step = 0; step < 6; ++step) {
    const double add[3] = {step + 0.25, step + 0.5, step + 0.75};
    f.set_extent("/x", {want.size() + 3});
    f.write("/x", DType::Float64, {want.size()}, {3}, add);
    want.insert(want.end(), add, add + 3);
    std::vector<double> got(want.size());
    f.read("/x", DType::Float64, {}, got.data(), got.size() * 8);
    CHECK(got == want);
  }
  std::remove(path.c_str());
}

std::vector<unsigned char> zlib_of(std::size_t zeros) {
  std::vector<unsigned char> plain(zeros, 0), out(compressBound(static_cast<uLong>(zeros)));
  uLongf n = static_cast<uLongf>(out.size());
  compress2(out.data(), &n, plain.data(), static_cast<uLong>(plain.size()), 1);
  out.resize(n);
  return out;
}

// A compressed chunk that does not decode to a whole chunk is refused
// (E23) on a read, serial or threaded, and before a write rewrites it,
// where HDF5 would read or write past its buffer; the other chunks read
// and write as before.
void test_compressed_chunks_that_decode_short() {
  const std::string path = "wr_short_inflate.gamut";
  std::vector<double> x(16);
  for (std::size_t i = 0; i < x.size(); ++i) x[i] = static_cast<double>(i) + 0.5;
  {
    File f = File::create(path);
    f.create_dataset("/x", DType::Float64, 0, {16}, {H5S_UNLIMITED}, {4},
                     {FilterStep::shuffle(), FilterStep::gzip(1)});
    f.write("/x", DType::Float64, {0}, {16}, x.data());
    const hid_t d = H5Dopen2(f.get(), "/x", H5P_DEFAULT);
    // Chunk 1 inflates to 16 bytes of its 32; chunk 2 to 64; chunk 3 is
    // not a zlib stream at all.
    const std::vector<unsigned char> short_chunk = zlib_of(16), long_chunk = zlib_of(64);
    const unsigned char junk[24] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    const hsize_t at1 = 4, at2 = 8, at3 = 12;
    CHECK(H5Dwrite_chunk(d, H5P_DEFAULT, 0, &at1, short_chunk.size(), short_chunk.data()) >= 0);
    CHECK(H5Dwrite_chunk(d, H5P_DEFAULT, 0, &at2, long_chunk.size(), long_chunk.data()) >= 0);
    CHECK(H5Dwrite_chunk(d, H5P_DEFAULT, 0, &at3, sizeof junk, junk) >= 0);
    H5Dclose(d);
  }
  {
    const File f = File::open_read(path);
    double out[16] = {};
    for (const int threads : {1, 4}) {
      CHECK(rule_of([&] { f.read("/x", DType::Float64, {}, out, sizeof out, threads); }) ==
            "E23");
    }
    for (const std::int64_t at : {4, 8, 12}) {
      CHECK(rule_of([&] {
              f.read("/x", DType::Float64, {Selection::range(at, at + 1)}, out, 8);
            }) == "E23");
    }
    CHECK(rule_of([&] { f.read("/x", DType::Float64, {Selection::range(0, 4)}, out, 32); })
              .empty());
    CHECK(out[0] == 0.5 && out[3] == 3.5);
  }
  {
    File f = File::open_write(path);
    const double two[2] = {1.0, 2.0};
    CHECK(rule_of([&] { f.write("/x", DType::Float64, {5}, {2}, two); }) == "E23");
    CHECK(rule_of([&] { f.write("/x", DType::Float64, {1}, {2}, two); }).empty());
  }
  if (!std::getenv("GAMUT_KEEP")) std::remove(path.c_str());
}

// A chunk written with every filter skipped is stored whole, or refused.
void test_chunk_with_filters_skipped() {
  const std::string path = "wr_skipped.gamut";
  {
    File f = File::create(path);
    f.create_dataset("/x", DType::Float64, 0, {8}, {H5S_UNLIMITED}, {4},
                     {FilterStep::shuffle(), FilterStep::gzip(1)});
    const hid_t d = H5Dopen2(f.get(), "/x", H5P_DEFAULT);
    const double whole[4] = {1, 2, 3, 4};
    const unsigned char part[20] = {};
    const hsize_t at0 = 0, at1 = 4;
    CHECK(H5Dwrite_chunk(d, H5P_DEFAULT, 3, &at0, sizeof whole, whole) >= 0);
    CHECK(H5Dwrite_chunk(d, H5P_DEFAULT, 3, &at1, sizeof part, part) >= 0);
    H5Dclose(d);
  }
  const File f = File::open_read(path);
  double out[4] = {};
  CHECK(rule_of([&] { f.read("/x", DType::Float64, {Selection::range(0, 4)}, out, 32); })
            .empty());
  CHECK(out[0] == 1 && out[3] == 4);
  CHECK(rule_of([&] { f.read("/x", DType::Float64, {Selection::range(4, 8)}, out, 32); }) ==
        "E23");
  std::remove(path.c_str());
}

// A filter the format does not allow is not read (E20, spec section 11.2).
void test_other_filter_is_not_read() {
  const std::string path = "wr_fletcher.gamut";
  {
    File f = File::create(path);
    const hsize_t n = 8, c = 4;
    const hid_t space = H5Screate_simple(1, &n, nullptr);
    const hid_t dcpl = H5Pcreate(H5P_DATASET_CREATE);
    H5Pset_chunk(dcpl, 1, &c);
    H5Pset_fletcher32(dcpl);
    const hid_t d = H5Dcreate2(f.get(), "/x", H5T_IEEE_F64LE, space, H5P_DEFAULT, dcpl,
                               H5P_DEFAULT);
    const double v[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    CHECK(H5Dwrite(d, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, v) >= 0);
    H5Dclose(d);
    H5Pclose(dcpl);
    H5Sclose(space);
  }
  const File f = File::open_read(path);
  double out[8] = {};
  CHECK(rule_of([&] { f.read("/x", DType::Float64, {}, out, sizeof out); }) == "E20");
  std::remove(path.c_str());
}

// Values the validator cannot read are reported with their object's path
// (E23, spec section 9.6), once however often they are read, and the other
// objects are still checked. A reader's error names the object the same way.
void test_validation_goes_on_past_a_damaged_object() {
  const std::string path = "wr_damaged.gamut";
  std::remove(path.c_str());
  {
    auto w = Writer::create(path, "tests", "", "fixed");
    Parameter mach = param("mach", "condition", "1");
    mach.lower = 0.0;
    mach.upper = 1.0;
    w->declare_parameter(mach);
    w->declare_label("status", "status", {"converged", "failed"});
    w->declare_result(scalar("cl", "1"));
    Result std_cl = scalar("cl_std", "1");
    std_cl.relation.statistic = "std";
    std_cl.relation.of = "cl";
    w->declare_result(std_cl);
    Batch b;
    b.runs = 4;
    b.values["mach"] = f64({2.0, 0.4, 0.5, 0.6});
    b.names["status"] = {"converged", "failed", "converged", "converged"};
    b.values["cl"] = f64({0.1, 0.2, 0.3, 0.4});
    b.values["cl_std"] = f64({-1.0, 0.01, 0.01, 0.01});
    w->add_runs(b);
    w->close();
  }
  {
    // The first chunk of cl (512 float64 values) and of status (512 int32
    // codes) stored again as gzip of half as many bytes, as corpus case
    // E23_short_inflate does to row.
    File f = File::open_write(path);
    for (const auto& damaged : {std::make_pair("/cl", 2048), std::make_pair("/status", 1024)}) {
      const hid_t d = H5Dopen2(f.get(), damaged.first, H5P_DEFAULT);
      const std::vector<unsigned char> half = zlib_of(static_cast<std::size_t>(damaged.second));
      const hsize_t at = 0;
      CHECK(H5Dwrite_chunk(d, H5P_DEFAULT, 0, &at, half.size(), half.data()) >= 0);
      H5Dclose(d);
    }
  }
  // status is read for its codes and again for W2.
  std::vector<std::string> found;
  for (const auto& x : validate_file(path).findings) found.push_back(x.rule + " " + x.path);
  CHECK((found == std::vector<std::string>{"E23 status", "E23 cl", "W10 cl_std", "W4 mach"}));
  std::string rule, at;
  try {
    read_f64(*Reader::open(path), "cl");
  } catch (const gamut_core::Error& e) {
    rule = e.rule();
    at = e.path();
  }
  CHECK(rule == "E23" && at == "cl");
  if (!std::getenv("GAMUT_KEEP")) std::remove(path.c_str());
}


// What evaluating a model file makes of it: "" when it evaluates, else the
// rule of the refusal.
std::string evaluation_rule(const std::string& model, const std::string& out) {
  std::remove(out.c_str());
  const std::string rule = rule_of([&] {
    auto r = Reader::open(model);
    Evaluation ev(*r, 2, out);
    ev.values("mach", f64({0.2, 0.9}));
    ev.ready();
    ev.finish();
  });
  std::remove(out.c_str());
  return rule;
}

// A nearest model of `mach` with two points; `outputs` gives each output's
// shape, first axis the points.
Nearest two_point_nearest(const std::map<std::string, std::vector<std::int64_t>>& outputs) {
  Nearest nm;
  nm.columns = {"mach"};
  nm.widths = {1};
  nm.lower = {0.0};
  nm.upper = {1.0};
  nm.points = 2;
  nm.values = 1;
  nm.x = {0.0, 1.0};
  for (const auto& kv : outputs) {
    std::int64_t n = 1;
    for (const auto d : kv.second) n *= d;
    nm.outputs[kv.first] = Value::numbers(DType::Float64, kv.second,
                                          std::vector<unsigned char>(static_cast<std::size_t>(n) * 8, 0));
  }
  return nm;
}

// Validation and evaluation agree on a nearest model's outputs: one with
// another number of values per point than evaluation reads, or none, is E17
// in both, for a scalar, a field and computed coordinates; the matching
// shapes validate and evaluate.
void test_nearest_output_widths() {
  const std::string path = "wr_nn_widths.gamut", out = "wr_nn_widths_eval.gamut";
  Parameter mach = param("mach", "condition", "1");
  mach.lower = 0.0;
  mach.upper = 1.0;
  auto scalar_model = [&](const std::vector<std::int64_t>& shape, const std::string& output) {
    std::remove(path.c_str());
    auto w = Writer::create_model(path, "tests", "", "fixed");
    w->declare_parameter(mach);
    Result q = scalar("q", "1");
    q.model = "nn";
    q.output = output;
    w->declare_result(q);
    w->add_model("nn", "nearest", {"mach"}, nearest_numbers(two_point_nearest({{"q", shape}})), "");
    w->close();
  };
  auto field_model = [&](std::int64_t per_point) {
    std::remove(path.c_str());
    auto w = Writer::create_model(path, "tests", "shared", "fixed");
    w->declare_parameter(mach);
    w->declare_coordinates("m", DType::Float64, 2);
    Result p = field("p", "node", "Pa");
    p.model = "nn";
    p.output = "p";
    w->declare_result(p);
    w->set_mesh(grid(2, 2));   // 4 nodes
    w->add_model("nn", "nearest", {"mach"}, nearest_numbers(two_point_nearest({{"p", {2, per_point}}})), "");
    w->close();
  };
  auto coordinate_model = [&](std::int64_t per_point) {
    std::remove(path.c_str());
    auto w = Writer::create_model(path, "tests", "shared", "run");
    w->declare_parameter(mach);
    w->declare_coordinates("m", DType::Float64, 2, "nn", "xy");
    Result q = scalar("q", "1");
    q.model = "nn";
    q.output = "q";
    w->declare_result(q);
    Geometry g = grid(2, 2);   // 4 nodes of 2 axes, computed per run
    g.points = Column();
    w->set_mesh(g);
    w->add_model("nn", "nearest", {"mach"},
                 nearest_numbers(two_point_nearest({{"q", {2}}, {"xy", {2, per_point}}})), "");
    w->close();
  };
  auto agree = [&](bool valid) {
    const Report rep = validate_file(path);
    const std::string evaluated = evaluation_rule(path, out);
    if (valid) {
      CHECK(rep.errors() == 0);
      CHECK(evaluated.empty());
    } else {
      CHECK(has_rule(rep, "E17", "models/nn"));
      CHECK(evaluated == "E17");
    }
    if (valid != (rep.errors() == 0)) {
      for (const auto& line : rules_of(rep)) std::fprintf(stderr, "  %s\n", line.c_str());
    }
  };
  // One scalar and two points: (2) is one value per point, (2, 2) two.
  scalar_model({2}, "q");
  agree(true);
  scalar_model({2, 2}, "q");
  agree(false);
  scalar_model({2}, "lift");   // no output of that name
  agree(false);
  field_model(4);
  agree(true);
  field_model(5);
  agree(false);
  coordinate_model(8);
  agree(true);
  coordinate_model(6);
  agree(false);
  if (!std::getenv("GAMUT_KEEP")) std::remove(path.c_str());
}

// What a refusal says, "" when there is none.
template <class F>
std::string message_of(F f) {
  try {
    f();
  } catch (const gamut_core::Error& e) {
    return e.what();
  }
  return std::string();
}

// /private as text: each group and dataset under it, with every attribute's
// stored class, size and value, and a dataset's bytes.
std::string private_text(const std::string& path) {
  const File f = File::open_read(path);
  std::string out;
  auto attributes = [&](const std::string& p) {
    for (const RawAttr& a : f.attributes(p)) {
      out += "  @" + a.name + " class " + std::to_string(static_cast<int>(a.type.klass)) + " size " +
             std::to_string(a.type.size) + " scalar " + std::to_string(a.type.scalar_dataspace) + " = " +
             (a.type.klass == H5T_STRING ? a.raw_bytes
              : a.value.kind() == AttrValue::Kind::Float ? std::to_string(a.value.as_float())
                                                         : std::to_string(a.value.as_int())) +
             "\n";
    }
  };
  std::function<void(const std::string&)> walk = [&](const std::string& g) {
    out += g + "/\n";
    attributes(g);
    for (const Member& m : f.members(g)) {
      const std::string p = g + "/" + m.name;
      if (m.kind != LinkKind::Hard) {
        out += p + " " + link_kind_name(m.kind) + "\n";
      } else if (m.is_group) {
        walk(p);
      } else {
        const DsetInfo i = f.dataset_info(p, false);
        std::vector<unsigned char> b(i.shape.size() == 1 ? static_cast<std::size_t>(i.shape[0]) : 0);
        if (!b.empty()) f.read(p, DType::UInt8, {}, b.data(), b.size());
        out += p + " =";
        for (const unsigned c : b) out += " " + std::to_string(c);
        out += "\n";
        attributes(p);
      }
    }
  };
  if (f.is_group("/private")) walk("/private");
  return out;
}

// A small data file whose /private holds a record of bytes with attributes
// inside a nested group, an attribute on the group, and a flat record.
void private_file(const std::string& path) {
  xy_table(path, {1.0, 2.0});
  File f = File::open_write(path);
  f.make_group("/private/campaign/settings");
  const std::vector<unsigned char> bytes = {7, 0, 255};
  f.create_dataset("/private/campaign/settings/mesh", DType::UInt8, 0, {3}, {}, {}, {});
  f.write("/private/campaign/settings/mesh", DType::UInt8, {0}, {3}, bytes.data());
  f.write_attr("/private/campaign", "revision", AttrValue::integer(7));
  f.write_attr("/private/campaign/settings/mesh", "tolerance", AttrValue::real(0.25));
  f.write_raw_string_attr("/private/campaign/settings/mesh", "solver", "SU2 8.1");
  f.create_dataset("/private/flat", DType::UInt8, 0, {2}, {}, {}, {});
  f.write("/private/flat", DType::UInt8, {0}, {2}, bytes.data());
  f.close();
}

// A copy carries /private whole, or refuses before the new file is made,
// leaving the source and an existing destination as they were. A file whose
// private records are all flat bytes copies as before.
void test_copy_keeps_private_records() {
  const std::string src = "wr_private_src.gamut", copy = "wr_private_copy.gamut";
  const std::string nowhere = "wr_no_such_folder/copy.gamut";   // a copy made first would fail here
  std::remove(copy.c_str());
  // The flat control: records set_private wrote, no attributes.
  xy_table(src, {1.0});
  {
    auto w = Writer::open_append(src);
    w->set_private("notes", {1, 2, 3});
    w->close();
  }
  write_copy_file(src, copy);
  CHECK(!private_text(src).empty() && private_text(copy) == private_text(src));
  std::remove(copy.c_str());
  // A record with attributes in a nested group.
  private_file(src);
  CHECK(validate_file(src).errors() == 0);
  const std::string before = file_bytes(src);
  write_copy_file(src, copy);
  CHECK(private_text(copy) == private_text(src));
  if (private_text(copy) != private_text(src)) {
    std::fprintf(stderr, "source:\n%scopy:\n%s", private_text(src).c_str(), private_text(copy).c_str());
  }
  CHECK(validate_file(copy).errors() == 0);
  CHECK(file_bytes(src) == before);
  // An existing destination is never replaced.
  {
    std::ofstream(copy, std::ios::binary | std::ios::trunc) << "keep";
  }
  CHECK(!rule_of([&] { write_copy_file(src, copy); }).empty());
  CHECK(file_bytes(copy) == "keep");
  std::remove(copy.c_str());
  // What a copy cannot write back as it is: refused before anything is made,
  // so the refusal is not the missing folder's.
  auto refused_first = [&](const std::function<void(File&)>& spoil) {
    private_file(src);
    {
      File f = File::open_write(src);
      spoil(f);
      f.close();
    }
    CHECK(validate_file(src).errors() == 0);
    const std::string was = file_bytes(src);
    const std::string why = message_of([&] { write_copy_file(src, nowhere); });
    CHECK(why.find("cannot be copied as it is") != std::string::npos);
    if (why.find("cannot be copied as it is") == std::string::npos) std::fprintf(stderr, "  %s\n", why.c_str());
    CHECK(file_bytes(src) == was);
  };
  refused_first([](File& f) {   // numbers, not bytes, in the nested group
    const double v[2] = {1.5, 2.5};
    f.create_dataset("/private/campaign/table", DType::Float64, 0, {2}, {}, {}, {});
    f.write("/private/campaign/table", DType::Float64, {0}, {2}, v);
  });
  refused_first([](File& f) {   // an int32 attribute
    hid_t record = H5Oopen(f.get(), "/private/campaign/settings/mesh", H5P_DEFAULT);
    hid_t space = H5Screate(H5S_SCALAR);
    hid_t attr = H5Acreate2(record, "count", H5T_STD_I32LE, space, H5P_DEFAULT, H5P_DEFAULT);
    const std::int32_t n = 3;
    H5Awrite(attr, H5T_NATIVE_INT32, &n);
    H5Aclose(attr);
    H5Sclose(space);
    H5Oclose(record);
  });
  refused_first([](File& f) {   // a soft link
    H5Lcreate_soft("/private/campaign", f.get(), "/private/alias", H5P_DEFAULT, H5P_DEFAULT);
  });
  if (!std::getenv("GAMUT_KEEP")) {
    for (const auto& p : {src, copy}) std::remove(p.c_str());
  }
}

// A copy's walk of /private keeps nothing: checking reads no record, and the
// copy is handed each group, record and attribute in turn, each record with
// its own bytes only. A record larger than a read takes is refused (E26)
// before the copy is made, its bytes neither stored nor allocated.
void test_private_copy_is_bounded() {
  const std::string src = "wr_private_bounded.gamut";
  private_file(src);
  {
    auto r = Reader::open(src);
    int records = 0;
    std::size_t read = 0;
    r->walk_private(false,
                    [&](const std::string&, bool record, const std::vector<unsigned char>& bytes) {
                      records += record ? 1 : 0;
                      read += bytes.size();
                    },
                    {});
    CHECK(records == 2 && read == 0);
    std::vector<std::string> seen;
    r->walk_private(
        true,
        [&](const std::string& below, bool record, const std::vector<unsigned char>& bytes) {
          seen.push_back(below + (record ? " " + std::to_string(bytes.size()) + " bytes" : " group"));
        },
        [&](const std::string& below, const RawAttr& a) { seen.push_back(below + " @" + a.name); });
    CHECK(seen == std::vector<std::string>({" group", "campaign group", "campaign @revision",
                                            "campaign/settings group", "campaign/settings/mesh 3 bytes",
                                            "campaign/settings/mesh @solver",
                                            "campaign/settings/mesh @tolerance", "flat 2 bytes"}));
  }
  {
    // One element more than a read takes, declared and never written.
    File f = File::open_write(src);
    const hsize_t dims[1] = {(hsize_t(1) << 31) + 1}, most[1] = {H5S_UNLIMITED}, chunk[1] = {1 << 20};
    hid_t space = H5Screate_simple(1, dims, most);
    hid_t dcpl = H5Pcreate(H5P_DATASET_CREATE);
    H5Pset_chunk(dcpl, 1, chunk);
    hid_t d = H5Dcreate2(f.get(), "/private/huge", H5T_STD_U8LE, space, H5P_DEFAULT, dcpl, H5P_DEFAULT);
    CHECK(d >= 0);
    H5Dclose(d);
    H5Pclose(dcpl);
    H5Sclose(space);
    f.close();
  }
  CHECK(validate_file(src).errors() == 0);
  CHECK(rule_of([&] { write_copy_file(src, "wr_no_such_folder/copy.gamut"); }) == "E26");
  if (!std::getenv("GAMUT_KEEP")) std::remove(src.c_str());
}

// What this library does not know, a copy leaves out (spec section 17): a
// group of a later addition, reported W5, is not in the copy, which is valid.
void test_copy_leaves_out_unknown_additions() {
  const std::string src = "wr_addition_src.gamut", copy = "wr_addition_copy.gamut";
  std::remove(copy.c_str());
  xy_table(src, {1.0, 2.0});
  {
    File f = File::open_write(src);
    f.make_group("/later_addition");
    const std::vector<unsigned char> bytes = {1, 2};
    f.create_dataset("/later_addition/values", DType::UInt8, 0, {2}, {}, {}, {});
    f.write("/later_addition/values", DType::UInt8, {0}, {2}, bytes.data());
    f.close();
  }
  const Report rep = validate_file(src);
  CHECK(rep.errors() == 0 && has_rule(rep, "W5", "later_addition"));
  write_copy_file(src, copy);
  CHECK(!File::open_read(copy).exists("/later_addition"));
  CHECK(validate_file(copy).errors() == 0);
  if (!std::getenv("GAMUT_KEEP")) {
    for (const auto& p : {src, copy}) std::remove(p.c_str());
  }
}

}  // namespace

// Cumulative instance counts from a hostile file are reported and never
// differenced: the sanitizer lane sees any overflow (#109).
void test_rejected_instance_counts_are_not_summed() {
  const std::string path = "wr_instance_min.gamut";
  {
    auto w = Writer::create(path, "tests", "changing", "run");
    w->declare_parameter(param("mach", "condition", "1"));
    w->declare_coordinates("m", DType::Float64, 2);
    Batch b;
    b.runs = 2;
    b.values["mach"] = f64({1, 2});
    b.run_geometry = {grid(2, 2), grid(3, 3)};
    w->add_runs(b);
    w->close();
  }
  for (const std::vector<std::int64_t>& counts :
       {std::vector<std::int64_t>{INT64_MIN, 4, 13}, std::vector<std::int64_t>{0, -1, 13}}) {
    hid_t f = H5Fopen(path.c_str(), H5F_ACC_RDWR, H5P_DEFAULT);
    hid_t d = H5Dopen2(f, "/mesh/instance_nodes", H5P_DEFAULT);
    CHECK(H5Dwrite(d, H5T_NATIVE_INT64, H5S_ALL, H5S_ALL, H5P_DEFAULT, counts.data()) >= 0);
    H5Dclose(d);
    H5Fclose(f);
    bool reported = false;
    for (const auto& x : validate_file(path).findings) {
      reported = reported || (x.rule == "E21" && x.path == "mesh");
    }
    CHECK(reported);
  }
  std::remove(path.c_str());
}

int main(int argc, char** argv) {
#if !defined(_WIN32)
  if (argc > 1 && std::string(argv[1]) == "--child") return child_main(argc, argv);
#else
  (void)argc;
  (void)argv;
#endif
  const std::vector<std::pair<const char*, std::function<void()>>> tests = {
      {"table", test_table_run_at_a_time},
      {"rejected_instance_counts", test_rejected_instance_counts_are_not_summed},
      {"shared_fixed", test_shared_fixed},
      {"shared_group", test_shared_per_group_out_of_order},
      {"changing", test_changing_per_run_and_group},
      {"refusals", test_refusals},
      {"portion_marking", test_portion_marking},
      {"append_marking", test_append_marking},
      {"marking_notice", test_marking_notice},
      {"root_text_edges", test_root_text_edges},
      {"bounds", test_outside_bounds},
      {"arrays", test_arrays_in_a_data_file},
      {"array_rules", test_array_rules},
      {"table_budget", test_category_table_budget},
      {"long_names", test_names_wider_than_a_chunk},
      {"array_model", test_array_model_and_evaluation},
      {"bounds_int", test_outside_large_integers},
      {"other_major", test_other_major_version},
      {"outside", test_values_stored_outside},
      {"growable", test_append_needs_growable_columns},
      {"append_sessions", test_append_sessions},
      {"append_predictions", test_append_predictions},
      {"append_many", test_append_many},
#if !defined(_WIN32)
      {"no_room", test_write_without_room},
      {"given_up_file", test_given_up_file_is_the_one_created},
#endif
      {"rank", test_threaded_read_of_fewer_axes},
      {"read_limit", test_read_limit_before_allocation},
      {"short_chunk", test_short_unfiltered_chunk},
      {"private_outside", test_private_values_stored_outside},
      {"chunk_reads", test_chunk_reads_equal_hdf5},
      {"chunk_batches", test_threaded_reads_across_batches},
      {"chunk_writes", test_reads_after_writes_in_one_file},
      {"chunk_short_inflate", test_compressed_chunks_that_decode_short},
      {"chunk_filters_skipped", test_chunk_with_filters_skipped},
      {"chunk_other_filter", test_other_filter_is_not_read},
      {"damaged_object", test_validation_goes_on_past_a_damaged_object},
      {"nearest_widths", test_nearest_output_widths},
      {"copy_private", test_copy_keeps_private_records},
      {"copy_bounded", test_private_copy_is_bounded},
      {"copy_unknown", test_copy_leaves_out_unknown_additions},
  };
  for (const auto& t : tests) {
    if (std::getenv("GAMUT_TRACE")) std::fprintf(stderr, "== %s\n", t.first);
    try {
      t.second();
    } catch (const gamut_core::Error& e) {
      ++g_failures;
      std::fprintf(stderr, "%s: unexpected error %s: %s\n", t.first, e.rule().c_str(), e.what());
    } catch (const std::exception& e) {
      ++g_failures;
      std::fprintf(stderr, "%s: unexpected exception: %s\n", t.first, e.what());
    }
  }
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
