// A study with no mesh: a table of runs, each with its inputs and results.
// A sweep of a wing over Mach number and angle of attack.
// examples/01_run_table.py and the MATLAB and Julia examples are the same
// program and print the same lines.
//
//   c++ -std=c++17 run_table.cpp -I<prefix>/include -L<prefix>/lib -lgamut3 -o run_table
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include <gamut/study.hpp>

int main() {
  auto polar = gamut::create_study("polar.gamut");
  polar.set("source", "example sweep");
  polar.set("title", "Wing A polar");
  polar.input("mach", {{"units", "1"}, {"role", "condition"}});
  polar.input("alpha", {{"units", "degree"}, {"role", "condition"}});
  polar.label("status", {{"role", "status"}, {"categories", {"converged", "failed"}}});
  polar.result("cl", "1");
  polar.result("cd", "1");
  polar.constant("reference_area", 12.5, "m2");
  for (const double mach : {0.6, 0.7, 0.8}) {
    for (int alpha = -2; alpha <= 8; alpha += 2) {
      const double cl = 0.11 * alpha / std::sqrt(1 - mach * mach);  // stand-in for a solver
      const double cd = 0.008 + 0.04 * cl * cl;
      if (mach == 0.8 && alpha == 8)
        polar.add_run({{"mach", mach}, {"alpha", alpha}, {"status", "failed"}, {"cl", "failed"}, {"cd", "failed"}});
      else
        polar.add_run({{"mach", mach}, {"alpha", alpha}, {"status", "converged"}, {"cl", cl}, {"cd", cd}});
    }
  }
  polar.close();

  const auto study = gamut::open_study("polar.gamut");
  std::printf("%lld runs; %s\n", (long long)study.n_rows(), study.describe().title.c_str());
  const auto mach = study.values("mach"), alpha = study.values("alpha");
  std::vector<int64_t> at_07;                                    // the rows at Mach 0.7
  for (size_t row = 0; row < mach.size(); ++row)
    if (mach[row] == 0.7) at_07.push_back(int64_t(row));
  std::printf("lift at Mach 0.7:");
  for (const double v : study.values("cl", gamut::rows(at_07))) std::printf(" %.3f", v);
  std::printf("\n");
  const auto status = study.values<std::string>("status");
  for (size_t row = 0; row < status.size(); ++row)
    if (status[row] == "failed") std::printf("failed: Mach %.1f, alpha %g degree\n", mach[row], alpha[row]);
  std::printf("reference area: %g %s\n", study.values("reference_area")[0],
              study.describe("reference_area").units.c_str());
}
