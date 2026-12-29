// Forces with the direction of each axis, and axes that turn, in gamut/2.
//
// The force of each run is in body axes. A matrix for each run gives the wind
// axes in body axes, and the program turns the forces into lift and drag.
// The last part of examples/11_several_meshes.py and the MATLAB, Julia and
// Rust examples are the same program and print the same lines.
//
//   c++ -std=c++17 forces.cpp -I<prefix>/include -L<prefix>/lib -lgamut3 -o forces
#include <cmath>
#include <cstdio>
#include <iostream>
#include <utility>
#include <vector>

#include <gamut/study.hpp>

int main() {
  auto forces = gamut::create_study("forces.gamut", "gamut/2");
  forces.input("alpha", {{"units", "degree"}, {"role", "condition"},
                         {"description", "Angle of attack, positive nose up"}});
  forces.axis("body", {{"labels", {"x aft", "y starboard", "z up"}}});
  forces.axis("wind", {{"labels", {"x downstream", "y starboard", "z along lift"}}});
  forces.result("force", {{"units", "N"}, {"axes", {"body"}}});
  forces.result("wind_axes", {{"units", "1"}, {"axes", {"wind", "body"}},
                              {"description", "Each wind axis in body axes; wind_axes times force is in wind axes"}});
  for (const auto& [alpha, force] : std::vector<std::pair<double, std::vector<double>>>{
           {0.0, {12.0, 0.0, 300.0}}, {8.0, {-30.0, 0.0, 820.0}}}) {
    const double a = alpha * std::acos(-1.0) / 180, c = std::cos(a), s = std::sin(a);
    const gamut::Array<double> turn{{3, 3}, {c, 0, s,  0, 1, 0,  -s, 0, c}};
    forces.add_run({{"alpha", alpha}, {"force", force}, {"wind_axes", turn}});
  }
  forces.close();

  const auto study = gamut::open_study("forces.gamut");
  std::cout << study << "\n";
  const auto alpha = study.values("alpha");
  for (int64_t row = 0; row < study.n_rows(); ++row) {
    const auto force = study.values("force", gamut::row(row)), turn = study.values("wind_axes", gamut::row(row));
    double wind[3] = {0, 0, 0};
    for (int64_t i = 0; i < 3; ++i)
      for (int64_t k = 0; k < 3; ++k) wind[i] += turn(i, k) * force[size_t(k)];
    std::printf("%g degree: drag %.1f N, lift %.1f N\n", alpha[size_t(row)], wind[0], wind[2]);
  }
}
