#include "results.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <type_traits>

#include "align.hpp"
#include "compose.hpp"
#include "names.hpp"
#include "storage.hpp"
#include "types.hpp"

namespace gamut_core {
namespace exchange {

namespace {

using internal::format_i64;

void need(bool ok, const char* rule, const std::string& message, const std::string& path) {
  if (!ok) throw Error(rule, message, path);
}

std::string quoted(const std::string& s) { return "\"" + s + "\""; }

// Runs `compare`, whose refusals call the second study the batch.
template <class Compare>
void of_results(Compare compare) {
  try {
    compare();
  } catch (const Error& e) {
    std::string said = e.what();
    for (std::size_t at = said.find("the batch"); at != std::string::npos;
         at = said.find("the batch", at)) {
      said.replace(at, 9, "the results");
    }
    throw Error(e.rule(), said, e.path());
  }
}

// Whether the reason `a` says more of a missing value than `b`: nothing is known of one that is
// unspecified, one that was not observed can have been tried since, a withheld one is there, and
// one that is not applicable never can be.
bool says_more(std::uint8_t a, std::uint8_t b) {
  const auto rank = [](std::uint8_t code) {
    return code == kUnspecified ? 0 : code == kNotObserved ? 1 : code == kFailed ? 2 : code == kWithheld ? 3 : 4;
  };
  return rank(a) > rank(b);
}

// What a row's values have to come from together: the components of a vector, and whatever
// describes a value or a component, such as its standard deviation.
std::string one_result(const Study& study, const Quantity& q) {
  const Quantity* of = &q;
  for (int k = 0; k < 8 && !of->relation.of.empty(); ++k) {   // the spread of a derivative describes both
    const Quantity* next = study.find_quantity(of->relation.of);
    if (next == nullptr) break;
    of = next;
  }
  return of->component.empty() ? "value " + of->name : "vector " + of->component.vector;
}

const std::size_t kNoRow = std::numeric_limits<std::size_t>::max();

// Where the values of one quantity come from, row by row of the base: from
// the base, from the results, or from neither. Both hold the same positions
// for a row, in the same order.
class Rows {
 public:
  // In units of `width` values: where each base row's values start, and the
  // end; and where its values are in the results, or kNoRow. Quantities on
  // the same support share these.
  struct Places {
    std::vector<std::size_t> starts, theirs;
  };
  Rows(std::shared_ptr<const Places> places, std::size_t width)
      : places_(std::move(places)), width_(width) {}

  std::size_t rows() const { return places_->theirs.size(); }
  std::size_t size() const { return places_->starts.back() * width_; }
  std::size_t start(std::size_t r) const { return places_->starts[r] * width_; }
  std::size_t theirs(std::size_t r) const {
    return places_->theirs[r] == kNoRow ? kNoRow : places_->theirs[r] * width_;
  }
  // The row that holds the value `at`; `at` < size().
  std::size_t row_of(std::size_t at) const {
    const std::vector<std::size_t>& starts = places_->starts;
    return static_cast<std::size_t>(
        std::upper_bound(starts.begin(), starts.end(), at / width_) - starts.begin() - 1);
  }

 private:
  std::shared_ptr<const Places> places_;
  std::size_t width_;
};

// Both sides of one value or its code.
template <class T>
struct Sides {
  Array<T> mine, theirs;                          // `mine` empty for a new quantity
  Array<std::uint8_t> my_codes, their_codes;      // empty: all present
  std::uint8_t missing = kPresent;                // of a new quantity's rows without results
};

// Reads the merged values and codes of a quantity: a value the base has, or
// else the results' value and code. That equal places hold equal values is
// decided before.
template <class T>
class Merge {
 public:
  Merge(Sides<T> sides, std::shared_ptr<const Rows> rows)
      : sides_(std::move(sides)), rows_(std::move(rows)), mine_(sides_.mine),
        theirs_(sides_.theirs), my_codes_(sides_.my_codes), their_codes_(sides_.their_codes) {}

  std::size_t size() const { return rows_->size(); }

  // Calls visit(at, n, mine, my_codes, theirs, their_codes) for the parts of
  // rows within [first, first + n), `at` from `first` on; the pointers are
  // null where a side has no values, or no codes since all are present.
  template <class Visit>
  void each_part(std::size_t first, std::size_t n, Visit visit) {
    if (n == 0) return;
    std::size_t r = rows_->row_of(first);
    const std::size_t end = first + n;
    for (std::size_t at = first; at < end; ++r) {
      std::size_t left = std::min(end, rows_->start(r + 1)) - at;
      while (left > 0) {
        const std::size_t part = std::min(left, kPart);
        const std::size_t inside = at - rows_->start(r);
        const bool results = rows_->theirs(r) != kNoRow;
        const std::size_t there = results ? rows_->theirs(r) + inside : 0;
        const bool base = !sides_.mine.empty();
        visit(at - first, part, base ? mine_.at(at, part) : nullptr,
              base && !sides_.my_codes.empty() ? my_codes_.at(at, part) : nullptr,
              results ? theirs_.at(there, part) : nullptr,
              results && !sides_.their_codes.empty() ? their_codes_.at(there, part) : nullptr);
        at += part;
        left -= part;
      }
    }
  }

  void values(std::size_t first, std::size_t n, T* out) {
    each_part(first, n, [&](std::size_t at, std::size_t part, const T* mine,
                            const std::uint8_t* my_codes, const T* theirs, const std::uint8_t*) {
      for (std::size_t k = 0; k < part; ++k) {
        const bool have = mine != nullptr && (my_codes == nullptr || my_codes[k] == kPresent);
        out[at + k] = have ? mine[k] : theirs != nullptr ? theirs[k]
                             : mine != nullptr           ? mine[k]
                                                         : missing_value();
      }
    });
  }

  void codes(std::size_t first, std::size_t n, std::uint8_t* out) {
    each_part(first, n, [&](std::size_t at, std::size_t part, const T* mine,
                            const std::uint8_t* my_codes, const T* theirs,
                            const std::uint8_t* their_codes) {
      for (std::size_t k = 0; k < part; ++k) {
        out[at + k] = code(mine, my_codes, theirs, their_codes, k);
      }
    });
  }

  // The code of the merged value: a value where either side has one, and else the reason
  // that says more (says_more), so the order of the two files does not decide it.
  std::uint8_t code(const T* mine, const std::uint8_t* my_codes, const T* theirs,
                    const std::uint8_t* their_codes, std::size_t k) const {
    const std::uint8_t there = theirs == nullptr ? sides_.missing
                               : their_codes == nullptr ? kPresent
                                                        : their_codes[k];
    if (mine == nullptr) return there;
    const std::uint8_t here = my_codes == nullptr ? kPresent : my_codes[k];
    if (here == kPresent || theirs == nullptr) return here;
    return there == kPresent || says_more(there, here) ? there : here;
  }

