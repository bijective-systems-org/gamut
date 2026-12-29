// What some runs do not have, and why, in gamut/2: three brackets.
//
// The first is welded and has no bolt. The solver gave no stress in one cell
// of the second, and the mesher failed on the third.
// examples/12_missing_values.py and the MATLAB, Julia and Rust examples are
// the same program and print the same lines.
//
//   c++ -std=c++17 missing.cpp -I<prefix>/include -L<prefix>/lib -lgamut3 -o missing
#include <cmath>
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

#include <gamut/study.hpp>

// Stands for the mesher: n square cells in a row.
static gamut::Mesh strip(int64_t n) {
  gamut::Mesh mesh;
  mesh.dimensions = 2;
  for (int64_t y = 0; y < 2; ++y)
    for (int64_t x = 0; x <= n; ++x) mesh.points.insert(mesh.points.end(), {10.0 * double(x), 10.0 * double(y)});
  mesh.cell_offsets = {0};
  for (int64_t k = 0; k < n; ++k) {
    mesh.celltypes.push_back(9);
    mesh.cell_connectivity.insert(mesh.cell_connectivity.end(), {k, k + 1, k + n + 2, k + n + 1});
    mesh.cell_offsets.push_back(4 * k + 4);
  }
  return mesh;
}

int main() {
  auto brackets = gamut::create_study("brackets.gamut", "gamut/2");
  brackets.input("width", {{"units", "mm"}, {"role", "design"}});
  brackets.result("mass", "kg");
  brackets.result("bolt_force", "N");
  brackets.result("stress", {{"units", "MPa"}, {"at", "cell"}});
  brackets.mesh("bracket", {{"units", "mm"}, {"varies", "mesh"}});
  brackets.add_run({{"width", 20.0}, {"mass", 0.11}, {"bolt_force", "not applicable"},
                    {"stress", std::vector<double>{80.0, 95.0}}}, strip(2));
  brackets.add_run({{"width", 30.0}, {"mass", 0.16}, {"bolt_force", 410.0},
                    {"stress", std::vector<double>{61.0, NAN, 70.0}}}, strip(3), {}, {{"stress", "failed"}});
  brackets.add_run({{"width", 40.0}, {"mass", 0.21}, {"bolt_force", "failed"}}, "failed");
  brackets.close();

  const auto study = gamut::open_study("brackets.gamut");
  std::cout << study << "\n";
  const auto width = study.values("width"), force = study.values("bolt_force");
  const auto no_force = study.reasons("bolt_force"), no_mesh = study.reasons("bracket");   // codes, 0 where there is one
  for (int64_t row = 0; row < study.n_rows(); ++row) {
    std::printf("%g mm: bolt force ", width[row]);
    if (no_force[row] != 0) std::printf("%s; ", gamut::reason_word(no_force[row]));
    else std::printf("%g N; ", force[row]);
    if (no_mesh[row] != 0) {
      std::printf("no mesh, %s\n", gamut::reason_word(no_mesh[row]));
      continue;
    }
    double highest = 0;
    for (const double s : study.values("stress", gamut::row(row))) highest = std::fmax(highest, s);   // passes over NaN
    std::printf("highest stress %g MPa\n", highest);
  }

  auto plates = gamut::create_study("plates.gamut", "gamut/2");
  plates.n_rows(3);
  plates.add_quantity("width", {{"units", "mm"}, {"role", "design"}}, std::vector<double>{20.0, 30.0, 40.0});
  plates.add_quantity("hole", "mm", std::vector<double>{NAN, 6.0, 8.0}, "not applicable");   // no role
  plates.add_quantity("mass", {{"units", "kg"}, {"role", "result"}}, std::vector<double>{0.12, 0.17, 0.23});
  plates.close();

  const auto table = gamut::open_study("plates.gamut");
  std::printf("inputs: %s\n", table.names("inputs")[0].c_str());
  std::printf("neither input nor result: %s\n", table.names("other")[0].c_str());
  const auto hole = table.values("hole");
  const auto no_hole = table.reasons("hole");
  std::printf("hole:");
  for (size_t row = 0; row < hole.size(); ++row) {
    if (row > 0) std::printf(",");
    if (no_hole[row] != 0) std::printf(" %s", gamut::reason_word(no_hole[row]));
    else std::printf(" %g mm", hole[row]);
  }
  std::printf("\n");
}
