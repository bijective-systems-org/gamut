// The request step of a prediction from a model contract: the query's
// inputs matched to the contract's declarations and selected for the
// requested rows, and the answers matched to its results. Nothing here
// evaluates, converts or realigns.
#include "request.hpp"

#include "align.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <set>
#include <string>
#include <type_traits>
#include <utility>

#include "names.hpp"
#include "stored.hpp"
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
  // A model's input does not carry it, so one in the query is refused, never
  // dropped from what the evaluator is given.
  need(!got->round_bits, "P2",
       qp + " declares round_bits in the query, which the model's input does not carry", qp);
  // Plain values may fill a declared input. The request keeps the model's
  // role and bounds. A query has bounds of its own, those of a study made for
  // something else; where its values leave the model's, outside() tells it.
  need(want.role.empty() || got->role.empty() || got->role == want.role, "P2",
       qp + " declares another input role in the query than in the model", qp);
  need(!got->run_group, "P2",
       qp + " names a run group in the query, which the model's input does not carry", qp);
  return *got;
}

// The points of the two supports, given in the same order of sites, by
// numeric equality.
void match_points(const Support& want, const Support& got) {
  const std::string sp = support_path(want.name);
  Window<double> theirs(want.points);
  got.points.each_block([&](std::size_t first, const double* points, std::size_t n) {
    const double* model = theirs.at(first, n);
    for (std::size_t k = 0; k < n; ++k) {
      if (points[k] == model[k]) continue;
      throw Error("P2",
                  sp + ": site ID " +
                      format_i64(Window<std::int64_t>(want.site_ids).at((first + k) / want.dimensions)) +
                      " is at another point in the query than in the model",
                  sp);
    }
  });
}

// Supports are matched as a prediction's are: never realigned and
// never matched by size. A reference shape gives no position, so it is not
// compared here (differences reports another one).
void match_support(const Support& want, const Study& query) {
  const std::string sp = support_path(want.name);
  const Support* got = query.find_support(want.name);
  need(got != nullptr, "P2",
       "the query has no support " + quoted(want.name) +
           ", which the model's inputs use; supports are matched by name",
       sp);
  need(got->kind == want.kind, "P2",
       sp + " is a " + support_kind_name(*got) + " support in the query and a " +
           support_kind_name(want) + " one in the model" +
           (want.position_fields() ? ", which takes the positions as the fields of the vector " +
                                         quoted(want.position_vector)
                                   : std::string()),
       sp);
  need(got->position_vector == want.position_vector, "P2",
       sp + " takes its positions from the vector " + quoted(got->position_vector) +
           " in the query and from " + quoted(want.position_vector) + " in the model",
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
  if (want.fixed()) match_points(want, *got);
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
       sp + " has other cells in the query than in the model, or the same in another order; "
            "gamut/2 does not realign cells",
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
  need(got->size() == want.size() && got->coordinates.held() == want.coordinates.held() &&
           got->labels == want.labels,
       "P2",
       ap + " has other positions in the query than in the model, or the same in another order; "
            "gamut/2 does not realign axes",
       ap);
}

RowLabel match_label(const RowLabel& want, const Study& query) {
  const std::string lp = label_path(want.name);
  const RowLabel* got = query.find_label(want.name);
  need(got != nullptr, "P2",
       "the query has no row label " + quoted(want.name) + ", an input of the model", lp);
  // What another model found can be what this one takes.
  need(agreeing_roles(got->role, want.role) || got->role == kResultRole, "P2",
       lp + " has the role " + quoted(got->role) + " in the query and " + quoted(want.role) +
           " in the model",
       lp);
  // The query's codes as the model's, by the names of the categories.
  return in_terms_of(want, *got);
}

// Every value of the requested rows is present: a row missing one is
// refused, never handed over in part. Rows not requested may miss values.
void check_present(const Input& in, const std::vector<std::size_t>& at,
                   const std::vector<std::int64_t>& rows) {
  if (in.query->reasons.empty()) return;
  Window<std::uint8_t> reasons(in.query->reasons);
  for (std::size_t k = 0; k < at.size(); ++k) {
    const std::uint8_t* row = reasons.at(at[k] * in.width, in.width);
    if (std::all_of(row, row + in.width, [](std::uint8_t c) { return c == kPresent; })) continue;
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
    typename std::decay_t<decltype(from)>::Vector out(at.size() * in.width);
    for (std::size_t k = 0; k < at.size(); ++k) {
      from.read(at[k] * in.width, in.width, out.data() + k * in.width);
    }
    return QuantityValues(std::move(out));
  });
}

