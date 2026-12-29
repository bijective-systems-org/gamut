// Reading only what you need: rows by condition, nodes by zone.
//
// Runs are chosen by the values of their inputs and nodes by a mesh label.
// Values arrive in the units they were stored in. This program
// writes pressure relative to the free stream, and converts pressure to
// kPa and speed to km/h for display.
// examples/08_selecting_parts.py and the MATLAB and Julia examples are the
// same program and print the same lines.
//
//   c++ -std=c++17 parts.cpp -I<prefix>/include -L<prefix>/lib -lgamut3 -o parts
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include <gamut/study.hpp>

#include "cylinder.hpp"

int main() {
  const Ring g = ring();
  const double r_wall = *std::min_element(g.r.begin(), g.r.end());
  std::vector<std::string> surface;
  for (const double r : g.r) surface.push_back(r == r_wall ? "wall" : "field");
  gamut::Mesh cylinder = g.mesh;
  cylinder.point_data["surface"] = surface;

  auto parts = gamut::create_study("parts.gamut", "gamut/1");
  parts.set("source", "example parts");
  parts.input("gamma", {{"units", "m2 s-1"}, {"role", "condition"}});
  parts.input("speed", {{"units", "m s-1"}, {"role", "condition"}});
  parts.label("status", {{"role", "status"}, {"categories", {"converged", "failed"}}});
  parts.result("p", {{"units", "Pa"}, {"at", "node"}});
  parts.mesh_label("surface", {{"at", "node"}, {"categories", {"field", "wall"}}});
  parts.mesh("mesh", "m");
  for (const double speed : {10.0, 20.0, 40.0}) {
    for (const double gamma : {0.0, 2.0, 4.0}) {
      const double q = 0.5 * 1.225 * speed * speed;  // dynamic pressure, air at sea level
      std::vector<double> p = pressure(g.t, g.r, 1.0, gamma / speed);  // the helper has free stream speed 1
      for (double& v : p) v *= q;                    // relative to the free stream
      parts.add_run({{"gamma", gamma}, {"speed", speed}, {"status", "converged"}, {"p", p}}, cylinder);
    }
  }
  parts.close();

  const auto study = gamut::open_study("parts.gamut");
  const auto speed = study.values("speed"), gamma = study.values("gamma");
  const auto status = study.values<std::string>("status");
  std::vector<int64_t> rows, on_wall;
  for (size_t k = 0; k < speed.size(); ++k)
    if (speed[k] >= 20 && gamma[k] > 1 && status[k] == "converged") rows.push_back(int64_t(k));
  std::printf("chosen: %zu runs\n", rows.size());
  const auto zone = study.values<std::string>("surface");
  for (size_t k = 0; k < zone.size(); ++k)
    if (zone[k] == "wall") on_wall.push_back(int64_t(k));
  const auto p_wall = study.values("p", gamut::rows(rows).nodes(on_wall));  // stored in Pa, shown in kPa
  std::printf("wall pressure: %lld runs x %lld nodes, lowest %.3f kPa\n", (long long)p_wall.shape[0],
              (long long)p_wall.shape[1], *std::min_element(p_wall.begin(), p_wall.end()) / 1000);
  std::printf("speeds in km/h:");
  for (const int64_t row : rows) std::printf(" %.1f", speed[size_t(row)] * 3.6);  // stored in m s-1
  std::printf("\n");
}
