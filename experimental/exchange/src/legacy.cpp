// The gamut/1 inventory and forward mapping of legacy.hpp. The gamut/1
// validator decides the file first; a valid file is walked by name alone,
// through hard links only, each object once; the supported shapes are
// read with the core's Reader and handed to the draft's validation.
#include "legacy.hpp"

#include <hdf5.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <numeric>
#include <set>
#include <type_traits>
#include <utility>

#include "bare_dimension.hpp"
#include "h5.hpp"
#include "names.hpp"
#include "reader.hpp"
#include "schema.hpp"
#include "types.hpp"
#include "validate.hpp"
#include "writer.hpp"

namespace gamut_core {
namespace exchange {

namespace {

using internal::File;
using internal::Id;
using internal::LinkKind;
using internal::Member;
using internal::Reader;
using internal::Schema;

const char kPreserved[] = "preserved";
const char kMapped[] = "mapped";
const char kSource[] = "source";
const char kBlocked[] = "blocked";

// Links, objects and attributes listed in one inventory: the core's bound
// on the objects it indexes in a file.
const std::size_t kMaxEntries = internal::kMaxIndexedObjects;

// These findings describe observations and their declarations. Both
// survive the round trip, so report the warnings without changing values
// or deciding which rows a recipient may use. Value checks still apply.
const std::set<std::string> kObservationWarnings = {"W1", "W2", "W3", "W4", "W9"};

// Warnings about how values are stored, never about what they are.
const std::set<std::string> kStorageWarnings = {"W6", "W7"};

// A gamut/1 result NaN: missing, its cause unspecified (legacy SPEC.md 3.8).
template <class T>
bool is_nan(T v) {
  if constexpr (std::is_floating_point<T>::value) {
    return std::isnan(v);
  } else {
    return false;
  }
}

std::string rule_text(const std::string& rule) {
  if (rule.empty()) return "it cannot be read";
  return rule;
}

// The HDF5 path of a gamut/1 concept path.
std::string absolute(const std::string& where) {
  if (where.empty()) return "/";
  if (where[0] == '/') return where;
  for (const char* mesh : {"node_fields/", "cell_fields/", "node_labels/", "cell_labels/"}) {
    if (where.compare(0, std::strlen(mesh), mesh) == 0) return "/mesh/" + where;
  }
  if (where == "coordinates") return "/mesh/coordinates";
  if (where == "cells" || where.compare(0, 6, "cells/") == 0) return "/mesh";
  return "/" + where;
}

const char kFields[] = "/mesh/node_fields/";

bool accepted(const std::function<void()>& check) {
  try {
    check();
    return true;
  } catch (const Error&) {
    return false;
  }
}

const char* link_text(LinkKind kind) {
  switch (kind) {
    case LinkKind::Soft: return "a soft link; links other than hard ones are never followed";
    case LinkKind::External: return "an external link; links other than hard ones are never followed";
    default: return "a link of another kind; links other than hard ones are never followed";
  }
}

// The legacy reader can convert other numeric encodings of the same
// width. Check the stored type, even when there are no values to read.
std::string storage_problem(const File& f, const std::string& path, hid_t type, bool empty) {
  Id dset(H5Dopen2(f.get(), path.c_str(), H5P_DEFAULT));
  if (!dset.valid()) return "cannot open the dataset";
  Id stored(H5Dget_type(dset.get()));
  if (!stored.valid() || H5Tequal(stored.get(), type) <= 0) {
    return "the stored numeric type does not match the draft exactly";
  }
  if (empty) return {};
  // Unallocated chunks can make unwritten cells look like observations.
  H5D_space_status_t status = H5D_SPACE_STATUS_ERROR;
  if (H5Dget_space_status(dset.get(), &status) < 0 || status != H5D_SPACE_STATUS_ALLOCATED) {
    return "the dataset has unallocated storage or its allocation could not be checked";
  }
  return {};
}

// --- the walk --------------------------------------------------------------

struct Node {
  std::string path;
  std::string top;                // the root member it lies under; empty for the root
  LinkKind link = LinkKind::Hard;
  bool group = false, dataset = false;
  bool known = true;              // its identity and type could be read
  unsigned links = 1;             // hard links to the object
  std::string alias_of;           // the path that reached the same object first
  std::vector<std::string> attrs;
};

struct NameList {
  std::vector<std::string>* names;
  std::size_t limit;
};

herr_t collect_name(hid_t /*object*/, const char* name, const H5A_info_t* /*info*/, void* data) {
  NameList* list = static_cast<NameList*>(data);
  if (name == nullptr || list->names->size() >= list->limit) return -1;
  try {
    list->names->emplace_back(name);
  } catch (...) {
    return -1;  // do not unwind through the C library
  }
  return 0;
}

// Every link from the root, each object listed once with its attribute
// names; no value is read. An object reached again is listed as an alias
// and not entered, so no cycle is walked twice. Anything that cannot be
// listed whole stops the walk, which is then incomplete.
class Walk {
 public:
  explicit Walk(const File& f) : f_(f) {}

  void run() {
    Node root;
    root.path = "/";
    root.group = true;
    if (listed(std::move(root))) group("/", "", 0);
  }

  std::vector<Node> nodes;
  std::string stopped, stopped_at;   // why and where the walk is incomplete

