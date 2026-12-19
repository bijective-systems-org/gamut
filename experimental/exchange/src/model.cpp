// The gamut-draft/2 stored model (SPEC.md section 7): its validation, its
// ports taken from a layout study, and its evaluation into a predicted
// study (section 8).
#include "model.hpp"

#include <algorithm>
#include <cmath>
#include <set>

#include "names.hpp"
#include "types.hpp"

namespace gamut_core {
namespace exchange {

const char kAffineOperator[] = "affine/1";

namespace {

using internal::format_f64;
using internal::format_i64;

const char kOperatorPath[] = "operator";
const char kWeightsPath[] = "operator/weights";
const char kBiasPath[] = "operator/bias";

void need(bool ok, const char* rule, const std::string& message, const std::string& path) {
  if (!ok) throw Error(rule, message, path);
}

std::string quoted(const std::string& s) { return "\"" + s + "\""; }
std::string port_path(const char* end) { return std::string(kOperatorPath) + "/" + end; }
std::string count(std::uint64_t n) { return std::to_string(n); }

// A port names a legal quantity, with units, on a support of the model,
// and shares no name with a support or the other port.
void check_port(const Model& m, const Port& p, const char* end, std::set<std::string>& names) {
  const std::string path = port_path(end);
  check_name(p.quantity, path);
  check_units(p.units, path);
  need(m.find_support(p.support) != nullptr, "X3",
       path + " is on the support " + quoted(p.support) + ", which the model does not hold",
       path);
  need(names.insert(p.quantity).second, "X3",
       quoted(p.quantity) + " names more than one support or port quantity", path);
}

Quantity node_quantity(const Port& p) {
  Quantity q;
  q.name = p.quantity;
  q.units = p.units;
  q.association = Association::Node;
  q.support = p.support;
  return q;
}

// The query's quantity at the model's input, checked against the port: the
// support by name, in the model's units, with the model's site IDs in the
// model's order at the model's points; the quantity by name, a node
// quantity on that support in the port's units. Sites are never realigned
// and supports never matched by size. Nothing else of the query is read.
const Quantity& input_of(const Model& m, const Study& query) {
  const Port& p = m.input;
  const Support& want = m.input_support();
  const std::string sp = support_path(p.support);
  const Support* got = query.find_support(p.support);
  need(got != nullptr, "P2",
       "the query has no support " + quoted(p.support) +
           ", the model's input support; supports are matched by name",
       sp);
  // Decided before any ID or count is compared, which could match.
  need(!got->changing(), "P2",
       sp + " is a changing support in the query; the model's input support is fixed", sp);
  need(got->units == want.units, "P2",
       sp + " is in " + quoted(got->units) + " in the query and " + quoted(want.units) +
           " in the model",
       sp);
  if (got->site_ids != want.site_ids) {
    std::vector<std::int64_t> a = got->site_ids;
    std::vector<std::int64_t> b = want.site_ids;
    std::sort(a.begin(), a.end());
    std::sort(b.begin(), b.end());
    throw Error("P2",
                a == b ? sp + " lists its sites in another order in the query than in the model; "
                              "this draft does not realign sites"
                       : sp + " has other site IDs in the query than in the model",
                sp);
  }
  for (std::size_t k = 0; k < want.points.size(); ++k) {
    if (got->points[k] == want.points[k]) continue;
    throw Error("P2",
                sp + ": site ID " + format_i64(want.site_ids[k / 2]) +
                    " is at another point in the query than in the model",
                sp);
  }
  const std::string qp = quantity_path(p.quantity);
  const Quantity* q = query.find_quantity(p.quantity);
  need(q != nullptr, "P2",
       "the query has no quantity " + quoted(p.quantity) + ", the model's input", qp);
  need(q->association == Association::Node && q->support == p.support, "P2",
       qp + " is not a node quantity on " + quoted(p.support) + " in the query", qp);
  need(q->axes.empty(), "P2",
       qp + " has fixed axes in the query; the input of " + quoted(kAffineOperator) +
           " has one value per row and site",
       qp);
  need(q->units == p.units, "P2",
       qp + " is in " + quoted(q->units) + " in the query and " + quoted(p.units) +
           " at the model's input",
       qp);
  return *q;
}

// For each requested row, in the caller's order, its index in the query.
std::vector<std::size_t> row_indexes(const Study& query, const std::vector<std::int64_t>& rows) {
  need(!rows.empty(), "P3", "no rows are requested; a prediction is made for one or more", "row");
  return row_positions(query, rows, "P3", "the query");
}

// Every input value of the requested rows is present: a row with a missing
// one is refused, never evaluated in part. Rows not requested may miss
// values.
void check_present(const Quantity& x, const Support& s, const std::vector<std::size_t>& at,
                   const std::vector<std::int64_t>& rows) {
  if (x.reasons.empty()) return;
  const std::size_t n = s.site_ids.size();
  for (std::size_t r = 0; r < at.size(); ++r) {
    for (std::size_t i = 0; i < n; ++i) {
      if (x.reasons[at[r] * n + i] == kPresent) continue;
      throw Error("P8",
                  "the input for row ID " + format_i64(rows[r]) + " at site ID " +
                      format_i64(s.site_ids[i]) + " of " + quoted(s.name) +
                      " is missing; a prediction is made from present inputs only",
                  quantity_path(x.name));
    }
  }
}

}  // namespace

const Support* Model::find_support(const std::string& name) const {
  for (const Support& s : supports) {
    if (s.name == name) return &s;
  }
  return nullptr;
}

const Support& Model::input_support() const { return *find_support(input.support); }
const Support& Model::output_support() const { return *find_support(output.support); }

void validate_model(const Model& m) {
  check_metadata(m.metadata);
  need(m.metadata.file_id && m.metadata.revision, "M5",
       "a model has a file_id and a revision: the identity a prediction names", "file_id");
  need(m.op == kAffineOperator, "M2",
       "the operator " + quoted(m.op) + " is not one this draft evaluates; it evaluates " +
           quoted(kAffineOperator) + " only",
       kOperatorPath);
  need(m.supports.size() == 2, "M3",
       "the model holds " + count(m.supports.size()) +
           " supports; a model holds two, its input's and its output's",
       kOperatorPath);
  std::set<std::string> names;
  for (const Support& s : m.supports) {
    need(!s.changing(), "M3",
         support_path(s.name) + " is a changing support; " + quoted(kAffineOperator) +
             " maps between fixed supports",
         support_path(s.name));
    check_support(s);
    need(names.insert(s.name).second, "X3", quoted(s.name) + " names more than one support",
         support_path(s.name));
  }
  check_port(m, m.input, "input", names);
  check_port(m, m.output, "output", names);
  need(m.input.support != m.output.support, "M3",
       "the input and the output are both on " + quoted(m.input.support) +
           "; the operator maps between two distinct supports",
       kOperatorPath);

  const std::uint64_t n_in = m.input_support().site_ids.size();
  const std::uint64_t n_out = m.output_support().site_ids.size();
  need(n_in >= 1 && n_out >= 1, "M4",
       "the input's and the output's supports each have at least one site", kOperatorPath);
  // Each count is at most kMaxSites (2^24), so the product cannot overflow.
  const std::uint64_t n_weights = n_out * n_in;
  need(n_weights <= kMaxValues, "X11",
       std::string(kWeightsPath) + " would hold " + count(n_weights) +
           " values; this draft reads at most " + count(kMaxValues),
       kWeightsPath);
  need(m.weights.size() == n_weights, "X5",
       std::string(kWeightsPath) + " holds " + count(m.weights.size()) +
           " values and [output site, input site] needs " + count(n_out) + " x " + count(n_in),
       kWeightsPath);
  need(m.bias.size() == n_out, "X5",
       std::string(kBiasPath) + " holds " + count(m.bias.size()) + " values for " +
           count(n_out) + " output sites",
       kBiasPath);
  check_numbers(m.weights, "weight", kWeightsPath);
  check_numbers(m.bias, "bias", kBiasPath);
  // What reading the model back allocates: below 2^42, as each term is
  // within its own limit.
  const std::uint64_t bytes = 24 * (n_in + n_out) + 8 * (n_weights + n_out);
  need(bytes <= kMaxTotalBytes, "X11",
       "the model holds " + count(bytes) + " bytes of values; this draft reads at most " +
           count(kMaxTotalBytes),
       "");
}

Model model_ports(const Study& layout, const std::string& input, const std::string& output) {
  validate(layout);
  const auto port = [&](const std::string& name, const char* end) {
    const std::string path = port_path(end);
    const Quantity* q = layout.find_quantity(name);
    need(q != nullptr, "M3",
         "the layout has no quantity " + quoted(name) + " for the operator's " + end, path);
    need(q->association == Association::Node, "M3",
         quantity_path(name) + " is on no support; a port is a node quantity on a support",
         path);
    // Even when its sites have the IDs and count of a fixed one.
    need(!layout.find_support(q->support)->changing(), "M3",
         quantity_path(name) + " is on the changing support " + quoted(q->support) + "; " +
             quoted(kAffineOperator) + " maps between fixed supports",
         path);
    // Even one of length 1: an axis is part of what a value means.
    need(q->axes.empty(), "M3",
         quantity_path(name) + " has fixed axes; a port of " + quoted(kAffineOperator) +
             " has one value per row and site",
         path);
    return Port{q->name, q->units, q->support};
  };
  Model m;
  m.op = kAffineOperator;
  m.input = port(input, "input");
  m.output = port(output, "output");
  need(input != output, "M3",
       "the input and the output are the same quantity " + quoted(input), kOperatorPath);
  need(m.input.support != m.output.support, "M3",
       "the input and the output are both on " + quoted(m.input.support) +
           "; the operator maps between two distinct supports",
       kOperatorPath);
  m.supports.push_back(*layout.find_support(m.input.support));
  m.supports.push_back(*layout.find_support(m.output.support));
  m.metadata.marking = layout.metadata.marking;
  return m;
}

void check_extents(const Model& m, std::int64_t n_outputs, std::int64_t n_inputs) {
  const Support& out = m.output_support();
  const Support& in = m.input_support();
  const auto sites = [](const Support& s) { return static_cast<std::int64_t>(s.site_ids.size()); };
  need(n_outputs == sites(out) && n_inputs == sites(in), "M4",
       "the weights are given as " + format_i64(n_outputs) + " x " + format_i64(n_inputs) +
           "; the operator is [output site, input site], " + format_i64(sites(out)) + " x " +
           format_i64(sites(in)) + " for the sites of " + quoted(out.name) + " and " +
           quoted(in.name),
       kWeightsPath);
}

Study predict(const Model& m, const Study& query, const std::vector<std::int64_t>& rows,
              const std::string& result_id, std::int64_t result_revision) {
  validate_model(m);
  validate(query);
  const Metadata& qm = query.metadata;
  need(qm.file_id && qm.revision, "P1",
       "the query has no file_id and revision; a prediction names the revision of the query "
       "it read",
       "file_id");
  check_distinct_sources(*m.metadata.file_id, *m.metadata.revision, *qm.file_id, *qm.revision,
                         "file_id");
  need(qm.marking == m.metadata.marking, "P4",
       "the query's marking is not the model's; a prediction carries the marking of both, which "
       "must be the same, or absent from both",
       "marking");

  Study result;
  result.metadata.file_id = result_id;
  result.metadata.revision = result_revision;
  result.metadata.marking = qm.marking;
  check_metadata(result.metadata);
  need(result_id != *m.metadata.file_id && result_id != *qm.file_id, "P5",
       "the result's file_id " + quoted(result_id) +
           " is the model's or the query's; a prediction is a new study with its own identity",
       "file_id");
  const Quantity& x = input_of(m, query);
  const std::vector<std::size_t> at = row_indexes(query, rows);
  check_present(x, m.input_support(), at, rows);

  // The result's schema, its size decided from the counts before any value
  // is held for it.
  result.supports = m.supports;
  result.quantities = {node_quantity(m.input), node_quantity(m.output)};
  check_row_limits(result, rows.size());
  result.rows = rows;

  const Support& out_support = m.output_support();
  const std::size_t n_in = m.input_support().site_ids.size();
  const std::size_t n_out = out_support.site_ids.size();
  Quantity& given = result.quantities[0];
  Quantity& computed = result.quantities[1];
  given.values.reserve(rows.size() * n_in);
  computed.values.reserve(rows.size() * n_out);
  for (std::size_t r = 0; r < at.size(); ++r) {
    const double* in = x.values.data() + at[r] * n_in;
    given.values.insert(given.values.end(), in, in + n_in);
    for (std::size_t o = 0; o < n_out; ++o) {
      // Left to right from the bias, one rounding per step (SPEC.md 7.2).
      const double* w = m.weights.data() + o * n_in;
      double y = m.bias[o];
      for (std::size_t i = 0; i < n_in; ++i) y += w[i] * in[i];
      if (!std::isfinite(y) || y == kNetcdfFillDouble) {
        throw Error("P6",
                    "the prediction for row ID " + format_i64(rows[r]) + " at site ID " +
                        format_i64(out_support.site_ids[o]) + " of " + quoted(out_support.name) +
                        " is " + format_f64(y) +
                        "; every predicted value is finite and not the netCDF default fill value",
                    quantity_path(m.output.quantity));
      }
      computed.values.push_back(y);
    }
  }
  result.attribution = Attribution{m.op,          *m.metadata.file_id, *m.metadata.revision,
                                   *qm.file_id,   *qm.revision,        m.input.quantity,
                                   m.output.quantity};
  validate(result);
  return result;
}

}  // namespace exchange
}  // namespace gamut_core
