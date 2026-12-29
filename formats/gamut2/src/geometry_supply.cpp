#include "geometry_supply.hpp"

#include <algorithm>
#include <utility>

#include "names.hpp"
#include "spool.hpp"
#include "types.hpp"

namespace gamut_core {
namespace exchange {

namespace {

using internal::format_i64;

void need(bool ok, const char* rule, const std::string& message, const std::string& path) {
  if (!ok) throw Error(rule, message, path);
}

// A smaller array stays in memory until the study is written.
const std::uint64_t kSpooledBytes = std::uint64_t(1) << 20;

// An array on its way: in memory, or in the study's file.
template <class T>
class Part {
 public:
  Part(const std::shared_ptr<Spool>& spool, const std::string& name, DType dtype,
       std::vector<hsize_t> shape) {
    std::uint64_t n = 1;
    for (const hsize_t e : shape) n *= e;   // of counts that were checked
    if (spool && n >= kSpooledBytes / sizeof(T)) {
      writer_ = std::make_unique<SpoolWriter<T>>(spool, name, dtype, std::move(shape));
    } else {
      held_.reserve(static_cast<std::size_t>(n));
    }
  }
  void append(const T* values, std::size_t n) {
    if (writer_) {
      writer_->append(values, n);
    } else {
      held_.insert(held_.end(), values, values + n);
    }
  }
  Array<T> array() { return writer_ ? writer_->array() : Array<T>(std::move(held_)); }
  void keep() {
    if (writer_) writer_->keep();
  }