 private:
  bool stop(const std::string& at, const std::string& why) {
    if (stopped.empty()) {
      stopped_at = at;
      stopped = why + "; the inventory is incomplete";
    }
    return false;
  }

  bool too_many(const std::string& at) {
    return stop(at, "more than " + std::to_string(kMaxEntries) + " links, objects and attributes");
  }

  bool names(Node& n) {
    Id object(H5Oopen(f_.get(), n.path.c_str(), H5P_DEFAULT));
    H5O_info2_t info;
    if (!object.valid() || H5Oget_info3(object.get(), &info, H5O_INFO_NUM_ATTRS) < 0) {
      return stop(n.path, "its attributes cannot be listed");
    }
    if (info.num_attrs > kMaxEntries - entries_) return too_many(n.path);
    NameList list{&n.attrs, static_cast<std::size_t>(info.num_attrs)};
    hsize_t at = 0;
    if (H5Aiterate2(object.get(), H5_INDEX_NAME, H5_ITER_INC, &at, collect_name, &list) < 0 ||
        n.attrs.size() != info.num_attrs) {
      return stop(n.path, "its attributes cannot all be listed");
    }
    entries_ += n.attrs.size();
    return true;
  }

  bool listed(Node n) {
    if (++entries_ > kMaxEntries) return too_many(n.path);
    if (n.link == LinkKind::Hard && n.known) {
      const std::string key = f_.object_key(n.path);
      if (key.empty()) {
        n.known = false;
      } else {
        const auto seen = keys_.emplace(key, n.path);
        if (!seen.second) n.alias_of = seen.first->second;
      }
    }
    if (n.link == LinkKind::Hard && n.known && n.alias_of.empty() && !names(n)) return false;
    nodes.push_back(std::move(n));
    return true;
  }

  void group(const std::string& path, const std::string& top, int depth) {
    if (depth > internal::kMaxGroupDepth) {
      stop(path, "nested deeper than " + std::to_string(internal::kMaxGroupDepth) + " groups");
      return;
    }
    hsize_t expected = 0;
    {
      Id g(H5Gopen2(f_.get(), path.c_str(), H5P_DEFAULT));
      H5G_info_t info;
      if (!g.valid() || H5Gget_info(g.get(), &info) < 0) {
        stop(path, "its links cannot be listed");
        return;
      }
      expected = info.nlinks;
    }
    if (expected > kMaxEntries - entries_) {
      too_many(path);
      return;
    }
    const std::vector<Member> members = f_.members(path);
    if (members.size() != expected) {
      stop(path, "its links cannot all be listed");
      return;
    }
    for (const Member& m : members) {
      if (m.name.empty() || m.kind == LinkKind::Missing) {
        stop(path, "a link whose name or kind cannot be read");
        return;
      }
      Node n;
      n.path = (path == "/" ? "" : path) + "/" + m.name;
      n.top = top.empty() ? n.path : top;
      n.link = m.kind;
      n.group = m.is_group;
      n.dataset = m.is_dataset;
      n.links = m.links;
      n.known = m.kind != LinkKind::Hard || m.links > 0;
      if (!listed(std::move(n))) return;
      const Node& last = nodes.back();
      if (last.group && last.link == LinkKind::Hard && last.known && last.alias_of.empty()) {
        const std::string child = last.path, child_top = last.top;
        group(child, child_top, depth + 1);
        if (!stopped.empty()) return;
      }
    }
  }

  const File& f_;
  std::map<std::string, std::string> keys_;   // object identity -> first path
  std::size_t entries_ = 0;
};

// --- the mapping -----------------------------------------------------------

struct Verdict {
  std::string status;
  std::string detail;
};

bool any_blocked(const LegacyPlan& plan) {
  for (const LegacyItem& item : plan.items) {
    if (item.status == kBlocked) return true;
  }
  return false;
}

const char kMachineryText[] = "dimension-scale machinery; the draft writes its own";

// Why an attribute outside the mapping is not carried.
std::string other_attribute(const std::string& a) {
  static const std::map<std::string, const char*> known = {
      {"trained_on", "model lineage; models are not mapped"},
      {"evaluated_from", "model lineage; models are not mapped"},
      {"axis", "a coordinate derivative or vector component is outside this mapping"},
      {"vector", "declares a vector component; vectors are not mapped"},
      {"model", "names a model that computes the values; models are not mapped"},
      {"output", "names a model output; models are not mapped"},
      {"_QuantizeBitRoundNumberOfSignificantBits",
       "records that values were rounded; the draft has no record of rounding"},
      {"_FillValue", "declares a fill value; the draft holds no fill values"},
      {"_NCProperties", "netCDF provenance, which the draft writer does not carry"},
      {"DIMENSION_LABELS", "netCDF machinery the draft does not carry"},
      {"_nc3_strict", "netCDF machinery the draft does not carry"}};
  const auto it = known.find(a);
  return it != known.end() ? it->second : "an attribute this mapping does not carry";
}

class Mapper {
 public:
  Mapper(LegacyPlan& plan, const Reader& reader)
      : plan_(plan), rd_(reader), s_(reader.schema()),
        rows_(static_cast<std::uint64_t>(reader.schema().rows)) {
    for (const auto& p : s_.parameters) coordinates_.push_back(p.name);
    for (const auto& l : s_.labels) coordinates_.push_back(l.name);
    std::sort(coordinates_.begin(), coordinates_.end(), bytes_less);
    mesh_problem_ = point_cloud_problem();
  }

