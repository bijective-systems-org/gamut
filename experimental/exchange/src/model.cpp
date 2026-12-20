// The gamut-draft/2 stored model (SPEC.md section 7): its validation and
// its ports taken from a layout study; and the prediction an application
// computes from it, checked before and after (section 8).
#include "model.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>

#include "names.hpp"
#include "types.hpp"

namespace gamut_core {
namespace exchange {

namespace {

using internal::format_f64;
using internal::format_i64;

const char kOperatorPath[] = "operator";
const char kPayloadPath[] = "operator/payload";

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
  // Decided before any ID or count is compared, which could match. A moving
  // support has the IDs of a fixed one but no single point per site.
  need(got->fixed(), "P2",
       sp + " is a " + support_kind_name(*got) +
           " support in the query; the model's input support is fixed",
       sp);
  // The model's input support has no cells, so a query support with them
  // is another support; its topology is not dropped to make it match.
  need(!got->cells, "P2",
       sp + " has cells in the query; the model's input support holds sites only", sp);
  need(got->units == want.units, "P2",
       sp + " is in " + quoted(got->units) + " in the query and " + quoted(want.units) +
           " in the model",
       sp);
  // The width as declared, before any point is compared; never inferred
  // from the number of coordinates.
  need(got->dimensions == want.dimensions, "P2",
       sp + " has points of " + count(got->dimensions) + " coordinates in the query and " +
           count(want.dimensions) + " in the model",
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
                sp + ": site ID " + format_i64(want.site_ids[k / want.dimensions]) +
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
       qp + " has fixed axes in the query; the model's input has one value per row and site",
       qp);
  // The prediction's input carries no declaration, so it copies none away.
  need(q->role.empty(), "P2",
       qp + " declares an input role in the query, which a prediction's input does not carry",
       qp);
  need(q->relation.empty(), "P2",
       qp + " declares a relation in the query, which a prediction's input does not carry", qp);
  need(q->component.empty(), "P2",
       qp + " declares a vector component in the query, which a prediction's input does not "
            "carry",
       qp);
  need(!q->round_bits, "P2",
       qp + " declares round_bits in the query, which a prediction's input does not carry", qp);
  need(q->units == p.units, "P2",
       qp + " is in " + quoted(q->units) + " in the query and " + quoted(p.units) +
           " at the model's input",
       qp);
  // An evaluator is handed float64 values; others are refused, not converted.
  need(q->values.dtype() == DType::Float64, "P2",
       qp + " holds " + dtype_name(q->values.dtype()) +
           " values in the query; the model's input is float64",
       qp);
  return *q;
}

// For each requested row, in the caller's order, its index in the query.
std::vector<std::size_t> row_indexes(const Study& query, const std::vector<std::int64_t>& rows) {
  need(!rows.empty(), "P3", "no rows are requested; a prediction is made for one or more", "row");
  return row_positions(query, rows, "P3", "the query");
}

// Every input value of the requested rows is present: a row with a missing
// one is refused, never handed over in part. Rows not requested may miss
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

// IDs an answer gives against those the request expects, in order: the
// first difference, for a refusal (P9). `what` names the IDs, `whose` the
// list the request holds.
void check_ids(const std::int64_t* given, std::size_t n, const std::vector<std::int64_t>& want,
               const std::string& what, const std::string& whose, const std::string& path) {
  need(n == want.size(), "P9",
       "the answer gives " + count(n) + " " + what + " and " + whose + " has " +
           count(want.size()),
       path);
  if (given == nullptr) throw Error("", "the pointer to the " + what + " is NULL");
  const auto at = std::mismatch(given, given + n, want.begin());
  if (at.first == given + n) return;
  const std::size_t k = static_cast<std::size_t>(at.first - given);
  throw Error("P9",
              "the answer gives " + format_i64(*at.first) + " at position " + count(k) + " of its " +
                  what + " and " + whose + " has " + format_i64(*at.second) +
                  "; an answer is given in the request's order, never realigned",
              path);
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
  check_operator(m.op, "M2", kOperatorPath);
  need(m.supports.size() == 2, "M3",
       "the model holds " + count(m.supports.size()) +
           " supports; a model holds two, its input's and its output's",
       kOperatorPath);
  std::set<std::string> names;
  for (const Support& s : m.supports) {
    // Decided before check_support, which reads a moving support's points
    // by its own shape.
    need(s.fixed(), "M3",
         support_path(s.name) + " is a " + support_kind_name(s) +
             " support; a model's ports are on fixed supports",
         support_path(s.name));
    // A port has one value per site and cannot state what cells mean to
    // it, so a model's supports hold sites only.
    need(!s.cells, "M3",
         support_path(s.name) + " has cells; a model's ports are on supports of sites only",
         support_path(s.name));
    check_support(s);
    need(names.insert(s.name).second, "X3", quoted(s.name) + " names more than one support",
         support_path(s.name));
  }
  check_port(m, m.input, "input", names);
  check_port(m, m.output, "output", names);
  need(m.input.support != m.output.support, "M3",
       "the input and the output are both on " + quoted(m.input.support) +
           "; a model's ports are on two distinct supports",
       kOperatorPath);

  const Support& in = m.input_support();
  const Support& out = m.output_support();
  const std::uint64_t n_in = in.site_ids.size();
  const std::uint64_t n_out = out.site_ids.size();
  need(n_in >= 1 && n_out >= 1, "M4",
       "the input's and the output's supports each have at least one site", kOperatorPath);
  need(!m.payload.empty(), "M4", "the payload holds no bytes; a model's payload holds one or more",
       kPayloadPath);
  need(m.payload.size() <= kMaxPayloadBytes, "X11",
       std::string(kPayloadPath) + " holds " + count(m.payload.size()) +
           " bytes; this draft reads at most " + count(kMaxPayloadBytes),
       kPayloadPath);
  // What reading the model back allocates, each support's sites by its own
  // width, which check_support decided: each term is within its own limit,
  // so the sum cannot overflow.
  const std::uint64_t bytes =
      site_bytes(in.dimensions) * n_in + site_bytes(out.dimensions) * n_out + m.payload.size();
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
    need(q != nullptr, "M3", "the layout has no quantity " + quoted(name) + " for the " + end,
         path);
    need(q->association == Association::Node, "M3",
         quantity_path(name) + " is on no support; a port is a node quantity on a support",
         path);
    // Even when its sites have the IDs and count of a fixed one; a moving
    // support's points are a catalog, never dropped to one instance.
    const Support& on = *layout.find_support(q->support);
    need(on.fixed(), "M3",
         quantity_path(name) + " is on the " + support_kind_name(on) + " support " +
             quoted(q->support) + "; a model's ports are on fixed supports",
         path);
    // Refused, never dropped: a port has no place for cells.
    need(!on.cells, "M3",
         quantity_path(name) + " is on " + quoted(q->support) +
             ", which has cells; a model's ports are on supports of sites only",
         path);
    // Even one of length 1: an axis is part of what a value means.
    need(q->axes.empty(), "M3",
         quantity_path(name) + " has fixed axes; a port has one value per row and site", path);
    // A port records no input declaration, so it takes no quantity with one.
    need(q->role.empty(), "M3",
         quantity_path(name) + " declares an input role, which a model's port does not carry",
         path);
    // Nor a relation: refused, never dropped.
    need(q->relation.empty(), "M3",
         quantity_path(name) + " declares a relation, which a model's port does not carry",
         path);
    // Nor a component: a port is one quantity, never part of a vector.
    need(q->component.empty(), "M3",
         quantity_path(name) +
             " declares a vector component, which a model's port does not carry",
         path);
    // Nor a BitRound declaration: refused, never dropped.
    need(!q->round_bits, "M3",
         quantity_path(name) + " declares round_bits, which a model's port does not carry",
         path);
    // A prediction takes and gives float64 values, so a port is float64.
    need(q->values.dtype() == DType::Float64, "M3",
         quantity_path(name) + " holds " + dtype_name(q->values.dtype()) +
             " values; a model's ports are float64",
         path);
    return Port{q->name, q->units, q->support};
  };
  Model m;
  m.input = port(input, "input");
  m.output = port(output, "output");
  need(input != output, "M3",
       "the input and the output are the same quantity " + quoted(input), kOperatorPath);
  need(m.input.support != m.output.support, "M3",
       "the input and the output are both on " + quoted(m.input.support) +
           "; a model's ports are on two distinct supports",
       kOperatorPath);
  m.supports.push_back(*layout.find_support(m.input.support));
  m.supports.push_back(*layout.find_support(m.output.support));
  // The marking only: neither the layout's note, description nor keyed
  // notes describe the model.
  m.metadata.marking = layout.metadata.marking;
  return m;
}

Prediction::Prediction(const Model& m, const Study& query, const std::vector<std::int64_t>& rows,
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

  result_.metadata.file_id = result_id;
  result_.metadata.revision = result_revision;
  result_.metadata.marking = qm.marking;
  check_metadata(result_.metadata);
  need(result_id != *m.metadata.file_id && result_id != *qm.file_id, "P5",
       "the result's file_id " + quoted(result_id) +
           " is the model's or the query's; a prediction is a new study with its own identity",
       "file_id");
  const Quantity& x = input_of(m, query);
  const std::vector<std::size_t> at = row_indexes(query, rows);
  check_present(x, m.input_support(), at, rows);

  // The result's schema, its size, the output's values included, decided
  // from the counts before any value is held for it.
  result_.supports = m.supports;
  result_.quantities = {node_quantity(m.input), node_quantity(m.output)};
  check_row_limits(result_, rows.size());
  result_.rows = rows;

  const std::size_t n_in = inputs();
  const std::vector<double>& source = float64_values(x, "a prediction");
  std::vector<double> given;
  given.reserve(rows.size() * n_in);
  for (const std::size_t r : at) {
    const double* in = source.data() + r * n_in;
    given.insert(given.end(), in, in + n_in);
  }
  result_.quantities[0].values = std::move(given);
  result_.attribution = Attribution{m.op,        *m.metadata.file_id, *m.metadata.revision,
                                    *qm.file_id, *qm.revision,        m.input.quantity,
                                    m.output.quantity};
}

std::size_t Prediction::inputs() const {
  return result_.find_support(result_.quantities[0].support)->site_ids.size();
}

std::size_t Prediction::outputs() const {
  return result_.find_support(result_.quantities[1].support)->site_ids.size();
}

Study Prediction::answered(const std::string& output, const std::string& support,
                           const std::int64_t* rows, std::size_t n_rows,
                           const std::int64_t* sites, std::size_t n_sites,
                           const double* values, std::size_t n_values) const {
  const Quantity& out = result_.quantities[1];
  const std::string qp = quantity_path(out.name);
  const std::string sp = support_path(out.support);
  need(output == out.name, "P9",
       "the answer is for the quantity " + quoted(output) + "; the model's output is " +
           quoted(out.name),
       qp);
  need(support == out.support, "P9",
       "the answer is on the support " + quoted(support) + "; the model's output is on " +
           quoted(out.support),
       sp);
  const auto& expected = result_.find_support(out.support)->site_ids;
  const std::size_t n_out = expected.size();
  // Only the request's own counts are multiplied, bounded at preparation.
  const std::size_t n = result_.rows.size() * n_out;
  check_ids(rows, n_rows, result_.rows, "row IDs", "the request", "row");
  check_ids(sites, n_sites, expected, "site IDs", quoted(out.support), sp);
  need(n_values == n, "P9",
       "the answer holds " + count(n_values) + " values and [row, output site] needs " +
           count(result_.rows.size()) + " x " + count(n_out),
       qp);
  if (values == nullptr) throw Error("", "the pointer to the values is NULL");
  // Every value is decided before the result is sized.
  for (std::size_t k = 0; k < n; ++k) {
    const double y = values[k];
    if (std::isfinite(y) && y != kNetcdfFillDouble) continue;
    throw Error("P6",
                "the answer for row ID " + format_i64(result_.rows[k / n_out]) + " at site ID " +
                    format_i64(expected[k % n_out]) + " of " + quoted(out.support) + " is " +
                    format_f64(y) +
                    "; every predicted value is finite and not the netCDF default fill value",
                quantity_path(out.name));
  }
  Study study = result_;
  study.quantities[1].values = std::vector<double>(values, values + n);
  validate(study);
  return study;
}

}  // namespace exchange
}  // namespace gamut_core
