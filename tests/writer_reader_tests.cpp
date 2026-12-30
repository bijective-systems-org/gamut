// Writer and reader of the core, end to end on real files: every file type,
// appends in one session and across reopenings, and refusals by rule.
#include <chrono>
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

#include "failing.hpp"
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

void test_label_width() {
  const std::string path = "wr_label_width.gamut";
  {
    auto w = Writer::create(path, "tests", "", "fixed");
    CHECK(rule_of([&] { w->declare_label("run", "group", {"a"}, DType::Float64); }) == "E4");
    w->declare_label("run", "group", {"a", "b"}, DType::Int64);
    w->declare_label("part", "split", {"train", "test"});
    Batch b;
    b.runs = 2;
    b.names["run"] = {"b", "a"};
    b.names["part"] = {"train", "test"};
    w->add_runs(b);
    w->close();
  }
  {
    auto r = Reader::open(path);
    CHECK(r->schema().label("run")->dtype == DType::Int64);
    CHECK(r->schema().label("part")->dtype == DType::Int32);
    CHECK(read_i64(*r, "run") == std::vector<std::int64_t>({1, 0}));
  }
  if (!std::getenv("GAMUT_KEEP")) std::remove(path.c_str());
}

// A mesh label is stored at its MeshLabel's dtype: int32 unless set, int64
// when a restoration sets it; copies keep each label's width.
void test_mesh_label_width() {
  const std::string path = "wr_mesh_label_width.gamut";
  const std::string part = "wr_mesh_label_width_part.gamut";
  const std::string copy = "wr_mesh_label_width_copy.gamut";
  const std::int64_t wide = 9007199254740993LL;
  {
    auto w = Writer::create(path, "tests", "shared", "fixed");
    w->declare_label("run", "group", {"a", "b"}, DType::Int64);
    w->declare_coordinates("m", DType::Float64, 2);
    MeshLabel label;
    label.where = "node";
    label.name = "vertex";
    for (const DType t : {DType::Float64, DType::Int8, DType::UInt8, DType::String}) {
      label.dtype = t;
      CHECK(rule_of([&] { w->declare_mesh_label(label, {}); }) == "E4");
    }
    label.dtype = DType::Int64;
    w->declare_mesh_label(label, {});
    MeshLabel zone;   // int32 unless set
    zone.where = "cell";
    zone.name = "zone";
    w->declare_mesh_label(zone, {});
    MeshLabel kind;   // int64 with a table
    kind.where = "cell";
    kind.name = "kind";
    kind.dtype = DType::Int64;
    w->declare_mesh_label(kind, {"fluid", "solid"});
    Geometry g = grid(2, 2);
    g.labels["vertex"] = {-7, wide, 32, -7};
    g.labels["zone"] = {wide};
    g.labels["kind"] = {1};
    CHECK(rule_of([&] { w->set_mesh(g); }) == "E4");
    g.labels["zone"] = {-7};
    g.labels["kind"] = {2};
    CHECK(rule_of([&] { w->set_mesh(g); }) == "E9");
    g.labels["kind"] = {1};
    w->set_mesh(g);
    Batch b;
    b.runs = 2;
    b.names["run"] = {"b", "a"};
    w->add_runs(b);
    w->close();
  }
  CHECK(validate_file(path).errors() == 0);
  extract_file(path, part, Selection::list({1}));
  write_copy_file(path, copy);
  for (const std::string& p : {path, part, copy}) {
    auto r = Reader::open(p);
    const Schema& s = r->schema();
    CHECK(s.mesh_label("node_labels/vertex")->dtype == DType::Int64);
    CHECK(s.mesh_label("cell_labels/zone")->dtype == DType::Int32);
    CHECK(s.mesh_label("cell_labels/kind")->dtype == DType::Int64);
    CHECK(s.label("run")->dtype == DType::Int64);
    CHECK(read_i64(*r, "node_labels/vertex") == std::vector<std::int64_t>({-7, wide, 32, -7}));
    CHECK(read_i64(*r, "cell_labels/zone") == std::vector<std::int64_t>({-7}));
    CHECK(read_i64(*r, "cell_labels/kind") == std::vector<std::int64_t>({1}));
    CHECK(r->table("kind") == std::vector<std::string>({"fluid", "solid"}));
    CHECK(read_i64(*r, "run") == (p == part ? std::vector<std::int64_t>({0})
                                            : std::vector<std::int64_t>({1, 0})));
  }
  CHECK(validate_file(part).errors() == 0 && validate_file(copy).errors() == 0);
  if (!std::getenv("GAMUT_KEEP")) {
    for (const std::string& p : {path, part, copy}) std::remove(p.c_str());
  }
}

// A changing mesh allocates each mesh label at its dtype, appends at it, and
// a copy keeps it.
void test_changing_mesh_label_width() {
  const std::string path = "wr_changing_label_width.gamut";
  const std::string part = "wr_changing_label_width_part.gamut";
  const std::int64_t wide = 9007199254740993LL;
  {
    auto w = Writer::create(path, "tests", "changing", "run");
    w->declare_coordinates("m", DType::Float64, 2);
    MeshLabel vertex;
    vertex.where = "node";
    vertex.name = "vertex";
    vertex.dtype = DType::Int64;
    w->declare_mesh_label(vertex, {});
    MeshLabel zone;   // int32 unless set
    zone.where = "cell";
    zone.name = "zone";
    w->declare_mesh_label(zone, {});
    Batch b;
    b.runs = 2;
    Geometry one = grid(2, 2);
    one.labels["vertex"] = {wide, -wide, 3, -4};
    one.labels["zone"] = {wide};
    Geometry two = grid(3, 2);
    two.labels["vertex"] = {1, 2, 3, wide, 5, 6};
    two.labels["zone"] = {7, -8};
    b.run_geometry = {one, two};
    CHECK(rule_of([&] { w->add_runs(b); }) == "E4");
    b.run_geometry[0].labels["zone"] = {-9};
    w->add_runs(b);
    w->close();
  }
  {
    auto w = Writer::open_append(path);
    Batch b;
    b.runs = 1;
    Geometry three = grid(2, 2);
    three.labels["vertex"] = {0, 0, 0, -wide};
    three.labels["zone"] = {11};
    b.run_geometry = {three};
    w->add_runs(b);
    w->close();
  }
  CHECK(validate_file(path).errors() == 0);
  extract_file(path, part, Selection::list({1, 2}));
  CHECK(validate_file(part).errors() == 0);
  {
    auto r = Reader::open(path);
    CHECK(r->schema().rows == 3);
    CHECK(r->schema().mesh_label("node_labels/vertex")->dtype == DType::Int64);
    CHECK(r->schema().mesh_label("cell_labels/zone")->dtype == DType::Int32);
    CHECK(read_i64(*r, "node_labels/vertex", Selection::list({0})) ==
          std::vector<std::int64_t>({wide, -wide, 3, -4}));
    CHECK(read_i64(*r, "cell_labels/zone", Selection::list({0})) ==
          std::vector<std::int64_t>({-9}));
    CHECK(read_i64(*r, "node_labels/vertex", Selection::list({2})) ==
          std::vector<std::int64_t>({0, 0, 0, -wide}));
  }
  {
    auto r = Reader::open(part);
    CHECK(r->schema().rows == 2);
    CHECK(r->schema().mesh_label("node_labels/vertex")->dtype == DType::Int64);
    CHECK(r->schema().mesh_label("cell_labels/zone")->dtype == DType::Int32);
    CHECK(read_i64(*r, "node_labels/vertex", Selection::list({0})) ==
          std::vector<std::int64_t>({1, 2, 3, wide, 5, 6}));
    CHECK(read_i64(*r, "cell_labels/zone", Selection::list({0})) ==
          std::vector<std::int64_t>({7, -8}));
    CHECK(read_i64(*r, "node_labels/vertex", Selection::list({1})) ==
          std::vector<std::int64_t>({0, 0, 0, -wide}));
  }
  if (!std::getenv("GAMUT_KEEP")) {
    for (const std::string& p : {path, part}) std::remove(p.c_str());
  }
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
  // R5-1: categories declared up front, runs arriving out of code order.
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
    CHECK(rule_of([&] { w->add_runs(b); }) == "E26");   // refused again, as it was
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
  const std::string path = "wr_long_names.gamut", empty = "wr_long_empty.gamut";
  std::remove(path.c_str());
  std::remove(empty.c_str());
  const std::string longer(300000, 'n');
  {
    // Declared, with no rows: the table is written whole on close.
    auto w = Writer::create(empty, "tests", "", "fixed");
    w->declare_parameter(param("a", "design", "1"));
    w->declare_label("case", "categorical", {"ok", longer});
    w->close();
  }
  CHECK(validate_file(empty).findings.empty());
  CHECK((Reader::open(empty)->schema().tables.at("case") == std::vector<std::string>{"ok", longer}));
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
    CHECK(rule_of([&] { add(*w, {longer + "nn"}); }) == "error");   // and again, the same
    add(*w, {"ok"});
    w->close();
  }
  const Report rep = validate_file(path);
  CHECK(rep.findings.size() == 1 && rep.findings[0].rule == "W5");   // the group
  auto r = Reader::open(path);
  CHECK((r->schema().tables.at("case") == std::vector<std::string>{"ok", longer, longer + "n"}));
  CHECK((read_i64(*r, "case") == std::vector<std::int64_t>{0, 1, 0, 2, 0}));
  r.reset();
  if (!std::getenv("GAMUT_KEEP")) {
    std::remove(path.c_str());
    std::remove(empty.c_str());
  }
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
    if (x.rule == "W4") CHECK(x.message == "row 2, value 0 (counting from 0) is outside the bounds [200, 400]");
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

Value f64_value(const std::vector<double>& v, std::vector<std::int64_t> shape) {
  std::vector<unsigned char> b(v.size() * 8);
  if (!b.empty()) std::memcpy(b.data(), v.data(), b.size());
  return Value::numbers(DType::Float64, std::move(shape), std::move(b));
}

// The stored data of a model of type nearest (spec section 7.5), as a file
// holds it: columns, their widths (left out when empty) and bounds, x as
// points x values, and each output's shape and values.  Data only.
struct NearestData {
  std::vector<std::string> columns;
  std::vector<std::int64_t> widths;
  std::vector<double> lower, upper;
  std::vector<std::int64_t> x_shape;
  std::vector<double> x;
  std::map<std::string, std::pair<std::vector<std::int64_t>, std::vector<double>>> outputs;
};

Dict nearest_data(const NearestData& n) {
  Dict d;
  d["columns"] = Value::strings({static_cast<std::int64_t>(n.columns.size())}, n.columns);
  if (!n.widths.empty()) {
    std::vector<unsigned char> b(n.widths.size() * 8);
    std::memcpy(b.data(), n.widths.data(), b.size());
    d["widths"] = Value::numbers(DType::Int64, {static_cast<std::int64_t>(n.widths.size())}, std::move(b));
  }
  d["lower"] = f64_value(n.lower, {static_cast<std::int64_t>(n.lower.size())});
  d["upper"] = f64_value(n.upper, {static_cast<std::int64_t>(n.upper.size())});
  d["x"] = f64_value(n.x, n.x_shape);
  Dict outputs;
  for (const auto& kv : n.outputs) outputs[kv.first] = f64_value(kv.second.second, kv.second.first);
  d["outputs"] = Value::dict(std::move(outputs));
  return d;
}