  // Retain the first refusal for each object. Attribute entries stay distinct.
  void block(const std::string& path, const std::string& why) {
    const auto pos = objects_.find(path);
    if (pos == objects_.end()) {
      objects_.emplace(path, plan_.items.size());
      plan_.items.push_back({path, "", kBlocked, why});
    } else if (plan_.items[pos->second].status != kBlocked) {
      plan_.items[pos->second] = {path, "", kBlocked, why};
    }
  }

  // Each warning appears once on its object, even on a refused column.
  void warn(const std::string& where, const std::string& rule) {
    // A root column such as "cells" can share a name with a mesh concept.
    const std::string root = "/" + where;
    const bool top = !where.empty() && where.find('/') == std::string::npos && objects_.count(root);
    const std::string path = top ? root : absolute(where);
    notes_[path].insert(rule_text(rule));
    if (values_.count(path) && kObservationWarnings.count(rule)) return;
    block(path, "a gamut/1 warning this mapping does not carry here");
  }

  // Appends each object's warnings to its item, after any refusal.
  void annotate() {
    for (const auto& note : notes_) {
      std::string rules;
      for (const std::string& rule : note.second) rules += (rules.empty() ? "" : ", ") + rule;
      plan_.items[objects_.at(note.first)].detail += "; gamut/1 validation warns: " + rules;
    }
  }