 private:
  std::vector<T> held_;
  std::unique_ptr<SpoolWriter<T>> writer_;
};

// Offsets that start at 0 and never fall.
void check_offsets(const Array<std::int64_t>& offsets, std::size_t instances, const char* what,
                   const std::string& path) {
  need(offsets.size() == instances + 1 && offsets[0] == 0, "X13",
       path + " needs one more " + what + " offset than its " + std::to_string(instances) +
           " instances, the first 0",
       path);
  for (std::size_t k = 0; k < instances; ++k) {
    need(offsets[k] <= offsets[k + 1], "X13", path + ": its " + what + " offsets fall at instance " +
                                                  std::to_string(k), path);
  }
}

std::size_t part_of(const Array<std::int64_t>& offsets, std::size_t k) {
  return static_cast<std::size_t>(offsets[k + 1] - offsets[k]);
}

}  // namespace

struct GeometrySupply::Arrays {
  Part<double> points;
  std::optional<Part<std::int64_t>> sites;
  std::optional<Part<std::int64_t>> cells, offsets, node_ids;
  std::optional<Part<std::uint8_t>> types;
};

GeometrySupply::~GeometrySupply() = default;
GeometrySupply::GeometrySupply(GeometrySupply&&) noexcept = default;
GeometrySupply& GeometrySupply::operator=(GeometrySupply&&) noexcept = default;

GeometrySupply::GeometrySupply(const Study& study, Support s, std::uint64_t refs)
    : s_(std::move(s)), refs_(refs), path_(support_path(s_.name)) {
  check_unused(study, s_.name, path_);
  const std::size_t instances = s_.instance_ids.size();
  const hsize_t width = s_.dimensions;
  const std::shared_ptr<Spool> spool = spool_for(study);
  if (s_.moving()) {
    const std::size_t sites = s_.site_ids.size();
    const MovingCounts counts{instances, sites, s_.selectors.size(),
                              std::uint64_t(instances) * sites * width, s_.dimensions};
    check_moving_bytes_with(study, counts, path_);
    arrays_.reset(new Arrays{{spool, "gamut_points_" + s_.name, DType::Float64,
                              {instances, sites, width}}, {}, {}, {}, {}, {}});
    return;
  }
  check_offsets(s_.geometry, instances, "geometry", path_);
  const auto sites = static_cast<hsize_t>(s_.geometry[instances]);
  // An instance counted without sites comes with a reason later.
  const bool reasons = study.version != Version::V3_0 &&
                       std::adjacent_find(s_.geometry.begin(), s_.geometry.end()) != s_.geometry.end();
  check_catalog_bytes_with(study, {instances, s_.geometry.size(), sites, s_.selectors.size(),
                                   s_.dimensions, reasons}, path_);
  arrays_.reset(new Arrays{{spool, "gamut_points_" + s_.name, DType::Float64, {sites, width}},
                           Part<std::int64_t>(spool, "gamut_ids_" + s_.name, DType::Int64, {sites}),
                           {}, {}, {}, {}});
  if (!s_.cells) return;
  check_offsets(s_.cells->instance_offsets, instances, "cell", path_);
  const auto cells = static_cast<hsize_t>(s_.cells->instance_offsets[instances]);
  Arrays& a = *arrays_;
  a.cells.emplace(spool, "gamut_cells_" + s_.name, DType::Int64, std::vector<hsize_t>{cells});
  a.types.emplace(spool, "gamut_cell_types_" + s_.name, DType::UInt8, std::vector<hsize_t>{cells});
  a.offsets.emplace(spool, "gamut_cell_offsets_" + s_.name, DType::Int64,
                    std::vector<hsize_t>{cells + 1});
  a.node_ids.emplace(spool, "gamut_cell_nodes_" + s_.name, DType::Int64,
                     std::vector<hsize_t>{refs_});
  const std::int64_t zero = 0;
  a.offsets->append(&zero, 1);
}

void GeometrySupply::need_next(std::int64_t instance) const {
  const std::size_t instances = s_.instance_ids.size();
  need(next_ < instances, "X13",
       path_ + " has its " + std::to_string(instances) + " instances already", path_);
  need(s_.instance_ids[next_] == instance, "X13",
       path_ + ": instance ID " + format_i64(instance) + " is given and instance ID " +
           format_i64(s_.instance_ids[next_]) + " is next; they come in catalog order",
       path_);
}

void GeometrySupply::append_none(std::int64_t instance, std::uint8_t reason) {
  need_next(instance);
  const std::string where = path_ + ", instance ID " + format_i64(instance);
  need(!s_.moving(), "X13", where + " has positions; an instance of a moving support has every site", path_);
  need(reason != kPresent && reason <= kMaxReason, "X12",
       where + " has no sites and the reason code " + std::to_string(reason) +
           "; the code says why, from 1 (not observed) to 5 (not applicable)", path_);
  need(part_of(s_.geometry, next_) == 0 && (!s_.cells || part_of(s_.cells->instance_offsets, next_) == 0), "X13",
       where + " is given without sites and was counted with some", path_);
  reasons_.resize(next_, kPresent);
  reasons_.push_back(reason);
  ++next_;
}

void GeometrySupply::append(std::int64_t instance, const InstancePart& part) {
  need_next(instance);
  const std::string where = path_ + ", instance ID " + format_i64(instance);
  const std::size_t sites =
      s_.moving() ? s_.site_ids.size() : part_of(s_.geometry, next_);
  need(part.sites == (s_.moving() ? 0 : sites), "X13",
       where + " is given " + std::to_string(part.sites) + " site IDs and " +
           (s_.moving() ? "takes none; the support has them" : "has " + std::to_string(sites)),
       path_);
  need(s_.moving() || sites > 0, "X13", where + " has no sites; give the reason why in their place", path_);
  need(part.coordinates == sites * s_.dimensions, "X5",
       where + " is given " + std::to_string(part.coordinates) + " coordinates and has " +
           std::to_string(sites) + " sites of " + std::to_string(s_.dimensions),
       path_);
  const std::size_t cells = s_.cells && !s_.moving() ? part_of(s_.cells->instance_offsets, next_) : 0;
  need(part.cells == cells, "X13",
       where + " is given " + std::to_string(part.cells) + " cells and has " + std::to_string(cells),
       path_);
  need(part.n_offsets == (cells > 0 ? cells + 1 : 0) ||
           (cells == 0 && part.n_offsets == 1 && part.offsets[0] == 0),
       "X14", where + " needs one more cell offset than its cells", path_);
  std::vector<std::int64_t> ends;
  if (cells > 0) {
    need(part.offsets[0] == 0 && part.offsets[cells] >= 0 &&
             static_cast<std::uint64_t>(part.offsets[cells]) == part.refs,
         "X14", where + ": the cell offsets run from 0 to the number of node IDs given", path_);
    need(part.refs <= refs_ - refs_given_, "X14",
         where + " brings the cells to more than the " + std::to_string(refs_) +
             " node IDs declared", path_);
    ends.reserve(cells);
    for (std::size_t k = 1; k <= cells; ++k) {
      need(part.offsets[k] >= part.offsets[k - 1], "X14", where + ": its cell offsets fall", path_);
      ends.push_back(part.offsets[k] + static_cast<std::int64_t>(refs_given_));
    }
  } else {
    need(part.refs == 0, "X14", where + " has node IDs without cells", path_);
  }
  // Nothing of an instance is kept unless all of it fits.
  Arrays& a = *arrays_;
  a.points.append(part.points, part.coordinates);
  if (a.sites) a.sites->append(part.site_ids, part.sites);
  if (cells > 0) {
    a.cells->append(part.cell_ids, cells);
    a.types->append(part.types, cells);
    a.offsets->append(ends.data(), cells);
    a.node_ids->append(part.node_ids, part.refs);
    refs_given_ += part.refs;
  }
  ++next_;
}

void GeometrySupply::add_to(Study& study) {
  const std::size_t instances = s_.instance_ids.size();
  need(next_ == instances, "X13",
       path_ + ": " + std::to_string(next_) + " of its " + std::to_string(instances) +
           " instances are supplied" +
           (next_ < instances ? "; the next is instance ID " + format_i64(s_.instance_ids[next_])
                              : std::string()),
       path_);
  need(refs_given_ == refs_, "X14",
       path_ + ": its cells hold " + std::to_string(refs_given_) + " node IDs and declare " +
           std::to_string(refs_),
       path_);
  Arrays& a = *arrays_;
  Support s = s_;
  s.points = a.points.array();
  if (s.moving()) {
    add_moving_support(study, std::move(s));
  } else {
    s.site_ids = a.sites->array();
    if (!reasons_.empty()) {
      std::vector<std::uint8_t> reasons = reasons_;
      reasons.resize(instances, kPresent);
      s.reasons = Array<std::uint8_t>(std::move(reasons));
    }
    if (s.cells) {
      s.cells->ids = a.cells->array();
      s.cells->types = a.types->array();
      s.cells->offsets = a.offsets->array();
      s.cells->node_ids = a.node_ids->array();
    }
    // What the row offsets are derived from; all else is checked as it joins.
    check_support_index(s);
    s.row_offsets = derive_row_offsets(s.geometry, s.selectors, path_);
    if (s.cells) {
      s.cells->row_offsets =
          derive_cell_row_offsets(s.cells->instance_offsets, s.selectors, path_);
    }
    add_changing_support(study, std::move(s));
  }
  a.points.keep();
  if (a.sites) a.sites->keep();
  if (a.cells) a.cells->keep();
  if (a.types) a.types->keep();
  if (a.offsets) a.offsets->keep();
  if (a.node_ids) a.node_ids->keep();
}

}  // namespace exchange
}  // namespace gamut_core
