// Model contracts of gamut-draft/2: typed inputs and results declared by a
// study of no rows, and operations naming what each takes and gives, with a
// type and numbers the library never interprets. Validation and comparison
// are decided in the core, before writing and again on readback.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "contract.hpp"
#include "gamut/exchange.h"
#include "h5.hpp"
#include "model.hpp"
#include "scratch_dir.hpp"
#include "study.hpp"
#include "types.hpp"
#include "value.hpp"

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
  CHECK(!same_after([](ex::Contract& c) { c.layout.axes[0].coordinates.push_back(1.5); }));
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
  CHECK(outcome([&] { ex::read_model(path); }) == "M6");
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
  op.type = "other.id";
  CHECK(outcome([&] { ex::publish_contract(c, path, nullptr, 0); }) != "ok");
  CHECK(ex::read_contract(path).operations.at("stiffness").type == "fem.linear/2");

  const auto bad = scratch.file("bad.nc");
  op.inputs = {"frequency"};
  CHECK(outcome([&] { ex::publish_contract(c, bad, nullptr, 0); }) == "M6");
  CHECK(!std::filesystem::exists(bad));
}

}  // namespace

int main() {
  test_storage();
  test_valid();
  test_parameterless();
  test_ordered_inputs();
  test_layout_refusals();
  test_binding_refusals();
  test_limits();
  test_equality();
  std::printf("exchange_contract_tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
