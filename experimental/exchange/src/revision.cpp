// A new revision of a gamut-draft/2 study (SPEC.md section 6): the rules
// that decide whether a base and a batch compose, and the composition. Its
// publication is publish.cpp's.
#include "revision.hpp"

#include <algorithm>
#include <map>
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

// --- sites -----------------------------------------------------------------
// A fixed or moving support's sites are one set; a changing support's are a
// set per instance. All are matched by the one rule below, by site ID within
// the set, and the values of every node quantity follow that map. A moving
// support's positions belong to its instances, so they are compared per
// instance through that map (plan_moving), never here.

using SiteIndex = std::vector<std::pair<std::int64_t, std::size_t>>;

// The base's sites `mine` and the batch's `theirs` are the same site IDs, in
// any order, and with `points` at the same points: out[i] is set to the
// position within `theirs` of base site i. `where` names the set in a
// refusal; `index` is scratch. IDs are unique within each set, so at most
// theirs.count base sites are found before one is missing: out is never
// written past them. Without `points` no coordinate is read, so an empty
// moving catalog is never indexed.
void match_sites(const Support& base, Segment mine, const Support& batch, Segment theirs,
                 bool points, const std::string& where, SiteIndex& index, std::size_t* out) {
  const std::string path = support_path(base.name);
  index.clear();
  index.reserve(theirs.count);
  for (std::size_t j = 0; j < theirs.count; ++j) {
    index.emplace_back(batch.site_ids[theirs.first + j], j);
  }
  std::sort(index.begin(), index.end());
  for (std::size_t i = 0; i < mine.count; ++i) {
    const std::size_t a = mine.first + i;
    const std::int64_t id = base.site_ids[a];
    const auto found =
        std::lower_bound(index.begin(), index.end(), std::make_pair(id, std::size_t(0)));
    if (found == index.end() || found->first != id) {
      throw Error("R3",
                  path + where + ": site ID " + format_i64(id) + " is missing from the batch",
                  path);
    }
    out[i] = found->second;
    if (!points) continue;
    // Both supports have the one width same_support decided.
    const std::size_t d = base.dimensions;
    const std::size_t b = theirs.first + found->second;
    for (std::size_t c = 0; c < d; ++c) {
      if (batch.points[d * b + c] == base.points[d * a + c]) continue;
      throw Error("R3",
                  path + where + ": site ID " + format_i64(id) + " is at another point in the batch",
                  path);
    }
  }
  if (theirs.count == mine.count) return;
  // Every base site was found, so the batch has more: name one.
  std::vector<std::int64_t> known(base.site_ids.begin() + static_cast<std::ptrdiff_t>(mine.first),
                                  base.site_ids.begin() +
                                      static_cast<std::ptrdiff_t>(mine.first + mine.count));
  std::sort(known.begin(), known.end());
  for (const auto& entry : index) {
    if (std::binary_search(known.begin(), known.end(), entry.first)) continue;
    throw Error("R3",
                path + where + ": site ID " + format_i64(entry.first) +
                    " of the batch is not in the base",
                path);
  }
}

// Where the revision takes a batch row's sites from: its output site i is
// the batch's site first + take[perm + i], for count sites.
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
  // batch-local position of each of its sites in the revision's order.
  std::vector<std::size_t> take;
  // The batch's changing support, whose selectors and row offsets place
  // each row's segment; null for a fixed or moving support, whose values
  // are [row, site, ...].
  const Support* changing = nullptr;

  RowPositions row(std::size_t r) const {
    if (changing == nullptr) return {r * take.size(), take.size(), 0};
    const Support& s = *changing;
    const Segment sites = instance_sites(s, static_cast<std::size_t>(s.selectors[r]));
    return {static_cast<std::size_t>(s.row_offsets[r]), sites.count, sites.first};
  }
};

// What the revision makes of one support. A changing support keeps the
// base's catalog, every instance where it is, used or not, and appends
// the batch's instances the base lacks, once each, in the batch's catalog
// order; an instance in both is the same sites at the same points, matched
// by site ID within it. Instance IDs and site IDs of two instances are never
// related. A moving support's catalog grows the same way, but its sites are
// the support's own: an instance in both puts each site ID at the same
// position, and a new one is reordered to the base's sites.
struct SupportPlan {
  PositionMap sites;
  // A fixed or moving support with cells: each base cell's batch position,
  // matched by cell ID. A site may have the same numeric ID.
  PositionMap cells;
  std::vector<std::size_t> added;   // batch positions of the new instances
  std::uint64_t added_sites = 0;    // changing only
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
}

