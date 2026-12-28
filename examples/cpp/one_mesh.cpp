// A sweep on one mesh: eight runs written, a ninth added, then read.
//
// Potential flow past a cylinder at nine values of circulation, on one ring
// of quadrilaterals. The Python, MATLAB and Julia examples of this name are
// the same program and print the same lines.
//
//   c++ -std=c++17 one_mesh.cpp -I<prefix>/include -L<prefix>/lib -lgamut3 -o one_mesh
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include <gamut/study.hpp>

constexpr int n_theta = 48, n_r = 12, n_nodes = n_theta * n_r, n_cells = n_theta * (n_r - 1);
const double pi = std::acos(-1.0);
std::vector<double> t(n_nodes), r(n_nodes);

// Stands for the solver: cp at every node for one value of circulation.
std::vector<double> solve(double gamma) {
  std::vector<double> cp(n_nodes);
  for (int k = 0; k < n_nodes; ++k) {
    const double u_t = -std::sin(t[k]) * (1 + 1 / (r[k] * r[k])) + gamma / (2 * pi * r[k]);
    const double u_r = std::cos(t[k]) * (1 - 1 / (r[k] * r[k]));
    cp[k] = 1 - (u_r * u_r + u_t * u_t);
  }
  return cp;
}

int main() {
  gamut::Mesh ring;
  ring.dimensions = 2;
  for (int k = 0; k < n_nodes; ++k) {               // around each ring first
    t[k] = 2 * pi * (k % n_theta) / n_theta;
    r[k] = std::pow(6.0, double(k / n_theta) / (n_r - 1));
    ring.points.insert(ring.points.end(), {r[k] * std::cos(t[k]), r[k] * std::sin(t[k])});
  }
  ring.cell_offsets.push_back(0);
  for (int c = 0; c < n_cells; ++c) {
    const int64_t a = c, b = c - c % n_theta + (c + 1) % n_theta;
    ring.celltypes.push_back(9);                    // VTK type 9, a quadrilateral
    ring.cell_connectivity.insert(ring.cell_connectivity.end(), {a, b, b + n_theta, a + n_theta});
    ring.cell_offsets.push_back(4 * (c + 1));
  }
  std::vector<std::string> surface(n_nodes, "field");
  std::fill(surface.begin(), surface.begin() + n_theta, "wall");  // the first ring is the wall

  ring.point_data["surface"] = surface;
  auto sweep = gamut::create_study("cylinder.gamut");
  sweep.set("source", "example sweep");
  sweep.input("gamma", {{"units", "m2 s-1"}, {"role", "design"}});
  sweep.result("cp", {{"units", "1"}, {"at", "node"}});
  sweep.mesh_label("surface", {{"at", "node"}, {"categories", {"field", "wall"}}});
  sweep.mesh("mesh", "m");
  for (double gamma = 0.0; gamma < 3.75; gamma += 0.5)
    sweep.add_run({{"gamma", gamma}, {"cp", solve(gamma)}}, ring);
  sweep.close();

  sweep = gamut::add_to_study("cylinder.gamut");
  sweep.add_run({{"gamma", 4.0}, {"cp", solve(4.0)}});
  sweep.close();

  const auto study = gamut::open_study("cylinder.gamut");
  std::printf("%s mesh, %lld runs, %lld nodes\n", gamut::open("cylinder.gamut").type().c_str(),
              (long long)study.n_rows(), (long long)*study.describe("mesh").n_points);
  std::vector<int64_t> on_wall;
  const auto zone = study.values<std::string>("surface");
  for (size_t k = 0; k < zone.size(); ++k)
    if (zone[k] == "wall") on_wall.push_back(int64_t(k));
  const auto block = study.values("cp", gamut::nodes(on_wall));   // runs x wall nodes
  std::printf("lowest cp on the wall, by run:");
  for (int64_t run = 0; run < block.shape[0]; ++run) {
    double lowest = block(run, 0);
    for (int64_t k = 1; k < block.shape[1]; ++k) lowest = std::min(lowest, block(run, k));
    std::printf(" %.2f", lowest);
  }
  std::printf("\n");
  std::printf("cp at the top of the cylinder, run by run:");
  for (const double v : study.values("cp", gamut::node(12))) std::printf(" %.2f", v);   // the top, in every run
  std::printf("\n");
}