// IDs an answer gives against those the request holds, in order (P9).
void check_ids(const Borrowed<std::int64_t>& given, const std::vector<std::int64_t>& want,
               const std::string& what, const std::string& path) {
  need(given.size == want.size(), "P9",
       path + ": the answer gives " + count(given.size) + " " + what + " and the request has " +
           count(want.size()),
       path);
  if (want.empty()) return;
  need(given.data != nullptr, "", "the pointer to the " + what + " is NULL", path);
  const auto at = std::mismatch(want.begin(), want.end(), given.data);
  if (at.first == want.end()) return;
  throw Error("P9",
              path + ": the answer gives " + format_i64(*at.second) + " at position " +
                  count(static_cast<std::uint64_t>(at.first - want.begin())) + " of its " + what +
                  " and the request has " + format_i64(*at.first) +
                  "; an answer is given in the request's order, never realigned",
              path);
}

const char* role_name(DimensionRole role) {
  switch (role) {
    case DimensionRole::Row: return "the rows";
    case DimensionRole::Sites: return "the sites of";
    case DimensionRole::Cells: return "the cells of";
    case DimensionRole::Axis: return "the axis";
    case DimensionRole::Samples: return "the samples of";
    case DimensionRole::CellSamples: return "the cell samples of";
  }
  return "an unknown dimension";
}

std::string described(const Dimension& d) {
  return std::string(role_name(d.role)) + " " + quoted(d.name) + " of " + count(d.extent);
}

template <class T>
using Element = typename std::decay_t<T>::value_type;

// Everything of an answer but its values, which are not read.
void check_binding(const Answer& a, const Quantity& want, const QuantityShape& shape,
                   const std::vector<std::int64_t>& entities) {
  const std::string qp = quantity_path(want.name);
  need(a.units == want.units, "P9",
       qp + " is answered in " + quoted(a.units) + " and declared in " + quoted(want.units) +
           "; nothing is converted",
       qp);
  const DType dtype =
      std::visit([](const auto& v) { return value_dtype<Element<decltype(v)>>(); }, a.values);
  need(dtype == want.values.dtype(), "P9",
       qp + " is answered with " + dtype_name(dtype) + " values and declared " +
           dtype_name(want.values.dtype()) + "; nothing is converted",
       qp);
  need(a.dims.size() == shape.dims.size(), "P9",
       qp + " is answered with " + count(a.dims.size()) + " dimensions and has " +
           count(shape.dims.size()),
       qp);
  for (std::size_t k = 0; k < a.dims.size(); ++k) {
    const Dimension& got = a.dims[k];
    const Dimension& dim = shape.dims[k];
    if (got.role == dim.role && got.name == dim.name && got.extent == dim.extent) continue;
    // Decided by role and name as well as extent, which could match.
    throw Error("P9",
                qp + ": dimension " + count(k) + " is " + described(got) + " in the answer and " +
                    described(dim) + " in the result",
                qp);
  }
  check_ids(a.entities, entities,
            want.association == Association::Cell ? "cell IDs" : "site IDs", qp);
  // The request's own extents, bounded when it was made.
  const std::size_t n = std::visit([](const auto& v) { return v.size; }, a.values);
  need(n == shape.size.values(), "P9",
       qp + " is answered with " + count(n) + " values and its dimensions hold " +
           count(shape.size.values()),
       qp);
  const bool null = std::visit([](const auto& v) { return v.data == nullptr; }, a.values);
  need(n == 0 || !null, "", "the pointer to the values of " + quoted(want.name) + " is NULL", qp);
}

