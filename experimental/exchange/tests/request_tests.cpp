// Preparing a prediction from a model contract: the inputs every operation
// takes, matched in a query by declaration and selected for the requested
// rows in the caller's order, before any evaluator runs, and the answers
// matched to the results. The prediction is a study carrying its sources'
// identities and the operations' bindings, written, read back and refused
// when damaged.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <numeric>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "contract.hpp"
#include "gamut/exchange.h"
#include "h5.hpp"
#include "publish.hpp"
#include "request.hpp"
#include "revision.hpp"
#include "scratch_dir.hpp"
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
// the deflection by mode, its std under the same key and its derivative in
// the load; "b" takes the heat on the wall's one cell, the material, the
// load, the wall temperature at its sites and an int64 temperature, and
// gives the float32 outflow at the outlet, the flux on the wall's cell and
// an int64 cycle count. The thickness is a constant taken by neither.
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
  ex::Quantity spread = deflection;
  spread.name = "deflection_std";
  spread.relation.of = "deflection";
  spread.relation.statistic = ex::kStdStatistic;
  ex::Quantity slope = quantity("deflection_slope", "m/N");
  slope.axes = {"mode"};
  slope.relation.of = "deflection";
  slope.relation.with_respect_to = "load";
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
                  spread,
                  slope,
                  field("outflow", "m/s", ex::Association::Node, "outlet", DType::Float32),
                  field("flux", "W", ex::Association::Cell, "wall"),
                  quantity("cycles", "1", DType::Int64),
                  thickness};
  s.labels = {category("material", {"steel", "aluminium"})};

  ex::Operation a;
  a.type = "duct.a/1";
  a.repr = "duct surrogate, part a";
  a.inputs = {"profile", "load", "material", "inflow"};
  a.outputs = {{"deflection", "mean"}, {"deflection_std", "mean"}, {"deflection_slope", "slope"}};
  a.numbers["gain"] = gamut_core::internal::Value::real(2.5);
  ex::Operation b;
  b.type = "duct.b/1";
  b.inputs = {"heat", "material", "load", "wall_t", "temperature"};
  b.outputs = {{"outflow", "q"}, {"flux", "flux"}, {"cycles", "n"}};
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
// before anything is sized. A float64 result over 2^24 bins holds 2^28
// values for 16 rows, within the limit per quantity, and 2^31 bytes, which
// the rows and the other quantities take over the total; 14 rows fit, and
// the request holds the result's declaration, never 14 x 2^24 values.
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
  CHECK(16 * ex::kMaxAxisLength == ex::kMaxValues);
  CHECK(16 * ex::kMaxAxisLength * sizeof(double) == ex::kMaxTotalBytes);
  const ex::Study query = flow_runs(16);
  std::vector<std::int64_t> rows(16);
  std::iota(rows.begin(), rows.end(), std::int64_t(0));
  CHECK(outcome([&] { ex::select_inputs(model, query, rows); }) == "X11");
  rows.resize(14);
  ex::Study in;
  CHECK(outcome([&] { in = ex::select_inputs(model, query, rows); }) == "ok");
  CHECK(in.axes.empty() && in.quantities.size() == 1);
  CHECK(outcome([&] { const ex::Request r(model, query, rows, "flow-prediction", 1); }) == "ok");
}

// --- answers ----------------------------------------------------------------------

// Rows 42 and 40 of the runs requested from the duct, for a result of its
// own identity, from sources that end with this call.
ex::Request duct_request() { return ex::Request(duct(), runs(), {42, 40}, "duct-prediction", 1); }

template <class T>
ex::Borrowed<T> view(const std::vector<T>& v) {
  return {v.data(), v.size()};
}

// What an evaluator returns for the duct request.
struct Returned {
  std::vector<std::int64_t> rows = {42, 40};
  std::vector<std::int64_t> outlet = {0, 1, 2};
  std::vector<std::int64_t> cells = {7};
  std::vector<double> deflection = {0.25, -0.0, 0.5, 0.75};
  std::vector<double> spread = {0.01, 0.02, 0.03, 0.04};
  std::vector<double> slope = {1e-4, 2e-4, 3e-4, 4e-4};
  std::vector<float> outflow = {1.5f, -0.0f, 2.5f, 3.5f, 4.5f, 5.5f};
  std::vector<double> flux = {6.5, 7.5};
  std::vector<std::int64_t> cycles = {9007199254740993LL, -1};
};

