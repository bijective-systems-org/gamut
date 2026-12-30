#include "align.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <limits>
#include <map>
#include <numeric>

#include "frames.hpp"
#include "names.hpp"
#include "types.hpp"

namespace gamut_core {
namespace exchange {

using internal::format_i64;

namespace {

void need(bool ok, const char* rule, const std::string& message, const std::string& path) {
  if (!ok) throw Error(rule, message, path);
}

std::string quoted(const std::string& s) { return "\"" + s + "\""; }

// --- sites and cells -------------------------------------------------------
// A fixed or moving support's sites are one set, and its cells one
// collection; a changing support's are a set and a collection per instance.
// Both are matched by the one rule below, by ID within the set or the
// collection, sites and cells never by each other's IDs, and the values and
// mesh codes on each follow that map. A moving support's positions belong
// to its instances, so they are compared per instance through the site map
// (plan_moving), never here.

// The base's IDs `mine` of `base_ids` and the batch's `theirs` of
// `batch_ids` are the same IDs, in any order: out[i] is set to the position
// within `theirs` of the base's i-th, once same(a, b), given the two
// positions within the sets, has accepted the rest of what they carry.
// `what` ("site" or "cell") and `where` name them in a refusal, at `path`;
// `index` is scratch. IDs are unique within each set, so at most
// theirs.count are found before one is missing: out is never written past
// them.
template <class Same>
void match_ids(Window<std::int64_t>& base_window, Segment mine,
               Window<std::int64_t>& batch_window, Segment theirs, const char* what,
               const std::string& path, const std::string& where, SiteIndex& index,
               std::size_t* out, const std::string& source, Same same) {
  const std::int64_t* base_ids = base_window.at(mine.first, mine.count);
  const std::int64_t* batch_ids = batch_window.at(theirs.first, theirs.count);
  index.clear();
  index.reserve(theirs.count);
  for (std::size_t j = 0; j < theirs.count; ++j) index.emplace_back(batch_ids[j], j);
  std::sort(index.begin(), index.end());
  for (std::size_t i = 0; i < mine.count; ++i) {
    const std::int64_t id = base_ids[i];
    const auto found =
        std::lower_bound(index.begin(), index.end(), std::make_pair(id, std::size_t(0)));
    if (found == index.end() || found->first != id) {
      throw Error("R3",
                  path + where + ": " + what + " ID " + format_i64(id) +
                      " is missing from " + source,
                  path);
    }
    out[i] = found->second;
    same(i, found->second);
  }
  if (theirs.count == mine.count) return;
  // Every base ID was found, so the batch has more: name one.
  std::vector<std::int64_t> known(base_ids, base_ids + mine.count);
  std::sort(known.begin(), known.end());
  for (const auto& entry : index) {
    if (std::binary_search(known.begin(), known.end(), entry.first)) continue;
    throw Error("R3",
                path + where + ": " + what + " ID " + format_i64(entry.first) +
                    " of " + source + " is not in the base",
                path);
  }
}

// A support's sites and cells, read a part at a time.
struct SupportWindows {
  explicit SupportWindows(const Support& s) : sites(s.site_ids), points(s.points) {
    if (!s.cells) return;
    cell_ids.emplace(s.cells->ids);
    types.emplace(s.cells->types);
    offsets.emplace(s.cells->offsets);
    node_ids.emplace(s.cells->node_ids);
  }
  Window<std::int64_t> sites;
  Window<double> points;
  std::optional<Window<std::int64_t>> cell_ids;
  std::optional<Window<std::uint8_t>> types;
  std::optional<Window<std::int64_t>> offsets, node_ids;
};

// The base's sites `mine` and the batch's `theirs` are the same site IDs
// and, with `points`, at the same points (match_ids). Without `points` no
// coordinate is read, so an empty moving catalog is never indexed.
void match_sites(const Support& base, SupportWindows& a, Segment mine, SupportWindows& b,
                 Segment theirs, bool points, const std::string& where, SiteIndex& index,
                 std::size_t* out, const std::string& source) {
  const std::string path = support_path(base.name);
  // Both supports have the one width same_support decided.
  const std::size_t d = base.dimensions;
  const double* here = points ? a.points.at(d * mine.first, d * mine.count) : nullptr;
  const double* there = points ? b.points.at(d * theirs.first, d * theirs.count) : nullptr;
  match_ids(a.sites, mine, b.sites, theirs, "site", path, where, index, out, source,
            [&](std::size_t i, std::size_t j) {
              if (!points) return;
              for (std::size_t c = 0; c < d; ++c) {
                if (there[d * j + c] == here[d * i + c]) continue;
                throw Error("R3",
                            path + where + ": site ID " + format_i64(a.sites.at(mine.first, mine.count)[i]) +
                                " is at another point in " + source,
                            path);
              }
            });
}

// The base's cells `mine` and the batch's `theirs`, both supports with
// cells, are the same cell IDs (match_ids), each with the same type and the
// same site IDs in the same order, which carries orientation. On a changing
// support the site IDs are local to the instance both segments belong to.
// The offsets of each valid input bound its references.
void match_cells(const Support& base, SupportWindows& a, Segment mine, SupportWindows& b,
                 Segment theirs, const std::string& where, SiteIndex& index, std::size_t* out, const std::string& source) {
  const std::string path = support_path(base.name);
  const std::uint8_t* types = a.types->at(mine.first, mine.count);
  const std::uint8_t* their_types = b.types->at(theirs.first, theirs.count);
  const std::int64_t* offsets = a.offsets->at(mine.first, mine.count + 1);
  const std::int64_t* their_offsets = b.offsets->at(theirs.first, theirs.count + 1);
  const auto refs = [](Window<std::int64_t>& w, const std::int64_t* o, std::size_t n) {
    return w.at(static_cast<std::size_t>(o[0]), static_cast<std::size_t>(o[n] - o[0]));
  };
  const std::int64_t* nodes = refs(*a.node_ids, offsets, mine.count);
  const std::int64_t* their_nodes = refs(*b.node_ids, their_offsets, theirs.count);
  match_ids(*a.cell_ids, mine, *b.cell_ids, theirs, "cell", path, where, index, out, source,
            [&](std::size_t i, std::size_t j) {
              const auto cell = [&] {
                return path + where + ": cell ID " +
                       format_i64(a.cell_ids->at(mine.first, mine.count)[i]);
              };
              if (types[i] != their_types[j]) {
                throw Error("R3",
                            cell() + " has type " + std::to_string(static_cast<int>(types[i])) +
                                " in the base and " +
                                std::to_string(static_cast<int>(their_types[j])) +
                                " in " + source,
                            path);
              }
              const std::int64_t* x = nodes + (offsets[i] - offsets[0]);
              const std::int64_t* y = their_nodes + (their_offsets[j] - their_offsets[0]);
              if (std::equal(x, x + (offsets[i + 1] - offsets[i]), y,
                             y + (their_offsets[j + 1] - their_offsets[j]))) {
                return;
              }
              throw Error("R3",
                          cell() + " has different site IDs or a different site order in " + source,
                          path);
            });
}

void same_support(const Support& base, const Support& batch, const std::string& source) {
  const std::string path = support_path(base.name);
  need(batch.kind == base.kind, "R3",
       path + " is a " + support_kind_name(base) + " support in the base and a " +
           support_kind_name(batch) + " one in " + source + "; a support keeps its kind, whatever "
           "its IDs and counts",
       path);
  // A group equates instance IDs with one label's codes; the revision keeps
  // the base's, so the batch states the same one, or none in both.
  need(batch.group == base.group, "R3",
       path + " codes its instances by " +
           (base.group ? "the group " + quoted(*base.group) : std::string("no group")) +
           " in the base and by " +
           (batch.group ? "the group " + quoted(*batch.group) : std::string("no group")) +
           " in " + source,
       path);
  need(batch.units == base.units, "R3",
       path + " is in " + quoted(base.units) + " in the base and " + quoted(batch.units) +
           " in " + source,
       path);
  need(batch.position_vector == base.position_vector, "R3",
       path + " takes its positions from " + quoted(base.position_vector) + " in the base and from " +
           quoted(batch.position_vector) + " in " + source,
       path);
  need(batch.reference == base.reference, "R3",
       path + " has a reference shape in " + (base.reference ? "the base" : source) +
           " and none in " + (base.reference ? source : "the base"),
       path);
  // Changing supports without sites have already been reconciled.
  need(batch.dimensions == base.dimensions, "R3",
       path + " has points of " + std::to_string(base.dimensions) + " coordinates in the base and " +
           std::to_string(batch.dimensions) + " in " + source + "; a support keeps its width",
       path);
  // Whether it has cells, whatever its kind; which cells, per support or
  // per shared instance, plan_support decides by cell ID.
  need(base.cells.has_value() == batch.cells.has_value(), "R3",
       path + " has cells in " + (base.cells ? "the base" : source) + " and none in " +
           (base.cells ? source : "the base"),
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
void plan_moving(const Support& base, SupportWindows& a, const Support& batch, SupportWindows& b,
                 SupportPlan& plan, const RowLabel* group, const std::string& source) {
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
    const double* mine = a.points.at(*m * block, block);
    const double* theirs = b.points.at(k * block, block);
    for (std::size_t i = 0; i < sites; ++i) {
      const std::size_t j = plan.sites.at(i, i);
      for (std::size_t c = 0; c < d; ++c) {
        if (theirs[j * d + c] == mine[i * d + c]) continue;
        const bool named = group != nullptr && static_cast<std::size_t>(id) < group->categories.size();
        throw Error("R3",
                    path + (named ? ", the shape of " + quoted(group->categories[static_cast<std::size_t>(id)]) + " of " + quoted(group->name)
                                  : ", instance ID " + format_i64(id)) +
                        ": site ID " + format_i64(base.site_ids[i]) + " is at another position in " + source + ". " +
                        (named ? "A category has one shape; give another shape a category of its own"
                               : "A shape of its own needs an ID that the base does not have"),
                    path);
      }
    }
    plan.target[k] = *m;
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

}  // namespace

Segment instance_part(const Support& s, std::size_t k, bool cells) {
  return cells ? instance_cells(s, k) : instance_sites(s, k);
}

SupportPlan plan_support(const Support& base, const Support& batch, std::size_t batch_rows,
                         SiteIndex& index, const RowLabel* group, const std::string& source) {
  same_support(base, batch, source);
  SupportPlan plan;
  SupportWindows a(base), b(batch);
  const bool cells = base.cells.has_value();
  // A dense quantity's segment of a row is the whole set.
  const auto dense = [&](std::size_t n) {
    std::vector<Group> rows;
    for (std::size_t r = 0; r < batch_rows; ++r) rows.push_back({r * n, n, 0});
    return rows;
  };
  if (!base.changing()) {
    // One collection of cells and one set of sites for every row; a moving
    // support's positions are its instances', compared below by the same
    // site map.
    if (cells) {
      const std::size_t n = base.cells->ids.size();
      std::vector<std::size_t> take(n);
      match_cells(base, a, {0, n}, b, {0, batch.cells->ids.size()}, "", index, take.data(), source);
      plan.cells.set(std::move(take), {{0, n}});
      plan.cells.rows = dense(n);
    }
    const std::size_t n = base.site_ids.size();
    std::vector<std::size_t> take(n);
    match_sites(base, a, {0, n}, b, {0, batch.site_ids.size()}, base.one_shape(), "", index,
                take.data(), source);
    plan.sites.set(std::move(take), {{0, n}});
    plan.sites.rows = dense(n);
    if (base.moving()) plan_moving(base, a, batch, b, plan, group, source);
    return plan;
  }
  // Both maps are laid out by the batch's catalog, so each is filled one
  // instance at a time and none is ever compared across instances.
  std::vector<std::size_t> site_take(batch.site_ids.size());
  std::vector<std::size_t> cell_take(cells ? batch.cells->ids.size() : 0);
  std::vector<Segment> site_parts, cell_parts;
  plan.target.resize(batch.instance_ids.size());
  const SiteIndex at = catalog_index(base);
  std::size_t next = base.instance_ids.size();
  for (std::size_t k = 0; k < batch.instance_ids.size(); ++k) {
    const std::int64_t id = batch.instance_ids[k];
    const Segment theirs = instance_sites(batch, k);
    site_parts.push_back(theirs);
    std::size_t* out = site_take.data() + theirs.first;
    // An instance may hold no cell: an empty segment, matched or appended
    // as any other.
    const Segment their_cells = cells ? instance_cells(batch, k) : Segment{};
    if (cells) cell_parts.push_back(their_cells);
    std::size_t* cell_out = their_cells.count ? cell_take.data() + their_cells.first : nullptr;
    const std::optional<std::size_t> found = find_instance(at, id);
    if (found) {
      const std::string where = ", instance ID " + format_i64(id);
      const std::uint8_t mine = base.reasons.empty() ? kPresent : base.reasons[*found];
      const std::uint8_t other = batch.reasons.empty() ? kPresent : batch.reasons[k];
      if (mine != other) {
        const auto has = [](std::uint8_t code) {
          return code == kPresent ? std::string("sites") : "none (" + std::string(reason_name(code)) + ")";
        };
        const std::string own = group == nullptr ? "a shape ID" : "a category of " + quoted(group->name);
        throw Error("R3",
                    support_path(base.name) + where + " has " + has(mine) + " in the base and " + has(other) +
                        " in " + source + ". " +
                        (mine != kPresent && other != kPresent
                             ? "Give one reason in both"
                             : "This version of Gamut adds no sites to a shape that has none; give the run that has them a row of its own and " +
                                   own + " that the base does not have"),
                    support_path(base.name));
      }
      match_sites(base, a, instance_sites(base, *found), b, theirs, true, where, index, out, source);
      if (cells) {
        match_cells(base, a, instance_cells(base, *found), b, their_cells, where, index,
                    cell_out, source);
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
    plan.added_cells += their_cells.count;
    plan.added_refs +=
        static_cast<std::uint64_t>(b.offsets->at(their_cells.first + their_cells.count) -
                                   b.offsets->at(their_cells.first));
  }
  plan.sites.set(std::move(site_take), site_parts);
  plan.cells.set(std::move(cell_take), cell_parts);
  // On a changing support each row's segment is placed by its own offsets.
  for (std::size_t r = 0; r < batch_rows; ++r) {
    const auto k = static_cast<std::size_t>(batch.selectors[r]);
    plan.sites.rows.push_back({static_cast<std::size_t>(batch.row_offsets[r]),
                               site_parts[k].count, site_parts[k].first});
    if (!cells) continue;
    plan.cells.rows.push_back({static_cast<std::size_t>(batch.cells->row_offsets[r]),
                               cell_parts[k].count, cell_parts[k].first});
  }
  return plan;
}

void same_axis(const Axis& base, const Axis& batch, const std::string& source) {
  const std::string path = axis_path(base.name);
  need(batch.kind == base.kind, "R3",
       path + " has a different axis kind in " + source, path);
  need(batch.units == base.units, "R3",
       path + " is in " + quoted(base.units) + " in the base and " + quoted(batch.units) +
           " in " + source,
       path);
  need(batch.size() == base.size() && batch.coordinates.held() == base.coordinates.held() &&
           batch.labels == base.labels, "R3",
       path + " has other positions in " + source + " than in the base, or the same in another "
              "order; gamut/2 does not realign axes",
       path);
}

namespace {

// What to do about frames and reference values that differ. Nobody but the
// one who wrote a file can say that what the other says holds for it too.
const char kSameAgain[] = ". Both files must agree on frames and reference values. "
                          "If the base's declarations apply to the other file too, write it again with them";

std::string direction_of(const Quantity& q) {
  const Component& c = q.component;
  if (c.empty()) return "no direction";
  return (c.vector.empty() ? "" : quoted(c.vector) + " ") + ("along " + c.axis) +
         (c.frame.empty() ? " of its support" : " of the frame " + quoted(c.frame));
}

// One part of a frame, or of the frame of a support, in the two files.
void same_part(const std::string& path, const std::string& what, const std::string& base,
               const std::string& batch, const std::string& source, bool can_inherit = false) {
  if (base == batch) return;
  const auto said = [can_inherit](const std::string& value) {
    return value.empty() ? std::string("not stated")
           : can_inherit && value == kSameAsParent ? std::string("that of the parent") : quoted(value);
  };
  throw Error("R3", path + ": " + what + " is " + said(base) + " in the base and " + said(batch) + " in " + source +
                        kSameAgain, path);
}

}  // namespace

void same_frame(const Frame& base, const Frame& batch, const std::string& source) {
  const std::string path = frame_path(base.name);
  // Only its words say where a frame without a parent is.
  same_part(path, "its long name", base.shown.name, batch.shown.name, source);
  same_part(path, "its description", base.shown.description, batch.shown.description, source);
  same_part(path, "its parent", base.parent, batch.parent, source);
  same_part(path, "its origin", base.origin, batch.origin, source, true);
  for (std::size_t k = 0; k < base.axes.size(); ++k) {
    same_part(path, std::string("its ") + kComponentAxes[k] + " axis", base.axes[k], batch.axes[k], source, true);
  }
  same_part(path, "its cylindrical axis", base.cylindrical_axis, batch.cylindrical_axis, source);
}

void same_frames(const std::vector<Frame>& base, const std::vector<Frame>& batch) {
  for (const Frame& f : base) {
    const Frame* theirs = named(batch, f.name);
    need(theirs != nullptr, "R3", frame_path(f.name) + " is a frame of the base and not of the batch" + kSameAgain,
         frame_path(f.name));
    same_frame(f, *theirs);
  }
  for (const Frame& f : batch) {
    need(named(base, f.name) != nullptr, "R3",
         frame_path(f.name) + " is a frame of the batch and not of the base" + kSameAgain, frame_path(f.name));
  }
}

void same_placement(const Support& base, const Support& batch, const std::string& source) {
  const std::string path = support_path(base.name);
  same_part(path, "its frame", base.frame, batch.frame, source);
  same_part(path, "the names of its coordinates", join_names(base.directions), join_names(batch.directions), source);
}

// A measurement can be present even when the reference needed to
// interpret it is missing. Count the affected rows once per reference.
void tell_missing_references(const Study& batch, JoinRemarks& told, const LateContributions* late) {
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
    if (!s.selecting() || s.frame.empty() || (late && late->base.find_support(s.name))) continue;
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
        count_rows(q->name, [&](std::size_t r) { return late ? late->fills(*q, r) : values.present(r); });
      }
      for (const Support* s : used.shapes) {
        if (missing.empty()) break;
        count_rows(s->name, [&](std::size_t r) { return s->has_row_shape(r); });
      }
    }
    if (!count) continue;
    told.compare("\"" + name + "\" is incomplete in " + std::to_string(count) + (count == 1 ? " row" : " rows") +
                   (late ? " of the results" : " of the batch") +
                   " where a value or shape depends on it. In row ID " + format_i64(batch.rows[first]) +
                   ", check \"" + example + "\" before using it");
  }
}

RowPresence::RowPresence(const Study& study, const Quantity& q)
    : complete_(q.reasons.empty()), codes_(q.reasons) {
  if (q.association == Association::Constant) return;
  const QuantityShape shape = shape_of(study, q);
  const Support* s = q.support.empty() ? nullptr : study.find_support(q.support);
  if (s && s->changing()) {
    offsets_.emplace(q.association == Association::Cell ? s->cells->row_offsets : s->row_offsets);
    width_ = static_cast<std::size_t>(shape.trailing(shape.dims.size() - q.axes.size()).values());
  } else {
    width_ = static_cast<std::size_t>(shape.trailing(1).values());
  }
}

bool RowPresence::present(std::size_t row, const Quantity* where) {
  const std::size_t first = offsets_ ? static_cast<std::size_t>(offsets_->at(row)) : row;
  const std::size_t end = offsets_ ? static_cast<std::size_t>(offsets_->at(row + 1)) : row + 1;
  if (complete_) return first * width_ != end * width_;
  std::optional<Window<std::uint8_t>> others;
  if (where && !where->reasons.empty()) others.emplace(where->reasons);
  bool found = false;
  for (std::size_t at = first * width_; at < end * width_;) {
    const std::size_t n = std::min(end * width_ - at, std::size_t(1) << 18);
    const auto* codes = codes_.at(at, n);
    if (!where) {
      if (std::find(codes, codes + n, kPresent) != codes + n) return true;
    } else {
      const auto* other = others ? others->at(at, n) : nullptr;
      for (std::size_t k = 0; k < n; ++k) {
        if (codes[k] == kPresent) found = true;
        else if (!other || other[k] == kPresent) return false;
      }
    }
    at += n;
  }
  return found;
}

void same_quantity(const Quantity& base, const Quantity& batch, Bounds bounds, JoinRemarks* told) {
  const std::string path = quantity_path(base.name);
  const std::string source = bounds == Bounds::Both ? "the batch" : "the results";
  need(batch.units == base.units, "R3",
       path + " is in " + quoted(base.units) + " in the base and " + quoted(batch.units) +
           " in " + source,
       path);
  need(batch.association == base.association && batch.support == base.support &&
           batch.axes == base.axes,
       "R3",
       path + " is " + quantity_description(base) + " in the base and " +
           quantity_description(batch) + " in " + source,
       path);
  // The batch's values join the base's in the base's type, never converted.
  need(batch.values.dtype() == base.values.dtype(), "R3",
       path + " holds " + dtype_name(base.values.dtype()) + " values in the base and " +
           dtype_name(batch.values.dtype()) + " values in " + source,
       path);
  // The batch states the base's declaration: the same role and run group, and
  // limits or none in both.
  const auto role = [](const Quantity& q) {
    return !q.role.empty() ? "the input role " + quoted(q.role) : std::string(q.result ? "the role \"result\"" : "no role");
  };
  need(batch.role == base.role, "R3",
       path + " has " + role(base) + " in the base and " + role(batch) + " in " + source, path);
  need(batch.run_group == base.run_group, "R3",
       path + " has " + (base.run_group ? "the run group " + quoted(*base.run_group) : std::string("no run group")) +
           " in the base and " + (batch.run_group ? quoted(*batch.run_group) : std::string("none")) + " in " + source,
       path);
  need(batch.lower.has_value() == base.lower.has_value(), "R3",
       path + " has limits only in " + (base.lower ? "the base" : source), path);
  if (base.lower && (base.lower != batch.lower || base.upper != batch.upper)) {
    const bool extends = *batch.lower < *base.lower || *batch.upper > *base.upper;
    const std::string mine = shown(*base.lower) + " to " + shown(*base.upper);
    const std::string theirs = shown(*batch.lower) + " to " + shown(*batch.upper);
    const std::string both = path + " has the limits " + theirs + " in " + source + " and " + mine + " in the base";
    if (bounds == Bounds::Within) {
      need(!extends, "R3", both + ". Results have the base's limits or narrower ones", path);
    } else {
      need(*batch.lower <= *base.upper && *base.lower <= *batch.upper, "R3",
           both + ". Neither range covers the gap. To state one range for both, declare the batch with limits that reach the base's",
           path);
    }
    if (told && extends) {
      told->compare(path + " now has the limits " + shown(std::min(*batch.lower, *base.lower)) + " to " +
                    shown(std::max(*batch.upper, *base.upper)) + "; the base has " + mine + " and the batch has " + theirs);
    } else if (told) {
      told->compare(both + ". The revision keeps the base's limits");
    }
  }
  // The revision keeps the base's relation whole, so the batch states the
  // same one, or none in both.
  if (batch.relation != base.relation) {
    const char* from = bounds == Bounds::Both ? "batch" : "results";
    throw Error("R3", path + " declares " + different_relations(base.relation, "base", batch.relation, from), path);
  }
  // Likewise its component: the same vector, axis and frame, or none in both.
  need(batch.component == base.component, "R3",
       path + " declares another vector component in " + source + " than in the base, or one in "
              "only one of them" +
           (base.component.frame.empty() && batch.component.frame.empty()
                ? std::string()
                : ": " + direction_of(base) + " in the base and " + direction_of(batch) + " in " + source + kSameAgain),
       path);
  need(batch.reference_values == base.reference_values, "R3",
       path + " has the reference values " + made_with(base) + " in the base and " + made_with(batch) +
           " in " + source + kSameAgain,
       path);
  need(batch.round_bits == base.round_bits, "R3",
       path + " must declare the same round_bits in both studies or omit it in both",
       path);
  // A constant keeps its one value: the batch repeats it exactly.
  if (base.association == Association::Constant && !same_bits(base.values, batch.values)) {
    const auto value = [](const Quantity& q) { return q.values.visit([](const auto& v) { return shown(v[0]); }); };
    throw Error("R3",
                path + " is a constant with another value, " + value(base) + " in the base and " + value(batch) +
                    " in " + source + "; a constant keeps one value, bit for bit",
                path);
  }
}

namespace {

// Gives `l` the categories of `base` and then its own that those lack, and its codes with them.  The
// new code of each old one, or nothing where they stay.
template <class Label>
std::vector<std::int64_t> rename(const Label& base, Label& l) {
  if (l.categories == base.categories || l.categories.empty() || base.categories.empty()) return {};
  std::map<std::string, std::int64_t> at;
  std::vector<std::string> all = base.categories;
  for (std::size_t i = 0; i < all.size(); ++i) at.emplace(all[i], static_cast<std::int64_t>(i));
  std::vector<std::int64_t> to;
  bool same = true;
  for (const std::string& c : l.categories) {
    const auto put = at.emplace(c, static_cast<std::int64_t>(all.size()));
    if (put.second) all.push_back(c);
    same = same && put.first->second == static_cast<std::int64_t>(to.size());
    to.push_back(put.first->second);
  }
  if (!same) {
    std::vector<std::int64_t> codes(l.codes.size());
    l.codes.read(0, codes.size(), codes.data());
    for (std::int64_t& c : codes) c = to[static_cast<std::size_t>(c)];
    l.codes = Array<std::int64_t>(std::move(codes));
  }
  l.categories = std::move(all);
  return same ? std::vector<std::int64_t>() : to;
}

// Whether no value is there, only reasons why.
bool without_values(const Quantity& q) {
  if (q.values.size() == 0) return true;
  if (q.reasons.empty()) return false;
  bool none = true;
  q.reasons.each_block([&](std::size_t, const std::uint8_t* codes, std::size_t n) {
    none = none && std::find(codes, codes + n, kPresent) == codes + n;
  });
  return none;
}

template <class T>
QuantityValues no_values(std::size_t n) {
  return QuantityValues(std::vector<T>(n, std::numeric_limits<T>::quiet_NaN()));
}

// Gives `q`, which has no value, the type `t`.
void retype(Quantity& q, DType t) {
  q.values = t == DType::Float32 ? no_values<float>(q.values.size()) : no_values<double>(q.values.size());
}

// Whether all instances of a changing support say why they have no sites, so
// that nothing shows how many coordinates its points have or whether it has cells.
bool without_sites(const Support& s) { return s.site_ids.empty() && !s.reasons.empty(); }

void declare_empty_cells(Support& s) {
  s.cells.emplace();
  s.cells->offsets = {0};
  s.cells->instance_offsets = std::vector<std::int64_t>(s.instance_ids.size() + 1, 0);
  s.cells->row_offsets = std::vector<std::int64_t>(s.selectors.size() + 1, 0);
}

// An absent geometry cannot contradict the shape of a measured one.
// A cell field or label still needs its declaration, even with no values.
void shape_as(const Support& as, Support& s, bool cells_used) {
  s.dimensions = as.dimensions;
  if (!as.cells && !cells_used) s.cells.reset();
  if (as.cells && !s.cells) declare_empty_cells(s);
}

template <class T>
T* named_in(std::vector<T>& items, const std::string& name) {
  for (T& item : items) {
    if (item.name == name) return &item;
  }
  return nullptr;
}

}  // namespace

RowLabel in_terms_of(const RowLabel& base, RowLabel other) {
  rename(base, other);
  other.dtype = base.dtype;
  return other;
}

void reconcile(Study& base, Study& batch, JoinRemarks* told) {
  for (RowLabel& l : batch.labels) {
    const RowLabel* mine = named(base.labels, l.name);
    if (mine == nullptr) continue;
    const std::vector<std::int64_t> to = rename(*mine, l);
    l.dtype = mine->dtype;
    if (to.empty()) continue;
    // The shapes of a group have its codes as their IDs, so they go with them.
    for (Support& s : batch.supports) {
      if (!s.group || *s.group != l.name) continue;
      std::vector<std::int64_t> ids(s.instance_ids.size());
      s.instance_ids.read(0, ids.size(), ids.data());
      for (std::int64_t& id : ids) {
        if (id >= 0 && static_cast<std::size_t>(id) < to.size()) id = to[static_cast<std::size_t>(id)];
      }
      s.instance_ids = Array<std::int64_t>(std::move(ids));
    }
  }
  for (Support& s : batch.supports) {
    Support* mine = named_in(base.supports, s.name);
    if (mine == nullptr || !s.changing() || !mine->changing()) continue;
    const auto in_cells = [&](const Study& of) {
      const auto on = [&](const auto& x) { return x.support == s.name && x.association == Association::Cell; };
      return std::any_of(of.quantities.begin(), of.quantities.end(), on) || std::any_of(of.mesh_labels.begin(), of.mesh_labels.end(), on);
    };
    if (without_sites(s)) {
      // With no geometry on either side, keep the base's width and
      // any empty cell declaration, whichever side supplied it.
      if (without_sites(*mine) && s.cells && !mine->cells) declare_empty_cells(*mine);
      shape_as(*mine, s, in_cells(batch));
    } else if (without_sites(*mine)) {
      shape_as(s, *mine, in_cells(base));
    }
  }
  for (MeshLabel& l : batch.mesh_labels) {
    MeshLabel* mine = named_in(base.mesh_labels, l.name);
    if (mine == nullptr) continue;
    rename(*mine, l);
    if (l.dtype == mine->dtype) continue;
    // A category's code is stored as in the base; a number of its own can need the wider type.
    if (mine->categories.empty()) mine->dtype = DType::Int64;
    l.dtype = mine->dtype;
  }
  for (Quantity& q : batch.quantities) {
    Quantity* mine = named_in(base.quantities, q.name);
    if (mine == nullptr || q.values.dtype() == mine->values.dtype() || q.values.dtype() == DType::Int64 ||
        mine->values.dtype() == DType::Int64 || q.association == Association::Constant) {
      continue;
    }
    if (without_values(q)) retype(q, mine->values.dtype());
    else if (without_values(*mine)) {
      if (told != nullptr) {
        told->compare(quantity_path(q.name) + " has no value in the base, which stores it as " +
                        dtype_name(mine->values.dtype()) + "; the new file stores it as " + dtype_name(q.values.dtype()) +
                        ", like the values that are added");
      }
      retype(*mine, q.values.dtype());
    }
  }
}

void Words::compare(const Shown& a, const Shown& b, const std::string& path, const std::string& name) {
  const auto look = [&](const std::string& mine, const std::string& theirs, const char* what) {
    if (mine == theirs) return;
    (theirs.empty() ? first : mine.empty() ? second : other).push_back({path, name, what, mine, theirs});
  };
  look(a.name, b.name, "long name");
  look(a.description, b.description, "description");
}

Words words_of(const Study& a, const Study& b) {
  Words out;
  out.compare(a.supports, b.supports, support_path);
  out.compare(a.axes, b.axes, axis_path);
  out.compare(a.quantities, b.quantities, quantity_path);
  out.compare(a.correspondences, b.correspondences, correspondence_path);
  out.compare(a.labels, b.labels, label_path);
  out.compare(a.mesh_labels, b.mesh_labels, mesh_label_path);
  return out;
}

std::string listed(const std::vector<std::string>& all) {
  std::string out;
  const std::size_t shown_ones = std::min<std::size_t>(all.size(), 6), more = all.size() - shown_ones;
  for (std::size_t k = 0; k < shown_ones; ++k) {
    out += (k == 0 ? "" : k + 1 == shown_ones && more == 0 ? " and " : ", ") + all[k];
  }
  return more == 0 ? out : out + " and " + std::to_string(more) + " more";
}

std::string said_by_one(const std::string& who, const std::vector<Words::Said>& said, const std::string& so) {
  std::vector<std::string> names;
  for (const Words::Said& w : said) {
    if (names.empty() || names.back() != quoted(w.name)) names.push_back(quoted(w.name));   // the two of one object follow each other
  }
  return "only " + who + " says in words what " + listed(names) + (names.size() == 1 ? " is; " : " are; ") + so;
}

std::string shown_text(const std::string& text) {
  std::string out = text;
  if (out.size() > 80) {
    std::size_t end = 77;
    while (end > 0 && (static_cast<unsigned char>(out[end]) & 0xc0) == 0x80) --end;   // no character is cut
    out = out.substr(0, end) + "...";
  }
  std::replace_if(out.begin(), out.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20; }, ' ');
  return quoted(out);
}

std::string different_relations(const Relation& a, const char* first, const Relation& b, const char* second) {
  const auto declared = [](const Relation& r) -> std::string {
    if (r.empty()) return "no relationship";
    if (!r.with_respect_to.empty()) {
      return "the derivative of " + quoted(r.of) + " with respect to " + quoted(r.with_respect_to);
    }
    const std::string kind = r.q ? "quantile " + shown(*r.q) : "the standard deviation";
    return kind + " of " + quoted(r.of) +
           (r.method.empty() ? " with no method stated" : " by " + shown_text(r.method));
  };
  const std::string left = declared(a), right = declared(b);
  // Long methods can have the same abbreviated text.
  if (left == right) return "different relationships with the same abbreviated description. Compare the full declarations";
  return left + " in the " + first + " and " + right + " in the " + second;
}

namespace {

// Units of at least two factors that are no divisors, as "N m" and "kg m2 s-2": those a moment can have.
bool of_two_factors(const std::string& units) {
  std::size_t n = 0;
  bool divided = false;
  for (std::size_t at = 0; at < units.size();) {
    if (units[at] == '/') divided = true;
    if (std::isalpha(static_cast<unsigned char>(units[at])) == 0) {
      ++at;
      continue;
    }
    std::size_t end = at;
    while (end < units.size() && std::strchr(" */.()", units[end]) == nullptr) ++end;
    const std::string factor = units.substr(at, end - at);
    at = end;
    // m2**-1 is split at its first sign.
    while (at < units.size() && units[at] == '*') ++at;
    const bool below = at < units.size() && units[at] == '-' && end + 2 == at;
    if (factor == "per") divided = true;
    else {
      if (!divided && !below && factor.find('-') == std::string::npos) ++n;
      divided = false;
    }
  }
  return n >= 2;
}

// A result description cannot place the axes of its frame. Follow frames
// from the incoming data, including new results, back to each shared parent.
void tell_unplaced_frames(const Study& base, const Study& batch, JoinRemarks& told) {
  if (base.frames.empty() || batch.frames.empty()) return;
  std::vector<std::string> roots, children;
  for (const Frame* f : frames_in_use(batch)) {
    if (!f->shown.description.empty() || base.find_frame(f->name) == nullptr) continue;
    if (f->parent.empty()) {
      roots.push_back(quoted(f->name));
    } else if (std::all_of(f->axes.begin(), f->axes.end(), [](const auto& axis) { return axis.empty(); })) {
      // One named axis can suffice for a component along that direction.
      children.push_back(quoted(f->name) + " in " + quoted(f->parent));
    }
  }
  if (!roots.empty()) {
    told.compare("neither file says in words where the axes of " + listed(roots) + " point, so they are taken to be the same in both");
  }
  if (!children.empty()) {
    told.compare("neither file describes the orientation of " + listed(children) +
                   " or gives any of its axes. Check that the frames agree");
  }
}

bool may_need_references(const Quantity& q) {
  return q.units == "1" || of_two_factors(q.units);
}

}  // namespace

bool lacks_reference_values(const Quantity& q) {
  return q.reference_values.empty() && may_need_references(q);
}

void tell_undescribed(const Study& base, const Study& batch, const std::set<std::string>* only, JoinRemarks& told) {
  tell_unplaced_frames(base, batch, told);
  std::string silent, unmade;
  std::vector<std::string> without_center;
  std::size_t n = 0, made = 0;
  std::set<std::string> parts;     // origins and axes, of which their frame says all
  for (const Frame& f : base.frames) {
    parts.insert(f.origin);
    parts.insert(f.axes.begin(), f.axes.end());
  }
  parts.erase("");
  for (const Quantity& q : base.quantities) {
    const Quantity* theirs = batch.find_quantity(q.name);
    if (!q.role.empty() || q.association == Association::Constant || !q.relation.empty() || !q.shown.description.empty() ||
        theirs == nullptr || !theirs->shown.description.empty() || (only != nullptr && only->count(q.name) == 0)) {
      continue;
    }
    const std::string frame = effective_frame(base, q);
    if (!frame.empty()) {
      const bool part = parts.count(q.name) != 0 || parts.count(q.component.vector) != 0;
      if (part || !may_need_references(q)) continue;
      if (q.reference_values.empty()) {
        if (++made <= 6) unmade += (unmade.empty() ? "" : ", ") + quoted(q.name);
      } else if (!q.component.empty() && std::none_of(q.reference_values.begin(), q.reference_values.end(),
                                                     [](const auto& ref) { return ref.first == "moment_center"; })) {
        without_center.push_back(quoted(q.name));
      }
      continue;
    }
    if (++n <= 6) silent += (silent.empty() ? "" : ", ") + quoted(q.name);
  }
  if (made > 0) {
    told.compare("neither file gives reference values for " + unmade + (made > 6 ? " and " + std::to_string(made - 6) + " more" : "") +
                   ", such as an area or the point that a moment is about, so they are taken to be the same in both");
  }
  if (!without_center.empty()) {
    told.inform("neither file names a moment_center for " + listed(without_center) +
                ". If a component is a moment or moment coefficient, check that both files use the same point");
  }
  if (n == 0) return;
  told.compare("neither file describes " + silent + (n > 6 ? " and " + std::to_string(n - 6) + " more" : "") +
                 ", so signs, axes and other unstated conventions are taken to be the same in both");
}

bool same_beginning(const std::vector<std::string>& a, const std::vector<std::string>& b) {
  const std::vector<std::string>& brief = a.size() < b.size() ? a : b;
  const std::vector<std::string>& full = a.size() < b.size() ? b : a;
  return std::equal(brief.begin(), brief.end(), full.begin());
}

std::string other_role(const RowLabel& base, const std::string& role, const std::string& which) {
  return label_path(base.name) + " has the role " + quoted(role) + " in the " + which + " and " +
         quoted(base.role) + " in the base; the revision has the base's";
}

void same_label(const RowLabel& base, const RowLabel& batch, bool longer, const std::string& source) {
  const std::string path = label_path(base.name);
  need(agreeing_roles(base.role, batch.role), "R3",
       path + " has the role " + quoted(base.role) + " in the base and " + quoted(batch.role) +
           " in " + source,
       path);
  need(batch.dtype == base.dtype, "R3",
       path + " stores " + dtype_name(base.dtype) + " codes in the base and " +
           dtype_name(batch.dtype) + " codes in " + source,
       path);
  need(same_beginning(base.categories, batch.categories) &&
           (longer || batch.categories.size() <= base.categories.size()),
       "R3",
       path + " has the category " +
           quoted(batch.categories.size() > base.categories.size() ? batch.categories[base.categories.size()] : "") +
           " in " + source + ", which the base does not have",
       path);
}

void same_mesh_label(const MeshLabel& base, const MeshLabel& batch, const Support& mine,
                     const Support& theirs, const SupportPlan& plan, const std::string& source) {
  const std::string path = mesh_label_path(base.name);
  const auto labels = [](const MeshLabel& l) {
    return std::string(l.association == Association::Cell ? "the cells" : "the sites") + " of " +
           quoted(l.support);
  };
  need(batch.association == base.association && batch.support == base.support, "R3",
       path + " labels " + labels(base) + " in the base and " + labels(batch) + " in " + source,
       path);
  need(batch.dtype == base.dtype, "R3",
       path + " stores " + dtype_name(base.dtype) + " codes in the base and " +
           dtype_name(batch.dtype) + " codes in " + source,
       path);
  need(batch.categories.empty() == base.categories.empty(), "R3",
       path + " has categories in only one of " + source + " and the base", path);
  // Both inputs are valid and their sites or cells matched, so each label
  // holds one code per stored position and the map is a permutation of
  // them, of the whole support or of each shared instance.
  const bool cell = base.association == Association::Cell;
  const PositionMap& map = cell ? plan.cells : plan.sites;
  // Base code a, batch code b, for the ID at base position a, of the
  // instance ID `instance` when given.
  Window<std::int64_t> codes(base.codes), their_codes(batch.codes);
  Window<std::int64_t> ids(cell ? mine.cells->ids : mine.site_ids);
  const auto compare = [&](std::size_t a, std::size_t b, const std::int64_t* instance) {
    if (codes.at(a) == their_codes.at(b)) return;
    const std::int64_t id = ids.at(a);
    throw Error("R3",
                path + (instance ? ", instance ID " + format_i64(*instance) : std::string()) +
                    ": " + (cell ? "cell ID " : "site ID ") + format_i64(id) + " has the code " +
                    format_i64(codes.at(a)) + " in the base and " + format_i64(their_codes.at(b)) +
                    " in " + source,
                path);
  };
  if (!mine.changing()) {
    for (std::size_t k = 0; k < base.codes.size(); ++k) compare(k, map.at(k, k), nullptr);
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
      compare(a.first + i, b.first + map.at(b.first + i, i), &theirs.instance_ids[k]);
    }
  }
}

void same_correspondence(const Correspondence& base, const Correspondence& batch, const std::string& source) {
  const std::string path = correspondence_path(base.name);
  need(batch.from == base.from && batch.to == base.to, "R3",
       path + " relates " + quoted(base.from) + " to " + quoted(base.to) + " in the base and " +
           quoted(batch.from) + " to " + quoted(batch.to) + " in " + source,
       path);
  need(pairs_of(batch) == pairs_of(base), "R3",
       path + " claims other pairs in " + source + " than in the base", path);
}

}  // namespace exchange
}  // namespace gamut_core
