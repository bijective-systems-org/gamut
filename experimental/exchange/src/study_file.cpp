// The HDF5 mapping of a gamut-draft/2 study (SPEC.md section 3): the
// writer, and a reader that checks every object of the layout before it
// hands the study to the same validation the writer uses.
#include "study.hpp"

#include <hdf5.h>

#include <initializer_list>
#include <map>
#include <set>
#include <utility>

#include "h5.hpp"
#include "names.hpp"
#include "types.hpp"

namespace gamut_core {
namespace exchange {

namespace {

using internal::DsetInfo;
using internal::File;
using internal::Id;
using internal::RawAttr;

// The names of the layout.
const char kMarkerAttr[] = "gamut_draft";
const char kKindAttr[] = "gamut_kind";
const char kUnitsAttr[] = "units";
const char kSupportAttr[] = "gamut_support";
const char kFromAttr[] = "gamut_from";
const char kToAttr[] = "gamut_to";
const char kFileIdAttr[] = "file_id";
const char kRevisionAttr[] = "revision";
const char kParentAttr[] = "parent_revision";
const char kNoteAttr[] = "note";
const char kMarkingAttr[] = "marking";
const char kRow[] = "row";
const char kXyDim[] = "gamut_xy";
const char kEndDim[] = "gamut_end";
const char kPointsPrefix[] = "gamut_points_";
const char kPairsPrefix[] = "gamut_pairs_";
// How netCDF-C names a dimension that has no coordinate variable.
const char kDimensionPhrase[] = "This is a netCDF dimension but not a netCDF variable.";

// The values of gamut_kind.
const char kSupportKind[] = "support";
const char kPointsKind[] = "points";
const char kScalarKind[] = "scalar";
const char kNodeKind[] = "node";
const char kCorrespondenceKind[] = "correspondence";

// HDF5 and netCDF attributes that carry the layout, not the study.
const std::set<std::string> kMachinery = {"CLASS", "NAME", "REFERENCE_LIST", "DIMENSION_LIST",
                                          "_NCProperties"};

void need(bool ok, const char* rule, const std::string& message, const std::string& path) {
  if (!ok) throw Error(rule, message, path);
}

std::string quoted(const std::string& s) { return "\"" + s + "\""; }
std::string at_root(const std::string& name) { return "/" + name; }
std::string points_of(const std::string& support) { return kPointsPrefix + support; }
std::string pairs_of(const std::string& correspondence) { return kPairsPrefix + correspondence; }
bool starts_with(const std::string& s, const std::string& prefix) {
  return s.compare(0, prefix.size(), prefix) == 0;
}
hsize_t extent(std::size_t n) { return static_cast<hsize_t>(n); }
AttrValue text(const std::string& s) { return AttrValue::text(s); }

// --- writing -------------------------------------------------------------

// A coordinate variable: the dimension `name` and its int64 IDs.
void write_coordinate(File& f, const std::string& name, const std::vector<std::int64_t>& ids) {
  const std::string path = at_root(name);
  const hsize_t n = extent(ids.size());
  f.create_dataset(path, DType::Int64, 0, {n}, {}, {}, {}, true);
  f.write(path, DType::Int64, {0}, {n}, ids.data());
  f.mark_coordinate_scale(path, name);
}

// A contiguous dataset of `shape`, written whole, axis k attached to the
// dimension scale scales[k].
void write_array(File& f, const std::string& name, DType dtype, const std::vector<hsize_t>& shape,
                 const void* data, const std::vector<std::string>& scales) {
  const std::string path = at_root(name);
  f.create_dataset(path, dtype, 0, shape, {}, {}, {});
  f.write(path, dtype, std::vector<hsize_t>(shape.size(), 0), shape, data);
  for (std::size_t axis = 0; axis < scales.size(); ++axis) {
    f.attach_scale(path, at_root(scales[axis]), static_cast<unsigned>(axis));
  }
}

void write_layout(File& f, const Study& s) {
  const Metadata& m = s.metadata;
  f.write_attr("/", kMarkerAttr, text(kDraftFormat));
  if (m.file_id) f.write_attr("/", kFileIdAttr, text(*m.file_id));
  if (m.revision) f.write_attr("/", kRevisionAttr, AttrValue::integer(*m.revision));
  if (m.parent_revision) f.write_attr("/", kParentAttr, AttrValue::integer(*m.parent_revision));
  if (m.note) f.write_attr("/", kNoteAttr, text(*m.note));
  if (m.marking) f.write_attr("/", kMarkingAttr, text(*m.marking));

  write_coordinate(f, kRow, s.rows);
  const hsize_t rows = extent(s.rows.size());

  if (!s.supports.empty()) f.make_scale(at_root(kXyDim), 2, false);
  for (const Support& sup : s.supports) {
    write_coordinate(f, sup.name, sup.site_ids);
    f.write_attr(at_root(sup.name), kKindAttr, text(kSupportKind));
    // The units belong to the coordinates, not to the site IDs.
    const std::string points = points_of(sup.name);
    write_array(f, points, DType::Float64, {extent(sup.site_ids.size()), 2}, sup.points.data(),
                {sup.name, kXyDim});
    f.write_attr(at_root(points), kKindAttr, text(kPointsKind));
    f.write_attr(at_root(points), kUnitsAttr, text(sup.units));
  }

  for (const Quantity& q : s.quantities) {
    const std::string path = at_root(q.name);
    if (q.association == Association::Scalar) {
      write_array(f, q.name, DType::Float64, {rows}, q.values.data(), {kRow});
      f.write_attr(path, kKindAttr, text(kScalarKind));
    } else {
      const hsize_t sites = extent(s.find_support(q.support)->site_ids.size());
      write_array(f, q.name, DType::Float64, {rows, sites}, q.values.data(), {kRow, q.support});
      f.write_attr(path, kKindAttr, text(kNodeKind));
      f.write_attr(path, kSupportAttr, text(q.support));
    }
    f.write_attr(path, kUnitsAttr, text(q.units));
  }

  if (!s.correspondences.empty()) f.make_scale(at_root(kEndDim), 2, false);
  for (const Correspondence& c : s.correspondences) {
    const std::size_t n = c.from_sites.size();
    std::vector<std::int64_t> pairs(2 * n);
    for (std::size_t k = 0; k < n; ++k) {
      pairs[2 * k] = c.from_sites[k];
      pairs[2 * k + 1] = c.to_sites[k];
    }
    f.make_scale(at_root(pairs_of(c.name)), extent(n), false);
    write_array(f, c.name, DType::Int64, {extent(n), 2}, pairs.data(),
                {pairs_of(c.name), kEndDim});
    const std::string path = at_root(c.name);
    f.write_attr(path, kKindAttr, text(kCorrespondenceKind));
    f.write_attr(path, kFromAttr, text(c.from));
    f.write_attr(path, kToAttr, text(c.to));
  }
}

// --- reading -------------------------------------------------------------

enum class AttrKind { Text, Int };
struct AttrRule {
  const char* name;
  AttrKind kind;
};
using Attrs = std::map<std::string, AttrValue>;

class Reader {
 public:
  explicit Reader(const std::string& path) : f_(open(path)) {}
  Study read();