// Every value present, as check_value decides a stored one: a prediction
// misses no value (P6).
template <class T>
void check_given(const Borrowed<T>& v, const std::string& path) {
  try {
    for (std::size_t i = 0; i < v.size; ++i) check_value(v.data[i], kPresent, i, path);
  } catch (const Error& e) {
    throw Error("P6", e.what(), path);
  }
}

// The same type and numbers; 0 equals -0.
bool same_numbers(const QuantityValues& a, const QuantityValues& b) {
  return a.dtype() == b.dtype() && a.visit([&](const auto& mine) {
    using T = typename std::decay_t<decltype(mine)>::value_type;
    return mine.held() == b.as<T>()->held();
  });
}

// What the query says otherwise of constants, supports and axes that the
// request takes from the model alone. A reference shape gives no position, so
// another one goes to `told`.
std::vector<std::string> differences(const Study& layout, const Study& query, const Study& inputs,
                                     std::vector<std::string>& told) {
  std::vector<std::string> out;
  std::string unsaid;
  for (const Quantity& c : layout.quantities) {
    if (c.association != Association::Constant) continue;
    const Quantity* got = query.find_quantity(c.name);
    const std::string qp = quantity_path(c.name);
    if (got == nullptr) {
      unsaid += (unsaid.empty() ? "" : ", ") + quoted(c.name);
      continue;
    }
    if (got->association != Association::Constant || got->axes != c.axes) {
      out.push_back(qp + " is " + quantity_description(*got) + " in the query and " +
                    quantity_description(c) + " in the model");
    } else if (got->units != c.units || !same_numbers(got->values, c.values)) {
      const bool types = got->values.dtype() != c.values.dtype();
      const auto value = [&](const Quantity& q) {
        return (q.values.size() == 1
                    ? q.values.visit([](const auto& v) { return shown(v[0]); }) + " "
                    : "another set of values in ") + q.units +
               (types ? std::string(" as ") + dtype_name(q.values.dtype()) : std::string());
      };
      out.push_back(qp + " is " + value(*got) + " in the query and " + value(c) +
                    " in the model");
    }
  }
  if (!unsaid.empty()) {
    told.push_back("the query does not give the model's constants " + unsaid + "; the prediction has the model's");
  }
  const auto look = [&](const auto& want, const auto* got, const auto* taken, auto match) {
    if (got == nullptr || taken != nullptr) return;
    try {
      match(want, query);
    } catch (const Error& e) {
      if (e.rule() != std::string("P2")) throw;
      out.push_back(e.what());
    }
  };
  for (const Support& s : layout.supports) {
    const Support* got = query.find_support(s.name);
    const Support* taken = inputs.find_support(s.name);
    const std::size_t before = out.size();
    look(s, got, taken, match_support);
    if (got == nullptr || !s.position_fields() || out.size() != before) continue;
    // Whether the positions are taken or computed, the query's reference
    // shape is not in the prediction.
    const char* kept = "; the prediction has the model's";
    if (got->reference != s.reference) {
      told.push_back(support_path(s.name) + " has a reference shape in the " +
                    (s.reference ? "model and none in the query" : "query and none in the model") + kept);
    } else if (s.reference) {
      try {
        match_points(s, *got);
      } catch (const Error& e) {
        if (e.rule() != std::string("P2")) throw;
        told.push_back(std::string(e.what()) + ", in the reference shape" + kept);
      }
    }
  }
  for (const Axis& a : layout.axes) {
    look(a, query.find_axis(a.name), inputs.find_axis(a.name), match_axis);
  }
  return out;
}

// -1 for a value below `lower`, 1 for one above `upper`, else 0, NaN too. An
// int64 that no double holds is not rounded onto a bound.
int side(double v, double lower, double upper) { return v < lower ? -1 : v > upper ? 1 : 0; }
int side(std::int64_t v, double lower, double upper) {
  const double range = 9223372036854775808.0;   // 2^63
  if (lower >= range || (lower >= -range && v < static_cast<std::int64_t>(std::ceil(lower)))) return -1;
  if (upper < -range || (upper < range && v > static_cast<std::int64_t>(std::floor(upper)))) return 1;
  return 0;
}

