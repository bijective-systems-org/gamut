// Changing supports of the gamut/2 coupled study: a catalog of point
// sets, each row selecting one, and quantities on it packed as [sampled
// sites, A1, ..., Ak]. Shapes, supply, row and support selection and every
// structural refusal are decided in the core; the paths that do not handle
// changing supports (correspondences, models, predictions) refuse them,
// however much their IDs or counts look like a fixed support's; revisions
// remap their catalogs by instance ID (revision_tests.cpp). The file layout round-trips them and refuses broken copies,
// edited with plain HDF5 calls. The C interface, last, is checked apart: a
// changing quantity's values leave only with its own rows' segmentation.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <hdf5.h>
#include <hdf5_hl.h>

#include "contract.hpp"
#include "gamut/exchange.h"
#include "publish.hpp"
#include "request.hpp"
#include "revision.hpp"
#include "scratch_dir.hpp"
#include "study.hpp"
#include "types.hpp"
#include "for_reader.hpp"

namespace {

namespace ex = gamut_core::exchange;

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                         \
  do {                                                                      \
    ++g_checks;                                                             \
    if (!(cond)) {                                                          \
      ++g_failures;                                                         \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, \
                   #cond);                                                  \
    }                                                                       \
  } while (0)

using Ids = std::vector<std::int64_t>;
using Positions = std::vector<std::size_t>;
using Codes = std::vector<std::uint8_t>;

const double kNan = std::numeric_limits<double>::quiet_NaN();
// An instance ID above 2^53, kept exact.
const std::int64_t kBig = (std::int64_t(1) << 53) + 1;
const std::uint64_t k24 = std::uint64_t(1) << 24;

const gamut_test::ScratchDir* g_dir = nullptr;

// "ok", the rule of the refusal, or "error" for one without a rule.
template <class F>
std::string outcome(F f) {
  try {
    f();
    return "ok";
  } catch (const gamut_core::Error& e) {
    return e.rule().empty() ? std::string("error") : e.rule();
  }
}

// --- the example ---------------------------------------------------------------
// "mesh": instance 7 with sites 1 and 2, instance kBig with sites 1, 2 and 3
// (the same local IDs, even at the same points, relate nothing), instance 3
// with site 5, which no row selects. Rows 10, 11, 12 select 7, kBig, 7:
// sampled sites [2, 3, 2].
ex::Support mesh(const Ids& selectors = {0, 1, 0}) {
  return ex::changing_support("mesh", "m", {7, kBig, 3}, {0, 2, 5, 6}, {1, 2, 1, 2, 3, 5},
                              {0, 0, 1, 0, 0, 0, 1, 0, 0.5, 1, 2, 2}, selectors);
}

// "probe": another support's instance 7, with sites 1 to 3, and instance 9
// with site 4. Rows select 7, 9, 7: sampled sites [3, 1, 3].
ex::Support probe() {
  return ex::changing_support("probe", "mm", {7, 9}, {0, 3, 4}, {1, 2, 3, 4},
                              {0, 0, 0, 1, 0, 2, 5, 5}, {0, 1, 0});
}

ex::Support fixed(const std::string& name, const Ids& ids, const std::vector<double>& points) {
  ex::Support s;
  s.name = name;
  s.units = "m";
  s.site_ids = ids;
  s.points = points;
  return s;
}

ex::Axis coordinates(const std::string& name, const std::string& units,
                     const std::vector<double>& values) {
  ex::Axis a;
  a.name = name;
  a.units = units;
  a.coordinates = values;
  return a;
}

ex::Axis labels(const std::string& name, const std::vector<std::string>& values) {
  ex::Axis a;
  a.name = name;
  a.kind = ex::AxisKind::Labels;
  a.labels = values;
  return a;
}

ex::Quantity declared(const std::string& name, const std::string& units,
                      const std::string& support, const std::vector<std::string>& axes) {
  ex::Quantity q;
  q.name = name;
  q.units = units;
  q.association = support.empty() ? ex::Association::Row : ex::Association::Node;
  q.support = support;
  q.axes = axes;
  return q;
}

std::vector<double> ramp(std::size_t n) {
  std::vector<double> out;
  for (std::size_t k = 0; k < n; ++k) out.push_back(0.5 + static_cast<double>(k));
  return out;
}

// Supplies `q` through the common path in blocks of `block` values, which
// cross row and site boundaries.
void supply(ex::Study& study, ex::Quantity q, const std::vector<double>& values,
            const Codes& reasons, std::size_t block) {
  ex::QuantitySupply s(study, std::move(q));
  CHECK(s.expected() == values.size());
  for (std::size_t at = 0; at < values.size(); at += block) {
    const std::size_t n = std::min(block, values.size() - at);
    const std::size_t codes = reasons.empty() ? 0 : n;
    s.check_block(static_cast<std::int64_t>(at), n, codes);
    s.append(values.data() + at, n, reasons.empty() ? nullptr : reasons.data() + at);
  }
  s.add_to(study);
}

// Rows 10, 11, 12; "mesh" and "probe" changing, "wall" fixed; t on mesh,
// u on mesh by freq with one missing value, p on probe by freq and the
// singleton "one", w on probe by freq and pair, z on mesh by the empty
// axis "none", h on wall.
ex::Study example() {
  ex::Study s;
  s.rows = {10, 11, 12};
  s.supports = {mesh(), probe(), fixed("wall", {1, 2}, {0, 0, 1, 0})};
  s.axes = {coordinates("freq", "Hz", {1, 2}), labels("one", {"x"}),
            labels("pair", {"a", "b", "c"}), coordinates("none", "s", {})};
  supply(s, declared("t", "K", "mesh", {}), ramp(7), {}, 3);
  std::vector<double> u = ramp(14);
  Codes codes(14, ex::kPresent);
  u[7] = kNan;  // sampled site 3, frequency 1: row 11's second site
  codes[7] = ex::kFailed;
  supply(s, declared("u", "Pa", "mesh", {"freq"}), u, codes, 4);
  supply(s, declared("p", "Pa", "probe", {"freq", "one"}), ramp(14), {}, 5);
  supply(s, declared("w", "Pa", "probe", {"freq", "pair"}), ramp(42), {}, 11);
  supply(s, declared("z", "Pa", "mesh", {"none"}), {}, {}, 1);
  supply(s, declared("h", "m", "wall", {}), ramp(6), {}, 6);
  ex::validate(s);
  return s;
}

bool is(const ex::Dimension& d, ex::DimensionRole role, const std::string& name,
        std::uint64_t extent) {
  return d.role == role && d.name == name && d.extent == extent;
}

std::vector<ex::Dimension> dims_of(const ex::Study& s, const char* name) {
  return ex::shape_of(s, *s.find_quantity(name)).dims;
}

bool same_counts(const ex::ChangingCounts& c, std::uint64_t instances, std::uint64_t sites,
                 std::uint64_t rows, std::uint64_t samples) {
  return c.instances == instances && c.sites == sites && c.rows == rows && c.samples == samples;
}

// --- shapes and supply ------------------------------------------------------------

void test_shapes() {
  const ex::Study s = example();
  using R = ex::DimensionRole;
  std::vector<ex::Dimension> d = dims_of(s, "t");
  CHECK(d.size() == 1 && is(d[0], R::Samples, "mesh", 7));
  d = dims_of(s, "u");
  CHECK(d.size() == 2 && is(d[0], R::Samples, "mesh", 7) && is(d[1], R::Axis, "freq", 2));
  d = dims_of(s, "p");
  CHECK(d.size() == 3 && is(d[0], R::Samples, "probe", 7) && is(d[1], R::Axis, "freq", 2) &&
        is(d[2], R::Axis, "one", 1));
  const ex::QuantityShape z = ex::shape_of(s, *s.find_quantity("z"));
  CHECK(z.dims.size() == 2 && is(z.dims[0], R::Samples, "mesh", 7) &&
        is(z.dims[1], R::Axis, "none", 0));
  CHECK(z.size.values() == 0 && z.size.nonzero() == 7);
  // A fixed support's quantity keeps [row, sites].
  d = dims_of(s, "h");
  CHECK(d.size() == 2 && is(d[0], R::Row, "row", 3) && is(d[1], R::Sites, "wall", 2));

  CHECK(s.find_quantity("u")->values.size() == 14 && s.find_quantity("u")->reasons.size() == 14);
  CHECK(s.find_quantity("w")->values.size() == 42);
  CHECK(same_counts(ex::changing_counts(*s.find_support("mesh")), 3, 6, 3, 7));
  CHECK(same_counts(ex::changing_counts(*s.find_support("probe")), 2, 4, 3, 7));
  CHECK((s.find_support("mesh")->row_offsets == Ids{0, 2, 5, 7}));
  CHECK((s.find_support("probe")->row_offsets == Ids{0, 3, 4, 7}));
  CHECK(s.find_support("mesh")->instance_ids[1] == kBig);
  CHECK(ex::on_changing_support(s, *s.find_quantity("u")));
  CHECK(!ex::on_changing_support(s, *s.find_quantity("h")));

  // One instance selected by every row has a fixed support's IDs and
  // counts, and is still packed: [4], never [2, 2].
  ex::Study one;
  one.rows = {10, 11};
  one.supports = {ex::changing_support("in", "m", {7}, {0, 2}, {1, 2}, {0, 0, 1, 0}, {0, 0})};
  one.quantities = {declared("x", "K", "in", {})};
  one.quantities[0].values = ramp(4);
  CHECK(outcome([&] { ex::validate(one); }) == "ok");
  d = dims_of(one, "x");
  CHECK(d.size() == 1 && is(d[0], R::Samples, "in", 4));
}

void test_supply() {
  const gamut_test::Writing old("3.0");
  ex::Study s = example();
  ex::QuantitySupply u(s, declared("u2", "Pa", "mesh", {"freq"}));
  CHECK(u.expected() == 14);
  CHECK(outcome([&] { u.check_whole(13, 0); }) == "X5");
  CHECK(outcome([&] { u.check_block(0, 15, 0); }) == "X5");
  CHECK(outcome([&] { u.check_whole(14, 14); }) == "ok");
  // Every node field of a support shares its segmentation, whatever its axes.
  ex::QuantitySupply w(s, declared("w2", "Pa", "mesh", {"pair", "freq"}));
  CHECK(w.expected() == 7 * 3 * 2);
  ex::QuantitySupply e(s, declared("e2", "Pa", "mesh", {"none", "freq"}));
  CHECK(e.expected() == 0);
  CHECK(outcome([&] { e.add_to(s); }) == "ok");
  CHECK(outcome([&] { ex::validate(s); }) == "ok");

  // Rows no longer matching the selectors: refused, never re-shaped.
  ex::Study more = example();
  more.rows.edit().push_back(13);
  CHECK(outcome([&] { ex::validate(more); }) == "X13");
  CHECK(outcome([&] {
          const ex::QuantitySupply v(more, declared("v", "K", "mesh", {}));
          static_cast<void>(v);
        }) == "error");
  CHECK(outcome([&] { ex::check_row_limits(more, 4); }) == "error");
}

// --- selection ---------------------------------------------------------------------

void test_select_support() {
  const ex::Study s = example();
  const ex::Support& m = *s.find_support("mesh");
  ex::SupportSelection a = ex::select_support(s, "mesh", {12, 10});
  CHECK((a.rows == Positions{2, 0}));
  CHECK((a.instances == Positions{0, 0}));
  CHECK((a.instance_ids == Ids{7, 7}));
  CHECK((a.row_offsets == Ids{0, 2, 4}));

  a = ex::select_support(s, "mesh", {11});
  CHECK((a.instance_ids == Ids{kBig}));
  CHECK((a.row_offsets == Ids{0, 3}));
  const ex::Segment sites = ex::instance_sites(m, a.instances[0]);
  CHECK(sites.first == 2 && sites.count == 3);
  const Ids local(m.site_ids.begin() + 2, m.site_ids.begin() + 5);
  CHECK((local == Ids{1, 2, 3}));
  CHECK(m.points[2 * 4] == 0.5 && m.points[2 * 4 + 1] == 1);

  a = ex::select_support(s, "mesh", {});
  CHECK(a.rows.empty() && a.instance_ids.empty() && (a.row_offsets == Ids{0}));

  // No row selects mesh's instance 3, which stays in the catalog.
  a = ex::select_support(s, "mesh", {10, 11, 12});
  CHECK((a.instances == Positions{0, 1, 0}));
  CHECK((m.row_offsets == a.row_offsets));
  CHECK(ex::instance_sites(m, 2).count == 1);

  // probe's instance 7 is not mesh's: another support, other sites.
  const ex::Support& p = *s.find_support("probe");
  ex::SupportSelection b = ex::select_support(s, "probe", {11, 10, 12});
  CHECK((b.instance_ids == Ids{9, 7, 7}));
  CHECK((b.row_offsets == Ids{0, 1, 4, 7}));
  CHECK(ex::instance_sites(p, 0).count == 3 && ex::instance_sites(m, 0).count == 2);

  CHECK(outcome([&] { ex::select_support(s, "wall", {10}); }) == "error");
  CHECK(outcome([&] { ex::select_support(s, "none", {10}); }) == "error");
  CHECK(outcome([&] { ex::select_support(s, "mesh", {10, 10}); }) == "error");
  CHECK(outcome([&] { ex::select_support(s, "mesh", {13}); }) == "error");
  CHECK(outcome([&] { ex::instance_sites(m, 3); }) == "error");
  const auto outside = std::numeric_limits<std::size_t>::max();
  CHECK(outcome([&] { ex::instance_sites(m, outside); }) == "error");
}

// The source positions a block covers, in its order.
Positions covered(const ex::Block& b, std::size_t* runs = nullptr) {
  Positions out;
  std::size_t n_runs = 0;
  b.each_run([&](std::size_t from, std::size_t n) {
    ++n_runs;
    for (std::size_t k = 0; k < n; ++k) out.push_back(from + k);
  });
  if (runs != nullptr) *runs = n_runs;
  return out;
}

using Spans = std::vector<std::pair<std::uint64_t, std::uint64_t>>;  // start, count

void reference_axes(std::uint64_t at, std::size_t d, const std::vector<std::uint64_t>& extents,
                    const Spans& spans, Positions& out) {
  if (d == extents.size()) {
    out.push_back(static_cast<std::size_t>(at));
    return;
  }
  for (std::uint64_t c = spans[d].first; c < spans[d].first + spans[d].second; ++c) {
    reference_axes(at * extents[d] + c, d + 1, extents, spans, out);
  }
}

// What a block of the segments `rows` covers, written out position by
// position: each sampled site of each row, then each fixed axis in C order.
Positions reference(const std::vector<ex::Segment>& rows,
                    const std::vector<std::uint64_t>& extents, const Spans& spans) {
  Positions out;
  for (const ex::Segment& g : rows) {
    for (std::uint64_t i = g.first; i < g.first + g.count; ++i) {
      reference_axes(i, 0, extents, spans, out);
    }
  }
  return out;
}

std::vector<std::uint64_t> extents_of(const ex::Block& b) {
  std::vector<std::uint64_t> out;
  for (const ex::Dimension& d : b.shape.dims) out.push_back(d.extent);
  return out;
}

void test_blocks() {
  const ex::Study s = example();
  const ex::Quantity& t = *s.find_quantity("t");
  const ex::Quantity& u = *s.find_quantity("u");
  const ex::Quantity& p = *s.find_quantity("p");
  const ex::Quantity& w = *s.find_quantity("w");
  const ex::Quantity& z = *s.find_quantity("z");
  using U = std::vector<std::uint64_t>;

  // Reordered rows, each with its whole segment: one run per row.
  std::size_t runs = 0;
  ex::Block b = ex::select_block(s, u, {12, 11}, {});
  CHECK(b.packed && b.whole_tail && b.shape.dims[0].role == ex::DimensionRole::Samples);
  CHECK((extents_of(b) == U{5, 2}));
  const Positions both = covered(b, &runs);
  CHECK(both == reference({{5, 2}, {2, 3}}, {2}, {{0, 2}}));
  CHECK(runs == 2);
  std::size_t missing = 0;
  for (const std::size_t k : both) {
    if (u.reasons[k] != ex::kPresent) ++missing;
  }
  CHECK(missing == 1);
  // The block's segments are the support selection's offsets, and every
  // field of the support has them.
  const ex::SupportSelection sel = ex::select_support(s, "mesh", {12, 11});
  Ids offsets{0};
  for (const ex::Segment& g : b.segments) {
    offsets.push_back(offsets.back() + static_cast<std::int64_t>(g.count));
  }
  CHECK(offsets == sel.row_offsets && b.instance_ids == sel.instance_ids);
  CHECK(ex::select_block(s, t, {12, 11}, {}).shape.dims[0].extent == 5);

  // A singleton row and a span of the frequencies.
  b = ex::select_block(s, u, {11}, {{"freq", 1, 1}});
  CHECK((extents_of(b) == U{3, 1}) && !b.whole_tail);
  CHECK((covered(b) == Positions{5, 7, 9}));

  // No rows: an empty block keeping the trailing shape.
  b = ex::select_block(s, u, {}, {});
  CHECK((extents_of(b) == U{0, 2}) && b.shape.size.values() == 0 && covered(b).empty());

  b = ex::select_block(s, u, {10, 11, 12}, {});
  CHECK(covered(b) == reference({{0, 7}}, {2}, {{0, 2}}));

  // A singleton fixed axis, taken whole, beside a spanned one.
  b = ex::select_block(s, p, {12, 10}, {{"freq", 1, 1}});
  CHECK((extents_of(b) == U{6, 1, 1}));
  CHECK(covered(b) == reference({{4, 3}, {0, 3}}, {2, 1}, {{1, 1}, {0, 1}}));
  b = ex::select_block(s, p, {11}, {{"one", 0, 0}});
  CHECK((extents_of(b) == U{1, 2, 0}) && covered(b).empty());

  // The last axis spanned within two axes: runs per site and frequency.
  b = ex::select_block(s, w, {11, 10}, {{"pair", 1, 2}});
  CHECK((extents_of(b) == U{4, 2, 2}));
  CHECK(covered(b, &runs) == reference({{3, 1}, {0, 3}}, {2, 3}, {{0, 2}, {1, 2}}));
  CHECK(runs == 8);
  b = ex::select_block(s, w, {12}, {{"freq", 1, 1}, {"pair", 0, 3}});
  CHECK(b.whole_tail == false);
  CHECK(covered(b) == reference({{4, 3}}, {2, 3}, {{1, 1}, {0, 3}}));
  b = ex::select_block(s, w, {10}, {{"freq", 0, 0}});
  CHECK((extents_of(b) == U{3, 0, 3}) && covered(b).empty());
  b = ex::select_block(s, z, {10, 11}, {});
  CHECK((extents_of(b) == U{5, 0}) && covered(b).empty());

  // A site segment is never split, and rows are chosen by ID only.
  CHECK(outcome([&] { ex::select_block(s, u, {10}, {{"mesh", 0, 1}}); }) == "error");
  CHECK(outcome([&] { ex::select_block(s, u, {10}, {{"mesh", 0, 2}}); }) == "error");
  CHECK(outcome([&] { ex::select_block(s, u, {10}, {{"row", 0, 1}}); }) == "error");
  CHECK(outcome([&] { ex::select_block(s, u, {10, 10}, {}); }) == "error");
  CHECK(outcome([&] { ex::select_block(s, u, {13}, {}); }) == "error");
  CHECK(outcome([&] { ex::select_block(s, u, {10}, {{"freq", 0, 3}}); }) == "error");

  // A fixed support's block is as before.
  b = ex::select_block(s, *s.find_quantity("h"), {11}, {});
  CHECK(!b.packed && (extents_of(b) == U{1, 2}) && (covered(b) == Positions{2, 3}));
}

// --- structure ----------------------------------------------------------------------

std::string decided(const ex::Support& s, std::size_t rows = 3) {
  return outcome([&] {
    ex::check_support(s);
    ex::check_support_rows(s, rows);
  });
}

void test_structure() {
  const ex::Support good = mesh();
  CHECK(decided(good) == "ok");
  const auto with = [&](void (*edit)(ex::Support&)) {
    ex::Support s = good;
    edit(s);
    return decided(s);
  };
  // Geometry.
  CHECK(with([](ex::Support& s) { s.geometry = {0, 2, 6}; }) == "X13");
  CHECK(with([](ex::Support& s) { s.geometry = {1, 2, 5, 6}; }) == "X13");
  CHECK(with([](ex::Support& s) { s.geometry = {0, 2, 2, 6}; }) == "X13");
  CHECK(with([](ex::Support& s) { s.geometry = {0, 5, 2, 6}; }) == "X13");
  CHECK(with([](ex::Support& s) { s.geometry = {0, 7, 8, 6}; }) == "X13");
  CHECK(with([](ex::Support& s) { s.geometry = {0, 1, 2, 5}; }) == "X13");
  CHECK(with([](ex::Support& s) { s.geometry = {0, -1, 5, 6}; }) == "X13");
  CHECK(with([](ex::Support& s) { s.geometry.edit().clear(); }) == "X13");
  // Selectors.
  CHECK(with([](ex::Support& s) { s.selectors = {0, -1, 0}; }) == "X13");
  CHECK(with([](ex::Support& s) { s.selectors = {0, 3, 0}; }) == "X13");
  CHECK(with([](ex::Support& s) { s.selectors = {0, kBig, 0}; }) == "X13");
  CHECK(with([](ex::Support& s) { s.selectors = {0, 1}; }) == "X13");
  // Row offsets, every entry.
  CHECK(with([](ex::Support& s) { s.row_offsets = {0, 2, 5}; }) == "X13");
  CHECK(with([](ex::Support& s) { s.row_offsets = {1, 3, 6, 8}; }) == "X13");
  CHECK(with([](ex::Support& s) { s.row_offsets = {0, 2, 4, 7}; }) == "X13");
  CHECK(with([](ex::Support& s) { s.row_offsets = {0, 2, 5, 8}; }) == "X13");
  CHECK(with([](ex::Support& s) { s.row_offsets = {0, -1, 5, 7}; }) == "X13");
  CHECK(with([](ex::Support& s) { s.row_offsets.edit().clear(); }) == "X13");
  // IDs: instances unique, sites unique within each instance only.
  CHECK(with([](ex::Support& s) { s.instance_ids = {-1, kBig, 3}; }) == "X7");
  CHECK(with([](ex::Support& s) { s.instance_ids = {7, 7, 3}; }) == "X7");
  CHECK(with([](ex::Support& s) { s.site_ids = {1, 1, 1, 2, 3, 5}; }) == "X7");
  CHECK(with([](ex::Support& s) { s.site_ids = {1, 2, 1, 3, 3, 5}; }) == "X7");
  CHECK(with([](ex::Support& s) { s.site_ids = {1, 2, 1, 2, 3, -5}; }) == "X7");
  // Points, and a fixed support holding changing parts.
  CHECK(with([](ex::Support& s) { s.points.edit().pop_back(); }) == "X5");
  CHECK(with([](ex::Support& s) { s.points.edit()[3] = kNan; }) == "X8");
  CHECK(with([](ex::Support& s) { s.kind = ex::SupportKind::Fixed; }) == "X2");
  CHECK(decided(good, 2) == "X13");
  ex::Support plain = fixed("wall", {1, 2}, {0, 0, 1, 0});
  plain.selectors = {0};
  CHECK(decided(plain) == "X2");

  // Built from the catalog and selectors: refused before indexing.
  CHECK(outcome([] { mesh({0, 3, 0}); }) == "X13");
  CHECK(outcome([] { mesh({0, -1}); }) == "X13");
  CHECK(outcome([] { ex::changing_support("e", "m", {}, {0}, {}, {}, {0}); }) == "X13");
  CHECK(outcome([] {
          ex::changing_support("e", "m", {7}, {0, 1, 2}, {1, 2}, {0, 0, 1, 0}, {0});
        }) == "X13");
  CHECK(outcome([] { ex::derive_row_offsets({0, 2}, {0, 1}, "support/e"); }) == "X13");
  CHECK((ex::derive_row_offsets({0, 2, 5}, {1, 1, 0}, "support/e") == Ids{0, 3, 6, 8}));

  // Two instances of equal size: swapping the selections keeps every
  // offset and changes which instance, and so which sites, each row has.
  const std::vector<double> points = {0, 0, 1, 0, 5, 5, 6, 5};
  const ex::Support a = ex::changing_support("pair", "m", {7, 8}, {0, 2, 4}, {1, 2, 1, 2},
                                             points, {0, 1, 0});
  const ex::Support b = ex::changing_support("pair", "m", {7, 8}, {0, 2, 4}, {1, 2, 1, 2},
                                             points, {1, 0, 1});
  CHECK(a.row_offsets == b.row_offsets && a.selectors != b.selectors);
  ex::Study sa;
  sa.rows = {10, 11, 12};
  sa.supports = {a};
  ex::Study sb = sa;
  sb.supports = {b};
  CHECK((ex::select_support(sa, "pair", {10}).instance_ids == Ids{7}));
  CHECK((ex::select_support(sb, "pair", {10}).instance_ids == Ids{8}));
  // Renumbering the catalog keeps every offset too, and is another study.
  ex::Study sc = sa;
  sc.supports[0].instance_ids = {8, 7};
  CHECK(outcome([&] { ex::validate(sc); }) == "ok");
  CHECK((ex::select_support(sc, "pair", {10}).instance_ids == Ids{8}));

  // Empty catalog only without rows; unselected instances without rows.
  const ex::Support empty = ex::changing_support("e", "m", {}, {0}, {}, {}, {});
  CHECK((empty.row_offsets == Ids{0}) && same_counts(ex::changing_counts(empty), 0, 0, 0, 0));
  CHECK(decided(empty, 0) == "ok" && decided(empty, 1) == "X13");
  CHECK(same_counts(ex::changing_counts(mesh({})), 3, 6, 0, 0));
}

// No rows: "e" with an empty catalog, "mesh" with one no row selects; q on
// e by freq and one, r on mesh by freq.
ex::Study zero_rows() {
  ex::Study s;
  s.supports = {ex::changing_support("e", "m", {}, {0}, {}, {}, {}), mesh({})};
  s.axes = {coordinates("freq", "Hz", {1, 2}), labels("one", {"x"})};
  supply(s, declared("q", "Pa", "e", {"freq", "one"}), {}, {}, 1);
  supply(s, declared("r", "Pa", "mesh", {"freq"}), {}, {}, 1);
  return s;
}

void test_zero_rows() {
  const ex::Study s = zero_rows();
  CHECK(outcome([&] { ex::validate(s); }) == "ok");
  const ex::QuantityShape q = ex::shape_of(s, *s.find_quantity("q"));
  CHECK(q.dims.size() == 3 && q.dims[0].extent == 0 && q.size.values() == 0 &&
        q.size.nonzero() == 2);
  const ex::Block b = ex::select_block(s, *s.find_quantity("q"), {}, {{"freq", 1, 1}});
  CHECK(b.shape.dims.size() == 3 && b.shape.dims[0].extent == 0 && b.shape.dims[1].extent == 1 &&
        b.shape.dims[2].extent == 1 && covered(b).empty());
  CHECK((ex::select_support(s, "e", {}).row_offsets == Ids{0}));
  CHECK((ex::select_support(s, "mesh", {}).row_offsets == Ids{0}));
}

// --- counts and bytes ------------------------------------------------------------

std::string counts(std::uint64_t instances, std::uint64_t sites, std::uint64_t rows,
                   std::uint64_t samples) {
  return outcome(
      [&] {
        const ex::ChangingCounts c{instances, sites, rows, samples};
        ex::check_changing_counts(c, "support/c");
        ex::check_unmarked_counts(c, "support/c");
      });
}

void test_counts() {
  const gamut_test::Writing old("3.0");
  CHECK(counts(3, 6, 3, 7) == "ok");
  CHECK(counts(0, 0, 0, 0) == "ok");
  CHECK(counts(k24, k24, 0, 0) == "ok");
  CHECK(counts(k24 + 1, k24 + 1, 0, 0) == "X11");
  CHECK(counts(1, k24 + 1, 0, 0) == "X11");
  CHECK(counts(4, 3, 0, 0) == "X13");
  CHECK(counts(1, 1, ex::kMaxRows + 1, ex::kMaxRows + 1) == "X11");
  CHECK(counts(1, k24, 16, ex::kMaxValues + 1) == "X13");
  CHECK(counts(1, k24, 16, ex::kMaxValues) == "ok");
  CHECK(counts(0, 0, 1, 1) == "X13");
  CHECK(counts(1, 2, 0, 1) == "X13");
  CHECK(counts(2, 4, 3, 2) == "X13");
  CHECK(counts(2, 4, 3, 10) == "X13");
  CHECK(counts(2, 4, 3, 9) == "ok");

  const ex::Study s = example();
  CHECK(outcome([&] { ex::check_bytes_with(s, {1, 1, 3, 3}, "support/c"); }) == "ok");
  CHECK(outcome([&] { ex::check_bytes_with(s, {1, 1, 2, 2}, "support/c"); }) == "X13");
  CHECK(outcome([&] { ex::check_bytes_with(s, {1, 1, 4, 3}, "support/c"); }) == "X13");

  // Prospective rows need every changing support's prospective counts.
  CHECK(outcome([&] { ex::check_row_limits(s, 3); }) == "ok");
  CHECK(outcome([&] { ex::check_row_limits(s, 8); }) == "error");
  const std::set<std::string> masked = {"u"};
  ex::ChangingPlan plan = {{"mesh", {1, k24, 8, 1 << 20}}};
  CHECK(outcome([&] { ex::check_row_limits(s, 8, masked, plan); }) == "error");
  plan["probe"] = {1, 1, 8, 8};
  CHECK(outcome([&] { ex::check_row_limits(s, 8, masked, plan); }) == "ok");
  CHECK(outcome([&] { ex::check_row_limits(s, 9, masked, plan); }) == "error");
  // u, masked, by freq: 2^28 values of 9 bytes pass the byte limit; 2^29
  // values pass the value limit.
  plan["mesh"] = {1, k24, 8, std::uint64_t(1) << 27};
  CHECK(outcome([&] { ex::check_row_limits(s, 8, masked, plan); }) == "X11");
  plan["mesh"] = {1, k24, 16, std::uint64_t(1) << 28};
  plan["probe"] = {1, 1, 16, 16};
  CHECK(outcome([&] { ex::check_row_limits(s, 16, masked, plan); }) == "X11");
  ex::ChangingPlan bad = {{"wall", {1, 1, 3, 3}}};
  CHECK(outcome([&] { ex::check_row_limits(s, 3, masked, bad); }) == "error");
  bad = {{"mesh", {4, 3, 3, 3}}};
  CHECK(outcome([&] { ex::check_row_limits(s, 3, masked, bad); }) == "X13");

  // The byte count holds every int64 vector of each changing support: 8 per
  // row ID, and per support 8 per instance ID, 8 per geometry offset, 24
  // per site, 8 per selector and 8 per row offset. Three supports at 2^24
  // instances and sites, rows of one site each: 56 R + 120 x 2^24 + 48.
  ex::Study three;
  three.rows = {10, 11, 12};
  for (const char* name : {"a", "b", "c"}) {
    ex::Support m = mesh();
    m.name = name;
    three.supports.push_back(m);
  }
  const std::uint64_t fits = (ex::kMaxTotalBytes - 120 * k24 - 48) / 56;
  const auto at = [&](std::uint64_t rows) {
    ex::ChangingPlan p;
    for (const char* name : {"a", "b", "c"}) p[name] = {k24, k24, rows, rows};
    return outcome([&] { ex::check_row_limits(three, rows, {}, p); });
  };
  CHECK(at(fits) == "ok");
  CHECK(at(fits + 1) == "X11");

  // The same three prospective catalogs on lines instead of planes.
  // Four bytes per component would overestimate the number of sites
  // that fit, and charging all sites as 2D would reject the last row.
  for (auto& support : three.supports) {
    support.dimensions = 1;
    support.points.edit().resize(support.site_ids.size());
  }
  CHECK(at(fits) == "error");  // a 2D plan cannot replace a 1D support
  const auto lines = [&](std::uint64_t rows) {
    ex::ChangingPlan p;
    for (const char* name : {"a", "b", "c"}) p[name] = {k24, k24, rows, rows, 1};
    return outcome([&] { ex::check_row_limits(three, rows, {}, p); });
  };
  const std::uint64_t last = (ex::kMaxTotalBytes - 96 * k24 - 48) / 56;
  CHECK(lines(last) == "ok");
  CHECK(lines(last + 1) == "X11");
}

// --- paths that hold fixed supports only ----------------------------------------

// The binding of an operation taking x and giving y.
ex::Binding map_binding() { return {"test.map/1", {"x"}, {{"y", "y"}}}; }

// A contract of two fixed supports, "in" (sites 1 and 2) and "out" (site
// 3), and one operation taking x on in and giving y on out.
ex::Contract fixed_contract() {
  ex::Contract c;
  ex::Study& layout = c.layout;
  layout.metadata.file_id = "model";
  layout.metadata.revision = 1;
  layout.supports = {fixed("in", {1, 2}, {0, 0, 1, 0}), fixed("out", {3}, {9, 9})};
  layout.quantities = {declared("x", "K", "in", {}), declared("y", "K", "out", {})};
  ex::Operation op;
  static_cast<ex::Binding&>(op) = map_binding();
  c.operations = {{"map", op}};
  return c;
}

// The outcome of requesting row 10 of `query` from the fixed contract.
std::string requested(const ex::Study& query) {
  return outcome([&] { ex::Request(fixed_contract(), query, {10}, "result", 1); });
}

// A query of row 10 holding x on "in", fixed or, with the same site IDs,
// points and value count, changing.
ex::Study query(bool changing) {
  ex::Study q;
  q.metadata.file_id = "query";
  q.metadata.revision = 1;
  q.rows = {10};
  q.supports = {changing ? ex::changing_support("in", "m", {7}, {0, 2}, {1, 2}, {0, 0, 1, 0}, {0})
                         : fixed("in", {1, 2}, {0, 0, 1, 0})};
  q.quantities = {declared("x", "K", "in", {})};
  q.quantities[0].values = std::vector<double>{1, 2};
  return q;
}

void test_fixed_only() {
  const ex::Study s = example();
  // Correspondences: equal IDs never relate a changing support's sites.
  ex::Correspondence c;
  c.name = "same";
  c.from = "wall";
  c.to = "mesh";
  c.from_sites = {1, 2};
  c.to_sites = {1, 2};
  CHECK(outcome([&] { ex::check_correspondence(s, c); }) == "X3");
  ex::Study with = s;
  with.correspondences = {c};
  CHECK(outcome([&] { ex::validate(with); }) == "X3");
  c.from = "mesh";
  c.to = "probe";
  CHECK(outcome([&] { ex::check_correspondence(s, c); }) == "X3");

  // Contracts and their requests: the same site IDs and points in a
  // catalog are not a fixed support.
  CHECK(outcome([&] { ex::validate_contract(fixed_contract()); }) == "ok");
  ex::Contract changed = fixed_contract();
  changed.layout.supports[0] =
      ex::changing_support("in", "m", {7}, {0, 2}, {1, 2}, {0, 0, 1, 0}, {});
  CHECK(outcome([&] { ex::validate_contract(changed); }) == "M6");
  CHECK(requested(query(false)) == "ok");
  CHECK(requested(query(true)) == "P2");

  // Revisions remap two compatible catalogs by instance ID: the same catalog
  // twice is the base's, its selections taken by both inputs' rows. A
  // support in one input only is still refused.
  ex::Study base = example();
  base.metadata.file_id = "study";
  base.metadata.revision = 1;
  ex::Study batch = example();
  batch.rows = {20, 21, 22};
  CHECK(outcome([&] { ex::validate(batch); }) == "ok");
  ex::Study revised;
  CHECK(outcome([&] { revised = ex::compose_revision(base, batch, 2); }) == "ok");
  const ex::Support* revised_mesh = revised.find_support("mesh");
  CHECK(revised_mesh != nullptr && revised_mesh->changing());
  if (revised_mesh != nullptr) {
    CHECK(revised_mesh->instance_ids == base.find_support("mesh")->instance_ids);
    CHECK((revised_mesh->selectors == Ids{0, 1, 0, 0, 1, 0}));
    CHECK((revised_mesh->row_offsets == Ids{0, 2, 5, 7, 9, 12, 14}));
  }
  ex::Study plain_base;
  plain_base.metadata = base.metadata;
  plain_base.rows = {10};
  plain_base.supports = {fixed("wall", {1, 2}, {0, 0, 1, 0})};
  ex::Study plain_batch = plain_base;
  plain_batch.metadata = ex::Metadata();
  plain_batch.rows = {20};
  CHECK(outcome([&] { ex::compose_revision(plain_base, plain_batch, 2); }) == "ok");
  plain_batch.supports.push_back(mesh({0}));
  CHECK(outcome([&] { ex::validate(plain_batch); }) == "ok");
  CHECK(outcome([&] { ex::compose_revision(plain_base, plain_batch, 2); }) == "R3");

  // Descriptions of fixed supports refuse a changing one.
  CHECK(outcome([&] { ex::check_fixed(*s.find_support("mesh"), "it"); }) == "error");
  CHECK(outcome([&] { ex::check_fixed(*s.find_support("wall"), "it"); }) == "ok");
  CHECK(outcome([&] { ex::check_fixed(s, *s.find_quantity("u"), "it"); }) == "error");
  CHECK(outcome([&] { ex::check_fixed(s, *s.find_quantity("h"), "it"); }) == "ok");
  // A changing quantity is read against its own support only.
  CHECK(outcome([&] { ex::check_changing(s, *s.find_quantity("u"), "mesh"); }) == "ok");
  CHECK(outcome([&] { ex::check_changing(s, *s.find_quantity("t"), "probe"); }) == "error");
  CHECK(outcome([&] { ex::check_changing(s, *s.find_quantity("h"), "wall"); }) == "error");
  CHECK(outcome([&] { ex::check_changing(s, *s.find_quantity("u"), ""); }) == "error");
}

// --- the file layout -------------------------------------------------------------

std::string published(const ex::Study& s, const std::string& name) {
  const std::string path = g_dir->file(name);
  CHECK(outcome([&] { ex::publish_study(s, path, nullptr, 0); }) == "ok");
  return path;
}

std::string read_outcome(const std::string& path) {
  return outcome([&] { ex::read_study(path); });
}

// A copy of `source` at `name`, changed by `edit` on the copy open to write.
std::string broken(const std::string& source, const std::string& name,
                   const std::function<bool(hid_t)>& edit) {
  const std::string path = g_dir->file(name);
  std::filesystem::copy_file(source, path, std::filesystem::copy_options::overwrite_existing);
  const hid_t f = H5Fopen(path.c_str(), H5F_ACC_RDWR, H5P_DEFAULT);
  bool ok = f >= 0 && edit(f);
  if (f >= 0) ok = H5Fclose(f) >= 0 && ok;
  CHECK(ok);
  return path;
}

// A scalar UTF-8 string attribute, replacing any of that name.
bool text_attr(hid_t f, const char* object, const char* name, const std::string& value) {
  const hid_t obj = H5Oopen(f, object, H5P_DEFAULT);
  if (obj < 0) return false;
  if (H5Aexists(obj, name) > 0) H5Adelete(obj, name);
  const hid_t type = H5Tcopy(H5T_C_S1);
  H5Tset_size(type, value.size());
  H5Tset_strpad(type, H5T_STR_NULLPAD);
  H5Tset_cset(type, H5T_CSET_UTF8);
  const hid_t space = H5Screate(H5S_SCALAR);
  const hid_t attr = H5Acreate2(obj, name, type, space, H5P_DEFAULT, H5P_DEFAULT);
  const bool ok = attr >= 0 && H5Awrite(attr, type, value.data()) >= 0;
  if (attr >= 0) H5Aclose(attr);
  H5Sclose(space);
  H5Tclose(type);
  H5Oclose(obj);
  return ok;
}

std::string text_of(hid_t f, const char* object, const char* name) {
  const hid_t a = H5Aopen_by_name(f, object, name, H5P_DEFAULT, H5P_DEFAULT);
  const hid_t type = a >= 0 ? H5Aget_type(a) : -1;
  std::string out(type >= 0 ? H5Tget_size(type) : 0, '\0');
  const bool ok = type >= 0 && H5Aread(a, type, &out[0]) >= 0;
  if (type >= 0) H5Tclose(type);
  if (a >= 0) H5Aclose(a);
  return ok ? out.substr(0, out.find('\0')) : std::string("(unreadable)");
}

// Writes `value` at position `at` of a one-dimensional int64 dataset.
bool poke(hid_t f, const char* name, hsize_t at, std::int64_t value) {
  const hid_t d = H5Dopen2(f, name, H5P_DEFAULT);
  if (d < 0) return false;
  const hid_t space = H5Dget_space(d);
  const hsize_t one = 1;
  const hid_t memspace = H5Screate_simple(1, &one, nullptr);
  const bool ok = H5Sselect_hyperslab(space, H5S_SELECT_SET, &at, nullptr, &one, nullptr) >= 0 &&
                  H5Dwrite(d, H5T_NATIVE_INT64, memspace, space, H5P_DEFAULT, &value) >= 0;
  H5Sclose(memspace);
  H5Sclose(space);
  H5Dclose(d);
  return ok;
}

// Moves axis `axis` of `dataset` from the dimension scale `from` to `to`.
bool reattach(hid_t f, const char* dataset, const char* from, const char* to, unsigned axis) {
  const hid_t d = H5Dopen2(f, dataset, H5P_DEFAULT);
  const hid_t a = H5Dopen2(f, from, H5P_DEFAULT);
  const hid_t b = H5Dopen2(f, to, H5P_DEFAULT);
  const bool ok = d >= 0 && a >= 0 && b >= 0 && H5DSdetach_scale(d, a, axis) >= 0 &&
                  H5DSattach_scale(d, b, axis) >= 0;
  if (b >= 0) H5Dclose(b);
  if (a >= 0) H5Dclose(a);
  if (d >= 0) H5Dclose(d);
  return ok;
}

hsize_t length_of(hid_t f, const char* name) {
  const hid_t d = H5Dopen2(f, name, H5P_DEFAULT);
  const hid_t space = d >= 0 ? H5Dget_space(d) : -1;
  hsize_t n = 0;
  const bool ok = space >= 0 && H5Sget_simple_extent_ndims(space) == 1 &&
                  H5Sget_simple_extent_dims(space, &n, nullptr) == 1;
  if (space >= 0) H5Sclose(space);
  if (d >= 0) H5Dclose(d);
  return ok ? n : hsize_t(-1);
}

void test_file_roundtrip() {
  const ex::Study s = example();
  const std::string path = published(s, "changing.nc");
  ex::Study back;
  CHECK(outcome([&] { back = ex::read_study(path); }) == "ok");
  const ex::Support* m = back.find_support("mesh");
  CHECK(m != nullptr && m->changing());
  if (m == nullptr) return;
  CHECK((m->instance_ids == Ids{7, kBig, 3}) && (m->geometry == Ids{0, 2, 5, 6}));
  CHECK((m->site_ids == Ids{1, 2, 1, 2, 3, 5}) && (m->selectors == Ids{0, 1, 0}));
  CHECK((m->row_offsets == Ids{0, 2, 5, 7}) && m->units == "m");
  CHECK(ex::same_bits(m->points, s.find_support("mesh")->points));
  const ex::Support* wall = back.find_support("wall");
  CHECK(wall != nullptr && !wall->changing());
  using R = ex::DimensionRole;
  const std::vector<ex::Dimension> w = dims_of(back, "w");
  CHECK(w.size() == 3 && is(w[0], R::Samples, "probe", 7) && is(w[1], R::Axis, "freq", 2) &&
        is(w[2], R::Axis, "pair", 3));
  CHECK(back.find_quantity("u") != nullptr);
  if (!back.find_quantity("u")) return;
  const ex::Quantity& u = *back.find_quantity("u");
  const std::vector<double>& u_values = ex::float64_values(u, "the test");
  CHECK(u.reasons == s.find_quantity("u")->reasons && std::isnan(u_values[7]) &&
        u_values[6] == 6.5);
  CHECK(back.find_quantity("z")->values.empty() && dims_of(back, "z")[1].extent == 0);
  CHECK(dims_of(back, "h")[0].role == R::Row);
  CHECK((ex::select_support(back, "mesh", {12, 11}).row_offsets == Ids{0, 2, 5}));

  // Each support's own dimensions; one row boundary for both; none for the
  // fixed support.
  const hid_t f = H5Fopen(path.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT);
  CHECK(f >= 0);
  if (f >= 0) {
    CHECK(length_of(f, "/mesh") == 3 && length_of(f, "/gamut_sites_mesh") == 6);
    CHECK(length_of(f, "/gamut_boundary_mesh") == 4 && length_of(f, "/gamut_row_boundary") == 4);
    CHECK(length_of(f, "/gamut_samples_mesh") == 7 && length_of(f, "/gamut_samples_probe") == 7);
    CHECK(text_of(f, "/mesh", "gamut_kind") == "changing");
    CHECK(text_of(f, "/gamut_selector_probe", "gamut_kind") == "selector");
    CHECK(text_of(f, "/u", "gamut_kind") == "node");
    CHECK(text_of(f, "/u", "gamut_support") == "mesh");
    CHECK(H5Lexists(f, "/gamut_ids_wall", H5P_DEFAULT) == 0);
    CHECK(text_of(f, "/", "format") == "gamut/2");
    CHECK(H5Aexists_by_name(f, "/", "gamut_draft", H5P_DEFAULT) == 0);
    H5Fclose(f);
  }

  // No rows: an empty catalog and an unused one.
  const std::string none = published(zero_rows(), "zero_rows.nc");
  ex::Study z;
  CHECK(outcome([&] { z = ex::read_study(none); }) == "ok");
  const ex::Support* e = z.find_support("e");
  CHECK(e != nullptr && e->changing() && e->instance_ids.empty() && (e->row_offsets == Ids{0}));
  const ex::Support* unused = z.find_support("mesh");
  CHECK(unused->instance_ids.size() == 3 && unused->selectors.empty());
  const std::vector<ex::Dimension> q = dims_of(z, "q");
  CHECK(q.size() == 3 && q[0].extent == 0 && q[1].extent == 2 && q[2].extent == 1);
  CHECK(read_outcome(broken(none, "zero_geometry.nc", [](hid_t g) {
          return poke(g, "/gamut_geometry_e", 0, 1);
        })) == "X13");
}

void test_file_mutations() {
  const gamut_test::Writing old("3.0");
  const std::string good = published(example(), "good.nc");
  CHECK(read_outcome(good) == "ok");
  int copies = 0;
  const auto after = [&](const std::function<bool(hid_t)>& edit) {
    return read_outcome(broken(good, "broken" + std::to_string(copies++) + ".nc", edit));
  };
  // Kinds and attributes: a changing support is never read as a fixed one.
  CHECK(after([](hid_t f) { return text_attr(f, "/mesh", "gamut_kind", "support"); }) == "X5");
  CHECK(after([](hid_t f) { return text_attr(f, "/mesh", "gamut_kind", "catalog"); }) == "X2");
  CHECK(after([](hid_t f) {
          return text_attr(f, "/gamut_geometry_mesh", "gamut_kind", "offsets");
        }) == "X2");
  CHECK(after([](hid_t f) { return text_attr(f, "/gamut_geometry_mesh", "units", "m"); }) ==
        "X2");
  CHECK(after([](hid_t f) {
          return H5Adelete_by_name(f, "/gamut_points_mesh", "units", H5P_DEFAULT) >= 0;
        }) == "X9");
  CHECK(after([](hid_t f) { return H5Ldelete(f, "/gamut_offsets_mesh", H5P_DEFAULT) >= 0; }) ==
        "X2");
  CHECK(after([](hid_t f) {
          // A fixed support with a changing support's part.
          const hsize_t n = 2;
          const hid_t space = H5Screate_simple(1, &n, nullptr);
          const hid_t d = H5Dcreate2(f, "/gamut_selector_wall", H5T_STD_I64LE, space, H5P_DEFAULT,
                                     H5P_DEFAULT, H5P_DEFAULT);
          H5Sclose(space);
          return d >= 0 && H5Dclose(d) >= 0;
        }) == "X2");

  // Structure, every entry, the unused instance included.
  CHECK(after([](hid_t f) { return poke(f, "/gamut_geometry_mesh", 2, 6); }) == "X13");
  CHECK(after([](hid_t f) { return poke(f, "/gamut_geometry_mesh", 3, 7); }) == "X13");
  CHECK(after([](hid_t f) { return poke(f, "/gamut_selector_mesh", 1, 3); }) == "X13");
  CHECK(after([](hid_t f) { return poke(f, "/gamut_selector_mesh", 1, -1); }) == "X13");
  CHECK(after([](hid_t f) { return poke(f, "/gamut_selector_mesh", 1, 2); }) == "X13");
  CHECK(after([](hid_t f) { return poke(f, "/gamut_offsets_mesh", 2, 4); }) == "X13");
  CHECK(after([](hid_t f) { return poke(f, "/gamut_offsets_mesh", 0, 1); }) == "X13");
  CHECK(after([](hid_t f) { return poke(f, "/gamut_offsets_probe", 3, 8); }) == "X13");
  // IDs: instances unique, sites unique within an instance only.
  CHECK(after([](hid_t f) { return poke(f, "/mesh", 1, 7); }) == "X7");
  CHECK(after([](hid_t f) { return poke(f, "/mesh", 0, -1); }) == "X7");
  CHECK(after([](hid_t f) { return poke(f, "/gamut_ids_mesh", 1, 1); }) == "X7");
  CHECK(after([](hid_t f) { return poke(f, "/gamut_ids_mesh", 2, 5); }) == "ok");

  // Scales by object identity, never by length: the samples of two
  // supports, the row boundary and a geometry, the rows and a catalog are
  // each of one length here.
  CHECK(after([](hid_t f) {
          return reattach(f, "/u", "/gamut_samples_mesh", "/gamut_samples_probe", 0);
        }) == "X6");
  CHECK(after([](hid_t f) {
          return reattach(f, "/gamut_reason_u", "/gamut_samples_mesh", "/gamut_samples_probe", 0);
        }) == "X6");
  CHECK(after([](hid_t f) {
          return reattach(f, "/gamut_offsets_mesh", "/gamut_row_boundary", "/gamut_boundary_mesh",
                          0);
        }) == "X6");
  CHECK(after([](hid_t f) {
          return reattach(f, "/gamut_geometry_mesh", "/gamut_boundary_mesh", "/gamut_row_boundary",
                          0);
        }) == "X6");
  CHECK(after([](hid_t f) { return reattach(f, "/gamut_selector_mesh", "/row", "/mesh", 0); }) ==
        "X6");
  CHECK(after([](hid_t f) { return text_attr(f, "/u", "gamut_support", "probe"); }) == "X6");
  CHECK(after([](hid_t f) { return text_attr(f, "/u", "gamut_support", "wall"); }) == "X5");
}

// --- the C interface ---------------------------------------------------------------

using Handle = std::unique_ptr<gamut_exchange, void (*)(gamut_exchange*)>;

Handle handle() {
  gamut_exchange* raw = nullptr;
  gamut_error err;
  CHECK(gamut_exchange_new(&raw, &err) == 0);
  return Handle(raw, gamut_exchange_release);
}

Handle opened(const std::string& path) {
  gamut_exchange* raw = nullptr;
  gamut_error err;
  CHECK(gamut_exchange_open(path.c_str(), &raw, &err) == 0);
  return Handle(raw, gamut_exchange_release);
}

// "ok", the rule of the refusal, or "error" for one without a rule.
std::string c_outcome(int status, const gamut_error& err) {
  if (status == 0) return "ok";
  return err.rule[0] == '\0' ? std::string("error") : std::string(err.rule);
}

std::int64_t n_of(std::size_t n) { return static_cast<std::int64_t>(n); }

// The example's mesh, as the C interface takes it.
const Ids kInstances = {7, kBig, 3};
const Ids kGeometry = {0, 2, 5, 6};
const Ids kSites = {1, 2, 1, 2, 3, 5};
const std::vector<double> kPoints = {0, 0, 1, 0, 0, 0, 1, 0, 0.5, 1, 2, 2};
const Ids kSelectors = {0, 1, 0};

int add_mesh(gamut_exchange* s, gamut_error* err, const Ids& selectors = kSelectors,
             const char* name = "mesh") {
  return gamut_exchange_add_changing_support(s, name, "m", kInstances.data(), 3, kGeometry.data(),
                                             4, kSites.data(), 6, kPoints.data(), 12,
                                             selectors.data(), n_of(selectors.size()), err);
}

// The values of p, seven samples on probe.
std::vector<double> probe_values() {
  std::vector<double> out = ramp(7);
  for (double& v : out) v += 100;
  return out;
}

// Rows 10, 11, 12; mesh; probe, whose rows also select seven sites in all,
// split 3, 1, 3 where mesh's are split 2, 3, 2; the fixed wall; u on mesh by
// freq, value 7 missing; t on mesh, supplied in two blocks; p on probe; h
// on wall.
Handle c_study() {
  Handle s = handle();
  gamut_error err;
  const Ids rows = {10, 11, 12};
  CHECK(gamut_exchange_set_rows(s.get(), rows.data(), 3, &err) == 0);
  CHECK(add_mesh(s.get(), &err) == 0);
  const Ids probe_ids = {7, 9}, probe_geometry = {0, 3, 4}, probe_sites = {1, 2, 3, 4};
  const std::vector<double> probe_points = {0, 0, 0, 1, 0, 2, 5, 5};
  CHECK(gamut_exchange_add_changing_support(s.get(), "probe", "mm", probe_ids.data(), 2,
                                            probe_geometry.data(), 3, probe_sites.data(), 4,
                                            probe_points.data(), 8, kSelectors.data(), 3,
                                            &err) == 0);
  const std::vector<double> p = probe_values();
  CHECK(gamut_exchange_add_quantity(s.get(), "p", "Pa", "probe", p.data(), 7, &err) == 0);
  const Ids wall = {1, 2};
  const std::vector<double> points = {0, 0, 1, 0};
  CHECK(gamut_exchange_add_support(s.get(), "wall", "m", wall.data(), 2, points.data(), 4, &err) ==
        0);
  const std::vector<double> h = ramp(6);
  CHECK(gamut_exchange_add_quantity(s.get(), "h", "m", "wall", h.data(), 6, &err) == 0);
  const std::vector<double> freq = {1, 2};
  CHECK(gamut_exchange_add_coordinate_axis(s.get(), "freq", "Hz", freq.data(), 2, &err) == 0);
  const char* axes[] = {"freq"};
  std::vector<double> u = ramp(14);
  Codes codes(14, ex::kPresent);
  u[7] = kNan;
  codes[7] = ex::kFailed;
  CHECK(gamut_exchange_add_quantity_with_reasons(s.get(), "u", "Pa", "mesh", axes, 1, u.data(), 14,
                                                 codes.data(), 14, &err) == 0);
  std::int64_t n = -1;
  CHECK(gamut_exchange_begin_quantity(s.get(), "t", "K", "mesh", nullptr, 0, &n, &err) == 0 &&
        n == 7);
  const std::vector<double> t = ramp(7);
  CHECK(gamut_exchange_write_values(s.get(), 0, t.data(), 4, nullptr, 0, &err) == 0);
  CHECK(gamut_exchange_write_values(s.get(), 4, t.data() + 4, 3, nullptr, 0, &err) == 0);
  CHECK(gamut_exchange_finish_quantity(s.get(), &err) == 0);
  return s;
}

std::int64_t index_of(const gamut_exchange* s, int what, const char* name) {
  gamut_error err;
  std::int64_t at = -1;
  CHECK(gamut_exchange_find(s, what, name, &at, &err) == 0);
  return at;
}

// A whole changing block of `rank` dimensions over `rows`, its outputs
// sized from a first call that reads the shape alone.
struct Segmented {
  int status = -1;
  Ids extents;
  std::vector<double> values;
  Codes reasons;
  Ids instance_ids;
  Ids row_offsets;
  std::int64_t n_values = -1;
  std::int64_t missing = -1;
};

Segmented segmented(const gamut_exchange* s, std::int64_t q, const char* support,
                    const Ids& rows, std::size_t rank) {
  gamut_error err;
  Segmented out;
  out.extents.assign(rank, -7);
  const std::int64_t n = n_of(rows.size());
  if (gamut_exchange_changing_block(s, q, support, rows.data(), n, nullptr, 0, out.extents.data(),
                                    n_of(rank), nullptr, 0, nullptr, 0, nullptr, 0, nullptr, 0,
                                    &out.n_values, nullptr, &err) != 0) {
    return out;
  }
  const auto values = static_cast<std::size_t>(out.n_values);
  out.values.assign(values, -7.0);
  out.reasons.assign(values, 9);
  out.instance_ids.assign(rows.size(), -7);
  out.row_offsets.assign(rows.size() + 1, -7);
  out.status = gamut_exchange_changing_block(
      s, q, support, rows.data(), n, nullptr, 0, out.extents.data(), n_of(rank),
      out.values.data(), out.n_values, out.reasons.data(), out.n_values, out.instance_ids.data(), n,
      out.row_offsets.data(), n + 1, &out.n_values, &out.missing, &err);
  return out;
}

void test_c_roundtrip() {
  gamut_error err;
  Handle built = c_study();
  const std::string path = g_dir->file("c_changing.nc");
  CHECK(gamut_exchange_create(built.get(), path.c_str(), &err) == 0);
  Handle s = opened(path);
  if (!s) return;
  const std::int64_t mesh = index_of(s.get(), GAMUT_EXCHANGE_SUPPORTS, "mesh");
  const std::int64_t wall = index_of(s.get(), GAMUT_EXCHANGE_SUPPORTS, "wall");
  char name[GAMUT_EXCHANGE_NAME_SIZE];
  char units[GAMUT_EXCHANGE_NAME_SIZE];
  int kind = 0;
  std::int64_t instances = -1, sites = -1, samples = -1;
  CHECK(gamut_exchange_support_info(s.get(), mesh, name, sizeof name, units, sizeof units, &kind,
                                    &instances, &sites, &samples, &err) == 0);
  CHECK(std::string(name) == "mesh" && std::string(units) == "m");
  CHECK(kind == GAMUT_EXCHANGE_CHANGING_SUPPORT && instances == 3 && sites == 6 && samples == 7);
  CHECK(gamut_exchange_support_info(s.get(), wall, nullptr, 0, nullptr, 0, &kind, &instances,
                                    &sites, &samples, &err) == 0);
  CHECK(kind == GAMUT_EXCHANGE_FIXED_SUPPORT && instances == 0 && sites == 2 && samples == 0);

  Ids ids(3), geometry(4), site_ids(6);
  std::vector<double> points(12);
  CHECK(gamut_exchange_support_catalog(s.get(), mesh, ids.data(), 3, geometry.data(), 4,
                                       site_ids.data(), 6, points.data(), 12, &err) == 0);
  CHECK(ids == kInstances && geometry == kGeometry && site_ids == kSites && points == kPoints);

  // Rows 12 and 11 select instances 7 and kBig: offsets restart at 0.
  const Ids rows = {12, 11};
  Ids chosen(2), offsets(3);
  std::int64_t total = -1;
  CHECK(gamut_exchange_support_selection(s.get(), mesh, rows.data(), 2, chosen.data(), 2,
                                         offsets.data(), 3, &total, &err) == 0);
  CHECK((chosen == Ids{7, kBig}) && (offsets == Ids{0, 2, 5}) && total == 5);
  Ids empty(1, -1);
  CHECK(gamut_exchange_support_selection(s.get(), mesh, nullptr, 0, nullptr, 0, empty.data(), 1,
                                         &total, &err) == 0);
  CHECK(empty == Ids{0} && total == 0);

  // u: [samples, freq].
  const std::int64_t u = index_of(s.get(), GAMUT_EXCHANGE_QUANTITIES, "u");
  char support[GAMUT_EXCHANGE_NAME_SIZE];
  std::int64_t rank = -1, n_values = -1;
  CHECK(gamut_exchange_quantity_info(s.get(), u, name, sizeof name, units, sizeof units, support,
                                     sizeof support, &rank, &n_values, &err) == 0);
  CHECK(std::string(support) == "mesh" && rank == 2 && n_values == 14);
  int role = 0;
  std::int64_t extent = -1;
  CHECK(gamut_exchange_quantity_dimension(s.get(), u, 0, &role, name, sizeof name, &extent,
                                          &err) == 0);
  CHECK(role == GAMUT_EXCHANGE_SAMPLE_DIMENSION && std::string(name) == "mesh" && extent == 7);
  CHECK(gamut_exchange_quantity_dimension(s.get(), u, 1, &role, name, sizeof name, &extent,
                                          &err) == 0);
  CHECK(role == GAMUT_EXCHANGE_AXIS_DIMENSION && std::string(name) == "freq" && extent == 2);

  // Row 12's samples 5 and 6 (values 10 to 13), then row 11's 2 to 4
  // (values 4 to 9, value 7 missing), each with both frequencies, and the
  // segmentation of those rows: the support selection's.
  Ids extents(2), block_ids(2), block_offsets(3);
  std::vector<double> values(10);
  Codes reasons(10);
  std::int64_t missing = -1;
  CHECK(gamut_exchange_changing_block(s.get(), u, "mesh", rows.data(), 2, nullptr, 0,
                                      extents.data(), 2, values.data(), 10, reasons.data(), 10,
                                      block_ids.data(), 2, block_offsets.data(), 3, &n_values,
                                      &missing, &err) == 0);
  CHECK((extents == Ids{5, 2}) && n_values == 10 && missing == 1);
  CHECK(block_ids == chosen && block_offsets == offsets && block_offsets[2] == extents[0]);
  const std::vector<double> all = ramp(14);
  bool same = true;
  for (std::size_t k = 0; k < 10; ++k) {
    const std::size_t from = k < 4 ? 10 + k : k;
    same = same && (from == 7 ? std::isnan(values[k]) && reasons[k] == ex::kFailed
                              : values[k] == all[from] && reasons[k] == ex::kPresent);
  }
  CHECK(same);
  // A span of a fixed axis leaves the offsets; the segmentation alone.
  const gamut_exchange_span freq_span = {"freq", 1, 1};
  block_offsets.assign(3, -7);
  CHECK(gamut_exchange_changing_block(s.get(), u, "mesh", rows.data(), 2, &freq_span, 1,
                                      extents.data(), 2, nullptr, 0, nullptr, 0, nullptr, 0,
                                      block_offsets.data(), 3, &n_values, &missing, &err) == 0);
  CHECK((extents == Ids{5, 1}) && n_values == 5 && missing == 1 && block_offsets == offsets);

  // t whole: every row, the offsets the support's own.
  const std::int64_t t = index_of(s.get(), GAMUT_EXCHANGE_QUANTITIES, "t");
  const Segmented whole = segmented(s.get(), t, "mesh", {10, 11, 12}, 1);
  CHECK(whole.status == 0 && whole.values == ramp(7) && (whole.extents == Ids{7}));
  CHECK((whole.instance_ids == Ids{7, kBig, 7}) && (whole.row_offsets == Ids{0, 2, 5, 7}));
  CHECK(whole.missing == 0 && whole.reasons == Codes(7, ex::kPresent));

  // No rows: an unused catalog, an empty one, and a quantity of no values.
  Handle zero = handle();
  CHECK(add_mesh(zero.get(), &err, {}) == 0);
  const Ids first = {0};
  CHECK(gamut_exchange_add_changing_support(zero.get(), "e", "m", nullptr, 0, first.data(), 1,
                                            nullptr, 0, nullptr, 0, nullptr, 0, &err) == 0);
  CHECK(gamut_exchange_add_quantity(zero.get(), "q", "K", "e", nullptr, 0, &err) == 0);
  const std::string none = g_dir->file("c_zero.nc");
  CHECK(gamut_exchange_create(zero.get(), none.c_str(), &err) == 0);
  Handle z = opened(none);
  if (!z) return;
  const std::int64_t e = index_of(z.get(), GAMUT_EXCHANGE_SUPPORTS, "e");
  CHECK(gamut_exchange_support_info(z.get(), e, nullptr, 0, nullptr, 0, &kind, &instances, &sites,
                                    &samples, &err) == 0);
  CHECK(kind == GAMUT_EXCHANGE_CHANGING_SUPPORT && instances == 0 && sites == 0 && samples == 0);
}

void test_component_buffers() {
  Handle s = c_study();
  gamut_error err;
  const auto u = index_of(s.get(), GAMUT_EXCHANGE_QUANTITIES, "u");
  int present = -1;
  char name[16] = "unset", axis[2] = "-";
  auto read = [&](size_t capacity) {
    return gamut_exchange_quantity_component(s.get(), u, &present, name, sizeof(name), axis,
                                               capacity, &err);
  };
  CHECK(read(0) == 0 && present == 0 && std::string(name) == "unset" && axis[0] == '-');
  CHECK(c_outcome(gamut_exchange_set_component(s.get(), "u", "velocity", "z", &err), err) ==
        "X3");
  CHECK(gamut_exchange_set_component(s.get(), "u", "velocity", "y", &err) == 0);
  CHECK(read(1) != 0 && present == 0 && std::string(name) == "unset" && axis[0] == '-');
  CHECK(read(sizeof(axis)) == 0 && present == 1 && std::string(name) == "velocity" &&
        std::string(axis) == "y");
}

void test_mesh_label_buffers() {
  Handle s = handle();
  auto* raw = s.get();
  gamut_error err;
  const int64_t id = 7, offsets[] = {0, 1}, code = -7;
  const int32_t fill = -2147483647;
  const uint8_t type = 1;
  const double xy[] = {0., 1.};
  const int site = GAMUT_EXCHANGE_SITE_DIMENSION, cell = GAMUT_EXCHANGE_CELL_DIMENSION;
  CHECK(gamut_exchange_set_rows(raw, nullptr, 0, &err) == 0);
  CHECK(gamut_exchange_add_support(raw, "rig", "m", &id, 1, xy, 2, &err) == 0);
  auto add = [&](int dim, int dtype, const void* data, int64_t count) {
    return c_outcome(gamut_exchange_add_mesh_label(raw, "zone", "rig", dim, nullptr, 0,
                                                   dtype, data, count, &err), err);
  };
  CHECK(add(cell, GAMUT_INT64, &code, 1) == "X14");
  CHECK(add(site, GAMUT_INT64, nullptr, 0) == "X5");
  CHECK(add(site, GAMUT_INT32, &fill, 1) == "X8");
  CHECK(add(GAMUT_EXCHANGE_ROW_DIMENSION, GAMUT_INT64, &code, 1) != "ok");
  CHECK(add(site, GAMUT_FLOAT64, nullptr, 1) != "ok");
  CHECK(gamut_exchange_set_cells(raw, "rig", &id, 1, &type, 1, offsets, 2, &id, 1, &err) == 0);
  CHECK(add(cell, GAMUT_INT64, &code, 1) == "ok");
  CHECK(add(site, GAMUT_INT64, &code, 1) == "X3");
  int64_t count = -1;
  CHECK(gamut_exchange_count(raw, GAMUT_EXCHANGE_ROW_LABELS, &count, &err) == 0 && count == 0);
  CHECK(gamut_exchange_count(raw, GAMUT_EXCHANGE_MESH_LABELS, &count, &err) == 0 && count == 1);
  char name[8] = "prior", support[8] = "";
  int dim = -1, dtype = -1;
  int64_t n = -1, entries = -1;
  auto info = [&](size_t capacity) {
    return gamut_exchange_mesh_label(raw, 0, name, sizeof(name), support, capacity, &dim, &entries,
                                     &dtype, &n, &err);
  };
  CHECK(info(3) != 0);
  CHECK(std::string(name) == "prior" && dim == -1 && entries == -1 && dtype == -1 && n == -1);
  CHECK(info(sizeof(support)) == 0);
  CHECK(std::string(name) == "zone" && std::string(support) == "rig");
  CHECK(dim == cell && entries == 0 && dtype == GAMUT_INT64 && n == 1);
  CHECK(gamut_exchange_mesh_label_category(raw, 0, 0, name, sizeof(name), nullptr, &err) != 0);
  int64_t value = 11;
  n = -1;
  auto read = [&](const char* on, int role, int width, int64_t capacity) {
    return gamut_exchange_mesh_label_codes(raw, 0, on, role, width, &value, capacity, &n, &err);
  };
  CHECK(read("rig", cell, GAMUT_INT32, 1) != 0);
  CHECK(read("rig", cell, dtype, 0) != 0);
  CHECK(read("other", cell, dtype, 1) != 0);
  CHECK(read("rig", site, dtype, 1) != 0);
  CHECK(n == -1 && value == 11);
  CHECK(read("rig", cell, dtype, 1) == 0 && n == 1 && value == code);
}

void test_cell_buffers() {
  const gamut_test::Writing old("3.0");
  Handle s = handle();
  auto* raw = s.get();
  gamut_error err;
  const int64_t id = 7, offsets[] = {0, 1};
  const uint8_t type = 1;  // VTK_VERTEX
  const double xy[] = {0, 1};
  CHECK(gamut_exchange_set_rows(raw, &id, 1, &err) == 0);
  CHECK(gamut_exchange_add_support(raw, "rig", "m", &id, 1, xy, 2, &err) == 0);
  CHECK(gamut_exchange_add_changing_support(raw, "frame", "m", &id, 1, offsets, 2,
                                            &id, 1, xy, 2, offsets, 1, &err) == 0);
  int64_t n = -1, refs = -1;
  CHECK(gamut_exchange_cell_counts(raw, 1, &n, &refs, &err) == 0 && n == 0 && refs == 0);
  CHECK(gamut_exchange_set_cells(raw, "frame", &id, 1, &type, 1, offsets, 2, &id, 1, &err) != 0);
  const double load = 16.;
  auto add_field = [&](const char* support, int64_t count) {
    return c_outcome(gamut_exchange_add_cell_quantity(raw, "load", "N", support, nullptr, 0,
                                                       GAMUT_FLOAT64, &load, count, nullptr, 0,
                                                       &err), err);
  };
  CHECK(add_field("absent", 1) == "X3");
  CHECK(add_field("rig", 1) == "X14");
  CHECK(add_field("frame", 1) == "X14");
  CHECK(gamut_exchange_add_mesh_label(raw, "zone", "frame", GAMUT_EXCHANGE_SITE_DIMENSION,
                                      nullptr, 0, GAMUT_INT64, &id, 1, &err) == 0);
  // Counts and total bytes are decided before consuming any arrays.
  const int64_t limit = int64_t{1} << 28;
  for (const int64_t count : {limit - 8, limit, limit + 1}) {
    CHECK(c_outcome(gamut_exchange_set_cells(raw, "rig", nullptr, 1, nullptr, 1, nullptr, 2,
                                             nullptr, count, &err), err) == "X11");
  }
  CHECK(gamut_exchange_set_cells(raw, "rig", &id, 1, &type, 0, offsets, 2, &id, 1, &err) != 0);
  CHECK(gamut_exchange_set_cells(raw, "rig", &id, 1, &type, 1, offsets, 2, nullptr, 1, &err) != 0);
  CHECK(gamut_exchange_cell_counts(raw, 0, &n, &refs, &err) == 0 && n == 0 && refs == 0);
  CHECK(gamut_exchange_set_cells(raw, "rig", &id, 1, &type, 1, offsets, 2, &id, 1, &err) == 0);
  CHECK(gamut_exchange_set_cells(raw, "rig", &id, 1, &type, 1, offsets, 2, &id, 1, &err) != 0);
  CHECK(gamut_exchange_cell_counts(raw, 0, &n, &refs, &err) == 0 && n == 1 && refs == 1);
  int64_t cell = -1, bounds[] = {-1, -1}, node = -1;
  uint8_t code = 0;
  CHECK(gamut_exchange_cells(raw, 0, &cell, 1, &code, 1, bounds, 2, &node, 0, &err) != 0);
  CHECK(cell == -1 && code == 0 && bounds[0] == -1 && bounds[1] == -1 && node == -1);
  CHECK(gamut_exchange_cells(raw, 0, &cell, 1, &code, 1, bounds, 2, &node, 1, &err) == 0);
  CHECK(cell == id && code == type && bounds[0] == 0 && bounds[1] == 1 && node == id);

  // A single vertex has one site and one cell, with the same ID here.
  // A node-only call must still refuse the cell's value.
  CHECK(add_field("rig", 0) == "X5");
  CHECK(add_field("rig", 1) == "ok");
  int role = 0;
  CHECK(gamut_exchange_quantity_dimension(raw, 0, 1, &role, nullptr, 0, &n, &err) == 0);
  CHECK(role == GAMUT_EXCHANGE_CELL_DIMENSION && n == 1);
  double value = -1.;
  uint8_t reason = 8;
  n = -1;
  CHECK(gamut_exchange_quantity(raw, 0, nullptr, 0, nullptr, 0, nullptr, 0, &n, &err) != 0);
  CHECK(gamut_exchange_quantity_typed_values(raw, 0, GAMUT_FLOAT64, &value, 1, &reason, 1,
                                              &n, nullptr, &err) != 0);
  int64_t shape[] = {-1, -1};
  auto read_field = [&](int dtype, int64_t capacity) {
    return gamut_exchange_cell_block(raw, 0, "rig", &id, 1, nullptr, 0, shape, 2, dtype,
                                     &value, 1, &reason, capacity, &n, nullptr, &err);
  };
  CHECK(read_field(GAMUT_INT64, 1) != 0);
  CHECK(read_field(GAMUT_FLOAT64, 0) != 0);
  CHECK(value == -1. && reason == 8 && n == -1 && shape[0] == -1 && shape[1] == -1);
  CHECK(read_field(GAMUT_FLOAT64, 1) == 0);
  CHECK(value == load && reason == 0 && n == 1 && shape[0] == 1 && shape[1] == 1);
}

void test_coordinate_counts() {
  Handle s = handle();
  gamut_error err;
  auto* raw = s.get();
  const int64_t row = 10, id = 7, offsets[] = {0, 1};
  const double xyz[] = {10., 20., 30.};
  CHECK(gamut_exchange_set_rows(raw, &row, 1, &err) == 0);
  for (int64_t width : {0, 4}) {
    CHECK(c_outcome(gamut_exchange_add_support_nd(raw, "empty", "m", width, nullptr, 0,
                                                  nullptr, 0, &err), err) == "X5");
  }
  CHECK(c_outcome(gamut_exchange_add_support_nd(raw, "empty", "m", 3, nullptr, 1, nullptr, 2,
                                                &err), err) == "X5");
  CHECK(gamut_exchange_add_support_nd(raw, "empty", "m", 1, nullptr, 0, nullptr, 0, &err) == 0);
  CHECK(c_outcome(gamut_exchange_support_sites(raw, 0, nullptr, 0, nullptr, 0, &err), err) == "X5");
  CHECK(gamut_exchange_support_sites_nd(raw, 0, 1, nullptr, 0, nullptr, 0, &err) == 0);
  CHECK(gamut_exchange_add_changing_support_nd(raw, "rig", "m", 3, &id, 1, offsets, 2,
                                               &id, 1, xyz, 3, offsets, 1, &err) == 0);
  int64_t d = 0, instance = -1, geometry[] = {-1, -1}, site = -1;
  double point[] = {-1., -1., -1.};
  CHECK(gamut_exchange_support_dimensions(raw, 1, &d, &err) == 0 && d == 3);
  // An old call cannot reinterpret the catalog, even with spare capacity.
  CHECK(c_outcome(gamut_exchange_support_catalog(raw, 1, &instance, 1, geometry, 2, &site, 1,
                                                 point, 3, &err), err) == "X5");
  CHECK(gamut_exchange_support_catalog_nd(raw, 1, d, &instance, 1, geometry, 2, &site, 1,
                                          point, 2, &err) != 0);
  CHECK(instance == -1 && geometry[0] == -1 && site == -1 && point[0] == -1.);
  CHECK(gamut_exchange_support_catalog_nd(raw, 1, d, &instance, 1, geometry, 2, &site, 1,
                                          point, 3, &err) == 0);
  CHECK(instance == id && geometry[1] == 1 && site == id && point[2] == 30.);
}

void test_c_misuse() {
  const gamut_test::Writing old("3.0");
  gamut_error err;
  // Selectors select for the rows already set; then the rows are fixed.
  Handle early = handle();
  CHECK(c_outcome(add_mesh(early.get(), &err), err) == "X13");
  CHECK(c_outcome(add_mesh(early.get(), &err, {}), err) == "ok");
  const Ids row = {10};
  CHECK(c_outcome(gamut_exchange_set_rows(early.get(), row.data(), 1, &err), err) == "error");

  Handle s = c_study();
  std::int64_t n = -1;
  const auto supports = [&] {
    CHECK(gamut_exchange_count(s.get(), GAMUT_EXCHANGE_SUPPORTS, &n, &err) == 0);
    return n;
  };
  // Every count before any array: the NULL arrays are never reached.
  const auto add = [&](std::int64_t instances, std::int64_t geometry, std::int64_t sites,
                       std::int64_t coordinates, std::int64_t selectors) {
    return c_outcome(gamut_exchange_add_changing_support(s.get(), "c", "m", nullptr, instances,
                                                         nullptr, geometry, nullptr, sites, nullptr,
                                                         coordinates, nullptr, selectors, &err),
                     err);
  };
  const auto big = static_cast<std::int64_t>(k24);
  CHECK(add(-1, 0, 0, 0, 3) == "error");
  CHECK(add(big + 1, big + 2, big + 1, 2 * big + 2, 3) == "X11");
  CHECK(add(1, 2, 1, 2, static_cast<std::int64_t>(ex::kMaxRows) + 1) == "X11");
  CHECK(add(1, 3, 1, 2, 3) == "X13");   // geometry not instances + 1
  CHECK(add(2, 3, 1, 2, 3) == "X13");   // an instance without a site
  CHECK(add(1, 2, 1, 3, 3) == "X5");    // coordinates not 2 x sites
  CHECK(add(1, 2, 1, 2, 2) == "X13");   // selectors not one per row
  CHECK(add(0, 1, 0, 0, 3) == "X13");   // an empty catalog with rows
  CHECK(add(1, 2, 1, 2, 3) == "error"); // the counts pass; the arrays are NULL
  // Decided whole: nothing is added.
  CHECK(c_outcome(add_mesh(s.get(), &err, {0, 3, 0}, "c"), err) == "X13");
  const Ids twice = {7, 7};
  const Ids geometry = {0, 1, 2};
  const Ids sites = {1, 1};
  const std::vector<double> points = {0, 0, 1, 0};
  CHECK(c_outcome(gamut_exchange_add_changing_support(s.get(), "c", "m", twice.data(), 2,
                                                      geometry.data(), 3, sites.data(), 2,
                                                      points.data(), 4, kSelectors.data(), 3,
                                                      &err),
                  err) == "X7");
  CHECK(c_outcome(add_mesh(s.get(), &err, kSelectors, "wall"), err) == "X3");
  CHECK(supports() == 3);
  CHECK(c_outcome(gamut_exchange_set_rows(s.get(), kSelectors.data(), 3, &err), err) == "error");

  // The fixed descriptions refuse a changing support or quantity; the
  // changing ones refuse a fixed support.
  const std::int64_t mesh = index_of(s.get(), GAMUT_EXCHANGE_SUPPORTS, "mesh");
  const std::int64_t wall = index_of(s.get(), GAMUT_EXCHANGE_SUPPORTS, "wall");
  const std::int64_t t = index_of(s.get(), GAMUT_EXCHANGE_QUANTITIES, "t");
  const std::int64_t u = index_of(s.get(), GAMUT_EXCHANGE_QUANTITIES, "u");
  CHECK(c_outcome(gamut_exchange_support(s.get(), mesh, nullptr, 0, nullptr, 0, &n, &err), err) ==
        "error");
  CHECK(c_outcome(gamut_exchange_support_sites(s.get(), mesh, nullptr, 0, nullptr, 0, &err),
                  err) == "error");
  CHECK(c_outcome(gamut_exchange_quantity(s.get(), t, nullptr, 0, nullptr, 0, nullptr, 0, &n,
                                          &err),
                  err) == "error");
  CHECK(c_outcome(gamut_exchange_support_catalog(s.get(), wall, nullptr, 0, nullptr, 0, nullptr, 0,
                                                 nullptr, 0, &err),
                  err) == "error");
  const Ids rows = {10};
  CHECK(c_outcome(gamut_exchange_support_selection(s.get(), wall, rows.data(), 1, nullptr, 0,
                                                   nullptr, 0, nullptr, &err),
                  err) == "error");
  // Rows by ID, each once; no span of the sampled sites.
  const Ids repeated = {10, 10};
  const Ids unknown = {13};
  CHECK(c_outcome(gamut_exchange_support_selection(s.get(), mesh, repeated.data(), 2, nullptr, 0,
                                                   nullptr, 0, nullptr, &err),
                  err) == "error");
  CHECK(c_outcome(gamut_exchange_support_selection(s.get(), mesh, unknown.data(), 1, nullptr, 0,
                                                   nullptr, 0, nullptr, &err),
                  err) == "error");
  const gamut_exchange_span sites_span = {"mesh", 0, 1};
  CHECK(c_outcome(gamut_exchange_changing_block(s.get(), u, "mesh", rows.data(), 1, &sites_span,
                                                1, nullptr, 0, nullptr, 0, nullptr, 0, nullptr, 0,
                                                nullptr, 0, &n, nullptr, &err),
                  err) == "error");
  // The calls without row boundaries refuse a changing quantity, naming the
  // one with them; that one refuses a quantity of fixed sites, which they
  // still read.
  const std::int64_t h = index_of(s.get(), GAMUT_EXCHANGE_QUANTITIES, "h");
  const auto names_changing_block = [&] {
    return std::strstr(err.message, "gamut_exchange_changing_block") != nullptr;
  };
  CHECK(c_outcome(gamut_exchange_quantity_block(s.get(), u, rows.data(), 1, nullptr, 0, nullptr,
                                                0, nullptr, 0, nullptr, 0, &n, nullptr, &err),
                  err) == "error");
  CHECK(names_changing_block());
  CHECK(c_outcome(gamut_exchange_quantity_values(s.get(), t, nullptr, 0, &err), err) == "error");
  CHECK(names_changing_block());
  CHECK(c_outcome(gamut_exchange_quantity_values_with_reasons(s.get(), u, nullptr, 0, nullptr, 0,
                                                              &n, &err),
                  err) == "error");
  CHECK(names_changing_block());
  CHECK(c_outcome(gamut_exchange_changing_block(s.get(), h, "wall", rows.data(), 1, nullptr, 0,
                                                nullptr, 0, nullptr, 0, nullptr, 0, nullptr, 0,
                                                nullptr, 0, &n, nullptr, &err),
                  err) == "error");
  std::vector<double> h_row(2);
  CHECK(gamut_exchange_quantity_block(s.get(), h, rows.data(), 1, nullptr, 0, nullptr, 0,
                                      h_row.data(), 2, nullptr, 0, &n, nullptr, &err) == 0);
  CHECK(n == 2 && (h_row == std::vector<double>{0.5, 1.5}));
  std::vector<double> h_all(6);
  CHECK(gamut_exchange_quantity_values(s.get(), h, h_all.data(), 6, &err) == 0 &&
        h_all == ramp(6));
  // Correspondences relate fixed supports only.
  const Ids one = {1};
  CHECK(c_outcome(gamut_exchange_add_correspondence(s.get(), "pairs", "wall", "mesh", one.data(),
                                                    one.data(), 1, &err),
                  err) == "X3");
  // A study read from a file is not built.
  const std::string path = g_dir->file("c_misuse.nc");
  CHECK(gamut_exchange_create(s.get(), path.c_str(), &err) == 0);
  Handle snapshot = opened(path);
  if (snapshot) CHECK(c_outcome(add_mesh(snapshot.get(), &err, kSelectors, "c"), err) == "error");
}

// A refused call writes no output.
void test_c_sentinels() {
  gamut_error err;
  Handle s = c_study();
  const std::int64_t mesh = index_of(s.get(), GAMUT_EXCHANGE_SUPPORTS, "mesh");
  const std::int64_t u = index_of(s.get(), GAMUT_EXCHANGE_QUANTITIES, "u");
  const std::int64_t kUnset = -7;
  char name[GAMUT_EXCHANGE_NAME_SIZE];
  char units[GAMUT_EXCHANGE_NAME_SIZE];
  char small[4] = {'x', 'x', 'x', 'x'};
  std::memset(name, 'x', sizeof name);
  std::memset(units, 'x', sizeof units);
  const auto untouched = [&] { return name[0] == 'x' && units[0] == 'x' && small[0] == 'x'; };

  int kind = -7;
  std::int64_t instances = kUnset, sites = kUnset, samples = kUnset;
  CHECK(c_outcome(gamut_exchange_support_info(s.get(), mesh, name, sizeof name, small, 1, &kind,
                                              &instances, &sites, &samples, &err),
                  err) == "error");
  CHECK(untouched() && kind == -7 && instances == kUnset && sites == kUnset && samples == kUnset);

  std::int64_t rank = kUnset, n_values = kUnset;
  CHECK(c_outcome(gamut_exchange_quantity_info(s.get(), u, name, sizeof name, units, sizeof units,
                                               small, sizeof small, &rank, &n_values, &err),
                  err) == "error");
  CHECK(untouched() && rank == kUnset && n_values == kUnset);
  int role = -7;
  std::int64_t extent = kUnset;
  CHECK(c_outcome(gamut_exchange_quantity_dimension(s.get(), u, 2, &role, name, sizeof name,
                                                    &extent, &err),
                  err) == "error");
  CHECK(c_outcome(gamut_exchange_quantity_dimension(s.get(), u, 0, &role, small, sizeof small,
                                                    &extent, &err),
                  err) == "error");
  CHECK(untouched() && role == -7 && extent == kUnset);

  Ids ids(3, kUnset), geometry(3, kUnset);
  CHECK(c_outcome(gamut_exchange_support_catalog(s.get(), mesh, ids.data(), 3, geometry.data(), 3,
                                                 nullptr, 0, nullptr, 0, &err),
                  err) == "error");
  CHECK(ids == Ids(3, kUnset) && geometry == Ids(3, kUnset));

  const Ids rows = {12, 11};
  const Ids unknown = {12, 13};
  Ids chosen(2, kUnset), offsets(3, kUnset);
  std::int64_t total = kUnset;
  CHECK(c_outcome(gamut_exchange_support_selection(s.get(), mesh, rows.data(), 2, chosen.data(), 2,
                                                   offsets.data(), 2, &total, &err),
                  err) == "error");
  CHECK(c_outcome(gamut_exchange_support_selection(s.get(), mesh, unknown.data(), 2, chosen.data(),
                                                   2, offsets.data(), 3, &total, &err),
                  err) == "error");
  CHECK(chosen == Ids(2, kUnset) && offsets == Ids(3, kUnset) && total == kUnset);

  // Every refusal of a block, whatever output or input it concerns, leaves
  // every output, counts and extents included, as it was.
  Ids extents(2, kUnset);
  std::vector<double> values(10, -7.0);
  Codes reasons(10, 9);
  std::int64_t missing = kUnset;
  const auto block = [&](const char* support, std::int64_t values_capacity,
                         std::int64_t* ids, std::int64_t ids_capacity, std::int64_t* row_offsets,
                         std::int64_t offsets_capacity, std::uint8_t* codes) {
    return c_outcome(gamut_exchange_changing_block(
                         s.get(), u, support, rows.data(), 2, nullptr, 0, extents.data(), 2,
                         values.data(), values_capacity, codes, 10, ids, ids_capacity, row_offsets,
                         offsets_capacity, &n_values, &missing, &err),
                     err);
  };
  CHECK(block("mesh", 9, chosen.data(), 2, offsets.data(), 3, reasons.data()) == "error");
  // Another support of the same seven samples, a fixed one, none.
  CHECK(block("probe", 10, chosen.data(), 2, offsets.data(), 3, reasons.data()) == "error");
  CHECK(block("wall", 10, chosen.data(), 2, offsets.data(), 3, reasons.data()) == "error");
  CHECK(block("", 10, chosen.data(), 2, offsets.data(), 3, reasons.data()) == "error");
  CHECK(block(nullptr, 10, chosen.data(), 2, offsets.data(), 3, reasons.data()) == "error");
  // Values without their segmentation, or with too little room for it.
  CHECK(block("mesh", 10, chosen.data(), 2, nullptr, 0, reasons.data()) == "error");
  CHECK(block("mesh", 10, nullptr, 0, offsets.data(), 3, reasons.data()) == "error");
  CHECK(block("mesh", 10, chosen.data(), 1, offsets.data(), 3, reasons.data()) == "error");
  CHECK(block("mesh", 10, chosen.data(), 2, offsets.data(), 2, reasons.data()) == "error");
  // A missing value read without its reason.
  CHECK(block("mesh", 10, chosen.data(), 2, offsets.data(), 3, nullptr) == "error");
  CHECK(c_outcome(gamut_exchange_quantity_block(s.get(), u, rows.data(), 2, nullptr, 0,
                                                extents.data(), 2, values.data(), 10,
                                                reasons.data(), 10, &n_values, &missing, &err),
                  err) == "error");
  CHECK(extents == Ids(2, kUnset) && n_values == kUnset && missing == kUnset);
  CHECK(values == std::vector<double>(10, -7.0) && reasons == Codes(10, 9));
  CHECK(chosen == Ids(2, kUnset) && offsets == Ids(3, kUnset));

  // An empty selection keeps the trailing shape and gives the offsets {0};
  // it needs no instance IDs, and copies nothing.
  Ids first(1, kUnset);
  CHECK(gamut_exchange_changing_block(s.get(), u, "mesh", nullptr, 0, nullptr, 0, extents.data(),
                                      2, values.data(), 10, reasons.data(), 10, nullptr, 0,
                                      first.data(), 1, &n_values, &missing, &err) == 0);
  CHECK((extents == Ids{0, 2}) && n_values == 0 && missing == 0 && (first == Ids{0}));
  CHECK(values[0] == -7.0 && reasons[0] == 9);

  // A late text buffer too small leaves an axis's earlier outputs.
  const std::int64_t freq = index_of(s.get(), GAMUT_EXCHANGE_AXES, "freq");
  int axis_kind = -7;
  std::int64_t length = kUnset;
  CHECK(c_outcome(gamut_exchange_axis(s.get(), freq, name, sizeof name, &axis_kind, small, 2,
                                      &length, &err),
                  err) == "error");
  CHECK(untouched() && axis_kind == -7 && length == kUnset);
}

// Two fields of seven samples each, on supports whose rows split them
// differently: each block brings the offsets and instance IDs of its own
// support's rows, in the request's order, and is refused against the other.
void test_c_two_supports() {
  Handle s = c_study();
  const std::int64_t t = index_of(s.get(), GAMUT_EXCHANGE_QUANTITIES, "t");
  const std::int64_t p = index_of(s.get(), GAMUT_EXCHANGE_QUANTITIES, "p");
  const std::int64_t u = index_of(s.get(), GAMUT_EXCHANGE_QUANTITIES, "u");
  const std::vector<double> tv = ramp(7);
  const std::vector<double> pv = probe_values();

  Segmented a = segmented(s.get(), t, "mesh", {10, 11, 12}, 1);
  Segmented b = segmented(s.get(), p, "probe", {10, 11, 12}, 1);
  CHECK(a.status == 0 && b.status == 0 && a.extents == b.extents && (a.extents == Ids{7}));
  CHECK((a.row_offsets == Ids{0, 2, 5, 7}) && (b.row_offsets == Ids{0, 3, 4, 7}));
  CHECK((a.instance_ids == Ids{7, kBig, 7}) && (b.instance_ids == Ids{7, 9, 7}));
  CHECK(a.values == tv && b.values == pv);

  // A permuted request: each block packs its rows in that order.
  a = segmented(s.get(), t, "mesh", {12, 10, 11}, 1);
  b = segmented(s.get(), p, "probe", {12, 10, 11}, 1);
  CHECK((a.row_offsets == Ids{0, 2, 4, 7}) && (b.row_offsets == Ids{0, 3, 6, 7}));
  CHECK((a.instance_ids == Ids{7, 7, kBig}) && (b.instance_ids == Ids{7, 7, 9}));
  CHECK((a.values == std::vector<double>{tv[5], tv[6], tv[0], tv[1], tv[2], tv[3], tv[4]}));
  CHECK((b.values == std::vector<double>{pv[4], pv[5], pv[6], pv[0], pv[1], pv[2], pv[3]}));

  // Each field against the other's support of the same counts: refused.
  CHECK(segmented(s.get(), t, "probe", {10, 11, 12}, 1).status != 0);
  CHECK(segmented(s.get(), p, "mesh", {10, 11, 12}, 1).status != 0);

  // Missing codes come with the values, at their place in the block.
  const Segmented m = segmented(s.get(), u, "mesh", {11}, 2);
  CHECK(m.status == 0 && (m.extents == Ids{3, 2}) && m.missing == 1);
  CHECK((m.row_offsets == Ids{0, 3}) && (m.instance_ids == Ids{kBig}));
  CHECK(std::isnan(m.values[3]) && m.reasons[3] == ex::kFailed && m.values[2] == 6.5);

  // An empty request: offsets {0}, the trailing axes kept.
  const Segmented e = segmented(s.get(), u, "mesh", {}, 2);
  CHECK(e.status == 0 && (e.extents == Ids{0, 2}) && (e.row_offsets == Ids{0}));
  CHECK(e.instance_ids.empty() && e.values.empty() && e.missing == 0);
}

// The same site IDs in all instances are a stronger claim than equal
// point counts. Dense fields and correspondences use those IDs. A
// contract's fields require the positions themselves to be fixed as well.
void test_moving_supports() {
  const gamut_test::Writing old("3.0");
  ex::Study s = query(false);
  auto& grid = s.supports[0];
  grid.kind = ex::SupportKind::Moving;
  grid.instance_ids = {kBig};
  grid.selectors = {0};
  CHECK(outcome([&] { ex::validate(s); }) == "ok");
  CHECK(requested(s) == "P2");
  s.supports.push_back(fixed("out", {3}, {9, 9}));
  s.quantities.push_back(declared("y", "K", "out", {}));
  s.quantities.back().values = std::vector<double>{9};
  auto model = fixed_contract();
  model.layout.supports[0] = s.supports[0];
  model.layout.supports[0].selectors.edit().clear();
  CHECK(outcome([&] { ex::validate_contract(model); }) == "M6");
  auto turned = fixed_contract();
  ex::Support& out = turned.layout.supports[1];
  out.kind = ex::SupportKind::Moving;
  out.instance_ids = {kBig};
  CHECK(outcome([&] { ex::validate_contract(turned); }) == "M6");
  ex::Attribution claim;
  claim.model_id = "model";
  claim.model_revision = 1;
  claim.query_id = "source";
  claim.query_revision = 1;
  claim.operations = ex::Bindings{{"map", map_binding()}};
  s.attribution = claim;
  CHECK(outcome([&] { ex::validate(s); }) == "P7");
  s.attribution.reset();
  s.correspondences = {{"tip", "in", "out", {2}, {3}}};
  CHECK(outcome([&] { ex::validate(s); }) == "ok");

  // A second catalog may use the same instance ID and select a
  // different instance. Even an unused entry survives publication.
  ex::Support sensor = fixed("sensor", {9}, {9, 9, 9, 9});
  sensor.kind = ex::SupportKind::Moving;
  sensor.instance_ids = {kBig, 10};
  sensor.selectors = {1};
  ex::add_moving_support(s, sensor);
  const std::string file = published(s, "moving.nc");
  const auto back = ex::read_study(file);
  CHECK(ex::same_study(s, back));
  auto other = s;
  other.supports.back().selectors = {0};
  CHECK(!ex::same_study(s, other));
  other = s;
  other.supports.back().points.edit()[0] = -0.;
  CHECK(!ex::same_study(s, other));
  other = s;
  other.supports.back().instance_ids.edit()[0] -= 1;
  CHECK(!ex::same_study(s, other));

  // There is just one row and one instance. Only scales distinguish them.
  auto changed = [&](const std::function<bool(hid_t)>& edit) {
    return read_outcome(broken(file, "moved.nc", edit));
  };
  CHECK(changed([](hid_t f) {
    return reattach(f, "gamut_points_in", "gamut_instances_in", "row", 0);
  }) == "X6");
  CHECK(changed([](hid_t f) {
    return reattach(f, "gamut_selector_in", "row", "gamut_instances_in", 0);
  }) == "X6");
  CHECK(changed([](hid_t f) { return poke(f, "gamut_selector_in", 0, 1); }) == "X13");
  CHECK(changed([](hid_t f) { return text_attr(f, "in", "gamut_group", "out"); }) == "X3");
  CHECK(changed([](hid_t f) { return text_attr(f, "out", "gamut_group", "in"); }) == "X2");

  ex::Study empty;
  sensor.selectors.edit().clear();
  sensor.points.edit().clear();
  sensor.instance_ids.edit().clear();
  sensor.dimensions = 3;
  ex::add_moving_support(empty, sensor);
  empty.metadata.file_id = "empty";
  empty.metadata.revision = 1;
  CHECK(ex::same_study(ex::read_study(published(empty, "no_rows.nc")), empty));
  // The coordinates alone would consume the entire numeric budget.
  const ex::MovingCounts full{16, k24, 0, 16 * k24, 1};
  CHECK(outcome([&] { ex::check_moving_counts({0, 1, 1, 0, 1}, "grid"); }) == "X13");
  CHECK(outcome([&] { ex::check_moving_counts(full, "grid"); }) == "ok");
  CHECK(outcome([&] { ex::check_moving_bytes_with(empty, full, "grid"); }) == "X11");
  CHECK(outcome([&] {
          ex::check_unmarked_counts(ex::MovingCounts{17, k24, 0, 17 * k24, 1}, "grid");
        }) == "X11");

  // An empty catalog cannot supply even a single position. The first
  // revision supplies two catalogs in a different site order. Distinct
  // instance IDs with identical points stay distinct, including an
  // unselected one.
  ex::Study start, batch;
  start.metadata.file_id = "instruments";
  start.metadata.revision = 1;
  batch.rows = {20, 30};
  for (const std::string name : {"left", "right"}) {
    auto track = fixed(name, {5, 6}, {});
    track.kind = ex::SupportKind::Moving;
    ex::add_moving_support(start, track);
    track.site_ids = {6, 5};
    track.instance_ids = {8, kBig, 9};
    track.points = {0, 1, -0., 0, 0, 1, -0., 0, 3, 4, 1, 2};
    track.selectors = name == "left" ? Ids{2, 2} : Ids{1, 0};
    ex::add_moving_support(batch, track);
  }
  // The catalogs have no common instance. Sites and cells must
  // still agree, even before the first observations arrive.
  auto renamed = batch;
  renamed.supports[0].site_ids.edit()[0] = 7;
  CHECK(outcome([&] { ex::validate(renamed); }) == "ok");
  CHECK(outcome([&] { ex::compose_revision(start, renamed, 2); }) == "R3");
  start.supports[0].cells = ex::Cells{{7}, {3}, {0, 2}, {5, 6}};
  batch.supports[0].cells = ex::Cells{{7}, {3}, {0, 2}, {6, 5}};
  CHECK(outcome([&] { ex::validate(batch); }) == "ok");
  CHECK(outcome([&] { ex::compose_revision(start, batch, 2); }) == "R3");
  batch.supports[0].cells = start.supports[0].cells;
  const auto joined = ex::compose_revision(start, batch, 2);
  CHECK((joined.supports[0].selectors == Ids{2, 2}));
  CHECK((joined.supports[1].selectors == Ids{1, 0}));
  for (const auto& track : joined.supports) {
    CHECK((track.site_ids == Ids{5, 6}));
    CHECK((track.instance_ids == Ids{8, kBig, 9}));
    CHECK((track.points == std::vector<double>{-0., 0, 0, 1, -0., 0, 0, 1, 1, 2, 3, 4}));
    CHECK(std::signbit(track.points[0]));
  }
  batch.rows = {40, 50};
  CHECK(outcome([&] { ex::compose_revision(joined, batch, 3); }) == "ok");
  batch.supports[0].points.edit()[0] = 1.;  // unused instance 8 in both
  CHECK(outcome([&] { ex::compose_revision(joined, batch, 3); }) == "R3");

  // A prospective revision can exhaust the byte allowance before it
  // exhausts the position count. A vertex cell tips it over the limit.
  ex::Support& line = empty.supports.front();
  line.dimensions = 1;
  line.site_ids = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
  const auto instances = (ex::kMaxTotalBytes / 8 - 16) / 17;
  ex::ChangingPlan plan;
  plan[line.name] = {instances, 16, 0, 0, 1};
  const auto limit = [&] { ex::check_row_limits(empty, 0, {}, plan); };
  CHECK(outcome(limit) == "ok");
  line.cells = ex::Cells{{91}, {1}, {0, 1}, {1}};
  CHECK(outcome([&] { ex::validate(empty); }) == "ok");
  CHECK(outcome(limit) == "X11");
  --plan[line.name].instances;
  CHECK(outcome(limit) == "ok");
}

// Three instances share one catalog. The first two reuse site and cell
// IDs. The third has a site and no cell. The batch reverses both the site
// order and the cell order of the second instance and adds a fourth.
ex::Study rails(bool batch) {
  using gamut_core::DType;
  ex::Study s;
  if (batch) {
    s.rows = {5, 6, 8};
    s.supports = {ex::changing_support("rail", "m", {0, 3, 2}, {0, 3, 5, 7},
                                       {3, 2, 1, 1, 9, 2, 1}, {4, 2, 0, 0, 9, 1, 0},
                                       {0, 1, 2}, 1, "part")};
    ex::set_changing_cells(s, "rail", {{kBig, 7, 7, 7}, {3, 3, 3, 3}, {0, 2, 4, 6, 8},
                                        {2, 3, 1, 2, 1, 9, 1, 2}, {0, 2, 3, 4}});
  } else {
    s.metadata.file_id = "rails";
    s.metadata.revision = 1;
    s.rows = {49, 7, 31, 64};
    s.supports = {ex::changing_support("rail", "m", {2, 0, 1}, {0, 2, 5, 6},
                                       {1, 2, 1, 2, 3, 5}, {0, 1, 0, 2, 4, 5},
                                       {0, 1, 0, 2}, 1, "part")};
    ex::set_changing_cells(s, "rail", {{7, 7, kBig}, {3, 3, 3}, {0, 2, 4, 6},
                                        {1, 2, 1, 2, 2, 3}, {0, 1, 3, 3}});
  }
  s.labels = {{"part", "group", {"long", "tip", "short", "spare"}, DType::Int32,
               batch ? Ids{0, 3, 2} : Ids{2, 0, 2, 1}}};
  s.mesh_labels = {
      {"station", ex::Association::Node, "rail", {}, DType::Int64,
       batch ? Ids{33, 22, 11, kBig, 99, 2, 1} : Ids{1, 2, 11, 22, 33, 5}},
      {"material", ex::Association::Cell, "rail", {"steel", "copper"}, DType::Int32,
       batch ? Ids{0, 1, 1, 0} : Ids{0, 1, 0}}};
  s.axes = {coordinates("freq", "Hz", {1, 2})};
  auto load = declared("load", "N", "rail", {"freq"});
  load.association = ex::Association::Cell;
  auto v = ramp(8);
  Codes why(8, ex::kPresent);
  if (batch) {
    v[0] = kNan;
    why[0] = ex::kFailed;
  }
  supply(s, load, v, why, 3);
  supply(s, declared("temp", "K", "rail", {}), ramp(batch ? 7 : 8), {}, 3);
  ex::validate(s);
  return s;
}

void test_instance_cells() {
  // The catalog alone fits. Reusing it once more exceeds the
  // independent limit on cell samples without adding any stored cells.
  ex::ChangingCounts full{1, 1, 16, 16, 1, true, k24, k24, 16 * k24};
  CHECK(outcome([&] { ex::check_changing_counts(full, "rail"); }) == "ok");
  ++full.rows;
  ++full.samples;
  full.cell_samples += k24;
  CHECK(outcome([&] { ex::check_changing_counts(full, "rail"); }) == "ok");
  CHECK(outcome([&] { ex::check_unmarked_counts(full, "rail"); }) == "X11");
  const auto base = rails(false);
  const auto batch = rails(true);
  const auto& q = *base.find_quantity("load");
  CHECK((base.supports[0].cells->row_offsets == Ids{0, 1, 3, 4, 4}));
  CHECK((base.supports[0].row_offsets == Ids{0, 2, 5, 7, 8}));
  const auto block = ex::select_block(base, q, {64, 31, 7}, {{"freq", 1, 1}});
  CHECK(block.packed && is(block.shape.dims[0], ex::DimensionRole::CellSamples, "rail", 3));
  CHECK((block.instance_ids == Ids{1, 2, 0}));
  CHECK((covered(block) == Positions{7, 3, 5}));
  CHECK(ex::select_block(base, q, {64}, {}).shape.dims[0].extent == 0);
  CHECK(outcome([&] { ex::select_block(base, q, {31}, {{"rail", 0, 1}}); }) == "error");
  auto wrong = base;
  wrong.supports[0].cells->node_ids.edit()[0] = 3;  // exists in a different instance
  CHECK(outcome([&] { ex::validate(wrong); }) == "X14");
  wrong = base;
  wrong.supports[0].cells->ids.edit()[2] = 7;
  CHECK(outcome([&] { ex::validate(wrong); }) == "X7");
  wrong = base;
  wrong.labels[0].codes.edit()[0] = 0;
  CHECK(outcome([&] { ex::validate(wrong); }) == "X13");
  wrong = base;
  wrong.mesh_labels[0].codes.edit().resize(8);  // observed sites, not stored sites
  CHECK(outcome([&] { ex::validate(wrong); }) == "X5");

  const auto joined = ex::compose_revision(base, batch, 2);
  const auto& s = joined.supports[0];
  CHECK((s.instance_ids == Ids{2, 0, 1, 3}));
  CHECK((s.selectors == Ids{0, 1, 0, 2, 1, 3, 0}));
  CHECK((s.cells->instance_offsets == Ids{0, 1, 3, 3, 4}));
  CHECK((s.cells->row_offsets == Ids{0, 1, 3, 4, 4, 6, 7, 8}));
  CHECK((s.cells->offsets == Ids{0, 2, 4, 6, 8}));
  CHECK((s.cells->node_ids == Ids{1, 2, 1, 2, 2, 3, 1, 9}));
  CHECK((joined.find_mesh_label("station")->codes == Ids{1, 2, 11, 22, 33, 5, kBig, 99}));
  CHECK((joined.find_mesh_label("material")->codes == Ids{0, 1, 0, 1}));
  const auto& load = *joined.find_quantity("load");
  const auto& forces = ex::float64_values(load, "load");
  CHECK(forces[8] == 2.5 && forces[9] == 3.5 && std::isnan(forces[10]));
  CHECK(load.reasons[10] == ex::kFailed && load.reasons[8] == ex::kPresent);
  const auto& temp = ex::float64_values(*joined.find_quantity("temp"), "temp");
  CHECK(temp[8] == 2.5 && temp[9] == 1.5 && temp[10] == .5 && temp[14] == 5.5);
  for (int i = 0; i < 4; ++i) {
    auto altered = batch;
    if (i == 0) std::swap(altered.supports[0].cells->node_ids.edit()[0],
                          altered.supports[0].cells->node_ids.edit()[1]);
    if (i == 1) ++altered.mesh_labels[0].codes.edit()[0];
    if (i == 2) ++altered.mesh_labels[1].codes.edit()[0];
    if (i == 3) altered.supports[0].group.reset();
    CHECK(outcome([&] { ex::validate(altered); }) == "ok");
    CHECK(outcome([&] { ex::compose_revision(base, altered, 2); }) == "R3");
  }
  const auto file = published(joined, "rails.nc");
  CHECK(ex::same_study(joined, gamut_test::without_places(ex::read_study(file))));
  const auto altered = [&](const char* name, hsize_t at, std::int64_t value) {
    return read_outcome(broken(file, "rail-edit.nc", [&](hid_t f) {
      return poke(f, name, at, value);
    }));
  };
  CHECK(altered("gamut_cell_nodes_rail", 0, 3) == "X14");
  CHECK(altered("gamut_cell_starts_rail", 1, 2) == "X13");
  CHECK(altered("gamut_cells_rail", 1, kBig) == "X7");
  ex::Study empty;
  empty.supports = {ex::changing_support("rail", "m", {}, {0}, {}, {}, {})};
  ex::set_changing_cells(empty, "rail", {{}, {}, {0}, {}, {0}});
  empty.metadata.file_id = "empty";
  empty.metadata.revision = 1;
  CHECK(ex::same_study(empty, gamut_test::without_places(
                                  ex::read_study(published(empty, "empty_cells.nc")))));

  // Row 1 selects the instance with no cells. Even the unused instance
  // must keep its labels, though new instances can reuse its cell IDs.
  empty.metadata.file_id = "tooling";
  empty.metadata.revision = 1;
  empty.mesh_labels = {{"tool", ex::Association::Cell, "rail", {}, gamut_core::DType::Int64, {}}};
  ex::Study unused;
  unused.rows = {1};
  unused.supports = {ex::changing_support("rail", "m", {3, 7}, {0, 1, 3}, {1, 1, 2},
                                         {1, 0, 1, 0, 2, 0}, {0})};
  ex::set_changing_cells(unused, "rail", {{2}, {3}, {0, 2}, {2, 1}, {0, 0, 1}});
  unused.mesh_labels = empty.mesh_labels;
  unused.mesh_labels[0].codes = {8};
  const auto seeded = ex::compose_revision(empty, unused, 2);
  CHECK((seeded.supports[0].cells->row_offsets == Ids{0, 0}));
  CHECK((seeded.supports[0].cells->instance_offsets == Ids{0, 0, 1}));
  CHECK((seeded.mesh_labels[0].codes == Ids{8}));
  unused.rows = {2};
  unused.mesh_labels[0].codes = {9};
  CHECK(outcome([&] { ex::compose_revision(seeded, unused, 3); }) == "R3");
  unused.supports[0].instance_ids = {8, 9};
  const auto more = ex::compose_revision(seeded, unused, 3);
  CHECK((more.supports[0].cells->ids == Ids{2, 2}));
  CHECK((more.supports[0].cells->instance_offsets == Ids{0, 0, 1, 1, 2}));
  CHECK((more.mesh_labels[0].codes == Ids{8, 9}));
}

void test_local_cell_buffers() {
  const gamut_test::Writing old("3.0");
  Handle s = handle();
  auto* raw = s.get();
  gamut_error err;
  const int64_t row = 3, part[] = {0, 1}, site = 17, slot = 0;
  const uint8_t vertex = 1;
  const double x = 4;
  CHECK(gamut_exchange_set_rows(raw, &row, 1, &err) == 0);
  CHECK(gamut_exchange_add_changing_support_nd(raw, "frame", "m", 1, &row, 1, part, 2,
                                               &site, 1, &x, 1, &slot, 1, &err) == 0);
  // A missing boundary or oversized array is refused before a buffer is read.
  const auto attempt = [&](int64_t boundaries, int64_t refs) {
    return c_outcome(gamut_exchange_set_changing_cells(raw, "frame", nullptr, boundaries,
                                                       nullptr, 1, nullptr, 1, nullptr, 2,
                                                       nullptr, refs, &err), err);
  };
  CHECK(attempt(1, 1) == "X13");
  CHECK(attempt(2, (int64_t{1} << 28) + 1) == "X11");
  CHECK(gamut_exchange_set_changing_cells(raw, "frame", part, 2, &kBig, 1, &vertex, 1,
                                           part, 2, &site, 1, &err) == 0);
  int64_t got = -1, bounds[] = {-1, -1}, id = -1;
  CHECK(gamut_exchange_cell_counts(raw, 0, &got, nullptr, &err) != 0 && got == -1);
  const auto copy = [&](int64_t n, int64_t refs) {
    return gamut_exchange_changing_cells(raw, 0, bounds, n, &id, 1, nullptr, 0,
                                          nullptr, 0, &got, refs, &err);
  };
  CHECK(copy(1, 1) != 0 && copy(2, 0) != 0);
  CHECK(bounds[0] == -1 && bounds[1] == -1 && id == -1 && got == -1);
  CHECK(copy(2, 1) == 0);
  CHECK(bounds[0] == 0 && bounds[1] == 1 && id == kBig && got == site);
  // A rank-one cell field exposes its sample dimension at 0. Calls
  // that cannot return row offsets point to the matching block reader.
  const double pressure = 11.;
  CHECK(gamut_exchange_add_cell_quantity(raw, "pressure", "Pa", "frame", nullptr, 0,
                                         GAMUT_FLOAT64, &pressure, 1, nullptr, 0, &err) == 0);
  int role = -1;
  int64_t rank = -1, size = -1;
  CHECK(gamut_exchange_quantity_info(raw, 0, nullptr, 0, nullptr, 0, nullptr, 0,
                                     &rank, &size, &err) == 0);
  CHECK(rank == 1 && size == 1);
  CHECK(gamut_exchange_quantity_dimension(raw, 0, 0, &role, nullptr, 0, &size, &err) == 0);
  CHECK(role == GAMUT_EXCHANGE_CELL_SAMPLE_DIMENSION && size == 1);
  CHECK(gamut_exchange_quantity_values(raw, 0, nullptr, 0, &err) != 0);
  CHECK(std::strstr(err.message, "gamut_exchange_changing_cell_block") != nullptr);
  CHECK(gamut_exchange_cell_block(raw, 0, "frame", &row, 1, nullptr, 0, nullptr, 0,
                                  GAMUT_FLOAT64, nullptr, 0, nullptr, 0, nullptr, nullptr,
                                  &err) != 0);
  CHECK(std::strstr(err.message, "gamut_exchange_changing_cell_block") != nullptr);
}

void test_moving_buffers() {
  const Handle h = handle();
  auto* s = h.get();
  gamut_error err;
  const std::int64_t row = 4, site = 7, selector = 0;
  const double xy[] = {-0., 1.};
  CHECK(gamut_exchange_set_rows(s, &row, 1, &err) == 0);
  CHECK(gamut_exchange_add_moving_support(s, "wall", "m", 2, &kBig, 1, &site, 1,
                                          xy, 2, &selector, 1, nullptr, &err) == 0);
  CHECK(gamut_exchange_set_rows(s, &row, 1, &err) != 0);
  CHECK(gamut_exchange_support_sites(s, 0, nullptr, 0, nullptr, 0, &err) != 0);
  CHECK(gamut_exchange_support_catalog(s, 0, nullptr, 0, nullptr, 0, nullptr, 0,
                                       nullptr, 0, &err) != 0);
  std::int64_t id = -1, position = -1;
  double got[] = {9, 9};
  int present = -1;
  char label[] = "x";
  auto read = [&](int d, int capacity) {
    return gamut_exchange_moving_support(s, 0, d, &id, 1, nullptr, 0, got, 2, &position,
                                         capacity, &present, label, sizeof(label), &err);
  };
  CHECK(read(1, 1) != 0);
  CHECK(read(2, 0) != 0);
  CHECK(id == -1 && position == -1 && got[0] == 9 && got[1] == 9 && present == -1);
  CHECK(read(2, 1) == 0);
  CHECK(id == kBig && position == 0 && got[0] == 0 && std::signbit(got[0]) && got[1] == 1);
  CHECK(present == 0 && label[0] == 'x');

  const char* shapes[] = {"round"};
  CHECK(gamut_exchange_add_row_label(s, "shape", "group", shapes, 1, GAMUT_INT64,
                                      &selector, 1, &err) == 0);
  CHECK(gamut_exchange_add_moving_support(s, "tip", "m", 2, &selector, 1, &site, 1,
                                          xy, 2, &selector, 1, "shape", &err) == 0);
  auto group = [&](char* name, std::size_t n) {
    return gamut_exchange_moving_support(s, 1, 2, &id, 1, nullptr, 0, nullptr, 0,
                                         nullptr, 0, &present, name, n, &err);
  };
  CHECK(group(label, sizeof(label)) != 0);
  CHECK(id == kBig && present == 0 && label[0] == 'x');
  char name[6]{};
  CHECK(group(name, sizeof(name)) == 0);
  CHECK(id == 0 && present == 1 && std::string(name) == "shape");
}

}  // namespace

int main() {
  const gamut_test::ScratchDir dir("exchange_changing_files");
  g_dir = &dir;
  test_shapes();
  test_supply();
  test_select_support();
  test_blocks();
  test_structure();
  test_zero_rows();
  test_counts();
  test_fixed_only();
  test_moving_supports();
  test_moving_buffers();
  test_instance_cells();
  test_local_cell_buffers();
  test_file_roundtrip();
  test_file_mutations();
  // The C interface.
  test_c_roundtrip();
  test_coordinate_counts();
  test_cell_buffers();
  test_component_buffers();
  test_mesh_label_buffers();
  test_c_misuse();
  test_c_sentinels();
  test_c_two_supports();
  std::printf("exchange_changing_tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
