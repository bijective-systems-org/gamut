// A new revision of a gamut-draft/2 study (SPEC.md section 6): the rules
// that decide whether a base and a batch compose, and the composition. Its
// publication is publish.cpp's.
#include "revision.hpp"

#include <algorithm>
#include <map>
#include <set>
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
  need(!batch.metadata.note, "R2",
       "the batch has a note; a revision keeps the base's note, so the batch's would be lost",
       "note");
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

// For each site of the base's support, in its order, the index of the same
// site ID in the batch's: the same sites at the same points, in any order.
std::vector<std::size_t> site_order(const Support& base, const Support& batch) {
  const std::string path = support_path(base.name);
  need(batch.units == base.units, "R3",
       path + " is in " + quoted(base.units) + " in the base and " + quoted(batch.units) +
           " in the batch",
       path);
  std::map<std::int64_t, std::size_t> at;
  for (std::size_t k = 0; k < batch.site_ids.size(); ++k) at.emplace(batch.site_ids[k], k);
  std::vector<std::size_t> order(base.site_ids.size());
  for (std::size_t i = 0; i < base.site_ids.size(); ++i) {
    const std::int64_t id = base.site_ids[i];
    const auto found = at.find(id);
    if (found == at.end()) {
      throw Error("R3", path + ": site ID " + format_i64(id) + " is missing from the batch", path);
    }
    const std::size_t k = found->second;
    if (batch.points[2 * k] != base.points[2 * i] ||
        batch.points[2 * k + 1] != base.points[2 * i + 1]) {
      throw Error("R3", path + ": site ID " + format_i64(id) + " is at another point in the batch",
                  path);
    }
    order[i] = k;
  }
  if (batch.site_ids.size() != base.site_ids.size()) {
    const std::set<std::int64_t> known(base.site_ids.begin(), base.site_ids.end());
    for (const std::int64_t id : batch.site_ids) {
      if (known.count(id) == 1) continue;
      throw Error("R3", path + ": site ID " + format_i64(id) + " of the batch is not in the base",
                  path);
    }
  }
  return order;
}

// The same axis exactly: its kind, units, and every coordinate or label at
// the same position. Axes are never realigned.
void same_axis(const Axis& base, const Axis& batch) {
  const std::string path = axis_path(base.name);
  need(batch.kind == base.kind, "R3",
       path + " is a coordinate axis in one input and a label axis in the other", path);
  need(batch.units == base.units, "R3",
       path + " is in " + quoted(base.units) + " in the base and " + quoted(batch.units) +
           " in the batch",
       path);
  need(batch.coordinates == base.coordinates && batch.labels == base.labels, "R3",
       path + " has other positions in the batch than in the base, or the same in another "
              "order; this draft does not realign axes",
       path);
}

std::string described(const Quantity& q) {
  std::string out = q.association == Association::Node
                        ? "a node quantity on " + quoted(q.support)
                        : std::string(q.axes.empty() ? "a scalar quantity" : "an array quantity");
  if (!q.axes.empty()) out += " with the fixed axes " + quoted(join_names(q.axes));
  return out;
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
       path + " is " + described(base) + " in the base and " + described(batch) + " in the batch",
       path);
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

// Appends the batch's `in`, `rows` rows of `sites` blocks of `block`
// elements each, taking block order[i] at site i: the base's site order.
// An empty `order` appends `in` as it is.
template <class T>
void append_rows(std::vector<T>& out, const std::vector<T>& in, std::size_t rows,
                 const std::vector<std::size_t>& order, std::size_t block) {
  out.reserve(out.size() + in.size());
  if (order.empty() || in.empty()) {
    out.insert(out.end(), in.begin(), in.end());
    return;
  }
  const std::size_t sites = order.size();
  for (std::size_t r = 0; r < rows; ++r) {
    for (const std::size_t k : order) {
      const auto from = in.begin() + static_cast<std::ptrdiff_t>((r * sites + k) * block);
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

  // Until a revision remaps catalogs by instance ID and sites by ID within
  // each instance, a changing support on either side is refused, never
  // composed as a fixed one.
  for (const Study* in : {&base, &batch}) {
    for (const Support& s : in->supports) {
      const std::string path = support_path(s.name);
      const char* side = in == &base ? "base" : "batch";
      need(!s.changing(), "R3",
           path + " is a changing support in the " + side +
               "; this draft does not revise changing supports",
           path);
    }
  }
  same_names(base.supports, batch.supports, support_path, "support");
  same_names(base.axes, batch.axes, axis_path, "axis");
  same_names(base.quantities, batch.quantities, quantity_path, "quantity");
  same_names(base.correspondences, batch.correspondences, correspondence_path, "correspondence");
  std::map<std::string, std::vector<std::size_t>> orders;
  for (const Support& s : base.supports) {
    orders[s.name] = site_order(s, *batch.find_support(s.name));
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
  // kMaxRows: decided before it is built.
  check_row_limits(base, std::uint64_t(base.rows.size()) + std::uint64_t(batch.rows.size()),
                   masked);

  Study next = base;
  next.metadata.revision = revision;
  next.metadata.parent_revision = *base.metadata.revision;
  next.rows.insert(next.rows.end(), batch.rows.begin(), batch.rows.end());
  const std::vector<std::size_t> as_is;
  for (Quantity& q : next.quantities) {
    const Quantity& in = *batch.find_quantity(q.name);
    // The batch's values in the base's site order, each site with its whole
    // block of fixed-axis values, which the two inputs lay out alike; a row
    // quantity as it is. The shapes are within the limits, so the block is
    // exact, and nonzero wherever there are values.
    const std::vector<std::size_t>& order =
        q.association == Association::Node ? orders.at(q.support) : as_is;
    const std::size_t block = static_cast<std::size_t>(shape_of(base, q).trailing(2).values());
    // The reasons move with their values, block by block. The side without
    // a plane is all present: zeros, made only when the other side has one.
    const bool with_reasons = masked.count(q.name) == 1;
    if (with_reasons && q.reasons.empty()) q.reasons.assign(q.values.size(), kPresent);
    append_rows(q.values, in.values, batch.rows.size(), order, block);
    if (!with_reasons) continue;
    if (in.reasons.empty()) {
      q.reasons.resize(q.values.size(), kPresent);
    } else {
      append_rows(q.reasons, in.reasons, batch.rows.size(), order, block);
    }
  }
  validate(next);
  return next;
}

}  // namespace exchange
}  // namespace gamut_core
