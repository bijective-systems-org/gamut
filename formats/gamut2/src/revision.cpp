// A new revision of a gamut/2 study (SPEC.md section 6): the rules
// that decide whether a base and a batch compose, and the composition. Its
// publication is publish.cpp's.
#include "revision.hpp"

#include <algorithm>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <type_traits>
#include <utility>
#include <vector>

#include "align.hpp"
#include "compose.hpp"
#include "frames.hpp"
#include "names.hpp"
#include "results.hpp"
#include "types.hpp"

namespace gamut_core {
namespace exchange {

namespace {

using internal::format_i64;

void need(bool ok, const char* rule, const std::string& message, const std::string& path) {
  if (!ok) throw Error(rule, message, path);
}

// Every member of one collection of the base is in the batch, and no other.
template <class T>
void same_names(const std::vector<T>& base, const std::vector<T>& batch,
                std::string (*path_of)(const std::string&), const std::string& kind) {
  for (const T& x : base) {
    if (named(batch, x.name) != nullptr) continue;
    throw Error("R3", path_of(x.name) + " is missing from the batch; it holds every " + kind +
                          " of the base",
                path_of(x.name));
  }
  for (const T& x : batch) {
    if (named(base, x.name) != nullptr) continue;
    throw Error("R3", path_of(x.name) + " of the batch is not a " + kind + " of the base",
                path_of(x.name));
  }
}

// --- composing -----------------------------------------------------------

void check_annotation(const Study& base, const Study& batch) {
  need(!batch.metadata.note || batch.metadata.note == base.metadata.note, "R2",
       "the batch has a note of its own; a revision keeps the base's note, so the batch's would be lost",
       "note");
  need(!batch.metadata.computed_from, "R2",
       "the batch holds results for rows of another study (computed_from_version_id); add them "
       "to that study instead",
       "computed_from_version_id");
}

// The revision has the base's long names and descriptions.
void check_words(const Study& base, const Study& batch, std::vector<std::string>* told) {
  const Words words = words_of(base, batch);
  if (!words.other.empty()) {
    const Words::Said& w = words.other.front();
    throw Error("R2", w.path + " has another " + w.what + " in the batch than in the base, which the revision would drop", w.path);
  }
  if (!words.second.empty()) {
    throw Error("R2", said_by_one("the batch", words.second, "the revision has the base's words and would drop this. Give both files the same words"),
                words.second.front().path);
  }
  if (told != nullptr && !words.first.empty()) {
    told->push_back(said_by_one("the base", words.first, "this now covers the rows of the batch too"));
  }
}

// Extend just the working copy. The other study supplies the declaration,
// but the number of values is set by this study's rows and geometry.
void fill_results(Study& target, const Study& other, const char* side, std::vector<std::string>* told) {
  const std::size_t known = target.quantities.size();
  std::string filled;
  for (const Quantity& q : other.quantities) {
    if (target.find_quantity(q.name)) continue;
    const auto path = quantity_path(q.name);
    need(q.result && q.role.empty() && q.association != Association::Constant && q.values.dtype() != DType::Int64,
         "R3", path + " is missing from the " + side + ". Only declared floating-point results can be filled", path);
    if (!q.component.vector.empty()) {
      // The two files cannot contribute different directions or names
      // to a single vector. An entire new vector can be added together.
      for (std::size_t i = 0; i < known; ++i) {
        need(target.quantities[i].component.vector != q.component.vector, "R3",
             path + " is only in one file. Give the same components of \"" + q.component.vector + "\" in both", path);
      }
    }
    if (auto issue = repeated_statistic(target, &q)) throw Error("R3", issue->what(), issue->path());
    Quantity missing = q;
    const auto shape = check_quantity_shape(target, q);
    const auto n = static_cast<std::size_t>(shape.size.values());
    if (q.values.dtype() == DType::Float32) {
      missing.values = repeated(std::numeric_limits<float>::quiet_NaN(), n);
    } else {
      missing.values = repeated(std::numeric_limits<double>::quiet_NaN(), n);
    }
    missing.reasons = repeated(kUnspecified, n);
    target.quantities.push_back(std::move(missing));
    if (told) {
      if (!filled.empty()) filled += ", ";
      filled += "\"" + q.name + "\"";
    }
  }
  if (target.quantities.size() == known) return;
  place(target.quantities, known);
  if (told) told->push_back("the " + std::string(side) + " lacks " + filled +
                            ". These results are missing (unspecified) for its rows");
}

void check_new_rows(const Study& base, const Study& batch) {
  need(!batch.rows.empty(), "R4", "the batch has no rows; a revision adds at least one", "row");
  const std::set<std::int64_t> known(base.rows.begin(), base.rows.end());
  for (const std::int64_t id : batch.rows) {
    if (known.count(id) == 0) continue;
    throw Error("R4",
                "row ID " + format_i64(id) +
                    " is already a row of the base; a new observation takes a new ID",
                "row");
  }
}

// The counts the changing or moving support `base` has in the revision of
// `rows` rows. An instance in both inputs of a changing support has the same
// sites and cells, so each batch row keeps its segments' lengths and the
// sampled sites and cells add up; the catalog grows by the new instances'
// sites, cells and references. A moving support keeps its sites and grows
// its catalog only, in the plan's form (ChangingPlan): no samples or cells.
ChangingCounts planned_counts(const Support& base, const Support& batch, const SupportPlan& plan,
                              std::uint64_t rows) {
  if (base.moving()) {
    return {std::uint64_t(base.instance_ids.size()) + plan.added.size(),
            std::uint64_t(base.site_ids.size()), rows, 0, base.dimensions};
  }
  // Without cells the cell counts of both, and of the plan, are 0.
  const ChangingCounts in = changing_counts(batch);
  ChangingCounts c = changing_counts(base);
  c.instances += plan.added.size();
  c.sites += plan.added_sites;
  c.reasons = c.reasons || in.reasons;
  c.rows = rows;
  c.samples += in.samples;
  c.cells += plan.added_cells;
  c.cell_refs += plan.added_refs;
  c.cell_samples += in.cell_samples;
  return c;
}

// The base's selections stand; each batch selection, a position in the
// batch's catalog, becomes the revision position of the same instance ID.
void append_selectors(Support& s, const Support& batch, const SupportPlan& plan) {
  s.selectors.edit().reserve(s.selectors.size() + batch.selectors.size());
  for (const std::int64_t k : batch.selectors) {
    s.selectors.edit().push_back(static_cast<std::int64_t>(plan.target[static_cast<std::size_t>(k)]));
  }
}

// The revision's catalog and selections for the moving support `s`, a copy
// of the base's, every instance where it was, used or not: each new instance
// appended in the batch's catalog order, its positions moved to the base's
// site order by site ID.
void extend_moving(Support& s, const Support& batch, const SupportPlan& plan) {
  const std::size_t sites = s.site_ids.size();
  std::vector<std::int64_t>& ids = s.instance_ids.edit();
  std::vector<Group> added;
  for (const std::size_t k : plan.added) {
    ids.push_back(batch.instance_ids[k]);
    added.push_back({k * sites, sites, 0});
  }
  s.points = joined(s.points, regrouped(batch.points, added, plan.sites.take, s.dimensions));
  append_selectors(s, batch, plan);
}

// Appends to `out`, a changing support's cells, the cells of the batch's
// instances `added`, each as one more instance: their IDs, types and site
// IDs as they are, local to that instance and never renumbered, their
// connectivity offsets moved past the references `out` already holds, and
// each instance's closing cell geometry offset, the same as the last for an
// instance without cells.
void append_cells(Cells& out, const Support& batch, const std::vector<std::size_t>& added) {
  const Cells& in = *batch.cells;
  Window<std::int64_t> offsets(in.offsets);
  std::vector<Group> cells, ends, refs;
  std::vector<std::int64_t> shift;
  std::vector<std::int64_t>& geometry = out.instance_offsets.edit();
  std::size_t n_cells = out.ids.size(), n_refs = out.node_ids.size();
  for (const std::size_t k : added) {
    const Segment r = instance_cells(batch, k);
    const std::int64_t first = offsets.at(r.first), last = offsets.at(r.first + r.count);
    cells.push_back({r.first, r.count, 0});
    ends.push_back({r.first + 1, r.count, 0});
    refs.push_back({static_cast<std::size_t>(first), static_cast<std::size_t>(last - first), 0});
    shift.push_back(static_cast<std::int64_t>(n_refs) - first);
    n_cells += r.count;
    n_refs += static_cast<std::size_t>(last - first);
    geometry.push_back(static_cast<std::int64_t>(n_cells));
  }
  out.ids = joined(out.ids, regrouped(in.ids, cells, nullptr, 1));
  out.types = joined(out.types, regrouped(in.types, cells, nullptr, 1));
  out.offsets = joined(out.offsets, regrouped(in.offsets, ends, nullptr, 1, shift));
  out.node_ids = joined(out.node_ids, regrouped(in.node_ids, refs, nullptr, 1));
}

// The revision's catalog and selections for the changing support `s`, a
// copy of the base's: each new instance appended with its sites and its
// cells, and both row segmentations derived again over every row.
void extend_support(Support& s, const Support& batch, const SupportPlan& plan) {
  std::vector<std::int64_t>& ids = s.instance_ids.edit();
  std::vector<std::int64_t>& geometry = s.geometry.edit();
  std::vector<Group> added;
  std::size_t sites = s.site_ids.size();
  if (!s.reasons.empty() || !batch.reasons.empty()) {
    std::vector<std::uint8_t> reasons(s.reasons.begin(), s.reasons.end());
    reasons.resize(ids.size(), kPresent);
    for (const std::size_t k : plan.added) reasons.push_back(batch.reasons.empty() ? kPresent : batch.reasons[k]);
    // One that no row of the batch brings is in the base, which then has a code too.
    s.reasons = Array<std::uint8_t>(std::move(reasons));
  }
  for (const std::size_t k : plan.added) {
    const Segment r = instance_sites(batch, k);
    ids.push_back(batch.instance_ids[k]);
    added.push_back({r.first, r.count, 0});
    sites += r.count;
    geometry.push_back(static_cast<std::int64_t>(sites));
  }
  s.site_ids = joined(s.site_ids, regrouped(batch.site_ids, added, nullptr, 1));
  // The one width both inputs declare: each site brings its coordinates.
  s.points = joined(s.points, regrouped(batch.points, added, nullptr, s.dimensions));
  if (s.cells) append_cells(*s.cells, batch, plan.added);
  append_selectors(s, batch, plan);
  const std::string path = support_path(s.name);
  s.row_offsets = derive_row_offsets(s.geometry, s.selectors, path);
  s.declared_samples.reset();
  if (s.cells) {
    s.cells->row_offsets = derive_cell_row_offsets(s.cells->instance_offsets, s.selectors, path);
    s.declared_cell_samples.reset();
  }
}

// The codes `in`, the batch's, of the revision's mesh label `out` on the
// changing support `batch`: those of each new instance, in the order the
// plan appended its sites or cells, after the base's.
void append_mesh_codes(MeshLabel& out, const Array<std::int64_t>& in, const Support& batch,
                       const SupportPlan& plan) {
  std::vector<Group> added;
  for (const std::size_t k : plan.added) {
    const Segment r = instance_part(batch, k, out.association == Association::Cell);
    added.push_back({r.first, r.count, 0});
  }
  out.codes = joined(out.codes, regrouped(in, added, nullptr, 1));
}

// What is one thing in the revision by its name or ID alone: a run whose rows are in both files, and a
// shape of which neither has points.
void tell_taken_as_one(const Study& base, const Study& batch, const std::map<std::string, SupportPlan>& plans,
                       std::vector<std::string>& told) {
  std::set<std::string> done;
  for (const Quantity& q : base.quantities) {
    if (!q.run_group || !done.insert(*q.run_group).second) continue;
    const RowLabel &mine = *base.find_label(*q.run_group), &theirs = *batch.find_label(*q.run_group);
    const std::set<std::int64_t> here(mine.codes.begin(), mine.codes.end()), there(theirs.codes.begin(), theirs.codes.end());
    std::string both;
    std::size_t n = 0;
    for (const std::int64_t code : here) {
      if (there.count(code) != 0 && ++n <= 3) both += (both.empty() ? "\"" : ", \"") + mine.categories[static_cast<std::size_t>(code)] + "\"";
    }
    if (n == 0) continue;
    told.push_back("both files have rows of " + both + (n > 3 ? " and " + std::to_string(n - 3) + " more" : "") + " in " + label_path(mine.name) +
                   (n == 1 ? ", which are one run now" : ", and those of the same name are one run now"));
  }
  for (const Support& s : batch.supports) {
    if (s.reasons.empty() || s.group) continue;
    const SupportPlan& plan = plans.at(s.name);
    const std::size_t known = base.find_support(s.name)->instance_ids.size();
    const Support& mine = *base.find_support(s.name);
    const auto row_of = [](const Study& of, const Support& in, std::size_t k) {   // the first row that has the shape
      for (std::size_t r = 0; r < in.selectors.size(); ++r) {
        if (static_cast<std::size_t>(in.selectors[r]) == k) return format_i64(of.rows[r]);
      }
      return std::string();
    };
    std::string first;
    std::size_t n = 0;
    for (std::size_t k = 0; k < s.instance_ids.size(); ++k) {
      if (s.reasons[k] == kPresent || plan.target[k] >= known) continue;
      const std::string here = row_of(base, mine, plan.target[k]), there = row_of(batch, s, k);
      if (here.empty() || there.empty() || ++n > 1) continue;
      first = "row IDs " + here + " and " + there + " now have the one shape " + format_i64(s.instance_ids[k]) + " of " + support_path(s.name);
    }
    if (n == 0) continue;
    told.push_back(first + (n > 1 ? ", and " + std::to_string(n - 1) + " more shapes are shared so" : "") +
                   ". It has no points in either file, so nothing shows that it is one design; if it is two, number the shapes of "
                   "the batch anew before you join them");
  }
}

// A measurement can be present even when the reference needed to
// interpret it is missing. Count the affected rows once per reference.
void tell_missing_references(const Study& batch, std::vector<std::string>& told) {
  if (!uses_frames(batch)) return;
  struct Users {
    std::vector<const Quantity*> quantities;
    std::vector<const Support*> shapes;
  };
  std::map<std::string, Users> users;
  for (const Quantity& q : batch.quantities) {
    if (q.association == Association::Constant) continue;
    for (const auto& ref : references_of(batch, q)) {
      auto& all = users[ref.first].quantities;
      if (all.empty() || all.back() != &q) all.push_back(&q);
    }
  }
  for (const Support& s : batch.supports) {
    if (!s.selecting() || s.frame.empty()) continue;
    for (const auto& ref : references_of(batch, s)) {
      auto& all = users[ref.first].shapes;
      if (all.empty() || all.back() != &s) all.push_back(&s);
    }
  }
  for (const auto& [name, used] : users) {
    std::vector<Window<std::uint8_t>> parts;
    for (const Quantity* part : named_by(batch, name)) {
      if (part->association == Association::Row && part->axes.empty() && !part->reasons.empty()) {
        parts.emplace_back(part->reasons);
      }
    }
    if (parts.empty()) continue;
    std::size_t count = 0, first = batch.rows.size();
    std::string example;
    // Work in blocks so neither the missing rows nor all the fields'
    // reason planes have to stay in memory.
    constexpr std::size_t block = 16384;
    std::vector<std::size_t> missing;
    for (std::size_t start = 0; start < batch.rows.size(); start += block) {
      missing.clear();
      const auto end = std::min(start + block, batch.rows.size());
      for (std::size_t r = start; r < end; ++r) {
        if (std::any_of(parts.begin(), parts.end(), [r](auto& codes) { return codes.at(r) != kPresent; })) missing.push_back(r);
      }
      const auto count_rows = [&](const std::string& user, auto present) {
        const auto found = [&](std::size_t r) {
          if (!present(r)) return false;
          ++count;
          if (r < first) {
            first = r;
            example = user;
          }
          return true;
        };
        missing.erase(std::remove_if(missing.begin(), missing.end(), found), missing.end());
      };
      for (const Quantity* q : used.quantities) {
        if (missing.empty()) break;
        RowPresence values(batch, *q);
        count_rows(q->name, [&](std::size_t r) { return values.present(r); });
      }
      for (const Support* s : used.shapes) {
        if (missing.empty()) break;
        count_rows(s->name, [&](std::size_t r) { return s->has_row_shape(r); });
      }
    }
    if (!count) continue;
    told.push_back("\"" + name + "\" is incomplete in " + std::to_string(count) + (count == 1 ? " row" : " rows") +
                   " of the batch where a value or shape depends on it. In row ID " + format_i64(batch.rows[first]) +
                   ", check \"" + example + "\" before using it");
  }
}

}  // namespace

std::int64_t next_revision(const Metadata& base) {
  const auto parent = base.revision.value_or(1);
  need(parent < std::numeric_limits<std::int64_t>::max(), "R1", "the study already has the largest revision", "revision");
  return parent + 1;
}

Study compose_revision(const Study& of, const Study& added, std::optional<std::int64_t> revision,
                       Version version, std::vector<std::string>* told, const Stated& stated) {
  validate(of);
  validate(added);
  Study base = of, batch = added;
  reconcile(base, batch, told);
  // A prediction's rows are those it was made for (SPEC.md section 8).
  need(!base.attribution && !batch.attribution, "P7",
       "a prediction is not revised; its rows and quantities are fixed by its attribution",
       "attribution");
  Metadata metadata = revision ? continued(base, batch, *revision, stated, told)
                               : with_batch(base.metadata, batch, stated, told);
  metadata.marking = stated.marking.resolve("base", base.metadata.marking, "batch", batch.metadata.marking, "R2");
  check_annotation(base, batch);
  check_new_rows(base, batch);

  same_names(base.supports, batch.supports, support_path, "support");
  same_names(base.axes, batch.axes, axis_path, "axis");
  same_frames(base.frames, batch.frames);   // first, since their parts are quantities that nobody named
  if (!stated.fill_missing_results) same_names(base.quantities, batch.quantities, quantity_path, "quantity");
  same_names(base.correspondences, batch.correspondences, correspondence_path, "correspondence");
  same_names(base.labels, batch.labels, label_path, "row label");
  same_names(base.mesh_labels, batch.mesh_labels, mesh_label_path, "mesh label");
  for (const Support& s : base.supports) {
    same_placement(s, *batch.find_support(s.name));
  }
  for (const RowLabel& l : base.labels) {
    const RowLabel& in = *batch.find_label(l.name);
    same_label(l, in, true);
    if (told != nullptr && l.role != in.role) {
      told->push_back(label_path(l.name) + " has the role \"" + l.role + "\" in the base and \"" + in.role +
                      "\" in the batch; the revision has \"" + (l.role == kCategoricalRole ? in.role : l.role) + "\"");
    }
  }
  check_words(base, batch, told);
  need(batch.generalisation_group == base.generalisation_group, "R3",
       "the batch's generalisation group is not the base's; both name the same group label, or "
       "neither names one",
       kGeneralisationGroupPath);
  // One plan per support, decided before anything is sized for the
  // revision: its site and cell maps and, for a changing or moving support,
  // the instances it adds and its prospective counts, which every selecting
  // support needs once the rows grow.
  const std::uint64_t rows = std::uint64_t(base.rows.size()) + std::uint64_t(batch.rows.size());
  std::map<std::string, SupportPlan> plans;
  ChangingPlan counts;
  SiteIndex index;
  for (const Support& s : base.supports) {
    const Support& in = *batch.find_support(s.name);
    const SupportPlan& plan = plans[s.name] = plan_support(s, in, batch.rows.size(), index, s.group ? base.find_label(*s.group) : nullptr);
    if (s.selecting()) counts[s.name] = planned_counts(s, in, plan, rows);
  }
  // Each mesh label is on a support planned above, its codes compared
  // through that plan's maps; the planned counts above already price the
  // codes a changing support's new instances add.
  for (const MeshLabel& l : base.mesh_labels) {
    same_mesh_label(l, *batch.find_mesh_label(l.name), *base.find_support(l.support),
                    *batch.find_support(l.support), plans.at(l.support));
  }
  for (const Axis& a : base.axes) same_axis(a, *batch.find_axis(a.name));
  for (const Correspondence& c : base.correspondences) {
    same_correspondence(c, *batch.find_correspondence(c.name));
  }
  if (stated.fill_missing_results) {
    // The support and axis plans above also govern the missing values.
    // Use the original inputs, so a declaration added to one side never
    // counts as a declaration by its producer.
    base.version = std::max(base.version, version);
    batch.version = std::max(batch.version, version);
    fill_results(base, added, "base", told);
    fill_results(batch, of, "batch", told);
  }
  // A quantity missing a value in either input has a reason plane in the
  // revision; one complete in both has none.
  std::set<std::string> masked;
  std::string only_base, only_batch;   // where one alone says that a quantity is a result
  for (const Quantity& q : base.quantities) {
    const Quantity& in = *batch.find_quantity(q.name);
    same_quantity(q, in, Bounds::Both);
    if (q.result != in.result) {
      std::string& names = q.result ? only_base : only_batch;
      names += (names.empty() ? "\"" : ", \"") + q.name + "\"";
    }
    if (!q.reasons.empty() || !in.reasons.empty()) masked.insert(q.name);
  }
  if (told != nullptr && !only_base.empty()) {
    told->push_back("only the base says that these are results, and the revision says so of all rows: " + only_base);
  }
  if (told != nullptr && !only_batch.empty()) {
    told->push_back("only the batch says that these are results, and the revision says so of all rows: " + only_batch);
  }
  if (told != nullptr) {
    // What a number of theirs means, its sign, its axes and what it is made with, nobody wrote down.
    tell_undescribed(of, added, nullptr, *told);
    tell_taken_as_one(base, batch, plans, *told);
    tell_missing_references(added, *told);
  }
  // The two share every support, quantity and correspondence now, so the
  // revision is the base's schema with both row counts, each at most
  // kMaxRows, each changing support's catalog, selections, sampled sites,
  // cells, sampled cells and mesh codes and each moving support's catalog,
  // positions and selections as planned: decided before it is built.
  Study next = base;
  // A base of version 3.0 can grow past its limits into a later version.
  // Its metadata has the version ids of either; writing it for 3.0 drops them.
  next.version = std::max({base.version, batch.version, version});
  check_row_limits(next, rows, masked, counts);
  next.metadata = metadata;
  // It has other arrays than the base from here on.
  next.stored.reset();
  next.spool.reset();
  next.rows.edit().insert(next.rows.edit().end(), batch.rows.begin(), batch.rows.end());
  for (Support& s : next.supports) {
    const Support& in = *batch.find_support(s.name);
    if (s.changing()) extend_support(s, in, plans.at(s.name));
    if (s.moving()) extend_moving(s, in, plans.at(s.name));
  }
  // A changing support's mesh labels follow its catalog, so they grow with
  // it; every other keeps the base's codes alone.
  for (MeshLabel& l : next.mesh_labels) {
    const Support& in = *batch.find_support(l.support);
    if (!in.changing()) continue;
    append_mesh_codes(l, batch.find_mesh_label(l.name)->codes, in, plans.at(l.support));
    l.categories = batch.find_mesh_label(l.name)->categories;   // the base's, then new ones
  }
  // The batch's codes, each already a position in the one dictionary both
  // share, after the base's; counted with the rows above.
  // What only one of the two says of a category or a quantity stays, and was told. Where they contradict each
  // other, same_label and same_quantity have refused.
  for (RowLabel& l : next.labels) {
    if (l.role == kCategoricalRole) l.role = batch.find_label(l.name)->role;
    const std::vector<std::int64_t>& in = batch.find_label(l.name)->codes;
    const std::vector<std::string>& theirs = batch.find_label(l.name)->categories;
    if (theirs.size() > l.categories.size()) l.categories = theirs;   // the base's, then new ones
    l.codes.edit().insert(l.codes.edit().end(), in.begin(), in.end());
  }
  for (Quantity& q : next.quantities) {
    // A constant is not repeated per row: it keeps the base's one value,
    // which same_quantity found to be the batch's.
    if (q.association == Association::Constant) continue;
    const Quantity& in = *batch.find_quantity(q.name);
    q.result = q.result || in.result;
    if (q.lower) {   // the rows of each were declared within its own
      need(*in.lower <= *q.upper && *q.lower <= *in.upper, "R3",
           quantity_path(q.name) + " has the limits " + shown(*in.lower) + " to " +
               shown(*in.upper) + " in the batch and " + shown(*q.lower) + " to " +
               shown(*q.upper) + " in the base, and neither covers what lies between; to state " +
               "one range for both, declare the batch with limits that reach the base's",
           quantity_path(q.name));
      if (told != nullptr && (*in.lower < *q.lower || *in.upper > *q.upper)) {
        told->push_back(quantity_path(q.name) + " now has the limits " +
                        shown(std::min(*in.lower, *q.lower)) + " to " +
                        shown(std::max(*in.upper, *q.upper)) + "; the base has " +
                        shown(*q.lower) + " to " + shown(*q.upper));
      }
      if (*in.lower < *q.lower) q.lower = in.lower;
      if (*in.upper > *q.upper) q.upper = in.upper;
    }
    // The batch's values in the revision's site or cell order, each site or
    // cell with its whole block of fixed-axis values, which the two inputs
    // lay out alike; a row quantity as it is. Sites and cells follow their
    // own maps, never each other's; on a changing support each row's
    // segment is placed by its own site or cell row offsets, and a row
    // whose instance holds no cell adds none. The shapes are within the
    // limits, so the block is exact, and nonzero wherever there are values.
    const PositionMap* map = q.association == Association::Node   ? &plans.at(q.support).sites
                         : q.association == Association::Cell ? &plans.at(q.support).cells
                                                              : nullptr;
    const QuantityShape shape = shape_of(base, q);
    const std::size_t block =
        static_cast<std::size_t>(shape.trailing(shape.dims.size() - q.axes.size()).values());
    // The reasons move with their values, block by block. The side without
    // a plane is all present: zeros, made only when the other side has one.
    // Both inputs hold the one type same_quantity decided.
    const std::size_t before = q.values.size();
    q.values = q.values.visit([&](const auto& mine) {
      using T = typename std::decay_t<decltype(mine)>::value_type;
      return QuantityValues(joined(mine, aligned(*in.values.as<T>(), map, block)));
    });
    if (masked.count(q.name) == 0) continue;
    q.reasons = joined(
        q.reasons.empty() ? repeated(kPresent, before) : q.reasons,
        in.reasons.empty() ? repeated(kPresent, in.values.size()) : aligned(in.reasons, map, block));
  }
  // Its values are those of two valid studies. New are the rows together,
  // the catalogs and what the rows select in them.
  check_rows(next.rows);
  for (const Support& s : next.supports) {
    check_support_index(s);
    if (s.changing() && s.cells) check_cell_geometry(s);
    check_support_rows(s, next.rows.size());
  }
  check_links(next);
  check_declarations(next);
  if (next.version == Version::V3_0) check_unmarked(next);
  next.decided = true;
  return next;
}

}  // namespace exchange
}  // namespace gamut_core
