// A new revision of a gamut-draft/2 study (SPEC.md section 6): the rules
// that decide whether a base and a batch compose, and the composition. Its
// publication is publish.cpp's.
#include "revision.hpp"

#include <algorithm>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <type_traits>
#include <utility>
#include <vector>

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

template <class T>
const T* named(const std::vector<T>& items, const std::string& name) {
  for (const T& item : items) {
    if (item.name == name) return &item;
  }
  return nullptr;
}

// --- composing -----------------------------------------------------------

void check_lineage(const Study& base, const Study& batch, std::int64_t revision) {
  const Metadata& m = base.metadata;
  need(m.file_id && m.revision, "R1",
       "the base has no file_id and revision; a revision continues an identified study",
       "revision");
  need(revision > *m.revision, "R1",
       "revision " + format_i64(revision) + " is not later than the base's revision " +
           format_i64(*m.revision),
       "revision");
  // A revision needs a file_id, and a parent a revision: no file_id, no
  // identity at all.
  need(!batch.metadata.file_id, "R1",
       "the batch carries an identity; a batch is built without file_id, revision or "
       "parent_revision and takes the base's",
       "file_id");
}

void check_annotation(const Study& base, const Study& batch) {
  need(batch.metadata.marking == base.metadata.marking, "R2",
       "the batch's marking is not the base's; a revision keeps the base's marking, and the batch "
       "must carry the same one, or none when the base has none",
       "marking");
  need(!batch.metadata.has_description(), "R2",
       "a revision keeps the base description; supply a batch without descriptive attributes",
       "the batch");
  need(!batch.metadata.note, "R2",
       "the batch has a note; a revision keeps the base's note, so the batch's would be lost",
       "note");
  // The revision copies the base's metadata, keyed notes included.
  need(batch.metadata.keyed_notes.empty(), "R2",
       "the batch has keyed notes; a revision keeps the base's keyed notes, so the batch's would "
       "be lost",
       "keyed_notes");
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

// --- sites and cells -------------------------------------------------------
// A fixed or moving support's sites are one set, and its cells one
// collection; a changing support's are a set and a collection per instance.
// Both are matched by the one rule below, by ID within the set or the
// collection, sites and cells never by each other's IDs, and the values and
// mesh codes on each follow that map. A moving support's positions belong
// to its instances, so they are compared per instance through the site map
// (plan_moving), never here.

using SiteIndex = std::vector<std::pair<std::int64_t, std::size_t>>;

// The base's IDs `mine` of `base_ids` and the batch's `theirs` of
// `batch_ids` are the same IDs, in any order: out[i] is set to the position
// within `theirs` of the base's i-th, once same(a, b), given the two
// positions in the whole vectors, has accepted the rest of what they carry.
// `what` ("site" or "cell") and `where` name them in a refusal, at `path`;
// `index` is scratch. IDs are unique within each set, so at most
// theirs.count are found before one is missing: out is never written past
// them.
template <class Same>
void match_ids(const std::vector<std::int64_t>& base_ids, Segment mine,
               const std::vector<std::int64_t>& batch_ids, Segment theirs, const char* what,
               const std::string& path, const std::string& where, SiteIndex& index,
               std::size_t* out, Same same) {
  index.clear();
  index.reserve(theirs.count);
  for (std::size_t j = 0; j < theirs.count; ++j) {
    index.emplace_back(batch_ids[theirs.first + j], j);
  }
  std::sort(index.begin(), index.end());
  for (std::size_t i = 0; i < mine.count; ++i) {
    const std::int64_t id = base_ids[mine.first + i];
    const auto found =
        std::lower_bound(index.begin(), index.end(), std::make_pair(id, std::size_t(0)));
    if (found == index.end() || found->first != id) {
      throw Error("R3",
                  path + where + ": " + what + " ID " + format_i64(id) +
                      " is missing from the batch",
                  path);
    }
    out[i] = found->second;
    same(mine.first + i, theirs.first + found->second);
  }
  if (theirs.count == mine.count) return;
  // Every base ID was found, so the batch has more: name one.
  std::vector<std::int64_t> known(base_ids.begin() + static_cast<std::ptrdiff_t>(mine.first),
                                  base_ids.begin() +
                                      static_cast<std::ptrdiff_t>(mine.first + mine.count));
  std::sort(known.begin(), known.end());
  for (const auto& entry : index) {
    if (std::binary_search(known.begin(), known.end(), entry.first)) continue;
    throw Error("R3",
                path + where + ": " + what + " ID " + format_i64(entry.first) +
                    " of the batch is not in the base",
                path);
  }
}

// The base's sites `mine` and the batch's `theirs` are the same site IDs
// and, with `points`, at the same points (match_ids). Without `points` no
// coordinate is read, so an empty moving catalog is never indexed.
void match_sites(const Support& base, Segment mine, const Support& batch, Segment theirs,
                 bool points, const std::string& where, SiteIndex& index, std::size_t* out) {
  const std::string path = support_path(base.name);
  // Both supports have the one width same_support decided.
  const std::size_t d = base.dimensions;
  match_ids(base.site_ids, mine, batch.site_ids, theirs, "site", path, where, index, out,
            [&](std::size_t a, std::size_t b) {
              if (!points) return;
              for (std::size_t c = 0; c < d; ++c) {
                if (batch.points[d * b + c] == base.points[d * a + c]) continue;
                throw Error("R3",
                            path + where + ": site ID " + format_i64(base.site_ids[a]) +
                                " is at another point in the batch",
                            path);
              }
            });
}

// The base's cells `mine` and the batch's `theirs`, both supports with
// cells, are the same cell IDs (match_ids), each with the same type and the
// same site IDs in the same order, which carries orientation. On a changing
// support the site IDs are local to the instance both segments belong to.
// The offsets of each valid input bound its references.
void match_cells(const Support& base, Segment mine, const Support& batch, Segment theirs,
                 const std::string& where, SiteIndex& index, std::size_t* out) {
  const std::string path = support_path(base.name);
  const Cells& a = *base.cells;
  const Cells& b = *batch.cells;
  match_ids(a.ids, mine, b.ids, theirs, "cell", path, where, index, out,
            [&](std::size_t i, std::size_t j) {
              const auto cell = [&] {
                return path + where + ": cell ID " + format_i64(a.ids[i]);
              };
              if (a.types[i] != b.types[j]) {
                throw Error("R3",
                            cell() + " has type " + std::to_string(static_cast<int>(a.types[i])) +
                                " in the base and " +
                                std::to_string(static_cast<int>(b.types[j])) + " in the batch",
                            path);
              }
              const auto ref = [](const Cells& c, std::size_t k) {
                return c.node_ids.begin() + static_cast<std::ptrdiff_t>(c.offsets[k]);
              };
              if (std::equal(ref(a, i), ref(a, i + 1), ref(b, j), ref(b, j + 1))) return;
              throw Error("R3",
                          cell() + " has different site IDs or a different site order in the "
                                   "batch",
                          path);
            });
}

// The sites or, with `cells`, the cells of instance `k` of the changing
// support `s`, valid.
Segment instance_part(const Support& s, std::size_t k, bool cells) {
  return cells ? instance_cells(s, k) : instance_sites(s, k);
}

// Where the revision takes a batch row's sites or cells from: its output
// position i is the batch's first + take[perm + i], for count positions.
struct RowPositions {
  std::size_t first;
  std::size_t count;
  std::size_t perm;
};

// One support's map from the batch's values to the revision's along one of
// its dimensions, its sites or its cells, shared by every quantity on that
// dimension whatever its fixed axes.
struct PositionMap {
  // Fixed or moving: for each base site, or each base cell, in the base's
  // order, its batch position, the same in every row.
  // Changing: for each batch instance, at its catalog offset, the
  // batch-local position of each of its sites, or cells, in the revision's
  // order. A mesh label reads it by catalog offset and a quantity by row
  // segment, so one map serves the stored and the sampled positions alike.
  std::vector<std::size_t> take;
  // The batch's changing support, whose selectors and row offsets place
  // each row's segment; null for a fixed or moving support, whose values
  // are [row, site, ...] or [row, cell, ...].
  const Support* changing = nullptr;
  // Whether the segments are the changing support's cells, by its cell
  // geometry and cell row offsets, rather than its sites.
  bool by_cell = false;

  RowPositions row(std::size_t r) const {
    if (changing == nullptr) return {r * take.size(), take.size(), 0};
    const Support& s = *changing;
    const Segment part = instance_part(s, static_cast<std::size_t>(s.selectors[r]), by_cell);
    const std::vector<std::int64_t>& offsets = by_cell ? s.cells->row_offsets : s.row_offsets;
    return {static_cast<std::size_t>(offsets[r]), part.count, part.first};
  }
};

// What the revision makes of one support. A changing support keeps the
// base's catalog, every instance where it is, used or not, and appends
// the batch's instances the base lacks, once each, in the batch's catalog
// order; an instance in both is the same sites at the same points, matched
// by site ID within it, and the same cells, matched by cell ID within it.
// Instance IDs, site IDs and cell IDs of two instances are never related.
// A moving support's catalog grows the same way, but its sites and cells
// are the support's own: an instance in both puts each site ID at the same
// position, and a new one is reordered to the base's sites.
struct SupportPlan {
  PositionMap sites;
  // Each cell's batch position, matched by cell ID as `sites` is by site
  // ID. A site may have the same numeric ID.
  PositionMap cells;
  std::vector<std::size_t> added;   // batch positions of the new instances
  std::uint64_t added_sites = 0;    // changing only
  std::uint64_t added_cells = 0;    // changing with cells only
  std::uint64_t added_refs = 0;     // their site references
  std::vector<std::size_t> target;  // each batch instance's revision position
};

void same_support(const Support& base, const Support& batch) {
  const std::string path = support_path(base.name);
  need(batch.kind == base.kind, "R3",
       path + " is a " + support_kind_name(base) + " support in the base and a " +
           support_kind_name(batch) + " one in the batch; a support keeps its kind, whatever "
           "its IDs and counts",
       path);
  // A group equates instance IDs with one label's codes; the revision keeps
  // the base's, so the batch states the same one, or none in both.
  need(batch.group == base.group, "R3",
       path + " codes its instances by " +
           (base.group ? "the group " + quoted(*base.group) : std::string("no group")) +
           " in the base and by " +
           (batch.group ? "the group " + quoted(*batch.group) : std::string("no group")) +
           " in the batch",
       path);
  need(batch.units == base.units, "R3",
       path + " is in " + quoted(base.units) + " in the base and " + quoted(batch.units) +
           " in the batch",
       path);
  // Decided by the declaration, even when neither input holds a site.
  need(batch.dimensions == base.dimensions, "R3",
       path + " has points of " + std::to_string(base.dimensions) + " coordinates in the base and " +
           std::to_string(batch.dimensions) + " in the batch; a support keeps its width",
       path);
  // Whether it has cells, whatever its kind; which cells, per support or
  // per shared instance, plan_support decides by cell ID.
  need(base.cells.has_value() == batch.cells.has_value(), "R3",
       path + " has cells in " + (base.cells ? "the base" : "the batch") + " and none in " +
           (base.cells ? "the batch" : "the base"),
       path);
}

// The base's instance IDs, each with its catalog position, sorted by ID: an
// instance is found by its ID alone, never by its position or its sites.
SiteIndex catalog_index(const Support& base) {
  SiteIndex at;
  at.reserve(base.instance_ids.size());
  for (std::size_t k = 0; k < base.instance_ids.size(); ++k) {
    at.emplace_back(base.instance_ids[k], k);
  }
  std::sort(at.begin(), at.end());
  return at;
}

// The base catalog position of the instance `id` in `at`, or none.
std::optional<std::size_t> find_instance(const SiteIndex& at, std::int64_t id) {
  const auto found = std::lower_bound(at.begin(), at.end(), std::make_pair(id, std::size_t(0)));
  if (found == at.end() || found->first != id) return std::nullopt;
  return found->second;
}

// The catalog of the moving support `base` in the revision, its sites
// already matched in plan.sites: every batch instance, used or not, is the
// base's of the same ID or new. A shared ID puts each site ID at the same
// position, compared by number without tolerance (0 and -0 are one
// position); the revision keeps the base's bits. Equal positions under two
// IDs relate nothing. An empty base catalog is never indexed.
void plan_moving(const Support& base, const Support& batch, SupportPlan& plan) {
  const std::string path = support_path(base.name);
  // Both inputs hold the same sites and width, so an instance is the same
  // block of values in each: [sites, width], C order.
  const std::size_t sites = base.site_ids.size();
  const std::size_t d = base.dimensions;
  const std::size_t block = sites * d;
  const SiteIndex at = catalog_index(base);
  plan.target.resize(batch.instance_ids.size());
  std::size_t next = base.instance_ids.size();
  for (std::size_t k = 0; k < batch.instance_ids.size(); ++k) {
    const std::int64_t id = batch.instance_ids[k];
    const std::optional<std::size_t> m = find_instance(at, id);
    if (!m) {
      plan.target[k] = next++;
      plan.added.push_back(k);
      continue;
    }
    const double* mine = base.points.data() + *m * block;
    const double* theirs = batch.points.data() + k * block;
    for (std::size_t i = 0; i < sites; ++i) {
      const std::size_t j = plan.sites.take[i];
      for (std::size_t c = 0; c < d; ++c) {
        if (theirs[j * d + c] == mine[i * d + c]) continue;
        throw Error("R3",
                    path + ", instance ID " + format_i64(id) + ": site ID " +
                        format_i64(base.site_ids[i]) + " is at another position in the batch",
                    path);
      }
    }
    plan.target[k] = *m;
  }
}

SupportPlan plan_support(const Support& base, const Support& batch, SiteIndex& index) {
  same_support(base, batch);
  SupportPlan plan;
  const bool cells = base.cells.has_value();
  if (!base.changing()) {
    // One collection of cells and one set of sites for every row; a moving
    // support's positions are its instances', compared below by the same
    // site map.
    if (cells) {
      plan.cells.take.resize(base.cells->ids.size());
      match_cells(base, {0, base.cells->ids.size()}, batch, {0, batch.cells->ids.size()}, "",
                  index, plan.cells.take.data());
    }
    plan.sites.take.resize(base.site_ids.size());
    match_sites(base, {0, base.site_ids.size()}, batch, {0, batch.site_ids.size()},
                base.fixed(), "", index, plan.sites.take.data());
    if (base.moving()) plan_moving(base, batch, plan);
    return plan;
  }
  // Both maps are laid out by the batch's catalog, so each is filled one
  // instance at a time and none is ever compared across instances.
  plan.sites.changing = &batch;
  plan.sites.take.resize(batch.site_ids.size());
  if (cells) {
    plan.cells.changing = &batch;
    plan.cells.by_cell = true;
    plan.cells.take.resize(batch.cells->ids.size());
  }
  plan.target.resize(batch.instance_ids.size());
  const SiteIndex at = catalog_index(base);
  std::size_t next = base.instance_ids.size();
  for (std::size_t k = 0; k < batch.instance_ids.size(); ++k) {
    const std::int64_t id = batch.instance_ids[k];
    const Segment theirs = instance_sites(batch, k);
    std::size_t* out = plan.sites.take.data() + theirs.first;
    // An instance may hold no cell: an empty segment, matched or appended
    // as any other.
    const Segment their_cells = cells ? instance_cells(batch, k) : Segment{};
    std::size_t* cell_out =
        their_cells.count ? plan.cells.take.data() + their_cells.first : nullptr;
    const std::optional<std::size_t> found = find_instance(at, id);
    if (found) {
      const std::string where = ", instance ID " + format_i64(id);
      match_sites(base, instance_sites(base, *found), batch, theirs, true, where, index, out);
      if (cells) {
        match_cells(base, instance_cells(base, *found), batch, their_cells, where, index,
                    cell_out);
      }
      plan.target[k] = *found;
      continue;
    }
    // A new instance, its sites and cells as the batch lists them.
    std::iota(out, out + theirs.count, std::size_t(0));
    plan.target[k] = next++;
    plan.added.push_back(k);
    plan.added_sites += theirs.count;
    if (their_cells.count == 0) continue;
    std::iota(cell_out, cell_out + their_cells.count, std::size_t(0));
    const std::vector<std::int64_t>& offsets = batch.cells->offsets;
    plan.added_cells += their_cells.count;
    plan.added_refs += static_cast<std::uint64_t>(offsets[their_cells.first + their_cells.count] -
                                                  offsets[their_cells.first]);
  }
  return plan;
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
  s.selectors.reserve(s.selectors.size() + batch.selectors.size());
  for (const std::int64_t k : batch.selectors) {
    s.selectors.push_back(static_cast<std::int64_t>(plan.target[static_cast<std::size_t>(k)]));
  }
}

// The revision's catalog and selections for the moving support `s`, a copy
// of the base's, every instance where it was, used or not, within the
// limits already decided: each new instance appended in the batch's catalog
// order, its positions moved to the base's site order by site ID.
void extend_moving(Support& s, const Support& batch, const SupportPlan& plan) {
  const std::size_t d = s.dimensions;
  const std::size_t sites = s.site_ids.size();
  const std::size_t block = sites * d;
  s.instance_ids.reserve(s.instance_ids.size() + plan.added.size());
  s.points.reserve(s.points.size() + block * plan.added.size());
  for (const std::size_t k : plan.added) {
    s.instance_ids.push_back(batch.instance_ids[k]);
    const auto theirs = batch.points.begin() + static_cast<std::ptrdiff_t>(k * block);
    for (std::size_t i = 0; i < sites; ++i) {
      const auto at = theirs + static_cast<std::ptrdiff_t>(plan.sites.take[i] * d);
      s.points.insert(s.points.end(), at, at + static_cast<std::ptrdiff_t>(d));
    }
  }
  append_selectors(s, batch, plan);
}

// Appends to `out`, a changing support's cells, the cells `r` of the
// batch's `in` as one more instance: their IDs, types and site IDs as they
// are, local to that instance and never renumbered, their connectivity
// offsets moved past the references `out` already holds, and the instance's
// closing cell geometry offset, the same as the last for an instance
// without cells.
void append_instance_cells(Cells& out, const Cells& in, Segment r) {
  const auto at = [](const auto& v, std::int64_t k) {
    return v.begin() + static_cast<std::ptrdiff_t>(k);
  };
  const auto first = static_cast<std::int64_t>(r.first);
  const auto last = static_cast<std::int64_t>(r.first + r.count);
  out.ids.insert(out.ids.end(), at(in.ids, first), at(in.ids, last));
  out.types.insert(out.types.end(), at(in.types, first), at(in.types, last));
  const std::int64_t shift = static_cast<std::int64_t>(out.node_ids.size()) - in.offsets[r.first];
  for (std::size_t k = r.first + 1; k <= r.first + r.count; ++k) {
    out.offsets.push_back(in.offsets[k] + shift);
  }
  out.node_ids.insert(out.node_ids.end(), at(in.node_ids, in.offsets[r.first]),
                      at(in.node_ids, in.offsets[r.first + r.count]));
  out.instance_offsets.push_back(static_cast<std::int64_t>(out.ids.size()));
}

// The revision's catalog and selections for the changing support `s`, a
// copy of the base's, within the limits already decided: each new instance
// appended with its sites and its cells, and both row segmentations derived
// again over every row.
void extend_support(Support& s, const Support& batch, const SupportPlan& plan) {
  // The one width both inputs declare: each site brings d coordinates.
  const std::size_t d = s.dimensions;
  s.instance_ids.reserve(s.instance_ids.size() + plan.added.size());
  s.geometry.reserve(s.geometry.size() + plan.added.size());
  s.site_ids.reserve(s.site_ids.size() + static_cast<std::size_t>(plan.added_sites));
  s.points.reserve(s.points.size() + d * static_cast<std::size_t>(plan.added_sites));
  Cells* cells = s.cells ? &*s.cells : nullptr;
  if (cells != nullptr) {
    const auto added = static_cast<std::size_t>(plan.added_cells);
    cells->ids.reserve(cells->ids.size() + added);
    cells->types.reserve(cells->types.size() + added);
    cells->offsets.reserve(cells->offsets.size() + added);
    cells->node_ids.reserve(cells->node_ids.size() + static_cast<std::size_t>(plan.added_refs));
    cells->instance_offsets.reserve(cells->instance_offsets.size() + plan.added.size());
  }
  for (const std::size_t k : plan.added) {
    const Segment r = instance_sites(batch, k);
    const auto ids = batch.site_ids.begin() + static_cast<std::ptrdiff_t>(r.first);
    const auto coordinates = batch.points.begin() + static_cast<std::ptrdiff_t>(d * r.first);
    s.instance_ids.push_back(batch.instance_ids[k]);
    s.site_ids.insert(s.site_ids.end(), ids, ids + static_cast<std::ptrdiff_t>(r.count));
    s.points.insert(s.points.end(), coordinates,
                    coordinates + static_cast<std::ptrdiff_t>(d * r.count));
    s.geometry.push_back(static_cast<std::int64_t>(s.site_ids.size()));
    if (cells != nullptr) append_instance_cells(*cells, *batch.cells, instance_cells(batch, k));
  }
  append_selectors(s, batch, plan);
  const std::string path = support_path(s.name);
  s.row_offsets = derive_row_offsets(s.geometry, s.selectors, path);
  if (cells != nullptr) {
    cells->row_offsets = derive_cell_row_offsets(cells->instance_offsets, s.selectors, path);
  }
}

// The same axis exactly: its kind, units, and every coordinate or label at
// the same position. Axes are never realigned.
void same_axis(const Axis& base, const Axis& batch) {
  const std::string path = axis_path(base.name);
  need(batch.kind == base.kind, "R3",
       path + " has a different axis kind in the batch", path);
  need(batch.units == base.units, "R3",
       path + " is in " + quoted(base.units) + " in the base and " + quoted(batch.units) +
           " in the batch",
       path);
  need(batch.size() == base.size() && batch.coordinates == base.coordinates &&
           batch.labels == base.labels, "R3",
       path + " has other positions in the batch than in the base, or the same in another "
              "order; this draft does not realign axes",
       path);
}

void same_quantity(const Quantity& base, const Quantity& batch) {
  const std::string path = quantity_path(base.name);
  need(batch.units == base.units, "R3",
       path + " is in " + quoted(base.units) + " in the base and " + quoted(batch.units) +
           " in the batch",
       path);
  need(batch.association == base.association && batch.support == base.support &&
           batch.axes == base.axes,
       "R3",
       path + " is " + quantity_description(base) + " in the base and " +
           quantity_description(batch) + " in the batch",
       path);
  // The batch's values join the base's in the base's type, never converted.
  need(batch.values.dtype() == base.values.dtype(), "R3",
       path + " holds " + dtype_name(base.values.dtype()) + " values in the base and " +
           dtype_name(batch.values.dtype()) + " values in the batch",
       path);
  // The revision keeps the base's declaration, so the batch states the same
  // one: the same role, limits bit for bit and run group, or none in both.
  need(same_declaration(base, batch), "R3",
       path + " declares another input role, other limits or another run group in the batch "
              "than in the base",
       path);
  // The revision keeps the base's relation whole, so the batch states the
  // same one, or none in both.
  need(batch.relation == base.relation, "R3",
       path + " declares another relation in the batch than in the base, or one in only one of "
              "them",
       path);
  // Likewise its component: the same vector and axis, or none in both.
  need(batch.component == base.component, "R3",
       path + " declares another vector component in the batch than in the base, or one in "
              "only one of them",
       path);
  need(batch.round_bits == base.round_bits, "R3",
       path + " must declare the same round_bits in both studies or omit it in both",
       path);
  // A constant keeps its one value: the batch repeats it exactly.
  need(base.association != Association::Constant || same_bits(base.values, batch.values), "R3",
       path + " is a constant with another value in the batch than in the base; a constant "
              "keeps one value, bit for bit",
       path);
}

// The same label but for its codes: the role, the stored width and the
// dictionary in the same order, so each batch code names the category it
// names in the base. Dictionaries are never realigned.
void same_label(const RowLabel& base, const RowLabel& batch) {
  const std::string path = label_path(base.name);
  need(batch.role == base.role, "R3",
       path + " has the role " + quoted(base.role) + " in the base and " + quoted(batch.role) +
           " in the batch",
       path);
  need(batch.dtype == base.dtype, "R3",
       path + " stores " + dtype_name(base.dtype) + " codes in the base and " +
           dtype_name(batch.dtype) + " codes in the batch",
       path);
  need(batch.categories == base.categories, "R3",
       path + " has other categories in the batch than in the base, or the same in another "
              "order; this draft does not realign dictionaries",
       path);
}

// The same mesh label: its association, support, stored width and
// dictionary in the same order, or none in both, and at each site or cell
// of `mine`, the base's support, the code the batch gives the same site or
// cell ID; on a changing support within each instance both catalogs hold,
// used or not. The batch's codes are found through `plan`, the support's
// own site or cell map, so the batch may list them in any order. The
// revision keeps the base's codes: a label has no rows to extend, and a
// changing support's gains only its new instances' (append_mesh_codes).
void same_mesh_label(const MeshLabel& base, const MeshLabel& batch, const Support& mine,
                     const Support& theirs, const SupportPlan& plan) {
  const std::string path = mesh_label_path(base.name);
  const auto labels = [](const MeshLabel& l) {
    return std::string(l.association == Association::Cell ? "the cells" : "the sites") + " of " +
           quoted(l.support);
  };
  need(batch.association == base.association && batch.support == base.support, "R3",
       path + " labels " + labels(base) + " in the base and " + labels(batch) + " in the batch",
       path);
  need(batch.dtype == base.dtype, "R3",
       path + " stores " + dtype_name(base.dtype) + " codes in the base and " +
           dtype_name(batch.dtype) + " codes in the batch",
       path);
  need(batch.categories == base.categories, "R3",
       path + " has other categories in the batch than in the base, the same in another order, "
              "or a dictionary in only one of them; this draft does not realign dictionaries",
       path);
  // Both inputs are valid and their sites or cells matched, so each label
  // holds one code per stored position and the map is a permutation of
  // them, of the whole support or of each shared instance.
  const bool cell = base.association == Association::Cell;
  const PositionMap& map = cell ? plan.cells : plan.sites;
  // Base code a, batch code b, for the ID at base position a, of the
  // instance ID `instance` when given.
  const auto compare = [&](std::size_t a, std::size_t b, const std::int64_t* instance) {
    if (base.codes[a] == batch.codes[b]) return;
    const std::int64_t id = cell ? mine.cells->ids[a] : mine.site_ids[a];
    throw Error("R3",
                path + (instance ? ", instance ID " + format_i64(*instance) : std::string()) +
                    ": " + (cell ? "cell ID " : "site ID ") + format_i64(id) + " has the code " +
                    format_i64(base.codes[a]) + " in the base and " + format_i64(batch.codes[b]) +
                    " in the batch",
                path);
  };
  if (!mine.changing()) {
    for (std::size_t k = 0; k < base.codes.size(); ++k) compare(k, map.take[k], nullptr);
    return;
  }
  // A batch instance at a base position is shared; one past the base's
  // catalog is new, its codes appended as they are.
  const std::size_t known = mine.instance_ids.size();
  for (std::size_t k = 0; k < theirs.instance_ids.size(); ++k) {
    const std::size_t m = plan.target[k];
    if (m >= known) continue;
    const Segment a = instance_part(mine, m, cell);
    const Segment b = instance_part(theirs, k, cell);
    for (std::size_t i = 0; i < a.count; ++i) {
      compare(a.first + i, b.first + map.take[b.first + i], &theirs.instance_ids[k]);
    }
  }
}

// The codes `in`, the batch's, of the revision's mesh label `out` on the
// changing support `batch`: those of each new instance, in the order the
// plan appended its sites or cells, after the base's.
void append_mesh_codes(MeshLabel& out, const std::vector<std::int64_t>& in,
                       const Support& batch, const SupportPlan& plan) {
  const bool cell = out.association == Association::Cell;
  out.codes.reserve(out.codes.size() +
                    static_cast<std::size_t>(cell ? plan.added_cells : plan.added_sites));
  for (const std::size_t k : plan.added) {
    const Segment r = instance_part(batch, k, cell);
    const auto from = in.begin() + static_cast<std::ptrdiff_t>(r.first);
    out.codes.insert(out.codes.end(), from, from + static_cast<std::ptrdiff_t>(r.count));
  }
}

std::vector<std::pair<std::int64_t, std::int64_t>> pairs_of(const Correspondence& c) {
  std::vector<std::pair<std::int64_t, std::int64_t>> pairs;
  pairs.reserve(c.from_sites.size());
  for (std::size_t k = 0; k < c.from_sites.size(); ++k) {
    pairs.emplace_back(c.from_sites[k], c.to_sites[k]);
  }
  std::sort(pairs.begin(), pairs.end());
  return pairs;
}

// The same claim: the same supports, in the same direction, and the same
// pairs of site IDs in any order.
void same_correspondence(const Correspondence& base, const Correspondence& batch) {
  const std::string path = correspondence_path(base.name);
  need(batch.from == base.from && batch.to == base.to, "R3",
       path + " relates " + quoted(base.from) + " to " + quoted(base.to) + " in the base and " +
           quoted(batch.from) + " to " + quoted(batch.to) + " in the batch",
       path);
  need(pairs_of(batch) == pairs_of(base), "R3",
       path + " claims other pairs in the batch than in the base", path);
}

// Appends the batch's `in`, `rows` rows of sites or cells of `block`
// elements each, each row's sites or cells in the order `map` gives, each
// with its whole block. A null `map`, a row quantity's, appends `in` as it
// is. The revision's sites or cells for a row are as many as the batch's,
// so `in` is appended whole.
template <class T>
void append_rows(std::vector<T>& out, const std::vector<T>& in, std::size_t rows,
                 const PositionMap* map, std::size_t block) {
  out.reserve(out.size() + in.size());
  if (map == nullptr || in.empty()) {
    out.insert(out.end(), in.begin(), in.end());
    return;
  }
  for (std::size_t r = 0; r < rows; ++r) {
    const RowPositions g = map->row(r);
    for (std::size_t i = 0; i < g.count; ++i) {
      const std::size_t position = g.first + map->take[g.perm + i];
      const auto from = in.begin() + static_cast<std::ptrdiff_t>(position * block);
      out.insert(out.end(), from, from + static_cast<std::ptrdiff_t>(block));
    }
  }
}

}  // namespace