// The inputs whose values lie outside the model's bounds.
void outside(const Study& inputs, std::vector<std::string>& out) {
  for (const Quantity& q : inputs.quantities) {
    if (!q.lower || q.values.size() == 0) continue;
    const std::size_t width = q.values.size() / inputs.rows.size();
    std::set<std::size_t> rows;
    std::string worst;
    q.values.visit([&](const auto& values) {
      // The farthest on each side. Which of the two is farther is left to the reader.
      std::optional<typename std::decay_t<decltype(values)>::value_type> lowest, highest;
      values.each_block([&](std::size_t first, const auto* v, std::size_t n) {
        for (std::size_t k = 0; k < n; ++k) {
          const int at = side(v[k], *q.lower, *q.upper);
          if (at == 0) continue;
          rows.insert((first + k) / width);
          if (at < 0 && (!lowest || v[k] < *lowest)) lowest = v[k];
          if (at > 0 && (!highest || v[k] > *highest)) highest = v[k];
        }
      });
      if (lowest) worst = shown(*lowest);
      if (highest) worst += (lowest ? " and " : "") + shown(*highest);
    });
    if (rows.empty()) continue;
    out.push_back(quantity_path(q.name) + " is outside the model's bounds " + shown(*q.lower) +
                  " to " + shown(*q.upper) + " in " + count(rows.size()) + " of " +
                  count(inputs.rows.size()) + " requested rows, at " + worst +
                  " at the farthest");
  }
}

// What the query says of its rows that the model knows nothing of: declared
// inputs, set categories and constants by other names than the model's, and an uncertainty that
// the query gives an input as one of its own.
void unknown(const Study& layout, const Study& inputs, const Study& query,
             std::vector<std::string>& out) {
  std::string names, beside, computed;
  for (const Quantity& q : query.quantities) {
    const Quantity* known = layout.find_quantity(q.name);
    if (!q.role.empty() || q.association == Association::Constant) {
      if (known == nullptr) {
        names += (names.empty() ? "" : ", ") + quoted(q.name);
      } else if (known->association != Association::Constant && inputs.find_quantity(q.name) == nullptr) {
        computed += (computed.empty() ? "" : ", ") + quoted(q.name);
      }
    }
    if (known == nullptr && !q.relation.empty() && inputs.find_quantity(q.relation.of) != nullptr) {
      beside += (beside.empty() ? "" : ", ") + quoted(q.name);
    }
    if (inputs.find_quantity(q.name) != nullptr && !q.relation.empty()) {
      out.push_back(quantity_path(q.name) + " is the " +
                    (q.relation.statistic.empty() ? "derivative" : q.relation.statistic) + " of " +
                    quoted(q.relation.of) + " in the query, which the prediction does not say");
    }
  }
  for (const RowLabel& l : query.labels) {
    if ((l.role == kDesignRole || l.role == kConditionRole) && layout.find_label(l.name) == nullptr) {
      names += (names.empty() ? "" : ", ") + quoted(l.name);
    }
  }
  if (!beside.empty()) {
    out.push_back("the query says more of the inputs than the model takes, how certain they are or their derivatives: " +
                  beside);
  }
  if (!names.empty()) {
    out.push_back("the query has inputs or constants that the model does not know: " + names);
  }
  if (!computed.empty()) {
    out.push_back("the query gives as inputs or constants what the model computes itself, so its values are not used: " + computed);
  }
}

