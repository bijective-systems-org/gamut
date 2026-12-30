// Matching two studies that describe the same things: the same declarations,
// and the same sites and cells by their IDs in whatever order each lists
// them. A revision and results that arrive later are both composed by it
// (SPEC.md 6). Refusals are R3 and call the second study the batch. Internal.
#ifndef GAMUT_EXCHANGE_ALIGN_HPP
#define GAMUT_EXCHANGE_ALIGN_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "compose.hpp"
#include "study.hpp"

namespace gamut_core {
namespace exchange {

template <class T>
const T* named(const std::vector<T>& items, const std::string& name) {
  for (const T& item : items) {
    if (item.name == name) return &item;
  }
  return nullptr;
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

using SiteIndex = std::vector<std::pair<std::int64_t, std::size_t>>;

// The sites or, with `cells`, the cells of instance `k` of the changing
// support `s`, valid.
Segment instance_part(const Support& s, std::size_t k, bool cells);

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
  // Null when every position is where it was, the usual case.
  Order take;
  std::size_t at(std::size_t i, std::size_t local) const { return take ? (*take)[i] : local; }
  // Each batch row's segment, in the order of the batch's rows.
  std::vector<Group> rows;

  // Keeps `positions`, unless it leaves everything in place: each run of
  // `segments` counts from 0.
  void set(std::vector<std::size_t> positions, const std::vector<Segment>& segments) {
    bool same = true;
    for (const Segment& s : segments) {
      for (std::size_t i = 0; same && i < s.count; ++i) same = positions[s.first + i] == i;
    }
    if (!same) take = std::make_shared<const std::vector<std::size_t>>(std::move(positions));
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

// 'source' names the second file in diagnostics. Pass it into the comparison
// so that reported descriptions, categories and methods keep the producer's words.
// Decides that the batch's support is the base's, and how the batch's
// `batch_rows` rows follow it. `index` is scratch; `group` is the label of the base whose categories
// have the shapes, for a refusal to name, or null.
SupportPlan plan_support(const Support& base, const Support& batch, std::size_t batch_rows,
                         SiteIndex& index, const RowLabel* group, const std::string& source = "the batch");

// The same axis exactly: its kind, units, and every coordinate or label at
// the same position. Axes are never realigned.
void same_axis(const Axis& base, const Axis& batch, const std::string& source = "the batch");

// The same declaration: units, dimensions, element type, input role, relation
// and the rest, and a constant's one value.
// How the batch's bounds of an input can differ: a revision has bounds that
// hold both, and results can have narrower ones than the base.
enum class Bounds { Both, Within };
// What to tell where the row label `base` is a category in both files and
// only one of them says whether it was set or found; `which` is the other.
std::string other_role(const RowLabel& base, const std::string& role, const std::string& which);
void same_quantity(const Quantity& base, const Quantity& batch, Bounds bounds, JoinRemarks* told);

// A row counts once if it has a value, even for a field whose mesh varies.
// Keep only the current windows of the reason codes and row offsets.
class RowPresence {
 public:
  RowPresence(const Study& study, const Quantity& q);
  // With a second quantity of the same shape, also require a value
  // everywhere the second has one.
  bool present(std::size_t row, const Quantity* where = nullptr);

 private:
  std::size_t width_ = 0;
  bool complete_;
  Window<std::uint8_t> codes_;
  std::optional<Window<std::int64_t>> offsets_;
};

// New rows contribute every value. Late results contribute only new
// shapes and the values that fill a gap, in the results file's row order.
struct LateContributions {
  const Study& base;
  std::function<bool(const Quantity&, std::size_t)> fills;
};
void tell_missing_references(const Study& batch, JoinRemarks& told, const LateContributions* late = nullptr);

// What gives numbers their meaning is the same in both files, and what one of them leaves out the
// other leaves out too: nobody but its writer can say that the words of one hold for the numbers of the
// other. Of a frame that is its description and all its parts, of a support the frame that it is in.
void same_frame(const Frame& base, const Frame& batch, const std::string& source = "the batch");
void same_placement(const Support& base, const Support& batch, const std::string& source = "the batch");
// The same frames, each alike.
void same_frames(const std::vector<Frame>& base, const std::vector<Frame>& batch);

// The batch in the terms of the base, before the two are compared: the codes of a label with
// categories mean the base's, by the names of the categories, with those that only the batch
// has after them; codes are stored as the base stores them; and floating-point values of
// which one side has none are of the type of the other's.  Nothing that either says is changed.
void reconcile(Study& base, Study& batch, JoinRemarks* told);
// What two studies say in words, the long names and descriptions, of the objects that both have.  Every
// join and every question to a model compares them here, so that nothing passes that one alone says.
struct Words {
  struct Said {
    std::string path, name, what, first, second;   // of quantity/p, "p", the description
  };
  std::vector<Said> other;           // each says something, and not the same
  std::vector<Said> first, second;   // this one alone says something

  void compare(const Shown& a, const Shown& b, const std::string& path, const std::string& name);
  template <class T>
  void compare(const std::vector<T>& a, const std::vector<T>& b, std::string (*path_of)(const std::string&)) {
    for (const T& item : b) {
      if (const T* mine = named(a, item.name)) compare(mine->shown, item.shown, path_of(item.name), item.name);
    }
  }
};
Words words_of(const Study& a, const Study& b);
// "a, b and 3 more", of `all`.
std::string listed(const std::vector<std::string>& all);
// "only the base says in words what "p" and "q" are", each object once, and what follows from it.
std::string said_by_one(const std::string& who, const std::vector<Words::Said>& said, const std::string& so);
// A text of a study for a message: in quotation marks, on one line and cut when long.
std::string shown_text(const std::string& text);
// Name both declarations, including a method that distinguishes two estimates.
std::string different_relations(const Relation& a, const char* first, const Relation& b, const char* second);

// Whether a quantity along a direction of a frame is likely made with something that it does not name.
bool lacks_reference_values(const Quantity& q);
// Says which quantities that both hold, or those of `only`, neither describes: what their sign, axes
// and reference values are is taken to be the same.
void tell_undescribed(const Study& base, const Study& batch, const std::set<std::string>* only, JoinRemarks& told);
// The same for one label, `other`, in the terms of `base`.
RowLabel in_terms_of(const RowLabel& base, RowLabel other);

// Whether one dictionary is the other or its beginning, so that a code of the
// shorter names the same category in both.
bool same_beginning(const std::vector<std::string>& a, const std::vector<std::string>& b);

// The same label but for its codes, once reconciled: the role, the stored width and the
// dictionary, so each batch code names the category it
// names in the base. Either can have more entries at its end (`longer` says
// whether the batch can).
void same_label(const RowLabel& base, const RowLabel& batch, bool longer, const std::string& source = "the batch");

// The same mesh label: its association, support, stored width and
// dictionary in the same order, or none in both, and at each site or cell
// of `mine`, the base's support, the code the batch gives the same site or
// cell ID; on a changing support within each instance both catalogs hold,
// used or not. The batch's codes are found through `plan`, the support's
// own site or cell map, so the batch may list them in any order. The
// revision keeps the base's codes: a label has no rows to extend, and a
// changing support's gains only its new instances' (append_mesh_codes).
void same_mesh_label(const MeshLabel& base, const MeshLabel& batch, const Support& mine,
                     const Support& theirs, const SupportPlan& plan, const std::string& source = "the batch");

// The same claim: the same supports, in the same direction, and the same
// pairs of site IDs in any order.
void same_correspondence(const Correspondence& base, const Correspondence& batch, const std::string& source = "the batch");

// The batch's `in` as the revision takes it, positions of `block` values
// each: each row's sites or cells in the order `map` gives. A null `map`, a
// row quantity's, and one that moves nothing give `in` as it is.
template <class T>
Array<T> aligned(const Array<T>& in, const PositionMap* map, std::size_t block) {
  if (map == nullptr || !map->take || in.empty()) return in;
  return regrouped(in, map->rows, map->take, block);
}

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_ALIGN_HPP