  void classify(const Node& n) {
    if (n.link != LinkKind::Hard) return block(n.path, link_text(n.link));
    if (!n.alias_of.empty()) {
      return block(n.path, "another hard link to the object listed at " + n.alias_of +
                                   "; an object reached twice is not carried");
    }
    if (!n.known) return block(n.path, "an object whose identity or type cannot be read");
    const std::string name = n.path.substr(1);
    const bool plain = n.path == n.top && n.dataset && n.links == 1;
    const std::string field = node_field(n);
    const internal::Result* r = plain ? s_.result(name)
                                : field.empty() ? nullptr : s_.result("node_fields/" + field);
    const auto* label = plain ? s_.label(name) : nullptr;
    const auto* param = plain ? s_.parameter(name) : nullptr;
    const auto* array = plain ? s_.array(name) : nullptr;
    const auto* constant = plain ? s_.constant(name) : nullptr;
    Verdict object{kBlocked, ""};
    std::function<Verdict(const std::string&)> attribute;
    if (n.path == "/") {
      object = {kMapped, "the root group; the study's root in the draft"};
      attribute = [this](const std::string& a) { return root_attribute(a); };
    } else if (plain && name == "row") {
      values_.insert(n.path);
      const auto why = storage_problem(rd_.file(), n.path, H5T_STD_I64LE, rows_ == 0);
      object = why.empty() ? Verdict{kPreserved, "the row IDs, exact and in order"}
                           : Verdict{kBlocked, why};
      attribute = machinery({"CLASS", "NAME", "REFERENCE_LIST"});
    } else if (n.path == "/categories" && n.group && n.links == 1 && !s_.tables.empty()) {
      object = {kMapped, "the dictionaries are stored with their row labels"};
      attribute = machinery({});
    } else if (n.top == "/categories" && n.dataset && n.links == 1 &&
               label_table(n.path.substr(n.top.size() + 1))) {
      object = {kPreserved, "the label names in code order"};
      attribute = machinery({"DIMENSION_LIST"});
    } else if (plain && name.compare(0, 9, "category_") == 0 && label_table(name.substr(9))) {
      object = dimension(n.path, "the number of categories in the label's dictionary", true);
      attribute = machinery({"CLASS", "NAME", "REFERENCE_LIST"});
    } else if (label) {
      values_.insert(n.path);
      const hid_t type = label->dtype == DType::Int64 ? H5T_STD_I64LE : H5T_STD_I32LE;
      std::string why = storage_problem(rd_.file(), n.path, type, rows_ == 0);
      if (!label_table(name)) why = "the source label needs its own same-named category table";
      object = why.empty() ? Verdict{kPreserved, "the label codes, in order and at their stored width"}
                           : Verdict{kBlocked, why};
      const auto scales = machinery({"DIMENSION_LIST"});
      attribute = [=](const std::string& a) {
        if (a == "role") return Verdict{kPreserved, "the label role"};
        if (a == "category" && label_table(name)) return Verdict{kMapped, "the label's dictionary"};
        return scales(a);
      };
    } else if (plain && array_dimension(n.path)) {
      object = dimension(n.path, "a distinct axis of positions for this input");
      attribute = machinery({"CLASS", "NAME", "REFERENCE_LIST"});
    } else if (param || array || constant || (r && (r->where == "scalar" || !field.empty()))) {
      const bool input = param || array;
      const auto dtype = param ? param->dtype : array ? array->dtype
                         : constant ? constant->dtype : r->dtype;
      const auto& units = param ? param->units : array ? array->units
                         : constant ? constant->units : r->units;
      const std::string quantity = field.empty() ? name : field;
      const auto path = quantity_path(quantity);
      const bool units_ok = accepted([&] { check_units(units, path); });
      const char* bad_units = "the units do not meet the draft's length or syntax rules";
      values_.insert(n.path);
      std::string why;
      if (!accepted([&] { check_name(quantity, path); })) {
        why = "the quantity name is outside the draft's rules";
      } else if (!field.empty() && internal::reserved_root_name(field)) {
        // A nested field can be valid in the source even though the
        // legacy writer reserves its name for a root object.
        why = "the gamut/1 writer reserves this name and cannot restore the field";
      } else if (!units_ok) {
        why = bad_units;
      } else if (dtype != DType::Float64 && !(dtype == DType::Int64 && (input || constant)) &&
                 !(dtype == DType::Float32 && (r || constant))) {
        why = "the source type cannot be restored for this role";
      } else if (r && r->relation.with_respect_to == "coordinates") {
        why = "a derivative with respect to node position, which the draft does not declare";
      } else {
        const hid_t type = dtype == DType::Int64 ? H5T_STD_I64LE
                           : dtype == DType::Float32 ? H5T_IEEE_F32LE : H5T_IEEE_F64LE;
        why = storage_problem(rd_.file(), n.path, type, !constant && rows_ == 0);
      }
      const char* kept = field.empty() ? "a quantity of the same name, shape and type"
                                       : "a node quantity on mesh of the same name, type and "
                                         "[row, node] values";
      object = why.empty() ? Verdict{kPreserved, kept} : Verdict{kBlocked, why};
      const auto scales = machinery({"DIMENSION_LIST"});
      attribute = [=](const std::string& a) {
        if (a == "role" && field.empty()) {
          if (constant) return Verdict{kMapped, "one value for the study, independent of rows"};
          return input ? Verdict{kMapped, "the input role and its dimensions"}
                       : Verdict{kMapped, "a scalar result"};
        }
        if (param && a == "run_group" && !param->run_group.empty()) {
          return Verdict{kPreserved, "the time input's group label"};
        }
        if (input && (a == "lower" || a == "upper")) {
          return real_attribute(n.path, a, "the input bound in its declared units");
        }
        if (r && field.empty() && a == "coordinates") return coordinates(n.path);
        if (r) {
          const auto& rel = r->relation;
          if (a == "q" && rel.q) return real_attribute(n.path, a, "the quantile probability");
          if ((a == "of" && !rel.of.empty()) || (a == "statistic" && !rel.statistic.empty()) ||
              (a == "method" && !rel.method.empty()) ||
              (a == "with_respect_to" && !rel.with_respect_to.empty() &&
               rel.with_respect_to != "coordinates")) {
            return Verdict{kPreserved, "the result relationship"};
          }
        }
        if (a == "units") {
          return units_ok ? Verdict{kPreserved, "carried verbatim as the quantity's units"}
                          : Verdict{kBlocked, bad_units};
        }
        return scales(a);
      };
    } else if (n.path == "/mesh" && n.group && n.links == 1) {
      object = mesh_problem_.empty()
                   ? Verdict{kMapped, "a shared point cloud with fixed coordinates; the fixed "
                                      "support mesh, its site IDs the node positions from 0"}
                   : Verdict{kBlocked, mesh_problem_};
      const bool ok = mesh_problem_.empty();
      attribute = [ok](const std::string& a) {
        if (!ok) return Verdict{kBlocked, "on a mesh that is not mapped"};
        if (a == "kind") return Verdict{kMapped, "shared: the same nodes in every row"};
        if (a == "per") return Verdict{kMapped, "fixed: one set of coordinates for all rows"};
        if (a == "support_id") {
          return Verdict{kMapped, "the digest of the node count and coordinates, checked "
                                  "against them and reproduced on restoration"};
        }
        return Verdict{kBlocked, other_attribute(a)};
      };
    } else if (cloud() && n.links == 1 && n.dataset &&
               (n.path == "/mesh/node" || n.path == "/mesh/axis")) {
      object = dimension(n.path, n.path == "/mesh/node"
                                     ? "the number of sites of the support mesh"
                                     : "the number of coordinates of each point of mesh");
      attribute = machinery({"CLASS", "NAME", "REFERENCE_LIST"});
    } else if (cloud() && n.links == 1 && n.dataset && n.path == "/mesh/coordinates") {
      values_.insert(n.path);
      const bool units_ok =
          accepted([&] { check_units(s_.mesh.coordinate_units, support_path(kLegacySupport)); });
      const char* bad_units = "the units do not meet the draft's length or syntax rules";
      std::string why = s_.mesh.coordinate_dtype != DType::Float64
                            ? "float32 coordinates; the draft's points are float64 and nothing "
                              "is converted"
                            : !units_ok ? bad_units
                                        : storage_problem(rd_.file(), n.path, H5T_IEEE_F64LE, false);
      object = why.empty() ? Verdict{kPreserved, "the points of mesh in node order, bit for bit"}
                           : Verdict{kBlocked, why};
      const auto scales = machinery({"DIMENSION_LIST"});
      attribute = [=](const std::string& a) {
        if (a != "units") return scales(a);
        return units_ok ? Verdict{kPreserved, "carried verbatim as the support's units"}
                        : Verdict{kBlocked, bad_units};
      };
    } else if (cloud() && n.links == 1 && n.group && n.path == "/mesh/node_fields") {
      object = {kMapped, "the node fields, each a node quantity on mesh"};
      attribute = machinery({});
    } else {
      object.detail = unsupported(n, name);
      const std::string why = n.top == "/private"
                                  ? "on a private record, which is never interpreted or carried"
                                  : "on an object that is not mapped";
      attribute = [why](const std::string&) { return Verdict{kBlocked, why}; };
    }
    objects_.emplace(n.path, plan_.items.size());
    plan_.items.push_back({n.path, "", object.status, object.detail});
    for (const std::string& a : n.attrs) {
      const Verdict v = attribute(a);
      plan_.items.push_back({n.path, a, v.status, v.detail});
    }
  }

