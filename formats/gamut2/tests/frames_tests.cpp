// Frames and reference values of gamut/2 (SPEC.md 2.5.5, 2.5.8 and 2.11): each
// rule kept and broken through the C interface, the cases that they are for,
// what a revision, late results, a request and a file for 3.0 make of them, a
// file whose attributes were damaged, and studies made at random.
#include <hdf5.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <limits>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "exchange_capi.hpp"
#include "for_reader.hpp"
#include "frames.hpp"
#include "gamut/exchange.hpp"
#include "h5.hpp"
#include "publish.hpp"
#include "scratch_dir.hpp"
#include "storage.hpp"
#include "study.hpp"
#include "types.hpp"

namespace {

namespace gx = gamut::exchange;
namespace ex = gamut_core::exchange;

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

using Names = std::vector<std::string>;
using V3 = std::array<double, 3>;
using Rows = std::vector<V3>;
using Values = std::map<std::string, std::string>;

const Names kXyz = {"x", "y", "z"};
const double kNan = std::numeric_limits<double>::quiet_NaN();
const gamut_test::ScratchDir* g_dir = nullptr;
std::string file(const std::string& name) { return g_dir->file(name); }

// "ok", the rule of the refusal, or "error" for one without a rule.
std::string g_said;   // the last refusal's message
template <class F>
std::string outcome(F f) {
  g_said.clear();
  try {
    f();
    return "ok";
  } catch (const gamut::Error& e) {
    g_said = e.what();
    return e.rule().empty() ? "error" : e.rule();
  } catch (const gamut_core::Error& e) {
    g_said = e.what();
    return e.rule().empty() ? "error" : e.rule();
  }
}
bool said(const std::string& part) {
  if (g_said.find(part) != std::string::npos) return true;
  std::fprintf(stderr, "  the message was: %s\n", g_said.c_str());
  return false;
}

// What calls that succeed report.
std::string g_told;
void hear(const char*, const char* text, void*) { g_told += std::string(text) + "\n"; }
bool told(const std::string& part) {
  if (g_told.find(part) != std::string::npos) return true;
  std::fprintf(stderr, "  what was told: %s\n", g_told.c_str());
  return false;
}

std::string bare(const std::string& direction) {
  return direction[0] == '-' ? direction.substr(1) : direction;
}

// A vector with one value per row, or for the study, along `directions`.
void add_vector(gx::Study& s, const std::string& name, const std::string& units,
                const std::string& frame, const Rows& rows, const Names& directions = kXyz) {
  for (std::size_t c = 0; c < directions.size(); ++c) {
    std::vector<double> column;
    std::vector<uint8_t> reasons;
    bool missing = false;
    for (const V3& v : rows) {
      column.push_back(v[c]);
      reasons.push_back(std::isnan(v[c]) ? GAMUT_EXCHANGE_FAILED : GAMUT_EXCHANGE_PRESENT);
      missing = missing || std::isnan(v[c]);
    }
    const std::string part = name + "_" + bare(directions[c]);
    s.add_typed_quantity<double>(part, units, {static_cast<int64_t>(rows.size())}, column, {}, "",
                                 missing ? reasons : std::vector<uint8_t>());
    s.set_frame_component(part, gx::FrameComponent{directions[c], frame, name});
  }
}
void add_fixed(gx::Study& s, const std::string& name, const std::string& units,
               const std::string& frame, const V3& v, const Names& directions = kXyz) {
  for (std::size_t c = 0; c < directions.size(); ++c) {
    const std::string part = name + "_" + bare(directions[c]);
    s.add_constant<double>(part, units, v[c]);
    s.set_frame_component(part, gx::FrameComponent{directions[c], frame, name});
  }
}
void add_scalar(gx::Study& s, const std::string& name, const std::string& units,
                const std::vector<double>& values) {
  s.add_typed_quantity<double>(name, units, {static_cast<int64_t>(values.size())}, values);
}

gx::Frame frame(const std::string& name) { return gx::Frame{name, {}, {}, {}, {}, {}, {}}; }
// One given in `parent`, with "" for what is not stated.
gx::Frame frame(const std::string& name, const std::string& parent, const std::string& origin,
                const std::string& x, const std::string& y, const std::string& z,
                const std::string& cylindrical = "") {
  const auto part = [](const std::string& v) { return v.empty() ? std::nullopt : std::optional<std::string>(v); };
  return gx::Frame{name, part(parent), part(origin), part(x), part(y), part(z), part(cylindrical)};
}

gx::Study with_rows(std::size_t n) {
  gx::Study s;
  std::vector<int64_t> ids;
  for (std::size_t r = 0; r < n; ++r) ids.push_back(static_cast<int64_t>(r) + 10);
  s.set_rows(ids);
  return s;
}

const std::vector<int64_t> kSites = {1, 2, 3};
void add_mesh(gx::Study& s, const std::string& name, const std::vector<double>& points,
              const std::string& in = "", const Names& coordinates = kXyz) {
  s.add_support(name, "m", static_cast<int64_t>(points.size() / 3), kSites, points);
  s.set_cells(name, {1}, {5}, {0, 3}, kSites);
  if (!in.empty()) s.set_support_frame(name, gx::SupportFrame{in, coordinates});
}
void add_field(gx::Study& s, const std::string& name, const std::string& units,
               const std::string& mesh, std::size_t rows, double value = 1.0) {
  s.add_typed_quantity<double>(name, units, {static_cast<int64_t>(rows), 3},
                               std::vector<double>(3 * rows, value), {}, mesh);
}

// All that a study says of frames, to compare two.
std::string dump(const gx::StudyView& s) {
  std::string out;
  const auto part = [](const std::optional<std::string>& v) { return v.value_or("?") + " "; };
  for (const std::string& name : s.names(GAMUT_EXCHANGE_FRAMES)) {
    const gx::Frame f = s.frame(name);
    out += f.name + ": " + part(f.parent) + part(f.origin) + part(f.x_axis) + part(f.y_axis) + part(f.z_axis) +
           part(f.cylindrical_axis) + "\n";
  }
  for (const std::string& name : s.names(GAMUT_EXCHANGE_SUPPORTS)) {
    const auto f = s.support_frame(name);
    out += name + ":";
    if (f) {
      out += " " + f->frame;
      for (const std::string& c : f->coordinates) out += " " + c;
    }
    out += "\n";
  }
  for (const std::string& name : s.names(GAMUT_EXCHANGE_QUANTITIES)) {
    const auto c = s.frame_component(name);
    out += name + ":";
    if (c) out += " " + c->direction + " " + part(c->frame) + part(c->vector);
    for (const auto& [word, of] : s.reference_values(name)) out += " " + word + "=" + of;
    out += "\n";
  }
  return out;
}

// Written, read both ways and validated, it says what it said.
std::string written(const gx::Study& s, const std::string& name) {
  const std::string path = file(name);
  s.create(path);
  gx::Study as_read = gx::open(path);
  CHECK(dump(as_read) == dump(s));
  as_read.validate();
  gx::Options whole;
  whole.check = "all";
  CHECK(dump(gx::open(path, whole)) == dump(s));
  // A copy of a file is that file.
  as_read.create(file("copy_of_" + name));
  CHECK(ex::same_study(ex::read_study(path), ex::read_study(file("copy_of_" + name))));
  return path;
}

V3 cross(const V3& a, const V3& b) {
  return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
double dot(const V3& a, const V3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// --- the cases ------------------------------------------------------------------

// A wind tunnel model, x forward and z down: a normal force that is positive
// upward is along -z, and the moment coefficients have lengths of their own.
void test_tunnel() {
  gx::Study s = with_rows(1);
  s.add_frame(frame("model"));
  s.set_description("model", "x forward, y to starboard, z down, origin at the nose");
  add_scalar(s, "alpha", "degree", {4.0});
  add_scalar(s, "q", "Pa", {900.0});
  s.add_constant<double>("sref", "m2", 0.3);
  s.add_constant<double>("cref", "m", 0.2);
  s.add_constant<double>("bref", "m", 1.5);
  add_fixed(s, "balance_center", "m", "model", {-0.5, 0, 0});
  add_vector(s, "force", "N", "model", {{-5, 2, -80}});
  add_scalar(s, "normal_force", "1", {0.296});
  s.set_frame_component("normal_force", gx::FrameComponent{"-z", "model", {}});
  s.set_reference_values("normal_force", {{"area", "sref"}, {"dynamic_pressure", "q"}});
  const Values made = {{"area", "sref"}, {"dynamic_pressure", "q"}, {"moment_center", "balance_center"}};
  for (const auto& [name, along, length] : std::vector<std::array<std::string, 3>>{
           {"pitching_moment", "y", "cref"}, {"yawing_moment", "z", "bref"}}) {
    add_scalar(s, name, "1", {-0.07});
    s.set_frame_component(name, gx::FrameComponent{along, "model", {}});
    Values with_length = made;
    with_length["length"] = length;
    s.set_reference_values(name, with_length);
  }
  const gx::Study read = gx::open(written(s, "tunnel.gamut"));
  CHECK(read.frame_component("normal_force")->direction == "-z" && !read.frame_component("normal_force")->vector);
  CHECK(read.reference_values("yawing_moment").at("length") == "bref");
  CHECK(read.reference_values("yawing_moment").at("moment_center") == "balance_center");
  // The two are not one vector.
  CHECK(outcome([&] { s.set_frame_component("pitching_moment", gx::FrameComponent{"y", "model", "moment"}); }) == "ok");
  CHECK(outcome([&] { s.set_frame_component("yawing_moment", gx::FrameComponent{"z", "model", "moment"}); }) == "X3");
  CHECK(said("different reference values") && said("bref") && said("quantities of their own"));
  CHECK(!s.frame_component("yawing_moment")->vector);
}

// Wind axes by run, only the two that are needed.
void add_body(gx::Study& s) {
  s.add_frame(frame("body"));
  s.set_description("body", "x aft, y to starboard, z up, origin at the nose");
}

gx::Study wind(std::size_t rows, double shift = 0.0) {
  gx::Study s = with_rows(rows);
  add_body(s);
  s.add_frame(frame("wind", "body", "gamut_same", "drag_direction", "", "lift_direction"));
  Rows drag, lift;
  std::vector<double> alpha, cl;
  for (std::size_t r = 0; r < rows; ++r) {
    const double a = 0.05 * static_cast<double>(r) + shift;
    alpha.push_back(a);
    cl.push_back(0.4 + a);
    drag.push_back({std::cos(a), 0, std::sin(a)});
    lift.push_back({-std::sin(a), 0, std::cos(a)});
  }
  add_scalar(s, "alpha", "rad", alpha);
  s.declare_input("alpha", "design");
  add_vector(s, "drag_direction", "1", "body", drag);
  add_vector(s, "lift_direction", "1", "body", lift);
  add_scalar(s, "cl", "1", cl);
  s.set_frame_component("cl", gx::FrameComponent{"z", "wind", {}});
  s.add_constant<double>("sref", "m2", 12.5);
  s.set_reference_values("cl", {{"area", "sref"}});
  return s;
}

void test_wind() {
  const gx::Study s = wind(3);
  const gx::Study read = gx::open(written(s, "wind.gamut"));
  const gx::Frame f = read.frame("wind");
  CHECK(f.parent == "body" && f.origin == gx::kSame && f.x_axis == "drag_direction" && !f.y_axis &&
        f.z_axis == "lift_direction" && !f.cylindrical_axis);
}

// A store that falls away: its mesh stays as it is in the frame that moves.
void test_store() {
  gx::Study s = with_rows(2);
  s.add_frame(frame("aircraft"));
  s.add_frame(frame("store", "aircraft", "store_position", "store_x", "store_y", "store_z"));
  Rows x, y, z, at;
  for (const double t : {0.0, 0.1}) {
    const double c = std::cos(0.3 * t), n = std::sin(0.3 * t);
    x.push_back({c, 0, -n});
    y.push_back({0, 1, 0});
    z.push_back({n, 0, c});
    at.push_back({5, 2, -1 - 4.9 * t * t});
  }
  add_vector(s, "store_x", "1", "aircraft", x);
  add_vector(s, "store_y", "1", "aircraft", y);
  add_vector(s, "store_z", "1", "aircraft", z);
  add_vector(s, "store_position", "m", "aircraft", at);
  add_mesh(s, "skin", {0, 0, 0, 2, 0, 0, 1, 0.2, 0}, "store");
  add_field(s, "pressure", "Pa", "skin", 2);
  written(s, "store.gamut");
}

// An elevator on a fixed hinge: constants, an axis that is the parent's and
// two that say the third.
void test_elevator() {
  gx::Study s = with_rows(1);
  s.add_frame(frame("body"));
  add_fixed(s, "elevator_origin", "m", "body", {6.0, 0, 0.5});
  add_vector(s, "elevator_chord", "1", "body", {{std::cos(0.17), 0, -std::sin(0.17)}});
  s.add_frame(frame("elevator", "body", "elevator_origin", "elevator_chord", "gamut_same", ""));
  add_scalar(s, "hinge_moment", "N m", {-30.0});
  s.set_frame_component("hinge_moment", gx::FrameComponent{"y", "elevator", {}});
  s.set_reference_values("hinge_moment", {{"moment_center", "elevator_origin"}});
  written(s, "elevator.gamut");
}

// A turbine blade: a velocity along r, theta and the axis.
gx::Study blade() {
  gx::Study s = with_rows(2);
  s.add_frame(frame("casing", "", "", "", "", "", "x"));
  Rows y, z;
  for (const double g : {0.0, 0.8}) {
    y.push_back({0, std::cos(g), std::sin(g)});
    z.push_back({0, -std::sin(g), std::cos(g)});
  }
  add_vector(s, "rotor_y", "1", "casing", y);
  add_vector(s, "rotor_z", "1", "casing", z);
  s.add_frame(frame("rotor", "casing", "gamut_same", "gamut_same", "rotor_y", "rotor_z", "x"));
  add_mesh(s, "blade", {0, .5, 0, 0, 0, .6, .1, .7, 0}, "rotor");
  for (const char* along : {"r", "theta", "x"}) {
    const std::string name = std::string("w_") + along;
    add_field(s, name, "m/s", "blade", 2, -1.0);
    s.set_frame_component(name, gx::FrameComponent{along, "rotor", "w"});
  }
  return s;
}
void test_blade() { written(blade(), "blade.gamut"); }

// Meshes with two coordinates, x and the radius or x and z. Fields that are
// components without a frame of their own are along these.
void test_coordinates() {
  gx::Study s = with_rows(1);
  s.add_frame(frame("nozzle", "", "", "", "", "", "x"));
  s.add_frame(frame("body"));
  add_mesh(s, "nozzle_wall", {0, 1, 1, 1, 1, 2}, "nozzle", {"r", "x"});
  add_mesh(s, "airfoil", {0, 0, 1, 0, .3, .1}, "body", {"x", "z"});
  for (const char* along : {"r", "x"}) {
    const std::string name = std::string("u_") + along;
    add_field(s, name, "m/s", "nozzle_wall", 1);
    s.set_component(name, gx::Component{"u", along});
  }
  add_field(s, "swirl", "m/s", "nozzle_wall", 1);
  s.set_frame_component("swirl", gx::FrameComponent{"theta", "nozzle", {}});
  add_field(s, "t_z", "Pa", "airfoil", 1);
  s.set_component("t_z", gx::Component{"traction", "z"});
  CHECK(outcome([&] { s.set_component("t_z", gx::Component{"traction", "y"}); }) == "X3" && said("x/z"));
  const gx::Study read = gx::open(written(s, "coordinates.gamut"));
  CHECK(read.support_frame("nozzle_wall")->coordinates == (Names{"r", "x"}));
  // The call of 3.0 takes x, y and z for the first coordinates, which these are not.
  CHECK(outcome([&] { read.component("t_z"); }) == "error" && said("frame_component"));
  CHECK(outcome([&] { read.component("swirl"); }) == "error" && said("nozzle"));
}

// --- the rules ------------------------------------------------------------------

void test_frame_rules() {
  gx::Study s = with_rows(1);
  add_scalar(s, "alpha", "degree", {1});
  const auto add = [&](const gx::Frame& f) { return outcome([&] { s.add_frame(f); }); };
  CHECK(add(frame("body", "", "", "", "", "", "x")) == "ok");
  CHECK(add(frame("body")) == "X3");
  CHECK(add(frame("alpha")) == "X3");
  CHECK(add(frame("gamut_same")) == "X3");
  CHECK(add(frame("row")) == "X3");
  CHECK(add(frame("b", "", "gamut_same", "", "", "")) == "X2" && said("parent"));
  CHECK(add(frame("b", "", "", "", "gamut_same", "")) == "X2");
  CHECK(add(frame("b", "body", "", "", "", "", "r")) == "X2" && said("x, y or z"));
  CHECK(add(frame("b", "body", "", "", "", "", "-x")) == "X2");
  CHECK(add(frame("b", "b", "", "", "", "")) == "X3" && said("lead back"));
  CHECK(add(frame("b", "body", "gamut_sme", "", "", "")) == "X3");
  CHECK(add(frame("b", "a/b", "", "", "", "")) == "X3");
  // "" is not the same as not given.
  gamut_error e{};
  CHECK(gamut_exchange_add_frame(s.handle(), "b", "", nullptr, nullptr, nullptr, nullptr, nullptr, &e) != 0 &&
        std::string(e.rule) == "X2");
  CHECK(gamut_exchange_add_frame(s.handle(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &e) != 0);
  CHECK(s.names(GAMUT_EXCHANGE_FRAMES) == Names{"body"});
  // A name taken by a frame, and one taken by a vector in a frame.
  CHECK(outcome([&] { add_scalar(s, "body", "1", {1}); }) == "X3" && said("frame"));
  CHECK(outcome([&] { s.add_index_axis("body", 2); }) == "X3");
  add_fixed(s, "corner", "m", "body", {1, 2, 3});
  CHECK(outcome([&] { add_scalar(s, "corner", "1", {1}); }) == "X3" && said("vector"));
  CHECK(add(frame("corner")) == "X3");
  s.add_constant<double>("k", "m", 1);
  CHECK(outcome([&] { s.set_frame_component("k", gx::FrameComponent{"x", "body", "alpha"}); }) == "X3");
  CHECK(outcome([&] { s.set_frame_component("k", gx::FrameComponent{"x", "body", "body"}); }) == "X3");
  CHECK(!s.frame_component("k"));
  // Two that lead to each other, one of which came before its parent.
  CHECK(add(frame("one", "two", "", "", "", "")) == "ok");
  CHECK(add(frame("two", "one", "", "", "", "")) == "X3");
  CHECK(outcome([&] { s.create(file("orphan.gamut")); }) == "X3" && said("two"));
  CHECK(add(frame("two", "body", "", "", "", "")) == "ok");
  s.set_long_name("two", "2nd");
  s.set_description("two", "z up");
  written(s, "frames.gamut");
}

// What an origin or an axis can be. Each case is a frame `f` in `body`.
void test_frame_vectors() {
  const auto made = [](const std::function<void(gx::Study&)>& vector, bool origin) {
    gx::Study s = with_rows(2);
    s.add_frame(frame("body", "", "", "", "", "", "x"));
    s.add_frame(frame("other"));
    s.add_support("mesh", "m", 1, {1}, {0});
    // The same either way around: the vector before the frame, or after it.
    std::string before, after;
    {
      vector(s);
      before = outcome([&] {
        s.add_frame(origin ? frame("f", "body", "v", "", "", "") : frame("f", "body", "", "v", "", ""));
        s.create(file("vector_" + std::to_string(g_checks) + ".gamut"));
      });
    }
    gx::Study t = with_rows(2);
    t.add_frame(frame("body", "", "", "", "", "", "x"));
    t.add_frame(frame("other"));
    t.add_support("mesh", "m", 1, {1}, {0});
    t.add_frame(origin ? frame("f", "body", "v", "", "", "") : frame("f", "body", "", "v", "", ""));
    after = outcome([&] {
      vector(t);
      t.create(file("after_" + std::to_string(g_checks) + ".gamut"));
    });
    CHECK(before == after);
    return before;
  };
  const Rows unit = {{1, 0, 0}, {0, 1, 0}};
  CHECK(made([&](gx::Study& s) { add_vector(s, "v", "1", "body", unit); }, false) == "ok");
  CHECK(made([&](gx::Study& s) { add_fixed(s, "v", "1", "body", {0, 1, 0}); }, false) == "ok");
  CHECK(made([&](gx::Study&) {}, false) == "X3");
  CHECK(made([&](gx::Study& s) { add_scalar(s, "v", "1", {1, 1}); }, false) == "X3");
  CHECK(made([&](gx::Study& s) { add_vector(s, "v", "m", "body", unit); }, false) == "X9");
  CHECK(made([&](gx::Study& s) { add_vector(s, "v", "1", "other", unit); }, false) == "X3");
  CHECK(made([&](gx::Study& s) { add_vector(s, "v", "1", "body", unit, {"x", "y"}); }, false) == "X3");
  CHECK(made([&](gx::Study& s) { add_vector(s, "v", "1", "body", unit, {"x", "y", "-z"}); }, false) == "X3");
  CHECK(made([&](gx::Study& s) { add_vector(s, "v", "1", "body", {{4, 0, 0}, {1, 0, 0}}); }, false) == "X7");
  CHECK(made([&](gx::Study& s) { add_vector(s, "v", "m", "body", {{4, 0, 0}, {1, 2, 3}}); }, true) == "ok");
  CHECK(made([&](gx::Study& s) { add_vector(s, "v", "m", "body", {{4, 0, 0}, {1, 2, 3}}, {"x", "z"}); }, true) == "ok");
  CHECK(made([&](gx::Study& s) { add_vector(s, "v", "m", "body", unit, {"x", "-y"}); }, true) == "X3");
  CHECK(made([&](gx::Study& s) { add_vector(s, "v", "m", "other", unit); }, true) == "X3");
  CHECK(made([&](gx::Study& s) {
          s.add_typed_quantity<double>("v_x", "m", {2, 1}, {1, 2}, {}, "mesh");
          s.set_frame_component("v_x", gx::FrameComponent{"x", "body", "v"});
        }, true) == "X3");
  CHECK(made([&](gx::Study& s) {
          s.add_index_axis("steps", 2);
          s.add_typed_quantity<double>("v_x", "m", {2, 2}, {1, 2, 3, 4}, {"steps"});
          s.set_frame_component("v_x", gx::FrameComponent{"x", "body", "v"});
        }, true) == "X3");
  CHECK(made([&](gx::Study& s) {   // a component of a field that names no frame
          s.add_typed_quantity<double>("v_x", "m", {2, 1}, {1, 2}, {}, "mesh");
          s.set_component("v_x", gx::Component{"v", "x"});
        }, true) == "X3");
  // Whole numbers and floats are directions too.
  CHECK(made([&](gx::Study& s) {
          int64_t k = 0;
          for (const std::string& c : kXyz) {
            s.add_constant<int64_t>("v_" + c, "1", k++ == 1 ? -1 : 0);
            s.set_frame_component("v_" + c, gx::FrameComponent{c, "body", "v"});
          }
        }, false) == "ok");
  CHECK(made([&](gx::Study& s) {
          float k = 0;
          for (const std::string& c : kXyz) {
            s.add_typed_quantity<float>("v_" + c, "1", {2}, {0.6f + k, 0.6f + k});
            s.set_frame_component("v_" + c, gx::FrameComponent{c, "body", "v"});
            k += 1.0f;
          }
        }, false) == "X7");
}

// The numbers of a frame's axes, in the second of two rows.
std::string axes_of(const V3& x, const V3& y, const V3& z) {
  gx::Study s = with_rows(2);
  s.add_frame(frame("b"));
  return outcome([&] {
    s.add_frame(frame("w", "b", "", "ex", "ey", "ez"));
    add_vector(s, "ex", "1", "b", {{1, 0, 0}, x});
    add_vector(s, "ey", "1", "b", {{0, 1, 0}, y});
    add_vector(s, "ez", "1", "b", {{0, 0, 1}, z});
    s.create(file("axes_" + std::to_string(++g_checks) + ".gamut"));
  });
}

void test_axis_numbers() {
  CHECK(axes_of({0, 1, 0}, {-1, 0, 0}, {0, 0, 1}) == "ok");
  CHECK(axes_of({4, 0, 0}, {0, 1, 0}, {0, 0, 1}) == "X7" && said("row ID 11") && said("length 4") && said("ex"));
  CHECK(axes_of({1, 0, 0}, {.1, .995, 0}, {0, 0, 1}) == "X7" && said("x and y axes are not perpendicular"));
  CHECK(axes_of({-1, 0, 0}, {0, 1, 0}, {0, 0, 1}) == "X7" && said("left-handed"));
  CHECK(axes_of({0, 0, 0}, {0, 1, 0}, {0, 0, 1}) == "X7");
  CHECK(axes_of({1e200, 0, 0}, {0, 1, 0}, {0, 0, 1}) == "X7");
  // Of a wrong length and not perpendicular either, the length is the cause.
  CHECK(axes_of({1, 1, 0}, {0, 1, 0}, {0, 0, 1}) == "X7" && said("length"));
  // Rows that miss a value of an axis are passed over for it alone.
  CHECK(axes_of({kNan, 0, 0}, {0, 1, 0}, {0, 0, 1}) == "ok");
  CHECK(axes_of({kNan, 0, 0}, {0, -1, 0}, {0, 0, 1}) == "ok");
  CHECK(axes_of({kNan, 0, 0}, {0, 1, 0}, {0, 1, 0}) == "X7" && said("y and z"));

  // The limit itself, by exact numbers: 1 and 1.002 of a square.
  const auto check = [](const V3& x, const V3& y) {
    ex::Frame f;
    f.name = "f";
    f.parent = "p";
    return outcome([&] { ex::check_frame_axes(f, {x, y, std::nullopt}, ""); });
  };
  CHECK(check({1, 0, 0}, {0.002, 1, 0}) == "ok");
  CHECK(check({1, 0, 0}, {std::nextafter(0.002, 1), 1, 0}) == "X7");
  CHECK(check({1, 0, 0}, {-0.002, 1, 0}) == "ok");
  CHECK(check({1.00099, 0, 0}, {0, 1, 0}) == "ok");
  CHECK(check({1.0011, 0, 0}, {0, 1, 0}) == "X7");
  CHECK(check({0.99901, 0, 0}, {0, 1, 0}) == "ok");
  CHECK(check({0.9989, 0, 0}, {0, 1, 0}) == "X7");
  CHECK(check({std::numeric_limits<double>::infinity(), 0, 0}, {0, 1, 0}) == "X7");

  // Any directions rounded to three decimals pass.
  std::mt19937 random(7);
  std::normal_distribution<double> normal;
  ex::Frame f;
  f.name = "f";
  const auto rounded = [](V3 v) {
    for (double& a : v) a = std::round(a * 1000) / 1000;
    return v;
  };
  int refused = 0;
  for (int k = 0; k < 50000; ++k) {
    V3 a = {normal(random), normal(random), normal(random)}, b = {normal(random), normal(random), normal(random)};
    const double la = std::sqrt(dot(a, a));
    for (double& v : a) v /= la;
    const double along = dot(a, b);
    for (std::size_t c = 0; c < 3; ++c) b[c] -= along * a[c];
    const double lb = std::sqrt(dot(b, b));
    for (double& v : b) v /= lb;
    refused += outcome([&] { ex::check_frame_axes(f, {rounded(a), rounded(b), rounded(cross(a, b))}, ""); }) != "ok";
  }
  CHECK(refused == 0);

  // Constants, with a row or none, and with an axis that is the parent's.
  for (const std::size_t rows : {std::size_t(0), std::size_t(2)}) {
    gx::Study s = with_rows(rows);
    s.add_frame(frame("b"));
    add_fixed(s, "down", "1", "b", {0, 0, -1});
    CHECK(outcome([&] { s.add_frame(frame("c", "b", "", "gamut_same", "gamut_same", "down")); }) == "X7" &&
          said("left-handed"));
    CHECK(outcome([&] { s.add_frame(frame("c", "b", "", "gamut_same", "down", "")); }) == "ok");
    CHECK(outcome([&] { s.add_frame(frame("d", "b", "", "", "gamut_same", "gamut_same")); }) == "ok");
    written(s, "constant_axes_" + std::to_string(rows) + ".gamut");
  }
  // A refused direction leaves the last component without its vector, so another can be given.
  gx::Study s = with_rows(1);
  s.add_frame(frame("b"));
  s.add_frame(frame("w", "b", "", "ex", "", ""));
  CHECK(outcome([&] { add_vector(s, "ex", "1", "b", {{0, 0, 2}}); }) == "X7");
  CHECK(!s.frame_component("ex_z"));
  add_scalar(s, "ex_z_again", "1", {1});
  s.set_frame_component("ex_z_again", gx::FrameComponent{"z", "b", "ex"});
  written(s, "given_again.gamut");
}

void test_component_rules() {
  gx::Study s = with_rows(1);
  s.add_frame(frame("b"));
  s.add_frame(frame("round", "", "", "", "", "", "x"));
  s.add_frame(frame("other"));
  s.add_index_axis("steps", 2);
  add_mesh(s, "wall", {0, 0, 0, 1, 0, 0, 0, 1, 0});
  add_scalar(s, "f", "N", {1});
  add_scalar(s, "g", "N", {1});
  s.add_typed_quantity<double>("history", "N", {1, 2}, {1, 2}, {"steps"});
  s.add_constant<double>("k", "N", 1);
  add_field(s, "u", "m/s", "wall", 1);
  add_field(s, "v", "m/s", "wall", 1);
  const auto set = [&](const std::string& q, const std::string& along, const std::optional<std::string>& in,
                       const std::optional<std::string>& of = {}) {
    return outcome([&] { s.set_frame_component(q, gx::FrameComponent{along, in, of}); });
  };
  for (const char* q : {"f", "history", "k", "u"}) {
    for (const char* along : {"x", "y", "z", "-x", "-y", "-z"}) CHECK(set(q, along, "b") == "ok");
  }
  for (const char* along : {"r", "theta", "-r", "-theta"}) {
    CHECK(set("u", along, "round") == "ok");
    CHECK(set("u", along, "b") == "X3" && said("cylindrical_axis"));
    for (const char* q : {"f", "history", "k"}) CHECK(set(q, along, "round") == "X3" && said("only a field"));
  }
  for (const char* along : {"X", "--x", "+x", "-", "phi", "x/y"}) CHECK(set("f", along, "b") == "X2");
  CHECK(set("f", "x", "nowhere") == "X3" && said("nowhere"));
  // Without a frame as before: a field alone, by a coordinate, with a vector.
  CHECK(set("f", "x", {}, "w") == "X2");
  CHECK(set("u", "x", {}) == "X2");
  CHECK(set("u", "-x", {}, "w") == "X2");
  CHECK(set("u", "r", {}, "w") == "X2");
  CHECK(set("u", "x", {}, "w") == "ok" && s.component("u")->axis == "x");
  // The two halves of the statement.
  gamut_error e{};
  CHECK(gamut_exchange_set_frame_component(s.handle(), "f", nullptr, "b", nullptr, &e) != 0 &&
        std::string(e.rule) == "X2");
  CHECK(gamut_exchange_set_frame_component(s.handle(), "f", "w", nullptr, nullptr, &e) != 0);
  CHECK(gamut_exchange_set_frame_component(s.handle(), "f", nullptr, nullptr, nullptr, &e) == 0 && !s.frame_component("f"));

  // One vector: directions that differ in more than the sign, one frame, one unit.
  CHECK(set("f", "x", "b", "force") == "ok");
  CHECK(set("g", "-x", "b", "force") == "X2" && said("both declare"));
  CHECK(set("g", "y", "other", "force") == "X3" && said("one frame"));
  CHECK(set("k", "y", "b", "force") == "X3");
  CHECK(set("g", "-y", "b", "force") == "ok");
  s.add_typed_quantity<double>("h", "kN", {1}, {1});
  CHECK(set("h", "z", "b", "force") == "X9");
  s.set_frame_component("u", {});
  CHECK(set("u", "r", "round", "w") == "ok" && set("v", "y", "round", "w") == "X3" && said("cylindrical axis"));
  CHECK(set("v", "-x", "round", "w") == "ok");
  s.set_frame_component("v", {});
  CHECK(set("v", "y", {}, "w") == "X3" && said("no frame"));
  // With reference values, in either order.
  CHECK(outcome([&] { s.set_reference_values("f", {{"area", "k"}}); }) == "X3" && said("different reference values"));
  CHECK(outcome([&] { s.set_reference_values("force", {{"area", "k"}}); }) == "ok");
  CHECK(s.reference_values("f") == s.reference_values("g") && s.reference_values("f").size() == 1);

  // What describes a component has its direction.
  add_scalar(s, "f_std", "N", {0.1});
  gx::Relation std_of;
  std_of.of = "f";
  std_of.statistic = "std";
  CHECK(set("f_std", "x", "b") == "ok");
  CHECK(outcome([&] { s.set_relation("f_std", std_of); }) == "ok");
  CHECK(set("f_std", "-x", "b") == "X2" && said("the direction of what it describes"));
  CHECK(set("f_std", "x", "other") == "X2");
  CHECK(set("f_std", "x", "b", "force_std") == "ok");
  s.set_frame_component("f_std", {});
  add_field(s, "u_std", "m/s", "wall", 1);
  std_of.of = "u";
  s.set_relation("u_std", std_of);
  CHECK(set("u_std", "x", {}, "w_std") == "X2" && said("in no frame"));
  s.set_frame_component("u", {});
  CHECK(set("u_std", "x", {}, "w_std") == "ok");
  CHECK(set("u", "x", "b") == "X2");
  written(s, "components.gamut");
}

void test_coordinate_rules() {
  gx::Study s = with_rows(1);
  s.add_frame(frame("b"));
  s.add_frame(frame("d", "", "", "", "", "", "y"));
  s.add_support("one", "m", 1, {1}, {-1});
  s.add_support("two", "m", 2, {1, 2}, {0, 0, 1, 1});
  s.add_support("three", "m", 3, {1}, {0, 0, 0});
  const auto set = [&](const std::string& on, const std::string& in, const Names& c) {
    return outcome([&] { s.set_support_frame(on, gx::SupportFrame{in, c}); });
  };
  for (const Names& c : {Names{"x", "y"}, Names{"x", "z"}, Names{"y", "z"}}) CHECK(set("two", "b", c) == "ok");
  for (const Names& c : {Names{"y", "x"}, Names{"z", "x"}, Names{"x", "x"}, Names{"x", "-y"}, Names{"r", "r"},
                         Names{"theta", "y"}, Names{"r", "theta"}, Names{"x", ""}}) {
    CHECK(set("two", "b", c) == "X2");
    CHECK(set("two", "d", c) == "X2");
  }
  CHECK(set("two", "d", {"r", "y"}) == "ok" && set("two", "d", {"r", "y"}) == "ok");
  CHECK(set("two", "d", {"r", "x"}) == "X3" && said("y, the cylindrical axis"));
  CHECK(set("two", "b", {"r", "x"}) == "X3" && said("cylindrical_axis"));
  CHECK(set("two", "b", {"x"}) == "X5" && set("two", "b", {"x", "y", "z"}) == "X5");
  CHECK(set("three", "b", {"x", "y", "z"}) == "ok" && set("three", "b", {"x", "z", "y"}) == "X2");
  CHECK(set("three", "d", {"r", "theta", "y"}) == "X2");
  CHECK(set("one", "b", {"z"}) == "ok");
  CHECK(set("one", "d", {"r"}) == "X7" && said("never negative"));
  CHECK(s.support_frame("one")->coordinates == Names{"z"});
  CHECK(set("two", "nowhere", {"x", "y"}) == "X3" && set("nowhere", "b", {"x", "y"}) == "X3");
  gamut_error e{};
  CHECK(gamut_exchange_set_support_frame(s.handle(), "two", "b", nullptr, &e) != 0 && std::string(e.rule) == "X2");
  CHECK(gamut_exchange_set_support_frame(s.handle(), "two", nullptr, "x/y", &e) != 0 && std::string(e.rule) == "X2");
  // A field along a coordinate holds its support to that name.
  s.set_support_frame("two", gx::SupportFrame{"b", {"x", "z"}});
  s.add_typed_quantity<double>("w", "m/s", {1, 2}, {1, 2}, {}, "two");
  s.set_component("w", gx::Component{"u", "z"});
  CHECK(outcome([&] { s.set_support_frame("two", {}); }) == "X3");
  CHECK(s.support_frame("two")->frame == "b");
  s.set_component("w", {});
  s.set_support_frame("two", {});
  CHECK(!s.support_frame("two"));
  written(s, "coordinate_rules.gamut");

  // The other kinds of support.
  gx::Study m = with_rows(2);
  m.add_frame(frame("d", "", "", "", "", "", "x"));
  m.add_moving_support("moving", "m", {2, 2, 2}, {0, 1}, {1, 2}, {1, 0, 1, 1, 2, 0, -2, 1}, {0, 1});
  m.add_changing_support("changing", "m", 2, {0, 1}, {0, 1, 3}, {1, 1, 2}, {0, 1, 0, 2, 3, 4}, {1, 0});
  CHECK(outcome([&] { m.set_support_frame("moving", gx::SupportFrame{"d", {"r", "x"}}); }) == "X7");
  CHECK(outcome([&] { m.set_support_frame("moving", gx::SupportFrame{"d", {"x", "y"}}); }) == "ok");
  CHECK(outcome([&] { m.set_support_frame("changing", gx::SupportFrame{"d", {"r", "x"}}); }) == "ok");
  written(m, "kinds.gamut");
}

// A support whose positions are fields, in a frame: its coordinates are its
// directions, and a radius among them is one that was read.
void test_position_fields() {
  const auto made = [](double radius, bool frame_last) {
    gx::Study s = with_rows(1);
    s.add_frame(frame("d", "", "", "", "", "", "x"));
    const int64_t sites[] = {1, 2};
    const double points[] = {0, 1, 1, 1};
    CHECK(gamut_exchange_add_position_field_support(s.handle(), "wall", "m", 2, sites, 2, points, 4, "position",
                                                    nullptr) == 0);
    const auto place = [&] { s.set_support_frame("wall", gx::SupportFrame{"d", {"r", "x"}}); };
    if (!frame_last) place();
    s.add_typed_quantity<double>("at_x", "m", {1, 2}, {0, 1}, {}, "wall");
    s.add_typed_quantity<float>("at_r", "m", {1, 2}, {1.0f, static_cast<float>(radius)}, {}, "wall");
    s.set_component("at_x", gx::Component{"position", "x"});
    if (!frame_last) s.set_component("at_r", gx::Component{"position", "r"});
    if (frame_last) place();
    if (frame_last) s.set_component("at_r", gx::Component{"position", "r"});
    return s;
  };
  for (const bool last : {false, true}) {
    const gx::Study s = made(2, last);
    const std::string path = written(s, last ? "positions_last.gamut" : "positions.gamut");
    CHECK(ex::read_study(path).supports[0].directions == (std::vector<std::string>{"r", "x"}));
    CHECK(outcome([&] { made(-2, last); }) == "X7");
  }
  gx::Study s = made(2, false);
  CHECK(outcome([&] {
          s.set_frame_component("at_x", gx::FrameComponent{"x", "d", "position"});
        }) == "X3");
  // Without a frame the file still names x and y.
  s.set_component("at_r", {});
  s.set_support_frame("wall", {});
  s.set_component("at_r", gx::Component{"position", "y"});
  written(s, "positions_plain.gamut");
  // All of the position vector in a frame of its own is no position.
  s.set_component("at_x", {});
  s.set_component("at_r", {});
  s.set_frame_component("at_x", gx::FrameComponent{"x", "d", "position"});
  s.set_frame_component("at_r", gx::FrameComponent{"y", "d", "position"});
  CHECK(outcome([&] { s.create(file("no_positions.gamut")); }) == "X2" && said("names the frame"));
}

void test_reference_rules() {
  gx::Study s = with_rows(1);
  s.add_frame(frame("b"));
  s.add_index_axis("steps", 2);
  add_mesh(s, "wall", {0, 0, 0, 1, 0, 0, 0, 1, 0});
  s.add_constant<double>("sref", "m2", 1);
  s.add_constant<double>("cref", "m", 1);
  add_scalar(s, "q", "Pa", {1});
  add_scalar(s, "cl", "1", {1});
  s.add_typed_quantity<double>("history", "Pa", {1, 2}, {1, 2}, {"steps"});
  add_field(s, "p", "Pa", "wall", 1);
  add_fixed(s, "center", "m", "b", {0, 0, 0}, {"x", "z"});
  add_vector(s, "moving_center", "m", "b", {{0, 0, 0}});
  const auto set = [&](const std::string& on, const Values& v) {
    return outcome([&] { s.set_reference_values(on, v); });
  };
  for (const char* on : {"cl", "history", "p"}) {
    CHECK(set(on, {{"area", "sref"}, {"dynamic_pressure", "q"}, {"moment_center", "center"}}) == "ok");
    CHECK(set(on, {{"moment_center", "moving_center"}}) == "ok" && set(on, {{"own_x", "center_x"}}) == "ok");
  }
  CHECK(set("sref", {{"length", "cref"}, {"own_about", "center"}}) == "ok");
  CHECK(set("sref", {{"dynamic_pressure", "q"}}) == "X3" && said("constant is made with constants"));
  CHECK(set("sref", {{"own_about", "moving_center"}}) == "X3" && said("constant is made with constants"));
  CHECK(set("cl", {{"area", "cl"}}) == "X3" && said("itself"));
  CHECK(set("center", {{"own_about", "center"}}) == "X3" && set("center_x", {{"own_about", "center"}}) == "X3");
  CHECK(set("cl", {{"area", "history"}}) == "X3" && set("cl", {{"area", "p"}}) == "X3");
  CHECK(set("cl", {{"area", "b"}}) != "ok" || outcome([&] { s.create(file("no.gamut")); }) == "X3");
  for (const char* word : {"", "row", "gamut_area", "a/b", " x"}) CHECK(set("cl", {{word, "sref"}}) == "X3");
  CHECK(set("cl", {{"own_" + std::string(124, 'w'), "sref"}}) == "ok" &&
        set("cl", {{"own_" + std::string(125, 'w'), "sref"}}) == "X3");
  for (const char* word : {"area", "length", "dynamic_pressure", "density", "speed", "pressure", "temperature",
                           "moment_center", "own_span"}) {
    CHECK(set("cl", {{word, "sref"}}) == "ok");
  }
  for (const char* word : {"Area", "dynamic_presure", "moment_centre", "own_", "span"}) {
    CHECK(set("cl", {{word, "sref"}}) == "X3" && said(word) && said("dynamic_pressure") && said("own_span"));
    CHECK(s.reference_values("cl") == (Values{{"own_span", "sref"}}));
  }
  CHECK(set("cl", {{"area", ""}}) == "X3" && set("nothing", {{"area", "sref"}}) == "error");
  // One that is not there yet is needed in the end.
  CHECK(set("cl", {{"area", "Sref"}}) == "ok");
  CHECK(outcome([&] { s.create(file("missing_reference.gamut")); }) == "X3" && said("Sref"));
  s.add_constant<double>("Sref", "m2", 1);
  written(s, "references.gamut");
  gamut_error e{};
  const char* words[] = {"area", "area"};
  const char* names[] = {"sref", "cref"};
  CHECK(gamut_exchange_set_reference_values(s.handle(), "cl", words, names, 2, &e) != 0 && std::string(e.rule) == "X3");
  CHECK(gamut_exchange_set_reference_values(s.handle(), "cl", nullptr, nullptr, 2, &e) != 0);
  CHECK(gamut_exchange_set_reference_values(s.handle(), "cl", nullptr, nullptr, -1, &e) != 0);
  char small[2];
  CHECK(gamut_exchange_reference_value(s.handle(), s.find(GAMUT_EXCHANGE_QUANTITIES, "cl"), 0, small, 2, nullptr, 0,
                                       &e) != 0);
  CHECK(gamut_exchange_reference_value(s.handle(), s.find(GAMUT_EXCHANGE_QUANTITIES, "cl"), 1, nullptr, 0, nullptr, 0,
                                       &e) != 0);
  // The words have the same order from a caller and from a file.
  const char* reversed[] = {"length", "area"};
  CHECK(gamut_exchange_set_reference_values(s.handle(), "cl", reversed, names, 2, &e) == 0);
  char word[GAMUT_EXCHANGE_NAME_SIZE]{}, value[GAMUT_EXCHANGE_NAME_SIZE]{};
  CHECK(gamut_exchange_reference_value(s.handle(), s.find(GAMUT_EXCHANGE_QUANTITIES, "cl"), 0,
                                       word, sizeof word, value, sizeof value, &e) == 0);
  CHECK(std::string(word) == "area" && std::string(value) == "cref");
  CHECK(set("cl", {}) == "ok" && s.reference_values("cl").empty());
}

// --- files -----------------------------------------------------------------------

bool text_attr(hid_t f, const std::string& object, const std::string& name, const std::string& value) {
  const hid_t obj = H5Oopen(f, object.c_str(), H5P_DEFAULT);
  if (obj < 0) return false;
  if (H5Aexists(obj, name.c_str()) > 0) H5Adelete(obj, name.c_str());
  const hid_t type = H5Tcopy(H5T_C_S1);
  H5Tset_size(type, value.empty() ? 1 : value.size());
  H5Tset_strpad(type, H5T_STR_NULLPAD);
  H5Tset_cset(type, H5T_CSET_UTF8);
  const hid_t space = H5Screate(H5S_SCALAR);
  const hid_t attr = H5Acreate2(obj, name.c_str(), type, space, H5P_DEFAULT, H5P_DEFAULT);
  std::string padded = value;
  padded.resize(H5Tget_size(type), '\0');
  const bool ok = attr >= 0 && H5Awrite(attr, type, padded.data()) >= 0;
  if (attr >= 0) H5Aclose(attr);
  H5Sclose(space);
  H5Tclose(type);
  H5Oclose(obj);
  return ok;
}
bool no_attr(hid_t f, const std::string& object, const std::string& name) {
  return H5Adelete_by_name(f, object.c_str(), name.c_str(), H5P_DEFAULT) >= 0;
}

// A copy of the file at `path`, changed by `change`.
std::string changed(const std::string& path, const std::function<bool(hid_t)>& change) {
  static int n = 0;
  const std::string to = file("changed_" + std::to_string(++n) + ".gamut");
  std::filesystem::copy_file(path, to);
  const hid_t fapl = H5Pcreate(H5P_FILE_ACCESS);
  H5Pset_libver_bounds(fapl, H5F_LIBVER_V110, H5F_LIBVER_V110);
  const hid_t f = H5Fopen(to.c_str(), H5F_ACC_RDWR, fapl);
  CHECK(f >= 0 && change(f));
  H5Fclose(f);
  H5Pclose(fapl);
  return to;
}
// What opening it gives, and if that passes, validating it.
std::pair<std::string, std::string> read_steps(const std::string& path) {
  std::string opened = outcome([&] { gx::open(path); });
  if (opened != "ok") return {opened, ""};
  gx::Study s = gx::open(path);
  return {"ok", outcome([&] { s.validate(); })};
}

void test_damaged() {
  const std::string path = written(blade(), "to_damage.gamut");
  const std::string other = file("tunnel.gamut");
  struct Case {
    const std::string* from;
    const char *object, *name;
    std::optional<std::string> value;
    const char* rule;
  };
  const std::vector<Case> cases = {
      {&path, "/rotor", "gamut_parent", "nowhere", "X3"},
      {&path, "/rotor", "gamut_parent", "rotor", "X3"},
      {&path, "/rotor", "gamut_parent", "", "X2"},
      {&path, "/rotor", "gamut_parent", {}, "X2"},
      {&path, "/casing", "gamut_parent", "rotor", "X3"},
      {&path, "/casing", "gamut_origin", "gamut_same", "X2"},
      {&path, "/casing", "gamut_x_axis", "gamut_same", "X2"},
      {&path, "/rotor", "gamut_origin", "gamut_none", "X3"},
      {&path, "/rotor", "gamut_origin", "blade", "X3"},
      {&path, "/rotor", "gamut_origin", "w", "X3"},
      {&path, "/rotor", "gamut_y_axis", "rotor_q", "X3"},
      {&path, "/rotor", "gamut_y_axis", "rotor_y_y", "X3"},
      {&path, "/rotor", "gamut_y_axis", "", "X2"},
      {&path, "/rotor", "gamut_cylindrical_axis", "r", "X2"},
      {&path, "/rotor", "gamut_cylindrical_axis", "y", "X3"},
      {&path, "/rotor", "gamut_cylindrical_axis", {}, "X3"},
      {&path, "/rotor", "gamut_handedness", "right", "X2"},
      {&path, "/rotor", "gamut_frame", "casing", "X2"},
      {&path, "/rotor", "units", "1", "X2"},
      {&path, "/rotor", "gamut_kind", "constant", "X2"},
      {&path, "/rotor", "gamut_kind", "frames", "X2"},
      {&path, "/rotor", "gamut_kind", {}, "X2"},
      {&path, "/rotor", "long_name", "", "X3"},
      {&path, "/blade", "gamut_frame", "nowhere", "X3"},
      {&path, "/blade", "gamut_frame", "", "X2"},
      {&path, "/blade", "gamut_frame", {}, "X2"},
      {&path, "/blade", "gamut_coordinates", {}, "X2"},
      {&path, "/blade", "gamut_coordinates", "", "X2"},
      {&path, "/blade", "gamut_coordinates", "x/y", "X5"},
      {&path, "/blade", "gamut_coordinates", "x/z/y", "X2"},
      {&path, "/blade", "gamut_coordinates", "x/y/z/", "X2"},
      {&path, "/gamut_points_blade", "gamut_frame", "rotor", "X2"},
      {&path, "/w_r", "gamut_frame", "nowhere", "X3"},
      {&path, "/w_r", "gamut_frame", "", "X2"},
      {&path, "/w_r", "gamut_frame", {}, "X3"},   // no coordinate of the blade
      {&path, "/w_r", "gamut_component", "x", "X2"},
      {&path, "/w_r", "gamut_component", "y", "X3"},
      {&path, "/w_r", "gamut_component", "--r", "X2"},
      {&path, "/w_r", "gamut_component", {}, "X2"},
      {&path, "/w_r", "gamut_vector", "", "X2"},
      {&path, "/w_r", "gamut_vector", "blade", "X3"},
      {&path, "/w_r", "gamut_reference_value_area", "nothing", "X3"},
      {&path, "/w_r", "gamut_reference_value_area", "rotor_y_x", "X3"},   // not of all of w
      {&path, "/rotor_y_x", "gamut_vector", {}, "X3"},
      {&path, "/rotor_y_x", "gamut_component", "-x", "X3"},
      {&path, "/rotor_y_x", "gamut_component", "theta", "X3"},
      {&path, "/rotor_y_x", "units", "m", "X9"},
      {&path, "/row", "gamut_frame", "rotor", "X2"},
      {&path, "/", "gamut_frame", "rotor", "X2"},
      {&other, "/normal_force", "gamut_reference_value_area", "nothing", "X3"},
      {&other, "/normal_force", "gamut_reference_value_area", "", "X2"},
      {&other, "/normal_force", "gamut_reference_value_area", "normal_force", "X3"},
      {&other, "/normal_force", "gamut_reference_value_", "sref", "X3"},
      {&other, "/normal_force", "gamut_reference_value", "sref", "X2"},
      {&other, "/normal_force", "gamut_reference_value_row", "sref", "X3"},
      {&other, "/normal_force", "gamut_reference_value_Area", "sref", "X3"},
      {&other, "/sref", "gamut_reference_value_dynamic_pressure", "q", "X3"},
      {&other, "/sref", "gamut_frame", "model", "X2"},
      {&other, "/sref", "gamut_vector", "a", "X2"},
      {&other, "/model", "gamut_reference_value_area", "sref", "X2"},
      {&other, "/balance_center_x", "gamut_frame", {}, "X2"},
  };
  for (const Case& c : cases) {
    const auto got = read_steps(changed(*c.from, [&](hid_t f) {
      return c.value ? text_attr(f, c.object, c.name, *c.value) : no_attr(f, c.object, c.name);
    }));
    // Every declaration is decided as the file is opened.
    ++g_checks;
    if (got.first == c.rule) continue;
    ++g_failures;
    std::fprintf(stderr, "%s %s = %s gave %s, not %s: %s\n", c.object, c.name,
                 c.value.value_or("(none)").c_str(), got.first.c_str(), c.rule, g_said.c_str());
  }
  // Attributes that are no text, and a frame that is no scalar int32.
  CHECK(read_steps(changed(path, [](hid_t f) {
          const hid_t space = H5Screate(H5S_SCALAR);
          const int64_t one = 1;
          H5Adelete_by_name(f, "/rotor", "gamut_parent", H5P_DEFAULT);
          const hid_t a = H5Acreate_by_name(f, "/rotor", "gamut_parent", H5T_STD_I64LE, space, H5P_DEFAULT,
                                            H5P_DEFAULT, H5P_DEFAULT);
          const bool ok = a >= 0 && H5Awrite(a, H5T_NATIVE_INT64, &one) >= 0;
          H5Aclose(a);
          H5Sclose(space);
          return ok;
        })).first == "X4");
  const auto replaced = [&](hid_t type, H5S_class_t form) {
    return read_steps(changed(path, [&](hid_t f) {
             H5Ldelete(f, "/casing", H5P_DEFAULT);
             const hsize_t two = 2;
             const hid_t space = form == H5S_SIMPLE ? H5Screate_simple(1, &two, nullptr) : H5Screate(form);
             const hid_t dcpl = H5Pcreate(H5P_DATASET_CREATE);
             if (form == H5S_SCALAR) H5Pset_layout(dcpl, H5D_COMPACT);
             const int32_t fill = -2147483647;
             if (H5Tequal(type, H5T_STD_I32LE) > 0) H5Pset_fill_value(dcpl, H5T_NATIVE_INT32, &fill);
             H5Pset_attr_phase_change(dcpl, 0, 0);
             H5Pset_attr_phase_change(dcpl, 64, 0);
             const hid_t d = H5Dcreate2(f, "/casing", type, space, H5P_DEFAULT, dcpl, H5P_DEFAULT);
             const bool ok = d >= 0 && text_attr(f, "/casing", "gamut_kind", "frame") &&
                             text_attr(f, "/casing", "gamut_cylindrical_axis", "x");
             if (d >= 0) H5Dclose(d);
             H5Pclose(dcpl);
             H5Sclose(space);
             return ok;
           })).first;
  };
  // Its value is never read: one that was not written is as good as another.
  CHECK(replaced(H5T_STD_I32LE, H5S_SCALAR) == "ok");
  CHECK(replaced(H5T_IEEE_F64LE, H5S_SCALAR) == "X4");
  CHECK(replaced(H5T_STD_I64LE, H5S_SCALAR) == "X4");
  CHECK(replaced(H5T_STD_I32LE, H5S_SIMPLE) == "X5");
  CHECK(replaced(H5T_STD_I32LE, H5S_NULL) == "X5");

  // Stored as a constant is.
  const gamut_core::internal::File f = gamut_core::internal::File::open_read(path);
  const auto info = f.dataset_info("/rotor");
  CHECK(info.shape.empty() && !info.is_scale && f.attributes("/rotor", "gamut_origin").size() == 1 &&
        f.attributes("/casing").size() == 3);   // kind, cylindrical axis and place
}

// Numbers are decided by validating and by whatever writes, not by opening.
void test_steps() {
  const std::string path = file("to_damage.gamut");
  const auto poked = [&](const char* dataset, double value) {
    return changed(path, [&](hid_t f) {
      const hid_t d = H5Dopen2(f, dataset, H5P_DEFAULT);
      const hid_t space = H5Dget_space(d);
      hsize_t n = 1;
      for (hsize_t dims[3] = {1, 1, 1}, k = 0; k == 0; ++k) {
        H5Sget_simple_extent_dims(space, dims, nullptr);
        n = dims[0] * dims[1] * dims[2];
      }
      std::vector<double> all(n);
      H5Dread(d, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, all.data());
      all[1] = value;
      const bool ok = H5Dwrite(d, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, all.data()) >= 0;
      H5Sclose(space);
      H5Dclose(d);
      return ok;
    });
  };
  const std::string turned = poked("/rotor_y_y", -0.6967);
  gx::Study s = gx::open(turned);
  CHECK(s.typed_values<double>("rotor_y_y").values[1] == -0.6967 && s.frame("rotor").parent == "casing");
  CHECK(s.typed_values<double>("w_x").values.size() == 6);
  CHECK(outcome([&] { s.create(file("turned.gamut")); }) == "X7" && said("rotor") && said("row ID 11"));
  // Once that is known, the frame and what is in it are refused, and nothing else is.
  CHECK(outcome([&] { s.validate(); }) == "X7");
  CHECK(outcome([&] { s.frame("rotor"); }) == "X7");
  CHECK(outcome([&] { s.typed_values<double>("w_x"); }) == "X7");
  CHECK(outcome([&] { s.support("blade"); }) == "X7");
  CHECK(outcome([&] { s.frame("casing"); }) == "ok" && s.typed_values<double>("rotor_z_z").values.size() == 2);
  gx::Options whole;
  whole.check = "all";
  CHECK(outcome([&] { gx::open(turned, whole); }) == "X7");
  gx::Study more = blade();
  CHECK(outcome([&] { gx::open(turned).create_revision(more, 2, file("from_turned.gamut")); }) == "X7");
  CHECK(outcome([&] { gx::repack(turned, file("turned_repacked.gamut")); }) == "X7");

  // A radius below 0 where the points are read, not before.
  gx::Study r = with_rows(1);
  r.add_frame(frame("d", "", "", "", "", "", "x"));
  add_mesh(r, "wall", {0, 1, 1, 1, 1, 2}, "d", {"r", "x"});
  add_field(r, "p", "Pa", "wall", 1);
  const std::string round = written(r, "round.gamut");
  const std::string negative = changed(round, [](hid_t f) {
    const hid_t d = H5Dopen2(f, "/gamut_points_wall", H5P_DEFAULT);
    const double points[6] = {-5, 1, 1, -1, 1, 2};
    const bool ok = H5Dwrite(d, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, points) >= 0;
    H5Dclose(d);
    return ok;
  });
  const gx::Study n = gx::open(negative);
  CHECK(n.support_frame("wall")->coordinates == (Names{"r", "x"}));
  CHECK(outcome([&] { n.support("wall"); }) == "X7");
  CHECK(read_steps(negative).second == "X7");
  // Position fields as they are read.
  const std::string shape = changed(file("positions.gamut"), [](hid_t f) {
    const hid_t d = H5Dopen2(f, "/at_r", H5P_DEFAULT);
    const float v[2] = {1, -1};
    const bool ok = H5Dwrite(d, H5T_NATIVE_FLOAT, H5S_ALL, H5S_ALL, H5P_DEFAULT, v) >= 0;
    H5Dclose(d);
    return ok;
  });
  const gx::Study p = gx::open(shape);
  CHECK(outcome([&] { p.typed_values<double>("at_x"); }) == "ok");
  CHECK(outcome([&] { p.typed_values<float>("at_r"); }) == "X7");
  CHECK(read_steps(shape).second == "X7");
}

// Two studies are the same only when all that is said of frames is.
void test_equality() {
  const ex::Study a = ex::read_study(file("to_damage.gamut"));
  const auto differs = [&](const std::function<void(ex::Study&)>& change) {
    ex::Study b = a;
    change(b);
    return !ex::same_study(a, b);
  };
  CHECK(!differs([](ex::Study&) {}));
  const std::size_t rotor = a.frames[0].name == "rotor" ? 0 : 1;
  CHECK(differs([&](ex::Study& s) { s.frames[rotor].parent.clear(); }));
  CHECK(differs([&](ex::Study& s) { s.frames[rotor].origin.clear(); }));
  CHECK(differs([&](ex::Study& s) { s.frames[rotor].axes[2].clear(); }));
  CHECK(differs([&](ex::Study& s) { s.frames[rotor].cylindrical_axis = "y"; }));
  CHECK(differs([&](ex::Study& s) { s.frames[rotor].shown.description = "turns"; }));
  CHECK(differs([&](ex::Study& s) { s.frames.pop_back(); }));
  CHECK(differs([&](ex::Study& s) { s.supports[0].frame = "casing"; }));
  CHECK(differs([&](ex::Study& s) { s.supports[0].directions[0] = "y"; }));
  CHECK(differs([&](ex::Study& s) { s.quantities[0].component.frame = "other"; }));
  CHECK(differs([&](ex::Study& s) { s.quantities[0].reference_values = {{"area", "k"}}; }));
}

// A frame in an unmarked file is content that 3.0 does not define.
void test_unmarked() {
  gx::Study s = with_rows(1);
  add_mesh(s, "wall", {0, 0, 0, 1, 0, 0, 0, 1, 0});
  add_field(s, "u", "m/s", "wall", 1);
  s.set_component("u", gx::Component{"velocity", "x"});
  s.add_constant<double>("k", "1", 1);
  written(s, "marked.gamut");
  gx::Options old;
  old.for_reader = "3.0";
  const std::string path = file("unmarked.gamut");
  gx::repack(file("marked.gamut"), path, {}, old);
  const auto with = [&](const char* object, const char* name, const char* value) {
    return read_steps(changed(path, [&](hid_t f) { return text_attr(f, object, name, value); })).first;
  };
  CHECK(with("/u", "gamut_frame", "b") == "X2" && with("/wall", "gamut_frame", "b") == "X2");
  CHECK(with("/wall", "gamut_coordinates", "x/y/z") == "X2");
  CHECK(with("/k", "gamut_reference_value_area", "k") == "X2" && with("/k", "gamut_component", "x") == "X2");
  CHECK(with("/k", "gamut_kind", "frame") == "X2");
}

// What a file for 3.0 keeps, and what the call says that it leaves out.
void test_for_3_0() {
  gx::Study s = with_rows(1);
  s.add_frame(frame("body"));
  s.add_frame(frame("wind", "body", "", "", "", "", "x"));
  add_mesh(s, "plain", {0, 0, 0, 1, 0, 0, 0, 1, 0});
  add_mesh(s, "skin", {0, 0, 0, 1, 0, 0, 0, 1, 0}, "body");
  add_mesh(s, "section", {0, 0, 1, 0, 0, 1}, "body", {"x", "z"});
  s.add_constant<double>("sref", "m2", 1);
  const auto field = [&](const std::string& name, const std::string& on, const std::string& along,
                         const std::optional<std::string>& in, const std::optional<std::string>& of) {
    add_field(s, name, "m/s", on, 1);
    s.set_frame_component(name, gx::FrameComponent{along, in, of});
  };
  field("kept_1", "plain", "x", {}, "a");
  field("kept_2", "skin", "y", {}, "b");
  field("kept_3", "skin", "z", "body", "c");
  field("gone_1", "skin", "-x", "body", "c");       // against the coordinate
  field("gone_2", "skin", "x", "wind", "d");        // of another frame
  field("gone_3", "plain", "x", "body", "e");       // of a mesh in none
  field("gone_4", "section", "z", {}, "f");         // by the second coordinate
  field("gone_5", "section", "x", {}, "f");
  field("gone_6", "skin", "x", "body", {});         // of no vector
  add_vector(s, "force", "N", "body", {{1, 2, 3}});
  s.set_reference_values("force", {{"area", "sref"}});
  written(s, "for_3_1.gamut");
  gx::Options old;
  old.for_reader = "3.0";
  const std::string path = file("for_3_0.gamut");
  g_told.clear();
  gx::repack(file("for_3_1.gamut"), path, {}, old);
  CHECK(told("the frames \"body\", \"wind\"") && told("reference values of \"force_x\", \"force_y\", \"force_z\""));
  CHECK(told("\"skin\", \"section\""));
  CHECK(told("plain quantities: \"gone_1\", \"gone_2\", \"gone_3\", \"gone_4\", \"gone_5\", \"gone_6\", \"force_x\""));
  CHECK(g_told.find("kept") == std::string::npos);
  const gx::Study read = gx::open(path);
  CHECK(read.text("format_version") == "3.0" && read.names(GAMUT_EXCHANGE_FRAMES).empty());
  for (const auto& [name, axis] : Values{{"kept_1", "x"}, {"kept_2", "y"}, {"kept_3", "z"}}) {
    CHECK(read.component(name) && read.component(name)->axis == axis);
  }
  for (const std::string& name : read.names(GAMUT_EXCHANGE_QUANTITIES)) {
    if (name.substr(0, 4) != "kept") CHECK(!read.component(name));
    CHECK(read.reference_values(name).empty());
  }
  CHECK(read.typed_values<double>("force_z").values[0] == 3);
  CHECK(!s.names(GAMUT_EXCHANGE_FRAMES).empty());
  // What says nothing of frames leaves nothing out.
  gx::Study without = with_rows(1);
  add_mesh(without, "plain", {0, 0, 0, 1, 0, 0, 0, 1, 0});
  g_told.clear();
  written(without, "without.gamut");
  gx::repack(file("without.gamut"), file("nothing_out.gamut"), {}, old);
  CHECK(g_told.find("the frames") == std::string::npos && g_told.find("which frame") == std::string::npos);
  // Nothing drops them unseen: a study held to 3.0 is refused as such.
  ex::Study held = ex::read_study(file("for_3_1.gamut"));
  held.version = ex::Version::V3_0;
  held.metadata = ex::Metadata();
  CHECK(outcome([&] { ex::check_unmarked(held); }) == "X2" && said("no frames"));
  // Written by itself again, a repacked file says the same.
  gx::repack(file("for_3_1.gamut"), file("again.gamut"));
  CHECK(dump(gx::open(file("again.gamut"))) == dump(s));
}

// Another program saved the file: chunks, older structures and text of any
// length, and a frame whose number it never wrote.
void test_foreign() {
  const std::string path = file("foreign.gamut");
  {
    const hid_t in = H5Fopen(file("wind.gamut").c_str(), H5F_ACC_RDONLY, H5P_DEFAULT);
    const hid_t out = H5Fcreate(path.c_str(), H5F_ACC_EXCL, H5P_DEFAULT, H5P_DEFAULT);
    const hid_t root = H5Oopen(in, "/", H5P_DEFAULT);
    H5Oclose(root);
    H5G_info_t info;
    H5Gget_info(in, &info);
    bool ok = in >= 0 && out >= 0;
    for (hsize_t k = 0; k < info.nlinks; ++k) {
      char name[256];
      H5Lget_name_by_idx(in, ".", H5_INDEX_NAME, H5_ITER_INC, k, name, sizeof name, H5P_DEFAULT);
      ok = ok && H5Ocopy(in, name, out, name, H5P_DEFAULT, H5P_DEFAULT) >= 0;
    }
    // Its axes are attached to the scales of the file it came from, so of a study
    // with rows nothing but the frames would pass. Leave the rest out.
    for (const char* name : {"alpha", "cl", "drag_direction_x", "drag_direction_y", "drag_direction_z",
                             "lift_direction_x", "lift_direction_y", "lift_direction_z"}) {
      H5Ldelete(out, name, H5P_DEFAULT);
    }
    H5Ldelete(out, "wind", H5P_DEFAULT);
    const hid_t space = H5Screate(H5S_SCALAR);
    const hid_t d = H5Dcreate2(out, "wind", H5T_STD_I32LE, space, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    const hid_t type = H5Tcopy(H5T_C_S1);
    H5Tset_size(type, H5T_VARIABLE);
    H5Tset_cset(type, H5T_CSET_UTF8);
    for (const auto& [key, value] : Values{{"gamut_kind", "frame"}, {"gamut_parent", "body"},
                                           {"gamut_x_axis", "gamut_same"}}) {
      const hid_t a = H5Acreate2(d, key.c_str(), type, space, H5P_DEFAULT, H5P_DEFAULT);
      const char* text = value.c_str();
      ok = ok && H5Awrite(a, type, &text) >= 0;
      H5Aclose(a);
    }
    H5Tclose(type);
    H5Dclose(d);
    H5Sclose(space);
    ok = ok && text_attr(out, "/", "format", "gamut/2") &&
         text_attr(out, "/", "NEEDS_GAMUT_3.1_OR_LATER", "for a test");
    CHECK(ok);
    H5Fclose(out);
    H5Fclose(in);
  }
  CHECK(outcome([&] { gx::open(path); }) != "ok");
  CHECK(outcome([&] { gx::repack(path, file("adopted.gamut"), {"sref"}); }) == "ok");
  const gx::Study read = gx::open(file("adopted.gamut"));
  CHECK(read.frame("wind").parent == "body" && read.frame("wind").x_axis == gx::kSame && !read.frame("wind").origin);
}

// --- joining ----------------------------------------------------------------------

// A study of the rows `ids`, with what `fill` puts into it.
gx::Study batch(const std::vector<int64_t>& ids, const std::function<void(gx::Study&)>& fill) {
  gx::Study s;
  s.set_rows(ids);
  fill(s);
  return s;
}

void test_revision() {
  gx::Study base = wind(2);
  const auto more = [](const std::function<void(gx::Study&)>& last = {}, const std::string& z = "lift_direction",
                       const std::string& cl_along = "z", bool made = true) {
    return batch({20, 21}, [&](gx::Study& s) {
      add_body(s);
      s.add_frame(frame("wind", "body", "gamut_same", "drag_direction", "", z));
      add_scalar(s, "alpha", "rad", {0, 0});
      s.declare_input("alpha", "design");
      add_vector(s, "drag_direction", "1", "body", {{1, 0, 0}, {0, 0, -1}});
      add_vector(s, "lift_direction", "1", "body", {{0, 0, 1}, {1, 0, 0}});
      add_scalar(s, "cl", "1", {1, 2});
      if (!cl_along.empty()) s.set_frame_component("cl", gx::FrameComponent{cl_along, "wind", {}});
      s.add_constant<double>("sref", "m2", 12.5);
      if (made) s.set_reference_values("cl", {{"area", "sref"}});
      if (last) last(s);
    });
  };
  const auto joined = [&](const gx::Study& with, const std::string& name) {
    return outcome([&] { base.create_revision(with, 2, file(name)); });
  };
  CHECK(joined(more(), "revision.gamut") == "ok");
  {
    gx::Study read = gx::open(file("revision.gamut"));
    read.validate();
    CHECK(dump(read) == dump(base));
    CHECK(read.typed_values<double>("lift_direction_x").values.size() == 4);
  }
  CHECK(joined(more({}, ""), "r1.gamut") == "R3" && said("its z axis") && said("not stated") && said("write it again"));
  CHECK(joined(more({}, "lift_direction", "x"), "r2.gamut") == "R3" && said("along x of the frame"));
  CHECK(joined(more({}, "lift_direction", ""), "r3.gamut") == "R3" && said("no direction"));
  CHECK(joined(more({}, "lift_direction", "z", false), "r4.gamut") == "R3" && said("area \"sref\"") && said("none"));
  CHECK(joined(more([](gx::Study& s) { s.add_frame(frame("extra")); }), "r5.gamut") == "R3" && said("not of the base"));
  CHECK(joined(more([](gx::Study& s) { s.set_description("body", "z down"); }), "r6.gamut") == "R3" && said("its description") && said("z down"));
  CHECK(joined(more([](gx::Study& s) { s.set_description("body", std::nullopt); }), "r7.gamut") == "R3" && said("not stated"));
  // A study without frames takes runs without frames, and none that have them.
  gx::Study old = with_rows(1);
  add_scalar(old, "cl", "1", {1});
  const auto plain = [](const std::function<void(gx::Study&)>& last) {
    return batch({30}, [&](gx::Study& s) {
      add_scalar(s, "cl", "1", {1});
      last(s);
    });
  };
  gx::Remarks remarks;
  gx::Options options;
  const auto further = plain([](gx::Study&) {});
  CHECK(outcome([&] { old.create_revision(further, 2, file("old.gamut"), options, &remarks); }) == "ok");
  CHECK(remarks.lines().size() == 1 && remarks.lines().front().find("neither file describes") != std::string::npos);
  options.strict = true;
  CHECK(outcome([&] { old.create_revision(further, 2, file("strict.gamut"), options, &remarks); }) == "R7");
  CHECK(remarks.lines().empty());
  CHECK(outcome([&] { old.create_revision(plain([](gx::Study& s) { s.add_frame(frame("b")); }), 2, file("o1.gamut")); }) == "R3");
  // The frame of a mesh.
  const auto meshed = [](int64_t id, const std::string& in, const Names& c) {
    return batch({id}, [&](gx::Study& s) {
      s.add_frame(frame("b"));
      s.add_frame(frame("c"));
      add_mesh(s, "section", {0, 0, 1, 0, 0, 1}, in, c);
      add_field(s, "p", "Pa", "section", 1);
    });
  };
  const gx::Study first = meshed(1, "b", {"x", "z"});
  const auto next = [&](const gx::Study& with) { return outcome([&] { first.create_revision(with, 2, file("mesh_" + std::to_string(++g_checks) + ".gamut")); }); };
  CHECK(next(meshed(2, "b", {"x", "z"})) == "ok");
  CHECK(next(meshed(2, "c", {"x", "z"})) == "R3" && said("its frame"));
  CHECK(next(meshed(2, "b", {"x", "y"})) == "R3" && said("coordinates") && said("x/z"));
  CHECK(next(meshed(2, "", {})) == "R3" && said("not stated"));
}

// --- late results --------------------------------------------------------------------

// A results file for the rows 10 and 11 of `base`, made by `fill`.
gx::Study late(const std::function<void(gx::Study&)>& fill) {
  return batch({10, 11}, fill);
}

void test_results() {
  const gx::Study base = wind(2);
  const auto add = [&](const gx::Study& to, const gx::Study& results, int missing = 0) {
    const std::string path = file("results_" + std::to_string(++g_checks) + ".gamut");
    g_told.clear();
    const std::string got = outcome([&] {
      gamut_error e{};
      if (gamut_exchange_add_results(to.handle(), results.handle(), 2, path.c_str(), 1, missing, nullptr, nullptr, 0,
                                     nullptr, nullptr, nullptr, nullptr, nullptr, &e) != 0) {
        throw gamut::Error(e);
      }
    });
    if (got == "ok") {
      gx::Study read = gx::open(path);
      read.validate();
    }
    return std::make_pair(got, path);
  };
  // A late coefficient states the whole frame, with the axes of its rows, and brings
  // its reference values with a constant that the base lacks.
  const auto whole = [&](gx::Study& s, bool axes = true) {
    add_body(s);
    s.add_frame(frame("wind", "body", "gamut_same", "drag_direction", "", "lift_direction"));
    Rows drag, lift;
    for (const double a : {0.0, 0.05}) {
      drag.push_back({std::cos(a), 0, std::sin(a)});
      lift.push_back({-std::sin(a), 0, std::cos(a)});
    }
    if (!axes) lift = Rows(2, {kNan, kNan, kNan});
    add_vector(s, "drag_direction", "1", "body", drag);
    add_vector(s, "lift_direction", "1", "body", lift);
  };
  const auto coefficient = [&](const std::string& frame_of, const std::function<void(gx::Study&)>& last = {}, bool axes = true) {
    return late([&](gx::Study& s) {
      whole(s, axes);
      s.add_constant<double>("cref", "m", 0.2);
      add_scalar(s, "cm", "1", {1, 2});
      s.set_frame_component("cm", gx::FrameComponent{"y", frame_of, {}});
      s.set_reference_values("cm", {{"length", "cref"}});
      if (last) last(s);
    });
  };
  {
    const auto [got, path] = add(base, coefficient("wind"));
    CHECK(got == "ok");
    const gx::Study read = gx::open(path);
    CHECK(read.frame("wind").x_axis == "drag_direction" && read.frame_component("cm")->frame == "wind");
    CHECK(read.reference_values("cm").at("length") == "cref" && read.constant<double>("cref") == 0.2);
  }
  CHECK(add(base, coefficient("wind", {}, false)).first == "R5" && said("lift_direction") && said("depends on"));
  // A constant that nothing new names is still none that results bring.
  CHECK(add(base, coefficient("wind", [](gx::Study& s) { s.add_constant<double>("bref", "m", 1); })).first == "R5" &&
        said("bref"));
  // One that a new constant was made with comes with it.
  CHECK(add(base, coefficient("wind", [](gx::Study& s) {
          s.add_constant<double>("scale", "1", 1);
          s.set_reference_values("cref", {{"own_scale", "scale"}});
        })).first == "ok");
  // What the results alone say of the frame, or say otherwise.
  const auto states = [&](const gx::Frame& f, const std::function<void(gx::Study&)>& vectors) {
    return add(base, late([&](gx::Study& s) {
             if (f.name != "body") add_body(s);
             s.add_frame(f);
             vectors(s);
             add_scalar(s, "cm", "1", {1, 2});
           })).first;
  };
  const auto none = [](gx::Study&) {};
  CHECK(states(frame("wind", "body", "gamut_same", "", "", ""), none) == "R3" && said("its x axis") && said("not stated in the results"));
  CHECK(states(frame("wind"), none) == "R3" && said("its parent"));
  CHECK(states(frame("wind", "body", "gamut_same", "drag_direction", "", "lift_direction", "x"), [&](gx::Study& s) {
          add_vector(s, "drag_direction", "1", "body", {{1, 0, 0}, {1, 0, 0}});
          add_vector(s, "lift_direction", "1", "body", {{0, 0, 1}, {0, 0, 1}});
        }) == "R3" && said("cylindrical axis"));
  CHECK(states(frame("wind", "body", "gamut_same", "gamut_same", "", ""), none) == "R3" && said("drag_direction"));
  CHECK(states(frame("body"), none) == "R3" && said("its description"));
  // Late quantities with frames of the base's own: the same or refused.
  const auto cl = [&](const std::optional<gx::FrameComponent>& along) {
    return add(base, late([&](gx::Study& s) {
             whole(s);
             add_scalar(s, "cl", "1", {0.4, 0.45});
             s.set_frame_component("cl", along);
             add_scalar(s, "cm", "1", {1, 2});
           })).first;
  };
  CHECK(cl({}) == "R3" && said("the results"));
  CHECK(cl(gx::FrameComponent{"x", "wind", {}}) == "R3");
  CHECK(cl(gx::FrameComponent{"z", "wind", {}}) == "R3" && said("reference values"));

  // A trajectory that arrives late: a new frame in one of the base, with its
  // vectors, constants and mesh.
  const auto trajectory = [&](const V3& down, int64_t n) {
    std::vector<int64_t> ids = {10, 11};
    ids.resize(static_cast<std::size_t>(n));
    return batch(ids, [&](gx::Study& s) {
      add_body(s);
      s.add_frame(frame("store", "body", "store_position", "store_x", "", "store_down"));
      Rows at = {{1, 2, 3}, {1, 2, 2}}, x = {{1, 0, 0}, {0, 1, 0}};
      at.resize(ids.size());
      x.resize(ids.size());
      add_vector(s, "store_position", "m", "body", at);
      add_vector(s, "store_x", "1", "body", x);
      add_fixed(s, "store_down", "1", "body", down);
      add_mesh(s, "store_skin", {0, 0, 0, 1, 0, 0, 0, 1, 0}, "store");
      add_field(s, "store_p", "Pa", "store_skin", ids.size());
    });
  };
  {
    const auto [got, path] = add(base, trajectory({0, 0, -1}, 2));
    CHECK(got == "ok");
    const gx::Study read = gx::open(path);
    CHECK(read.frame("store").parent == "body" && read.frame("store").z_axis == "store_down");
    CHECK(read.support_frame("store_skin")->frame == "store");
  }
  CHECK(add(base, trajectory({0, 0, -1}, 1)).first == "R5" && said("missing"));
  CHECK(add(base, trajectory({0, 0, -1}, 1), GAMUT_EXCHANGE_NOT_OBSERVED).first == "ok");
  // A frame alone is no result.
  CHECK(add(base, late([](gx::Study& s) { s.add_frame(frame("new")); })).first == "R5");

  // A vector of which the base says something gets no further component.
  gx::Study partial = with_rows(2);
  partial.add_frame(frame("body"));
  partial.add_frame(frame("f", "body", "at", "", "", ""));
  add_vector(partial, "at", "m", "body", {{1, 2, 0}, {3, 4, 0}}, {"x", "y"});
  add_vector(partial, "free", "m", "body", {{1, 2, 0}, {3, 4, 0}}, {"x", "y"});
  add_fixed(partial, "center", "m", "body", {1, 2, 0}, {"x", "y"});
  add_scalar(partial, "cm", "1", {1, 2});
  partial.set_reference_values("cm", {{"moment_center", "center"}});
  const auto third = [&](const std::string& vector, bool others = false) {
    return add(partial, late([&](gx::Study& s) {
             s.add_frame(frame("body"));
             if (others) add_vector(s, vector, "m", "body", {{1, 2, 0}, {3, 4, 0}}, {"x", "y"});
             add_scalar(s, "late_z", "m", {5, 6});
             s.set_frame_component("late_z", gx::FrameComponent{"z", "body", vector});
           })).first;
  };
  CHECK(third("at") == "R3" && said("frame/f"));
  CHECK(third("free") == "R5" && said("components of one vector") && third("free", true) == "ok");
  CHECK(add(partial, late([&](gx::Study& s) {
          s.add_frame(frame("body"));
          add_fixed(s, "center", "m", "body", {1, 2, 3});
          add_scalar(s, "cn", "1", {1, 2});
          s.set_reference_values("cn", {{"moment_center", "center"}});
        })).first == "R3" && said("quantity/cm"));

  // Half of the axes in each file, right by themselves and wrong together.
  const auto half = [](bool x, bool y) {
    return late([&](gx::Study& s) {
      s.add_frame(frame("body"));
      s.add_frame(frame("w", "body", "", x ? "ex" : "", y ? "ey" : "", ""));
      add_vector(s, "ex", "1", "body", x && !y ? Rows{{1, 0, 0}, {1, 0, 0}} : Rows{{1, 0, 0}, {kNan, kNan, kNan}});
      add_vector(s, "ey", "1", "body", {{0, 1, 0}, {1, 0, 0}});
    });
  };
  CHECK(add(half(true, true), half(true, false)).first == "R3" && said("its y axis"));

  // Coordinates that only the base names.
  const auto section = [](const std::string& in, const Names& c, const std::string& field, const std::string& along) {
    return late([&](gx::Study& s) {
      if (!in.empty()) s.add_frame(frame(in));
      add_mesh(s, "section", {0, 0, 1, 0, 0, 1}, in, c);
      add_field(s, field, "m/s", "section", 2);
      if (!along.empty()) s.set_component(field, gx::Component{field == "p" ? "" : "u_of_" + field, along});
    });
  };
  const gx::Study xz = section("body", {"x", "z"}, "p", ""), xy = section("body", {"x", "y"}, "p", "");
  CHECK(add(xz, section("", {}, "w", "y")).first == "R3" && said("its frame") && said("write it again"));
  CHECK(add(xz, section("", {}, "w", "")).first == "R3");
  CHECK(add(xz, section("body", {"x", "z"}, "w", "z")).first == "ok");
  // On a mesh that the base lacks there is nothing to compare.
  CHECK(add(base, section("", {}, "w", "y")).first == "ok");
  CHECK(add(base, section("body", {"x", "z"}, "w", "z")).first == "R3" && said("its description"));
  CHECK(add(xy, section("", {}, "w", "y")).first == "R3");
  CHECK(add(section("", {}, "p", ""), section("body", {"x", "z"}, "w", "z")).first == "R3" &&
        said("its frame is not stated in the base"));
  CHECK(add(xz, section("body", {"x", "y"}, "w", "")).first == "R3" && said("coordinates"));
}

// --- models ---------------------------------------------------------------------------

struct Model {
  std::string origin_z = "0.5";   // of the hinge
  std::string wind_z = "lift_direction";
  std::string load_frame = "body";
  Names section = {"x", "z"};
  std::string section_frame = "body";
  Values made = {{"area", "sref"}};
  bool direction_is_result = false;
  std::string body_description;
};

// The layout of a model, or with rows a query of it.
gx::Study declared(const Model& m, std::size_t rows, bool query) {
  gx::Study s;
  std::vector<int64_t> ids;
  for (std::size_t r = 0; r < rows; ++r) ids.push_back(static_cast<int64_t>(r));
  s.set_rows(ids);
  s.add_frame(frame("body"));
  if (!m.body_description.empty()) s.set_description("body", m.body_description);
  s.add_frame(frame("wind", "body", "", "", "", m.wind_z));
  s.add_frame(frame("hinge", "body", "hinge_at", "gamut_same", "", ""));
  add_fixed(s, "hinge_at", "m", "body", {6, 0, std::stod(m.origin_z)});
  s.add_constant<double>("sref", "m2", 2);
  const auto input = [&](const std::string& name) { s.declare_input(name, "condition", -100.0, 100.0); };
  if (!(query && m.direction_is_result)) {
    add_vector(s, "lift_direction", "1", "body", Rows(rows, V3{0, 0, 1}));
    if (!m.direction_is_result) {
      for (const std::string& c : kXyz) input("lift_direction_" + c);
    }
  }
  add_scalar(s, "load", "N", std::vector<double>(rows, 1.0));
  if (!m.load_frame.empty()) s.set_frame_component("load", gx::FrameComponent{"-z", m.load_frame, {}});
  s.set_reference_values("load", m.made);
  input("load");
  s.add_support("section", "m", 2, kSites, {0, 0, 1, 0, 0, 1});
  if (!m.section_frame.empty()) s.set_support_frame("section", gx::SupportFrame{m.section_frame, m.section});
  s.add_typed_quantity<double>("heat", "W/m2", {static_cast<int64_t>(rows), 3}, std::vector<double>(3 * rows, 1.0), {},
                               "section");
  if (query) {
    s.set_text("file_id", "query");
    s.set_revision(1);
    return s;
  }
  add_scalar(s, "cl", "1", std::vector<double>(rows, 1.0));
  s.set_frame_component("cl", gx::FrameComponent{"z", "wind", {}});
  s.set_reference_values("cl", {{"area", "sref"}, {"own_center", "hinge_at"}, {"own_load", "load"}});
  return s;
}

std::string model_file(const Model& m, const std::string& name) {
  gx::Study layout = declared(m, 0, false);
  gx::Operation op;
  op.name = "lift";
  op.type = "example/1";
  op.inputs = {"load", "heat"};
  op.results.emplace_back("cl", "cl");
  for (const std::string& c : kXyz) {
    if (m.direction_is_result) {
      op.results.emplace_back("lift_direction_" + c, c);
    } else {
      op.inputs.push_back("lift_direction_" + c);
    }
  }
  layout.create_contract(name, 1, {op}, file(name));
  return file(name);
}

void test_models() {
  const gx::Contract model = gx::open_contract(model_file({}, "model.gamut"));
  CHECK(model.layout().frame("wind").z_axis == "lift_direction" && model.layout().names(GAMUT_EXCHANGE_FRAMES).size() == 3);
  CHECK(outcome([&] {   // an axis with a value that no axis has
          gx::Study s = with_rows(0);
          s.add_frame(frame("b"));
          add_fixed(s, "down", "1", "b", {0, 0, -2});
          s.add_frame(frame("c", "b", "", "", "", "down"));
        }) == "X7");
  const auto ask = [&](const Model& m, const std::function<void(gx::Study&)>& change = {}, const gx::Options& o = {}) {
    gx::Study query = declared(m, 2, true);
    if (change) change(query);
    return model.prepare_request(query, {1, 0}, "answer", 1, o);
  };
  const auto got = [&](const Model& m, const std::function<void(gx::Study&)>& change = {}, const gx::Options& o = {}) {
    return outcome([&] { ask(m, change, o); });
  };
  const auto remarks = [&](const Model& m, const std::function<void(gx::Study&)>& change = {}) {
    std::string out;
    for (const std::string& r : ask(m, change).remarks()) out += r + "\n";
    return out;
  };
  CHECK(got({}) == "ok" && remarks({}).find("neither the query nor the model says in words") != std::string::npos);
  gx::Options strict, own;
  strict.strict = true;
  own.use_model_constants = true;
  CHECK(got({}, {}, strict) == "P2" && said("body"));
  Model described;
  described.body_description = "x aft, y to starboard, z up, origin at the nose";
  const gx::Contract known = gx::open_contract(model_file(described, "described.gamut"));
  gx::Study aligned = declared(described, 2, true);
  CHECK(known.prepare_request(aligned, {1, 0}, "aligned", 1, strict).remarks().empty());
  // The prediction has the frames and the reference values of the model.
  {
    const gx::Request r = ask({});
    std::vector<gx::Answer> answers = {{"cl", "1", {{GAMUT_EXCHANGE_ROW_DIMENSION, "row", 2}}, {}, std::vector<double>{1, 2}}};
    r.publish({1, 0}, answers, file("prediction.gamut"));
    gx::Study read = gx::open(file("prediction.gamut"));
    read.validate();
    CHECK(read.frame("hinge").origin == "hinge_at" && read.frame_component("cl")->frame == "wind");
    CHECK(read.reference_values("cl").size() == 3 && read.support_frame("section")->coordinates == (Names{"x", "z"}));
    CHECK(dump(r.inputs()).find("load: -z body ?  area=sref") != std::string::npos);
  }
  // Both state it and not the same.
  Model other;
  other.load_frame = "wind";
  CHECK(got(other) == "P2" && said("load"));
  other = {};
  other.load_frame = "";
  CHECK(got(other) == "P2");
  other = {};
  other.section = {"x", "y"};
  CHECK(got(other) == "P2" && said("coordinates"));
  other = {};
  other.section_frame = "wind";
  CHECK(got(other) == "P2" && said("its frame"));
  other = {};
  other.origin_z = "0.25";
  CHECK(got(other) == "P2" && said("hinge") && said("0.25"));
  CHECK(got(other, {}, own) == "P2");   // what is given in that frame would be somewhere else
  other = {};
  other.made = {{"area", "hinge_at_x"}};
  CHECK(got(other) == "P2" && said("\"area\""));
  // What one alone says is told, and refused on request.
  other = {};
  other.wind_z = "";
  CHECK(remarks(other).find("only the model states its z axis") != std::string::npos);
  CHECK(got(other, {}, strict) == "P2");
  other = {};
  other.made = {{"area", "sref"}, {"length", "sref"}};
  CHECK(remarks(other).find("only the query states its reference value \"length\"") != std::string::npos);
  other.made = {};
  CHECK(remarks(other).find("only the model states its reference value \"area\"") != std::string::npos);
  other = {};
  other.section_frame = "";
  CHECK(remarks(other).find("only the model states its frame") != std::string::npos);
  CHECK(remarks({}, [](gx::Study& s) { s.set_description("body", "z down"); }).find("only the query says in words what \"body\" is") != std::string::npos);

  // Components on a mesh whose coordinates one of the two does not name.
  const auto on_section = [](const std::string& name, const Names& c, bool named, const std::string& in,
                             const std::string& along, bool query) {
    gx::Study s;
    s.set_rows(query ? std::vector<int64_t>{0} : std::vector<int64_t>{});
    s.add_frame(frame("body"));
    s.add_support("section", "m", 2, kSites, {0, 0, 1, 0, 0, 1});
    if (named) s.set_support_frame("section", gx::SupportFrame{"body", c});
    const int64_t rows = query ? 1 : 0;
    s.add_typed_quantity<double>("t", "Pa", {rows, 3}, std::vector<double>(query ? 3 : 0, 1.0), {}, "section");
    s.set_frame_component("t", gx::FrameComponent{along, in.empty() ? std::nullopt : std::optional<std::string>(in), "traction"});
    if (query) {
      s.set_text("file_id", "q");
      s.set_revision(1);
      return s;
    }
    s.add_typed_quantity<double>("cd", "1", {0}, {});
    gx::Operation op;
    op.name = "a";
    op.type = "example/1";
    op.inputs = {"t"};
    op.results.emplace_back("cd", "cd");
    s.create_contract(name, 1, {op}, file(name));
    return s;
  };
  int n = 0;
  const auto pair = [&](const gx::Study& query, const Names& c, bool named, const std::string& in, const std::string& along) {
    const std::string name = "section_model_" + std::to_string(++n) + ".gamut";
    on_section(name, c, named, in, along, false);
    const gx::Contract asked = gx::open_contract(file(name));
    return outcome([&] { asked.prepare_request(query, {0}, "out", 1); });
  };
  const Names xz = {"x", "z"}, xy = {"x", "y"};
  CHECK(pair(on_section("", xy, true, "", "y", true), xy, true, "", "y") == "ok");
  CHECK(pair(on_section("", xy, false, "", "y", true), xy, true, "", "y") == "ok");       // same points, only the model names their frame
  CHECK(pair(on_section("", xy, true, "", "y", true), xy, false, "", "y") == "ok");
  CHECK(pair(on_section("", xy, true, "body", "y", true), xy, true, "", "y") == "ok");    // the same, said twice
  CHECK(pair(on_section("", xy, false, "body", "y", true), xy, true, "", "y") == "ok");
  CHECK(pair(on_section("", xz, false, "", "x", true), xz, true, "", "x") == "P2" && said("does not say what they are"));
  CHECK(pair(on_section("", xz, true, "", "x", true), xz, false, "", "x") == "P2");
  CHECK(pair(on_section("", xz, false, "body", "z", true), xz, true, "body", "z") == "ok");
  CHECK(pair(on_section("", xz, false, "body", "z", true), xz, true, "", "z") == "ok");
  CHECK(pair(on_section("", xy, true, "body", "-y", true), xy, true, "", "y") == "P2");
  CHECK(pair(on_section("", xy, false, "body", "y", true), xy, false, "", "y") == "P2" && said("no frame"));

  // An axis that the model computes is known when it has answered.
  Model computes;
  computes.direction_is_result = true;
  computes.made = {{"area", "sref"}, {"own_along", "lift_direction_z"}};   // an input made with a result
  const gx::Contract second = gx::open_contract(model_file(computes, "computes.gamut"));
  Model asks = computes;
  asks.wind_z = "";
  asks.made = {{"area", "sref"}};
  gx::Study query = declared(asks, 2, true);
  const gx::Request r = second.prepare_request(query, {0, 1}, "computed", 1);
  CHECK(!r.inputs().frame("wind").z_axis && r.inputs().frame("wind").parent == "body");
  CHECK(r.inputs().reference_values("load") == (Values{{"area", "sref"}}));
  const auto answer = [&](double z) {
    std::vector<gx::Answer> out;
    for (const auto& [name, v] : std::map<std::string, double>{
             {"cl", 1}, {"lift_direction_x", 0}, {"lift_direction_y", 0}, {"lift_direction_z", z}}) {
      out.push_back({name, "1", {{GAMUT_EXCHANGE_ROW_DIMENSION, "row", 2}}, {}, std::vector<double>{v, v}});
    }
    return out;
  };
  CHECK(outcome([&] { r.publish({0, 1}, answer(3), file("no_direction.gamut")); }) == "X7" && said("wind"));
  r.publish({0, 1}, answer(1), file("computed.gamut"));
  gx::Study read = gx::open(file("computed.gamut"));
  read.validate();
  CHECK(read.frame("wind").z_axis == "lift_direction" && read.reference_values("load") == computes.made);
  // For 3.0 a model and a prediction leave them out too.
  gx::Options old;
  old.for_reader = "3.0";
  gx::repack(file("model.gamut"), file("model_3_0.gamut"), {}, old);
  const gx::Contract without = gx::open_contract(file("model_3_0.gamut"));
  CHECK(without.layout().names(GAMUT_EXCHANGE_FRAMES).empty());
  gx::repack(file("computed.gamut"), file("computed_3_0.gamut"), {}, old);
  CHECK(gx::open(file("computed_3_0.gamut")).names(GAMUT_EXCHANGE_FRAMES).empty());
}

// --- at random --------------------------------------------------------------------------

// Declarations drawn from few names, so that many of them fit: what the
// builder takes and the writer accepts reads back as it was, and nothing else
// is written.
void test_random() {
  std::mt19937 random(20261228);
  const auto any = [&](const Names& of) { return of[std::uniform_int_distribution<std::size_t>(0, of.size() - 1)(random)]; };
  const auto chance = [&](int percent) { return std::uniform_int_distribution<int>(0, 99)(random) < percent; };
  const Names frames = {"a", "b", "c", "d"}, vectors = {"u", "v", "w"};
  const Names axes = {"", "", "", "gamut_same", "gamut_same", "gamut_same", "u"};
  const Names directions = {"x", "y", "z", "-x", "-y", "-z", "r", "theta", "-r"};
  int accepted = 0;
  std::map<std::string, int> refusals;
  for (int k = 0; k < 600; ++k) {
    gx::Study s = with_rows(2);
    s.add_support("m2", "m", 2, kSites, {0, 0, 1, 0, 0, 1});
    s.add_support("m3", "m", 3, kSites, {0, 0, 0, 1, 0, 0, 0, 0, 1});
    int taken = 0;
    const auto attempt = [&](const std::function<void()>& f) {
      const std::string before = dump(s);
      const std::string got = outcome(f);
      if (got == "ok") ++taken;
      else CHECK(dump(s) == before);   // a refusal changes nothing
    };
    for (const std::string& f : frames) {
      if (chance(20)) continue;
      const bool root = chance(60);
      attempt([&] {
        s.add_frame(root ? frame(f, "", "", "", "", "", any({"", "x", "z"}))
                         : frame(f, any(frames), any(axes), any(axes), any(axes), any(axes), any({"", "x"})));
      });
    }
    for (const std::string& v : vectors) {
      const std::string in = any(frames), units = any({"1", "1", "m"});
      const V3 unit = chance(50) ? V3{1, 0, 0} : V3{0, 1, 0};
      const bool constant = chance(50);
      for (std::size_t c = 0; c < 3; ++c) {
        if (chance(3)) continue;
        const std::string name = v + "_" + kXyz[c];
        if (constant) s.add_constant<double>(name, units, unit[c]);
        else add_scalar(s, name, units, {unit[c], unit[c]});
        attempt([&] { s.set_frame_component(name, gx::FrameComponent{kXyz[c], in, v}); });
      }
    }
    for (const std::string& name : {std::string("p"), std::string("q"), std::string("t")}) {
      const std::string on = any({"", "m2", "m3"});
      if (on.empty()) add_scalar(s, name, "Pa", {1, 2});
      else add_field(s, name, "Pa", on, 2);
      attempt([&] {
        s.set_frame_component(name, gx::FrameComponent{any(directions), chance(80) ? std::optional<std::string>(any(frames)) : std::nullopt,
                                                       chance(50) ? std::optional<std::string>(any({"s", "u"})) : std::nullopt});
      });
      attempt([&] { s.set_reference_values(name, {{any({"area", "length"}), any({"u", "v_x", "p", "w", "u_y", "v_z"})}}); });
    }
    attempt([&] { s.set_support_frame("m2", gx::SupportFrame{any(frames), {any({"r", "x"}), any({"y", "z", "r", "x"})}}); });
    attempt([&] { s.set_support_frame("m3", gx::SupportFrame{any(frames), kXyz}); });
    const std::string path = file("random_" + std::to_string(k) + ".gamut");
    const std::string got = outcome([&] { s.create(path); });
    ++refusals[got];
    if (got == "ok") {
      ++accepted;
      CHECK(dump(gx::open(path)) == dump(s));
      CHECK(read_steps(path).second == "ok");
      // A file for 3.0 can be made of all of them.
      gx::Options old;
      old.for_reader = "3.0";
      CHECK(outcome([&] { gx::repack(path, path + ".old", {}, old); }) == "ok");
      // Any one attribute taken away or spelled otherwise is refused, or says
      // something else, and never crashes the reader.
      const std::string object = "/" + any({"a", "b", "c", "d", "u_x", "v_y", "p", "q", "m2", "m3"});
      const std::string key = any({"gamut_parent", "gamut_origin", "gamut_x_axis", "gamut_frame", "gamut_component",
                                   "gamut_vector", "gamut_coordinates", "gamut_cylindrical_axis", "gamut_kind"});
      const hid_t f = H5Fopen(path.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT);
      const bool there = H5Lexists(f, object.c_str(), H5P_DEFAULT) > 0 &&
                         H5Aexists_by_name(f, object.c_str(), key.c_str(), H5P_DEFAULT) > 0;
      H5Fclose(f);
      if (there) {
        const std::string value = any({"", "x", "a", "u", "gamut_same", "r/x", "zz", "-x"});
        const auto steps = read_steps(changed(path, [&](hid_t h) {
          return chance(30) ? no_attr(h, object, key) : text_attr(h, object, key, value);
        }));
        CHECK(steps.first == "ok" || steps.first[0] == 'X');
      }
    } else {
      CHECK(got[0] == 'X' && !std::filesystem::exists(path));
    }
  }
  CHECK(accepted > 40);
  std::printf("random studies: %d written;", accepted);
  for (const auto& [rule, n] : refusals) std::printf(" %s %d", rule.c_str(), n);
  std::printf("\n");
}

// A study built into its file: values that lie there are decided too.
void test_spooled() {
  const std::size_t rows = 200000;   // more than a megabyte of each
  std::vector<int64_t> ids(rows);
  for (std::size_t r = 0; r < rows; ++r) ids[r] = static_cast<int64_t>(r);
  const auto built = [&](double wrong, const std::string& name) {
    return outcome([&] {
      // As the calls that write a column at a time begin one.
      gamut_exchange* begun = nullptr;
      gamut_error e{};
      gamut::detail::check(gamut_exchange_new_at(file(name).c_str(), nullptr, &begun, &e), e);
      gx::Study s(begun);
      s.set_rows(ids);
      s.add_frame(frame("b"));
      s.add_frame(frame("f", "b", "", "e", "", ""));
      Rows axis(rows, V3{0, 0, 1});
      axis[rows - 2][1] = wrong;
      add_vector(s, "e", "1", "b", axis);
      s.create(file(name));
    });
  };
  CHECK(built(0, "large.gamut") == "ok" && read_steps(file("large.gamut")).second == "ok");
  CHECK(built(0.5, "large_wrong.gamut") == "X7" && said("row ID 199998"));
}

}  // namespace

int main() {
  gamut_test::write_for("latest");   // what 3.0 makes of frames is asked for by name
  const gamut_test::ScratchDir dir("exchange_frames");
  g_dir = &dir;
  gamut_set_marking_notice(hear, nullptr);
  H5Eset_auto2(H5E_DEFAULT, nullptr, nullptr);
  const std::pair<const char*, void (*)()> tests[] = {
      {"tunnel", test_tunnel}, {"wind", test_wind}, {"store", test_store}, {"elevator", test_elevator},
      {"blade", test_blade}, {"coordinates", test_coordinates}, {"frame rules", test_frame_rules},
      {"frame vectors", test_frame_vectors}, {"axis numbers", test_axis_numbers},
      {"component rules", test_component_rules}, {"coordinate rules", test_coordinate_rules},
      {"position fields", test_position_fields}, {"reference rules", test_reference_rules},
      {"damaged", test_damaged}, {"steps", test_steps}, {"equality", test_equality}, {"unmarked", test_unmarked}, {"for 3.0", test_for_3_0},
      {"foreign", test_foreign}, {"revision", test_revision}, {"results", test_results}, {"models", test_models},
      {"random", test_random}, {"spooled", test_spooled}};
  for (const auto& [name, run] : tests) {
    try {
      run();
    } catch (const std::exception& e) {
      ++g_failures;
      std::fprintf(stderr, "%s: unexpected exception: %s\n", name, e.what());
    }
  }
  std::printf("exchange_frames_tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
