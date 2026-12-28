// Write three runs to first.gamut, print what the file holds, and read one result.
//
//   c++ -std=c++17 sweep.cpp -I<prefix>/include -L<prefix>/lib -lgamut3 -o sweep
#include <cstdio>
#include <iostream>
#include <utility>
#include <vector>

#include <gamut/study.hpp>

int main() {
  const std::vector<std::pair<double, double>> runs = {{0, 0}, {2, 0.22}, {4, 0.44}};  // alpha, cl

  auto sweep = gamut::create_study("first.gamut");
  sweep.set("source", "example sweep");
  sweep.input("alpha", {{"units", "degree"}, {"role", "condition"}});
  sweep.result("cl", "1");
  for (const auto& [alpha, cl] : runs) sweep.add_run({{"alpha", alpha}, {"cl", cl}});
  sweep.close();

  const auto study = gamut::open_study("first.gamut");
  std::cout << study << "\n";
  const auto lift = study.values("cl");

  std::printf("cl:");
  for (const double value : lift) std::printf(" %.2f", value);
  std::printf("\n");
}
