// A family of geometries that share one mesh topology.
//
// Three cylinders of different radius, meshed with the same topology, so
// node k is the same place on every member, each run at three circulations.
// examples/03_geometry_family.py and the MATLAB and Julia examples are the
// same program and print the same lines.
//
//   c++ -std=c++17 family.cpp -I<prefix>/include -L<prefix>/lib -lgamut3 -o family
#include <algorithm>
#include <cstdio>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <gamut/study.hpp>

#include "cylinder.hpp"

int main() {
  const std::vector<std::pair<std::string, double>> members = {{"slim", 0.8}, {"base", 1.0}, {"wide", 1.2}};
  const gamut::Mesh base = ring().mesh;

  auto family = gamut::create("family.gamut", "example family", "shared", "group:member");
  family.declare_coordinates("m", 2);
  family.declare_label("member", "group", {"slim", "base", "wide"});
  family.declare_label("split", "split", {"train", "test"});
  family.set_generalisation_group("member");
  family.declare_parameter("gamma", "condition", "m2 s-1");
  family.declare_field("cp", "node", "1");
  family.set_mesh(base.n_points(), {base.celltypes, base.cell_offsets, base.cell_connectivity});
  for (const auto& [name, radius] : members) {
    const Ring member = ring(48, 12, radius);
    for (const double gamma : {0.0, 2.0, 4.0}) {
      family.add_run({{"member", name}, {"gamma", gamma}, {"split", name == "wide" ? "test" : "train"}},
                     {{"cp", pressure(member.t, member.r, radius, gamma)}},
                     gamut::Geometry{member.mesh.points, std::nullopt, {}});
    }
  }
  family.close();

  const auto study = gamut::open_study("family.gamut");
  const std::vector<std::string> member = study.values<std::string>("member").values;
  std::printf("%zu runs on %zu members of one topology\n", member.size(),
              std::set<std::string>(member.begin(), member.end()).size());
  for (const std::string& name : study.describe("member").categories) {
    const int64_t first = std::find(member.begin(), member.end(), name) - member.begin();
    std::printf("  %s: first node at x = %.2f m\n", name.c_str(), study.mesh("", gamut::row(first)).points[0]);
  }
  std::printf("cp at the first node, run by run:");
  for (const double v : study.values("cp", gamut::node(0))) std::printf(" %.2f", v);
  std::printf("\n");
  const auto split = study.values<std::string>("split");
  std::set<std::string> held;
  for (size_t row = 0; row < split.size(); ++row)
    if (split[row] == "test") held.insert(member[row]);
  std::printf("held out for testing: %td runs of", std::count(split.begin(), split.end(), "test"));
  for (const std::string& name : held) std::printf(" %s", name.c_str());
  std::printf("\n");
}