// One answer per result, in the layout's order, viewing `r`.
std::vector<ex::Answer> answers(const Returned& r) {
  const ex::Dimension row{ex::DimensionRole::Row, "row", 2};
  const ex::Dimension mode{ex::DimensionRole::Axis, "mode", 2};
  return {{"deflection", "m", {row, mode}, {}, view(r.deflection)},
          {"deflection_std", "m", {row, mode}, {}, view(r.spread)},
          {"deflection_slope", "m/N", {row, mode}, {}, view(r.slope)},
          {"outflow", "m/s", {row, {ex::DimensionRole::Sites, "outlet", 3}}, view(r.outlet),
           view(r.outflow)},
          {"flux", "W", {row, {ex::DimensionRole::Cells, "wall", 1}}, view(r.cells), view(r.flux)},
          {"cycles", "1", {row}, {}, view(r.cycles)}};
}

// The outcome of answering `request` after `change`, which edits what is
// returned in place and the answers viewing it.
template <class F>
std::string answered(const ex::Request& request, F change) {
  Returned r;
  std::vector<ex::Answer> a = answers(r);
  change(r, a);
  return outcome([&] { request.answered(view(r.rows), a); });
}

// The request keeps the identities, the bindings and the selection, and
// none of the operations' numbers.
void test_request() {
  const ex::Request request = duct_request();
  const ex::Request::Identity& id = request.identity();
  CHECK(id.model_id == "duct-surrogate" && id.model_revision == 2);
  CHECK(id.query_id == "duct-runs" && id.query_revision == 5);
  CHECK(id.result_id == "duct-prediction" && id.result_revision == 1);
  CHECK(ex::same_study(request.inputs(), ex::select_inputs(duct(), runs(), {42, 40})));
  const ex::Contract model = duct();
  CHECK(request.operations().size() == model.operations.size());
  // A binding holds no repr or numbers.
  for (const auto& op : request.operations()) {
    CHECK(op.second == static_cast<const ex::Binding&>(model.operations.at(op.first)));
  }
  const auto made = [](const std::string& result_id, std::int64_t revision) {
    return outcome([&] { const ex::Request r(duct(), runs(), {42, 40}, result_id, revision); });
  };
  CHECK(made("duct-surrogate", 3) == "P5");
  CHECK(made("duct-runs", 6) == "P5");
  CHECK(made("duct-prediction", 0) == "X10");
}

// Every result once, by name, with the values as given, beside the inputs
// and the declarations the layout gives; the result's identity and the
// sources' claims beside the bindings alone.
void test_answer() {
  const ex::Request request = duct_request();
  const Returned r;
  ex::Study out;
  CHECK(outcome([&] { out = request.answered(view(r.rows), answers(r)); }) == "ok");
  CHECK((out.rows == std::vector<std::int64_t>{42, 40}));
  CHECK(out.metadata.file_id == std::optional<std::string>("duct-prediction") &&
        out.metadata.revision == std::optional<std::int64_t>(1) &&
        !out.metadata.parent_revision);
  CHECK(out.metadata.marking == std::optional<std::string>("internal"));
  CHECK(out.attribution && out.attribution->model_id == "duct-surrogate" &&
        out.attribution->model_revision == 2 && out.attribution->query_id == "duct-runs" &&
        out.attribution->query_revision == 5);
  CHECK(out.attribution && out.attribution->operations == request.operations());
  CHECK(out.attribution && out.attribution->op.empty() && out.attribution->input.empty() &&
        out.attribution->output.empty());
  CHECK((names(out.quantities) ==
         std::vector<std::string>{"load", "profile", "temperature", "inflow", "wall_t", "heat",
                                  "thickness", "deflection", "deflection_std", "deflection_slope",
                                  "outflow", "flux", "cycles"}));
  CHECK((names(out.supports) == std::vector<std::string>{"inlet", "wall", "outlet"}));
  CHECK((names(out.axes) == std::vector<std::string>{"station", "mode"}));
  CHECK((names(out.labels) == std::vector<std::string>{"material"}));
  // Bit for bit, in the declared type: -0 and 2^53 + 1 included.
  CHECK(ex::same_bits(*out.find_quantity("deflection")->values.as<double>(), r.deflection));
  const auto* outflow = out.find_quantity("outflow")->values.as<float>();
  CHECK(outflow != nullptr && ex::same_bits(*outflow, r.outflow));
  const auto* cycles = out.find_quantity("cycles")->values.as<std::int64_t>();
  CHECK(cycles != nullptr && *cycles == r.cycles);
  CHECK(out.find_quantity("deflection_std")->relation.statistic == ex::kStdStatistic);
  CHECK(out.find_quantity("deflection_slope")->relation.with_respect_to == "load");
  CHECK((out.find_axis("mode")->labels == std::vector<std::string>{"bend", "twist"}));
  CHECK(outcome([&] { ex::validate(out); }) == "ok");
  // Matched by name, whatever the answers' order.
  std::vector<ex::Answer> reversed = answers(r);
  std::reverse(reversed.begin(), reversed.end());
  CHECK(outcome([&] {
          if (!ex::same_study(request.answered(view(r.rows), reversed), out)) {
            throw gamut_core::Error("", "another study");
          }
        }) == "ok");
}

