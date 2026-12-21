// Run examples/07_models.py in this folder first. It writes lift_model.gamut.
// This application evaluates its quadratic using the stored coefficients.
//
//   c++ -std=c++17 models.cpp -I<prefix>/include -L<prefix>/lib -lgamut3 -o models
#include <cstdio>
#include <memory>
#include <stdexcept>

#include <gamut/gamut.hpp>

int main() {
  const gamut::Study model = gamut::open("lift_model.gamut");
  const auto fit = model.describe("models/fit");
  if (fit.at("type") != "example.polynomial" || fit.at("inputs") != "alpha")
    throw std::runtime_error("expected a polynomial in alpha");

  gamut_error err;
  gamut_tree* tree = nullptr;
  if (gamut_model_numbers(model.handle(), "fit", &tree, &err) != 0) throw gamut::Error(err);
  const std::unique_ptr<gamut_tree, void (*)(gamut_tree*)> numbers(tree, gamut_tree_free);

  int dtype, rank;
  int64_t shape[8];
  if (gamut_tree_array_info(tree, "coefficients", &dtype, &rank, shape, 8, &err) != 0)
    throw gamut::Error(err);
  if (dtype != GAMUT_FLOAT64 || rank != 1 || shape[0] != 3)
    throw std::runtime_error("expected three float64 coefficients");

  double c[3];
  if (gamut_tree_array(tree, "coefficients", c, sizeof c, &err) != 0) throw gamut::Error(err);
  auto lift = [&](double alpha) { return (c[0] * alpha + c[1]) * alpha + c[2]; };
  std::printf("the model's lift at 2.2 and 7.9 degrees: %.2f %.2f\n", lift(2.2), lift(7.9));
}