  // Check each eligible column independently, even when an attribute or
  // another column already prevents the table from being lifted.
  void check_values(bool complete) {
    if (!complete) return unchecked("the inventory is incomplete");
    for (const LegacyItem& item : plan_.items) {
      if (item.status == kBlocked && item.attribute.empty() && item.path != "/" &&
          !values_.count(item.path)) {
        return unchecked("the file holds objects this mapping does not carry");
      }
    }
    Study study;
    if (!s_.portion_marking.empty()) study.metadata.marking = s_.portion_marking;
    if (!s_.title.empty()) study.metadata.title = s_.title;
    if (!s_.license.empty()) study.metadata.license = s_.license;
    if (!s_.source.empty()) study.metadata.source = s_.source;
    if (!s_.references.empty()) study.metadata.references = s_.references;
    const auto add_input = [&](const auto& src) -> Quantity& {
      Quantity q;
      q.name = src.name;
      q.units = src.units;
      q.role = src.role;
      q.lower = src.lower;
      q.upper = src.upper;
      q.values = QuantityValues::none(src.dtype);
      study.quantities.push_back(std::move(q));
      return study.quantities.back();
    };
    for (const auto& p : s_.parameters) {
      auto& q = add_input(p);
      if (!p.run_group.empty()) q.run_group = p.run_group;
    }
    if (!s_.generalisation_group.empty()) study.generalisation_group = s_.generalisation_group;
    if (s_.labels.size() > kMaxRowLabels) {
      block("/", "too many row labels for this draft");
      return unchecked("the study exceeds the draft limits");
    }
    for (const auto& l : s_.labels) {
      if (!label_table(l.name)) continue;
      RowLabel label;
      label.name = l.name;
      label.role = l.role;
      label.dtype = l.dtype;
      label.categories = s_.tables.at(l.category);
      try {
        check_row_label(label, 0);
      } catch (const Error& e) {
        block("/categories/" + l.category, "the label declaration cannot be carried: " +
                                                    rule_text(e.rule()));
        block("/" + l.name, "its label declaration is not representable");
        continue;
      }
      study.labels.push_back(std::move(label));
    }
    // An unlabelled position in one input implies nothing about a
    // position in another, even if both arrays have the same length.
    std::size_t next = 0;
    for (const auto& a : s_.arrays) {
      if (study.axes.size() >= kMaxAxes || a.length <= 0 ||
          static_cast<std::uint64_t>(a.length) > kMaxAxisLength) {
        block("/" + a.name, "the number or length of array axes exceeds the draft limits");
        return unchecked("the study exceeds the draft's limits");
      }
      Axis axis;
      axis.kind = AxisKind::Index;
      axis.length = static_cast<std::size_t>(a.length);
      do {
        axis.name = "index_" + std::to_string(++next);
      } while (s_.name_taken(axis.name));
      add_input(a).axes.push_back(axis.name);
      study.axes.push_back(std::move(axis));
    }
    // The site IDs are the node positions, generated, never read: sized
    // only once the counts fit, before any quantity refers to the support.
    if (cloud()) {
      const auto nodes = static_cast<std::uint64_t>(s_.mesh.n_nodes);
      const auto width = static_cast<std::size_t>(s_.mesh.axes);
      if (nodes > kMaxSites) {
        block("/mesh/node", "more than " + std::to_string(kMaxSites) +
                                " nodes, the most sites a draft support holds");
        return unchecked("the study exceeds the draft's limits");
      }
      try {
        check_bytes_with(study, Piece::Support, nodes, width);
      } catch (const Error& e) {
        block("/mesh/node", "the support it maps to is refused: " + rule_text(e.rule()));
        return unchecked("the study exceeds the draft's limits");
      }
      Support mesh;
      mesh.name = kLegacySupport;
      mesh.units = s_.mesh.coordinate_units;
      mesh.dimensions = width;
      mesh.site_ids.resize(static_cast<std::size_t>(nodes));
      std::iota(mesh.site_ids.begin(), mesh.site_ids.end(), std::int64_t(0));
      study.supports.push_back(std::move(mesh));
    }
    for (const internal::Result& r : s_.results) {
      const bool node = r.where == "node" && cloud();
      if (r.where != "scalar" && !node) continue;
      Quantity q;
      q.name = r.name;
      q.units = r.units;
      if (node) {
        q.association = Association::Node;
        q.support = kLegacySupport;
      }
      q.values = QuantityValues::none(r.dtype);
      q.relation.of = r.relation.of;
      q.relation.statistic = r.relation.statistic;
      q.relation.q = r.relation.q;
      q.relation.method = r.relation.method;
      q.relation.with_respect_to = r.relation.with_respect_to;
      study.quantities.push_back(std::move(q));
    }
    for (const auto& c : s_.constants) {
      Quantity q;
      q.name = c.name;
      q.units = c.units;
      q.association = Association::Constant;
      q.values = QuantityValues::none(c.dtype);
      study.quantities.push_back(std::move(q));
    }
    if (study.quantities.size() > kMaxQuantities) {
      block("/", "more than " + std::to_string(kMaxQuantities) +
                         " columns, the most quantities the draft holds");
      return unchecked("the study exceeds the draft's limits");
    }
    try {
      check_row_limits(study, rows_);
    } catch (const Error& e) {
      block(item_path(e.path()), "the study it maps to is refused: " + rule_text(e.rule()));
      return unchecked("the study exceeds the draft's limits");
    }
    const std::size_t n = static_cast<std::size_t>(rows_);
    const Selection all = Selection::all();
    bool keep = !any_blocked(plan_);
    const auto refuse = [&](const std::string& at, const Error& e) {
      block(at, "its values cannot be carried: " + rule_text(e.rule()));
      keep = false;
    };
    if (eligible("/row")) {
      try {
        study.rows.resize(n);
        rd_.read("row", all, all, DType::Int64, study.rows.data(), n * sizeof(std::int64_t));
        check_rows(study.rows);
      } catch (const Error& e) {
        refuse("/row", e);
      }
    }
    for (auto& label : study.labels) {
      const std::string at = "/" + label.name;
      if (!eligible(at)) continue;
      try {
        label.codes.resize(n);
        rd_.read(label.name, all, all, DType::Int64, label.codes.data(), n * sizeof(std::int64_t));
        check_row_label(label, n);
      } catch (const Error& e) {
        refuse(at, e);
      }
      if (!keep) std::vector<std::int64_t>().swap(label.codes);
    }
    // The points as stored, in (node, axis) order. The digest is decided
    // here, so restoration never has to invent or trust one.
    if (cloud() && eligible("/mesh/coordinates")) {
      Support& mesh = study.supports.front();
      try {
        mesh.points.resize(mesh.site_ids.size() * mesh.dimensions);
        rd_.read("coordinates", all, all, DType::Float64, mesh.points.data(),
                 mesh.points.size() * sizeof(double));
        check_numbers(mesh.points, "coordinate", support_path(mesh.name));
      } catch (const Error& e) {
        refuse("/mesh/coordinates", e);
      }
      if (!keep) std::vector<double>().swap(mesh.points);
    }
    // Check each value directly. A single W3 may denote a mixture of
    // NaNs and infinities. Only a floating result can be missing. A NaN
    // gives no cause: kUnspecified, never one inferred from a row status.
    // Anything else not finite, an infinity included, is refused (X8).
    std::set<std::string> masked;   // results holding a NaN
    for (Quantity& q : study.quantities) {
      const bool node = q.association == Association::Node;
      const std::string at = node ? kFields + q.name : "/" + q.name;
      if (!eligible(at)) continue;
      try {
        const auto count = static_cast<std::size_t>(shape_of(study, q, rows_).size.values());
        const auto type = q.values.dtype();
        const bool result = q.association != Association::Constant && q.role.empty();
        const std::string path = quantity_path(q.name);
        bool missing = false;
        q.values.visit([&](auto& values) {
          values.resize(count);
          rd_.read(node ? "node_fields/" + q.name : q.name, all, all, type, values.data(),
                   count * dtype_size(type));
          for (std::size_t i = 0; i < values.size(); ++i) {
            const bool nan = result && is_nan(values[i]);
            missing = missing || nan;
            exchange::check_value(values[i], nan ? kUnspecified : kPresent, i, path);
          }
        });
        if (missing) masked.insert(q.name);
      } catch (const Error& e) {
        refuse(at, e);
      }
      if (!keep) q.values = QuantityValues();  // hold one column at a time
    }
    if (!keep) return;
    // The planes' bytes are decided before any plane is allocated.
    try {
      check_row_limits(study, rows_, masked);
    } catch (const Error& e) {
      block(item_path(e.path()), "the study it maps to is refused: " + rule_text(e.rule()));
      return;
    }
    for (Quantity& q : study.quantities) {
      if (!masked.count(q.name)) continue;
      q.values.visit([&](const auto& values) {
        q.reasons.assign(values.size(), kPresent);
        for (std::size_t i = 0; i < values.size(); ++i) {
          if (is_nan(values[i])) q.reasons[i] = kUnspecified;
        }
      });
    }
    try {
      validate(study);
      plan_.study = std::move(study);
    } catch (const Error& e) {
      block(item_path(e.path()), "the study it maps to is refused: " + rule_text(e.rule()));
    }
  }