void test_answer_refused() {
  using Answers = std::vector<ex::Answer>;
  const ex::Request request = duct_request();
  // Every result once by its name; "mean" is an output key two share.
  CHECK(answered(request, [](Returned&, Answers& a) { a.pop_back(); }) == "P9");
  CHECK(answered(request, [](Returned&, Answers& a) { a.push_back(a[1]); }) == "P9");
  CHECK(answered(request, [](Returned&, Answers& a) { a[0].result = "mean"; }) == "P9");
  // The rows and each field's entities in the request's order, complete.
  CHECK(answered(request, [](Returned& r, Answers&) { std::swap(r.rows[0], r.rows[1]); }) == "P9");
  CHECK(answered(request, [](Returned& r, Answers&) { std::swap(r.outlet[0], r.outlet[1]); }) ==
        "P9");
  CHECK(answered(request, [](Returned&, Answers& a) { a[3].entities.size = 2; }) == "P9");
  CHECK(answered(request, [](Returned& r, Answers& a) { a[5].entities = view(r.cells); }) == "P9");
  // Dimensions by role and name as well as extent: a wall cell's extent as
  // sites, another support's sites or an axis of the outlet's extent, the
  // dimensions reversed, an axis left out.
  CHECK(answered(request, [](Returned&, Answers& a) {
          a[4].dims[1].role = ex::DimensionRole::Sites;
        }) == "P9");
  CHECK(answered(request, [](Returned&, Answers& a) { a[3].dims[1].name = "inlet"; }) == "P9");
  CHECK(answered(request, [](Returned&, Answers& a) {
          a[3].dims[1] = {ex::DimensionRole::Axis, "station", 3};
        }) == "P9");
  CHECK(answered(request, [](Returned&, Answers& a) { std::swap(a[0].dims[0], a[0].dims[1]); }) ==
        "P9");
  CHECK(answered(request, [](Returned&, Answers& a) { a[0].dims.pop_back(); }) == "P9");
  // Units, types and counts as declared: nothing is converted.
  CHECK(answered(request, [](Returned&, Answers& a) { a[3].units = "km/h"; }) == "P9");
  const std::vector<double> wide(6, 1.5);
  CHECK(answered(request, [&](Returned&, Answers& a) { a[3].values = view(wide); }) == "P9");
  const std::vector<double> real = {1, 2};
  CHECK(answered(request, [&](Returned&, Answers& a) { a[5].values = view(real); }) == "P9");
  CHECK(answered(request, [](Returned&, Answers& a) {
          std::get<ex::Borrowed<double>>(a[0].values).size = 3;
        }) == "P9");
  // Every value present, in its own type.
  CHECK(answered(request, [](Returned& r, Answers&) { r.flux[1] = kNan; }) == "P6");
  CHECK(answered(request, [](Returned& r, Answers&) { r.outflow[5] = ex::kNetcdfFillFloat; }) ==
        "P6");
  CHECK(answered(request, [](Returned& r, Answers&) { r.cycles[0] = ex::kNetcdfFillInt64; }) ==
        "P6");
  // No value is read before every answer is matched.
  CHECK(answered(request, [](Returned& r, Answers& a) {
          r.flux[1] = kNan;
          a.pop_back();
        }) == "P9");
  // Each refusal left the request to be answered again.
  CHECK(answered(request, [](Returned&, Answers&) {}) == "ok");
}

// --- the prediction -----------------------------------------------------------

// The duct request answered with `r`, from sources that end with this call.
ex::Study duct_prediction(const Returned& r = Returned()) {
  return duct_request().answered(view(r.rows), answers(r));
}

ex::Binding& binding(ex::Study& s, const std::string& op) {
  return s.attribution->operations->at(op);
}

// The outcome of validating the duct's prediction after `change`: what the
// writer and the reader decide of it.
template <class F>
std::string predicted(F change) {
  ex::Study s = duct_prediction();
  change(s);
  return outcome([&] { ex::validate(s); });
}