// A model of type nearest over an array: its data is checked as the format
// requires, and evaluation, which computes no model, asks the caller for its
// answers as for any other type.  The array is taken as rows x length,
// values outside the domain are reported, and the caller's answers written.
void test_array_model_and_evaluation() {
  const std::string model = "wr_array_model.gamut", out = "wr_array_eval.gamut";
  for (const auto& p : {model, out}) std::remove(p.c_str());
  NearestData nm;
  nm.columns = {"mach", "prof"};
  nm.widths = {1, 2};
  nm.lower = {0.0, 0.0};
  nm.upper = {1.0, 10.0};
  nm.x_shape = {2, 3};
  nm.x = {0.5, 0.0, 0.0,     // point 0
          0.5, 10.0, 10.0};  // point 1
  nm.outputs["q"] = {{2}, {1.0, 2.0}};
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
    NearestData wrong = nm;
    wrong.widths = {1, 1};
    wrong.x_shape = {2, 2};
    wrong.x = {0.5, 0.0, 0.5, 10.0};
    CHECK(rule_of([&] { w->add_model("nn", "nearest", {"mach", "prof"}, nearest_data(wrong), ""); }) ==
          "E17");
    NearestData narrow = nm;
    narrow.lower = {0.0, 1.0};
    CHECK(rule_of([&] { w->add_model("nn", "nearest", {"mach", "prof"}, nearest_data(narrow), ""); }) ==
          "E17");
    CHECK(rule_of([&] { w->add_model("nn", "nearest", {"mach"}, nearest_data(nm), ""); }) == "E17");
    w->add_model("nn", "nearest", {"mach", "prof"}, nearest_data(nm), "");
    w->close();
  }
  const Report mrep = validate_file(model);
  CHECK(mrep.errors() == 0);
  if (mrep.errors() != 0) {
    for (const auto& line : rules_of(mrep)) std::fprintf(stderr, "  %s\n", line.c_str());
  }
  const Request values{"q", "values", ""};
  {
    auto r = Reader::open(model);
    // The stored data reads back as written.
    const NearestLayout back = nearest_from(r->model_numbers("nn"));
    CHECK(back.columns == std::vector<std::string>({"mach", "prof"}));
    CHECK(back.widths == std::vector<std::int64_t>({1, 2}) && back.points == 2);
    CHECK(back.outputs == (std::map<std::string, std::int64_t>{{"q", 1}}));
    Evaluation ev(*r, 3, out);
    ev.values("mach", f64({0.5, 0.5, 0.5}));
    // length x rows is refused: 2 x 3 is not 3 x 2.
    CHECK(rule_of([&] { ev.values("prof", f64({1, 2, 3, 4, 5, 6}), 2); }) == "E5");
    CHECK(rule_of([&] { ev.values("prof", f64({1, 2, 3, 4, 5})); }) == "E5");
    CHECK(rule_of([&] { ev.values("wing", f64({1, 2, 3})); }) == "E2");
    ev.values("prof", f64({1, 2, 9, 9, 4, 12}), 3);
    ev.ready();
    CHECK(ev.warnings().size() == 1 &&
          ev.warnings()[0].find("prof is outside the model's domain [0, 10] in 1 of 3 rows (1 value)") !=
              std::string::npos);
    CHECK(ev.input_shape("prof") == std::vector<std::int64_t>({3, 2}));
    // A nearest model is run by the caller, like any type: nothing is filled in.
    CHECK(ev.models() == std::vector<std::string>({"nn"}));
    CHECK(ev.requests("nn") == std::vector<Request>({values}));
    CHECK(rule_of([&] { ev.finish(); }) == "error");
    // Answers of another count, or to what was not asked, are refused and
    // leave the request unanswered.
    CHECK(rule_of([&] { ev.answer("nn", values, f64({7.0, 8.0})); }) == "E5");
    CHECK(rule_of([&] { ev.answer("nn", values, f64({7.0, 8.0, 9.0, 10.0})); }) == "E5");
    CHECK(rule_of([&] { ev.answer("nn", Request{"q", "std", ""}, f64({7.0, 8.0, 9.0})); }) == "error");
    CHECK(rule_of([&] { ev.answer("other", values, f64({7.0, 8.0, 9.0})); }) == "error");
    CHECK(rule_of([&] { ev.finish(); }) == "error");
    ev.answer("nn", values, f64({7.0, 8.0, 9.0}));
    ev.finish();
  }
  {
    auto r = Reader::open(out);
    CHECK(read_i64(*r, "row") == std::vector<std::int64_t>({0, 1, 2}));
    CHECK(read_f64(*r, "q") == std::vector<double>({7.0, 8.0, 9.0}));
    CHECK(read_f64(*r, "prof") == std::vector<double>({1, 2, 9, 9, 4, 12}));
    std::map<std::string, std::string> d;
    for (const auto& kv : r->describe("prof")) d[kv.first] = kv.second;
    CHECK(d["kind"] == "array" && d["length"] == "2" && !d["upper"].empty());
  }
  const Report erep = validate_file(out);
  CHECK(erep.errors() == 0 && has_rule(erep, "W4", "prof"));
  // A nearest model's data without widths reads as one value per column.
  NearestData flat = nm;
  flat.columns = {"a", "b"};
  flat.widths.clear();
  flat.x_shape = {2, 2};
  flat.x = {0.0, 0.0, 1.0, 1.0};
  CHECK(nearest_from(nearest_data(flat)).widths == std::vector<std::int64_t>({1, 1}));
  NearestData zero = nm;
  zero.widths = {1, 0};
  CHECK(rule_of([&] { nearest_from(nearest_data(zero)); }) == "E17");
  NearestData none = nm;
  none.x_shape = {0, 3};
  none.x.clear();
  none.outputs["q"] = {{0}, {}};
  CHECK(rule_of([&] { nearest_from(nearest_data(none)); }) == "E17");
  NearestData skewed = nm;
  skewed.outputs["q"] = {{3}, {1.0, 2.0, 3.0}};
  CHECK(rule_of([&] { nearest_from(nearest_data(skewed)); }) == "E17");
  if (!std::getenv("GAMUT_KEEP")) {
    for (const auto& p : {model, out}) std::remove(p.c_str());
  }
}

// A file written elsewhere can lack a declaration the writer requires.
// Catch it before exposing any model request to application code.
void test_model_declarations() {
  const std::string model = "wr_declaration.gamut", out = "wr_declared_answer.gamut";
  std::remove(model.c_str());
  std::remove(out.c_str());
  {
    auto w = Writer::create_model(model, "tests", "", "fixed");
    Parameter x = param("x", "condition", "1");
    x.lower = 0.0;
    x.upper = 1.0;
    w->declare_parameter(x);
    Result y = scalar("y", "1");
    y.model = "fit";
    y.output = "y";
    w->declare_result(y);
    w->add_model("fit", "test.external", {"x"}, {}, "");
    w->close();
  }
  CHECK(validate_file(model).errors() == 0);
  for (const std::string inputs : {" ", "unknown", "x"}) {
    {
      File f = File::open_write(model);
      f.replace_attr("/models/fit", "inputs", AttrValue::text(inputs));
      if (inputs == "x") f.replace_attr("/models/fit", "type", AttrValue::text(""));
    }
    CHECK(has_rule(validate_file(model), "E17", "models/fit"));
    {
      auto r = Reader::open(model);
      Evaluation ev(*r, 1, out);
      ev.values("x", f64({0.5}));
      CHECK(rule_of([&] { ev.ready(); }) == "E17");
    }
    CHECK(!std::ifstream(out).good());
  }
  std::remove(model.c_str());
}

