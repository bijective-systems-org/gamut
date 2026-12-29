// Runs on different meshes: a refinement study.
//
// The same flow on three meshes of increasing resolution, with the pressure
// stored per cell. examples/04_changing_mesh.py and the MATLAB and Julia
// examples are the same program and print the same lines.
//
//   c++ -std=c++17 refinement.cpp -I<prefix>/include -L<prefix>/lib -lgamut3 -o refinement
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include <gamut/study.hpp>

#include "cylinder.hpp"

int main() {
  auto refinement = gamut::create_study("refinement.gamut");
  refinement.set("source", "example refinement");
  refinement.input("cells_round", {{"units", "1"}, {"role", "condition"}});
  refinement.result("cp_min", "1");
  refinement.result("cp", {{"units", "1"}, {"at", "cell"}});
  refinement.mesh("mesh", {{"units", "m"}, {"varies", "mesh"}});
  for (const int n : {24, 48, 96}) {
    const gamut::Mesh mesh = ring(n, n / 4).mesh;
    std::vector<double> t, r;                       // each cell's center, in polar coordinates
    for (int64_t c = 0; c < mesh.n_cells(); ++c) {
      double x = 0, y = 0;
      for (int64_t k = 4 * c; k < 4 * c + 4; ++k) {  // four nodes per quad
        x += mesh.points[2 * mesh.cell_connectivity[k]] / 4;
        y += mesh.points[2 * mesh.cell_connectivity[k] + 1] / 4;
      }
      t.push_back(std::atan2(y, x));
      r.push_back(std::hypot(x, y));
    }
    const std::vector<double> cp = pressure(t, r);
    refinement.add_run({{"cells_round", n}, {"cp_min", *std::min_element(cp.begin(), cp.end())}, {"cp", cp}}, mesh);
  }
  refinement.close();

  const auto study = gamut::open_study("refinement.gamut");
  const auto rounds = study.values("cells_round");
  for (int64_t row = 0; row < study.n_rows(); ++row) {
    const gamut::Mesh mesh = study.mesh("", gamut::row(row));
    const auto cp = mesh.cell_data.at("cp").as<double>();
    std::printf("%g cells round: %lld nodes, %lld cells, lowest cell cp %.3f\n", rounds[row],
                (long long)mesh.n_points(), (long long)mesh.n_cells(), *std::min_element(cp.begin(), cp.end()));
  }
}