// The same cells: both inputs have none, or both have the same cell IDs,
// matched by ID in any order, each with the same type and the same site IDs
// in the same order, which carries orientation. The revision keeps the
// base's cells in the base's order. Returns, for each base cell in that
// order, its position among the batch's cells: none without cells.
std::vector<std::size_t> same_cells(const Support& base, const Support& batch) {
  const std::string path = support_path(base.name);
  need(base.cells.has_value() == batch.cells.has_value(), "R3",
       path + " has cells in " + (base.cells ? "the base" : "the batch") + " and none in " +
           (base.cells ? "the batch" : "the base"),
       path);
  std::vector<std::size_t> take;
  if (!base.cells) return take;
  const Cells& a = *base.cells;
  const Cells& b = *batch.cells;
  take.reserve(a.ids.size());
  // Each input is valid, so its offsets bound its references and its IDs
  // are unique.
  std::vector<std::pair<std::int64_t, std::size_t>> at;
  at.reserve(b.ids.size());
  for (std::size_t k = 0; k < b.ids.size(); ++k) at.emplace_back(b.ids[k], k);
  std::sort(at.begin(), at.end());
  for (std::size_t k = 0; k < a.ids.size(); ++k) {
    const std::int64_t id = a.ids[k];
    const auto found = std::lower_bound(at.begin(), at.end(), std::make_pair(id, std::size_t(0)));
    if (found == at.end() || found->first != id) {
      throw Error("R3", path + ": cell ID " + format_i64(id) + " is missing from the batch", path);
    }
    const std::size_t j = found->second;
    if (a.types[k] != b.types[j]) {
      throw Error("R3",
                  path + ": cell ID " + format_i64(id) + " has type " +
                      std::to_string(static_cast<int>(a.types[k])) + " in the base and " +
                      std::to_string(static_cast<int>(b.types[j])) + " in the batch",
                  path);
    }
    const auto first_a = a.node_ids.begin() + static_cast<std::ptrdiff_t>(a.offsets[k]);
    const auto last_a = a.node_ids.begin() + static_cast<std::ptrdiff_t>(a.offsets[k + 1]);
    const auto first_b = b.node_ids.begin() + static_cast<std::ptrdiff_t>(b.offsets[j]);
    const auto last_b = b.node_ids.begin() + static_cast<std::ptrdiff_t>(b.offsets[j + 1]);
    if (!std::equal(first_a, last_a, first_b, last_b)) {
      throw Error("R3", path + ": cell ID " + format_i64(id) +
                            " has different site IDs or a different site order in the batch",
                  path);
    }
    take.push_back(j);
  }
  if (a.ids.size() == b.ids.size()) return take;
  // Every base cell was found, so the batch has more: name one.
  std::vector<std::int64_t> known = a.ids;
  std::sort(known.begin(), known.end());
  for (const auto& entry : at) {
    if (std::binary_search(known.begin(), known.end(), entry.first)) continue;
    throw Error("R3",
                path + ": cell ID " + format_i64(entry.first) + " of the batch is not in the base",
                path);
  }
  return take;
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
  plan.cells.take = same_cells(base, batch);
  if (!base.changing()) {
    // One set of sites for every row; a moving support's positions are its
    // instances', compared below by the same site map.
    plan.sites.take.resize(base.site_ids.size());
    match_sites(base, {0, base.site_ids.size()}, batch, {0, batch.site_ids.size()},
                base.fixed(), "", index, plan.sites.take.data());
    if (base.moving()) plan_moving(base, batch, plan);
    return plan;
  }
  plan.sites.changing = &batch;
  plan.sites.take.resize(batch.site_ids.size());
  plan.target.resize(batch.instance_ids.size());
  const SiteIndex at = catalog_index(base);
  std::size_t next = base.instance_ids.size();
  for (std::size_t k = 0; k < batch.instance_ids.size(); ++k) {
    const std::int64_t id = batch.instance_ids[k];
    const Segment theirs = instance_sites(batch, k);
    std::size_t* out = plan.sites.take.data() + theirs.first;
    const std::optional<std::size_t> found = find_instance(at, id);
    if (found) {
      match_sites(base, instance_sites(base, *found), batch, theirs, true,
                  ", instance ID " + format_i64(id), index, out);
      plan.target[k] = *found;
      continue;
    }
    // A new instance, its sites as the batch lists them.
    for (std::size_t j = 0; j < theirs.count; ++j) out[j] = j;
    plan.target[k] = next++;
    plan.added.push_back(k);
    plan.added_sites += theirs.count;
  }
  return plan;
}