// Section 12 stores no uint8. A tree holds bytes exactly, for a gamut/2
// contract, so the writer refuses them, nested or empty, before the model
// exists and leaves the file writable. Reading and validation refuse a file
// that holds them, and a nearest model does not take them as numbers.
void test_model_bytes_refused() {
  const std::string path = "wr_model_bytes.gamut";
  std::remove(path.c_str());
  gamut_error e{};
  gamut_file* f = nullptr;
  CHECK(gamut_create_model(path.c_str(), "tests", nullptr, nullptr, &f, &e) == 0);
  CHECK(gamut_declare_parameter(f, "x", "design", "1", GAMUT_FLOAT64, 1, 0.0, 1.0, "", &e) == 0);
  CHECK(gamut_declare_result(f, "y", "scalar", "1", GAMUT_FLOAT64, "", "", 0, 0.0, "", "", "", "",
                             -1, "fit", "y", &e) == 0);
  const unsigned char bytes[] = {0, 128, 255};
  const int64_t three[] = {3}, empty[] = {0, 2};
  const char* reads[] = {"x"};
  for (const std::string key : {"raw", "nested/raw", "none"}) {
    const bool none = key == "none";
    gamut_tree* t = nullptr;
    CHECK(gamut_tree_new(&t, &e) == 0);
    CHECK(gamut_tree_set_array(t, key.c_str(), GAMUT_UINT8, none ? nullptr : bytes, none ? 0 : 3,
                               none ? 2 : 1, none ? empty : three, &e) == 0);
    int dtype = 0, rank = 0;
    int64_t shape[8] = {};
    unsigned char back[3] = {};
    CHECK(gamut_tree_array_info(t, key.c_str(), &dtype, &rank, shape, 8, &e) == 0);
    CHECK(dtype == GAMUT_UINT8 && rank == (none ? 2 : 1) && shape[0] == (none ? 0 : 3));
    CHECK(gamut_tree_array(t, key.c_str(), back, sizeof back, &e) == 0);
    CHECK(none ? back[0] == 0 : std::memcmp(back, bytes, sizeof bytes) == 0);
    CHECK((gamut_tree_array(t, key.c_str(), nullptr, sizeof back, &e) == 0) == none);
    CHECK(gamut_add_model(f, "fit", "linear", reads, 1, t, "", &e) != 0 &&
          std::string(e.rule) == "E18");
    gamut_tree_free(t);
  }
  gamut_tree* t = nullptr;
  CHECK(gamut_tree_new(&t, &e) == 0);
  const signed char flags[] = {0, 1};
  const int64_t two[] = {2};
  CHECK(gamut_tree_set_array(t, "flags", GAMUT_INT8, flags, 2, 1, two, &e) == 0);
  CHECK(gamut_add_model(f, "fit", "linear", reads, 1, t, "", &e) == 0);
  gamut_tree_free(t);
  CHECK(gamut_close(f, &e) == 0);
  CHECK(validate_file(path).errors() == 0);
  {
    const Dict numbers = Reader::open(path)->model_numbers("fit");
    CHECK(numbers.size() == 1 && numbers.at("flags").dtype() == DType::Int8);
  }
  {
    File h = File::open_write(path);
    h.create_dataset("/models/fit/raw", DType::UInt8, 0, {3}, {}, {}, {});
    h.write("/models/fit/raw", DType::UInt8, {0}, {3}, bytes);
    h.make_scale("/models/fit/gamut_raw_d0", 3, false);
    h.attach_scale("/models/fit/raw", "/models/fit/gamut_raw_d0", 0);
  }
  CHECK(rule_of([&] { Reader::open(path)->model_numbers("fit"); }) == "E18");
  CHECK(has_rule(validate_file(path), "E18", "models/fit"));

  const char* columns[] = {"x"};
  const double half[] = {0.5}, one[] = {1.0};
  const int64_t by_one[] = {1, 1};
  CHECK(gamut_tree_new(&t, &e) == 0);
  CHECK(gamut_tree_set_strings(t, "columns", columns, 1, &e) == 0);
  CHECK(gamut_tree_set_array(t, "upper", GAMUT_FLOAT64, one, 1, 1, by_one, &e) == 0);
  CHECK(gamut_tree_set_array(t, "x", GAMUT_FLOAT64, half, 1, 2, by_one, &e) == 0);
  CHECK(gamut_tree_set_array(t, "outputs/y", GAMUT_FLOAT64, one, 1, 1, by_one, &e) == 0);
  CHECK(gamut_tree_set_array(t, "lower", GAMUT_FLOAT64, half, 1, 1, by_one, &e) == 0);
  CHECK(gamut_nearest_check(t, &e) == 0);
  CHECK(gamut_tree_set_array(t, "lower", GAMUT_UINT8, bytes, 1, 1, by_one, &e) == 0);
  CHECK(gamut_nearest_check(t, &e) != 0 && std::string(e.rule) == "E17");
  gamut_tree_free(t);
  if (!std::getenv("GAMUT_KEEP")) std::remove(path.c_str());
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

// What is left beside a file by its append sessions: the lock file and
// the copies.
std::vector<std::string> beside(const std::string& path, const std::string& suffix = ".appending") {
  std::vector<std::string> out;
  const std::filesystem::path p = std::filesystem::absolute(path);
  const std::string prefix = p.filename().string() + suffix;
  for (const auto& e : std::filesystem::directory_iterator(p.parent_path())) {
    const std::string name = e.path().filename().string();
    if (name.compare(0, prefix.size(), prefix) == 0) out.push_back(name);
  }
  return out;
}

// A run-table column grows with each run, so appending refuses one that
// cannot grow (E25) before writing anything.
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

// A batch of 0 runs stores nothing, so one that holds values is refused:
// its runs would be lost without a word.
void test_batch_of_no_runs() {
  const std::string path = "wr_no_runs.gamut";
  std::remove(path.c_str());
  auto w = Writer::create(path, "tests", "changing", "run");
  w->declare_coordinates("m", DType::Float64, 2);
  w->declare_parameter(param("x", "condition", "1"));
  w->declare_label("run", "group", {});
  Batch empty;
  empty.values["x"] = f64({});
  empty.names["run"] = {};
  CHECK(w->add_runs(empty) == 0);
  Batch values = empty, names = empty, geometry = empty;
  values.values["x"] = f64({1, 2, 3});
  names.names["run"] = {"a"};
  geometry.run_geometry.resize(1);
  for (const Batch& b : {values, names, geometry}) {
    CHECK(rule_of([&] { w->add_runs(b); }) == "E5");
  }
  w->close();
  CHECK(Reader::open(path)->schema().rows == 0);
  std::remove(path.c_str());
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

// A dimension of more entries than HDF5 puts in one chunk (2^30 float32),
// which a large solver's nodes and connectivity reach.
void test_long_dimensions() {
  const std::string path = "wr_long.gamut";
  for (const std::int64_t n : {(std::int64_t(1) << 30) - 1, std::int64_t(1) << 30, std::int64_t(5) << 30}) {
    std::remove(path.c_str());
    {
      auto w = Writer::create(path, "tests", "shared", "run");
      w->declare_coordinates("m", DType::Float64, 3);
      w->declare_result(field("p", "node", "Pa", DType::Float32));
      Geometry g;
      g.n_nodes = n;
      g.axes = 3;
      w->set_mesh(g);
      w->close();
    }
    CHECK(validate_file(path).findings.empty());
    CHECK(Reader::open(path)->schema().mesh.n_nodes == n);
    File f = File::open_write(path);
    f.make_scale("/mesh/index", static_cast<hsize_t>(n), false);
    const DsetInfo i = f.dataset_info("/mesh/index");
    CHECK(i.is_scale && i.shape == std::vector<hsize_t>({static_cast<hsize_t>(n)}));
  }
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

// A writer that gives up removes the file it created and no other: when that
// one was moved or deleted and another job put its file at the path, that
// job's file stays, and the message says so.
void test_giving_up_leaves_another_file() {
  namespace fs = std::filesystem;
  const std::string path = "wr_taken.gamut", moved = "wr_taken_moved.gamut";
  auto began = [&] {
    std::remove(path.c_str());
    auto w = Writer::create(path, "tests", "shared", "fixed");   // cannot be closed: its mesh is not set
    w->declare_coordinates("m", DType::Float64, 2);
    return w;
  };
  auto another = [&] { std::ofstream(path) << kUnrelated; };

  began()->abandon(true);
  CHECK(!fs::exists(path));
  for (const bool keep : {false, true}) {   // the first file is deleted, or lives on by another name
    auto w = began();
    if (keep) fs::rename(path, moved);
    else fs::remove(path);
    another();
    w->abandon(true);
    CHECK(file_bytes(path) == kUnrelated);
    CHECK(fs::exists(moved) == keep);
  }
  {   // another study, finished meanwhile
    auto w = began();
    fs::remove(path);
    xy_table(path, {1, 2, 3});
    w->abandon(true);
    CHECK(Reader::open(path)->schema().rows == 3);
  }

  // What the error of a failed write says of it.
  auto gives_up = [&](const std::function<void()>& meanwhile) {
    std::remove(path.c_str());
    File f = File::create(path);
    meanwhile();
    return f.discard(path);
  };
  const std::string named = fs::path(path).string();
  CHECK(gives_up([] {}) == "the incomplete \"" + named + "\" was removed");
  CHECK(!fs::exists(path));
  CHECK(gives_up([&] { fs::remove(path); }) == "the incomplete file is no longer at \"" + named + "\"");
  CHECK(gives_up([&] { fs::remove(path); another(); }).find("\" was left as it is") != std::string::npos);
  CHECK(file_bytes(path) == kUnrelated);

  // An evaluation is a writer too.
  const std::string model = "wr_taken_model.gamut";
  std::remove(model.c_str());
  {
    auto w = Writer::create_model(model, "tests", "", "fixed");
    Parameter x = param("x", "condition", "1");
    x.lower = 0.0;
    x.upper = 1.0;
    w->declare_parameter(x);
    Result y = scalar("y", "1");
    y.model = "fit";
    y.output = "y";
    w->declare_result(y);
    w->add_model("fit", "test.external", {"x"}, {}, "");
    w->close();
  }
  std::remove(path.c_str());
  {
    const auto r = Reader::open(model);
    Evaluation unfinished(*r, 1, path);
    fs::remove(path);
    another();
  }
  CHECK(file_bytes(path) == kUnrelated);
  for (const std::string& p : {path, moved, model}) std::remove(p.c_str());
}

#endif

#if defined(__linux__)
// --- a step that fails halfway ------------------------------------------------

// `n` runs numbered from `first`, each value of which follows from its
// number: on a shared mesh whose coordinates change per run, or on one that
// changes per group, five runs to a group.
Batch numbered(int first, int n, bool changing, const std::string& name) {
  Batch b;
  b.runs = n;
  std::vector<double> x, w, p;
  for (int i = first; i < first + n; ++i) {
    x.push_back(i);
    w.insert(w.end(), {1.0 * i, 2.0 * i});
    const std::string part = "part " + std::to_string(i / 5);
    const int nx = changing ? 2 + i / 5 % 2 : 2;
    p.insert(p.end(), static_cast<std::size_t>(2 * nx), i);
    b.names["case"].push_back(name + std::to_string(i % 3));
    if (changing) {
      b.names["part"].push_back(part);
      b.member_geometry[part] = grid(nx, 2, i / 5 + 1.0);
    } else {
      b.run_geometry.push_back(grid(2, 2, i + 1.0, false));
    }
  }
  b.values["x"] = f64(x);
  b.values["y"] = f64(x);
  b.values["w"] = f64(w);
  b.values["p"] = f64(p);
  return b;
}

void numbered_study(const std::string& path, bool changing) {
  std::remove(path.c_str());
  auto w = Writer::create(path, "tests", changing ? "changing" : "shared",
                          changing ? "group:part" : "run");
  w->declare_coordinates("m", DType::Float32, 2);
  w->declare_parameter(param("x", "condition", "1"));
  w->declare_array(array("w", "condition", "1", 2));
  w->declare_label("case", "categorical", {});
  if (changing) w->declare_label("part", "group", {});
  w->declare_result(scalar("y", "1"));
  w->declare_result(field("p", "node", "1"));
  if (!changing) {
    Geometry g = grid(2, 2);
    g.points = f64({});
    w->set_mesh(g);
  }
  w->set_attribute("title", "old");
  w->set_note("note", AttrValue::text("old"));
  w->set_private("record", std::vector<unsigned char>(100, 'o'));
  w->add_runs(numbered(0, 300, changing, "a"));
  w->close();
}

// Whether the study holds runs 0 to 299 and those `added`, each whole, and
// the note, record and title it had or the new ones.
bool numbered_whole(const std::string& path, bool changing, const std::vector<int>& added,
                    bool note, bool record, bool title) {
  if (validate_file(path).errors() != 0) return false;
  auto r = Reader::open(path);
  const std::vector<double> x = read_f64(*r, "x"), w = read_f64(*r, "w");
  std::vector<double> expected;
  for (int i = 0; i < 300; ++i) expected.push_back(i);
  expected.insert(expected.end(), added.begin(), added.end());
  if (x != expected || read_f64(*r, "y") != x) return false;
  for (std::size_t k = 0; k < x.size(); k += k + 97 < x.size() ? 97U : 1U) {
    const auto row = Selection::list({static_cast<std::int64_t>(k)});
    const int i = static_cast<int>(x[k]);
    const std::size_t nodes = changing && i / 5 % 2 == 1 ? 6 : 4;
    const auto points = read_f64(*r, "coordinates", row);
    if (w[2 * k] != i || w[2 * k + 1] != 2.0 * i || points.back() != (changing ? i / 5 : i) + 1.0 ||
        read_f64(*r, "node_fields/p", row) != std::vector<double>(nodes, i)) {
      return false;
    }
  }
  const std::vector<unsigned char> bytes(record ? 90 : 100, record ? 'n' : 'o');
  std::vector<unsigned char> stored(r->file().dataset_info("/private/record").shape[0]);
  r->file().read("/private/record", DType::UInt8, {}, stored.data(), stored.size());
  return stored == bytes && r->schema().title == (title ? "new" : "old") &&
         r->file().attributes("/notes").size() == 1 &&
         r->file().attributes("/notes")[0].value == AttrValue::text(note ? "new" : "old");
}

// One append session in which the k-th allocation (or write) fails, in a
// program that goes on after an error and closes. Afterwards the study holds
// what succeeded and nothing else, or is as it was, byte for byte. False when
// the session had fewer than k.
bool append_failing_at(long k, long& countdown, const std::string& base, const std::string& path,
                       bool changing) {
  std::filesystem::copy_file(base, path, std::filesystem::copy_options::overwrite_existing);
  const Batch few = numbered(300, 7, changing, "a longer name "), many = numbered(307, 600, changing, "b");
  const std::vector<unsigned char> record(90, 'n');
  Constant area;
  area.name = "area";
  area.units = "m2";
  long left = k;
  bool last = false;
  std::string said;
  g_failed = false;
  auto succeeds = [&](const std::function<void()>& step) {
    if (!g_failed) countdown = left;
    last = false;
    try {
      step();
      last = true;
    } catch (const std::exception& e) {
      countdown = -1;
      said += std::string(e.what()) + " | ";
    }
    left = countdown;
    countdown = -1;
    return last;
  };
  bool note = false, private_record = false, title = false;
  std::vector<int> added;
  auto w = Writer::open_append(path);
  if (succeeds([&] { w->add_runs(few); })) {
    for (int i = 300; i < 307; ++i) added.push_back(i);
  }
  note = succeeds([&] { w->set_note("note", AttrValue::text("new")); });
  private_record = succeeds([&] { w->set_private("record", record); });
  succeeds([&] { w->set_constant(area); });
  title = succeeds([&] { w->set_attribute("title", "new"); });
  if (succeeds([&] { w->add_runs(many); })) {
    for (int i = 307; i < 907; ++i) added.push_back(i);
  }
  if (!succeeds([&] { w->close(); })) succeeds([&] { w->close(); });
  w.reset();
  const bool good = beside(path).empty() &&
                    (last ? numbered_whole(path, changing, added, note, private_record, title)
                          : file_bytes(path) == file_bytes(base));
  CHECK(good);
  if (!good) std::fprintf(stderr, "failure %ld, closed %d: %s\n", k, last, said.c_str());
  return g_failed;
}

// Every `step`-th allocation of such a session, or every write, fails in turn.
void failing_appends(long& countdown, long step) {
  const std::string base = "wr_halfway_base.gamut", path = "wr_halfway.gamut";
  for (const bool changing : {false, true}) {
    numbered_study(base, changing);
    long k = 0;
    while (append_failing_at(k, countdown, base, path, changing)) k += step;
    CHECK(k > 0);
  }
  std::remove(base.c_str());
  std::remove(path.c_str());
}

// A changed timestamp makes close compare the bytes. Replace the file
// after the read starts: the open descriptor still yields the old bytes.
struct Replacement {
  FileState original;
  const char* from;
  const char* to;
  bool done = false;
  static thread_local Replacement* pending;
  ~Replacement() { pending = nullptr; }
};

thread_local Replacement* Replacement::pending = nullptr;

ssize_t after_read(int fd, ssize_t n) {
  auto* r = Replacement::pending;
  // The session may read a clone first.
  if (n > 0 && r && state_of(fd).same_file(r->original)) {
    Replacement::pending = nullptr;
    r->done = std::rename(r->from, r->to) == 0;
  }
  return n;
}

extern "C" ssize_t __real_pread(int, void*, size_t, off_t);
extern "C" ssize_t __real_pread64(int, void*, size_t, off64_t);
extern "C" ssize_t __wrap_pread(int fd, void* data, size_t size, off_t at) {
  return after_read(fd, __real_pread(fd, data, size, at));
}
extern "C" ssize_t __wrap_pread64(int fd, void* data, size_t size, off64_t at) {
  return after_read(fd, __real_pread64(fd, data, size, at));
}

void test_replaced_during_comparison() {
  namespace fs = std::filesystem;
  char dir[] = "wr_compare_XXXXXX";
  const char* made = mkdtemp(dir);
  CHECK(made != nullptr);
  if (!made) return;
  const std::string path = std::string(dir) + "/study.gamut", other = path + ".new";
  xy_table(path, {1, 2});
  xy_table(other, {7});
  const std::string theirs = file_bytes(other);
  auto w = Writer::open_append(path);
  add_xy(*w, 3);
  fs::last_write_time(path, fs::last_write_time(path) + std::chrono::seconds(2));
  std::string said;
  {
    Replacement replacement{{}, other.c_str(), path.c_str()};
    CHECK(state_of(path, replacement.original).empty());
    Replacement::pending = &replacement;
    said = refusal([&] { w->close(); });
    CHECK(replacement.done);
  }
  CHECK(said.find("replaced or changed") != std::string::npos);
  CHECK(file_bytes(path) == theirs && beside(path).empty());
  const auto kept = beside(path, ".appended-");
  CHECK(kept.size() == 1);
  if (kept.size() == 1) {
    CHECK(said.find(kept.front()) != std::string::npos);
    const auto r = Reader::open((fs::path(dir) / kept.front()).string());
    CHECK(read_f64(*r, "x", Selection::all()) == std::vector<double>({1, 2, 3}));
    CHECK(read_f64(*r, "y", Selection::all()) == std::vector<double>({2, 4, 6}));
  }
  if (!std::getenv("GAMUT_KEEP")) fs::remove_all(dir);
}

void test_append_without_memory() { failing_appends(g_failing_allocation, 401); }

int child_failing_writes() {
  failing_appends(g_failing_write, 1);
  return g_failures == 0 ? 0 : 1;
}

void test_append_with_a_failing_write() {
  const int status = run_child({"failing_writes"});
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}
#endif

#if !defined(_WIN32)
int child_main(int argc, char** argv) {
  const std::string name = argc > 2 ? argv[2] : "";
  if (name == "write" && argc == 6) {
    return child_write(argv[3], std::string(argv[4]) == "append",
                       static_cast<rlim_t>(std::stoull(argv[5])));
  }
  if (name == "moved" && argc == 4) return child_moved(argv[3]);
#if defined(__linux__)
  if (name == "failing_writes") return child_failing_writes();
#endif
  return 8;
}
#endif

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

// Another program that takes no lock replaces the file while it is open to
// append to: its file stays, and the runs stay in a copy of their own.
void test_append_to_a_replaced_file() {
  const std::string path = "rf.gamut", other = "rf_other.gamut";
  std::string kept;
  xy_table(path, {1, 2});
  xy_table(other, {7});
  const std::string theirs = file_bytes(other);
  gamut_file* f = nullptr;
  gamut_error err{};
  CHECK(gamut_open_append(path.c_str(), &f, &err) == 0);
  CHECK(gamut_set_note_float(f, "bound", 1.0, &err) == 0);
  std::filesystem::rename(other, path);
  CHECK(gamut_close(f, &err) != 0);
  const std::string first = err.message;
  CHECK(first.find("replaced or changed") != std::string::npos);
  CHECK(gamut_close(f, &err) != 0 && err.message == first);   // the handle is good for this and gamut_abandon
  gamut_abandon(f, 1);
  CHECK(file_bytes(path) == theirs && beside(path).empty());
  for (const auto& e : std::filesystem::directory_iterator(".")) {
    const std::string name = e.path().filename().u8string();
    if (name.rfind(path + ".appended-", 0) == 0) kept = name;
  }
  CHECK(!kept.empty() && first.find(kept) != std::string::npos);
  if (!kept.empty()) CHECK(Reader::open(kept)->schema().rows == 2);

  // Replaced after the lock is taken and before the copy is made: refused
  // then, since what was checked is not what would be copied.
  xy_table(other, {8, 9});
  const std::string second = file_bytes(other);
  {
    const auto s = AppendSession::lock(path);
    std::filesystem::rename(other, path);
    CHECK(refusal([&] { s->copy(); }).find("while it was being opened") != std::string::npos);
  }
  // So is the same file written to meanwhile, whatever is copied then.
  {
    const auto s = AppendSession::lock(path);
    std::filesystem::last_write_time(path, std::filesystem::last_write_time(path) + std::chrono::seconds(2));
    CHECK(refusal([&] { s->copy(); }).find("while it was being opened") != std::string::npos);
  }
  CHECK(file_bytes(path) == second && beside(path).empty());
  if (!std::getenv("GAMUT_KEEP")) {
    std::remove(path.c_str());
    if (!kept.empty()) std::remove(kept.c_str());
  }
}

// A file evaluated from a model file (a nonempty evaluated_from) holds that
// model's answers: append joins it only with answers of the same model file,
// and refuses the rest, in either direction and among many sources, before
// a copy is made.  It is never opened to add runs from elsewhere, and no
// append session sets, changes or clears evaluated_from.  Files of no model
// file append as before.
void test_append_predictions() {
  const std::string dst = "ap_answers.gamut", same = "ap_same.gamut", other = "ap_other.gamut";
  const std::string plain = "ap_plain.gamut", blank = "ap_blank.gamut", part = "ap_part.gamut";
  xy_table(dst, {1}, "a");
  xy_table(same, {2}, "a");
  xy_table(other, {3}, "b");
  xy_table(plain, {4});
  xy_table(blank, {5});
  {
    // An empty evaluated_from names no model file.
    File f = File::open_write(blank);
    f.write_attr("/", "evaluated_from", AttrValue::text(""));
  }
  auto lineage = [](const std::string& message) {
    return message.find("evaluated_from") != std::string::npos;
  };
  const long long copies = AppendSession::copies_made();
  const std::string answers = file_bytes(dst), study = file_bytes(plain);
  const std::string many = refusal([&] { append_files(dst, {same, other}); });
  CHECK(many.find("source 2 of 2") != std::string::npos && lineage(many));
  CHECK(lineage(refusal([&] { append_file(dst, plain); })));
  CHECK(lineage(refusal([&] { append_file(plain, dst); })));
  CHECK(lineage(refusal([&] { append_files(plain, {blank, dst}); })));
  // Opened to add runs directly, or for rows of another origin than its own
  // (as when the file changed after the sources were checked).
  CHECK(lineage(refusal([&] { Writer::open_append(dst); })));
  CHECK(lineage(refusal([&] { Writer::open_append(dst, "b"); })));
  CHECK(lineage(refusal([&] { Writer::open_append(plain, "a"); })));
  gamut_file* f = nullptr;
  gamut_error err{};
  CHECK(gamut_open_append(dst.c_str(), &f, &err) != 0 && lineage(err.message));
  CHECK(AppendSession::copies_made() == copies);
  CHECK(file_bytes(dst) == answers && file_bytes(plain) == study);
  CHECK(beside(dst).empty() && beside(plain).empty());

  // Answers of the same model file join and keep their evaluated_from.
  CHECK(append_file(dst, same) == 1);
  {
    auto r = Reader::open(dst);
    CHECK(r->schema().evaluated_from == "a");
    CHECK(read_f64(*r, "x") == std::vector<double>({1, 2}));
  }
  CHECK(validate_file(dst).findings.empty());
  const std::string joined = file_bytes(dst);
  for (const std::string value : {"b", ""}) {
    auto w = Writer::open_append(dst, "a");
    CHECK(lineage(refusal([&] { w->set_attribute("evaluated_from", value); })));
    w->abandon(false);
  }
  {
    auto w = Writer::open_append(plain);
    CHECK(lineage(refusal([&] { w->set_attribute("evaluated_from", "a"); })));
    w->abandon(false);
  }
  CHECK(file_bytes(dst) == joined && file_bytes(plain) == study);
  CHECK(beside(dst).empty() && beside(plain).empty());

  // Files of no model file, an empty evaluated_from among them, as before.
  CHECK(append_files(plain, {blank}) == 1);
  CHECK(Reader::open(plain)->schema().rows == 2);
  // extract keeps evaluated_from.
  std::remove(part.c_str());
  extract_file(dst, part, Selection::list({1}));
  CHECK(Reader::open(part)->schema().evaluated_from == "a");
  if (!std::getenv("GAMUT_KEEP")) {
    for (const auto& p : {dst, same, other, plain, blank, part}) std::remove(p.c_str());
  }
}

// extract carries every private record: a file whose /private holds anything
// else (a group, a link, an attribute) is refused before the new file is
// made, and its bytes are as they were.  Flat records are copied, and what
// this library does not know is left out (spec section 17).
void test_extract_private_records() {
  const std::string src = "wr_extract_private.gamut", out = "wr_extract_private_out.gamut";
  const std::string nowhere = "wr_no_such_folder/out.gamut";   // a file made first would fail here
  auto flat_source = [&] {
    xy_table(src, {1, 2});
    auto w = Writer::open_append(src);
    w->set_private("notes", {1, 2, 3});
    w->close();
  };
  flat_source();
  {
    File f = File::open_write(src);
    f.make_group("/later_addition");
  }
  CHECK(has_rule(validate_file(src), "W5", "later_addition"));
  std::remove(out.c_str());
  extract_file(src, out, Selection::list({1}));
  {
    auto r = Reader::open(out);
    CHECK(r->private_names() == std::vector<std::string>({"notes"}));
    CHECK(r->private_record("notes") == std::vector<unsigned char>({1, 2, 3}));
    CHECK(read_f64(*r, "x") == std::vector<double>({2}));
  }
  CHECK(!File::open_read(out).exists("/later_addition"));
  CHECK(validate_file(out).errors() == 0);

  auto refused_first = [&](const std::string& where, const std::function<void(File&)>& spoil) {
    flat_source();
    {
      File f = File::open_write(src);
      spoil(f);
    }
    CHECK(validate_file(src).errors() == 0);
    const std::string was = file_bytes(src);
    const std::string why = refusal([&] { extract_file(src, nowhere, Selection::all()); });
    CHECK(why.find(where) != std::string::npos && why.find("writes nothing") != std::string::npos);
    if (why.find("writes nothing") == std::string::npos) std::fprintf(stderr, "  %s\n", why.c_str());
    CHECK(file_bytes(src) == was);
  };
  refused_first("private/", [](File& f) {   // a record in a group
    const std::vector<unsigned char> bytes = {7, 0, 255};
    f.make_group("/private/campaign");
    f.create_dataset("/private/campaign/mesh", DType::UInt8, 0, {3}, {}, {}, {});
    f.write("/private/campaign/mesh", DType::UInt8, {0}, {3}, bytes.data());
  });
  refused_first("private/", [](File& f) {   // a second name for a record
    CHECK(H5Lcreate_soft("/private/notes", f.get(), "/private/alias", H5P_DEFAULT, H5P_DEFAULT) >= 0);
  });
  refused_first("private/notes: the private record carries the attribute solver", [](File& f) {
    f.write_attr("/private/notes", "solver", AttrValue::text("SU2 8.1"));
  });
  refused_first(": private: it carries the attribute origin", [](File& f) {
    f.write_attr("/private", "origin", AttrValue::text("campaign 4"));
  });
  if (!std::getenv("GAMUT_KEEP")) {
    for (const auto& p : {src, out}) std::remove(p.c_str());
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

// A nearest model's output holds, for each point, what one row of the result
// or coordinates it serves holds (spec section 7.5), checked when the model
// file is written and when it is validated, with no evaluation involved:
// two points serving a scalar hold (2) values, not (2, 2); a node field
// (2, nodes); computed coordinates (2, nodes x axes).  The same data under
// a type the format does not define is that type's own business.
void test_nearest_output_widths() {
  const std::string path = "wr_nearest_widths.gamut";
  std::remove(path.c_str());
  NearestData base;
  base.columns = {"alpha"};
  base.lower = {0.0};
  base.upper = {1.0};
  base.x_shape = {2, 1};
  base.x = {0.0, 1.0};
  auto with = [&](const std::string& output, std::vector<std::int64_t> shape) {
    NearestData d = base;
    std::int64_t n = 1;
    for (const std::int64_t e : shape) n *= e;
    d.outputs[output] = {std::move(shape), std::vector<double>(static_cast<std::size_t>(n), 1.0)};
    return nearest_data(d);
  };
  Parameter alpha = param("alpha", "design", "1");
  alpha.lower = 0.0;
  alpha.upper = 1.0;
  // A model file serving the result `r` (or, without one, coordinates per
  // run) from the model nn of `type`; the close's refusal, or "".
  auto written = [&](const Result* r, const std::string& type, const Dict& numbers) {
    std::remove(path.c_str());
    const bool mesh = r == nullptr || r->where != "scalar";
    auto w = Writer::create_model(path, "tests", mesh ? "shared" : "", r == nullptr ? "run" : "fixed");
    w->declare_parameter(alpha);
    if (mesh) {
      Geometry g = grid(2, 2);   // 4 nodes, 1 cell
      if (r == nullptr) {
        w->declare_coordinates("m", DType::Float64, 2, "nn", "xy");
        g.points = Column();   // coordinates come per run
      } else {
        w->declare_coordinates("m", DType::Float64, 2);
      }
      w->set_mesh(g);
    }
    if (r != nullptr) w->declare_result(*r);
    w->add_model("nn", type, {"alpha"}, numbers, "");
    std::string why;
    try {
      w->close();
    } catch (const gamut_core::Error& e) {
      why = e.rule() + ": " + e.what();
      w->abandon(true);
    }
    return why;
  };
  Result cl = scalar("cl", "1");
  cl.model = "nn";
  cl.output = "cl";
  Result p = field("p", "node", "Pa");
  p.model = "nn";
  p.output = "p";
  Result q = field("q", "cell", "W m-2");
  q.model = "nn";
  q.output = "q";

  // The case evaluation used to catch: refused on close, and no file left.
  std::string why = written(&cl, "nearest", with("cl", {2, 2}));
  CHECK(why.rfind("E17: ", 0) == 0 && why.find("the output cl holds 2 values a point, not 1") != std::string::npos);
  CHECK(!exists(path));
  why = written(&cl, "nearest", with("other", {2}));
  CHECK(why.rfind("E17: ", 0) == 0 && why.find("there is no output called cl") != std::string::npos);
  CHECK(!exists(path));
  // One value a point serves a scalar, as (2) or (2, 1).
  for (const auto& shape : {std::vector<std::int64_t>{2}, std::vector<std::int64_t>{2, 1}}) {
    CHECK(written(&cl, "nearest", with("cl", shape)).empty());
    CHECK(validate_file(path).errors() == 0);
  }
  // Fields: one value a node or a cell, for each point.
  CHECK(written(&p, "nearest", with("p", {2, 4})).empty());
  CHECK(validate_file(path).errors() == 0);
  CHECK(written(&p, "nearest", with("p", {2})).rfind("E17: ", 0) == 0);
  CHECK(written(&q, "nearest", with("q", {2, 1})).empty());
  CHECK(written(&q, "nearest", with("q", {2, 4})).rfind("E17: ", 0) == 0);
  // Computed coordinates: nodes x axes values a point.
  CHECK(written(nullptr, "nearest", with("xy", {2, 8})).empty());
  CHECK(validate_file(path).errors() == 0);
  why = written(nullptr, "nearest", with("xy", {2, 4}));
  CHECK(why.rfind("E17: coordinates: ", 0) == 0);

  // Data a file already holds: written under another type, then named
  // nearest.  It opens and its data reads; validation reports E17.
  CHECK(written(&cl, "fitted", with("cl", {2, 2})).empty());
  CHECK(validate_file(path).errors() == 0);
  {
    File f = File::open_write(path);
    f.replace_attr("/models/nn", "type", AttrValue::text("nearest"));
  }
  const Report rep = validate_file(path);
  CHECK(has_rule(rep, "E17", "models/nn") && rep.errors() == 1);
  if (rep.errors() != 1) {
    for (const auto& line : rules_of(rep)) std::fprintf(stderr, "  %s\n", line.c_str());
  }
  {
    auto r = Reader::open(path);
    const NearestLayout nm = nearest_from(r->model_numbers("nn"));
    CHECK(nearest_output_size(nm, "cl") == 2);
    CHECK(rule_of([&] { nearest_output_size(nm, "cd"); }) == "E17");
  }
  std::remove(path.c_str());
}

// A nearest model serves values only (spec section 7.5): a std of its
// output is refused when the model file is written.  A file that already
// holds a nearest model breaking section 7.5 (written under another type,
// then renamed) is refused by readiness with E17 before any model or
// request is exposed, whoever would answer; a well-formed one is asked of
// the caller like any type.
void test_nearest_refused_before_dispatch() {
  const std::string path = "wr_nearest_dispatch.gamut", out = "wr_nearest_dispatch_out.gamut";
  std::remove(path.c_str());
  std::remove(out.c_str());
  NearestData good;
  good.columns = {"alpha"};
  good.lower = {0.0};
  good.upper = {1.0};
  good.x_shape = {2, 1};
  good.x = {0.0, 1.0};
  good.outputs["cl"] = {{2}, {1.0, 2.0}};
  Parameter alpha = param("alpha", "design", "1");
  alpha.lower = 0.0;
  alpha.upper = 1.0;
  Result cl = scalar("cl", "1");
  cl.model = "nn";
  cl.output = "cl";
  Result spread = scalar("cl_std", "1");
  spread.relation.of = "cl";
  spread.relation.statistic = "std";
  spread.model = "nn";
  spread.output = "cl";
  // A model file serving cl (and its std, when asked) from nn of `type`;
  // the close's refusal, or "".
  auto written = [&](const std::string& type, bool with_std, const Dict& numbers) {
    std::remove(path.c_str());
    auto w = Writer::create_model(path, "tests", "", "fixed");
    w->declare_parameter(alpha);
    w->declare_result(cl);
    if (with_std) w->declare_result(spread);
    w->add_model("nn", type, {"alpha"}, numbers, "");
    std::string why;
    try {
      w->close();
    } catch (const gamut_core::Error& e) {
      why = e.rule() + ": " + e.what();
      w->abandon(true);
    }
    return why;
  };
  auto renamed = [&] {
    File f = File::open_write(path);
    f.replace_attr("/models/nn", "type", AttrValue::text("nearest"));
  };
  // Readiness refuses with E17 saying `says`, and nothing is exposed.
  auto refused = [&](const std::string& says) {
    CHECK(has_rule(validate_file(path), "E17", "models/nn"));
    {
      auto r = Reader::open(path);
      Evaluation ev(*r, 1, out);
      ev.values("alpha", f64({0.5}));
      std::string why;
      try {
        ev.ready();
      } catch (const gamut_core::Error& e) {
        why = e.rule() + ": " + e.what();
      }
      CHECK(why.rfind("E17: the model nn: ", 0) == 0 && why.find(says) != std::string::npos);
      if (why.find(says) == std::string::npos) std::fprintf(stderr, "  ready: %s\n", why.c_str());
      CHECK(ev.models().empty());
      CHECK(rule_of([&] { ev.requests("nn"); }) == "error");
    }
    CHECK(!exists(out));
  };

  // Values only, on write: no file is left.
  const std::string why = written("nearest", true, nearest_data(good));
  CHECK(why.rfind("E17: ", 0) == 0 && why.find("serves values only, not the std of cl") != std::string::npos);
  CHECK(!exists(path));
  // Legacy files: a std, bounds other than alpha's, a required field missing.
  CHECK(written("fitted", true, nearest_data(good)).empty());
  renamed();
  refused("serves values only, not the std of cl");
  NearestData wide = good;
  wide.upper = {2.0};
  CHECK(written("fitted", false, nearest_data(wide)).empty());
  renamed();
  refused("bounds equal its inputs' bounds (alpha)");
  Dict missing = nearest_data(good);
  missing.erase("upper");
  CHECK(written("fitted", false, missing).empty());
  renamed();
  refused("lower and upper are required");
  // Well formed: the caller is asked for cl's values.
  CHECK(written("fitted", false, nearest_data(good)).empty());
  renamed();
  CHECK(validate_file(path).errors() == 0);
  {
    auto r = Reader::open(path);
    Evaluation ev(*r, 1, out);
    ev.values("alpha", f64({0.5}));
    ev.ready();
    CHECK(ev.models() == std::vector<std::string>({"nn"}));
    CHECK(ev.requests("nn") == std::vector<Request>({Request{"cl", "values", ""}}));
  }
  std::remove(path.c_str());
  std::remove(out.c_str());
}

// A scalar's derivative with respect to node position is one answer,
// (row, node, axis), split into each result by its declared axis, whatever
// the order the results are declared in, and kept in the answer's dtype
// until the writer converts it.  A missing or foreign axis is refused.
void test_coordinate_derivative_axes() {
  const std::string model = "wr_coord_derivative.gamut", out = "wr_coord_derivative_eval.gamut";
  std::remove(model.c_str());
  std::remove(out.c_str());
  {
    auto w = Writer::create_model(model, "tests", "shared", "fixed");
    Parameter a = param("a", "design", "1");
    a.lower = 0.0;
    a.upper = 1.0;
    w->declare_parameter(a);
    w->declare_coordinates("m", DType::Float64, 2);
    w->set_mesh(grid(2, 2));   // 4 nodes, 1 cell
    Result j = scalar("j", "1");
    j.model = "adj";
    j.output = "j";
    w->declare_result(j);
    for (const char* axis : {"y", "x"}) {   // y declared first
      Result d = field(std::string("dj_d") + axis, "node", "1",
                       axis[0] == 'y' ? DType::Float32 : DType::Float64);
      d.relation.of = "j";
      d.relation.with_respect_to = "coordinates";
      d.relation.axis = axis;
      d.model = "adj";
      d.output = "j";
      w->declare_result(d);
    }
    w->add_model("adj", "test.external", {"a"}, {}, "");
    w->close();
  }
  CHECK(validate_file(model).errors() == 0);
  const Request values{"j", "values", ""}, derivative{"j", "derivative", "coordinates"};
  // 100 row + 10 node + axis, exact in float32.
  std::vector<float> answer;
  for (int row = 0; row < 2; ++row) {
    for (int node = 0; node < 4; ++node) {
      for (int axis = 0; axis < 2; ++axis) answer.push_back(static_cast<float>(100 * row + 10 * node + axis));
    }
  }
  {
    auto r = Reader::open(model);
    Evaluation ev(*r, 2, out);
    ev.values("a", f64({0.25, 0.75}));
    ev.ready();
    // One request for both axes.
    CHECK(ev.requests("adj") == std::vector<Request>({values, derivative}));
    // rows x nodes (one axis) is refused, not published as every axis.
    CHECK(rule_of([&] { ev.answer("adj", derivative, f32(std::vector<float>(answer.begin(), answer.begin() + 8))); }) ==
          "E5");
    // An answer's array shape, rows first, is checked before its values:
    // the same 16 values transposed, short, or counted wrong are refused;
    // trailing extents of 1 may be omitted or added, and nothing else.
    auto shaped = [&](const Request& q, std::int64_t count, std::vector<std::int64_t> s, int rank = -1) {
      return rule_of([&] { ev.answer_shape("adj", q, count, rank < 0 ? static_cast<int>(s.size()) : rank, s.data()); });
    };
    CHECK(shaped(derivative, 16, {2, 2, 4}) == "E5");   // nodes and axes swapped
    CHECK(shaped(derivative, 16, {4, 2, 2}) == "E5");
    CHECK(shaped(derivative, 16, {2, 8}) == "E5");      // short
    CHECK(shaped(derivative, 16, {2, 4, 2, 1}, 4) == "E5");
    CHECK(shaped(derivative, 16, {2, 4, 2}, 0) == "E5");
    CHECK(shaped(derivative, 15, {2, 4, 2}) == "E5");
    CHECK(rule_of([&] { ev.answer_shape("adj", derivative, 16, 3, nullptr); }) == "E5");
    CHECK(shaped(derivative, 16, {2, 4, 2}).empty());
    CHECK(shaped(values, 2, {1, 2}) == "E5");           // (2, 1) transposed
    CHECK(shaped(values, 2, {2}).empty() && shaped(values, 2, {2, 1}).empty() &&
          shaped(values, 2, {2, 1, 1}).empty());
    try {
      ev.answer_shape("adj", derivative, 16, 3, std::vector<std::int64_t>({2, 2, 4}).data());
      CHECK(false);
    } catch (const gamut_core::Error& e) {
      CHECK(std::string(e.what()).find("as 2 x 2 x 4, not rows x 4 x 2 (2 x 4 x 2)") != std::string::npos);
    }
    ev.answer("adj", values, f64({1.0, 2.0}));
    ev.answer("adj", derivative, f32(answer));
    ev.finish();
  }
  {
    auto r = Reader::open(out);
    std::vector<double> x, y;
    for (int row = 0; row < 2; ++row) {
      for (int node = 0; node < 4; ++node) {
        x.push_back(100 * row + 10 * node);
        y.push_back(100 * row + 10 * node + 1);
      }
    }
    CHECK(read_f64(*r, "node_fields/dj_dx") == x);
    CHECK(read_f64(*r, "node_fields/dj_dy") == y);
    CHECK(r->schema().result("node_fields/dj_dy")->dtype == DType::Float32);
  }
  CHECK(validate_file(out).errors() == 0);
  // An axis the coordinates do not have: refused before any request.
  std::remove(out.c_str());
  {
    File f = File::open_write(model);
    f.replace_attr("/mesh/node_fields/dj_dy", "axis", AttrValue::text("z"));
  }
  {
    auto r = Reader::open(model);
    CHECK(rule_of([&] {
            Evaluation ev(*r, 2, out);
            ev.values("a", f64({0.25, 0.75}));
            ev.ready();
          }) == "E13");
  }
  CHECK(!exists(out));
  if (!std::getenv("GAMUT_KEEP")) {
    std::remove(model.c_str());
    std::remove(out.c_str());
  }
}

// A retained id can reach the int64 limit. Appends take consecutive ids
// above it, never a gap in a subset or an id from the refused batch.
void test_last_row_id() {
  const std::string path = "wr_last_id.gamut", copy = "wr_last_copy.gamut";
  const std::int64_t last = INT64_MAX;
  Batch one;
  one.runs = 1;
  one.values["lift"] = f64({3.0});
  {
    auto w = Writer::create(path, "tests", "", "fixed");
    w->declare_result(scalar("lift", "N"));
    Batch kept = one;
    kept.ids = {last - 1};
    w->add_runs(kept);
    kept.ids = {17};
    w->add_runs(kept);
    w->close();
  }
  {
    auto w = Writer::open_append(path);
    Batch two;
    two.runs = 2;
    two.values["lift"] = f64({1.0, 2.0});
    CHECK(rule_of([&] { w->add_runs(two); }) == "error");
    CHECK(w->add_runs(one, true) == last);
    CHECK(w->add_runs(one) == last);
    CHECK(rule_of([&] { w->add_runs(one); }) == "error");
    w->close();
  }
  write_copy_file(path, copy);
  {
    auto w = Writer::open_append(copy);
    w->add_runs(Batch{});
    CHECK(rule_of([&] { w->add_runs(one); }) == "error");
    w->close();
  }
  const std::vector<std::int64_t> expected = {last - 1, 17, last};
  for (const auto& file : {path, copy}) {
    CHECK(validate_file(file).findings.empty());
    CHECK(read_i64(*Reader::open(file), "row") == expected);
    if (!std::getenv("GAMUT_KEEP")) std::remove(file.c_str());
  }
}

// A mesh label is declared before a geometry carries it, on every kind of
// mesh: one that is not is refused (E2), never left out without a word.
void test_undeclared_mesh_labels() {
  const std::string path = "wr_undeclared.gamut";
  const std::string message = "patch is given but not declared as a mesh label";
  Geometry plain = grid(2, 2), labelled = grid(2, 2);
  labelled.labels["patch"] = {3};
  {
    auto w = Writer::create(path, "tests", "changing", "run");
    w->declare_coordinates("m", DType::Float64, 2);
    Batch b;
    b.runs = 1;
    b.run_geometry = {labelled};
    CHECK(refusal([&] { w->add_runs(b); }) == message);
    CHECK(rule_of([&] { w->add_runs(b); }) == "E2");
    b.run_geometry = {plain};
    CHECK(w->add_runs(b) == 0);
    w->close();
  }
  std::remove(path.c_str());
  {
    auto w = Writer::create(path, "tests", "changing", "group:member");
    w->declare_label("member", "group", {});
    w->declare_coordinates("m", DType::Float64, 2);
    Batch b;
    b.runs = 1;
    b.names["member"] = {"a"};
    b.member_geometry["a"] = labelled;
    CHECK(refusal([&] { w->add_runs(b); }) == message);
    b.member_geometry["a"] = plain;
    w->add_runs(b);
    // The stored member's geometry given again.
    b.member_geometry["a"] = labelled;
    CHECK(refusal([&] { w->add_runs(b); }) == message);
    b.member_geometry["a"] = plain;
    CHECK(w->add_runs(b) == 1);
    w->close();
  }
  std::remove(path.c_str());
  {
    auto w = Writer::create(path, "tests", "shared", "group:member");
    w->declare_label("member", "group", {});
    w->declare_coordinates("m", DType::Float64, 2);
    Geometry cells = grid(2, 2);
    cells.points = Column();
    w->set_mesh(cells);
    Batch b;
    b.runs = 1;
    b.names["member"] = {"a"};
    b.member_geometry["a"] = grid(2, 2, 1.0, false);
    w->add_runs(b);
    b.member_geometry["a"].labels["patch"] = {3};
    CHECK(refusal([&] { w->add_runs(b); }) == message);
    w->close();
  }
  if (!std::getenv("GAMUT_KEEP")) std::remove(path.c_str());
}

// What a writer says of an empty geometry, a label given as numbers and a
// missing parameter: what is wrong, and where.
void test_refusals_say_what_to_do() {
  const std::string path = "wr_messages.gamut";
  const std::string nodes = " has no nodes; every geometry needs at least one";
  const std::string cells = " has no cells; this mesh has cells, so every geometry needs at least one";
  auto says = [](const std::string& message, const std::string& part) {
    const bool found = message.find(part) != std::string::npos;
    if (!found) std::fprintf(stderr, "  %s\n", message.c_str());
    return found;
  };
  CHECK(says(refusal([&] { Writer::create("", "tests", "", "fixed"); }), "the path of the new file is empty"));
  // A mesh per group names its label.
  for (const char* kind : {"shared", "changing"}) {
    CHECK(rule_of([&] { Writer::create(path, "tests", kind, "group:"); }) == "E6");
    CHECK(!exists(path));
  }
  {
    auto w = Writer::create(path, "tests", "changing", "run");
    w->declare_coordinates("m", DType::Float64, 2);
    Batch b;
    b.runs = 2;
    Geometry empty;
    empty.axes = 2;
    empty.points = f64({});
    b.run_geometry = {grid(2, 2), empty};
    CHECK(says(refusal([&] { w->add_runs(b); }), nodes));
    b.run_geometry = {grid(2, 2), grid(2, 2, 1.0, false)};
    CHECK(says(refusal([&] { w->add_runs(b); }), cells));
    Geometry offsets_only = grid(2, 2, 1.0, false);
    offsets_only.offsets = {0};
    b.run_geometry = {offsets_only, offsets_only};
    CHECK(says(refusal([&] { w->add_runs(b); }), "it has cell offsets or connectivity and no cells"));
    b.run_geometry = {grid(2, 2, 1.0, false), grid(2, 2)};
    CHECK(says(refusal([&] { w->add_runs(b); }), " has cells; this mesh's first geometry had none"));
    w->abandon(true);
  }
  {
    auto w = Writer::create(path, "tests", "", "fixed");
    w->declare_parameter(param("mach", "condition", "1"));
    w->declare_label("status", "status", {"converged", "failed"});
    CHECK(says(refusal([&] { w->declare_parameter(param("gamut_x", "condition", "1")); }),
               "\"gamut_x\" takes the prefix gamut_, which the format keeps for itself"));
    CHECK(says(refusal([&] { w->set_note("gamut_x", AttrValue::integer(1)); }),
               "the note key \"gamut_x\" takes the prefix gamut_"));
    Batch b;
    b.runs = 3;
    b.values["mach"] = f64({0.1, 0.2, std::nan("")});
    b.values["status"] = Column::of(DType::Int64, std::vector<std::int64_t>({0, 1, 0}).data(), 3);
    CHECK(says(refusal([&] { w->add_runs(b); }),
               "mach: a parameter is never missing (run 2, counting from 0, is NaN)"));
    b.values["mach"] = f64({0.1, 0.2, 0.3});
    b.values["status"] = Column::of(DType::Int64, std::vector<std::int64_t>({0, 1, 2}).data(), 3);
    CHECK(says(refusal([&] { w->add_runs(b); }),
               "status: code 2 is outside its table; an integer given for a label is a code, counted "
               "from 0, and a name is given as text"));
    b.values["status"] = f64({0, 1, 0});
    CHECK(says(refusal([&] { w->add_runs(b); }), "status: a label takes names as text, or integer codes "
                                                 "counted from 0, and was given float64 values"));
    CHECK(rule_of([&] { w->add_runs(b); }) == "E4");
    w->abandon(true);
  }
}

// `row` and `coordinates` are how a reader asks for the row ids and the
// mesh's points, so nothing else has these names, wherever it is (spec
// section 9.3). The names the root keeps are free below it.
void test_names_kept_for_reading() {
  const std::string path = "wr_kept_names.gamut";
  auto concept_of = [](const std::string& object, const std::string& name) {
    return object.substr(0, object.find('/') + 1) + name;
  };
  auto study = [&](const std::string& object, const std::string& name) {
    std::remove(path.c_str());
    {
      auto w = Writer::create(path, "tests", "shared", "fixed");
      w->declare_coordinates("m", DType::Float64, 2);
      MeshLabel zone;
      zone.where = "cell";
      zone.name = "zone";
      w->declare_mesh_label(zone, {});
      w->declare_result(field("p", "node", "Pa"));
      Geometry g = grid(2, 2);
      g.labels["zone"] = {1};
      w->set_mesh(g);
      Batch b;
      b.runs = 1;
      b.values["p"] = f64({1, 2, 3, 4});
      w->add_runs(b);
      w->close();
    }
    File::open_write(path).move_link("/mesh/" + object, "/mesh/" + concept_of(object, name));
    return validate_file(path);
  };
  for (const std::string object : {"node_fields/p", "cell_labels/zone"}) {
    for (const std::string name : {"row", "coordinates"}) {
      CHECK(has_rule(study(object, name), "E8", concept_of(object, name)));
    }
    CHECK(study(object, "mesh").errors() == 0);
  }
  std::remove(path.c_str());
}

// A note another program wrote under a name the format does not allow is
// reported (W5) and read. An extract leaves it out and a copy, which keeps
// everything, is refused.
void test_notes_with_other_names() {
  const std::string path = "wr_note_names.gamut", out = "wr_note_names_out.gamut";
  xy_table(path, {1, 2});
  {
    File f = File::open_write(path);
    f.make_group("/notes");
    f.write_attr("/notes", "solver", AttrValue::text("7"));
    f.write_attr("/notes", "solver version", AttrValue::text("5.2"));
    f.write_attr("/notes", "gamut_x", AttrValue::integer(1));
  }
  const Report rep = validate_file(path);
  CHECK(rep.errors() == 0);
  CHECK(has_rule(rep, "W5", "notes/solver version") && has_rule(rep, "W5", "notes/gamut_x"));
  CHECK(!has_rule(rep, "W5", "notes/solver"));
  CHECK(Reader::open(path)->notes().size() == 3);
  std::remove(out.c_str());
  extract_file(path, out, Selection::all());
  {
    auto r = Reader::open(out);
    CHECK(r->notes().size() == 1 && r->notes().begin()->first == "solver");
  }
  CHECK(validate_file(out).findings.empty());
  std::remove(out.c_str());
  CHECK(rule_of([&] { write_copy_file(path, out); }) == "W5");
  CHECK(!exists(out));
  std::remove(path.c_str());
}

// Files another program can write that this one does not, each named by the
// validator with the rule the specification gives.
void test_foreign_files() {
  const std::string path = "wr_foreign.gamut", out = "wr_foreign_out.gamut";
  auto reported = [&](const std::string& rule, const std::string& where) {
    const Report rep = validate_file(path);
    const bool found = has_rule(rep, rule, where);
    if (!found) {
      std::fprintf(stderr, "  no %s at %s\n", rule.c_str(), where.c_str());
      for (const auto& line : rules_of(rep)) std::fprintf(stderr, "  %s\n", line.c_str());
    }
    return found;
  };
  auto drop_attr = [](const File& f, const char* object, const char* name) {
    CHECK(H5Adelete_by_name(f.get(), object, name, H5P_DEFAULT) >= 0);
  };

  // Model data (spec section 12).
  auto model = [&](const std::function<void(File&)>& edit) {
    std::remove(path.c_str());
    {
      auto w = Writer::create_model(path, "tests", "shared", "fixed");
      Parameter x = param("x", "condition", "1");
      x.lower = 0.0;
      x.upper = 1.0;
      w->declare_parameter(x);
      w->declare_label("member", "group", {"a"});
      w->declare_coordinates("m", DType::Float64, 2);
      w->set_mesh(grid(2, 2));
      Result y = scalar("y", "1");
      y.model = "fit";
      y.output = "y";
      w->declare_result(y);
      Dict numbers;
      numbers["w"] = f64_value({1, 2, 3, 4}, {2, 2});
      numbers["deep"] = Value::dict({{"b", f64_value({1, 2}, {2})}});
      w->add_model("fit", "test.external", {"x", "coordinates"}, numbers, "");
      w->close();
    }
    File f = File::open_write(path);
    edit(f);
  };
  model([](File&) {});
  CHECK(validate_file(path).findings.empty());
  model([](File& f) { f.write_attr("/models/fit", "gamut_scale", AttrValue::real(2.0)); });
  CHECK(reported("E8", "models/fit/gamut_scale"));
  model([](File& f) { f.write_attr("/models/fit/deep", "two words", AttrValue::real(2.0)); });
  CHECK(reported("E8", "models/fit/deep/two words"));
  model([](File& f) { f.make_group("/models/fit/gamut_more"); });
  CHECK(reported("E8", "models/fit/gamut_more"));
  model([](File& f) { f.make_group("/models/fit/repr"); });
  CHECK(reported("E18", "models/fit/repr"));
  // An axis of model data that holds values does not grow (E19).
  model([](File& f) {
    f.make_scale("/models/fit/gamut_more_d0", 2, true);
    f.create_dataset("/models/fit/more", DType::Float64, 0, {2}, {H5S_UNLIMITED}, {2}, {});
    const double v[2] = {1, 2};
    f.write("/models/fit/more", DType::Float64, {0}, {2}, v);
    f.attach_scale("/models/fit/more", "/models/fit/gamut_more_d0", 0);
  });
  CHECK(reported("E19", "models/fit/more"));

  // A mesh says how often it changes, and a model file's is not per group.
  model([&](File& f) { drop_attr(f, "/mesh", "per"); });
  CHECK(reported("E2", "mesh"));
  model([](File& f) { f.replace_attr("/mesh", "per", AttrValue::text("group:member")); });
  CHECK(reported("E6", "mesh"));

  // Coordinates are an input only where there is a mesh.
  std::remove(path.c_str());
  {
    auto w = Writer::create_model(path, "tests", "", "fixed");
    Parameter x = param("x", "condition", "1");
    x.lower = 0.0;
    x.upper = 1.0;
    w->declare_parameter(x);
    Result y = scalar("y", "1");
    y.model = "fit";
    y.output = "y";
    w->declare_result(y);
    w->add_model("fit", "test.external", {"x"}, {}, "");
    w->close();
    File f = File::open_write(path);
    f.replace_attr("/models/fit", "inputs", AttrValue::text("x coordinates"));
  }
  CHECK(reported("E17", "models/fit"));

  // A changing mesh with cells and no instance_cells.
  std::remove(path.c_str());
  {
    auto w = Writer::create(path, "tests", "changing", "run");
    w->declare_coordinates("m", DType::Float64, 2);
    Batch b;
    b.runs = 1;
    b.run_geometry = {grid(2, 2)};
    w->add_runs(b);
    w->close();
    File f = File::open_write(path);
    f.remove_link("/mesh/instance_cells");
  }
  CHECK(reported("E2", "mesh/instance_cells"));

  // A result with a statistic this version does not know is a plain result:
  // another may be its standard deviation.  One field of a vector without
  // its axis is named (E13).
  auto results = [&] {
    std::remove(path.c_str());
    auto w = Writer::create(path, "tests", "shared", "fixed");
    w->declare_coordinates("m", DType::Float64, 2);
    w->declare_result(scalar("cl", "1"));
    w->declare_result(scalar("cl_rms", "1"));
    Result spread = scalar("cl_std", "1");
    spread.relation.statistic = "std";
    spread.relation.of = "cl_rms";
    w->declare_result(spread);
    for (const char* axis : {"x", "y"}) {
      Result u = field(std::string("u") + axis, "node", "m s-1");
      u.vector = "u";
      u.axis = axis;
      w->declare_result(u);
    }
    w->set_mesh(grid(2, 2));
    Batch b;
    b.runs = 1;
    for (const char* name : {"cl", "cl_rms", "cl_std"}) b.values[name] = f64({1.0});
    for (const char* name : {"ux", "uy"}) b.values[name] = f64({1, 2, 3, 4});
    w->add_runs(b);
    w->close();
  };
  results();
  CHECK(validate_file(path).findings.empty());
  {
    File f = File::open_write(path);
    f.write_attr("/cl_rms", "statistic", AttrValue::text("rms"));
    f.write_attr("/cl_rms", "of", AttrValue::text("cl"));
  }
  CHECK(validate_file(path).errors() == 0 && reported("W5", "cl_rms"));
  results();
  {
    File f = File::open_write(path);
    drop_attr(f, "/mesh/node_fields/uy", "axis");
  }
  const auto found = rules_of(validate_file(path));
  CHECK(found == std::vector<std::string>({"E13 node_fields/uy: a field of a vector names its axis"}));

  // The CF coordinates attribute lists names, in any order.
  std::remove(path.c_str());
  {
    auto w = Writer::create(path, "tests", "", "fixed");
    w->declare_parameter(param("alpha", "condition", "1"));
    w->declare_parameter(param("mach", "condition", "1"));
    w->declare_result(scalar("cl", "1"));
    Batch b;
    b.runs = 1;
    for (const char* name : {"alpha", "mach", "cl"}) b.values[name] = f64({1.0});
    w->add_runs(b);
    w->close();
  }
  for (const std::string names : {"mach alpha", "mach"}) {
    {
      File f = File::open_write(path);
      f.replace_attr("/cl", "coordinates", AttrValue::text(names));
    }
    std::remove(out.c_str());
    const std::string why = refusal([&] { write_copy_file(path, out); });
    CHECK(names == "mach" ? why.find("its CF coordinates attribute reads \"mach\"") != std::string::npos
                          : why.empty());
  }
  if (!std::getenv("GAMUT_KEEP")) {
    for (const auto& p : {path, out}) std::remove(p.c_str());
  }
}

// Numbers and names stored by another program's conventions are refused where
// they are not the values; the rest of the file is read. Whatever validate
// accepts is read as it is stored.
void test_other_conventions() {
  const std::string path = "wr_conventions.gamut";
  auto study = [&](const std::function<void(File&)>& edit) {
    std::remove(path.c_str());
    {
      auto w = Writer::create(path, "tests", "shared", "fixed");
      w->declare_parameter(param("x", "condition", "1"));
      w->declare_label("grid", "group", {"G01", "G02"});
      w->declare_result(scalar("cl", "1"));
      w->declare_result(field("p", "node", "Pa"));
      w->declare_coordinates("m", DType::Float64, 2);
      w->set_mesh(grid(2, 1, 1.0, false));
      Batch b;
      b.runs = 3;
      b.values["x"] = b.values["cl"] = f64({1, 2, 3});
      b.values["p"] = f64({1, 2, 3, 4, 5, 6});
      b.names["grid"] = {"G01", "G02", "G01"};
      w->add_runs(b);
      w->close();
    }
    File f = File::open_write(path);
    edit(f);
  };
  // The dataset at `at` again as `type`, its attributes and values kept.
  auto stored_as = [](File& f, const char* at, hid_t type, std::vector<hsize_t> shape) {
    std::vector<double> v(static_cast<std::size_t>(shape.size() == 2 ? shape[0] * shape[1] : shape[0]));
    f.read(at, DType::Float64, {}, v.data(), v.size() * 8);
    const auto attrs = f.attributes(at);
    f.remove_link(at);
    Id space(H5Screate_simple(static_cast<int>(shape.size()), shape.data(), nullptr));
    Id d(H5Dcreate2(f.get(), at, type, space.get(), H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT));
    CHECK(H5Dwrite(d.get(), H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, v.data()) >= 0);
    d.close();
    for (const auto& a : attrs) {
      if (a.name == "role" || a.name == "units") f.write_attr(at, a.name, a.value);
    }
  };
  auto rest_reads = [](const Reader& r) {
    return read_f64(r, "x") == std::vector<double>({1, 2, 3}) &&
           r.label_names("grid", Selection::all()) == std::vector<std::string>({"G01", "G02", "G01"});
  };

  // Packed: an integer with a scale or an offset (E4).
  for (const char* name : {"scale_factor", "add_offset"}) {
    study([&](File& f) {
      stored_as(f, "/cl", H5T_STD_I16LE, {3});
      f.write_attr("/cl", name, AttrValue::real(0.5));
      stored_as(f, "/mesh/node_fields/p", H5T_STD_I16LE, {3, 2});
      f.write_attr("/mesh/node_fields/p", name, AttrValue::real(0.5));
    });
    CHECK(has_rule(validate_file(path), "E4", "cl"));
    const auto r = Reader::open(path);
    CHECK(rule_of([&] { read_f64(*r, "cl"); }) == "E4");
    CHECK(rule_of([&] { read_f64(*r, "node_fields/p", Selection::range(1, 2)); }) == "E4");
    CHECK(rule_of([&] { select_rows(*r, "cl > 1"); }) == "E4");
    CHECK(rest_reads(*r));
  }
  // An integer that packs nothing is its value, though the file is invalid,
  // and a scale beside a type of the format changes nothing (W5).
  study([&](File& f) {
    stored_as(f, "/cl", H5T_STD_I16LE, {3});
    f.write_attr("/cl", "scale_factor", AttrValue::real(1.0));
  });
  CHECK(read_f64(*Reader::open(path), "cl") == std::vector<double>({1, 2, 3}));
  study([](File& f) { f.write_attr("/cl", "scale_factor", AttrValue::real(0.5)); });
  CHECK(validate_file(path).errors() == 0);
  CHECK(read_f64(*Reader::open(path), "cl") == std::vector<double>({1, 2, 3}));

  // A fill value stands for a missing one (E20), and only where it is read.
  study([](File& f) { f.write_attr("/cl", "_FillValue", AttrValue::real(3.0)); });
  CHECK(has_rule(validate_file(path), "E20", "cl"));
  {
    const auto r = Reader::open(path);
    CHECK(rule_of([&] { read_f64(*r, "cl"); }) == "E20");
    CHECK(read_f64(*r, "cl", Selection::range(0, 2)) == std::vector<double>({1, 2}));
    CHECK(rest_reads(*r));
  }
  study([](File& f) { f.write_attr("/cl", "_FillValue", AttrValue::real(std::nan(""))); });
  CHECK(read_f64(*Reader::open(path), "cl") == std::vector<double>({1, 2, 3}));

  // Names stored as characters, a letter to an entry (E5).
  study([](File& f) {
    f.remove_link("/categories/grid");
    const hsize_t shape[2] = {2, 3};
    Id space(H5Screate_simple(2, shape, nullptr));
    Id d(H5Dcreate2(f.get(), "/categories/grid", H5T_C_S1, space.get(), H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT));
    CHECK(H5Dwrite(d.get(), H5T_C_S1, H5S_ALL, H5S_ALL, H5P_DEFAULT, "G01G02") >= 0);
  });
  CHECK(has_rule(validate_file(path), "E5", "categories/grid"));
  CHECK(rule_of([&] { Reader::open(path); }) == "E5");
  std::remove(path.c_str());
}

// Coordinates given to an evaluation that no model reads are reported, and a
// missing input is refused before a model runs, with its row.
void test_evaluation_inputs() {
  const std::string model = "wr_inputs_model.gamut", out = "wr_inputs_answer.gamut";
  const std::vector<double> moved = {0, 0, 2, 0, 0, 2, 2, 2};
  // `reads`: what the lift model reads; `surface`: a second model that
  // computes the mesh's coordinates.
  auto study = [&](const std::vector<std::string>& reads, bool surface) {
    std::remove(model.c_str());
    auto w = Writer::create_model(model, "tests", "shared", surface ? "run" : "fixed");
    Parameter x = param("x", "condition", "1");
    x.lower = 0.0;
    x.upper = 1.0;
    w->declare_parameter(x);
    Array prof = array("prof", "design", "m", 2);
    prof.lower = 0.0;
    prof.upper = 1.0;
    w->declare_array(prof);
    w->declare_coordinates("m", DType::Float64, 2, surface ? "shape" : "", surface ? "points" : "");
    Geometry g = grid(2, 2);
    if (surface) g.points = Column();
    w->set_mesh(g);
    Result y = scalar("y", "1");
    y.model = "fit";
    y.output = "y";
    w->declare_result(y);
    Result q = scalar("y_q", "1");
    q.model = "fit";
    q.output = "y";
    q.relation.statistic = "quantile";
    q.relation.of = "y";
    q.relation.q = 0.05;
    w->declare_result(q);
    Result d = scalar("dy_dx", "1");
    d.model = "fit";
    d.output = "y";
    d.relation.of = "y";
    d.relation.with_respect_to = "x";
    w->declare_result(d);
    w->add_model("fit", "test.external", reads, {}, "");
    if (surface) w->add_model("shape", "test.external", {"x"}, {}, "");
    w->close();
  };
  auto warned = [&](const std::vector<std::string>& reads, bool surface, bool give) {
    study(reads, surface);
    auto r = Reader::open(model);
    std::remove(out.c_str());
    Evaluation ev(*r, 1, out);
    ev.values("x", f64({0.5}));
    ev.values("prof", f64({0.5, 0.5}));
    if (give) ev.coordinates(f64(moved));
    ev.ready();
    return ev.warnings();
  };
  CHECK(warned({"x"}, false, false).empty());
  CHECK(warned({"x", "coordinates"}, false, true).empty());
  const std::string computed_without =
      "coordinates were given, but no model that computes these results reads them: the results are "
      "computed without them, and the new file's mesh is ";
  CHECK(warned({"x"}, false, true) == std::vector<std::string>({computed_without + "the one given"}));
  CHECK(warned({"x"}, true, true) ==
        std::vector<std::string>({computed_without + "the one the model shape computes, not the one given"}));

  study({"x"}, false);
  {
    auto r = Reader::open(model);
    std::remove(out.c_str());
    const double nan = std::nan("");
    Evaluation ev(*r, 3, out);
    CHECK(refusal([&] { ev.values("x", f64({0.1, nan, 0.3})); }) ==
          "x: a parameter is never missing (run 1, counting from 0, is NaN)");
    CHECK(refusal([&] { ev.values("prof", f64({0.1, 0.1, 0.1, 0.1, 0.1, nan})); }) ==
          "prof: an array is never missing (run 2, value 1, counting from 0, is NaN)");
    ev.values("x", f64({0.1, 0.2, 0.3}));
    ev.values("prof", f64(std::vector<double>(6, 0.5)));
    ev.ready();
    // What was not answered is named in full: the output alone does not say
    // which of its requests is meant.
    const Request values{"y", "values", ""};
    ev.answer("fit", values, f64({1, 2, 3}));
    for (const Request& q : ev.requests("fit")) {
      if (q.kind == "values") continue;
      const std::string name = q.kind == "quantile" ? "quantile 0.05 of y" : "derivative of y with respect to x";
      CHECK(refusal([&] { ev.answer("fit", q, f64({1})); }) ==
            "the model fit gave 1 values for the " + name + ", not 3 (rows x 1)");
      CHECK(refusal([&] { ev.finish(); }) == "the model fit gave no " + name);
      ev.answer("fit", q, f64({1, 2, 3}));
    }
    ev.finish();
  }
  for (const auto& p : {model, out}) std::remove(p.c_str());
}

// Text labels are looked up by name, not by a search through the table for
// each run, so a table of many entries costs no more than it holds.  A name
// is its first entry.
void test_evaluation_of_many_names() {
  const std::string model = "wr_names_model.gamut", out = "wr_names_answer.gamut";
  for (const auto& p : {model, out}) std::remove(p.c_str());
  std::vector<std::string> table;
  for (int i = 0; i < 20000; ++i) table.push_back("run-" + std::to_string(i));
  {
    auto w = Writer::create_model(model, "tests", "", "fixed");
    Parameter x = param("x", "condition", "1");
    x.lower = 0.0;
    x.upper = 1.0;
    w->declare_parameter(x);
    w->declare_label("member", "group", table);
    Result y = scalar("y", "1");
    y.model = "fit";
    y.output = "y";
    w->declare_result(y);
    w->add_model("fit", "test.external", {"x", "member"}, {}, "");
    w->close();
  }
  auto r = Reader::open(model);
  Evaluation ev(*r, 20000, out);
  const std::vector<std::string> given(table.rbegin(), table.rend());
  ev.values("x", f64(std::vector<double>(20000, 0.5)));
  std::vector<std::string> unknown = given;
  unknown.back() = "run-x";
  CHECK(rule_of([&] { ev.names("member", unknown); }) == "E9");
  ev.names("member", given);
  ev.ready();
  std::vector<std::int64_t> codes(20000), expected;
  for (std::int64_t i = 19999; i >= 0; --i) expected.push_back(i);
  CHECK(ev.input("member").size() == codes.size() * 8);
  std::memcpy(codes.data(), ev.input("member").data(), codes.size() * 8);
  CHECK(codes == expected);
  r.reset();
  std::remove(model.c_str());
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
      {"label_width", test_label_width},
      {"last_row_id", test_last_row_id},
      {"rejected_instance_counts", test_rejected_instance_counts_are_not_summed},
      {"mesh_label_width", test_mesh_label_width},
      {"changing_mesh_label_width", test_changing_mesh_label_width},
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
      {"nearest_widths", test_nearest_output_widths},
      {"nearest_dispatch", test_nearest_refused_before_dispatch},
      {"coordinate_derivative", test_coordinate_derivative_axes},
      {"bounds_int", test_outside_large_integers},
      {"declarations", test_model_declarations},
      {"model_bytes", test_model_bytes_refused},
      {"other_major", test_other_major_version},
      {"outside", test_values_stored_outside},
      {"growable", test_append_needs_growable_columns},
      {"no_runs", test_batch_of_no_runs},
      {"append_sessions", test_append_sessions},
      {"append_many", test_append_many},
      {"append_to_a_replaced_file", test_append_to_a_replaced_file},
      {"append_predictions", test_append_predictions},
      {"extract_private", test_extract_private_records},
#if !defined(_WIN32)
      {"no_room", test_write_without_room},
      {"given_up_file", test_given_up_file_is_the_one_created},
      {"another_file", test_giving_up_leaves_another_file},
#endif
#if defined(__linux__)
      {"replaced_during_comparison", test_replaced_during_comparison},
      {"without_memory", test_append_without_memory},
      {"failing_write", test_append_with_a_failing_write},
#endif
      {"rank", test_threaded_read_of_fewer_axes},
      {"long_dimensions", test_long_dimensions},
      {"read_limit", test_read_limit_before_allocation},
      {"short_chunk", test_short_unfiltered_chunk},
      {"private_outside", test_private_values_stored_outside},
      {"chunk_reads", test_chunk_reads_equal_hdf5},
      {"chunk_batches", test_threaded_reads_across_batches},
      {"chunk_writes", test_reads_after_writes_in_one_file},
      {"chunk_short_inflate", test_compressed_chunks_that_decode_short},
      {"chunk_filters_skipped", test_chunk_with_filters_skipped},
      {"chunk_other_filter", test_other_filter_is_not_read},
      {"undeclared_labels", test_undeclared_mesh_labels},
      {"messages", test_refusals_say_what_to_do},
      {"kept_names", test_names_kept_for_reading},
      {"note_names", test_notes_with_other_names},
      {"foreign", test_foreign_files},
      {"other_conventions", test_other_conventions},
      {"evaluation_inputs", test_evaluation_inputs},
      {"evaluation_names", test_evaluation_of_many_names},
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