// What the query and the model say in words of what the request takes from it and of where the results
// are.  Words are not compared for meaning, so a person reads both.  What the query says and the prediction
// will not have goes to `out`; what the model alone says to `beside`, since a bare query is the usual one.
void say_words(const Study& query, const Study& layout, const Study& inputs, std::vector<std::string>& out,
               std::vector<std::string>& beside) {
  Words words;
  words.compare(query.supports, layout.supports, support_path);   // those of the results too
  words.compare(query.axes, layout.axes, axis_path);
  words.compare(query.quantities, inputs.quantities, quantity_path);
  words.compare(query.labels, inputs.labels, label_path);
  for (const Words::Said& w : words.other) {
    out.push_back(w.path + (w.what == "description" ? " is described as " : " is called ") + quoted(w.first) + " in the query and " +
                  (w.what == "description" ? "as " : "") + quoted(w.second) + " in the model");
  }
  if (!words.first.empty()) out.push_back(said_by_one("the query", words.first, "the prediction does not have it"));
  if (!words.second.empty()) beside.push_back(said_by_one("the model", words.second, "check that the query means the same"));
}

// Results of the query under the names of the model's, which do not enter the answers but will be
// compared with them: those that are said to be something else.
std::string other_results(const ContractView& model, const Study& query) {
  std::vector<std::string> names;
  for (const auto& op : model.operations) {
    for (const auto& given : op.second.outputs) {
      const Quantity& want = *model.layout.find_quantity(given.first);
      const Quantity* got = query.find_quantity(want.name);
      if (got == nullptr || got->association == Association::Constant) continue;   // unknown() tells of that
      std::string how;
      const auto differs = [&](const std::string& what) { how += (how.empty() ? "" : ", ") + what; };
      if (got->units != want.units) differs("in " + quoted(got->units) + " and not " + quoted(want.units));
      if (got->association != want.association || got->support != want.support || got->axes != want.axes) {
        differs(quantity_description(*got) + " and not " + quantity_description(want));
      }
      if (!(got->component == want.component)) differs("another component of a vector, or none");
      if (!(got->relation == want.relation)) differs("another statistic or derivative, or none");
      Words words;
      words.compare(got->shown, want.shown, "", "");
      for (const Words::Said& w : words.other) differs("with the " + w.what + " " + quoted(w.first) + " and not " + quoted(w.second));
      if (!how.empty()) names.push_back(quoted(want.name) + " (" + how + ")");
    }
  }
  if (names.empty()) return "";
  return "the query has results under the names of the model's that are something else there: " + listed(names);
}

// How many of the requested rows each status of the query's has, empty
// without a status label.
std::string statuses(const Study& query, const std::vector<std::int64_t>& rows) {
  for (const RowLabel& l : query.labels) {
    if (l.role != kStatusRole) continue;
    std::vector<std::uint64_t> of(l.categories.size());
    for (const std::size_t r : row_positions(query, rows, "P3", "the query")) {
      ++of[static_cast<std::size_t>(l.codes[r])];
    }
    std::string out = label_path(l.name) + " of the requested rows is";
    const char* between = " ";
    for (std::size_t c = 0; c < of.size(); ++c) {
      if (of[c] == 0) continue;
      out += between + quoted(l.categories[c]) + " in " + count(of[c]);
      between = ", ";
    }
    return out;
  }
  return {};
}

// The contract's file_id, once it has its identity (M5).
const std::string& identified(const Metadata& m) {
  require_model_identity(m);
  return *m.file_id;
}

}  // namespace

ContractView::ContractView(const Contract& c)
    : layout(c.layout),
      model_id(identified(c.layout.metadata)),
      model_revision(*c.layout.metadata.revision),
      operations(c.operations) {}

