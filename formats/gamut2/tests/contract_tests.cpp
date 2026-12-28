// Model contracts of gamut/2: typed inputs and results declared by a
// study of no rows, and operations naming what each takes and gives, with a
// type and numbers the library never interprets. Validation and comparison
// are decided in the core, before writing and again on readback.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "contract.hpp"
#include "gamut/exchange.h"
#include "h5.hpp"
#include "scratch_dir.hpp"
#include "study.hpp"
#include "types.hpp"
#include "value.hpp"
#include "for_reader.hpp"

namespace {

namespace ex = gamut_core::exchange;
using gamut_core::DType;
using gamut_core::internal::Dict;
using gamut_core::internal::Value;

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                         \
  do {                                                                      \
    ++g_checks;                                                             \
    if (!(cond)) {                                                          \
      ++g_failures;                                                         \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, \
                   #cond);                                                  \
    }                                                                       \
  } while (0)

// "ok", the rule of the refusal, or "error" for one without a rule.
template <class F>
std::string outcome(F f) {
  try {
    f();
    return "ok";
  } catch (const gamut_core::Error& e) {
    return e.rule().empty() ? std::string("error") : e.rule();
  }
}

// --- pieces -------------------------------------------------------------------

ex::Quantity input_quantity(const std::string& name, const std::string& units, double lower,
                            double upper, const std::string& role = ex::kDesignRole) {
  ex::Quantity q;
  q.name = name;
  q.units = units;
  q.role = role;
  q.lower = lower;
  q.upper = upper;
  return q;
}

ex::Quantity result_quantity(const std::string& name, const std::string& units,
                             const std::vector<std::string>& axes = {}) {
  ex::Quantity q;
  q.name = name;
  q.units = units;
  q.axes = axes;
  return q;
}

ex::Quantity constant_quantity(const std::string& name, const std::string& units, double v) {
  ex::Quantity q;
  q.name = name;
  q.units = units;
  q.association = ex::Association::Constant;
  q.values = std::vector<double>{v};
  return q;
}

ex::RowLabel category(const std::string& name, const std::vector<std::string>& categories) {
  ex::RowLabel l;
  l.name = name;
  l.role = ex::kCategoricalRole;
  l.categories = categories;
  return l;
}

template <class T>
Value packed(DType dtype, std::vector<std::int64_t> shape, const std::vector<T>& v) {
  std::vector<unsigned char> bytes(v.size() * sizeof(T));
  if (!v.empty()) std::memcpy(bytes.data(), v.data(), bytes.size());
  return Value::numbers(dtype, std::move(shape), std::move(bytes));
}

Value strings(const std::vector<std::string>& items) {
  return Value::strings({static_cast<std::int64_t>(items.size())}, items);
}

// --- the example --------------------------------------------------------------
// A beam surrogate of two operations. "stiffness" takes span, load and
// material and gives the deflection at three stations with its std;
// "modes" takes material, span, temperature (int64) and load, in that
// order, and gives two frequencies and their derivative with respect to
// load, sharing one output key, from no numbers. The constant thickness is
// declared and taken by neither.
ex::Contract example() {
  ex::Contract c;
  ex::Study& s = c.layout;
  s.metadata.file_id = "beam-surrogate";
  s.metadata.revision = 3;
  s.metadata.title = "Beam surrogate";
  s.metadata.keyed_notes["fit"] = std::string("least squares");

  ex::Axis station;
  station.name = "station";
  station.units = "m";
  station.coordinates = {0, 0.5, 1};
  ex::Axis mode;
  mode.name = "mode";
  mode.kind = ex::AxisKind::Labels;
  mode.labels = {"bend", "twist"};
  s.axes = {station, mode};

  ex::Quantity temperature = input_quantity("temperature", "K", 250, 350, ex::kConditionRole);
  temperature.values = ex::QuantityValues::none(DType::Int64);
  ex::Quantity spread = result_quantity("deflection_std", "m", {"station"});
  spread.relation.of = "deflection";
  spread.relation.statistic = ex::kStdStatistic;
  ex::Quantity slope = result_quantity("frequency_dload", "1", {"mode"});
  slope.relation.of = "frequency";
  slope.relation.with_respect_to = "load";
  s.quantities = {input_quantity("load", "N", 100, 500),
                  input_quantity("span", "m", 1, 4),
                  temperature,
                  result_quantity("deflection", "m", {"station"}),
                  spread,
                  result_quantity("frequency", "Hz", {"mode"}),
                  slope,
                  constant_quantity("thickness", "m", 0.02)};
  s.labels = {category("material", {"steel", "aluminium"})};

  ex::Operation stiffness;
  stiffness.type = "fem.linear/2";
  stiffness.repr = "Euler-Bernoulli beam, linear in load";
  stiffness.inputs = {"span", "load", "material"};
  stiffness.outputs = {{"deflection", "mean"}, {"deflection_std", "std"}};
  // Its own columns in another order than its inputs: nothing relates them.
  stiffness.numbers["columns"] = strings({"material", "load", "span"});
  stiffness.numbers["order"] = Value::integer(2);
  stiffness.numbers["weights"] = packed<double>(DType::Float64, {2, 2}, {1.5, -0.0, 0.0, 2.5});
  Dict solver;
  solver["tolerance"] = Value::real(1e-9);
  solver["damped"] = Value::boolean(false);
  solver["seed"] = Value::null();
  // "type" is a model attribute only at the top level.
  solver["type"] = Value::text("direct");
  stiffness.numbers["solver"] = Value::dict(solver);

  ex::Operation modes;
  modes.type = "modal.table";
  modes.inputs = {"material", "span", "temperature", "load"};
  modes.outputs = {{"frequency", "f"}, {"frequency_dload", "f"}};

  c.operations = {{"stiffness", stiffness}, {"modes", modes}};
  return c;
}

ex::Quantity& quantity(ex::Contract& c, const std::string& name) {
  for (ex::Quantity& q : c.layout.quantities) {
    if (q.name == name) return q;
  }
  throw gamut_core::Error("", "the example has no quantity " + name);
}

// The example after `f`.
template <class F>
ex::Contract changed(F f) {
  ex::Contract c = example();
  f(c);
  return c;
}

// The outcome of validating the example after `f`.
template <class F>
std::string checked(F f) {
  return outcome([&] { ex::validate_contract(changed(f)); });
}

// Whether the example after `f` is still the same contract as the example.
template <class F>
bool same_after(F f) {
  return ex::same_contract(example(), changed(f));
}

// --- tests ----------------------------------------------------------------------

void test_valid() {
  const ex::Contract c = example();
  CHECK(outcome([&] { ex::validate_contract(c); }) == "ok");
  CHECK(ex::same_contract(c, c));
  CHECK(ex::same_contract(c, example()));
  // Operation names are their own namespace: one may name a quantity.
  CHECK(checked([](ex::Contract& x) {
          x.operations["deflection"] = x.operations.at("stiffness");
          x.operations.erase("stiffness");
        }) == "ok");
  // At the limits.
  CHECK(checked([](ex::Contract& x) {
          x.operations.at("stiffness").repr = std::string(ex::kMaxReprBytes, 'r');
        }) == "ok");
  CHECK(checked([](ex::Contract& x) {
          x.operations.at("modes").type = std::string(ex::kMaxOperatorBytes, 't');
        }) == "ok");
}

// An application's operation with neither a repr nor numbers: valid, and
// distinct from one holding an empty nested dictionary.
void test_parameterless() {
  ex::Contract c;
  c.layout.metadata.file_id = "vendor-run";
  c.layout.metadata.revision = 1;
  c.layout.quantities = {input_quantity("pressure", "Pa", 0, 1e6),
                         result_quantity("flow", "m3/s")};
  ex::Operation op;
  op.type = "vendor.solver/9";
  op.inputs = {"pressure"};
  op.outputs = {{"flow", "q"}};
  c.operations = {{"solve", op}};
  CHECK(outcome([&] { ex::validate_contract(c); }) == "ok");
  ex::Contract nested = c;
  nested.operations.at("solve").numbers["settings"] = Value::dict({});
  CHECK(outcome([&] { ex::validate_contract(nested); }) == "ok");
  CHECK(!ex::same_contract(c, nested));
}

// Each operation keeps its inputs in its own order, and two operations may
// take the same inputs in different orders.
void test_ordered_inputs() {
  const auto swap = [](ex::Contract& c) {
    auto& in = c.operations.at("modes").inputs;
    std::swap(in[0], in[3]);
  };
  CHECK(checked(swap) == "ok");
  CHECK(!same_after(swap));
  const ex::Contract c = changed(swap);
  CHECK((c.operations.at("modes").inputs ==
         std::vector<std::string>{"load", "span", "temperature", "material"}));
  CHECK((c.operations.at("stiffness").inputs ==
         std::vector<std::string>{"span", "load", "material"}));
}

// A model layout still has a site dimension and fixed axes at zero rows.
// A binding asks the builder for these before copying or packing an array.
void test_layout_shape() {
  gamut_exchange* layout = nullptr;
  gamut_error err{};
  CHECK(gamut_exchange_new(&layout, &err) == 0);
  const int64_t sites[] = {3, 9};
  const double xy[] = {1, 0, 2, 1};
  CHECK(gamut_exchange_add_support(layout, "face", "m", sites, 2, xy, 4, &err) == 0);
  CHECK(gamut_exchange_add_index_axis(layout, "station", 3, &err) == 0);
  const char* axes[] = {"station"};
  int roles[3] = {-1, -1, -1};
  int64_t lengths[3] = {-1, -1, -1}, rank = -1, count = -1;
  auto plan = [&](const char* support, int association, int64_t capacity) {
    return gamut_exchange_plan_quantity(layout, "wall", "K", support, axes, 1, GAMUT_FLOAT32,
                                        association, roles, lengths, capacity, &rank, &count, &err);
  };
  CHECK(plan("face", GAMUT_EXCHANGE_SITE_VALUES, 2) != 0);
  CHECK(plan(nullptr, GAMUT_EXCHANGE_SITE_VALUES, 3) != 0);
  CHECK(plan("face", GAMUT_EXCHANGE_ROW_VALUES, 3) != 0);
  CHECK(plan("face", GAMUT_EXCHANGE_CELL_VALUES, 3) != 0);
  CHECK(plan("face", 99, 3) != 0);
  CHECK(rank == -1 && count == -1 && roles[0] == -1 && lengths[0] == -1);
  CHECK(plan("face", GAMUT_EXCHANGE_SITE_VALUES, 3) == 0);
  CHECK(rank == 3 && count == 0);
  CHECK(roles[0] == GAMUT_EXCHANGE_ROW_DIMENSION && lengths[0] == 0);
  CHECK(roles[1] == GAMUT_EXCHANGE_SITE_DIMENSION && lengths[1] == 2);
  CHECK(roles[2] == GAMUT_EXCHANGE_AXIS_DIMENSION && lengths[2] == 3);
  CHECK(gamut_exchange_add_typed_quantity(layout, "wall", "K", "face", axes, 1, GAMUT_FLOAT32,
                                          nullptr, 0, nullptr, 0, &err) == 0);
  CHECK(plan("face", GAMUT_EXCHANGE_SITE_VALUES, 3) != 0);  // name now taken
  CHECK(gamut_exchange_plan_quantity(layout, "ambient", "K", nullptr, nullptr, 0, GAMUT_FLOAT64,
                                     GAMUT_EXCHANGE_CONSTANT, nullptr, nullptr, 0, &rank,
                                     &count, &err) == 0);
  CHECK(rank == 0 && count == 1);
  gamut_exchange_release(layout);
}

void test_layout_refusals() {
  CHECK(checked([](ex::Contract& c) { c.layout.metadata.revision.reset(); }) == "M5");
  CHECK(checked([](ex::Contract& c) { c.layout.metadata.file_id.reset(); }) == "M5");
  CHECK(checked([](ex::Contract& c) { c.layout.rows = {1}; }) == "M6");
  CHECK(checked([](ex::Contract& c) {
          ex::Support s;
          s.name = "beam";
          s.units = "m";
          c.layout.supports.push_back(s);
        }) == "M6");
  CHECK(checked([](ex::Contract& c) {
          c.layout.correspondences.push_back({"pairs", "a", "b", {}, {}});
        }) == "M6");
  CHECK(checked([](ex::Contract& c) {
          ex::MeshLabel m;
          m.name = "zone";
          m.support = "beam";
          c.layout.mesh_labels.push_back(m);
        }) == "M6");
  CHECK(checked([](ex::Contract& c) { c.layout.generalisation_group = "material"; }) == "M6");
  CHECK(checked([](ex::Contract& c) { c.layout.attribution = ex::Attribution{}; }) == "M6");
  CHECK(checked([](ex::Contract& c) { quantity(c, "deflection").round_bits = 20; }) == "M6");
  // An input without its domain; half a domain is the study's own refusal.
  CHECK(checked([](ex::Contract& c) {
          quantity(c, "load").lower.reset();
          quantity(c, "load").upper.reset();
        }) == "M6");
  CHECK(checked([](ex::Contract& c) { quantity(c, "load").upper.reset(); }) == "X2");
  CHECK(checked([](ex::Contract& c) { c.layout.labels[0].role = ex::kGroupRole; }) == "M6");
  CHECK(checked([](ex::Contract& c) {
          ex::Axis a;
          a.name = "spare";
          a.kind = ex::AxisKind::Index;
          a.length = 3;
          c.layout.axes.push_back(a);
        }) == "M6");
  // The study's own rules keep their rules.
  CHECK(checked([](ex::Contract& c) { quantity(c, "span").units = ""; }) == "X9");
  CHECK(checked([](ex::Contract& c) { quantity(c, "span").lower = 5; }) == "X7");
  CHECK(checked([](ex::Contract& c) { quantity(c, "frequency").axes = {"none"}; }) == "X3");
}

void test_binding_refusals() {
  const auto modes = [](ex::Contract& c) -> ex::Operation& { return c.operations.at("modes"); };
  CHECK(checked([](ex::Contract& c) { c.operations.clear(); }) == "M6");
  CHECK(checked([&](ex::Contract& c) { modes(c).inputs.push_back("pressure"); }) == "M6");
  // No chains: a result is never an input, and a constant is not one.
  CHECK(checked([&](ex::Contract& c) { modes(c).inputs.push_back("deflection"); }) == "M6");
  CHECK(checked([&](ex::Contract& c) { modes(c).inputs.push_back("thickness"); }) == "M6");
  CHECK(checked([&](ex::Contract& c) { modes(c).inputs.push_back("span"); }) == "M6");
  CHECK(checked([&](ex::Contract& c) { modes(c).inputs.clear(); }) == "M6");
  CHECK(checked([&](ex::Contract& c) { modes(c).outputs.clear(); }) == "M6");
  CHECK(checked([&](ex::Contract& c) { modes(c).outputs["load"] = "x"; }) == "M6");
  CHECK(checked([&](ex::Contract& c) { modes(c).outputs["thickness"] = "x"; }) == "M6");
  CHECK(checked([&](ex::Contract& c) { modes(c).outputs["stress"] = "x"; }) == "M6");
  // Ambiguity: two producers of one result.
  CHECK(checked([&](ex::Contract& c) { modes(c).outputs["deflection"] = "mean"; }) == "M6");
  // A result no operation gives, an input or label none takes.
  CHECK(checked([](ex::Contract& c) {
          c.operations.at("stiffness").outputs.erase("deflection_std");
        }) == "M6");
  CHECK(checked([](ex::Contract& c) {
          c.layout.quantities.push_back(input_quantity("humidity", "1", 0, 1));
        }) == "M6");
  CHECK(checked([](ex::Contract& c) {
          c.layout.labels.push_back(category("solver", {"direct"}));
        }) == "M6");
  // A derivative with respect to an input its operation does not take,
  // even one another operation takes.
  CHECK(checked([&](ex::Contract& c) { modes(c).inputs.pop_back(); }) == "M6");

  CHECK(checked([](ex::Contract& c) {
          c.operations["bad name"] = c.operations.at("modes");
          c.operations.erase("modes");
        }) == "X3");
  CHECK(checked([&](ex::Contract& c) { modes(c).outputs["frequency"] = "gamut_f"; }) == "X3");
  CHECK(checked([&](ex::Contract& c) { modes(c).outputs["frequency"] = ""; }) == "X3");
  CHECK(checked([&](ex::Contract& c) { modes(c).type = ""; }) == "M2");
  CHECK(checked([&](ex::Contract& c) { modes(c).type = std::string("a\0b", 3); }) == "M2");
  CHECK(checked([&](ex::Contract& c) {
          modes(c).type = std::string(ex::kMaxOperatorBytes + 1, 't');
        }) == "M2");
  CHECK(checked([&](ex::Contract& c) { modes(c).repr = ""; }) == "M6");
  CHECK(checked([&](ex::Contract& c) { modes(c).repr = std::string("a\0b", 3); }) == "M6");
  CHECK(checked([&](ex::Contract& c) { modes(c).repr = "\xff"; }) == "M6");

  // The codec's own refusals.
  CHECK(checked([&](ex::Contract& c) { modes(c).numbers["type"] = Value::text("x"); }) == "E18");
  CHECK(checked([&](ex::Contract& c) { modes(c).numbers["bad key"] = Value::integer(1); }) ==
        "E8");
  CHECK(checked([&](ex::Contract& c) { modes(c).numbers["gamut_x"] = Value::integer(1); }) ==
        "E8");
  CHECK(checked([&](ex::Contract& c) {
          modes(c).numbers["text"] = Value::text(std::string("a\0b", 3));
        }) == "E18");
  CHECK(checked([&](ex::Contract& c) {
          Value v = Value::dict({});
          for (int k = 0; k < 64; ++k) {
            Dict d;
            d["next"] = v;
            v = Value::dict(d);
          }
          modes(c).numbers["deep"] = v;
        }) == "E26");
}

void test_limits() {
  const gamut_test::Writing old("3.0");
  CHECK(checked([](ex::Contract& c) {
          c.operations.at("stiffness").repr = std::string(ex::kMaxReprBytes + 1, 'r');
        }) == "X11");
  CHECK(checked([](ex::Contract& c) {
          auto& in = c.operations.at("modes").inputs;
          while (in.size() <= ex::kMaxPorts) in.push_back("x" + std::to_string(in.size()));
        }) == "X11");
  CHECK(checked([](ex::Contract& c) {
          auto& out = c.operations.at("modes").outputs;
          while (out.size() <= ex::kMaxPorts) out["y" + std::to_string(out.size())] = "f";
        }) == "X11");
  CHECK(checked([](ex::Contract& c) {
          c.operations.at("modes").numbers["empty"] =
              Value::numbers(DType::Int64, {0, ex::kMaxValues + 1}, {});
        }) == "X11");
  CHECK(checked([](ex::Contract& c) {
          c.operations.at("modes").numbers["flag"] = Value::numbers(DType::Int8, {1}, {2});
        }) == "E18");
  CHECK(checked([](ex::Contract& c) {
          c.operations.at("modes").numbers["text"] =
              Value::text(std::string(ex::kMaxTextBytes + 1, 's'));
        }) == "X11");
  CHECK(checked([](ex::Contract& c) {
          c.operations.at("modes").numbers["NAME"] = Value::integer(1);
        }) == "X2");
  CHECK(checked([](ex::Contract& c) {
          c.operations.at("modes").numbers[std::string(ex::kMaxNameBytes + 1, 'n')] =
              Value::integer(1);
        }) == "X3");
  CHECK(checked([](ex::Contract& c) {
          c.operations.at("modes").numbers["longname"] =
              Value::text(std::string(ex::kMaxTextBytes - 7, 's'));
        }) == "X11");
  // The public dictionary interface can express eight axes.
  CHECK(checked([](ex::Contract& c) {
          c.operations.at("modes").numbers["rank"] =
              Value::numbers(DType::Int64, {0, 1, 1, 1, 1, 1, 1, 1, 1}, {});
        }) == "X11");
  // The string list as the codec stores it, every item at the widest one's
  // width, past the byte limit, without holding that many bytes.
  CHECK(checked([](ex::Contract& c) {
          std::vector<std::string> items(2048);
          items.push_back(std::string(std::size_t(1) << 20, 's'));
          c.operations.at("modes").numbers["wide"] = strings(items);
        }) == "X11");

  // kMaxOperations operations, each giving one result, and then one more.
  ex::Contract c;
  c.layout.metadata.file_id = "many";
  c.layout.metadata.revision = 1;
  c.layout.quantities.push_back(input_quantity("x", "1", 0, 1));
  for (std::size_t k = 0; k < ex::kMaxOperations; ++k) {
    const std::string name = "r" + std::to_string(k);
    c.layout.quantities.push_back(result_quantity(name, "1"));
    ex::Operation op;
    op.type = "t";
    op.inputs = {"x"};
    op.outputs = {{name, "y"}};
    c.operations["op" + std::to_string(k)] = op;
  }
  CHECK(outcome([&] { ex::validate_contract(c); }) == "ok");
  c.operations["extra"] = c.operations.at("op0");
  CHECK(outcome([&] { ex::validate_contract(c); }) == "X11");
}

// --- the operations' data together -------------------------------------------
// Two operations taking x, each giving its own result, with no numbers.
ex::Contract two_operations() {
  ex::Contract c;
  c.layout.metadata.file_id = "budget";
  c.layout.metadata.revision = 1;
  c.layout.quantities.push_back(input_quantity("x", "1", 0, 1));
  for (int k = 0; k < 2; ++k) {
    const std::string result = "r" + std::to_string(k);
    c.layout.quantities.push_back(result_quantity(result, "1"));
    ex::Operation op;
    op.type = "t";
    op.inputs = {"x"};
    op.outputs = {{result, "y"}};
    c.operations["op" + std::to_string(k)] = op;
  }
  return c;
}

// 128 dictionaries of 255 integers each: 32768 entries, half of
// kMaxDataEntries, in groups small enough to write quickly.
Dict half_of_entries() {
  Dict d;
  for (int g = 0; g < 128; ++g) {
    Dict inner;
    for (int k = 0; k < 255; ++k) inner["v" + std::to_string(k)] = Value::integer(k);
    d["g" + std::to_string(g)] = Value::dict(inner);
  }
  return d;
}

// Exactly kMaxDataEntries: half in each operation, one integer replaced by
// an empty array of two axes. Built afresh each time, since a copied
// dictionary shares its nested ones.
ex::Contract at_entry_limit() {
  ex::Contract c = two_operations();
  c.operations.at("op0").numbers = half_of_entries();
  c.operations.at("op1").numbers = half_of_entries();
  Dict& g0 = c.operations.at("op1").numbers.at("g0").as_dict();
  g0.erase("v0");
  g0["empty"] = Value::numbers(DType::Int64, {0, 3}, {});
  return c;
}

// Every key counts once, at any depth and of any kind, across all
// operations; the data groups and the dimension scales count nothing.
void test_data_entries() {
  const gamut_test::Writing old("3.0");
  CHECK(std::size_t(2 * 128 * (1 + 255)) == ex::kMaxDataEntries);
  const ex::Contract c = at_entry_limit();
  CHECK(outcome([&] { ex::validate_contract(c); }) == "ok");
  // One more, though each operation alone holds half the limit.
  for (const Value& v : {Value::integer(1), Value::numbers(DType::Float64, {0}, {}), Value::dict({})}) {
    ex::Contract more = at_entry_limit();
    more.operations.at("op1").numbers["extra"] = v;
    CHECK(outcome([&] { ex::validate_contract(more); }) == "X11");
  }
  ex::Contract nested = at_entry_limit();
  nested.operations.at("op0").numbers.at("g5").as_dict()["extra"] = Value::text("");
  CHECK(outcome([&] { ex::validate_contract(nested); }) == "X11");

  // At the limit through a file; one more attribute there is refused as read.
  const gamut_test::ScratchDir scratch("exchange_data_entries");
  const std::string path = scratch.file("limit.nc");
  ex::publish_contract(c, path, nullptr, 0);
  CHECK(ex::same_contract(c, ex::read_contract(path)));
  const std::string over = scratch.file("over.nc");
  std::filesystem::copy_file(path, over);
  {
    auto file = gamut_core::internal::File::open_write(over);
    gamut_core::internal::Id group(H5Gopen2(file.get(), "/gamut_operators/op1/data", H5P_DEFAULT));
    gamut_core::internal::Id space(H5Screate(H5S_SCALAR));
    gamut_core::internal::Id attr(
        H5Acreate2(group.get(), "extra", H5T_STD_I64LE, space.get(), H5P_DEFAULT, H5P_DEFAULT));
    const std::int64_t value = 1;
    CHECK(attr.valid() && H5Awrite(attr.get(), H5T_NATIVE_INT64, &value) >= 0);
  }
  CHECK(outcome([&] { ex::read_contract(over); }) == "X11");
}

// The bytes all operations' data store, keys included: a list of strings
// at its widest item's width in one operation; raw bytes and a scalar of
// each kind in the other, at their stored widths. Exactly at the limit,
// then one byte past it.
void test_data_bytes() {
  const gamut_test::Writing old("3.0");
  const std::uint64_t mib = std::uint64_t(1) << 20;
  std::vector<std::string> items(2046);
  items.push_back(std::string(mib, 's'));
  const auto with = [&](std::uint64_t raw) {
    ex::Contract c = two_operations();
    c.operations.at("op0").numbers["a"] = strings(items);
    Dict& d = c.operations.at("op1").numbers;
    d["b"] = Value::numbers(DType::UInt8, {static_cast<std::int64_t>(raw)},
                            std::vector<unsigned char>(raw));
    d["n"] = Value::null();
    d["t"] = Value::boolean(true);
    d["e"] = Value::text("");
    d["i"] = Value::integer(7);
    d["f"] = Value::real(0.5);
    return outcome([&] { ex::validate_contract(c); });
  };
  // Keys of one byte each; 2047 items of 2^20 bytes; 5 + 1 + 1 + 8 + 8 for
  // the null, the boolean, the empty text, the integer and the number.
  const std::uint64_t fits = ex::kMaxTotalBytes - 7 - 2047 * mib - 23;
  CHECK(fits == mib - 30);
  CHECK(with(fits) == "ok");
  CHECK(with(fits + 1) == "X11");
}

void test_equality() {
  // Metadata.
  CHECK(!same_after([](ex::Contract& c) { c.layout.metadata.title = "Beam"; }));
  CHECK(!same_after([](ex::Contract& c) { c.layout.metadata.revision = 4; }));
  CHECK(!same_after([](ex::Contract& c) {
    c.layout.metadata.keyed_notes["fit"] = std::int64_t(1);
  }));
  // Units, limits (0 and -0 differ), shape and element type.
  CHECK(!same_after([](ex::Contract& c) { quantity(c, "deflection").units = "mm"; }));
  CHECK(!same_after([](ex::Contract& c) { quantity(c, "load").upper = 600; }));
  {
    ex::Contract a = example();
    ex::Contract b = example();
    quantity(a, "span").lower = 0.0;
    quantity(b, "span").lower = -0.0;
    CHECK(!ex::same_contract(a, b));
  }
  CHECK(!same_after([](ex::Contract& c) { c.layout.axes[0].coordinates.edit().push_back(1.5); }));
  CHECK(!same_after([](ex::Contract& c) {
    quantity(c, "temperature").values = ex::QuantityValues::none(DType::Float64);
  }));
  CHECK(!same_after([](ex::Contract& c) {
    c.layout.labels[0].categories = {"aluminium", "steel"};
  }));
  // Declaration order of the layout's quantities is not part of it.
  CHECK(same_after([](ex::Contract& c) {
    std::swap(c.layout.quantities[0], c.layout.quantities[1]);
  }));

  // Operations.
  CHECK(!same_after([](ex::Contract& c) { c.operations.at("modes").type = "modal.table/2"; }));
  CHECK(!same_after([](ex::Contract& c) { c.operations.at("modes").repr = "table"; }));
  CHECK(!same_after([](ex::Contract& c) { c.operations.at("stiffness").repr.reset(); }));
  CHECK(!same_after([](ex::Contract& c) {
    c.operations.at("modes").outputs["frequency_dload"] = "df";
  }));
  CHECK(!same_after([](ex::Contract& c) {
    c.operations["table"] = c.operations.at("modes");
    c.operations.erase("modes");
  }));

  // Numbers, by kind and bit.
  const auto numbers = [](ex::Contract& c) -> Dict& {
    return c.operations.at("stiffness").numbers;
  };
  CHECK(!same_after([&](ex::Contract& c) { numbers(c)["order"] = Value::real(2.0); }));
  CHECK(!same_after([&](ex::Contract& c) { numbers(c)["order"] = Value::boolean(true); }));
  CHECK(!same_after([&](ex::Contract& c) {
    numbers(c)["weights"] = packed<double>(DType::Float64, {2, 2}, {1.5, 0.0, 0.0, 2.5});
  }));
  CHECK(!same_after([&](ex::Contract& c) {
    numbers(c)["weights"] = packed<double>(DType::Float64, {4}, {1.5, -0.0, 0.0, 2.5});
  }));
  CHECK(!same_after([&](ex::Contract& c) {
    numbers(c)["weights"] = packed<std::int64_t>(DType::Int64, {2, 2}, {1, 2, 3, 4});
  }));
  CHECK(!same_after([&](ex::Contract& c) {
    numbers(c)["columns"] = strings({"material", "span", "load"});
  }));
  CHECK(!same_after([&](ex::Contract& c) {
    numbers(c)["solver"].as_dict()["seed"] = Value::text("");
  }));
  CHECK(!same_after([&](ex::Contract& c) {
    numbers(c)["solver"].as_dict()["tolerance"] = Value::real(2e-9);
  }));
  CHECK(!same_after([&](ex::Contract& c) { numbers(c).erase("order"); }));
  {
    ex::Contract a = example();
    ex::Contract b = example();
    a.operations.at("modes").numbers["empty"] = packed<double>(DType::Float64, {0}, {});
    b.operations.at("modes").numbers["empty"] = packed<double>(DType::Float64, {0, 2}, {});
    CHECK(outcome([&] { ex::validate_contract(a); }) == "ok");
    CHECK(outcome([&] { ex::validate_contract(b); }) == "ok");
    CHECK(!ex::same_contract(a, b));
    b.operations.at("modes").numbers["empty"] = packed<double>(DType::Float64, {0}, {});
    CHECK(ex::same_contract(a, b));
  }
  {
    // The order entries were given in is not part of a dictionary.
    ex::Contract a = example();
    ex::Contract b = example();
    Dict& x = a.operations.at("modes").numbers;
    Dict& y = b.operations.at("modes").numbers;
    x["alpha"] = Value::integer(1);
    x["beta"] = Value::real(-0.0);
    y["beta"] = Value::real(-0.0);
    y["alpha"] = Value::integer(1);
    CHECK(ex::same_contract(a, b));
    y["beta"] = Value::real(0.0);
    CHECK(!ex::same_contract(a, b));
  }
}

void check_view(const ex::Contract& c, const std::string& path, const std::string& copy) {
  gamut_error err{};
  gamut_exchange_contract* handle = nullptr;
  const gamut_exchange_contract_spec* view = nullptr;
  int reader = 0;
  CHECK(gamut_exchange_identify(path.c_str(), &reader, &err) == 0);
  CHECK(reader == GAMUT_EXCHANGE_CONTRACT);
  CHECK(gamut_exchange_open_contract(path.c_str(), &handle, &err) == 0);
  CHECK(gamut_exchange_contract_view(handle, &view, &err) == 0);
  CHECK(view && view->n_operations == 2);
  if (view && view->n_operations == 2) {
    CHECK(std::string(view->file_id) == "beam-surrogate" && view->revision == 3);
    int present = 1;
    CHECK(gamut_exchange_get_text(view->layout, "file_id", nullptr, 0, nullptr, &present,
                                  &err) == 0 && !present);
    char marking[32];
    CHECK(gamut_exchange_get_text(view->layout, "marking", marking, sizeof marking, nullptr,
                                  &present, &err) == 0);
    CHECK(present && std::string(marking) == "Example marking");
    CHECK(gamut_exchange_get_revision(view->layout, &present, nullptr, nullptr, nullptr, &err) == 0);
    CHECK(!present);
    const auto& op = view->operations[1];
    CHECK(std::string(op.name) == "stiffness" && std::string(op.type) == "fem.linear/2");
    CHECK(op.n_inputs == 3 && std::string(op.inputs[0]) == "span");
    CHECK(op.n_outputs == 2 && std::string(op.results[1]) == "deflection_std" &&
          std::string(op.outputs[1]) == "std");
    int64_t order = 0;
    CHECK(gamut_tree_scalar(op.numbers, "order", &order, nullptr, &err) == 0 && order == 2);

    // Reject duplicates before a map can silently coalesce them.
    gamut_exchange_operation ops[] = {op, op};
    auto bad = *view;
    bad.operations = ops;
    CHECK(gamut_exchange_create_contract(&bad, copy.c_str(), &err) != 0);
    ops[0] = view->operations[0];
    const char* repeated[] = {"deflection", "deflection"};
    ops[1].results = repeated;
    CHECK(gamut_exchange_create_contract(&bad, copy.c_str(), &err) != 0);
    CHECK(!std::filesystem::exists(copy));
    CHECK(gamut_exchange_create_contract(view, copy.c_str(), &err) == 0);
  }
  gamut_exchange_contract_release(handle);
  CHECK(std::filesystem::exists(copy) && ex::same_contract(c, ex::read_contract(copy)));
}

void test_storage() {
  const gamut_test::Writing old("3.0");
  const gamut_test::ScratchDir scratch("exchange_operations");
  const std::string path = scratch.file("model.nc");
  auto c = example();
  c.layout.metadata.marking = "Example marking";
  c.layout.metadata.keyed_notes.emplace("lot", std::int64_t{9007199254740993LL});
  auto& op = c.operations.at("stiffness");
  op.numbers["empty"] = Value::numbers(DType::Int64, {0, 3}, {});
  op.numbers["enabled"] = Value::numbers(DType::Int8, {2}, {0, 1});
  op.numbers["longname"] = Value::text(std::string(ex::kMaxTextBytes - 8, 's'));
  // A key is a name in the dictionary's own group. Metadata attribute
  // names do not preclude a dataset of the same name.
  op.numbers["NAME"] = packed<std::int32_t>(DType::Int32, {1}, {-2147483647});
  // These are operator data, not measurements. A copy must retain a
  // producer's sentinels, including the bits that distinguish two NaNs.
  std::uint64_t bits = UINT64_C(0x7ff8000000000042);
  double sentinel;
  std::memcpy(&sentinel, &bits, sizeof sentinel);
  op.numbers["sentinel"] = Value::real(sentinel);
  op.numbers["limits"] = packed<double>(DType::Float64, {3},
      {sentinel, std::numeric_limits<double>::infinity(), 0x1.ep+122});
  ex::publish_contract(c, path, nullptr, 0);
  CHECK(ex::same_contract(c, ex::read_contract(path)));
  check_view(c, path, scratch.file("copy.nc"));
  auto other = ex::read_contract(path);
  ++bits;
  std::memcpy(&sentinel, &bits, sizeof sentinel);
  other.operations.at("stiffness").numbers["sentinel"] = Value::real(sentinel);
  CHECK(!ex::same_contract(c, other));
  CHECK(outcome([&] { ex::read_study(path); }) == "M1");
  // A model without operations, or beside an earlier model's payload, is an
  // earlier layout: identification and the reader refuse it alike.
  const auto earlier = [&](const std::string& name, auto edit) {
    const auto changed = scratch.file(name);
    std::filesystem::copy_file(path, changed);
    {
      auto file = gamut_core::internal::File::open_write(changed);
      edit(file);
    }
    gamut_error err{};
    int reader = 0;
    const bool identified = gamut_exchange_identify(changed.c_str(), &reader, &err) == 0;
    CHECK(!identified && reader == 0 && std::string(err.rule) == "M6");
    return outcome([&] { ex::read_contract(changed); });
  };
  CHECK(earlier("operations.nc", [](gamut_core::internal::File& f) {
          CHECK(H5Ldelete(f.get(), "/gamut_operators", H5P_DEFAULT) >= 0);
        }) == "M6");
  for (const char* member : {"gamut_payload", "gamut_payload_bytes"}) {
    CHECK(earlier(std::string(member) + ".nc", [&](gamut_core::internal::File& f) {
            f.make_scale(std::string("/") + member, 1, false);
          }) == "M6");
  }
  // The same out-of-domain int8 value must give the same rule, whether
  // the dictionary stores a scalar attribute or an element of an array.
  for (const bool scalar : {true, false}) {
    const auto changed = scratch.file(scalar ? "scalar.nc" : "array.nc");
    std::filesystem::copy_file(path, changed);
    {
      auto file = gamut_core::internal::File::open_write(changed);
      const std::string data = "/gamut_operators/stiffness/data";
      const signed char value = 2;
      if (scalar) {
        gamut_core::internal::Id group(H5Gopen2(file.get(), (data + "/solver").c_str(), H5P_DEFAULT));
        gamut_core::internal::Id attr(H5Aopen(group.get(), "damped", H5P_DEFAULT));
        CHECK(group.valid() && attr.valid());
        CHECK(H5Awrite(attr.get(), H5T_NATIVE_SCHAR, &value) >= 0);
      } else {
        file.write(data + "/enabled", DType::Int8, {1}, {1}, &value);
      }
    }
    CHECK(outcome([&] { ex::read_contract(changed); }) == "E18");
  }
  // A link in the data, and values kept outside the file, by this format's rules.
  for (const std::string kind : {"soft", "external", "storage"}) {
    const auto changed = scratch.file(kind + ".nc");
    std::filesystem::copy_file(path, changed);
    {
      auto file = gamut_core::internal::File::open_write(changed);
      const std::string link = "/gamut_operators/stiffness/data/elsewhere";
      if (kind == "soft") {
        CHECK(H5Lcreate_soft("/gamut_operators", file.get(), link.c_str(), H5P_DEFAULT, H5P_DEFAULT) >= 0);
      } else if (kind == "external") {
        CHECK(H5Lcreate_external("other.nc", "/", file.get(), link.c_str(), H5P_DEFAULT, H5P_DEFAULT) >= 0);
      } else {
        const hsize_t three = 3;
        gamut_core::internal::Id space(H5Screate_simple(1, &three, nullptr));
        gamut_core::internal::Id dcpl(H5Pcreate(H5P_DATASET_CREATE));
        CHECK(H5Pset_external(dcpl.get(), "other.bin", 0, 24) >= 0);
        gamut_core::internal::Id dset(H5Dcreate2(file.get(), link.c_str(), H5T_IEEE_F64LE, space.get(),
                                                 H5P_DEFAULT, dcpl.get(), H5P_DEFAULT));
        CHECK(dset.valid());
      }
    }
    CHECK(outcome([&] { ex::read_contract(changed); }) == (kind == "storage" ? "X5" : "X2"));
  }
  op.type = "other.id";
  CHECK(outcome([&] { ex::publish_contract(c, path, nullptr, 0); }) != "ok");
  CHECK(ex::read_contract(path).operations.at("stiffness").type == "fem.linear/2");

  const auto bad = scratch.file("bad.nc");
  op.inputs = {"frequency"};
  CHECK(outcome([&] { ex::publish_contract(c, bad, nullptr, 0); }) == "M6");
  CHECK(!std::filesystem::exists(bad));
}

// The bytes and shape of the array at `key`, if it is uint8.
bool bytes_at(const gamut_tree* t, const char* key, const std::vector<std::int64_t>& shape,
              const std::vector<unsigned char>& bytes) {
  gamut_error err{};
  int dtype = 0, rank = 0;
  int64_t extents[8] = {};
  std::vector<unsigned char> out(bytes.size() + 1, 7);
  return gamut_tree_array_info(t, key, &dtype, &rank, extents, 8, &err) == 0 &&
         dtype == GAMUT_UINT8 && std::vector<std::int64_t>(extents, extents + rank) == shape &&
         gamut_tree_array(t, key, out.data(), static_cast<int64_t>(out.size()), &err) == 0 &&
         std::equal(bytes.begin(), bytes.end(), out.begin()) && out.back() == 7;
}

// Raw bytes: uint8 arrays in the data of each operation, nested or empty,
// keep every value and their dtype through a file and the C interface.
// int8 still means a boolean, a scalar is never uint8, and a gamut/1 model
// file refuses the bytes before it changes.
void test_bytes() {
  const gamut_test::Writing old("3.0");
  const gamut_test::ScratchDir scratch("exchange_bytes");
  const std::string path = scratch.file("bytes.nc");
  const std::vector<unsigned char> raw = {0, 128, 255, 1};
  auto c = example();
  auto& stiffness = c.operations.at("stiffness").numbers;
  stiffness["blob"] = Value::numbers(DType::UInt8, {2, 2}, raw);
  stiffness["solver"].as_dict()["state"] = Value::numbers(DType::UInt8, {4}, raw);
  stiffness["none"] = Value::numbers(DType::UInt8, {0, 3}, {});
  c.operations.at("modes").numbers["table"] = Value::numbers(DType::UInt8, {1}, {255});
  ex::publish_contract(c, path, nullptr, 0);
  CHECK(ex::same_contract(c, ex::read_contract(path)));
  {
    // The writer stores raw unsigned bytes and declares no custom fill value.
    auto file = gamut_core::internal::File::open_read(path);
    const auto info = file.dataset_info("/gamut_operators/stiffness/data/solver/state");
    gamut_core::internal::Id dset(
        H5Dopen2(file.get(), "/gamut_operators/stiffness/data/solver/state", H5P_DEFAULT));
    gamut_core::internal::Id type(H5Dget_type(dset.get()));
    CHECK(H5Tequal(type.get(), H5T_STD_U8LE) > 0 && !info.has_fill_value_set);
  }

  // The dtype and every byte belong to the contract.
  const auto flag = [](DType dtype, unsigned char value) {
    return changed([&](ex::Contract& x) {
      x.operations.at("modes").numbers["flag"] = Value::numbers(dtype, {1}, {value});
    });
  };
  CHECK(ex::same_contract(flag(DType::UInt8, 1), flag(DType::UInt8, 1)));
  CHECK(!ex::same_contract(flag(DType::UInt8, 1), flag(DType::Int8, 1)));
  CHECK(!ex::same_contract(flag(DType::UInt8, 255), flag(DType::UInt8, 254)));
  CHECK(checked([](ex::Contract& x) {
          x.operations.at("modes").numbers["empty"] =
              Value::numbers(DType::UInt8, {0, ex::kMaxValues + 1}, {});
        }) == "X11");

  gamut_error err{};
  gamut_exchange_contract* handle = nullptr;
  const gamut_exchange_contract_spec* view = nullptr;
  CHECK(gamut_exchange_open_contract(path.c_str(), &handle, &err) == 0);
  CHECK(gamut_exchange_contract_view(handle, &view, &err) == 0);
  CHECK(view && view->n_operations == 2);
  if (view && view->n_operations == 2) {
    const gamut_tree* modes = view->operations[0].numbers;
    const gamut_tree* numbers = view->operations[1].numbers;
    CHECK(bytes_at(modes, "table", {1}, {255}));
    CHECK(bytes_at(numbers, "blob", {2, 2}, raw));
    CHECK(bytes_at(numbers, "solver/state", {4}, raw));
    CHECK(bytes_at(numbers, "none", {0, 3}, {}));

    // Dictionaries built through the C interface: bytes in both operations.
    // Signed bytes other than 0 and 1 are not booleans, and nothing is written.
    const int64_t four[] = {4};
    gamut_tree* a = nullptr;
    gamut_tree* b = nullptr;
    CHECK(gamut_tree_new(&a, &err) == 0 && gamut_tree_new(&b, &err) == 0);
    CHECK(gamut_tree_set_array(a, "nested/bytes", GAMUT_UINT8, raw.data(), 4, 1, four, &err) == 0);
    CHECK(gamut_tree_set_array(b, "bytes", GAMUT_UINT8, raw.data(), 4, 1, four, &err) == 0);
    gamut_exchange_operation ops[] = {view->operations[0], view->operations[1]};
    ops[0].numbers = a;
    ops[1].numbers = b;
    auto spec = *view;
    spec.operations = ops;
    const std::string refused = scratch.file("refused.nc");
    const unsigned char not_booleans[] = {128, 255};
    for (const unsigned char value : not_booleans) {
      gamut_tree* flags = nullptr;
      const unsigned char stored[] = {0, value};
      const int64_t two[] = {2};
      CHECK(gamut_tree_new(&flags, &err) == 0);
      CHECK(gamut_tree_set_array(flags, "flags", GAMUT_INT8, stored, 2, 1, two, &err) == 0);
      ops[1].numbers = flags;
      CHECK(gamut_exchange_create_contract(&spec, refused.c_str(), &err) != 0 &&
            std::string(err.rule) == "E18");
      CHECK(!std::filesystem::exists(refused));
      gamut_tree_free(flags);
    }
    ops[1].numbers = b;
    const std::string copy = scratch.file("copy.nc");
    CHECK(gamut_exchange_create_contract(&spec, copy.c_str(), &err) == 0);
    gamut_tree_free(a);
    gamut_tree_free(b);
    auto expected = c;
    Dict nested;
    nested["bytes"] = Value::numbers(DType::UInt8, {4}, raw);
    expected.operations.at("modes").numbers = {{"nested", Value::dict(nested)}};
    expected.operations.at("stiffness").numbers = {{"bytes", Value::numbers(DType::UInt8, {4}, raw)}};
    CHECK(ex::same_contract(expected, ex::read_contract(copy)));

    // The original writer takes an operation's numbers only without bytes.
    const std::string original = scratch.file("original.gamut");
    gamut_file* f = nullptr;
    gamut_tree* plain = nullptr;
    const char* reads[] = {"x"};
    CHECK(gamut_create_model(original.c_str(), "tests", nullptr, nullptr, &f, &err) == 0);
    CHECK(gamut_declare_parameter(f, "x", "design", "1", GAMUT_FLOAT64, 1, 0.0, 1.0, "", &err) ==
          0);
    CHECK(gamut_declare_result(f, "y", "scalar", "1", GAMUT_FLOAT64, "", "", 0, 0.0, "", "", "",
                               "", -1, "fit", "y", &err) == 0);
    for (const gamut_tree* t : {modes, numbers}) {
      CHECK(gamut_add_model(f, "fit", "linear", reads, 1, t, "", &err) != 0 &&
            std::string(err.rule) == "E18");
    }
    CHECK(gamut_tree_new(&plain, &err) == 0);
    CHECK(gamut_add_model(f, "fit", "linear", reads, 1, plain, "", &err) == 0);
    gamut_tree_free(plain);
    CHECK(gamut_close(f, &err) == 0);
  }
  gamut_exchange_contract_release(handle);

  // A byte attribute is not data.
  const std::string scalar = scratch.file("scalar.nc");
  std::filesystem::copy_file(path, scalar);
  {
    auto file = gamut_core::internal::File::open_write(scalar);
    gamut_core::internal::Id group(
        H5Gopen2(file.get(), "/gamut_operators/stiffness/data", H5P_DEFAULT));
    gamut_core::internal::Id space(H5Screate(H5S_SCALAR));
    gamut_core::internal::Id attr(
        H5Acreate2(group.get(), "byte", H5T_STD_U8LE, space.get(), H5P_DEFAULT, H5P_DEFAULT));
    const unsigned char value = 255;
    CHECK(attr.valid() && H5Awrite(attr.get(), H5T_NATIVE_UCHAR, &value) >= 0);
  }
  CHECK(outcome([&] { ex::read_contract(scalar); }) == "X4");
}

// --- fields on fixed supports -------------------------------------------------
// One operation takes a field on one boundary, a profile at three stations
// and a speed, in that order, and gives a field on a second boundary of the
// same length and a scalar heat flux. The boundaries' site IDs are distinct
// and unsorted, and two exceed 2^53. Nothing but the bindings says which
// field is taken and which is given.
const std::int64_t kBig = 9007199254740993LL;  // 2^53 + 1, not a double

ex::Support boundary(const std::string& name, const std::string& units,
                     const std::vector<std::int64_t>& ids, const std::vector<double>& points) {
  ex::Support s;
  s.name = name;
  s.units = units;
  s.site_ids = ids;
  s.points = points;
  return s;
}

ex::Quantity field(const std::string& name, const std::string& units, const std::string& support,
                   ex::Association association = ex::Association::Node,
                   const std::vector<std::string>& axes = {}) {
  ex::Quantity q = result_quantity(name, units, axes);
  q.association = association;
  q.support = support;
  return q;
}

// Two line cells over the three sites of `s`, as given.
void add_lines(ex::Support& s, const std::vector<std::int64_t>& ids) {
  const auto& v = s.site_ids;
  s.cells = ex::Cells{ids, {3, 3}, {0, 2, 4}, {v[0], v[1], v[1], v[2]}};
}

ex::Contract coupled() {
  ex::Contract c;
  ex::Study& s = c.layout;
  s.metadata.file_id = "duct-wall";
  s.metadata.revision = 2;
  s.metadata.marking = "Example marking";
  s.supports = {boundary("inlet_wall", "m", {kBig, 4, 17}, {0.0, 0.1, 0.5, 0.1, 1.0, 0.1}),
                boundary("outlet_wall", "mm", {12, kBig + 2, 3}, {0, -0.0, 500, 0, 1000, 0})};
  ex::Axis station;
  station.name = "station";
  station.units = "m";
  station.coordinates = {0, 0.5, 1};
  s.axes = {station};
  ex::Quantity profile = input_quantity("pressure", "Pa", 9e4, 2e5, ex::kConditionRole);
  profile.axes = {"station"};
  s.quantities = {field("wall_temperature", "K", "inlet_wall"), profile,
                  input_quantity("speed", "m/s", 0.5, 30),
                  field("outlet_temperature", "K", "outlet_wall"),
                  result_quantity("heat_flux", "W/m2")};
  ex::Operation op;
  op.type = "vendor.conjugate/1";
  op.inputs = {"wall_temperature", "pressure", "speed"};
  op.outputs = {{"outlet_temperature", "T"}, {"heat_flux", "q"}};
  op.numbers["coefficients"] = packed<double>(DType::Float64, {3}, {0.25, -0.0, 1.5});
  c.operations = {{"conduct", op}};
  return c;
}

template <class F>
std::string fields_checked(F f) {
  ex::Contract c = coupled();
  f(c);
  return outcome([&] { ex::validate_contract(c); });
}

ex::Operation& conduct(ex::Contract& c) { return c.operations.at("conduct"); }

ex::Support& support(ex::Contract& c, const std::string& name) {
  for (ex::Support& s : c.layout.supports) {
    if (s.name == name) return s;
  }
  throw gamut_core::Error("", "the example has no support " + name);
}

void test_fields_valid() {
  CHECK(fields_checked([](ex::Contract&) {}) == "ok");
  // Another operation shares the taken field and the speed, in its own order.
  CHECK(fields_checked([](ex::Contract& c) {
          c.layout.quantities.push_back(result_quantity("drag", "N"));
          ex::Operation drag;
          drag.type = "vendor.drag/1";
          drag.inputs = {"speed", "wall_temperature"};
          drag.outputs = {{"drag", "D"}};
          c.operations["drag"] = drag;
        }) == "ok");
  // Several fields on one support, taken and given.
  CHECK(fields_checked([](ex::Contract& c) {
          c.layout.quantities.push_back(field("wall_heat", "W/m2", "inlet_wall"));
          c.layout.quantities.push_back(field("outlet_pressure", "Pa", "outlet_wall"));
          conduct(c).inputs.push_back("wall_heat");
          conduct(c).outputs["outlet_pressure"] = "p";
        }) == "ok");
  // Vector components are taken by their own names.
  const auto velocity = [](ex::Contract& c) {
    ex::Quantity u = field("u", "m/s", "inlet_wall");
    ex::Quantity v = field("v", "m/s", "inlet_wall");
    u.component = {"velocity", "x"};
    v.component = {"velocity", "y"};
    c.layout.quantities.push_back(u);
    c.layout.quantities.push_back(v);
    conduct(c).inputs.push_back("u");
    conduct(c).inputs.push_back("v");
  };
  CHECK(fields_checked(velocity) == "ok");
  // A given field's uncertainty and derivative, the latter with respect to a
  // scalar input the same operation takes.
  CHECK(fields_checked([](ex::Contract& c) {
          ex::Quantity spread = field("outlet_temperature_std", "K", "outlet_wall");
          spread.relation.of = "outlet_temperature";
          spread.relation.statistic = ex::kStdStatistic;
          ex::Quantity slope = field("outlet_temperature_dspeed", "1", "outlet_wall");
          slope.relation.of = "outlet_temperature";
          slope.relation.with_respect_to = "speed";
          c.layout.quantities.push_back(spread);
          c.layout.quantities.push_back(slope);
          conduct(c).outputs["outlet_temperature_std"] = "T";
          conduct(c).outputs["outlet_temperature_dspeed"] = "dT";
        }) == "ok");
}

void test_fields_refused() {
  const auto spare = [](ex::Contract& c) {
    c.layout.quantities.push_back(field("spare", "K", "inlet_wall"));
  };
  // A field neither taken nor given, and the example's own fields unbound.
  CHECK(fields_checked(spare) == "M6");
  CHECK(fields_checked([](ex::Contract& c) { conduct(c).outputs.erase("outlet_temperature"); }) ==
        "M6");
  CHECK(fields_checked([](ex::Contract& c) { conduct(c).inputs.erase(conduct(c).inputs.begin()); }) ==
        "M6");
  // Taken and given: by the same operation, or through a chain.
  CHECK(fields_checked([](ex::Contract& c) { conduct(c).inputs.push_back("outlet_temperature"); }) ==
        "M6");
  CHECK(fields_checked([](ex::Contract& c) { conduct(c).outputs["wall_temperature"] = "w"; }) ==
        "M6");
  CHECK(fields_checked([](ex::Contract& c) {
          c.layout.quantities.push_back(result_quantity("drag", "N"));
          ex::Operation post;
          post.type = "vendor.post/1";
          post.inputs = {"outlet_temperature"};
          post.outputs = {{"drag", "D"}};
          c.operations["post"] = post;
        }) == "M6");
  // Two producers of one field; a row input or result on the wrong side.
  CHECK(fields_checked([](ex::Contract& c) {
          c.operations["again"] = conduct(c);
        }) == "M6");
  CHECK(fields_checked([](ex::Contract& c) { conduct(c).outputs["speed"] = "s"; }) == "M6");
  CHECK(fields_checked([](ex::Contract& c) { conduct(c).inputs.push_back("heat_flux"); }) ==
        "M6");
  // A relationship and its target are given: neither is taken.
  CHECK(fields_checked([](ex::Contract& c) {
          ex::Quantity spread = field("wall_temperature_std", "K", "inlet_wall");
          spread.relation.of = "wall_temperature";
          spread.relation.statistic = ex::kStdStatistic;
          c.layout.quantities.push_back(spread);
          conduct(c).outputs["wall_temperature_std"] = "w";
        }) == "M6");
  CHECK(fields_checked([](ex::Contract& c) {
          ex::Quantity spread = field("outlet_temperature_std", "K", "outlet_wall");
          spread.relation.of = "outlet_temperature";
          spread.relation.statistic = ex::kStdStatistic;
          c.layout.quantities.push_back(spread);
          conduct(c).inputs.push_back("outlet_temperature_std");
        }) == "M6");
  // A derivative with respect to an input its operation does not take, and
  // with respect to what is not a scalar input (the study's own rule).
  const auto slope = [](const std::string& wrt) {
    return [wrt](ex::Contract& c) {
      ex::Quantity d = field("outlet_temperature_d", "1", "outlet_wall");
      d.relation.of = "outlet_temperature";
      d.relation.with_respect_to = wrt;
      c.layout.quantities.push_back(d);
      conduct(c).outputs["outlet_temperature_d"] = "d";
    };
  };
  CHECK(fields_checked(slope("speed")) == "ok");
  CHECK(fields_checked([&](ex::Contract& c) {
          slope("speed")(c);
          conduct(c).inputs.pop_back();  // speed, still taken by another
          c.layout.quantities.push_back(result_quantity("drag", "N"));
          ex::Operation drag;
          drag.type = "vendor.drag/1";
          drag.inputs = {"speed"};
          drag.outputs = {{"drag", "D"}};
          c.operations["drag"] = drag;
        }) == "M6");
  CHECK(fields_checked(slope("pressure")) == "X3");
  CHECK(fields_checked(slope("wall_temperature")) == "X3");
  // Bad names: a binding to nothing, a vector's name in place of its
  // components, a field on a support the layout lacks.
  CHECK(fields_checked([](ex::Contract& c) { conduct(c).inputs.push_back("nowhere"); }) == "M6");
  CHECK(fields_checked([](ex::Contract& c) { conduct(c).outputs["nowhere"] = "n"; }) == "M6");
  CHECK(fields_checked([](ex::Contract& c) {
          ex::Quantity u = field("u", "m/s", "inlet_wall");
          u.component = {"velocity", "x"};
          c.layout.quantities.push_back(u);
          conduct(c).inputs.push_back("u");
          conduct(c).inputs.push_back("velocity");
        }) == "M6");
  CHECK(fields_checked([](ex::Contract& c) {
          c.layout.quantities.push_back(field("ghost", "K", "nowhere"));
          conduct(c).inputs.push_back("ghost");
        }) == "X3");
  // A field an operation takes may have a role with its limits, from version
  // 3.1 on; a field it gives has none.
  const auto ranged = [](const char* name) {
    return [name](ex::Contract& c) {
      quantity(c, name).role = ex::kConditionRole;
      quantity(c, name).lower = 200;
      quantity(c, name).upper = 400;
    };
  };
  CHECK(fields_checked(ranged("wall_temperature")) == (gamut_test::g_for_3_0 ? "X2" : "ok"));
  CHECK(fields_checked(ranged("outlet_temperature")) == (gamut_test::g_for_3_0 ? "X2" : "M6"));
  CHECK(fields_checked([](ex::Contract& c) {
          quantity(c, "wall_temperature").role = ex::kConditionRole;
        }) == "M6");
  // A field keeps the study's rules: no precision declaration here, and no
  // observation.
  CHECK(fields_checked([](ex::Contract& c) { quantity(c, "outlet_temperature").round_bits = 20; }) ==
        "M6");
  CHECK(fields_checked([](ex::Contract& c) { c.layout.rows = {1}; }) == "M6");
  CHECK(fields_checked([](ex::Contract& c) {
          quantity(c, "wall_temperature").values = std::vector<double>{300, 301, 302};
        }) == "X5");
}

void test_supports_refused() {
  // A support without a field, even one whose study representation is
  // incomplete, or without sites.
  CHECK(fields_checked([](ex::Contract& c) {
          c.layout.supports.push_back(boundary("unused", "m", {1}, {}));
        }) == "M6");
  CHECK(fields_checked([](ex::Contract& c) { support(c, "inlet_wall").site_ids.edit().clear(); }) ==
        "M6");
  // Geometry a row selects has no meaning without rows.
  for (const ex::SupportKind kind : {ex::SupportKind::Moving, ex::SupportKind::Changing}) {
    CHECK(fields_checked([kind](ex::Contract& c) { support(c, "inlet_wall").kind = kind; }) ==
          "M6");
  }
  // Relations between sites and labels on them stay out of a contract.
  CHECK(fields_checked([](ex::Contract& c) {
          c.layout.correspondences.push_back(
              {"seam", "inlet_wall", "outlet_wall", {kBig}, {kBig + 2}});
        }) == "M6");
  CHECK(fields_checked([](ex::Contract& c) {
          ex::MeshLabel m;
          m.name = "zone";
          m.support = "inlet_wall";
          m.codes = {1, 1, 2};
          c.layout.mesh_labels.push_back(m);
        }) == "M6");
  // The study still checks site identity and coordinate units.
  CHECK(fields_checked([](ex::Contract& c) { support(c, "inlet_wall").site_ids.edit()[1] = kBig; }) ==
        "X7");
  CHECK(fields_checked([](ex::Contract& c) { support(c, "outlet_wall").units = ""; }) == "X9");
}

void test_fields_storage() {
  const gamut_test::ScratchDir scratch("exchange_fields");
  const std::string path = scratch.file("coupled.nc");
  ex::Contract c = coupled();
  // The same contract can also bind cell fields with an extra axis.
  add_lines(support(c, "inlet_wall"), {5, 1});
  add_lines(support(c, "outlet_wall"), {7, 2});
  c.layout.quantities.push_back(
      field("inlet_flux", "W/m2", "inlet_wall", ex::Association::Cell));
  c.layout.quantities.push_back(
      field("face_flux", "W/m2", "outlet_wall", ex::Association::Cell, {"station"}));
  conduct(c).inputs.push_back("inlet_flux");
  conduct(c).outputs["face_flux"] = "qf";
  ex::publish_contract(c, path, nullptr, 0);
  const ex::Contract back = ex::read_contract(path);
  CHECK(ex::same_contract(c, gamut_test::without_places(back)));

  const auto* flux = back.layout.find_quantity("face_flux");
  CHECK(flux && flux->association == ex::Association::Cell && flux->support == "outlet_wall" &&
        flux->axes == std::vector<std::string>{"station"});
  const auto* wall = back.layout.find_support("outlet_wall");
  CHECK(wall && wall->cells && (wall->cells->ids == std::vector<std::int64_t>{7, 2}));

  // Equal lengths do not make inputs or sites interchangeable.
  ex::Contract changed = c;
  std::swap(conduct(changed).inputs[0], conduct(changed).inputs[2]);
  CHECK(!ex::same_contract(c, changed));
  changed = c;
  auto& inlet_ids = support(changed, "inlet_wall").site_ids.edit();
  std::swap(inlet_ids[0], inlet_ids[2]);
  CHECK(!ex::same_contract(c, changed));

  // Through C: the support behind each field, and a copy of the whole view.
  gamut_error err{};
  int reader = 0;
  CHECK(gamut_exchange_identify(path.c_str(), &reader, &err) == 0 &&
        reader == GAMUT_EXCHANGE_CONTRACT);
  gamut_exchange_contract* handle = nullptr;
  const gamut_exchange_contract_spec* view = nullptr;
  CHECK(gamut_exchange_open_contract(path.c_str(), &handle, &err) == 0);
  CHECK(gamut_exchange_contract_view(handle, &view, &err) == 0);
  if (view) {
    int64_t n = 0, index = -1, sites = 0;
    CHECK(gamut_exchange_count(view->layout, GAMUT_EXCHANGE_SUPPORTS, &n, &err) == 0 && n == 2);
    CHECK(gamut_exchange_find(view->layout, GAMUT_EXCHANGE_SUPPORTS, "outlet_wall", &index,
                              &err) == 0);
    char name[64], units[64];
    CHECK(gamut_exchange_support(view->layout, index, name, sizeof name, units, sizeof units,
                                 &sites, &err) == 0);
    CHECK(std::string(units) == "mm" && sites == 3);
    int64_t ids[3] = {};
    double points[6] = {};
    CHECK(gamut_exchange_support_sites(view->layout, index, ids, 3, points, 6, &err) == 0);
    CHECK(ids[0] == 12 && ids[1] == kBig + 2 && ids[2] == 3);
    CHECK(points[2] == 500 && std::signbit(points[1]));
    CHECK(view->n_operations == 1 && view->operations[0].n_inputs == 4 &&
          std::string(view->operations[0].inputs[0]) == "wall_temperature");
    const std::string copy = scratch.file("copy.nc");
    CHECK(gamut_exchange_create_contract(view, copy.c_str(), &err) == 0);
    CHECK(ex::same_contract(c, gamut_test::without_places(ex::read_contract(copy))));
  }
  gamut_exchange_contract_release(handle);
  CHECK(outcome([&] { ex::read_study(path); }) == "M1");
}

}  // namespace

int main() {
  test_storage();
  test_bytes();
  test_valid();
  test_parameterless();
  test_ordered_inputs();
  test_layout_shape();
  test_layout_refusals();
  test_binding_refusals();
  test_limits();
  test_data_entries();
  test_data_bytes();
  test_equality();
  test_fields_valid();
  test_fields_refused();
  test_supports_refused();
  test_fields_storage();
  std::printf("exchange_contract_tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
