// Preparing a prediction from a model contract: the inputs every operation
// takes, matched in a query by declaration and selected for the requested
// rows in the caller's order, before any evaluator runs. Nothing is read
// from or written to a file.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <numeric>
#include <optional>
#include <string>
#include <vector>

#include "contract.hpp"
#include "request.hpp"
#include "study.hpp"
#include "types.hpp"

namespace {

namespace ex = gamut_core::exchange;
using gamut_core::DType;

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

const double kNan = std::numeric_limits<double>::quiet_NaN();
const float kNanF = std::numeric_limits<float>::quiet_NaN();

// --- pieces -------------------------------------------------------------------

template <class T>
T& item(std::vector<T>& items, const std::string& name) {
  for (T& x : items) {
    if (x.name == name) return x;
  }
  throw gamut_core::Error("", "the fixture has no " + name);
}

template <class T>
void drop(std::vector<T>& items, const std::string& name) {
  for (auto i = items.begin(); i != items.end(); ++i) {
    if (i->name == name) {
      items.erase(i);
      return;
    }
  }
}

template <class T>
std::vector<std::string> names(const std::vector<T>& items) {
  std::vector<std::string> out;
  for (const T& x : items) out.push_back(x.name);
  return out;
}

ex::Axis station() {
  ex::Axis a;
  a.name = "station";
  a.units = "m";
  a.coordinates = {0, 0.5, 1};
  return a;
}

ex::Support support(const std::string& name, std::vector<std::int64_t> ids,
                    std::vector<double> points) {
  ex::Support s;
  s.name = name;
  s.units = "m";
  s.site_ids = std::move(ids);
  s.points = std::move(points);
  return s;
}

// The wall: three sites and one triangle on them.
ex::Support wall() {
  ex::Support s = support("wall", {1, 2, 3}, {0, 0, 1, 0, 0, 1});
  ex::Cells c;
  c.ids = {7};
  c.types = {5};
  c.offsets = {0, 3};
  c.node_ids = {1, 2, 3};
  s.cells = c;
  return s;
}

ex::Support inlet() { return support("inlet", {10, 11, 12}, {0, 0, 0, 1, 0, 2}); }

ex::Quantity quantity(const std::string& name, const std::string& units,
                      DType dtype = DType::Float64) {
  ex::Quantity q;
  q.name = name;
  q.units = units;
  q.values = ex::QuantityValues::none(dtype);
  return q;
}

ex::Quantity input(const std::string& name, const std::string& units, const std::string& role,
                   double lower, double upper, DType dtype = DType::Float64) {
  ex::Quantity q = quantity(name, units, dtype);
  q.role = role;
  q.lower = lower;
  q.upper = upper;
  return q;
}

ex::Quantity field(const std::string& name, const std::string& units, ex::Association a,
                   const std::string& on, DType dtype = DType::Float64) {
  ex::Quantity q = quantity(name, units, dtype);
  q.association = a;
  q.support = on;
  return q;
}

ex::RowLabel category(const std::string& name, const std::vector<std::string>& categories,
                      std::vector<std::int64_t> codes = {}) {
  ex::RowLabel l;
  l.name = name;
  l.role = ex::kCategoricalRole;
  l.categories = categories;
  l.codes = std::move(codes);
  return l;
}

// --- the example --------------------------------------------------------------
// A duct surrogate of two operations taking inputs of every kind, some
// shared, in different orders: "a" takes a station profile, the scalar
// load, the material and the float32 inflow at the inlet's sites, and gives
// the deflection by mode; "b" takes the heat on the wall's one cell, the
// material, the load, the wall temperature at its sites and an int64
// temperature, and gives the outflow at the outlet. The thickness is a
// constant taken by neither.
ex::Contract duct() {
  ex::Contract c;
  ex::Study& s = c.layout;
  s.metadata.file_id = "duct-surrogate";
  s.metadata.revision = 2;
  s.metadata.marking = "internal";
  ex::Axis mode;
  mode.name = "mode";
  mode.kind = ex::AxisKind::Labels;
  mode.labels = {"bend", "twist"};
  s.axes = {station(), mode};
  s.supports = {inlet(), wall(), support("outlet", {0, 1, 2}, {5, 0, 5, 1, 5, 2})};
  ex::Quantity profile = input("profile", "K", ex::kConditionRole, 200, 400);
  profile.axes = {"station"};
  ex::Quantity deflection = quantity("deflection", "m");
  deflection.axes = {"mode"};
  ex::Quantity thickness = quantity("thickness", "m");
  thickness.association = ex::Association::Constant;
  thickness.values = std::vector<double>{0.02};
  s.quantities = {input("load", "N", ex::kDesignRole, 0, 1000),
                  profile,
                  input("temperature", "K", ex::kConditionRole, 250, 350, DType::Int64),
                  field("inflow", "m/s", ex::Association::Node, "inlet", DType::Float32),
                  field("wall_t", "K", ex::Association::Node, "wall"),
                  field("heat", "W", ex::Association::Cell, "wall"),
                  deflection,
                  field("outflow", "m/s", ex::Association::Node, "outlet"),
                  thickness};
  s.labels = {category("material", {"steel", "aluminium"})};

  ex::Operation a;
  a.type = "duct.a/1";
  a.inputs = {"profile", "load", "material", "inflow"};
  a.outputs = {{"deflection", "mean"}};
  ex::Operation b;
  b.type = "duct.b/1";
  b.inputs = {"heat", "material", "load", "wall_t", "temperature"};
  b.outputs = {{"outflow", "q"}};
  c.operations = {{"a", a}, {"b", b}};
  return c;
}

// Four runs of the duct. The load is plain values; the profile declares
// the model's role and limits. Row 43 misses an inflow value. Beside the
// inputs: a support with the inlet's sites and points under another name,
// an axis with the station's positions under another name, the namesake of
// a result in other units missing a value, another result missing one and a
// split label. It has neither the outlet nor the outflow.
ex::Study runs() {
  ex::Study s;
  s.metadata.file_id = "duct-runs";
  s.metadata.revision = 5;
  s.metadata.marking = "internal";
  s.rows = {40, 41, 42, 43};
  ex::Axis other = station();
  other.name = "other";
  s.axes = {station(), other};
  ex::Support probe = inlet();
  probe.name = "probe";
  s.supports = {inlet(), wall(), probe};

  ex::Quantity load = quantity("load", "N");
  load.values = std::vector<double>{100, 200, 300, 400};
  ex::Quantity profile = input("profile", "K", ex::kConditionRole, 200, 400);
  profile.axes = {"station"};
  profile.values =
      std::vector<double>{250, 260, 270, 251, 261, 271, 252, 262, 272, 253, 263, 273};
  ex::Quantity temperature = quantity("temperature", "K", DType::Int64);
  temperature.values = std::vector<std::int64_t>{300, 301, 9007199254740993LL, 302};
  ex::Quantity inflow = field("inflow", "m/s", ex::Association::Node, "inlet", DType::Float32);
  inflow.values = std::vector<float>{1, 2, 3, 4, 5, 6, 7, -0.0f, 9, kNanF, 11, 12};
  inflow.reasons = {0, 0, 0, 0, 0, 0, 0, 0, 0, ex::kFailed, 0, 0};
  ex::Quantity wall_t = field("wall_t", "K", ex::Association::Node, "wall");
  wall_t.values = std::vector<double>{300, 301, 302, 310, 311, 312, 320, 321, 322, 330, 331, 332};
  ex::Quantity heat = field("heat", "W", ex::Association::Cell, "wall");
  heat.values = std::vector<double>{1.5, 2.5, 3.5, 4.5};
  ex::Quantity deflection = quantity("deflection", "Pa");
  deflection.values = std::vector<double>{kNan, 1, 2, 3};
  deflection.reasons = {ex::kNotObserved, 0, 0, 0};
  ex::Quantity noise = quantity("noise", "N");
  noise.values = std::vector<double>{0.1, kNan, 0.3, 0.4};
  noise.reasons = {0, ex::kWithheld, 0, 0};
  s.quantities = {load, profile, temperature, inflow, wall_t, heat, deflection, noise};

  ex::RowLabel split = category("split", {"train", "test"}, {0, 0, 1, 1});
  split.role = ex::kSplitRole;
  s.labels = {category("material", {"steel", "aluminium"}, {0, 1, 1, 0}), split};
  return s;
}

// The outcome of validating the runs after `change`, then requesting `rows`
// of them from the duct. A change that leaves no valid study shows as its X
// rule.
template <class F>
std::string prepared(F change, const std::vector<std::int64_t>& rows = {42, 40}) {
  ex::Study query = runs();
  change(query);
  return outcome([&] {
    ex::validate(query);
    ex::select_inputs(duct(), query, rows);
  });
}

// --- tests ----------------------------------------------------------------------

// One selection for both operations, in the caller's row order, of the
// inputs alone, each with the model's declaration and the query's bits.
void test_selection() {
  const ex::Contract model = duct();
  const ex::Study query = runs();
  CHECK(outcome([&] { ex::validate_contract(model); }) == "ok");
  CHECK(outcome([&] { ex::validate(query); }) == "ok");
  ex::Study in;
  CHECK(outcome([&] { in = ex::select_inputs(model, query, {42, 40}); }) == "ok");
  CHECK((in.rows == std::vector<std::int64_t>{42, 40}));
  // The sources' identities stay apart from the selection.
  CHECK(!in.metadata.file_id && !in.metadata.revision && !in.metadata.parent_revision);
  CHECK(in.metadata.marking == std::optional<std::string>("internal"));
  CHECK(!in.attribution);
  CHECK((names(in.quantities) == std::vector<std::string>{"load", "profile", "temperature",
                                                          "inflow", "wall_t", "heat",
                                                          "thickness"}));
  CHECK((names(in.supports) == std::vector<std::string>{"inlet", "wall"}));
  CHECK((names(in.axes) == std::vector<std::string>{"station"}));
  CHECK((names(in.labels) == std::vector<std::string>{"material"}));
  for (const auto& op : model.operations) {
    for (const std::string& name : op.second.inputs) {
      CHECK(in.find_quantity(name) != nullptr || in.find_label(name) != nullptr);
    }
  }
  for (const ex::Quantity& q : in.quantities) CHECK(q.reasons.empty());

  // Plain query values fill the declared input, which keeps the model's
  // role and limits.
  const ex::Quantity& load = *in.find_quantity("load");
  CHECK(load.role == ex::kDesignRole && load.lower == 0.0 && load.upper == 1000.0);
  CHECK((*load.values.as<double>() == std::vector<double>{300, 100}));
  CHECK((*in.find_quantity("profile")->values.as<double>() ==
         std::vector<double>{252, 262, 272, 250, 260, 270}));
  // No value is judged against the limits.
  CHECK((*in.find_quantity("temperature")->values.as<std::int64_t>() ==
         std::vector<std::int64_t>{9007199254740993LL, 300}));
  const auto* inflow = in.find_quantity("inflow")->values.as<float>();
  CHECK(inflow != nullptr && ex::same_bits(*inflow, std::vector<float>{7, -0.0f, 9, 1, 2, 3}));
  CHECK((*in.find_quantity("wall_t")->values.as<double>() ==
         std::vector<double>{320, 321, 322, 300, 301, 302}));
  CHECK((*in.find_quantity("heat")->values.as<double>() == std::vector<double>{3.5, 1.5}));
  const ex::Support& on_wall = *in.find_support("wall");
  CHECK(on_wall.cells && (on_wall.cells->node_ids == std::vector<std::int64_t>{1, 2, 3}));
  const ex::RowLabel& material = *in.find_label("material");
  CHECK((material.codes == std::vector<std::int64_t>{1, 0}));
  CHECK((material.categories == std::vector<std::string>{"steel", "aluminium"}));
  CHECK((*in.find_quantity("thickness")->values.as<double>() == std::vector<double>{0.02}));

  // A caller reads it as any study.
  CHECK(outcome([&] { ex::validate(in); }) == "ok");
  CHECK(outcome([&] {
          const ex::Block b = ex::select_block(in, *in.find_quantity("inflow"), {40}, {});
          if (b.shape.size.values() != 3) throw gamut_core::Error("", "three sites");
        }) == "ok");
}

// What looks like a result is never read: a namesake in other units
// missing a requested value, another result, or none at all.
void test_results_ignored() {
  CHECK(prepared([](ex::Study&) {}) == "ok");
  CHECK(prepared([](ex::Study& q) { drop(q.quantities, "deflection"); }) == "ok");
  CHECK(prepared([](ex::Study& q) {
          ex::Quantity outflow = field("outflow", "K", ex::Association::Node, "inlet");
          outflow.values = std::vector<double>(12, kNan);
          outflow.reasons.assign(12, ex::kUnspecified);
          q.quantities.push_back(outflow);
        }) == "ok");
}

void test_sources_and_rows() {
  CHECK(prepared([](ex::Study& q) {
          q.metadata.file_id.reset();
          q.metadata.revision.reset();
        }) == "P1");
  CHECK(prepared([](ex::Study& q) {
          q.metadata.file_id = "duct-surrogate";
          q.metadata.revision = 2;
        }) == "P1");
  // The model's file_id at another revision is another artifact.
  CHECK(prepared([](ex::Study& q) { q.metadata.file_id = "duct-surrogate"; }) == "ok");
  CHECK(prepared([](ex::Study& q) { q.metadata.marking.reset(); }) == "P4");
  CHECK(prepared([](ex::Study& q) { q.metadata.marking = "internal "; }) == "P4");

  const auto same = [](ex::Study&) {};
  CHECK(prepared(same, {}) == "P3");
  CHECK(prepared(same, {40, 40}) == "P3");
  CHECK(prepared(same, {44}) == "P3");
  // Row 43 misses an inflow value; requested, it is refused, unrequested
  // it stops nothing.
  CHECK(prepared(same, {41, 43}) == "P8");
  CHECK(prepared(same, {40, 41, 42}) == "ok");
}

// Supports and axes are matched by name and geometry, never by size, and
// never realigned.
void test_geometry() {
  CHECK(prepared([](ex::Study& q) { item(q.supports, "inlet").site_ids = {20, 21, 22}; }) ==
        "P2");
  CHECK(prepared([](ex::Study& q) { item(q.supports, "inlet").site_ids = {12, 11, 10}; }) ==
        "P2");
  CHECK(prepared([](ex::Study& q) { item(q.supports, "inlet").points[3] = 1.5; }) == "P2");
  CHECK(prepared([](ex::Study& q) { item(q.supports, "inlet").units = "mm"; }) == "P2");
  // Points compare by number: 0 and -0 are one position.
  CHECK(prepared([](ex::Study& q) { item(q.supports, "inlet").points[0] = -0.0; }) == "ok");
  // The same sites at the same points under another name, and the same
  // positions on another axis, are other inputs.
  CHECK(prepared([](ex::Study& q) { item(q.quantities, "inflow").support = "probe"; }) == "P2");
  CHECK(prepared([](ex::Study& q) { item(q.quantities, "profile").axes = {"other"}; }) == "P2");
  CHECK(prepared([](ex::Study& q) { item(q.axes, "station").coordinates = {0, 0.5, 2}; }) ==
        "P2");
  CHECK(prepared([](ex::Study& q) { item(q.axes, "station").coordinates = {0, 1, 0.5}; }) ==
        "P2");
  // Even a cyclic shift of a cell's sites, and another cell ID.
  CHECK(prepared([](ex::Study& q) { item(q.supports, "wall").cells->node_ids = {2, 3, 1}; }) ==
        "P2");
  CHECK(prepared([](ex::Study& q) { item(q.supports, "wall").cells->ids = {8}; }) == "P2");
  // Values per cell are not values per site.
  CHECK(prepared([](ex::Study& q) {
          ex::Quantity& heat = item(q.quantities, "heat");
          heat.association = ex::Association::Node;
          heat.values = std::vector<double>(12, 1.5);
        }) == "P2");
}

void test_declarations() {
  // Types and units are never converted.
  CHECK(prepared([](ex::Study& q) {
          ex::Quantity& inflow = item(q.quantities, "inflow");
          inflow.values = std::vector<double>(12, 1.0);
          inflow.reasons.clear();
        }) == "P2");
  CHECK(prepared([](ex::Study& q) { item(q.quantities, "load").units = "kN"; }) == "P2");
  CHECK(prepared([](ex::Study& q) { drop(q.quantities, "wall_t"); }) == "P2");
  // A declaration the query gives is the model's.
  const auto declare = [](std::string role, std::optional<double> lower,
                          std::optional<double> upper) {
    return [=](ex::Study& q) {
      ex::Quantity& load = item(q.quantities, "load");
      load.role = role;
      load.lower = lower;
      load.upper = upper;
    };
  };
  CHECK(prepared(declare(ex::kDesignRole, 0.0, 1000.0)) == "ok");
  CHECK(prepared(declare(ex::kDesignRole, std::nullopt, std::nullopt)) == "ok");
  CHECK(prepared(declare(ex::kConditionRole, std::nullopt, std::nullopt)) == "P2");
  CHECK(prepared(declare(ex::kDesignRole, 0.0, 999.0)) == "P2");
  CHECK(prepared(declare(ex::kDesignRole, -0.0, 1000.0)) == "P2");
  // Declarations a model's input does not carry are refused, never dropped.
  CHECK(prepared([](ex::Study& q) {
          item(q.quantities, "inflow").component = {"velocity", "x"};
        }) == "P2");
  CHECK(prepared([](ex::Study& q) { item(q.quantities, "inflow").round_bits = 10; }) == "P2");
  CHECK(prepared([](ex::Study& q) {
          ex::Relation r;
          r.of = "noise";
          r.statistic = ex::kStdStatistic;
          item(q.quantities, "load").relation = r;
        }) == "P2");
}

void test_labels() {
  CHECK(prepared([](ex::Study& q) {
          item(q.labels, "material").categories = {"aluminium", "steel"};
        }) == "P2");
  CHECK(prepared([](ex::Study& q) { item(q.labels, "material").dtype = DType::Int64; }) == "P2");
  CHECK(prepared([](ex::Study& q) { item(q.labels, "material").role = ex::kSplitRole; }) ==
        "P2");
  CHECK(prepared([](ex::Study& q) { drop(q.labels, "material"); }) == "P2");
}

// One operation taking one scalar, with no support, axis or label.
ex::Contract flow_fit() {
  ex::Contract c;
  c.layout.metadata.file_id = "flow-fit";
  c.layout.metadata.revision = 1;
  c.layout.quantities = {input("pressure", "Pa", ex::kDesignRole, 0, 1e6),
                         quantity("flow", "m3/s")};
  ex::Operation op;
  op.type = "vendor.solver/9";
  op.inputs = {"pressure"};
  op.outputs = {{"flow", "q"}};
  c.operations = {{"solve", op}};
  return c;
}

ex::Study flow_runs(std::size_t rows) {
  ex::Study s;
  s.metadata.file_id = "flow-runs";
  s.metadata.revision = 1;
  s.rows.resize(rows);
  std::iota(s.rows.begin(), s.rows.end(), std::int64_t(0));
  ex::Quantity pressure = quantity("pressure", "Pa");
  std::vector<double> values(rows);
  std::iota(values.begin(), values.end(), 1e5);
  pressure.values = values;
  // The result's namesake, of another type.
  ex::Quantity flow = quantity("flow", "m3/s", DType::Int64);
  flow.values = std::vector<std::int64_t>(rows, 1);
  s.quantities = {pressure, flow};
  return s;
}

// Prepared from sources that end with this call: the selection owns all it
// holds.
ex::Study flow_inputs() { return ex::select_inputs(flow_fit(), flow_runs(3), {2, 0}); }

void test_scalar_only() {
  ex::Study in;
  CHECK(outcome([&] { in = flow_inputs(); }) == "ok");
  CHECK(in.supports.empty() && in.axes.empty() && in.labels.empty());
  CHECK((names(in.quantities) == std::vector<std::string>{"pressure"}));
  CHECK((*in.quantities[0].values.as<double>() == std::vector<double>{1e5 + 2, 1e5}));
  CHECK(outcome([&] { ex::validate(in); }) == "ok");
}

// The whole domain, results included, is decided for the requested rows
// before anything is sized: a result over 2^24 bins fits 1 row and not 32,
// whatever the inputs hold.
void test_result_limits() {
  ex::Contract model = flow_fit();
  ex::Axis bins;
  bins.name = "bins";
  bins.kind = ex::AxisKind::Index;
  bins.length = ex::kMaxAxisLength;
  model.layout.axes = {bins};
  ex::Quantity spectrum = quantity("spectrum", "1");
  spectrum.axes = {"bins"};
  model.layout.quantities.push_back(spectrum);
  model.operations.at("solve").outputs["spectrum"] = "s";
  CHECK(outcome([&] { ex::validate_contract(model); }) == "ok");
  const ex::Study query = flow_runs(32);
  std::vector<std::int64_t> all(32);
  std::iota(all.begin(), all.end(), std::int64_t(0));
  CHECK(outcome([&] { ex::select_inputs(model, query, all); }) == "X11");
  ex::Study in;
  CHECK(outcome([&] { in = ex::select_inputs(model, query, {31}); }) == "ok");
  CHECK(in.axes.empty() && in.quantities.size() == 1);
}

}  // namespace

int main() {
  test_selection();
  test_results_ignored();
  test_sources_and_rows();
  test_geometry();
  test_declarations();
  test_labels();
  test_scalar_only();
  test_result_limits();
  std::printf("exchange_request_tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