Study select_inputs(const ContractView& model, const Study& query,
                    const std::vector<std::int64_t>& rows) {
  const Study& layout = model.layout;
  const Metadata& mm = layout.metadata;
  const Metadata& qm = query.metadata;
  need(qm.file_id && qm.revision, "P1",
       "the query has no file_id and revision; a prediction names the revision of the query it "
       "read",
       "file_id");
  check_distinct_sources(model.model_id, model.model_revision, *qm.file_id, *qm.revision,
                         "file_id");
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
  std::vector<std::pair<const RowLabel*, RowLabel>> labels;
  for (const RowLabel& l : layout.labels) {
    if (taken.count(l.name) != 0) labels.emplace_back(&l, match_label(l, query));
  }

  need(!rows.empty(), "P3", "no rows are requested; a prediction is made for one or more", "row");
  const std::vector<std::size_t> at = row_positions(query, rows, "P3", "the query");
  for (const Input& in : inputs) check_present(in, at, rows);
  // The whole domain the request leads to, results included, decided from
  // the counts before anything is sized for it.
  check_row_limits(layout, rows.size());

  Study out;
  // What the request holds is no file: the version of the prediction's is
  // chosen when it is published.
  out.version = kLatest;
  out.ordered = false;   // the places are the contract's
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
    l.codes.edit().reserve(at.size());
    for (const std::size_t r : at) {
      const std::int64_t code = pair.second.codes[r];
      need(static_cast<std::size_t>(code) < l.categories.size(), "P2",
           label_path(l.name) + ": row ID " + format_i64(query.rows[r]) + " is " +
               quoted(pair.second.categories[static_cast<std::size_t>(code)]) +
               ", a category that the model does not have",
           label_path(l.name));
      l.codes.edit().push_back(code);
    }
    out.labels.push_back(std::move(l));
  }
  validate(out);
  return out;
}

Request::Request(const ContractView& model, const Study& query,
                 const std::vector<std::int64_t>& rows, const std::string& result_id,
                 std::int64_t result_revision, Differing how) {
  const Study& layout = model.layout;
  const Metadata& qm = query.metadata;
  // The prediction names the whole query, not only what it takes from it.
  validate(query);
  Metadata result;
  result.file_id = result_id;
  result.revision = result_revision;
  check_metadata(result);
  need(result_id != model.model_id && qm.file_id != result_id, "P5",
       "the result's file_id " + quoted(result_id) +
           " is the model's or the query's; a prediction is a new study with its own identity",
       "file_id");
  inputs_ = select_inputs(model, query, rows);
  identity_ = {model.model_id,     model.model_revision, *qm.file_id,
               *qm.revision,       result_id,            result_revision,
               layout.metadata.version_id, qm.version_id};
  std::vector<std::string> told;
  remarks_ = differences(layout, query, inputs_, told);
  need(how.use_model_constants || remarks_.empty(), "P2",
       (remarks_.empty() ? std::string() : remarks_.front()) +
           (remarks_.size() > 1 ? ", the first of " + count(remarks_.size()) + " differences" : "") +
           ". The answers would be for the model's. Give the query the model's, or ask for "
           "use_model_constants",
       "");
  outside(inputs_, told);
  unknown(layout, inputs_, query, told);
  // Never refused, by strict either.
  std::vector<std::string> beside;
  say_words(query, layout, inputs_, told, beside);
  need(!how.strict || told.empty(), "P2",
       (told.empty() ? std::string() : told.front()) +
           (told.size() > 1 ? ", the first of " + count(told.size()) + " remarks" : ""),
       "");
  for (std::string& r : remarks_) r += "; the prediction has the model's";
  remarks_.insert(remarks_.end(), told.begin(), told.end());
  // The answers are what the model says they are, whatever the query holds beside them.
  const std::string others = other_results(model, query);
  if (!others.empty()) beside.push_back(others);
  if (layout.metadata.note) {
    beside.push_back("the model has the note " + shown_text(*layout.metadata.note) + "; the prediction does not have it");
  }
  remarks_.insert(remarks_.end(), beside.begin(), beside.end());
  told_ = remarks_.size();
  std::string computed;
  for (const Quantity& q : inputs_.quantities) {
    if (q.association == Association::Constant || !query.find_quantity(q.name)->result) continue;
    computed += (computed.empty() ? "" : ", ") + quoted(q.name);
  }
  for (const RowLabel& l : inputs_.labels) {
    if (query.find_label(l.name)->role == kResultRole) computed += (computed.empty() ? "" : ", ") + quoted(l.name);
  }
  if (!computed.empty()) {
    remarks_.push_back("the query says that these are results, which the model takes as inputs: " + computed);
  }
  const std::string status = statuses(query, rows);
  if (!status.empty()) remarks_.push_back(status);

  std::set<std::string> given;
  for (const auto& op : model.operations) {
    // The binding alone: the repr and the numbers stay in the contract.
    operations_.emplace(op.first, static_cast<const Binding&>(op.second));
    for (const auto& out : op.second.outputs) given.insert(out.first);
  }
  std::set<std::string> supports;
  std::set<std::string> axes;
  for (const Quantity& q : layout.quantities) {
    if (given.count(q.name) == 0) continue;
    shapes_.push_back(shape_of(layout, q, rows.size()));
    results_.quantities.push_back(q);
    if (!q.support.empty() && !inputs_.find_support(q.support)) supports.insert(q.support);
    for (const std::string& a : q.axes) {
      if (!inputs_.find_axis(a)) axes.insert(a);
    }
  }
  for (const Support& s : layout.supports) {
    if (supports.count(s.name) != 0) results_.supports.push_back(s);
  }
  for (const Axis& a : layout.axes) {
    if (axes.count(a.name) != 0) results_.axes.push_back(a);
  }
}

