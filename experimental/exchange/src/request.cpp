// The request step of a prediction from a model contract: the query's
// inputs matched to the contract's declarations and selected for the
// requested rows. Nothing here evaluates, converts or realigns.
#include "request.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <set>
#include <string>
#include <type_traits>
#include <utility>

#include "names.hpp"
#include "types.hpp"

namespace gamut_core {
namespace exchange {

namespace {

using internal::format_i64;

void need(bool ok, const char* rule, const std::string& message, const std::string& path) {
  if (!ok) throw Error(rule, message, path);
}

std::string quoted(const std::string& s) { return "\"" + s + "\""; }
std::string count(std::uint64_t n) { return std::to_string(n); }

// An input the request takes: the model's declaration, the query's
// quantity and the values each of its rows holds.
struct Input {
  const Quantity* model;
  const Quantity* query;
  std::size_t width;
};

// A limit the query declares is the model's, with the same sign; one it
// leaves undeclared is the model's.
bool agrees(const std::optional<double>& given, const std::optional<double>& model) {
  return !given || (model && *given == *model && std::signbit(*given) == std::signbit(*model));
}

const Quantity& match_quantity(const Quantity& want, const Study& query) {
  const std::string qp = quantity_path(want.name);
  const Quantity* got = query.find_quantity(want.name);
  need(got != nullptr, "P2",
       "the query has no quantity " + quoted(want.name) + ", an input of the model", qp);
  // Decided by name and declaration, never by the extents, which could match.
  need(got->association == want.association && got->support == want.support &&
           got->axes == want.axes,
       "P2",
       qp + " is " + quantity_description(*got) + " in the query and " +
           quantity_description(want) + " in the model",
       qp);
  need(got->values.dtype() == want.values.dtype(), "P2",
       qp + " holds " + dtype_name(got->values.dtype()) + " values in the query and " +
           dtype_name(want.values.dtype()) + " values in the model; nothing is converted",
       qp);
  need(got->units == want.units, "P2",
       qp + " is in " + quoted(got->units) + " in the query and " + quoted(want.units) +
           " in the model",
       qp);
  need(got->component == want.component, "P2",
       qp + " declares another vector component in the query than in the model, or one in only "
            "one of them",
       qp);
  // A model's input carries neither, so one in the query is refused, never
  // dropped from what the evaluator is given.
  need(got->relation.empty(), "P2",
       qp + " declares a relation in the query, which the model's input does not carry", qp);
  need(!got->round_bits, "P2",
       qp + " declares round_bits in the query, which the model's input does not carry", qp);
  // Plain values may fill a declared input; a declaration the query gives
  // is the model's, and the request keeps the model's.
  need((got->role.empty() || got->role == want.role) && agrees(got->lower, want.lower) &&
           agrees(got->upper, want.upper),
       "P2", qp + " declares another input role or other limits in the query than in the model",
       qp);
  need(!got->run_group, "P2",
       qp + " names a run group in the query, which the model's input does not carry", qp);
  return *got;
}

// Fixed supports are matched as a prediction's are: never realigned and
// never matched by size. Points compare by numeric equality.
void match_support(const Support& want, const Study& query) {
  const std::string sp = support_path(want.name);
  const Support* got = query.find_support(want.name);
  need(got != nullptr, "P2",
       "the query has no support " + quoted(want.name) +
           ", which the model's inputs use; supports are matched by name",
       sp);
  need(got->fixed(), "P2",
       sp + " is a " + support_kind_name(*got) + " support in the query; the model's is fixed",
       sp);
  need(got->units == want.units, "P2",
       sp + " is in " + quoted(got->units) + " in the query and " + quoted(want.units) +
           " in the model",
       sp);
  need(got->dimensions == want.dimensions, "P2",
       sp + " has points of " + count(got->dimensions) + " coordinates in the query and " +
           count(want.dimensions) + " in the model",
       sp);
  need(got->site_ids == want.site_ids, "P2",
       sp + " needs the model's site IDs in the same order", sp);
  for (std::size_t k = 0; k < want.points.size(); ++k) {
    if (got->points[k] == want.points[k]) continue;
    throw Error("P2",
                sp + ": site ID " + format_i64(want.site_ids[k / want.dimensions]) +
                    " is at another point in the query than in the model",
                sp);
  }
  // Topology is part of the support: never dropped or added to match.
  need(got->cells.has_value() == want.cells.has_value(), "P2",
       sp + (want.cells ? " has no cells in the query and has cells in the model"
                        : " has cells in the query and none in the model"),
       sp);
  if (!want.cells) return;
  const Cells& a = *got->cells;
  const Cells& b = *want.cells;
  need(a.ids == b.ids && a.types == b.types && a.offsets == b.offsets && a.node_ids == b.node_ids,
       "P2",
       sp + " has other cells in the query than in the model, or the same in another order; this "
            "draft does not realign cells",
       sp);
}

void match_axis(const Axis& want, const Study& query) {
  const std::string ap = axis_path(want.name);
  const Axis* got = query.find_axis(want.name);
  need(got != nullptr, "P2",
       "the query has no axis " + quoted(want.name) +
           ", which the model's inputs use; axes are matched by name",
       ap);
  need(got->kind == want.kind, "P2", ap + " is an axis of another kind in the query", ap);
  need(got->units == want.units, "P2",
       ap + " is in " + quoted(got->units) + " in the query and " + quoted(want.units) +
           " in the model",
       ap);
  need(got->size() == want.size() && got->coordinates == want.coordinates &&
           got->labels == want.labels,
       "P2",
       ap + " has other positions in the query than in the model, or the same in another order; "
            "this draft does not realign axes",
       ap);
}

const RowLabel& match_label(const RowLabel& want, const Study& query) {
  const std::string lp = label_path(want.name);
  const RowLabel* got = query.find_label(want.name);
  need(got != nullptr, "P2",
       "the query has no row label " + quoted(want.name) + ", an input of the model", lp);
  need(got->role == want.role, "P2",
       lp + " has the role " + quoted(got->role) + " in the query and " + quoted(want.role) +
           " in the model",
       lp);
  need(got->dtype == want.dtype, "P2",
       lp + " stores " + dtype_name(got->dtype) + " codes in the query and " +
           dtype_name(want.dtype) + " codes in the model",
       lp);
  need(got->categories == want.categories, "P2",
       lp + " has other categories in the query than in the model, or the same in another order; "
            "this draft does not realign dictionaries",
       lp);
  return *got;
}

// Every value of the requested rows is present: a row missing one is
// refused, never handed over in part. Rows not requested may miss values.
void check_present(const Input& in, const std::vector<std::size_t>& at,
                   const std::vector<std::int64_t>& rows) {
  const std::vector<std::uint8_t>& reasons = in.query->reasons;
  if (reasons.empty()) return;
  for (std::size_t k = 0; k < at.size(); ++k) {
    const auto first = reasons.begin() + static_cast<std::ptrdiff_t>(at[k] * in.width);
    const auto last = first + static_cast<std::ptrdiff_t>(in.width);
    const auto missing = std::find_if(first, last, [](std::uint8_t c) { return c != kPresent; });
    if (missing == last) continue;
    throw Error("P8",
                "the input " + quoted(in.query->name) + " misses a value in row ID " +
                    format_i64(rows[k]) + "; a prediction is made from present inputs only",
                quantity_path(in.query->name));
  }
}

// The values of the rows at `at`, each row's contiguous block in C order,
// of the query's type and bits.
QuantityValues take_rows(const Input& in, const std::vector<std::size_t>& at) {
  return in.query->values.visit([&](const auto& from) {
    std::remove_cv_t<std::remove_reference_t<decltype(from)>> out;
    out.reserve(at.size() * in.width);
    for (const std::size_t r : at) {
      const auto first = from.begin() + static_cast<std::ptrdiff_t>(r * in.width);
      out.insert(out.end(), first, first + static_cast<std::ptrdiff_t>(in.width));
    }
    return QuantityValues(std::move(out));
  });
}

}  // namespace

Study select_inputs(const Contract& model, const Study& query,
                    const std::vector<std::int64_t>& rows) {
  const Study& layout = model.layout;
  const Metadata& mm = layout.metadata;
  const Metadata& qm = query.metadata;
  require_model_identity(mm);
  need(qm.file_id && qm.revision, "P1",
       "the query has no file_id and revision; a prediction names the revision of the query it "
       "read",
       "file_id");
  check_distinct_sources(*mm.file_id, *mm.revision, *qm.file_id, *qm.revision, "file_id");
  need(qm.marking == mm.marking, "P4",
       "the query's marking is not the model's; a prediction carries the marking of both, which "
       "must be the same, or absent from both",
       "marking");

  // One selection for every operation: each input once, whichever
  // operations take it and in whatever order.
  std::set<std::string> taken;
  for (const auto& op : model.operations) {
    taken.insert(op.second.inputs.begin(), op.second.inputs.end());
  }
  std::vector<Input> inputs;
  std::set<std::string> supports;
  std::set<std::string> axes;
  for (const Quantity& q : layout.quantities) {
    if (taken.count(q.name) == 0) continue;
    const Quantity& got = match_quantity(q, query);
    // The values per row, the model's once the support and axes match.
    const auto width = static_cast<std::size_t>(shape_of(layout, q).trailing(1).values());
    inputs.push_back({&q, &got, width});
    if (!q.support.empty()) supports.insert(q.support);
    axes.insert(q.axes.begin(), q.axes.end());
  }
  for (const Support& s : layout.supports) {
    if (supports.count(s.name) != 0) match_support(s, query);
  }
  for (const Axis& a : layout.axes) {
    if (axes.count(a.name) != 0) match_axis(a, query);
  }
  std::vector<std::pair<const RowLabel*, const RowLabel*>> labels;
  for (const RowLabel& l : layout.labels) {
    if (taken.count(l.name) != 0) labels.emplace_back(&l, &match_label(l, query));
  }

  need(!rows.empty(), "P3", "no rows are requested; a prediction is made for one or more", "row");
  const std::vector<std::size_t> at = row_positions(query, rows, "P3", "the query");
  for (const Input& in : inputs) check_present(in, at, rows);
  // The whole domain the request leads to, results included, decided from
  // the counts before anything is sized for it.
  check_row_limits(layout, rows.size());

  Study out;
  out.metadata.marking = mm.marking;
  out.rows = rows;
  for (const Support& s : layout.supports) {
    if (supports.count(s.name) != 0) out.supports.push_back(s);
  }
  for (const Axis& a : layout.axes) {
    if (axes.count(a.name) != 0) out.axes.push_back(a);
  }
  auto next = inputs.begin();
  for (const Quantity& q : layout.quantities) {
    if (q.association == Association::Constant) {
      out.quantities.push_back(q);
    } else if (next != inputs.end() && next->model == &q) {
      Quantity x = q;
      x.values = take_rows(*next++, at);
      out.quantities.push_back(std::move(x));
    }
  }
  for (const auto& pair : labels) {
    RowLabel l = *pair.first;
    l.codes.reserve(at.size());
    for (const std::size_t r : at) l.codes.push_back(pair.second->codes[r]);
    out.labels.push_back(std::move(l));
  }
  validate(out);
  return out;
}

}  // namespace exchange
}  // namespace gamut_core