 private:
  static T missing_value() {
    if constexpr (std::is_floating_point<T>::value) return std::numeric_limits<T>::quiet_NaN();
    return kNetcdfFillInt64;   // never used: an integer misses no value
  }
  static constexpr std::size_t kPart = std::size_t(1) << 18;

  Sides<T> sides_;
  std::shared_ptr<const Rows> rows_;
  Window<T> mine_, theirs_;
  Window<std::uint8_t> my_codes_, their_codes_;
};

template <class T>
class MergedValues : public Source<T> {
 public:
  explicit MergedValues(std::shared_ptr<Merge<T>> merge) : merge_(std::move(merge)) {}
  std::size_t size() const override { return merge_->size(); }
  void read(std::size_t first, std::size_t n, T* out) const override {
    merge_->values(first, n, out);
  }

 private:
  std::shared_ptr<Merge<T>> merge_;
};

template <class T>
class MergedCodes : public Source<std::uint8_t> {
 public:
  explicit MergedCodes(std::shared_ptr<Merge<T>> merge) : merge_(std::move(merge)) {}
  std::size_t size() const override { return merge_->size(); }
  void read(std::size_t first, std::size_t n, std::uint8_t* out) const override {
    merge_->codes(first, n, out);
  }

 private:
  std::shared_ptr<Merge<T>> merge_;
};

// Whether two values are the same bits.
template <class T>
bool equal_bits(T a, T b) {
  return std::memcmp(&a, &b, sizeof a) == 0;
}

// What came after the first `known` of a study read from a file has the places
// after theirs, or none where they state none.
template <class T>
void place(std::vector<T>& items, std::size_t known) {
  std::optional<std::int64_t> last = -1;
  for (std::size_t i = 0; i < items.size(); ++i) {
    std::optional<std::int64_t>& at = items[i].shown.place;
    if (i < known) {
      if (!at) last.reset();
      if (last) last = std::max(*last, *at);
    } else {
      if (last == std::numeric_limits<std::int64_t>::max()) last.reset();
      at = last ? std::optional<std::int64_t>(++*last) : std::nullopt;
    }
  }
}

class Adding {
 public:
  Adding(const Study& base, const Study& results, const ResultsOptions& options)
      : base_(base), results_(results), options_(options) {}

  AddedResults add(std::int64_t revision);

 private:
  void check_inputs() const;
  void check_belong();
  void join_rows();
  void add_supports();
  void add_axes();
  void check_labels();
  void tell_unchecked_rows();
  void change_status();
  void add_mesh_labels();
  void add_correspondences();
  void add_quantities();
  // A shape that the base has in part is completed by all of itself or not.
  void check_shapes() const;
  // The components of one vector in a row, and what describes them, are of one result.
  void check_together() const;
  // Whether the base has any value of `q` in the row `r`, and with `where`, one wherever that has one there.
  bool has_values(const Quantity& q, std::size_t r, const Quantity* where = nullptr) const;
  // Whether the results leave out a value of `q` that the base has in the row `r`.
  bool leaves(const Quantity& q, std::size_t r) const;
  void tell_reasons();
  std::string lost() const;
  // The shared supports' rows select the same instances.
  void check_instances(const Support& mine, const Support& theirs) const;
  // A moving or changing support that the base lacks, its rows in the base's
  // order.
  Support reordered(const Support& theirs);
  // Whether `name` is new; refuses a name that names something else in the
  // base than among `mine`.
  template <class T>
  const T* shared(const std::vector<T>& mine, const std::string& name, const std::string& path);
  // The merged quantity `q` of the results, `mine` the base's or null.
  void add_quantity(const Quantity& q, const Quantity* mine);
  template <class T>
  void merge(Quantity& out, const Quantity& q, const Quantity* mine, std::shared_ptr<Rows> rows,
             const PositionMap* map, std::size_t block);
  void keep_shown(Shown& mine, const Shown& theirs, const std::string& path);

  bool all_rows() const { return row_of_.size() == base_.rows.size(); }