const std::vector<std::int64_t>& Request::entities(std::size_t k) const {
  static const std::vector<std::int64_t> kNone;
  const Quantity& q = results_.quantities[k];
  const Support* on = results_.find_support(q.support);
  if (on == nullptr) on = inputs_.find_support(q.support);
  if (on == nullptr) return kNone;
  return q.association == Association::Cell ? on->cells->ids : on->site_ids;
}

Study Request::answered(Borrowed<std::int64_t> rows, const std::vector<Answer>& answers) const {
  check_ids(rows, inputs_.rows, "row IDs", "row");
  const std::vector<Quantity>& results = results_.quantities;
  std::vector<const Answer*> by_result(results.size(), nullptr);
  for (const Answer& a : answers) {
    const std::string qp = quantity_path(a.result);
    const auto it = std::find_if(results.begin(), results.end(),
                                 [&](const Quantity& q) { return q.name == a.result; });
    need(it != results.end(), "P9",
         "the answer is for " + quoted(a.result) +
             ", which is not a result of the model; an answer names a result, never an output key",
         qp);
    const auto k = static_cast<std::size_t>(it - results.begin());
    need(by_result[k] == nullptr, "P9", qp + " is answered more than once", qp);
    by_result[k] = &a;
    check_binding(a, *it, shapes_[k], entities(k));
  }
  for (std::size_t k = 0; k < results.size(); ++k) {
    const std::string qp = quantity_path(results[k].name);
    need(by_result[k] != nullptr, "P9",
         qp + " has no answer; every result of every operation is answered", qp);
  }
  // Values are read only once every answer is matched.
  for (std::size_t k = 0; k < results.size(); ++k) {
    const std::string qp = quantity_path(results[k].name);
    std::visit([&](const auto& v) { check_given(v, qp); }, by_result[k]->values);
  }

  Study out = inputs_;
  out.supports.insert(out.supports.end(), results_.supports.begin(), results_.supports.end());
  out.axes.insert(out.axes.end(), results_.axes.begin(), results_.axes.end());
  for (std::size_t k = 0; k < results.size(); ++k) {
    Quantity q = results[k];
    q.values = std::visit(
        [](const auto& v) {
          return QuantityValues(std::vector<Element<decltype(v)>>(v.data, v.data + v.size));
        },
        by_result[k]->values);
    out.quantities.push_back(std::move(q));
  }
  out.metadata.file_id = identity_.result_id;
  out.metadata.revision = identity_.result_revision;
  Attribution& a = out.attribution.emplace();
  a.model_id = identity_.model_id;
  a.model_revision = identity_.model_revision;
  a.query_id = identity_.query_id;
  a.query_revision = identity_.query_revision;
  a.operations = operations_;
  a.model_version_id = identity_.model_version_id;
  a.query_version_id = identity_.query_version_id;
  validate(out);
  return out;
}

}  // namespace exchange
}  // namespace gamut_core