Study compose_revision(const Study& base, const Study& batch, std::int64_t revision) {
  validate(base);
  validate(batch);
  // A prediction's rows are those it was made for (SPEC.md section 8).
  need(!base.attribution && !batch.attribution, "P7",
       "a prediction is not revised; its rows and quantities are fixed by its attribution",
       "attribution");
  check_lineage(base, batch, revision);
  check_annotation(base, batch);
  check_new_rows(base, batch);

  same_names(base.supports, batch.supports, support_path, "support");
  same_names(base.axes, batch.axes, axis_path, "axis");
  same_names(base.quantities, batch.quantities, quantity_path, "quantity");
  same_names(base.correspondences, batch.correspondences, correspondence_path, "correspondence");
  same_names(base.labels, batch.labels, label_path, "row label");
  same_names(base.mesh_labels, batch.mesh_labels, mesh_label_path, "mesh label");
  for (const RowLabel& l : base.labels) same_label(l, *batch.find_label(l.name));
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
    const SupportPlan& plan = plans[s.name] = plan_support(s, in, index);
    if (!s.fixed()) counts[s.name] = planned_counts(s, in, plan, rows);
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
  // A quantity missing a value in either input has a reason plane in the
  // revision; one complete in both has none.
  std::set<std::string> masked;
  for (const Quantity& q : base.quantities) {
    const Quantity& in = *batch.find_quantity(q.name);
    same_quantity(q, in);
    if (!q.reasons.empty() || !in.reasons.empty()) masked.insert(q.name);
  }
  // The two share every support, quantity and correspondence now, so the
  // revision is the base's schema with both row counts, each at most
  // kMaxRows, each changing support's catalog, selections, sampled sites,
  // cells, sampled cells and mesh codes and each moving support's catalog,
  // positions and selections as planned: decided before it is built.
  check_row_limits(base, rows, masked, counts);

  Study next = base;
  next.metadata.revision = revision;
  next.metadata.parent_revision = *base.metadata.revision;
  next.rows.insert(next.rows.end(), batch.rows.begin(), batch.rows.end());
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
  }
  // The batch's codes, each already a position in the one dictionary both
  // share, after the base's; counted with the rows above.
  for (RowLabel& l : next.labels) {
    const std::vector<std::int64_t>& in = batch.find_label(l.name)->codes;
    l.codes.insert(l.codes.end(), in.begin(), in.end());
  }
  for (Quantity& q : next.quantities) {
    // A constant is not repeated per row: it keeps the base's one value,
    // which same_quantity found to be the batch's.
    if (q.association == Association::Constant) continue;
    const Quantity& in = *batch.find_quantity(q.name);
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
    const bool with_reasons = masked.count(q.name) == 1;
    if (with_reasons && q.reasons.empty()) q.reasons.assign(q.values.size(), kPresent);
    // Both inputs hold the one type same_quantity decided.
    q.values.visit([&](auto& out) {
      using T = typename std::decay_t<decltype(out)>::value_type;
      append_rows(out, *in.values.as<T>(), batch.rows.size(), map, block);
    });
    if (!with_reasons) continue;
    if (in.reasons.empty()) {
      q.reasons.resize(q.values.size(), kPresent);
    } else {
      append_rows(q.reasons, in.reasons, batch.rows.size(), map, block);
    }
  }
  validate(next);
  return next;
}

}  // namespace exchange
}  // namespace gamut_core