  const Study& base_;
  const Study& results_;
  const ResultsOptions& options_;
  AddedResults out_;
  std::vector<std::size_t> row_of_;       // each results row's position in the base
  std::vector<std::size_t> result_of_;    // each base row's position in the results, or kNoRow
  std::map<std::string, SupportPlan> plans_;   // of the supports both hold
  std::map<std::string, std::shared_ptr<const Rows::Places>> places_;   // by what is sampled
  bool any_ = false;                      // something was given for the base's rows
  // Of each quantity in the results: the rows in which they give what the
  // base lacks, and those in which they leave out what it has.
  struct Given {
    std::vector<std::size_t> fills, leaves;
  };
  std::map<std::string, Given> given_;
  // Reasons that took the place of the base's, and reasons where its values stay: how many, and the first.
  // And reasons of the results that say less than the base's, and values that the base withheld.
  bool new_rows_ = false;                 // a new quantity lacks rows, which have the caller's reason
  std::size_t reasons_ = 0, kept_ = 0, lost_ = 0, released_ = 0;
  std::string first_reason_, first_kept_, first_lost_, first_released_;
  // Of a support whose positions are fields: the rows in which the results give
  // a value of a field there that the base lacks.
  std::map<std::string, std::set<std::size_t>> on_shape_;
  std::string undescribed_;               // what the base describes and the results do not
  std::string only_results_;              // declared results of which the base does not say it
};

void Adding::check_inputs() const {
  const Metadata& m = base_.metadata;
  need(!base_.attribution && !results_.attribution, "P7",
       "a prediction takes no results and is none for another study; its rows and quantities are "
       "fixed by its attribution",
       "attribution");
  const Metadata& r = results_.metadata;
  need(r.marking == m.marking, "R2",
       "the results' marking is not the base's; the new revision keeps the base's, so both carry "
       "the same or none",
       "marking");
  need(!r.note || r.note == m.note, "R2", "the results have a note of their own, which the new revision would drop", "note");
}

void Adding::check_belong() {
  const Metadata& m = base_.metadata;
  const std::optional<std::string>& from = results_.metadata.computed_from;
  if (!from) {
    need(options_.belong, "R5",
         "the results do not say which study they were computed from (computed_from_version_id), "
         "and equal rows and inputs cannot show it; state that they belong to this base (assume_same_study) if they do",
         "computed_from_version_id");
    return;
  }
  if (m.version_id == *from) return;
  const auto known = std::find(m.ancestors.begin(), m.ancestors.end(), *from);
  // Of a file that was joined to the base, which has its rows.
  if (known == m.ancestors.end() &&
      std::find(m.added.begin(), m.added.end(), *from) != m.added.end()) {
    return;
  }
  // One that the base was made from, for instance to correct it: what was kept
  // of its rows only the caller can say.
  if (known == m.ancestors.end()) {
    const bool made_from = std::find(m.derived_from.begin(), m.derived_from.end(), *from) !=
                           m.derived_from.end();
    const std::string text = "the results were computed from the version " + *from;
    need(options_.belong, "R5",
         text +
             (made_from ? ", which this base was made from, and that does not say what was kept of "
                          "its rows"
                        : ", which is neither this base nor a version it grew from") +
             (m.version_id ? "" : " (the base is of version 3.0 and has no version id)") +
             "; state that the results belong to this base (assume_same_study) if they do",
         "computed_from_version_id");
    if (!made_from) out_.told.push_back(text + ", which the base does not know; they are added on your word");
    return;
  }
  // The rows it had stand first, in every version that grew from it.
  const std::int64_t rows = m.ancestor_rows[static_cast<std::size_t>(known - m.ancestors.begin())];
  for (std::size_t r = 0; r < row_of_.size(); ++r) {
    need(static_cast<std::int64_t>(row_of_[r]) < rows, "R5",
         "the results were computed from the version " + *from + ", which has no row ID " +
             format_i64(results_.rows[r]) + "; the base got that row later",
         "row");
  }
}

void Adding::join_rows() {
  need(!results_.rows.empty(), "R5", "the results have no rows", "row");
  row_of_ = row_positions(base_, results_.rows, "R5", "the base");
  result_of_.assign(base_.rows.size(), kNoRow);
  for (std::size_t r = 0; r < row_of_.size(); ++r) result_of_[row_of_[r]] = r;
}

template <class T>
const T* Adding::shared(const std::vector<T>& mine, const std::string& name,
                        const std::string& path) {
  const T* found = named(mine, name);
  if (found == nullptr) {
    of_results([&] { check_unused(base_, name, path); });
  }
  return found;
}

void Adding::keep_shown(Shown& mine, const Shown& theirs, const std::string& path) {
  const auto keep = [&](std::string& has, const std::string& given, const char* what) {
    need(has.empty() || given.empty() || has == given, "R3",
         path + " has another " + what + " in the results than in the base", path);
    if (has.empty()) has = given;
  };
  keep(mine.name, theirs.name, "long name");
  if (mine.description.empty() && !theirs.description.empty()) {
    out_.told.push_back(path + " is described in the results only; the description now covers "
                               "what the base holds too");
  }
  if (!mine.description.empty() && theirs.description.empty()) {
    undescribed_ += (undescribed_.empty() ? "" : ", ") + path;
  }
  keep(mine.description, theirs.description, "description");
}

void Adding::check_instances(const Support& mine, const Support& theirs) const {
  const std::string path = support_path(mine.name);
  for (std::size_t r = 0; r < row_of_.size(); ++r) {
    const std::int64_t a =
        mine.instance_ids[static_cast<std::size_t>(mine.selectors[row_of_[r]])];
    const std::int64_t b = theirs.instance_ids[static_cast<std::size_t>(theirs.selectors[r])];
    if (a == b) continue;
    throw Error("R3",
                path + ": row ID " + format_i64(results_.rows[r]) + " has instance ID " +
                    format_i64(a) + " in the base and " + format_i64(b) + " in the results",
                path);
  }
}

Support Adding::reordered(const Support& theirs) {
  const std::string path = support_path(theirs.name);
  need(all_rows(), "R5",
       path + " is new and selects an instance for each row; the results need every row of the "
              "base to add it",
       path);
  Support s = theirs;
  std::vector<std::int64_t> selectors(base_.rows.size());
  for (std::size_t r = 0; r < row_of_.size(); ++r) selectors[row_of_[r]] = theirs.selectors[r];
  s.selectors = std::move(selectors);
  if (s.changing()) {
    s.row_offsets = derive_row_offsets(s.geometry, s.selectors, path);
    s.declared_samples.reset();
    if (s.cells) {
      s.cells->row_offsets = derive_cell_row_offsets(s.cells->instance_offsets, s.selectors, path);
      s.declared_cell_samples.reset();
    }
  }
  return s;
}

void Adding::add_supports() {
  SiteIndex index;
  for (const Support& theirs : results_.supports) {
    const std::string path = support_path(theirs.name);
    const Support* mine = shared(base_.supports, theirs.name, path);
    if (mine == nullptr) {
      out_.next.supports.push_back(theirs.selecting() ? reordered(theirs) : theirs);
      continue;
    }
    of_results([&] {
      SupportPlan& plan = plans_[theirs.name] =
          plan_support(*mine, theirs, results_.rows.size(), index, mine->group ? base_.find_label(*mine->group) : nullptr);
      need(plan.added.empty(), "R3",
           plan.added.empty() ? std::string()
                              : path + ": instance ID " +
                                    format_i64(theirs.instance_ids[plan.added.front()]) +
                                    " of the batch is not in the base",
           path);
    });
    if (mine->selecting()) check_instances(*mine, theirs);
    for (Support& s : out_.next.supports) {
      if (s.name == theirs.name) keep_shown(s.shown, theirs.shown, path);
    }
  }
}

void Adding::add_axes() {
  for (const Axis& theirs : results_.axes) {
    const std::string path = axis_path(theirs.name);
    const Axis* mine = shared(base_.axes, theirs.name, path);
    if (mine == nullptr) {
      out_.next.axes.push_back(theirs);
      continue;
    }
    of_results([&] { same_axis(*mine, theirs); });
    for (Axis& a : out_.next.axes) {
      if (a.name == theirs.name) keep_shown(a.shown, theirs.shown, path);
    }
  }
}

void Adding::check_labels() {
  for (const RowLabel& theirs : results_.labels) {
    const std::string path = label_path(theirs.name);
    const RowLabel* mine = shared(base_.labels, theirs.name, path);
    if (mine == nullptr) {
      need(theirs.role == kResultRole, "R3",
           path + " of the results is not a row label of the base; a new one has the role \"result\"",
           path);
      need(all_rows(), "R5",
           path + " is new and a label misses no row; the results need every row of the base to add it",
           path);
      RowLabel l = theirs;
      std::vector<std::int64_t> codes(base_.rows.size());
      for (std::size_t r = 0; r < row_of_.size(); ++r) codes[row_of_[r]] = theirs.codes[r];
      l.codes = std::move(codes);
      out_.next.labels.push_back(std::move(l));
      any_ = true;
      continue;
    }
    // The base's status of a run stands, whatever its results say of it.
    of_results([&] { same_label(*mine, theirs, mine->role == kStatusRole); });
    if (theirs.role != mine->role && theirs.role != kCategoricalRole) {
      out_.told.push_back(other_role(*mine, theirs.role, "results"));
    }
    for (RowLabel& l : out_.next.labels) {
      if (l.name == theirs.name) keep_shown(l.shown, theirs.shown, path);
    }
    // What a run has become can differ from what it was when it was handed
    // out; the base's status stands unless the caller changes it.
    if (mine->role == kStatusRole) {
      std::string first, change;
      std::size_t n = 0, unknown = 0;
      for (std::size_t r = 0; r < row_of_.size(); ++r) {
        const std::int64_t a = mine->codes[row_of_[r]], b = theirs.codes[r], id = results_.rows[r];
        const std::string &was = mine->categories[static_cast<std::size_t>(a)],
                          &now = theirs.categories[static_cast<std::size_t>(b)];
        const bool changed = std::any_of(options_.status.begin(), options_.status.end(),
                                         [&](const auto& given) { return given.first == id; });
        if (was == now || changed) continue;
        if (n++ == 0) first = "row ID " + format_i64(id) + " is " + quoted(now) + " in the results and " + quoted(was) + " in the base, and stays so";
        const bool known = std::find(mine->categories.begin(), mine->categories.end(), now) != mine->categories.end();
        if (!known) ++unknown;
        else if (n - unknown <= 5) change += (change.empty() ? "" : ", ") + format_i64(id) + ": " + quoted(now);
      }
      if (n > 0) {
        out_.told.push_back(path + ": " + first + (n == 1 ? "" : ", and " + std::to_string(n - 1) + " more differ") +
                            (change.empty() ? "; the base has no such status"
                                            : ". To change it, give status={" + change + (n - unknown > 5 ? ", and so on" : "") + "} with the call"));
      }
      continue;
    }
    if (mine->role != kResultRole) ++out_.compared;
    for (std::size_t r = 0; r < row_of_.size(); ++r) {
      const std::int64_t a = mine->codes[row_of_[r]], b = theirs.codes[r];
      if (a == b) continue;
      throw Error("R3",
                  path + ": row ID " + format_i64(results_.rows[r]) + " is " +
                      quoted(mine->categories[static_cast<std::size_t>(a)]) +
                      " in the base and " + quoted(mine->categories[static_cast<std::size_t>(b)]) +
                      " in the results",
                  path);
    }
  }
  need(!results_.generalisation_group ||
           results_.generalisation_group == base_.generalisation_group,
       "R3", "the results' generalisation group is not the base's", kGeneralisationGroupPath);
}

void Adding::change_status() {
  if (options_.status.empty()) return;
  RowLabel* label = nullptr;
  for (RowLabel& l : out_.next.labels) {
    if (l.role == kStatusRole) label = &l;
  }
  need(label != nullptr, "R5", "the base has no status label to change", "label");
  const std::string path = label_path(label->name);
  std::vector<std::int64_t> ids;
  for (const auto& change : options_.status) ids.push_back(change.first);
  const std::vector<std::size_t> rows = row_positions(results_, ids, "R5", "the results");
  std::vector<std::int64_t>& codes = label->codes.edit();
  for (std::size_t k = 0; k < rows.size(); ++k) {
    const std::string& category = options_.status[k].second;
    const auto at = std::find(label->categories.begin(), label->categories.end(), category);
    need(at != label->categories.end(), "R5",
         path + " has no category " + quoted(category), path);
    std::int64_t& code = codes[row_of_[rows[k]]];
    any_ = any_ || code != at - label->categories.begin();
    code = at - label->categories.begin();
  }
}

void Adding::add_mesh_labels() {
  for (const MeshLabel& theirs : results_.mesh_labels) {
    const std::string path = mesh_label_path(theirs.name);
    const MeshLabel* mine = shared(base_.mesh_labels, theirs.name, path);
    if (mine != nullptr) {
      of_results([&] {
        same_mesh_label(*mine, theirs, *base_.find_support(mine->support),
                        *results_.find_support(theirs.support), plans_.at(mine->support));
      });
      for (MeshLabel& l : out_.next.mesh_labels) {
        if (l.name != theirs.name) continue;
        keep_shown(l.shown, theirs.shown, path);
        l.categories = theirs.categories;   // the base's, then new ones
      }
      continue;
    }
    // On a support of the base it would follow the results' order of sites.
    need(base_.find_support(theirs.support) == nullptr, "R3",
         path + " is a new mesh label of a support that the base has; results add mesh labels "
                "with new supports alone",
         path);
    out_.next.mesh_labels.push_back(theirs);
  }
}

void Adding::add_correspondences() {
  for (const Correspondence& theirs : results_.correspondences) {
    const std::string path = correspondence_path(theirs.name);
    const Correspondence* mine = shared(base_.correspondences, theirs.name, path);
    if (mine == nullptr) {
      out_.next.correspondences.push_back(theirs);
      continue;
    }
    of_results([&] { same_correspondence(*mine, theirs); });
    for (Correspondence& c : out_.next.correspondences) {
      if (c.name == theirs.name) keep_shown(c.shown, theirs.shown, path);
    }
  }
}

template <class T>
void Adding::merge(Quantity& out, const Quantity& q, const Quantity* mine,
                   std::shared_ptr<Rows> rows, const PositionMap* map, std::size_t block) {
  const std::string path = quantity_path(q.name);
  Sides<T> sides;
  if (mine != nullptr) {
    sides.mine = *mine->values.as<T>();
    sides.my_codes = mine->reasons;
  }
  sides.theirs = aligned(*q.values.as<T>(), map, block);
  sides.their_codes = aligned(q.reasons, map, block);
  if (mine == nullptr && !all_rows()) {
    need(q.values.dtype() != DType::Int64, "R5",
         path + " is a new int64 quantity, which misses no value; the results need every row of "
                "the base to add it",
         path);
    need(options_.missing.has_value() || rows->size() == 0, "R5",
         path + " is new and the results lack " +
             std::to_string(base_.rows.size() - row_of_.size()) +
             " rows of the base; name the reason why their values are missing (missing)",
         path);
    sides.missing = options_.missing.value_or(kUnspecified);
    new_rows_ = true;
  }
  const auto merge = std::make_shared<Merge<T>>(sides, rows);
  // One pass over both decides the values given again and what is still
  // missing; writing makes the second.
  const bool input = !q.role.empty();
  const auto before = out_.added + out_.repeated + reasons_;
  bool missing = false;
  // Part of a row's values from one run and the rest from another are not a
  // result. Values that complete a row come with those that the base has.
  bool fills = false, leaves = false;
  Given& given = given_[q.name];
  const Support* shape = q.support.empty() ? nullptr : base_.find_support(q.support);
  std::set<std::size_t>* on_shape =
      shape != nullptr && shape->position_fields() ? &on_shape_[shape->name] : nullptr;
  for (std::size_t r = 0; r < rows->rows(); ++r) {
    const std::size_t first = rows->start(r), n = rows->start(r + 1) - first;
    if (rows->theirs(r) == kNoRow && mine != nullptr && mine->reasons.empty()) continue;
    fills = leaves = false;
    merge->each_part(first, n, [&](std::size_t at, std::size_t part, const T* a,
                                   const std::uint8_t* a_codes, const T* b,
                                   const std::uint8_t* b_codes) {
      for (std::size_t k = 0; k < part; ++k) {
        missing = missing || merge->code(a, a_codes, b, b_codes, k) != kPresent;
        const bool have = a != nullptr && (a_codes == nullptr || a_codes[k] == kPresent);
        const std::uint8_t why = b_codes == nullptr ? kPresent : b_codes[k];
        const std::uint8_t had = a_codes == nullptr ? kPresent : a_codes[k];
        const bool both = a != nullptr && b != nullptr;
        // A place that can have no value has none in either file.
        if (both && (why == kNotApplicable) != (had == kNotApplicable)) {
          const bool base = why == kNotApplicable;     // it is the base that has one
          const std::uint8_t other = base ? had : why;
          if (other == kPresent || other == kWithheld) {
            throw Error("R6",
                        path + ": row ID " + format_i64(base_.rows[r]) + " has " +
                            (other == kPresent ? shown(base ? a[k] : b[k]) : std::string("a value that is withheld")) + " in the " +
                            (base ? "base" : "results") + ", at value " + std::to_string(at + k) + " of the row, and the " +
                            (base ? "results say that it is not applicable there. Where they only lack it, give \"not observed\""
                                  : "base says that it is not applicable there. Where the base is wrong, write it again with another reason"),
                        path);
          }
        }
        if (b == nullptr || why != kPresent) {
          leaves = leaves || have;
          if (!both) continue;
          const auto place = [&] { return quoted(q.name) + " in row ID " + format_i64(base_.rows[r]); };
          if (have && (why == kFailed || why == kWithheld)) {
            if (kept_++ == 0) first_kept_ = place() + " (" + quoted(reason_name(why)) + ")";
          } else if (!have && says_more(why, had)) {
            if (reasons_++ == 0) {
              first_reason_ = place() + ", which was " + quoted(reason_name(had)) + " and is now " + quoted(reason_name(why));
            }
          } else if (!have && why != had && why != kUnspecified) {
            if (lost_++ == 0) first_lost_ = place() + " stays " + quoted(reason_name(had)) + ", where the results say " + quoted(reason_name(why));
          }
          continue;
        }
        if (had == kWithheld && released_++ == 0) first_released_ = quoted(q.name) + " in row ID " + format_i64(base_.rows[r]);
        if (!have) {
          ++out_.added;
          fills = true;
          continue;
        }
        if (equal_bits(a[k], b[k])) {
          if (!input) ++out_.repeated;
          continue;
        }
        throw Error(input ? "R3" : "R6",
                    path + ": row ID " + format_i64(base_.rows[r]) + " has " +
                        shown(a[k]) + " in the base and " + shown(b[k]) + " in the results, at " +
                        "value " + std::to_string(at + k) + " of the row" +
                        (input ? "; an input is the same in both"
                               : "; results fill in what is missing and replace nothing"),
                    path);
      }
    });
    need(!fills || !leaves, "R5",
         path + ": the results complete row ID " + format_i64(base_.rows[r]) +
             " and leave out values that the base has there. Give the whole row, so that the "
             "values that both have show that it is the same result",
         path);
    if (on_shape != nullptr && fills) on_shape->insert(r);
    if (fills) given.fills.push_back(r);
    if (leaves) given.leaves.push_back(r);
  }
  if (input) {   // equal, so the base's stand
    ++out_.compared;
    return;
  }
  any_ = any_ || mine == nullptr || out_.added + out_.repeated + reasons_ != before;
  out.values = QuantityValues(Array<T>(std::make_shared<MergedValues<T>>(merge)));
  out.reasons = missing ? Array<std::uint8_t>(std::make_shared<MergedCodes<T>>(merge))
                        : Array<std::uint8_t>();
}

void Adding::add_quantity(const Quantity& q, const Quantity* mine) {
  const std::string path = quantity_path(q.name);
  if (mine != nullptr) {
    // A results file that was handed out before the bounds grew has the old.
    of_results([&] { same_quantity(*mine, q, Bounds::Within); });
    if (q.result != mine->result) only_results_ += (only_results_.empty() ? "" : ", ") + quoted(q.name);
  } else {
    need(q.role.empty(), "R5",
         path + " is an input that the base lacks; results add results. Where the same shapes or "
                "designs were run at other conditions, make a new study whose rows are the runs, and "
                "name this one in derived_from_version_ids",
         path);
    need(q.association != Association::Constant, "R5",
         path + " is a constant that the base lacks; a constant belongs to the whole study, and "
                "results add results", path);
  }
  Quantity out = mine != nullptr ? *mine : q;
  if (mine != nullptr) {
    keep_shown(out.shown, q.shown, path);
    out.result = mine->result || q.result;
  }
  if (q.association != Association::Constant) {
    // The base's rows on the quantity's own dimensions.
    const Support* support = q.support.empty() ? nullptr : named(out_.next.supports, q.support);
    const Support* theirs = q.support.empty() ? nullptr : results_.find_support(q.support);
    const bool cells = q.association == Association::Cell;
    const QuantityShape shape = shape_of(results_, q);
    const std::size_t block =
        static_cast<std::size_t>(shape.trailing(shape.dims.size() - q.axes.size()).values());
    const bool packed = support != nullptr && support->changing();
    std::shared_ptr<const Rows::Places>& places =
        places_[packed ? q.support + (cells ? "/cells" : "/sites") : std::string()];
    if (!places) {
      auto made = std::make_shared<Rows::Places>();
      made->starts.push_back(0);
      const auto offsets = [&](const Support& s) -> const Array<std::int64_t>& {
        return cells ? s.cells->row_offsets : s.row_offsets;
      };
      for (std::size_t r = 0; r < base_.rows.size(); ++r) {
        const std::size_t in = result_of_[r];
        made->starts.push_back(packed ? static_cast<std::size_t>(offsets(*support)[r + 1]) : r + 1);
        made->theirs.push_back(in == kNoRow || !packed
                                   ? in
                                   : static_cast<std::size_t>(offsets(*theirs)[in]));
      }
      places = std::move(made);
    }
    const auto rows = std::make_shared<Rows>(
        places, packed ? block : static_cast<std::size_t>(shape.trailing(1).values()));
    const auto plan = plans_.find(q.support);
    const PositionMap* map = plan == plans_.end() ? nullptr
                             : cells              ? &plan->second.cells
                                                  : &plan->second.sites;
    q.values.visit([&](const auto& values) {
      using T = typename std::decay_t<decltype(values)>::value_type;
      merge<T>(out, q, mine, rows, map, block);
    });
  }
  if (mine == nullptr) {
    out_.next.quantities.push_back(std::move(out));
    return;
  }
  for (Quantity& o : out_.next.quantities) {
    if (o.name == q.name) o = std::move(out);
  }
}

void Adding::check_shapes() const {
  for (const Support& mine : base_.supports) {
    const Support* theirs = results_.find_support(mine.name);
    if (!mine.position_fields() || theirs == nullptr) continue;
    const auto here = position_components(base_, mine), there = position_components(results_, *theirs);
    const std::size_t sites = mine.site_ids.size();
    std::array<Array<std::uint8_t>, kMaxDimensions> codes;   // in the base's order of sites
    std::vector<Window<std::uint8_t>> had, given;
    for (std::size_t c = 0; c < mine.dimensions; ++c) {
      codes[c] = aligned(there[c]->reasons, &plans_.at(mine.name).sites, 1);
      had.emplace_back(here[c]->reasons);
      given.emplace_back(codes[c]);
    }
    const auto on_shape = on_shape_.find(mine.name);
    for (std::size_t r = 0; sites != 0 && r < row_of_.size(); ++r) {
      const bool valued = on_shape != on_shape_.end() && on_shape->second.count(row_of_[r]) != 0;
      bool fills = false, lacks = false, leaves = false;
      for (std::size_t c = 0; c < mine.dimensions; ++c) {
        const std::uint8_t* a = here[c]->reasons.empty() ? nullptr : had[c].at(row_of_[r] * sites, sites);
        const std::uint8_t* b = there[c]->reasons.empty() ? nullptr : given[c].at(r * sites, sites);
        for (std::size_t k = 0; k < sites; ++k) {
          const bool present = b == nullptr || b[k] == kPresent;
          lacks = lacks || !present;
          leaves = leaves || (!present && (a == nullptr || a[k] == kPresent));
          fills = fills || (present && a != nullptr && a[k] != kPresent);
        }
      }
      need((!fills || !lacks) && (!valued || !leaves), "R5",
           support_path(mine.name) + ": the results give values for row ID " +
               format_i64(results_.rows[r]) +
               " and leave out some of its positions. Give all of them, so that the ones the base "
               "has show that it is the same shape",
           support_path(mine.name));
    }
  }
}

bool Adding::leaves(const Quantity& q, std::size_t r) const {
  const auto theirs = given_.find(q.name);
  return theirs != given_.end() ? std::binary_search(theirs->second.leaves.begin(), theirs->second.leaves.end(), r) : has_values(q, r);
}

bool Adding::has_values(const Quantity& q, std::size_t r, const Quantity* where) const {
  if (q.association == Association::Constant) return false;
  const QuantityShape shape = shape_of(base_, q);
  std::size_t first = r, end = r + 1, width = static_cast<std::size_t>(shape.trailing(1).values());
  const Support* s = q.support.empty() ? nullptr : base_.find_support(q.support);
  if (s != nullptr && s->changing()) {
    const Array<std::int64_t>& offsets = q.association == Association::Cell ? s->cells->row_offsets : s->row_offsets;
    first = static_cast<std::size_t>(offsets[r]);
    end = static_cast<std::size_t>(offsets[r + 1]);
    width = static_cast<std::size_t>(shape.trailing(shape.dims.size() - q.axes.size()).values());
  }
  if (q.reasons.empty()) return first * width != end * width;
  Window<std::uint8_t> codes(q.reasons);
  if (where != nullptr) {        // of the same shape
    Window<std::uint8_t> others(where->reasons);
    for (std::size_t at = first * width; at < end * width;) {
      const std::size_t n = std::min(end * width - at, std::size_t(1) << 18);
      const std::uint8_t *c = codes.at(at, n), *o = where->reasons.empty() ? nullptr : others.at(at, n);
      for (std::size_t k = 0; k < n; ++k) {
        if (c[k] != kPresent && (o == nullptr || o[k] == kPresent)) return false;
      }
      at += n;
    }
  }
  for (std::size_t at = first * width; at < end * width;) {
    const std::size_t n = std::min(end * width - at, std::size_t(1) << 18);
    const std::uint8_t* c = codes.at(at, n);
    if (std::find(c, c + n, kPresent) != c + n) return true;
    at += n;
  }
  return false;
}

void Adding::check_together() const {
  std::map<std::string, std::vector<const Quantity*>> together;   // of the base
  for (const Quantity& q : base_.quantities) {
    if (q.role.empty() && q.association != Association::Constant) together[one_result(base_, q)].push_back(&q);
  }
  for (const auto& [name, given] : given_) {
    if (given.fills.empty()) continue;
    const Quantity& q = *results_.find_quantity(name);
    const auto with = together.find(one_result(results_, q));
    if (with == together.end()) continue;
    for (const Quantity* other : with->second) {
      if (other->name == name) continue;
      // What describes one component says nothing of the others, nor of what describes those, unless
      // the two are components of one vector themselves.
      const bool mates = !q.component.vector.empty() && q.component.vector == other->component.vector;
      const std::string& about = other->relation.empty() ? other->name : other->relation.of;
      if (!q.relation.empty() && !mates && about != q.relation.of) continue;
      // Two that describe one value need that value alone: where both files have it, it shows that they are of one result.
      const bool siblings = !mates && !q.relation.empty() && !other->relation.empty();
      const Quantity* of = siblings ? base_.find_quantity(q.relation.of) : nullptr;
      for (const std::size_t r : given.fills) {
        if (!leaves(*other, r) || (of != nullptr && has_values(*of, r, other) && !leaves(*of, r))) continue;
        need(false, "R5",
             quantity_path(name) + ": the results give it in row ID " + format_i64(base_.rows[r]) + " and leave out values of " +
                 quantity_path(other->name) + " that the base has there. " +
                 (mates || (q.relation.empty() && other->relation.empty()) ? "The two are components of one vector"
                  : siblings ? "Both describe " + quantity_path(q.relation.of) + ", which is not in both files wherever the base has " + other->name
                             : "One of the two describes the other") +
                 ", so give both, and the values that both files have show that it is the same result",
             quantity_path(name));
      }
    }
  }
}

std::string Adding::lost() const {
  return (lost_ == 1 ? std::string("1 value keeps the reason of the base, which says more: ")
                     : std::to_string(lost_) + " values keep the reasons of the base, which say more, such as ") +
         first_lost_;
}

void Adding::tell_reasons() {
  if (reasons_ > 0) {
    out_.told.push_back((reasons_ == 1 ? std::string("1 value stays missing, for the reason that the results give: ")
                                       : std::to_string(reasons_) + " values stay missing, for the reasons that the results give, such as ") +
                        first_reason_);
  }
  if (kept_ > 0) {
    out_.told.push_back((kept_ == 1 ? std::string("the base has a value that the results have not, and keeps it: ")
                                    : "the base has " + std::to_string(kept_) + " values that the results have not, and keeps them, such as ") +
                        first_kept_ + ". To take a value back, write a corrected study");
  }
  if (lost_ > 0) out_.told.push_back(lost());
  if (released_ > 0) {
    out_.told.push_back((released_ == 1 ? std::string("1 value that the base withholds is given now: ")
                                        : std::to_string(released_) + " values that the base withholds are given now, such as ") +
                        first_released_);
  }
}

void Adding::add_quantities() {
  for (const Quantity& q : results_.quantities) {
    add_quantity(q, shared(base_.quantities, q.name, quantity_path(q.name)));
  }
  check_together();
  tell_reasons();
  std::set<std::string> filled;
  for (const auto& [name, given] : given_) {
    if (!given.fills.empty()) filled.insert(name);
  }
  tell_undescribed(base_, results_, &filled, out_.told);
  if (!only_results_.empty()) {
    out_.told.push_back("only one of the two files says that these are results, and the revision says so: " + only_results_);
  }
  if (options_.missing && !new_rows_) {
    out_.told.push_back("the reason \"" + std::string(reason_name(*options_.missing)) + "\" for missing rows was not used: it is for the rows that a new "
                        "quantity lacks, and " + (all_rows() ? "the results have every row" : "the base has every quantity of the results"));
  }
  if (!undescribed_.empty()) {
    out_.told.push_back("the results do not describe " + undescribed_ +
                        "; the base's descriptions now cover them too");
  }
  need(any_, "R5", "the results hold no result for the base's rows: no value that is present, no reason that says more, no new "
                   "quantity or row label, and no status is changed" + (lost_ > 0 ? ". " + lost() : std::string()) +
                   (kept_ > 0 ? ". The base has values that the results have not, such as " + first_kept_ + "; to take a value back, write a corrected study"
                              : std::string()), "the results");
}

// Whether the inputs that both files hold would show it if two rows of the results were exchanged.
void Adding::tell_unchecked_rows() {
  const std::size_t n = results_.rows.size();
  std::vector<std::string> of_row(n);
  const auto take = [&](std::size_t r, const auto& value) {
    of_row[r].append(reinterpret_cast<const char*>(&value), sizeof value);
  };
  for (const RowLabel& l : results_.labels) {
    if (l.role == kStatusRole || l.role == kResultRole || base_.find_label(l.name) == nullptr) continue;
    for (std::size_t r = 0; r < n; ++r) take(r, l.codes[r]);
  }
  for (const Quantity& q : results_.quantities) {
    if (q.role.empty() || q.association != Association::Row || !q.axes.empty() || base_.find_quantity(q.name) == nullptr) continue;
    q.values.visit([&](const auto& held) {
      for (std::size_t r = 0; r < n; ++r) take(r, held[r]);
    });
  }
  std::vector<std::string> each = of_row;
  std::sort(each.begin(), each.end());
  if (out_.compared > 0 && std::adjacent_find(each.begin(), each.end()) == each.end()) return;
  std::string ids;
  for (std::size_t r = 0; r < n && r < 5; ++r) ids += (r == 0 ? "" : ", ") + format_i64(results_.rows[r]);
  out_.told.push_back((out_.compared == 0 ? "no input that the study has is in the results, so nothing was compared"
                                          : "some rows of the results have the same inputs, so these cannot show a mix-up") +
                      std::string(": only the row IDs of the results, ") + ids + (n > 5 ? " and so on" : "") +
                      ", say which run each value belongs to. row_ids of the results gives them, and an input that is "
                      "repeated there is compared");
}

AddedResults Adding::add(std::int64_t revision) {
  const Metadata metadata = continued(base_, results_, revision, options_.stated, &out_.told);
  check_inputs();
  join_rows();
  check_belong();
  Study& next = out_.next;
  next = base_;
  next.stored.reset();
  next.spool.reset();
  next.metadata = metadata;
  next.version = kLatest;
  add_supports();
  add_axes();
  check_labels();
  change_status();
  add_mesh_labels();
  add_correspondences();
  add_quantities();
  tell_unchecked_rows();
  check_shapes();
  place(next.supports, base_.supports.size());
  place(next.axes, base_.axes.size());
  place(next.quantities, base_.quantities.size());
  place(next.correspondences, base_.correspondences.size());
  place(next.labels, base_.labels.size());
  place(next.mesh_labels, base_.mesh_labels.size());
  // Its values are those of two valid studies. A new support's rows are in
  // another order than they were.
  for (const Support& s : next.supports) {
    if (base_.find_support(s.name) == nullptr) check_support_rows(s, next.rows.size());
  }
  check_links(next);
  check_declarations(next);
  next.decided = true;
  return std::move(out_);
}

}  // namespace

namespace {

std::string shown(const std::optional<std::string>& text) {
  if (!text) return "none";
  if (text->size() <= 80) return "\"" + *text + "\"";
  std::size_t end = 77;
  while (end > 0 && (static_cast<unsigned char>((*text)[end]) & 0xc0) == 0x80) --end;   // no character is cut
  return "\"" + text->substr(0, end) + "...\"";
}

std::string shown(const NoteValue& value) {
  if (const auto* text = std::get_if<std::string>(&value)) return shown(std::optional<std::string>(*text));
  if (const auto* whole = std::get_if<std::int64_t>(&value)) return format_i64(*whole);
  return internal::format_f64(std::get<double>(value));
}

bool same_note(const NoteValue& a, const NoteValue& b) {
  const double *x = std::get_if<double>(&a), *y = std::get_if<double>(&b);
  if ((x == nullptr) == (y == nullptr)) return x != nullptr ? equal_bits(*x, *y) : a == b;
  // 3 from one language is 3.0 from another.
  const double real = x != nullptr ? *x : *y;
  const auto* whole = std::get_if<std::int64_t>(x != nullptr ? &b : &a);
  return whole != nullptr && std::abs(real) < 9223372036854775808.0 && real == std::floor(real) &&
         static_cast<std::int64_t>(real) == *whole;
}

// The notes of the joined file: the study's, and those that the caller gives.  One of the added file
// that is neither would be lost.
void settle_notes(Metadata& next, const Metadata& added, const KeyedNotes& stated, std::vector<std::string>* told,
                  std::vector<std::string>& stands) {
  for (const auto& note : next.keyed_notes) {
    if (added.keyed_notes.count(note.first) == 0 && stated.count(note.first) == 0) stands.push_back("the note \"" + note.first + "\"");
  }
  for (const auto& [key, value] : added.keyed_notes) {
    const auto mine = next.keyed_notes.find(key);
    const bool has = mine != next.keyed_notes.end();
    need(stated.count(key) != 0 || (has && same_note(mine->second, value)), "R2",
         "the note \"" + key + "\" of the file that is added says " + shown(value) + ", and " +
             (has ? "that of the study " + shown(mine->second) : std::string("the study has none")) +
             ". Say what the joined file has, as notes={\"" + key + "\": \"...\"}",
         keyed_note_path(key));
  }
  for (const auto& [key, value] : stated) {
    const auto mine = next.keyed_notes.find(key);
    if (told != nullptr && mine != next.keyed_notes.end() && !same_note(mine->second, value)) {
      told->push_back("the note \"" + key + "\" was " + shown(mine->second) + " and is now " + shown(value));
    }
    next.keyed_notes.insert_or_assign(key, value);
  }
  if (!stated.empty()) check_keyed_notes(next.keyed_notes, kLatest);
}

// The file that joins two studies has one title, license, references and source.  Where the added
// study says another than the base, neither is true of all rows, so the caller says what is.
void settle_texts(Metadata& next, const Metadata& added, const Texts& stated, std::vector<std::string>& stands) {
  const std::pair<const char*, std::optional<std::string> Metadata::*> all[] = {
      {"title", &Metadata::title}, {"license", &Metadata::license},
      {"references", &Metadata::references}, {"source", &Metadata::source}};
  for (const auto& [key, slot] : all) {
    const auto said = stated.find(key);
    if (said != stated.end()) {
      next.*slot = said->second.empty() ? std::nullopt : std::optional<std::string>(said->second);
      continue;
    }
    // A file that says nothing of where its numbers come from would stand under the study's own words.
    need(key != std::string("source") || !(next.*slot) || added.*slot, "R2",
         "the study says that its numbers come from " + shown(next.*slot) + ", and the file added to it does not say where its "
             "own come from. The joined file has one source for all its rows, so say what it is, as source=\"...\": the study's "
             "own text where that is right for them too",
         key);
    need(!(added.*slot) || added.*slot == next.*slot, "R2",
         std::string("the ") + key + " of the study is " + shown(next.*slot) + " and that of the file added to it " +
             shown(added.*slot) + ". The joined file has one for all its rows, so say what it is, as " + key + "=\"" +
             (key == std::string("source") ? "solver A for runs 1 to 40, solver B for 41 to 60" : "...") + "\"",
         key);
    if (next.*slot && !(added.*slot)) stands.push_back(std::string("the ") + key);
  }
}

}  // namespace

Metadata continued(const Study& from, const Study& added, std::int64_t revision,
                   const Stated& stated, std::vector<std::string>* told) {
  const Metadata& base = from.metadata;
  need(!base.computed_from, "R1",
       "the base holds results for rows of another study (computed_from_version_id); add them to "
       "that study instead",
       "computed_from_version_id");
  Metadata next = base;
  if (!next.file_id) next.file_id = new_version_id();
  const std::int64_t parent = base.revision.value_or(1);
  need(revision > parent, "R1",
       "revision " + format_i64(revision) + " is not later than the base's revision " +
           format_i64(parent),
       "revision");
  next.revision = revision;
  next.parent_revision = parent;
  std::vector<std::string> stands;   // over what is added, which does not say it
  settle_texts(next, added.metadata, stated.texts, stands);
  settle_notes(next, added.metadata, stated.notes, told, stands);
  if (told != nullptr && !stands.empty()) {
    std::string all;
    const std::size_t shown_ones = std::min<std::size_t>(stands.size(), 6), more = stands.size() - shown_ones;
    for (std::size_t k = 0; k < shown_ones; ++k) {
      all += (k == 0 ? "" : k + 1 == shown_ones && more == 0 ? " and " : ", ") + stands[k];
    }
    if (more > 0) all += " and " + std::to_string(more) + " more";
    told->push_back("the file that is added does not have " + all + ", so the study's now " + (stands.size() == 1 ? "covers" : "cover") +
                    " what it adds too; title=\"...\", notes={...} and so on change them");
  }
  next.ancestors.clear();
  next.ancestor_rows.clear();
  if (base.version_id) {
    next.ancestors.push_back(*base.version_id);
    next.ancestor_rows.push_back(static_cast<std::int64_t>(from.rows.size()));
    const auto more = static_cast<std::ptrdiff_t>(std::min(base.ancestors.size(), kMaxAncestors - 1));
    next.ancestors.insert(next.ancestors.end(), base.ancestors.begin(), base.ancestors.begin() + more);
    next.ancestor_rows.insert(next.ancestor_rows.end(), base.ancestor_rows.begin(),
                              base.ancestor_rows.begin() + more);
  }
  // The file that the new rows or results came in, then the versions it grew
  // from and the files that went into it, before those the base has.
  std::vector<std::string> from_added;
  const auto take = [&](const std::vector<std::string>& ids) {
    for (const std::string& id : ids) {
      const auto has = [&](const std::vector<std::string>& list) {
        return std::find(list.begin(), list.end(), id) != list.end();
      };
      if (!has(from_added) && !has(next.ancestors)) from_added.push_back(id);
    }
  };
  if (added.metadata.version_id) take({*added.metadata.version_id});
  take(added.metadata.ancestors);
  take(added.metadata.added);
  take(next.added);
  if (from_added.size() > kMaxAncestors) from_added.resize(kMaxAncestors);
  next.added = std::move(from_added);
  // What the rows of either were made from.
  for (const std::string& id : added.metadata.derived_from) {
    const std::vector<std::string>& has = next.derived_from;
    if (has.size() < kMaxAncestors && std::find(has.begin(), has.end(), id) == has.end()) {
      next.derived_from.push_back(id);
    }
  }
  next.version_id.reset();
  next.created.reset();
  next.writer.reset();
  return next;
}

AddedResults add_results(const Study& base, const Study& results, std::int64_t revision,
                         const ResultsOptions& options) {
  need(!options.missing || (*options.missing > kPresent && *options.missing <= kMaxReason), "X12",
       "the reason for missing rows is a reason code of 1 to 5", "missing");
  validate(base);
  validate(results);
  Study mine = base, theirs = results;
  std::vector<std::string> told;
  reconcile(mine, theirs, &told);
  // A category that no row of the results has is none that they would add.
  for (RowLabel& l : theirs.labels) {
    const RowLabel* has = mine.find_label(l.name);
    if (has == nullptr || l.categories.size() <= has->categories.size()) continue;
    const auto n = static_cast<std::int64_t>(has->categories.size());
    if (std::none_of(l.codes.begin(), l.codes.end(), [&](std::int64_t c) { return c >= n; })) {
      l.categories = has->categories;
    }
  }
  AddedResults out = Adding(mine, theirs, options).add(revision);
  out.told.insert(out.told.begin(), told.begin(), told.end());
  return out;
}

}  // namespace exchange
}  // namespace gamut_core