void test_prediction_refused() {
  CHECK(predicted([](ex::Study&) {}) == "ok");
  // Its own identity, apart from both sources, which are two artifacts.
  CHECK(predicted([](ex::Study& s) {
          s.metadata.file_id.reset();
          s.metadata.revision.reset();
        }) == "P7");
  CHECK(predicted([](ex::Study& s) { s.metadata.note = "edited"; }) == "P7");
  CHECK(predicted([](ex::Study& s) { s.metadata.file_id = "duct-runs"; }) == "P5");
  CHECK(predicted([](ex::Study& s) {
          s.attribution->query_id = "duct-surrogate";
          s.attribution->query_revision = 2;
        }) == "P1");
  CHECK(predicted([](ex::Study& s) { s.attribution->model_revision = 0; }) == "P7");
  // The bindings or the one-field form, never both, and never no binding.
  CHECK(predicted([](ex::Study& s) { s.attribution->op = "duct.a/1"; }) == "P7");
  CHECK(predicted([](ex::Study& s) { s.attribution->operations->clear(); }) == "P7");
  // Each binding complete, and together exactly what the study holds.
  CHECK(predicted([](ex::Study& s) { binding(s, "a").type.clear(); }) == "P7");
  CHECK(predicted([](ex::Study& s) { binding(s, "b").outputs.erase("cycles"); }) == "P7");
  CHECK(predicted([](ex::Study& s) { binding(s, "b").inputs.pop_back(); }) == "P7");
  CHECK(predicted([](ex::Study& s) { binding(s, "a").inputs.push_back("deflection_std"); }) ==
        "P7");
  CHECK(predicted([](ex::Study& s) { binding(s, "a").outputs["outflow"] = "q"; }) == "P7");
  CHECK(predicted([](ex::Study& s) { s.attribution->operations->erase("b"); }) == "P7");
  // Nothing beyond what is bound: no unbound result, other label role or
  // precision declaration, and no missing value.
  CHECK(predicted([](ex::Study& s) {
          ex::Quantity spare = item(s.quantities, "cycles");
          spare.name = "spare";
          s.quantities.push_back(spare);
        }) == "P7");
  CHECK(predicted([](ex::Study& s) { item(s.labels, "material").role = ex::kSplitRole; }) ==
        "P7");
  CHECK(predicted([](ex::Study& s) { item(s.quantities, "deflection").round_bits = 10; }) ==
        "P7");
  CHECK(predicted([](ex::Study& s) {
          ex::Quantity& d = item(s.quantities, "deflection");
          (*d.values.as<double>())[0] = kNan;
          d.reasons = {ex::kFailed, 0, 0, 0};
        }) == "P7");

  // Never changed once made.
  ex::Study s = duct_prediction();
  CHECK(outcome([&] { ex::set_round_bits(s, "deflection", 10); }) == "P7");
  CHECK(outcome([&] { ex::compose_revision(s, s, 2); }) == "P7");
  // Every binding is part of what it is.
  CHECK(ex::same_study(duct_prediction(), s));
  ex::Study other = s;
  binding(other, "a").outputs.at("deflection_std") = "std";
  CHECK(!ex::same_study(other, s));
  other = s;
  std::swap(binding(other, "b").inputs[1], binding(other, "b").inputs[2]);
  CHECK(!ex::same_study(other, s));
  other = s;
  binding(other, "b").type = "duct.b/2";
  CHECK(!ex::same_study(other, s));
}