 private:
  // Why the file's mesh cannot become a fixed support, or empty when it
  // can: a shared mesh with fixed float64 coordinates computed by no model,
  // at least one node, no cells, and the support's name free.
  std::string point_cloud_problem() const {
    const internal::Mesh& m = s_.mesh;
    const File& f = rd_.file();
    if (m.kind != "shared") {
      return "not a shared mesh; only a shared point cloud with fixed coordinates is mapped";
    }
    if (m.per != "fixed") {
      return "coordinates that change per run or per group; only fixed coordinates are mapped";
    }
    if (m.n_cells != 0 || m.n_conn != 0 || f.exists("/mesh/cell_types") ||
        f.exists("/mesh/cell_offsets") || f.exists("/mesh/cell_connectivity")) {
      return "cells; only a point cloud without connectivity is mapped";
    }
    if (!m.coordinate_model.empty() || !m.coordinate_output.empty()) {
      return "coordinates computed by a model; models are not mapped";
    }
    if (m.n_nodes < 1) return "a mesh without nodes, which the gamut/1 writer cannot restore";
    if (m.axes < 1 || static_cast<std::size_t>(m.axes) > kMaxDimensions) {
      return "coordinates of a width the draft does not hold";
    }
    if (s_.name_taken(kLegacySupport)) {
      return std::string("the study already uses the name ") + kLegacySupport +
             ", which its support would take";
    }
    return {};
  }

