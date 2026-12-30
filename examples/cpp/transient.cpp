// Transient runs: every saved step is a row.
//
// Two transient runs, each saved at 101 time steps. Time is an input with
// the role time, and a group label says which run each step belongs to.
// examples/05_time_series.py and the MATLAB and Julia examples are the same
// program and print the same lines.
//
//   c++ -std=c++17 transient.cpp -I<prefix>/include -L<prefix>/lib -lgamut3 -o transient
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include <gamut/study.hpp>

int main() {
  const double pi = std::acos(-1.0);

  auto transient = gamut::create_study("transient.gamut");
  transient.set("source", "example transient");
  transient.label("run", {{"role", "group"}});
  transient.input("t", {{"units", "s"}, {"role", "time"}, {"run_group", "run"}});
  transient.input("speed", {{"units", "m s-1"}, {"role", "condition"}});
  transient.result("cl", "1");
  for (const auto& [name, speed] : std::vector<std::pair<std::string, double>>{{"slow", 20.0}, {"fast", 35.0}}) {
    const double frequency = 0.2 * speed / 10.0;    // shedding, Strouhal 0.2
    for (int k = 0; k <= 100; ++k) {
      const double t = 0.1 * k;
      const double cl = 0.8 * std::sin(2 * pi * frequency * t) * (1 - std::exp(-t));
      transient.add_run({{"run", name}, {"t", t}, {"speed", speed}, {"cl", cl}});
    }
  }
  transient.close();

  const auto study = gamut::open_study("transient.gamut");
  const auto run = study.values<std::string>("run");
  std::printf("%lld rows, %zu runs\n", (long long)study.n_rows(), study.describe("run").categories.size());
  std::vector<int64_t> fast;
  for (size_t row = 0; row < run.size(); ++row)
    if (run[row] == "fast") fast.push_back(int64_t(row));
  const auto t = study.values("t", gamut::rows(fast)), cl = study.values("cl", gamut::rows(fast));
  size_t peak = 0;
  for (size_t k = 1; k < cl.size(); ++k)
    if (std::abs(cl[k]) > std::abs(cl[peak])) peak = k;
  std::printf("fast run: %zu steps, peak |cl| %.2f at t = %.1f s\n", t.size(), std::abs(cl[peak]), t[peak]);
}
