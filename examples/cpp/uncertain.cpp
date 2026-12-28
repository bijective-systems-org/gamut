// Uncertainty and gradients beside the values they describe.
//
// Each run stores a lift coefficient with its standard deviation and two
// quantiles, and its derivative with respect to angle of attack. Each names
// the result it describes, so a reader finds them without naming conventions.
// examples/06_uncertainty_gradients.py and the MATLAB and Julia examples are
// the same program and print the same lines.
//
//   c++ -std=c++17 uncertain.cpp -I<prefix>/include -L<prefix>/lib -lgamut3 -o uncertain
#include <cstdio>
#include <map>
#include <string>

#include <gamut/study.hpp>

int main() {
  auto ensemble = gamut::create_study("uncertain.gamut");
  ensemble.set("source", "example ensemble");
  ensemble.input("alpha", {{"units", "degree"}, {"role", "condition"}});
  ensemble.result("cl", "1");
  ensemble.result("cl_std", {{"units", "1"}, {"of", "cl"}, {"statistic", "std"}});
  ensemble.result("cl_p05", {{"units", "1"}, {"of", "cl"}, {"statistic", "quantile"}, {"q", 0.05}});
  ensemble.result("cl_p95", {{"units", "1"}, {"of", "cl"}, {"statistic", "quantile"}, {"q", 0.95}});
  ensemble.result("dcl_dalpha", {{"units", "degree-1"}, {"of", "cl"}, {"with_respect_to", "alpha"}});
  for (int alpha = 0; alpha <= 8; ++alpha) {
    const double cl = 0.11 * alpha, spread = 0.01 + 0.002 * alpha;
    ensemble.add_run({{"alpha", alpha}, {"cl", cl}, {"cl_std", spread}, {"cl_p05", cl - 1.645 * spread},
                      {"cl_p95", cl + 1.645 * spread}, {"dcl_dalpha", 0.11}});
  }
  ensemble.close();

  const auto study = gamut::open_study("uncertain.gamut");
  std::map<double, std::string> quantiles;
  std::string deviation, derivative;
  for (const std::string& name : study.names("results")) {
    const auto relation = study.describe(name).relation;
    if (!relation || relation->of != "cl") continue;
    if (relation->statistic == "std") deviation = name;
    else if (relation->statistic == "quantile") quantiles[*relation->q] = name;
    else derivative = name;
  }
  const std::string p05 = quantiles.at(0.05), p95 = quantiles.at(0.95);
  std::printf("the std of cl: %s\n", deviation.c_str());
  std::printf("its 0.05 and 0.95 quantiles: %s %s\n", p05.c_str(), p95.c_str());
  std::printf("its derivative with respect to alpha: %s\n", derivative.c_str());
  const int64_t last = study.n_rows() - 1;
  std::printf("90%% band at 8 degrees: %.3f to %.3f\n", study.values(p05, gamut::row(last))[0],
              study.values(p95, gamut::row(last))[0]);
}