  bool cloud() const { return mesh_problem_.empty(); }

  // The name of the node field at `n`, a dataset of a mapped point cloud
  // reached by one link; otherwise empty.
  std::string node_field(const Node& n) const {
    const std::size_t prefix = std::strlen(kFields);
    if (!cloud() || !n.dataset || n.links != 1 || n.path.compare(0, prefix, kFields) != 0) {
      return {};
    }
    const std::string name = n.path.substr(prefix);
    return name.find('/') == std::string::npos ? name : std::string();
  }

  // The HDF5 path of a draft refusal's path.
  std::string item_path(const std::string& path) const {
    if (path.compare(0, 6, "label/") == 0) return "/" + path.substr(6);
    if (path == support_path(kLegacySupport)) return "/mesh/coordinates";
    const std::string quantity = "quantity/";
    if (path.compare(0, quantity.size(), quantity) == 0) {
      const std::string name = path.substr(quantity.size());
      return cloud() && s_.result("node_fields/" + name) ? kFields + name : "/" + name;
    }
    return path == "row" ? "/row" : "/";
  }

  // The version 1 writer gives a label and its dictionary the same name.
  // Refuse a different association rather than reproducing just its codes.
  bool label_table(const std::string& name) const {
    const auto* label = s_.label(name);
    return label && label->category == name && s_.tables.count(name) != 0;
  }

  bool array_dimension(const std::string& path) const {
    if (path.compare(0, 7, "/gamut_") != 0) return false;
    for (const auto& a : s_.arrays) {
      if (path == internal::array_scale(a.name)) return true;
    }
    return false;
  }

  // The writer recreates bare dimensions without writing their scales.
  // Treat a scale with data as a coordinate variable we cannot restore.
  Verdict dimension(const std::string& path, const char* detail, bool growable = false) const {
    const File& file = rd_.file();
    const auto conflict = dimension_conflict(file, path, file.dataset_info(path), growable);
    if (!conflict.empty()) return {kBlocked, conflict};
    return {kMapped, detail};
  }

  // The source reader may have converted a different eight-byte format.
  Verdict real_attribute(const std::string& path, const std::string& name,
                         const char* detail) const {
    Id attr(H5Aopen_by_name(rd_.file().get(), path.c_str(), name.c_str(), H5P_DEFAULT,
                            H5P_DEFAULT));
    if (!attr.valid()) return {kBlocked, "cannot open the numeric attribute"};
    Id type(H5Aget_type(attr.get()));
    if (!type.valid() || H5Tequal(type.get(), H5T_IEEE_F64LE) <= 0) {
      return {kBlocked, "the stored attribute type is not little-endian IEEE float64"};
    }
    return {kPreserved, detail};
  }

  // A writer regenerates this optional CF list. It cannot restore a
  // producer's different set of references.
  Verdict coordinates(const std::string& path) const {
    for (const auto& a : rd_.file().attributes(path)) {
      if (a.name != "coordinates") continue;
      std::string expected;
      for (const auto& name : coordinates_) expected += (expected.empty() ? "" : " ") + name;
      if (!expected.empty() && a.value.as_text() == expected) {
        return {kMapped, "the list of parameter and label names, rebuilt on restoration"};
      }
    }
    return {kBlocked, "the coordinate list differs from the names the writer can restore"};
  }

  bool eligible(const std::string& path) const {
    const auto pos = objects_.find(path);
    return pos != objects_.end() && plan_.items[pos->second].status == kPreserved;
  }

  void unchecked(const std::string& why) {
    for (const std::string& path : values_) {
      if (eligible(path)) block(path, "its values were not checked: " + why);
    }
  }

  static std::function<Verdict(const std::string&)> machinery(std::set<std::string> names) {
    return [names](const std::string& a) {
      return names.count(a) ? Verdict{kMapped, kMachineryText}
                            : Verdict{kBlocked, other_attribute(a)};
    };
  }