 private:
  static File open(const std::string& path);

  std::vector<RawAttr> raw_attributes(const std::string& name, const std::string& subject) const;
  // The draft attributes in `rules`, each of its exact type, and the
  // machinery attributes; anything else is unknown (X2).
  static Attrs checked(const std::vector<RawAttr>& raw, std::initializer_list<AttrRule> rules,
                       const std::string& subject);
  Attrs attributes(const std::string& name, std::initializer_list<AttrRule> rules,
                   const std::string& subject) const {
    return checked(raw_attributes(name, subject), rules, subject);
  }

  void claim(const std::string& name, const std::string& subject);
  // A dataset of values: contiguous in the file, fixed in size, of exactly
  // `type` (an HDF5 standard type), with `rank` axes.
  DsetInfo values(const std::string& name, hid_t type, std::size_t rank,
                  const std::string& subject) const;
  void check_coordinate(const std::string& name, const DsetInfo& info, const Attrs& attrs,
                        const std::string& subject) const;
  void check_dimension(const std::string& name, hsize_t length, const std::string& subject) const;
  void check_axes(const DsetInfo& info, const std::vector<std::string>& scales,
                  const std::string& subject) const;
  template <class T>
  std::vector<T> read_all(const std::string& name, const DsetInfo& info, DType dtype,
                          const std::string& subject);