// Written and read back whole: the identities, the bindings and the typed
// results bit for bit, and never an operation's repr or numbers. A damaged
// copy is refused.
void test_prediction_file() {
  using H5 = gamut_core::internal::File;
  const gamut_test::ScratchDir scratch("exchange_prediction");
  const std::string path = scratch.file("prediction.nc");
  const Returned r;
  const ex::Study out = duct_prediction(r);
  CHECK(outcome([&] { ex::publish_study(out, path, nullptr, 0); }) == "ok");
  ex::Study back;
  CHECK(outcome([&] { back = ex::read_study(path); }) == "ok");
  CHECK(ex::same_study(back, out));
  CHECK(back.attribution && back.attribution->operations == out.attribution->operations);
  const ex::Quantity* deflection = back.find_quantity("deflection");
  const ex::Quantity* outflow = back.find_quantity("outflow");
  const ex::Quantity* cycles = back.find_quantity("cycles");
  CHECK(deflection && deflection->values.as<double>() &&
        ex::same_bits(*deflection->values.as<double>(), r.deflection));
  CHECK(outflow && outflow->values.as<float>() &&
        ex::same_bits(*outflow->values.as<float>(), r.outflow));
  CHECK(cycles && cycles->values.as<std::int64_t>() &&
        *cycles->values.as<std::int64_t>() == r.cycles);
  {
    const H5 f = H5::open_read(path);
    for (const char* op : {"a", "b"}) {
      const std::string group = std::string("/gamut_operators/") + op;
      CHECK(f.is_group(group) && f.members(group).empty());
      CHECK(H5Aexists_by_name(f.get(), group.c_str(), "repr", H5P_DEFAULT) == 0);
    }
    for (const char* attr : {"gamut_operator", "gamut_input", "gamut_output"}) {
      CHECK(H5Aexists_by_name(f.get(), "/", attr, H5P_DEFAULT) == 0);
    }
  }

  // A study through C; the one-field getter cannot describe bindings.
  gamut_error err{};
  int reader = 0;
  CHECK(gamut_exchange_identify(path.c_str(), &reader, &err) == 0 &&
        reader == GAMUT_EXCHANGE_STUDY);
  gamut_exchange* opened = nullptr;
  CHECK(gamut_exchange_open(path.c_str(), &opened, &err) == 0);
  int present = 0;
  char text[64];
  int64_t revision = 0;
  CHECK(gamut_exchange_get_attribution(opened, &present, text, sizeof text, text, sizeof text,
                                       &revision, text, sizeof text, &revision, text, sizeof text,
                                       text, sizeof text, &err) != 0);
  gamut_exchange_release(opened);

  int copies = 0;
  const auto damaged = [&](const std::string& from, auto edit) {
    const std::string copy = scratch.file("damaged" + std::to_string(copies++) + ".nc");
    std::filesystem::copy_file(from, copy);
    {
      H5 f = H5::open_write(copy);
      edit(f);
    }
    return outcome([&] { ex::read_study(copy); });
  };
  const auto value = [](const std::string& s) { return gamut_core::AttrValue::text(s); };
  // Nothing beside the bindings.
  CHECK(damaged(path, [&](H5& f) { f.write_attr("/gamut_operators/a", "repr", value("a")); }) ==
        "X2");
  CHECK(damaged(path, [](H5& f) { f.make_group("/gamut_operators/a/data"); }) == "X2");
  CHECK(damaged(path, [&](H5& f) { f.write_attr("/gamut_operators/a", "kind", value("x")); }) ==
        "X2");
  CHECK(damaged(path, [&](H5& f) { f.write_attr("/gamut_operators", "type", value("x")); }) ==
        "X2");
  // Every claim complete: both sources, and the bindings or the one-field
  // form, never both.
  CHECK(damaged(path, [&](H5& f) { f.write_attr("/", "gamut_operator", value("duct.a/1")); }) ==
        "X2");
  CHECK(damaged(path, [](H5& f) { CHECK(H5Adelete(f.get(), "gamut_query_revision") >= 0); }) ==
        "X2");
  CHECK(damaged(path, [](H5& f) {
          CHECK(H5Ldelete(f.get(), "/gamut_operators", H5P_DEFAULT) >= 0);
        }) == "X2");
  CHECK(damaged(path, [](H5& f) {
          CHECK(H5Adelete_by_name(f.get(), "/gamut_operators/b", "outputs", H5P_DEFAULT) >= 0);
        }) == "P7");
  CHECK(damaged(path, [&](H5& f) {
          f.replace_attr("/gamut_operators/a", "outputs", value("mean/mean"));
        }) == "P7");
  // What the bindings name is the study's, whole.
  CHECK(damaged(path, [](H5& f) {
          CHECK(H5Ldelete(f.get(), "/gamut_operators/b", H5P_DEFAULT) >= 0);
        }) == "P7");
  CHECK(damaged(path, [](H5& f) {
          CHECK(H5Ldelete(f.get(), "/gamut_operators/a", H5P_DEFAULT) >= 0);
          CHECK(H5Ldelete(f.get(), "/gamut_operators/b", H5P_DEFAULT) >= 0);
        }) == "P7");
  CHECK(damaged(path, [&](H5& f) {
          f.replace_attr("/gamut_operators/b", "inputs",
                         value("heat/material/load/wall_t/temperature/deflection"));
        }) == "P7");
  CHECK(damaged(path, [&](H5& f) { f.replace_attr("/", "file_id", value("duct-runs")); }) ==
        "P5");
  // Bindings stand only in a prediction.
  const std::string plain = scratch.file("plain.nc");
  CHECK(outcome([&] { ex::publish_study(runs(), plain, nullptr, 0); }) == "ok");
  CHECK(damaged(plain, [](H5& f) { f.make_group("/gamut_operators"); }) == "X2");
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
  test_request();
  test_answer();
  test_answer_refused();
  test_prediction_refused();
  test_prediction_file();
  std::printf("exchange_request_tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