  Verdict root_attribute(const std::string& a) const {
    if (a == "generalisation_group" && !s_.generalisation_group.empty()) {
      return {kPreserved, "the group label for holding out whole groups"};
    }
    if (a == "format") return {kMapped, "gamut/1; the draft writes its own marker, gamut_draft"};
    if (a == "kind") {
      return s_.kind == "data" ? Verdict{kMapped, "a data file; a draft study has no content "
                                                  "attribute"}
                               : Verdict{kBlocked, "a model file; models are not mapped"};
    }
    if (a == "file_id" && s_.file_id.empty()) return {kBlocked, "empty source file ID"};
    // External files with dense attributes can exceed the gamut/1
    // writer's limits. A lift is offered only if restoration also fits.
    const auto limit = internal::max_root_text_bytes(a);
    const std::string* field = a == "title" ? &s_.title
                               : a == "license" ? &s_.license
                               : a == "source" ? &s_.source
                               : a == "references" ? &s_.references : nullptr;
    if (field) {
      if (field->empty() || field->size() > limit) {
        return {kBlocked, "this description must fit both writers and be nonempty"};
      }
      return {kPreserved, "descriptive text carried verbatim"};
    }
    if ((a == "file_id" && s_.file_id.size() > limit) ||
        (a == "writer" && s_.writer.size() > limit) ||
        (a == "created" && s_.created.size() > limit) ||
        (a == "portion_marking" && s_.portion_marking.size() > limit)) {
      return {kBlocked, "restoring this attribute exceeds the gamut/1 writer's " +
                            std::to_string(limit) + "-byte limit"};
    }
    if (a == "file_id" || a == "writer" || a == "created") {
      return {kSource, "kept with the source for restoration"};
    }
    if (a == "portion_marking") {
      if (s_.portion_marking.empty()) {
        return {kMapped, "empty, which gamut/1 counts as no marking; the study has none"};
      }
      return s_.portion_marking.size() <= kMaxTextBytes
                 ? Verdict{kPreserved, "carried exactly as the study's marking"}
                 : Verdict{kBlocked, "longer than a draft marking holds"};
    }
    return {kBlocked, other_attribute(a)};
  }

  // Why an object outside the mapping is not carried.
  std::string unsupported(const Node& n, const std::string& name) const {
    if (n.path != n.top) {
      if (n.top == "/categories") return "the draft requires a separate dictionary per row label";
      if (n.top == "/mesh" && cloud()) {
        if (n.path == "/mesh/node_labels" || n.path.compare(0, 18, "/mesh/node_labels/") == 0) {
          return "node labels; mesh labels are not mapped";
        }
        if (n.links > 1) return "reached by more than one hard link; an aliased object is not carried";
        return "not part of a point cloud the draft carries";
      }
      return n.top == "/private" ? "inside /private: a producer's record, never interpreted or "
                                   "carried"
                                 : "inside " + n.top + ", which is not mapped";
    }
    if (n.links > 1) return "reached by more than one hard link; an aliased object is not carried";
    if (n.group) {
      static const std::map<std::string, const char*> groups = {
          {"categories", "a category container with no matching labels"},
          {"mesh", "a mesh and its fields; meshes are not mapped"},
          {"models", "models; models are not mapped"},
          {"notes", "free-form public notes, which the draft does not carry"},
          {"private", "a producer's private records, never interpreted or carried"},
          {"VTKHDF", "a VTK view, which the draft does not carry"}};
      if (s_.result(name) != nullptr) return "a result computed by a model; models are not mapped";
      const auto it = groups.find(name);
      return it != groups.end() ? it->second : "a group gamut/1 does not define; not carried";
    }
    if (!n.dataset) return "neither a group nor a dataset; not carried";
    if (name.compare(0, 9, "category_") == 0) {
      return "a category dimension without a corresponding row label";
    }
    return "not part of the study: it has no role, or one gamut/1 does not define; not carried";
  }

  LegacyPlan& plan_;
  const Reader& rd_;
  const Schema& s_;
  std::uint64_t rows_;
  std::vector<std::string> coordinates_;
  std::set<std::string> values_;                  // columns with values to inspect
  std::map<std::string, std::size_t> objects_;    // object path -> its item
  std::map<std::string, std::set<std::string>> notes_;   // object path -> its warnings
  std::string mesh_problem_;   // why the mesh is not mapped; empty when it is
};

}  // namespace

LegacyPlan inspect_legacy(const std::string& path) {
  LegacyPlan plan;
  try {
    const internal::Report report = internal::validate_file(path);
    if (!report.ok()) {
      for (const internal::Finding& f : report.findings) {
        if (f.severity != "error") continue;
        plan.items.push_back({absolute(f.path), "", kBlocked,
                              "refused by gamut/1 validation: " + rule_text(f.rule)});
      }
      return plan;
    }
    const std::unique_ptr<Reader> reader = Reader::open(path);
    plan.file_id = reader->schema().file_id;
    plan.writer = reader->schema().writer;
    plan.created = reader->schema().created;
    // E11 already verified a shared support against the source geometry.
    // Restoration must reproduce that identity through the original writer.
    plan.support_id = reader->schema().mesh.support_id;
    Walk walk(reader->file());
    walk.run();
    Mapper mapper(plan, *reader);
    for (const Node& n : walk.nodes) mapper.classify(n);
    if (!walk.stopped.empty()) mapper.block(walk.stopped_at, walk.stopped);
    for (const internal::Finding& f : report.findings) {
      if (f.severity == "error" || kStorageWarnings.count(f.rule)) continue;
      mapper.warn(f.path, f.rule);
    }
    mapper.check_values(walk.stopped.empty());
    mapper.annotate();
  } catch (const Error& e) {
    plan.items.push_back({absolute(e.path()), "", kBlocked,
                          "cannot be inspected: " + rule_text(e.rule())});
  } catch (...) {
    plan.items.push_back({"/", "", kBlocked, "cannot be inspected: the inspection failed"});
  }
  if (any_blocked(plan)) plan.study.reset();
  return plan;
}

}  // namespace exchange
}  // namespace gamut_core