// The counts the changing or moving support `base` has in the revision of
// `rows` rows. An instance in both inputs of a changing support has the same
// sites, so each batch row keeps its segment's length and the sampled sites
// add up. A moving support keeps its sites and grows its catalog only, in
// the plan's form (ChangingPlan): no samples.
ChangingCounts planned_counts(const Support& base, const Support& batch, const SupportPlan& plan,
                              std::uint64_t rows) {
  if (base.moving()) {
    return {std::uint64_t(base.instance_ids.size()) + plan.added.size(),
            std::uint64_t(base.site_ids.size()), rows, 0, base.dimensions};
  }
  ChangingCounts c = changing_counts(base);
  c.instances += plan.added.size();
  c.sites += plan.added_sites;
  c.rows = rows;
  c.samples += changing_counts(batch).samples;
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

// The revision's catalog and selections for the changing support `s`, a
// copy of the base's, within the limits already decided.
void extend_support(Support& s, const Support& batch, const SupportPlan& plan) {
  // The one width both inputs declare: each site brings d coordinates.
  const std::size_t d = s.dimensions;
  s.instance_ids.reserve(s.instance_ids.size() + plan.added.size());
  s.geometry.reserve(s.geometry.size() + plan.added.size());
  s.site_ids.reserve(s.site_ids.size() + static_cast<std::size_t>(plan.added_sites));
  s.points.reserve(s.points.size() + d * static_cast<std::size_t>(plan.added_sites));
  for (const std::size_t k : plan.added) {
    const Segment r = instance_sites(batch, k);
    const auto ids = batch.site_ids.begin() + static_cast<std::ptrdiff_t>(r.first);
    const auto coordinates = batch.points.begin() + static_cast<std::ptrdiff_t>(d * r.first);
    s.instance_ids.push_back(batch.instance_ids[k]);
    s.site_ids.insert(s.site_ids.end(), ids, ids + static_cast<std::ptrdiff_t>(r.count));
    s.points.insert(s.points.end(), coordinates,
                    coordinates + static_cast<std::ptrdiff_t>(d * r.count));
    s.geometry.push_back(static_cast<std::int64_t>(s.site_ids.size()));
  }
  append_selectors(s, batch, plan);
  s.row_offsets = derive_row_offsets(s.geometry, s.selectors, support_path(s.name));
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
// of `support`, the base's, the code the batch gives the same site or cell
// ID. The batch's codes are found through `plan`, the support's own site or
// cell map, so the batch may list them in any order. The revision keeps the
// base's label: it has no rows to extend.
void same_mesh_label(const MeshLabel& base, const MeshLabel& batch, const Support& support,
                     const SupportPlan& plan) {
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
  // holds one code per base position and the map is a permutation of them.
  const bool cell = base.association == Association::Cell;
  const PositionMap& map = cell ? plan.cells : plan.sites;
  for (std::size_t k = 0; k < base.codes.size(); ++k) {
    if (base.codes[k] == batch.codes[map.take[k]]) continue;
    const std::int64_t id = cell ? support.cells->ids[k] : support.site_ids[k];
    throw Error("R3",
                path + ": " + (cell ? "cell ID " : "site ID ") + format_i64(id) +
                    " has the code " + format_i64(base.codes[k]) + " in the base and " +
                    format_i64(batch.codes[map.take[k]]) + " in the batch",
                path);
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
  // Each mesh label is on a fixed or moving support of the base, planned
  // above; the revision keeps it as the base holds it, since its site and
  // cell IDs are the same in every row.
  for (const MeshLabel& l : base.mesh_labels) {
    same_mesh_label(l, *batch.find_mesh_label(l.name), *base.find_support(l.support),
                    plans.at(l.support));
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
  // kMaxRows, each changing support's catalog, selections and sampled sites
  // and each moving support's catalog, positions and selections as planned:
  // decided before it is built.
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
    // own maps, never each other's. The shapes are within the limits, so
    // the block is exact, and nonzero wherever there are values.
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
