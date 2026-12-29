// Frames in gamut/2: along which axes a force, a coefficient or a mesh is given.
//
// One force in body axes; a lift coefficient that names its reference area; wind
// axes that turn with the angle of attack; and a store that falls away from an
// aircraft. The numbers stand for those of a solver. examples/13_frames.py is the
// same program in Python.
//
//   c++ -std=c++17 frames.cpp -I<prefix>/include -L<prefix>/lib -lgamut3 -o frames
#include <cmath>
#include <cstdio>
#include <iostream>
#include <vector>

#include <gamut/study.hpp>

using Vector = std::vector<double>;

static double dot(const Vector& a, const Vector& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
// The direction of drag or lift at an angle of attack in degrees, in body axes with x aft and z up.
static Vector drag_axis(double alpha) {
  const double a = alpha * std::acos(-1.0) / 180.0;
  return {std::cos(a), 0.0, std::sin(a)};
}
static Vector lift_axis(double alpha) {
  const double a = alpha * std::acos(-1.0) / 180.0;
  return {-std::sin(a), 0.0, std::cos(a)};
}

static void one_force() {
  auto one = gamut::create_study("one_force.gamut", "gamut/2");
  one.frame("body", "x aft, y to starboard, z up, origin at the nose");
  one.input("alpha", {{"units", "degree"}, {"role", "condition"}});
  one.result("force", {{"units", "N"}, {"vector", {"x", "y", "z"}}, {"frame", "body"}});
  one.add_run({{"alpha", 4.0}, {"force", std::vector<double>{40.0, 0.0, 2800.0}}});
  one.close();

  const auto study = gamut::open_study("one_force.gamut");
  std::cout << study << "\n";
  const auto force = study.values("force");
  std::printf("%g %g %g in %s\n", force(0, 0), force(0, 1), force(0, 2), study.describe("force").frame.c_str());
}

static void coefficient() {
  auto one = gamut::create_study("coefficient.gamut", "gamut/2");
  one.input("alpha", {{"units", "degree"}, {"role", "condition"}});
  one.input("q", {{"units", "Pa"}, {"role", "condition"}});
  one.constant("sref", 12.5, "m2");
  one.result("cl", {{"units", "1"}, {"reference_values", {{"area", "sref"}, {"dynamic_pressure", "q"}}}});
  one.add_run({{"alpha", 4.0}, {"q", 520.0}, {"cl", 0.43}});
  one.close();

  const auto study = gamut::open_study("coefficient.gamut");
  for (const auto& [word, name] : study.describe("cl").reference_values)
    std::printf("%s: %s, %g\n", word.c_str(), name.c_str(), study.values(name)[0]);
}

static void wing() {
  auto wing = gamut::create_study("wing.gamut", "gamut/2");
  wing.frame("body", "x aft, y to starboard, z up, origin at the nose");
  wing.frame("wind", {{"parent", "body"}, {"origin", "same"},
                      {"axes", {{"x", "drag_direction"}, {"z", "lift_direction"}}}});
  wing.input("alpha", {{"units", "degree"}, {"role", "condition"}});
  wing.input("q", {{"units", "Pa"}, {"role", "condition"}});
  wing.constant("sref", 12.5, "m2");
  const gamut::Entry made_with{{"area", "sref"}, {"dynamic_pressure", "q"}};
  wing.result("force", {{"units", "N"}, {"vector", {"x", "y", "z"}}, {"frame", "body"}});
  wing.result("cd", {{"units", "1"}, {"component", "x"}, {"frame", "wind"}, {"reference_values", made_with}});
  wing.result("cl", {{"units", "1"}, {"component", "z"}, {"frame", "wind"}, {"reference_values", made_with}});
  const auto run = [&](double alpha, const Vector& force) {
    const Vector drag = drag_axis(alpha), lift = lift_axis(alpha);
    wing.add_run({{"alpha", alpha}, {"q", 520.0}, {"force", force},
                  {"cd", dot(force, drag) / (520.0 * 12.5)}, {"cl", dot(force, lift) / (520.0 * 12.5)},
                  {"drag_direction", drag}, {"lift_direction", lift}});
  };
  run(0.0, {120.0, 0.0, 900.0});
  run(4.0, {40.0, 0.0, 2800.0});
  wing.close();

  const auto study = gamut::open_study("wing.gamut");
  std::cout << study << "\n";
  const auto made = study.describe("cl").reference_values;
  const auto stored = study.values("cl"), force = study.values("force");
  const auto lift = study.values(study.describe("wind").frame_axes.at("z"));
  const auto area = study.values(made.at("area")), q = study.values(made.at("dynamic_pressure"));
  for (size_t row = 0; row < stored.size(); ++row) {
    double along = 0.0;
    for (size_t k = 0; k < 3; ++k) along += force(row, k) * lift(row, k);
    std::printf("stored %.4f, from force %.4f\n", stored[row], along / (q[row] * area[0]));
  }
}

static void store() {
  gamut::Mesh skin;
  skin.points = {0.0, 0.0, 0.0, 2.0, 0.0, 0.0, 1.0, 0.2, 0.0};
  skin.celltypes = {5};
  skin.cell_offsets = {0, 3};
  skin.cell_connectivity = {0, 1, 2};
  auto falling = gamut::create_study("store.gamut", "gamut/2");
  falling.frame("aircraft", "x aft, y to starboard, z up, origin at the nose");
  falling.frame("store", {{"parent", "aircraft"}, {"origin", "store_position"},
                          {"axes", {{"x", "store_x"}, {"y", "same"}, {"z", "store_z"}}}});
  falling.input("time", {{"units", "s"}, {"role", "time"}});
  falling.mesh("skin", {{"units", "m"}, {"frame", "store"}});
  falling.result("store_position", {{"units", "m"}, {"vector", {"x", "y", "z"}}, {"frame", "aircraft"}});
  falling.result("pressure", {{"units", "Pa"}, {"at", "node"}});
  for (const double time : {0.0, 0.1, 0.2}) {
    const double pitch = 0.3 * time;                                   // radians, nose up
    falling.add_run({{"time", time}, {"store_position", std::vector<double>{5.0, 2.0, -1.0 - 4.9 * time * time}},
                     {"store_x", std::vector<double>{std::cos(pitch), 0.0, -std::sin(pitch)}},
                     {"store_z", std::vector<double>{std::sin(pitch), 0.0, std::cos(pitch)}},
                     {"pressure", std::vector<double>{101.0, 99.0, 98.0}}}, skin);
  }
  falling.close();

  const auto study = gamut::open_study("store.gamut");
  std::cout << study << "\n";
  const auto mesh = study.mesh("skin", gamut::row(2));
  const auto frame = study.describe("store");
  const auto origin = study.values(frame.origin, gamut::row(2));
  const auto x = study.values(frame.frame_axes.at("x"), gamut::row(2));
  const auto z = study.values(frame.frame_axes.at("z"), gamut::row(2));
  const std::vector<double> y{z[1] * x[2] - z[2] * x[1], z[2] * x[0] - z[0] * x[2], z[0] * x[1] - z[1] * x[0]};
  const double* p = &mesh.points[3];                                   // the second point
  std::vector<double> there(3);
  for (size_t k = 0; k < 3; ++k) there[k] = origin[k] + p[0] * x[k] + p[1] * y[k] + p[2] * z[k];
  std::printf("%g %g %g in %s is %.3f %.3f %.3f in %s\n", p[0], p[1], p[2], mesh.frame.c_str(),
              there[0], there[1], there[2], frame.parent.c_str());
}

int main() {
  one_force();
  coefficient();
  wing();
  store();
}