  Metadata read_metadata(const Attrs& root) const;
  std::vector<std::int64_t> read_rows();
  Support read_support(const std::string& name, const std::vector<RawAttr>& raw);
  Quantity read_quantity(const std::string& name, const std::string& kind,
                         const std::vector<RawAttr>& raw, const Study& study);
  Correspondence read_correspondence(const std::string& name, const std::vector<RawAttr>& raw);

  File f_;
  std::set<std::string> unclaimed_;   // root members not yet accounted for
  std::size_t bytes_ = 0;             // bytes of values read so far
};

File Reader::open(const std::string& path) {
  try {
    return File::open_read(path);
  } catch (const Error& e) {
    throw Error("X1", e.what());
  }
}

std::vector<RawAttr> Reader::raw_attributes(const std::string& name,
                                            const std::string& subject) const {
  const std::string path = name == "/" ? name : at_root(name);
  H5O_info2_t info;
  const herr_t status =
      H5Oget_info_by_name3(f_.get(), path.c_str(), &info, H5O_INFO_NUM_ATTRS, H5P_DEFAULT);
  need(status >= 0, "X2", "cannot read the attributes of " + subject, subject);
  need(info.num_attrs <= kMaxAttributes, "X11",
       subject + " has " + std::to_string(info.num_attrs) +
           " attributes; this draft reads at most " + std::to_string(kMaxAttributes),
       subject);
  return f_.attributes(path);
}

Attrs Reader::checked(const std::vector<RawAttr>& raw, std::initializer_list<AttrRule> rules,
                      const std::string& subject) {
  Attrs out;
  for (const RawAttr& a : raw) {
    if (kMachinery.count(a.name) == 1) {
      out[a.name] = a.value;
      continue;
    }
    const AttrRule* rule = nullptr;
    for (const AttrRule& r : rules) {
      if (a.name == r.name) rule = &r;
    }
    need(rule != nullptr, "X2",
         subject + " has the attribute " + quoted(a.name) + ", which this draft does not define",
         subject);
    const std::string where = subject + ": the attribute " + quoted(a.name);
    if (rule->kind == AttrKind::Text) {
      const bool fixed_utf8 = !a.too_large && internal::is_spec_string(a.type);
      need(fixed_utf8 && !internal::embedded_nul(a.raw_bytes), "X4",
           where + " is not a scalar fixed-length UTF-8 string", subject);
      need(internal::valid_utf8(a.value.as_text()), "X4", where + " is not valid UTF-8", subject);
    } else {
      need(!a.too_large && internal::is_spec_int64(a.type), "X4",
           where + " is not a scalar little-endian int64", subject);
    }
    out[a.name] = a.value;
  }
  return out;
}

void Reader::claim(const std::string& name, const std::string& subject) {
  need(unclaimed_.erase(name) == 1, "X2",
       subject + " needs the dataset " + quoted(name) + ", which the file does not hold", subject);
}

DsetInfo Reader::values(const std::string& name, hid_t type, std::size_t rank,
                        const std::string& subject) const {
  const std::string path = at_root(name);
  const std::string outside = f_.stored_outside(path);
  need(outside.empty(), "X5", outside, subject);
  {
    Id dset(H5Dopen2(f_.get(), path.c_str(), H5P_DEFAULT));
    need(dset.valid(), "X2", "cannot open " + quoted(name), subject);
    Id stored(H5Dget_type(dset.get()));
    need(stored.valid() && H5Tequal(stored.get(), type) > 0, "X4",
         quoted(name) + " is not " +
             (type == H5T_STD_I64LE ? "little-endian int64" : "little-endian IEEE float64"),
         subject);
  }
  const DsetInfo info = f_.dataset_info(path);
  need(info.shape.size() == rank, "X5",
       quoted(name) + " has " + std::to_string(info.shape.size()) + " axes and needs " +
           std::to_string(rank),
       subject);
  need(info.maxshape == info.shape, "X5", quoted(name) + " is resizable; datasets are fixed",
       subject);
  need(!info.chunked && info.filters.empty(), "X5",
       quoted(name) + " is chunked or filtered; datasets are contiguous", subject);
  return info;
}

void Reader::check_coordinate(const std::string& name, const DsetInfo& info, const Attrs& attrs,
                              const std::string& subject) const {
  need(info.is_scale, "X6", quoted(name) + " is not a dimension scale", subject);
  const auto label = attrs.find("NAME");
  const std::string given = label == attrs.end() ? std::string() : label->second.as_text();
  need(given == name, "X6",
       "the dimension scale " + quoted(name) + " is labeled " + quoted(given) +
           "; a coordinate variable carries its own name",
       subject);
  need(attrs.count("DIMENSION_LIST") == 0, "X6",
       quoted(name) + " is a dimension scale with scales of its own", subject);
}

void Reader::check_dimension(const std::string& name, hsize_t length,
                             const std::string& subject) const {
  const std::string path = at_root(name);
  const std::string outside = f_.stored_outside(path);
  need(outside.empty(), "X5", outside, subject);
  const Attrs attrs = attributes(name, {}, subject);
  const DsetInfo info = f_.dataset_info(path);
  need(info.is_scale, "X6", quoted(name) + " is not a dimension scale", subject);
  need(info.shape.size() == 1 && info.shape[0] == length, "X5",
       "the dimension " + quoted(name) + " is not of length " + std::to_string(length), subject);
  const auto label = attrs.find("NAME");
  need(label != attrs.end() && starts_with(label->second.as_text(), kDimensionPhrase), "X6",
       "the dimension " + quoted(name) + " is not labeled as a dimension without a variable",
       subject);
  need(attrs.count("DIMENSION_LIST") == 0, "X6",
       quoted(name) + " is a dimension scale with scales of its own", subject);
}

void Reader::check_axes(const DsetInfo& info, const std::vector<std::string>& scales,
                        const std::string& subject) const {
  need(!info.is_scale, "X6", subject + " is a dimension scale and should not be", subject);
  need(info.scales.size() == scales.size() && info.scale_keys.size() == scales.size(), "X6",
       subject + " does not have a dimension scale on every axis", subject);
  for (std::size_t axis = 0; axis < scales.size(); ++axis) {
    const std::string where = subject + ": axis " + std::to_string(axis);
    need(info.scales[axis].size() == 1 && info.scale_keys[axis].size() == 1, "X6",
         where + " has " + std::to_string(info.scales[axis].size()) +
             " dimension scales and needs exactly one, " + quoted(scales[axis]),
         subject);
    const std::string want = f_.object_key(at_root(scales[axis]));
    need(!want.empty() && info.scale_keys[axis][0] == want, "X6",
         where + " is attached to " + quoted(info.scales[axis][0]) + " and must be attached to " +
             quoted(scales[axis]),
         subject);
  }
}

template <class T>
std::vector<T> Reader::read_all(const std::string& name, const DsetInfo& info, DType dtype,
                                const std::string& subject) {
  std::size_t n = 1;
  for (const hsize_t e : info.shape) {
    need(e <= kMaxValues && (e == 0 || n <= kMaxValues / static_cast<std::size_t>(e)), "X11",
         quoted(name) + " holds more than " + std::to_string(kMaxValues) +
             " values, more than this draft reads",
         subject);
    n *= static_cast<std::size_t>(e);
  }
  const std::size_t bytes = n * sizeof(T);
  need(bytes <= kMaxTotalBytes - bytes_, "X11",
       "the file holds more than " + std::to_string(kMaxTotalBytes) +
           " bytes of values, more than this draft reads",
       subject);
  bytes_ += bytes;
  if (n > 0) {
    // HDF5 reads a dataset whose storage was never allocated as its fill
    // value, never as an error: such a dataset holds no values. An
    // allocated one may still hold regions never written; that is not
    // detectable here.
    const std::string path = at_root(name);
    Id dset(H5Dopen2(f_.get(), path.c_str(), H5P_DEFAULT));
    H5D_space_status_t status = H5D_SPACE_STATUS_ERROR;
    need(dset.valid() && H5Dget_space_status(dset.get(), &status) >= 0, "X5",
         "cannot read the storage status of " + quoted(name), subject);
    need(status == H5D_SPACE_STATUS_ALLOCATED, "X5",
         quoted(name) + " has no stored values; its storage was never written", subject);
  }
  std::vector<T> out(n);
  f_.read(at_root(name), dtype, {}, out.data(), bytes);
  return out;
}

Metadata Reader::read_metadata(const Attrs& root) const {
  Metadata m;
  const auto text_of = [&](const char* key) -> std::optional<std::string> {
    const auto at = root.find(key);
    if (at == root.end()) return std::nullopt;
    return at->second.as_text();
  };
  const auto int_of = [&](const char* key) -> std::optional<std::int64_t> {
    const auto at = root.find(key);
    if (at == root.end()) return std::nullopt;
    return at->second.as_int();
  };
  m.file_id = text_of(kFileIdAttr);
  m.revision = int_of(kRevisionAttr);
  m.parent_revision = int_of(kParentAttr);
  m.note = text_of(kNoteAttr);
  m.marking = text_of(kMarkingAttr);
  return m;
}

std::vector<std::int64_t> Reader::read_rows() {
  const std::string subject = kRow;
  claim(kRow, subject);
  const Attrs attrs = attributes(kRow, {}, subject);
  const DsetInfo info = values(kRow, H5T_STD_I64LE, 1, subject);
  check_coordinate(kRow, info, attrs, subject);
  need(info.shape[0] <= kMaxRows, "X11",
       "the file has " + std::to_string(info.shape[0]) + " rows; this draft reads at most " +
           std::to_string(kMaxRows),
       subject);
  return read_all<std::int64_t>(kRow, info, DType::Int64, subject);
}

Support Reader::read_support(const std::string& name, const std::vector<RawAttr>& raw) {
  const std::string subject = support_path(name);
  const Attrs attrs = checked(raw, {{kKindAttr, AttrKind::Text}}, subject);
  Support s;
  s.name = name;

  const DsetInfo info = values(name, H5T_STD_I64LE, 1, subject);
  check_coordinate(name, info, attrs, subject);
  const hsize_t sites = info.shape[0];
  need(sites <= kMaxSites, "X11",
       subject + " has " + std::to_string(sites) + " sites; this draft reads at most " +
           std::to_string(kMaxSites),
       subject);
  s.site_ids = read_all<std::int64_t>(name, info, DType::Int64, subject);

  const std::string points = points_of(name);
  claim(points, subject);
  const Attrs point_attrs =
      attributes(points, {{kKindAttr, AttrKind::Text}, {kUnitsAttr, AttrKind::Text}}, subject);
  const auto kind = point_attrs.find(kKindAttr);
  need(kind != point_attrs.end() && kind->second.as_text() == kPointsKind, "X2",
       quoted(points) + " is not marked as the points of " + quoted(name), subject);
  const auto units = point_attrs.find(kUnitsAttr);
  need(units != point_attrs.end(), "X9", subject + ": " + quoted(points) + " has no units",
       subject);
  s.units = units->second.as_text();
  const DsetInfo point_info = values(points, H5T_IEEE_F64LE, 2, subject);
  need(point_info.shape[0] == sites && point_info.shape[1] == 2, "X5",
       quoted(points) + " is not sites x 2 for the " + std::to_string(sites) + " sites of " +
           quoted(name),
       subject);
  check_axes(point_info, {name, kXyDim}, subject);
  s.points = read_all<double>(points, point_info, DType::Float64, subject);
  return s;
}

Quantity Reader::read_quantity(const std::string& name, const std::string& kind,
                               const std::vector<RawAttr>& raw, const Study& study) {
  const std::string subject = quantity_path(name);
  Quantity q;
  q.name = name;
  Attrs attrs;
  DsetInfo info;
  const hsize_t rows = extent(study.rows.size());
  if (kind == kScalarKind) {
    attrs = checked(raw, {{kKindAttr, AttrKind::Text}, {kUnitsAttr, AttrKind::Text}}, subject);
    info = values(name, H5T_IEEE_F64LE, 1, subject);
    need(info.shape[0] == rows, "X5",
         subject + " has " + std::to_string(info.shape[0]) + " values for " +
             std::to_string(rows) + " rows",
         subject);
    check_axes(info, {kRow}, subject);
  } else {
    q.association = Association::Node;
    attrs = checked(raw, {{kKindAttr, AttrKind::Text}, {kUnitsAttr, AttrKind::Text},
                          {kSupportAttr, AttrKind::Text}},
                    subject);
    const auto support = attrs.find(kSupportAttr);
    need(support != attrs.end(), "X2", subject + " is a node quantity and names no support",
         subject);
    q.support = support->second.as_text();
    const Support* s = study.find_support(q.support);
    need(s != nullptr, "X3",
         subject + " is defined on " + quoted(q.support) + ", which is not a support", subject);
    info = values(name, H5T_IEEE_F64LE, 2, subject);
    const hsize_t sites = extent(s->site_ids.size());
    need(info.shape[0] == rows && info.shape[1] == sites, "X5",
         subject + " is not rows x sites (" + std::to_string(rows) + " x " +
             std::to_string(sites) + ") of " + quoted(q.support),
         subject);
    check_axes(info, {kRow, q.support}, subject);
  }
  const auto units = attrs.find(kUnitsAttr);
  need(units != attrs.end(), "X9", subject + " has no units", subject);
  q.units = units->second.as_text();
  q.values = read_all<double>(name, info, DType::Float64, subject);
  return q;
}

Correspondence Reader::read_correspondence(const std::string& name,
                                           const std::vector<RawAttr>& raw) {
  const std::string subject = correspondence_path(name);
  const Attrs attrs = checked(raw, {{kKindAttr, AttrKind::Text}, {kFromAttr, AttrKind::Text},
                                    {kToAttr, AttrKind::Text}},
                              subject);
  const auto from = attrs.find(kFromAttr);
  const auto to = attrs.find(kToAttr);
  need(from != attrs.end() && to != attrs.end(), "X2",
       subject + " does not name both of its supports", subject);
  Correspondence c;
  c.name = name;
  c.from = from->second.as_text();
  c.to = to->second.as_text();

  const DsetInfo info = values(name, H5T_STD_I64LE, 2, subject);
  need(info.shape[1] == 2, "X5", subject + " is not pairs x 2", subject);
  need(info.shape[0] <= kMaxSites, "X11", subject + " has more pairs than this draft reads",
       subject);
  const std::string dim = pairs_of(name);
  claim(dim, subject);
  check_dimension(dim, info.shape[0], subject);
  check_axes(info, {dim, kEndDim}, subject);
  const std::vector<std::int64_t> pairs = read_all<std::int64_t>(name, info, DType::Int64, subject);
  const std::size_t n = pairs.size() / 2;
  c.from_sites.resize(n);
  c.to_sites.resize(n);
  for (std::size_t k = 0; k < n; ++k) {
    c.from_sites[k] = pairs[2 * k];
    c.to_sites[k] = pairs[2 * k + 1];
  }
  return c;
}

Study Reader::read() {
  // The marker first: a file without it is not a draft file at all (X1),
  // whatever else it holds.
  need(H5Aexists_by_name(f_.get(), "/", kMarkerAttr, H5P_DEFAULT) > 0, "X1",
       std::string("the file has no ") + kMarkerAttr + " attribute; it is not a " + kDraftFormat +
           " file",
       "");
  const std::vector<RawAttr> root_raw = raw_attributes("/", "the file");
  const Attrs root = checked(root_raw,
                             {{kMarkerAttr, AttrKind::Text},
                              {kFileIdAttr, AttrKind::Text},
                              {kRevisionAttr, AttrKind::Int},
                              {kParentAttr, AttrKind::Int},
                              {kNoteAttr, AttrKind::Text},
                              {kMarkingAttr, AttrKind::Text}},
                             "the file");
  const std::string format = root.at(kMarkerAttr).as_text();
  need(format == kDraftFormat, "X1",
       "the file is " + quoted(format) + "; this reader reads " + kDraftFormat + " only", "");

  Study study;
  study.metadata = read_metadata(root);

  // Every root member is a dataset linked once; each must be accounted for.
  H5G_info_t group;
  need(H5Gget_info(f_.get(), &group) >= 0, "X2", "cannot list the root group", "");
  need(group.nlinks <= kMaxRootLinks, "X11",
       "the root holds " + std::to_string(group.nlinks) + " links; this draft reads at most " +
           std::to_string(kMaxRootLinks),
       "");
  for (const internal::Member& m : f_.members("/")) {
    need(m.kind == internal::LinkKind::Hard, "X2",
         quoted(m.name) + " is " + internal::link_kind_name(m.kind) +
             "; a file holds only hard links",
         "");
    need(m.is_dataset, "X2", quoted(m.name) + " is not a dataset; a file holds no groups", "");
    need(m.links == 1, "X2", quoted(m.name) + " is reached by more than one link", "");
    unclaimed_.insert(m.name);
  }

  study.rows = read_rows();

  // The named objects, by kind; their names come back in byte order.
  std::vector<std::pair<std::string, std::vector<RawAttr>>> supports, quantities, correspondences;
  std::map<std::string, std::string> quantity_kinds;
  const std::set<std::string> members = unclaimed_;
  for (const std::string& name : members) {
    if (internal::reserved_name(name)) continue;   // layout, claimed below
    check_name(name, name);
    std::vector<RawAttr> raw = raw_attributes(name, quoted(name));
    std::string kind;
    for (const RawAttr& a : raw) {
      if (a.name != kKindAttr) continue;
      need(!a.too_large && internal::is_spec_string(a.type), "X4",
           quoted(name) + ": the attribute " + kKindAttr + " is not a scalar UTF-8 string", name);
      kind = a.value.as_text();
    }
    need(!kind.empty(), "X2", quoted(name) + " has no " + kKindAttr, name);
    if (kind == kSupportKind) {
      supports.emplace_back(name, std::move(raw));
    } else if (kind == kScalarKind || kind == kNodeKind) {
      quantity_kinds[name] = kind;
      quantities.emplace_back(name, std::move(raw));
    } else if (kind == kCorrespondenceKind) {
      correspondences.emplace_back(name, std::move(raw));
    } else {
      throw Error("X2", quoted(name) + " is of the kind " + quoted(kind) +
                            ", which this draft does not define", name);
    }
    claim(name, name);
  }
  need(supports.size() <= kMaxSupports && quantities.size() <= kMaxQuantities &&
           correspondences.size() <= kMaxCorrespondences,
       "X11", "the file holds more supports, quantities or correspondences than this draft reads",
       "");

  if (!supports.empty()) {
    claim(kXyDim, "the supports");
    check_dimension(kXyDim, 2, "the supports");
  }
  for (const auto& s : supports) study.supports.push_back(read_support(s.first, s.second));
  for (const auto& q : quantities) {
    study.quantities.push_back(
        read_quantity(q.first, quantity_kinds.at(q.first), q.second, study));
  }
  if (!correspondences.empty()) {
    claim(kEndDim, "the correspondences");
    check_dimension(kEndDim, 2, "the correspondences");
  }
  for (const auto& c : correspondences) {
    study.correspondences.push_back(read_correspondence(c.first, c.second));
  }

  need(unclaimed_.empty(), "X2",
       unclaimed_.empty() ? std::string()
                          : "the file holds " + quoted(*unclaimed_.begin()) +
                                ", which this draft does not define",
       "");
  validate(study);
  return study;
}

}  // namespace

void write_study(const Study& study, const std::string& path) {
  validate(study);
  std::string rule;
  std::string message;
  std::string where;
  {
    // Created exclusively: an existing file is refused here and never
    // touched again.
    File f = File::create(path);
    try {
      write_layout(f, study);
      f.close();
      return;
    } catch (const Error& e) {
      rule = e.rule();
      message = e.what();
      where = e.path();
    } catch (const std::exception& e) {
      message = e.what();
    }
  }
  // The file is released; what is left of it goes.
  throw Error(rule, message + "; " + internal::removed(path), where);
}

Study read_study(const std::string& path) { return Reader(path).read(); }

}  // namespace exchange
}  // namespace gamut_core
