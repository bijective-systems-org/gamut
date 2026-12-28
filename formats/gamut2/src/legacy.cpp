// The gamut/1 inventory and forward mapping of legacy.hpp. The gamut/1
// validator decides the file first; a valid file is walked by name alone,
// through hard links only, each object once; the supported shapes are
// read with the core's Reader, or from the datasets themselves where it
// takes one run of a changing mesh at a time, and a model's numbers by
// read_operation_data, and handed to the format's validation.
#include "legacy.hpp"

#include <hdf5.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <map>
#include <memory>
#include <numeric>
#include <set>
#include <type_traits>
#include <utility>

#include "bare_dimension.hpp"
#include "h5.hpp"
#include "names.hpp"
#include "operator_data.hpp"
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

// A result's stored BitRound declaration (gamut/1 SPEC.md 9.2 and 11.3).
const char kRoundAttr[] = "_QuantizeBitRoundNumberOfSignificantBits";

// The two objects a shared mesh with coordinates per group adds (gamut/1
// SPEC.md 10.2): its instance dimension and each row's instance.
const char kInstanceScale[] = "/mesh/instance";
const char kRowInstance[] = "/mesh/row_instance";

// The objects only a changing mesh has (gamut/1 SPEC.md 10.4).
const char kInstanceBoundary[] = "/mesh/instance_plus_one";
const char kInstanceNodes[] = "/mesh/instance_nodes";
const char kInstanceCells[] = "/mesh/instance_cells";
const char kRowNodeStart[] = "/mesh/row_node_start";
const char kRowCellStart[] = "/mesh/row_cell_start";

// A model file's models (gamut/1 SPEC.md 10.5), and what an object holding
// a model's numbers becomes once read_operation_data has accepted them.
const char kModels[] = "/models";
const char kModelNumber[] =
    "a number, boolean, text or null of the model's numbers: its key, type and value exactly";
const char kModelRefused[] = "part of a model whose numbers are not carried";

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

// The name of an array's index axis: the array's gamut/1 dimension without
// the reserved prefix, so `wall`, stored on gamut_wall_d1, lies on wall_d1.
// The array's name alone decides it, never a length or another name.
std::string index_axis(const std::string& array) {
  return internal::array_scale(array).substr(std::strlen("/gamut_"));
}

std::string rule_text(const std::string& rule) {
  if (rule.empty()) return "it cannot be read";
  return rule;
}

// Why something was refused, with the rule it breaks: E rules are gamut/1's.
std::string reason(const std::string& rule, const std::string& message) {
  if (rule.empty()) return message;
  return message + " (" + (rule[0] == 'E' ? "gamut/1" : "gamut/2") + " rule " + rule + ")";
}

std::string reason(const Error& e) { return reason(e.rule(), e.what()); }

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

// The two locations of a mapped mesh, for its fields and its mesh labels.
// They share every rule but their location: a node field becomes a node
// quantity on mesh, a cell field a cell quantity on it with one value per
// cell in cell order. Each lies in its own group, on its own mesh dimension,
// and keeps the units, type, missing values and relationship of its source.
// A node label becomes a site label of mesh and a cell label a cell label of
// it: one code per position, whatever the rows, at its stored width, with
// its same-named dictionary when it has one. On a changing mesh a field's
// values lie end to end on its own value dimension, row by row over the
// sites or cells of each row's instance, and are kept packed so; a label
// holds one code per stored site or cell, in catalog order.
struct FieldKind {
  const char* where;          // the gamut/1 location, as a result declares it
  const char* group;          // the group holding the fields
  const char* scale;          // the mesh dimension of a field's second axis
  Association association;    // what each field becomes
  const char* kept;           // what a carried field becomes
  const char* holds;          // what the carried group holds
  const char* labels;         // the group holding the mesh labels
  const char* label_kept;     // what a carried mesh label becomes
  const char* label_holds;    // what the carried label group holds
  const char* values;         // a changing mesh's dimension of a field's values
  const char* packed;         // what a carried field of a changing mesh becomes
};

const FieldKind kFieldKinds[] = {
    {"node", "/mesh/node_fields", "/mesh/node", Association::Node,
     "a node quantity on mesh of the same name, type and [row, node] values",
     "the node fields, each a node quantity on mesh", "/mesh/node_labels",
     "a site label of mesh of the same name: one code per node in node order, at its stored "
     "width",
     "the node labels, each a site label of mesh", "/mesh/node_value",
     "a node quantity on mesh of the same name and type, its values packed row by row over "
     "the sites of each row's instance, in site order"},
    {"cell", "/mesh/cell_fields", "/mesh/cell", Association::Cell,
     "a cell quantity on mesh of the same name, type and [row, cell] values, in cell order",
     "the cell fields, each a cell quantity on mesh", "/mesh/cell_labels",
     "a cell label of mesh of the same name: one code per cell in cell order, at its stored "
     "width",
     "the cell labels, each a cell label of mesh", "/mesh/cell_value",
     "a cell quantity on mesh of the same name and type, its values packed row by row over "
     "the cells of each row's instance, in cell order"}};

// The kind of field at the gamut/1 location `where`; null for a scalar.
const FieldKind* field_kind(const std::string& where) {
  for (const FieldKind& k : kFieldKinds) {
    if (where == k.where) return &k;
  }
  return nullptr;
}

// The kind of field a quantity of association `a` is; null for any other.
const FieldKind* field_kind(Association a) {
  for (const FieldKind& k : kFieldKinds) {
    if (a == k.association) return &k;
  }
  return nullptr;
}

// The concept path the gamut/1 reader takes for the field `name`, and the
// HDF5 path of its dataset.
std::string field_concept(const FieldKind& k, const std::string& name) {
  return std::string(k.where) + "_fields/" + name;
}

std::string field_object(const FieldKind& k, const std::string& name) {
  return std::string(k.group) + "/" + name;
}

// The same for the mesh label `name`.
std::string label_concept(const FieldKind& k, const std::string& name) {
  return std::string(k.where) + "_labels/" + name;
}

std::string label_object(const FieldKind& k, const std::string& name) {
  return std::string(k.labels) + "/" + name;
}

// A field or mesh label of a mapped mesh: its kind and name; no kind for
// anything else.
struct Field {
  const FieldKind* kind = nullptr;
  std::string name;
};

// A legacy cell array, the bare dimension it lies on, and what each becomes.
// The arrays map in this order: types, offsets, connectivity.
struct CellPart {
  const char* array;
  const char* dimension;
  const char* holds;
  const char* counts;
};

const CellPart kCellParts[] = {
    {"/mesh/cell_types", "/mesh/cell", "the type of each cell, in cell order",
     "the number of cells of the support mesh"},
    {"/mesh/cell_offsets", "/mesh/cell_plus_one", "the offsets of the cells' node IDs, in order",
     "one more than the number of cells"},
    {"/mesh/cell_connectivity", "/mesh/index",
     "the node IDs of each cell in stored order, as site IDs of mesh",
     "the number of node IDs the cells list"}};

// What the connectivity of a changing mesh becomes: its node numbers are
// local to the cell's instance, as are the site IDs, so neither is rebased.
const char kLocalConnectivity[] =
    "the node numbers of each cell in stored order, as site IDs of the cell's own instance";

// The objects only a changing mesh has, beside its coordinates, cells,
// labels and fields: three dimensions (no `dimension`), its instances' and
// its rows' starts in the nodes and, with `cells`, in the cells. The
// instance starts are kept exactly. The row starts are mapped: each with
// the length of its value dimension last becomes the row offsets, which
// must equal those the selectors derive.
struct CatalogPart {
  const char* path;
  const char* dimension;   // the dimension an array lies on; null for a dimension
  bool cells;
  const char* holds;
};

const CatalogPart kCatalogParts[] = {
    {kInstanceBoundary, nullptr, false, "one more than the instances in the catalog of mesh"},
    {"/mesh/node_value", nullptr, false,
     "the sites the rows of mesh select, the packed first dimension of its node quantities"},
    {"/mesh/cell_value", nullptr, true,
     "the cells the rows of mesh select, the packed first dimension of its cell quantities"},
    {kInstanceNodes, kInstanceBoundary, false,
     "where each instance's nodes start: the geometry offsets of mesh, exactly"},
    {kInstanceCells, kInstanceBoundary, true,
     "where each instance's cells start: the cell geometry offsets of mesh, exactly"},
    {kRowNodeStart, "/row", false,
     "where each row's node values start: the row offsets of mesh, checked against those its "
     "selectors derive"},
    {kRowCellStart, "/row", true,
     "where each row's cell values start: the cell row offsets of mesh, checked against those "
     "its selectors derive"}};

// Why a changing mesh with cells and an instance without any is refused.
const char kInstanceWithoutCells[] =
    "an instance without cells in a mesh with cells; the gamut/1 writer stores cells in every "
    "instance or in none";

// Numbers each entry of `ids` by its position within its segment of
// `offsets`, from 0 in every segment: the local site or cell IDs of a
// changing catalog. A segment outside `ids` is left for validation to refuse.
void number_by_segment(const std::vector<std::int64_t>& offsets, std::vector<std::int64_t>& ids) {
  const auto n = static_cast<std::int64_t>(ids.size());
  for (std::size_t k = 0; k + 1 < offsets.size(); ++k) {
    const std::int64_t first = offsets[k], last = offsets[k + 1];
    if (first < 0 || last < first || last > n) continue;
    std::iota(ids.begin() + first, ids.begin() + last, std::int64_t(0));
  }
}

// Whether `path` is `group` or lies inside it.
bool within(const std::string& path, const std::string& group) {
  return path.compare(0, group.size(), group) == 0 &&
         (path.size() == group.size() || path[group.size()] == '/');
}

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
    return "the stored numeric type does not match gamut/2 exactly";
  }
  if (empty) return {};
  // Unallocated chunks can make unwritten cells look like observations.
  H5D_space_status_t status = H5D_SPACE_STATUS_ERROR;
  if (H5Dget_space_status(dset.get(), &status) < 0 || status != H5D_SPACE_STATUS_ALLOCATED) {
    return "the dataset has unallocated storage or its allocation could not be checked";
  }
  return {};
}

// A convenience reader may coerce an integer or skip an array. Inspect
// the stored declaration first. Only the writer's scalar encodings can
// be restored without guessing the producer's type.
std::string stored_note(hid_t object, const std::string& key, NoteValue& value) {
  Id attr(H5Aopen(object, key.c_str(), H5P_DEFAULT));
  Id type(attr.valid() ? H5Aget_type(attr.get()) : H5I_INVALID_HID);
  Id space(attr.valid() ? H5Aget_space(attr.get()) : H5I_INVALID_HID);
  if (!type.valid() || !space.valid()) return "the attribute cannot be opened";
  if (H5Sget_simple_extent_type(space.get()) != H5S_SCALAR) {
    return "not one value; the gamut/1 writer stores each note as a scalar";
  }
  const bool integer = H5Tequal(type.get(), H5T_STD_I64LE) > 0;
  if (integer || H5Tequal(type.get(), H5T_IEEE_F64LE) > 0) {
    std::int64_t i = 0;
    double d = 0.0;
    if ((integer ? H5Aread(attr.get(), H5T_NATIVE_INT64, &i)
                 : H5Aread(attr.get(), H5T_NATIVE_DOUBLE, &d)) < 0) {
      return "the value cannot be read";
    }
    value = integer ? NoteValue(i) : NoteValue(d);
    return {};
  }
  const auto bytes = H5Tget_size(type.get());
  if (H5Tget_class(type.get()) != H5T_STRING || H5Tis_variable_str(type.get()) != 0 ||
      bytes == 0 || H5Tequal(type.get(), internal::string_type(bytes).get()) <= 0) {
    return "not little-endian int64, IEEE float64 or fixed-length NUL-padded UTF-8 text, the "
           "types in which the gamut/1 writer stores a note";
  }
  if (bytes > kMaxTextBytes) return "a note too long for a gamut/2 root attribute";
  std::string text(bytes, '\0');
  if (H5Aread(attr.get(), type.get(), &text[0]) < 0) return "the value cannot be read";
  if (text == std::string(1, '\0')) text.clear();
  value = std::move(text);
  return {};
}

// Why the attribute `name` of the object at `path` is not text as the
// gamut/1 writer stores it: one fixed-length NUL-padded UTF-8 value sized to
// its bytes, a single NUL for empty text. Empty when it is, with the text in
// `text`; a reader's collapsed view never stands in for the stored bytes.
std::string stored_text(const File& f, const std::string& path, const std::string& name,
                        std::string& text) {
  Id attr(H5Aopen_by_name(f.get(), path.c_str(), name.c_str(), H5P_DEFAULT, H5P_DEFAULT));
  Id type(attr.valid() ? H5Aget_type(attr.get()) : H5I_INVALID_HID);
  Id space(attr.valid() ? H5Aget_space(attr.get()) : H5I_INVALID_HID);
  if (!type.valid() || !space.valid()) return "the attribute cannot be opened";
  if (H5Sget_simple_extent_type(space.get()) != H5S_SCALAR) {
    return "not one value; the gamut/1 writer stores it as one text value";
  }
  const auto bytes = H5Tget_size(type.get());
  if (H5Tget_class(type.get()) != H5T_STRING || H5Tis_variable_str(type.get()) != 0 ||
      bytes == 0 || bytes > internal::kMaxAttributeBytes ||
      H5Tequal(type.get(), internal::string_type(bytes).get()) <= 0) {
    return "not fixed-length NUL-padded UTF-8 text, as the gamut/1 writer stores it";
  }
  std::string raw(bytes, '\0');
  if (H5Aread(attr.get(), type.get(), &raw[0]) < 0) return "the value cannot be read";
  if (raw == std::string(1, '\0')) raw.clear();
  if (raw.find('\0') != std::string::npos || !internal::valid_utf8(raw)) {
    return "text padded, holding a NUL or not UTF-8; the gamut/1 writer sizes text to its bytes";
  }
  text = std::move(raw);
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
    std::vector<Error> damaged;
    const std::vector<Member> members = f_.members(path, &damaged);
    if (!damaged.empty()) {
      stop(path, damaged.front().what());
      return;
    }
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

const char kMachineryText[] = "dimension-scale machinery; gamut/2 writes its own";

// Why an attribute outside the mapping is not carried.
std::string other_attribute(const std::string& a) {
  static const std::map<std::string, const char*> known = {
      {"trained_on", "the data files a model was trained on: lineage the producing tool records, "
                     "which gamut/2 does not carry"},
      {"evaluated_from", "the model file the data was evaluated from: lineage gamut/2 does not "
                         "carry"},
      {"axis", "the axis of a coordinate derivative or of a component this mapping does not "
               "carry"},
      {"vector", "a vector component this mapping does not carry"},
      {"model", "the model name belongs on a result in a model file"},
      {"output", "the output key belongs on a result in a model file"},
      {"_QuantizeBitRoundNumberOfSignificantBits",
       "a BitRound declaration, carried only on a floating result this mapping carries"},
      {"_FillValue", "declares a fill value; gamut/2 holds no fill values"},
      {"_NCProperties", "netCDF provenance, which the gamut/2 writer does not carry"},
      {"DIMENSION_LABELS", "netCDF machinery gamut/2 does not carry"},
      {"_nc3_strict", "netCDF machinery gamut/2 does not carry"}};
  const auto it = known.find(a);
  return it != known.end() ? it->second : "an attribute this mapping does not carry";
}

class Mapper {
 public:
  Mapper(LegacyPlan& plan, const Reader& reader)
      : plan_(plan), rd_(reader), s_(reader.schema()),
        rows_(static_cast<std::uint64_t>(reader.schema().rows)),
        model_file_(reader.schema().kind == "model") {
    mesh_problem_ = mesh_problem();
    cells_ = mapped_mesh() && rd_.file().exists(kCellParts[0].array);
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
    const Field field = field_of(n);
    const internal::Result* r = plain ? s_.result(name)
                                : field.kind ? s_.result(field_concept(*field.kind, field.name))
                                             : nullptr;
    const auto* label = plain ? s_.label(name) : nullptr;
    const auto* param = plain ? s_.parameter(name) : nullptr;
    const auto* array = plain ? s_.array(name) : nullptr;
    const auto* constant = plain ? s_.constant(name) : nullptr;
    Verdict object{kBlocked, ""};
    std::function<Verdict(const std::string&)> attribute;
    if (n.path == "/") {
      object = {kMapped, "the root group; the study's root in gamut/2"};
      attribute = [this](const std::string& a) { return root_attribute(a); };
    } else if (plain && name == "row") {
      values_.insert(n.path);
      auto why = storage_problem(rd_.file(), n.path, H5T_STD_I64LE, rows_ == 0);
      if (why.empty() && model_file_ && rows_ != 0) why = "rows in a model file, which has none";
      // A contract's layout holds no rows, so a model file's empty row
      // dimension is the layout's own, never read as row IDs.
      object = !why.empty()  ? Verdict{kBlocked, why}
               : model_file_ ? Verdict{kMapped, "the empty row dimension of a model file; the "
                                                "contract's layout holds no rows"}
                             : Verdict{kPreserved, "the row IDs, exact and in order"};
      attribute = machinery({"CLASS", "NAME", "REFERENCE_LIST"});
    } else if (n.path == "/categories" && n.group && n.links == 1 && !s_.tables.empty()) {
      object = {kMapped, "the dictionaries are stored with their labels"};
      attribute = machinery({});
    } else if (n.top == "/categories" && n.dataset && n.links == 1 &&
               carried_table(n.path.substr(n.top.size() + 1))) {
      object = {kPreserved, "the label names in code order"};
      attribute = machinery({"DIMENSION_LIST"});
    } else if (plain && name.compare(0, 9, "category_") == 0 && carried_table(name.substr(9))) {
      object = dimension(n.path, "the number of categories in the label's dictionary", true);
      attribute = machinery({"CLASS", "NAME", "REFERENCE_LIST"});
    } else if (label) {
      values_.insert(n.path);
      const hid_t type = label->dtype == DType::Int64 ? H5T_STD_I64LE : H5T_STD_I32LE;
      std::string why = storage_problem(rd_.file(), n.path, type, rows_ == 0);
      if (!label_table(name)) why = "the source label needs its own same-named category table";
      if (why.empty() && model_file_ && label->role != kCategoricalRole) {
        why = "a label whose role is not categorical; a model contract's labels are categorical "
              "inputs";
      }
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
    } else if (param || array || constant || (r && (r->where == "scalar" || field.kind))) {
      const bool input = param || array;
      const auto dtype = param ? param->dtype : array ? array->dtype
                         : constant ? constant->dtype : r->dtype;
      const auto& units = param ? param->units : array ? array->units
                         : constant ? constant->units : r->units;
      const std::string quantity = field.kind ? field.name : name;
      const auto path = quantity_path(quantity);
      // A coordinate derivative's axis is never read as a component's.
      const bool position = r && r->relation.with_respect_to == "coordinates";
      const std::string component =
          r && !position ? component_problem(n, *r, field.kind != nullptr) : std::string();
      const bool carried = r && field.kind && !position && !r->vector.empty() && component.empty();
      const bool units_ok = accepted([&] { check_units(units, path); });
      const char* bad_units = "the units do not meet the format's length or syntax rules";
      values_.insert(n.path);
      std::string why;
      if (!accepted([&] { check_name(quantity, path); })) {
        why = "the quantity name is outside the format's rules";
      } else if (field.kind && internal::reserved_root_name(field.name)) {
        // A nested field can be valid in the source even though the
        // legacy writer reserves its name for a root object.
        why = "the gamut/1 writer reserves this name and cannot restore the field";
      } else if (!units_ok) {
        why = bad_units;
      } else if (dtype != DType::Float64 && !(dtype == DType::Int64 && (input || constant)) &&
                 !(dtype == DType::Float32 && (r || constant))) {
        why = "the source type cannot be restored for this role";
      } else if (position) {
        why = "a derivative with respect to node position, which gamut/2 does not declare";
      } else if (!component.empty()) {
        why = component;
      } else if (model_file_ && input &&
                 !(param ? param->lower && param->upper : array->lower && array->upper)) {
        why = "an input without both bounds; a model contract's input declares its domain";
      } else if (model_file_ && r && !r->served()) {
        why = "a result no model computes; each result of a model contract is given by one "
              "operation";
      } else {
        const hid_t type = dtype == DType::Int64 ? H5T_STD_I64LE
                           : dtype == DType::Float32 ? H5T_IEEE_F32LE : H5T_IEEE_F64LE;
        // A changing mesh's field holds what its rows select.
        const bool none = field.kind && changing_mesh() ? length_of(field.kind->values) == 0
                                                        : !constant && rows_ == 0;
        if (field.kind) why = field_layout(*field.kind, n.path);
        if (why.empty()) why = storage_problem(rd_.file(), n.path, type, none);
      }
      const char* kept = !field.kind      ? "a quantity of the same name, shape and type"
                         : changing_mesh() ? field.kind->packed
                                           : field.kind->kept;
      object = why.empty() ? Verdict{kPreserved, kept} : Verdict{kBlocked, why};
      const auto scales = machinery({"DIMENSION_LIST"});
      attribute = [=](const std::string& a) {
        if (a == "role" && !field.kind) {
          if (constant) return Verdict{kMapped, "one value for the study, independent of rows"};
          return input ? Verdict{kMapped, "the input role and its dimensions"}
                       : Verdict{kMapped, writing_version() == Version::V3_0
                                              ? "a scalar; a file for Gamut 3.0 cannot say that it is a result"
                                              : "a scalar result"};
        }
        if (param && a == "run_group" && model_file_) {
          return Verdict{kBlocked, "a time input's group label; a model contract's labels are "
                                   "categorical, never a group"};
        }
        if (param && a == "run_group" && !param->run_group.empty()) {
          return Verdict{kPreserved, "the time input's group label"};
        }
        if (input && (a == "lower" || a == "upper")) {
          return real_attribute(n.path, a, "the input bound in its declared units");
        }
        if (r && !field.kind && a == "coordinates") return coordinates(n.path);
        if (r && model_file_ && (a == "model" || a == "output")) return served(n.path, a, *r);
        if (r && a == kRoundAttr) {
          return model_file_ ? Verdict{kBlocked, "a BitRound declaration, which a model contract "
                                                 "does not carry"}
                             : rounding(*r);
        }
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
        if (a == "vector" || a == "axis") {
          if (carried) {
            return Verdict{kPreserved, a == "vector" ? "the vector the field is a component of"
                                                     : "the field's component axis"};
          }
          if (!component.empty()) return Verdict{kBlocked, component};
        }
        if (a == "units") {
          return units_ok ? Verdict{kPreserved, "carried verbatim as the quantity's units"}
                          : Verdict{kBlocked, bad_units};
        }
        return scales(a);
      };
    } else if (n.path == "/mesh" && n.group && n.links == 1) {
      object = mapped_mesh() ? Verdict{kMapped, mesh_text()} : Verdict{kBlocked, mesh_problem_};
      const bool ok = mapped_mesh();
      const bool changing = changing_mesh();
      // Only fixed point-cloud coordinates enter the digest (gamut/1 SPEC.md 14).
      const char* digest = cells_ ? "the digest of the node count and cells, checked against "
                                    "them and reproduced on restoration"
                           : fixed_mesh() ? "the digest of the node count and coordinates, checked "
                                            "against them and reproduced on restoration"
                                          : "the digest of the node count, checked against it "
                                            "and reproduced on restoration";
      const char* per = fixed_mesh()     ? "fixed: one set of coordinates for all rows"
                        : grouped_mesh() ? "per group: one instance per observed category of the "
                                           "group label, which the support links"
                                         : "per run: one stored instance per row";
      attribute = [ok, changing, digest, per](const std::string& a) {
        if (!ok) return Verdict{kBlocked, "on a mesh that is not mapped"};
        if (a == "kind") {
          return changing ? Verdict{kMapped, "changing: each instance holds its own nodes, "
                                             "related to no other instance's"}
                          : Verdict{kMapped, "shared: the same nodes in every row"};
        }
        if (a == "per") return Verdict{kMapped, per};
        if (a == "support_id") {
          // gamut/1 SPEC.md 10.4 gives a changing mesh none.
          return changing ? Verdict{kBlocked, "a support ID on a changing mesh, which the "
                                              "gamut/1 writer does not restore"}
                          : Verdict{kMapped, digest};
        }
        return Verdict{kBlocked, other_attribute(a)};
      };
    } else if (const CellPart* part = cell_part(n)) {
      const auto k = static_cast<std::size_t>(part - kCellParts);
      if (n.path == part->dimension) {
        // A changing mesh's cells grow with its catalog.
        object = dimension(n.path, part->counts, changing_mesh(), cell_length(k));
        attribute = machinery({"CLASS", "NAME", "REFERENCE_LIST"});
      } else {
        values_.insert(n.path);
        object = cell_array(*part, k);
        attribute = machinery({"DIMENSION_LIST"});
      }
    } else if (const CatalogPart* catalog = catalog_part(n)) {
      if (catalog->dimension == nullptr) {
        // Each grows, as the gamut/1 writer makes it. The value dimensions'
        // lengths are decided with the rows' starts.
        const bool boundary = n.path == kInstanceBoundary;
        object = dimension(n.path, catalog->holds, true,
                           boundary ? std::optional<std::uint64_t>(instances() + 1)
                                    : std::nullopt);
        attribute = machinery({"CLASS", "NAME", "REFERENCE_LIST"});
      } else {
        values_.insert(n.path);
        object = catalog_array(*catalog);
        attribute = machinery({"DIMENSION_LIST"});
      }
    } else if (mapped_mesh() && n.links == 1 && n.dataset &&
               (n.path == "/mesh/node" || n.path == "/mesh/axis")) {
      // A changing mesh's nodes grow with its catalog, its instances end to end.
      const bool grows = changing_mesh() && n.path == "/mesh/node";
      object = dimension(n.path,
                         n.path == "/mesh/node" ? "the number of sites of the support mesh"
                                                : "the number of coordinates of each point of mesh",
                         grows,
                         grows ? std::optional<std::uint64_t>(
                                     static_cast<std::uint64_t>(s_.mesh.n_nodes))
                               : std::nullopt);
      attribute = machinery({"CLASS", "NAME", "REFERENCE_LIST"});
    } else if (mapped_mesh() && n.links == 1 && n.dataset && n.path == "/mesh/coordinates") {
      values_.insert(n.path);
      const bool units_ok =
          accepted([&] { check_units(s_.mesh.coordinate_units, support_path(kLegacySupport)); });
      const char* bad_units = "the units do not meet the format's length or syntax rules";
      std::string why = s_.mesh.coordinate_dtype != DType::Float64
                            ? "float32 coordinates; the format's points are float64 and nothing "
                              "is converted"
                            : !units_ok ? bad_units
                            : fixed_mesh() ? std::string() : coordinate_layout();
      if (why.empty()) {
        const bool none = moving_mesh() ? instances() == 0
                                        : changing_mesh() && s_.mesh.n_nodes == 0;
        why = storage_problem(rd_.file(), n.path, H5T_IEEE_F64LE, none);
      }
      const char* kept = fixed_mesh() ? "the points of mesh in node order, bit for bit"
                         : changing_mesh() ? "the points of mesh's catalog, one instance after "
                                             "another in stored order, bit for bit"
                         : grouped_mesh() ? "the positions of mesh's catalog, one instance "
                                            "after another in stored order, bit for bit"
                                          : "the positions of mesh's catalog, one instance per "
                                            "row in row order, bit for bit";
      object = why.empty() ? Verdict{kPreserved, kept} : Verdict{kBlocked, why};
      const auto scales = machinery({"DIMENSION_LIST"});
      attribute = [=](const std::string& a) {
        if (a != "units") return scales(a);
        return units_ok ? Verdict{kPreserved, "carried verbatim as the support's units"}
                        : Verdict{kBlocked, bad_units};
      };
    } else if (moving_mesh() && grouped_mesh() && n.links == 1 && n.dataset &&
               n.path == kInstanceScale) {
      object = dimension(n.path, "the number of instances in the catalog of mesh", true);
      attribute = machinery({"CLASS", "NAME", "REFERENCE_LIST"});
    } else if (grouped_mesh() && n.links == 1 && n.dataset && n.path == kRowInstance) {
      // The support's own selectors, read and checked, never a quantity.
      values_.insert(n.path);
      std::string why = row_layout(n.path);
      if (why.empty()) why = storage_problem(rd_.file(), n.path, H5T_STD_I64LE, rows_ == 0);
      object = why.empty() ? Verdict{kMapped, "each row's instance as its catalog position: the "
                                              "selectors of mesh, exactly, not a quantity"}
                           : Verdict{kBlocked, why};
      attribute = machinery({"DIMENSION_LIST"});
    } else if (const FieldKind* kind = field_group(n)) {
      // The gamut/1 writer creates a field group only for its first field.
      object = holds_fields(*kind)
                   ? Verdict{kMapped, kind->holds}
                   : Verdict{kBlocked, "a field group without fields, which the gamut/1 writer "
                                       "does not restore"};
      attribute = machinery({});
    } else if (const Field ml = label_of(n); ml.kind) {
      values_.insert(n.path);
      // Present but empty, `category` names no table and is read as absent.
      const bool category =
          std::find(n.attrs.begin(), n.attrs.end(), "category") != n.attrs.end();
      const std::string why = mesh_label_problem(*ml.kind, ml.name, category);
      object = why.empty() ? Verdict{kPreserved, ml.kind->label_kept} : Verdict{kBlocked, why};
      const bool table = mesh_table(ml.name);
      const auto scales = machinery({"DIMENSION_LIST"});
      attribute = [=](const std::string& a) {
        if (a != "category") return scales(a);
        return table ? Verdict{kMapped, "the label's dictionary"}
                     : Verdict{kBlocked, "names no dictionary the label carries"};
      };
    } else if (const FieldKind* labels = label_group(n)) {
      // The gamut/1 writer creates a label group only for its first label.
      object = holds_labels(*labels)
                   ? Verdict{kMapped, labels->label_holds}
                   : Verdict{kBlocked, "a label group without labels, which the gamut/1 writer "
                                       "does not restore"};
      attribute = machinery({});
    } else if (model_file_ && n.path == kModels && n.group && n.links == 1) {
      object = {kMapped, "the models, each the operation of the contract named by its model ID"};
      attribute = machinery({});
    } else if (model_file_ && n.group && n.links == 1 && n.top == kModels &&
               n.path.find('/', n.top.size() + 1) == std::string::npos) {
      std::map<std::string, Verdict> verdicts;
      object = model_group(n, verdicts);
      attribute = [verdicts = std::move(verdicts)](const std::string& a) { return verdicts.at(a); };
    } else if (const std::string id = holder(n.path); !id.empty()) {
      // Inside a decided model: read_operation_data has accounted for every
      // object and attribute here, or refused the model whole.
      decided_.insert(n.path);
      const std::string leaf = n.path.substr(n.path.rfind('/') + 1);
      if (refused_models_.count(id)) {
        object = {kBlocked, kModelRefused};
        attribute = [](const std::string&) { return Verdict{kBlocked, kModelRefused}; };
      } else if (n.group) {
        object = {kPreserved, "a nested dictionary of the model's numbers, under its own key"};
        attribute = [](const std::string&) { return Verdict{kPreserved, kModelNumber}; };
      } else if (n.dataset && internal::reserved_name(leaf)) {
        object = {kMapped, "the bare dimension of one axis of a model array, which the codec "
                           "writes again"};
        attribute = machinery({"CLASS", "NAME", "REFERENCE_LIST"});
      } else if (n.dataset) {
        object = {kPreserved, "an array or list of strings of the model's numbers: its key, "
                              "dtype, shape and values exactly"};
        attribute = machinery({"DIMENSION_LIST"});
      } else {
        object.detail = "neither a group nor a dataset; not carried";
        attribute = [](const std::string&) { return Verdict{kBlocked, "on an object not carried"}; };
      }
    } else if (n.path == "/notes" && n.group && n.links == 1) {
      std::map<std::string, Verdict> verdicts;
      object = public_notes(n, verdicts);
      attribute = [verdicts = std::move(verdicts)](const std::string& a) { return verdicts.at(a); };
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
    // A refused model or column is a refusal of its own content; the other
    // columns are still checked.
    for (const LegacyItem& item : plan_.items) {
      if (item.status == kBlocked && item.attribute.empty() && item.path != "/" &&
          !values_.count(item.path) && !decided_.count(item.path)) {
        return unchecked("the file holds objects this mapping does not carry");
      }
    }
    Study study;
    study.ordered = false;   // the source is not known to list its own
    if (!s_.portion_marking.empty()) study.metadata.marking = s_.portion_marking;
    if (!s_.title.empty()) study.metadata.title = s_.title;
    if (!s_.license.empty()) study.metadata.license = s_.license;
    if (!s_.source.empty()) study.metadata.source = s_.source;
    if (!s_.references.empty()) study.metadata.references = s_.references;
    study.metadata.keyed_notes = std::move(keyed_notes_);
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
      block("/", "too many row labels for gamut/2");
      return unchecked("the study exceeds gamut/2 limits");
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
        if (study.version == Version::V3_0) {
          check_unmarked_labels(label.categories, label_path(label.name));
        }
      } catch (const Error& e) {
        block("/categories/" + l.category, "the label declaration cannot be carried: " + reason(e));
        block("/" + l.name, "its label declaration is not representable: " + reason(e));
        continue;
      }
      study.labels.push_back(std::move(label));
    }
    // An unlabelled position in one input implies nothing about a
    // position in another, even if both arrays have the same length. Each
    // array's axis is named by the array alone (index_axis), so every lift
    // of an array of that name gives the same axis name whatever else its
    // file holds. A name the file already uses blocks the array: nothing is
    // renumbered.
    for (const auto& a : s_.arrays) {
      if (study.axes.size() >= kMaxAxes || a.length <= 0 ||
          static_cast<std::uint64_t>(a.length) > kMaxAxisLength) {
        block("/" + a.name, "the number or length of array axes exceeds gamut/2 limits");
        return unchecked("the study exceeds the format's limits");
      }
      Axis axis;
      axis.kind = AxisKind::Index;
      axis.length = static_cast<std::size_t>(a.length);
      axis.name = index_axis(a.name);
      if (axis.name.size() > kMaxNameBytes) {
        block("/" + a.name, "the name of its index axis, the array's name followed by _d1, is "
                            "longer than the " + std::to_string(kMaxNameBytes) +
                            " bytes a gamut/2 name holds");
        continue;
      }
      if (s_.name_taken(axis.name)) {
        block("/" + a.name, "the name of its index axis, the array's name followed by _d1, is "
                            "already a name in the file; nothing is renumbered");
        continue;
      }
      add_input(a).axes.push_back(axis.name);
      study.axes.push_back(std::move(axis));
    }
    // The site IDs are the node positions, within each instance of a
    // changing mesh. Size them once the counts fit.
    if (mapped_mesh()) {
      const auto nodes = static_cast<std::uint64_t>(s_.mesh.n_nodes);
      const auto width = static_cast<std::size_t>(s_.mesh.axes);
      if (nodes > kMaxSites) {
        block("/mesh/node", "more than " + std::to_string(kMaxSites) +
                                " nodes, the most sites a gamut/2 support holds");
        return unchecked("the study exceeds the format's limits");
      }
      const std::string path = support_path(kLegacySupport);
      const ChangingCounts counts = changing_mesh() ? catalog_counts() : ChangingCounts();
      try {
        if (moving_mesh()) {
          // Count the row IDs and selectors together before allocating
          // the catalog. The row count itself must fit first.
          ExtentProduct positions;
          positions.multiply(instances());
          positions.multiply(nodes);
          positions.multiply(width);
          const MovingCounts moving{instances(), nodes, rows_, positions.values(), width};
          check_moving_counts(moving, path);
          study.rows.edit().resize(static_cast<std::size_t>(rows_));
          check_moving_bytes_with(study, moving, path);
        } else if (changing_mesh()) {
          // The catalog, its cells and both row segmentations together,
          // the row count first, as for a moving mesh.
          check_changing_counts(counts, path);
          study.rows.edit().resize(static_cast<std::size_t>(rows_));
          check_bytes_with(study, counts, path);
        } else {
          check_bytes_with(study, Piece::Support, nodes, width);
        }
      } catch (const Error& e) {
        block(changing_mesh() ? "/mesh" : moving_mesh() ? "/mesh/coordinates" : "/mesh/node",
              "the support it maps to is refused: " + reason(e));
        return unchecked("the study exceeds the format's limits");
      }
      Support mesh;
      mesh.name = kLegacySupport;
      mesh.units = s_.mesh.coordinate_units;
      mesh.dimensions = width;
      mesh.site_ids.edit().resize(static_cast<std::size_t>(nodes));
      // A changing catalog numbers them once its geometry is read.
      if (!changing_mesh()) std::iota(mesh.site_ids.edit().begin(), mesh.site_ids.edit().end(), std::int64_t(0));
      // Per run row r takes catalog position r, generated. Per group the
      // selectors and instance IDs are read with the rows, below.
      if (!fixed_mesh()) {
        mesh.kind = moving_mesh() ? SupportKind::Moving : SupportKind::Changing;
        mesh.instance_ids.edit().resize(static_cast<std::size_t>(instances()));
        mesh.selectors.edit().resize(static_cast<std::size_t>(rows_));
        if (grouped_mesh()) {
          mesh.group = s_.mesh.per_group();
        } else {
          std::vector<std::int64_t>& selectors = mesh.selectors.edit();
          std::iota(selectors.begin(), selectors.end(), std::int64_t(0));
        }
      }
      // A changing support holds every vector at full length, read or not,
      // so each later limit counts it once. Its last row offsets are the
      // lengths of the value dimensions, which its quantities' shapes take.
      if (changing_mesh()) {
        const auto instances1 = static_cast<std::size_t>(counts.instances) + 1;
        const auto rows1 = static_cast<std::size_t>(rows_) + 1;
        mesh.geometry.edit().resize(instances1);
        mesh.row_offsets.edit().assign(rows1, 0);
        mesh.row_offsets.edit().back() = static_cast<std::int64_t>(counts.samples);
        if (cells_) {
          Cells c;
          c.ids.edit().resize(static_cast<std::size_t>(counts.cells));
          c.types.edit().resize(c.ids.size());
          c.offsets.edit().resize(c.ids.size() + 1);
          c.node_ids.edit().resize(static_cast<std::size_t>(counts.cell_refs));
          c.instance_offsets.edit().resize(instances1);
          c.row_offsets.edit().assign(rows1, 0);
          c.row_offsets.edit().back() = static_cast<std::int64_t>(counts.cell_samples);
          mesh.cells = std::move(c);
        }
      }
      study.supports.push_back(std::move(mesh));
    }
    // The cells' counts and bytes are decided before any of their vectors
    // is sized. The support then holds them at full length, read or not, so
    // every later limit counts them exactly once. The cell IDs are the cell
    // positions, generated like the site IDs. A changing mesh's were
    // counted and sized with its catalog.
    if (cells_ && !changing_mesh()) {
      const auto cells = static_cast<std::size_t>(cell_length(0));
      const auto refs = static_cast<std::size_t>(cell_length(2));
      try {
        check_cell_counts(cells, cells, cells + 1, refs, support_path(kLegacySupport));
        check_cell_bytes_with(study, cells, refs);
      } catch (const Error& e) {
        block("/mesh/cell", "the cells it maps to are refused: " + reason(e));
        return unchecked("the study exceeds the format's limits");
      }
      Cells c;
      c.ids.edit().resize(cells);
      std::iota(c.ids.edit().begin(), c.ids.edit().end(), std::int64_t(0));
      c.types.edit().resize(cells);
      c.offsets.edit().resize(cells + 1);
      c.node_ids.edit().resize(refs);
      study.supports.front().cells = std::move(c);
    }
    // Each carried mesh label's codes, like the cells, are counted and then
    // held at full length, once whatever the rows, before check_row_limits.
    // Its declaration is decided then with codes of 0, which any dictionary
    // and either width hold, before any code is read.
    if (mapped_mesh() && s_.mesh.labels.size() > kMaxMeshLabels) {
      block("/mesh", "more than " + std::to_string(kMaxMeshLabels) +
                         " mesh labels, the most gamut/2 holds");
      return unchecked("the study exceeds the format's limits");
    }
    // Only a label on a mapped mesh is ever eligible.
    for (const internal::MeshLabel& ml : s_.mesh.labels) {
      const FieldKind* kind = field_kind(ml.where);
      if (!kind || !eligible(label_object(*kind, ml.name))) continue;
      const std::string at = label_object(*kind, ml.name);
      MeshLabel label;
      label.name = ml.name;
      label.association = kind->association;
      label.support = kLegacySupport;
      label.dtype = ml.dtype;
      if (!ml.category.empty()) label.categories = s_.tables.at(ml.category);
      std::size_t codes = 0;
      try {
        codes = check_mesh_label_shape(study, label);
        check_bytes_with(study, Piece::Label, codes);
      } catch (const Error& e) {
        block(at, "the mesh label it maps to is refused: " + reason(e));
        return unchecked("the study exceeds the format's limits");
      }
      label.codes.edit().resize(codes);
      try {
        check_mesh_label(study, label);
        if (study.version == Version::V3_0 && !label.categories.empty()) {
          check_unmarked_labels(label.categories, mesh_label_path(label.name));
        }
      } catch (const Error& e) {
        if (!ml.category.empty()) {
          block("/categories/" + ml.category, "the label declaration cannot be carried: " + reason(e));
        }
        block(at, "its label declaration is not representable: " + reason(e));
        continue;
      }
      study.mesh_labels.push_back(std::move(label));
    }
    for (const internal::Result& r : s_.results) {
      const FieldKind* kind = field_kind(r.where);
      if (kind ? !carries(*kind) : r.where != "scalar") continue;
      Quantity q;
      q.name = r.name;
      q.units = r.units;
      if (kind) {
        q.association = kind->association;
        q.support = kLegacySupport;
        q.component.vector = r.vector;
        q.component.axis = r.axis;
      }
      q.values = QuantityValues::none(r.dtype);
      q.relation.of = r.relation.of;
      q.relation.statistic = r.relation.statistic;
      q.relation.q = r.relation.q;
      q.relation.method = r.relation.method;
      q.relation.with_respect_to = r.relation.with_respect_to;
      if (r.rounding && plan_.round_widths.count(q.name)) q.round_bits = r.rounding->bits;
      // gamut/1 had another place for a scalar that was set, and none for a
      // field: a field there can hold what was imposed on a boundary.
      q.result = kind == nullptr && study.version != Version::V3_0;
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
                         " columns, the most quantities gamut/2 holds");
      return unchecked("the study exceeds the format's limits");
    }
    try {
      check_row_limits(study, rows_);
    } catch (const Error& e) {
      block(item_path(e.path()), "the study it maps to is refused: " + reason(e));
      return unchecked("the study exceeds the format's limits");
    }
    const std::size_t n = static_cast<std::size_t>(rows_);
    const Selection all = Selection::all();
    bool keep = !any_blocked(plan_);
    const auto refuse = [&](const std::string& at, const Error& e) {
      block(at, "its values cannot be carried: " + reason(e));
      keep = false;
    };
    if (eligible("/row")) {
      try {
        study.rows.edit().resize(n);
        rd_.read("row", all, all, DType::Int64, study.rows.edit().data(), n * sizeof(std::int64_t));
        check_rows(study.rows);
      } catch (const Error& e) {
        refuse("/row", e);
      }
    }
    for (auto& label : study.labels) {
      const std::string at = "/" + label.name;
      if (!eligible(at)) continue;
      try {
        label.codes.edit().resize(n);
        rd_.read(label.name, all, all, DType::Int64, label.codes.edit().data(), n * sizeof(std::int64_t));
        check_row_label(label, n);
      } catch (const Error& e) {
        refuse(at, e);
      }
      if (!keep) label.codes = {};
    }
    // Fixed positions are stored in (node, axis) order.
    if (fixed_mesh() && eligible("/mesh/coordinates")) {
      Support& mesh = study.supports.front();
      try {
        mesh.points.edit().resize(mesh.site_ids.size() * mesh.dimensions);
        rd_.read("coordinates", all, all, DType::Float64, mesh.points.edit().data(),
                 mesh.points.size() * sizeof(double));
        check_numbers(mesh.points, "coordinate", support_path(mesh.name));
      } catch (const Error& e) {
        refuse("/mesh/coordinates", e);
      }
      if (!keep) mesh.points = {};
    }
    // A moving catalog, then its positions as stored. Per run row r has its
    // own instance, whose ID is the row's ID. Per group the selectors are
    // /mesh/row_instance exactly, and each instance's ID is the code of the
    // category that first takes it. The positions come from the dataset
    // itself, since the gamut/1 reader repeats grouped coordinates per row.
    if (moving_mesh()) {
      Support& mesh = study.supports.front();
      if (!grouped_mesh()) {
        std::copy(study.rows.begin(), study.rows.end(), mesh.instance_ids.edit().begin());
      } else if (carried(kRowInstance)) {
        const RowLabel* group = study.find_label(*mesh.group);
        try {
          if (n > 0) {
            rd_.file().read(kRowInstance, DType::Int64, {all}, mesh.selectors.edit().data(),
                            n * sizeof(std::int64_t));
          }
          number_instances(mesh, group && group->codes.size() == n ? &group->codes.held() : nullptr);
        } catch (const Error& e) {
          refuse(kRowInstance, e);
        }
      }
      if (eligible("/mesh/coordinates")) {
        try {
          mesh.points.edit().resize(mesh.instance_ids.size() * mesh.site_ids.size() * mesh.dimensions);
          if (!mesh.points.empty()) {
            rd_.file().read("/mesh/coordinates", DType::Float64, {all}, mesh.points.edit().data(),
                            mesh.points.size() * sizeof(double));
          }
          check_numbers(mesh.points, "coordinate", support_path(mesh.name));
        } catch (const Error& e) {
          refuse("/mesh/coordinates", e);
        }
        if (!keep) mesh.points = {};
      }
    }
    // A changing catalog as stored, from the datasets themselves, since the
    // gamut/1 reader takes one run of it at a time. Its instances are
    // numbered as a moving mesh's. Sites and cells are numbered from 0 in
    // each instance, so the stored local node numbers are the cells' site
    // IDs unchanged. Each row's start, the value dimension's length last,
    // is a row offset that check_support_rows holds to the one its
    // selector derives. The parts depend on one another, so each is decided
    // only once those before it hold, and a refusal names its own part.
    if (changing_mesh()) {
      Support& mesh = study.supports.front();
      std::vector<std::string> parts = {"/mesh/coordinates"};
      if (grouped_mesh()) parts.push_back(kRowInstance);
      for (const CatalogPart& p : kCatalogParts) {
        if (p.dimension && (!p.cells || cells_)) parts.push_back(p.path);
      }
      if (cells_) {
        for (const CellPart& p : kCellParts) parts.push_back(p.array);
      }
      const bool whole = std::all_of(parts.begin(), parts.end(),
                                     [&](const std::string& p) { return carried(p); });
      if (!whole) {
        keep = false;
        for (const std::string& p : parts) {
          if (carried(p)) {
            block(p, "its values were not checked: another part of the changing mesh is not "
                     "carried");
          }
        }
      } else {
        const std::string path = support_path(mesh.name);
        bool sound = true;   // every part decided so far holds
        const auto decide = [&](std::initializer_list<const char*> at,
                                const std::function<void()>& check) {
          if (sound) {
            try {
              check();
              return;
            } catch (const Error& e) {
              for (const char* p : at) refuse(p, e);
              sound = false;
              return;
            }
          }
          for (const char* p : at) {
            if (carried(p)) {
              block(p, "its values were not checked: another part of the changing mesh is "
                       "refused");
            }
          }
        };
        // The catalog and its rows are decided first, the cells after.
        std::optional<Cells> cells;
        cells.swap(mesh.cells);
        decide({"/mesh/coordinates"}, [&] {
          mesh.points.edit().resize(mesh.site_ids.size() * mesh.dimensions);
          read_whole("/mesh/coordinates", DType::Float64, mesh.points.edit().data(), mesh.points.size());
          check_numbers(mesh.points, "coordinate", path);
        });
        // Positional instance IDs until they are numbered below; the IDs
        // themselves are decided by number_instances and validation.
        decide({kInstanceNodes}, [&] {
          read_whole(kInstanceNodes, DType::Int64, mesh.geometry.edit().data(), mesh.geometry.size());
          std::iota(mesh.instance_ids.edit().begin(), mesh.instance_ids.edit().end(), std::int64_t(0));
          number_by_segment(mesh.geometry, mesh.site_ids.edit());
          check_support(mesh);
        });
        if (!grouped_mesh()) {
          std::copy(study.rows.begin(), study.rows.end(), mesh.instance_ids.edit().begin());
        } else {
          const RowLabel* group = study.find_label(*mesh.group);
          decide({kRowInstance}, [&] {
            read_whole(kRowInstance, DType::Int64, mesh.selectors.edit().data(), n);
            number_instances(mesh, group && group->codes.size() == n ? &group->codes.held() : nullptr);
          });
        }
        decide({kRowNodeStart}, [&] {
          read_whole(kRowNodeStart, DType::Int64, mesh.row_offsets.edit().data(), n);
          check_support_rows(mesh, n);
        });
        mesh.cells.swap(cells);
        if (cells_) {
          Cells& c = *mesh.cells;
          decide({kCellParts[0].array, kCellParts[1].array, kCellParts[2].array, kInstanceCells},
                 [&] {
                   read_whole(kCellParts[0].array, DType::UInt8, c.types.edit().data(), c.types.size());
                   read_whole(kCellParts[1].array, DType::Int64, c.offsets.edit().data(),
                              c.offsets.size());
                   read_whole(kCellParts[2].array, DType::Int64, c.node_ids.edit().data(),
                              c.node_ids.size());
                   read_whole(kInstanceCells, DType::Int64, c.instance_offsets.edit().data(),
                              c.instance_offsets.size());
                   number_by_segment(c.instance_offsets, c.ids.edit());
                   check_cells(mesh, c, path);
                 });
          const auto& g = c.instance_offsets;
          if (sound && std::adjacent_find(g.begin(), g.end()) != g.end()) {
            block(kInstanceCells, kInstanceWithoutCells);
            keep = false;
            sound = false;
          }
          decide({kRowCellStart}, [&] {
            read_whole(kRowCellStart, DType::Int64, c.row_offsets.edit().data(), n);
            check_support_rows(mesh, n);
          });
        }
      }
      if (!keep) mesh.points = {};
    }
    // Fill the cells already counted by check_row_limits. The field
    // declarations depend on this support retaining its cell dimension,
    // even when inspecting a source that cannot be carried.
    if (cells_ && !changing_mesh()) {
      Support& mesh = study.supports.front();
      const bool whole = std::all_of(std::begin(kCellParts), std::end(kCellParts),
                                     [&](const CellPart& p) { return eligible(p.array); });
      if (whole) {
        Cells& c = *mesh.cells;
        try {
          rd_.read("cells/types", all, all, DType::UInt8, c.types.edit().data(), c.types.size());
          rd_.read("cells/offsets", all, all, DType::Int64, c.offsets.edit().data(),
                   c.offsets.size() * sizeof(std::int64_t));
          rd_.read("cells/connectivity", all, all, DType::Int64, c.node_ids.edit().data(),
                   c.node_ids.size() * sizeof(std::int64_t));
          check_cells(mesh, c, support_path(mesh.name));
        } catch (const Error& e) {
          for (const CellPart& p : kCellParts) refuse(p.array, e);
        }
      } else {
        for (const CellPart& p : kCellParts) {
          if (eligible(p.array)) {
            block(p.array, "its values were not checked: another cell array is not carried");
          }
        }
      }
    }
    // The codes exactly, read as int64 whatever their stored width; on a
    // changing mesh every stored site's or cell's, in catalog order.
    for (MeshLabel& label : study.mesh_labels) {
      const FieldKind& kind = *field_kind(label.association);
      try {
        if (changing_mesh()) {
          read_whole(label_object(kind, label.name), DType::Int64, label.codes.edit().data(),
                     label.codes.size());
        } else {
          rd_.read(label_concept(kind, label.name), all, all, DType::Int64, label.codes.edit().data(),
                   label.codes.size() * sizeof(std::int64_t));
        }
        check_mesh_label(study, label);
      } catch (const Error& e) {
        refuse(label_object(kind, label.name), e);
      }
      if (!keep) label.codes = {};
    }
    // Check each value directly. A single W3 may denote a mixture of
    // NaNs and infinities. Only a floating result can be missing. A NaN
    // gives no cause: kUnspecified, never one inferred from a row status.
    // Anything else not finite, an infinity included, is refused (X8).
    std::set<std::string> masked;   // results holding a NaN
    for (Quantity& q : study.quantities) {
      const FieldKind* kind = field_kind(q.association);
      const std::string at = kind ? field_object(*kind, q.name) : "/" + q.name;
      if (!eligible(at)) continue;
      try {
        const auto count = static_cast<std::size_t>(shape_of(study, q, rows_).size.values());
        const auto type = q.values.dtype();
        const bool result = q.association != Association::Constant && q.role.empty();
        const std::string path = quantity_path(q.name);
        bool missing = false;
        q.values.visit([&](auto& values) {
          values.edit().resize(count);
          // A served result declares its type and shape. Asking the
          // original reader for observations would request a prediction.
          if (model_file_ && result && count == 0) return;
          // A changing mesh's field is packed as stored, its rows end to end.
          if (kind && changing_mesh()) {
            read_whole(field_object(*kind, q.name), type, values.edit().data(), count);
          } else {
            rd_.read(kind ? field_concept(*kind, q.name) : q.name, all, all, type, values.edit().data(),
                     count * dtype_size(type));
          }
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
      block(item_path(e.path()), "the study it maps to is refused: " + reason(e));
      return;
    }
    for (Quantity& q : study.quantities) {
      if (!masked.count(q.name)) continue;
      q.values.visit([&](const auto& values) {
        std::vector<std::uint8_t>& codes = q.reasons.edit();
        codes.assign(values.size(), kPresent);
        for (std::size_t i = 0; i < values.size(); ++i) {
          if (is_nan(values[i])) codes[i] = kUnspecified;
        }
      });
    }
    try {
      if (model_file_) {
        plan_.projection = contract(std::move(study));
      } else {
        validate(study);
        // At revision 1 like a contract's layout, completed by the
        // caller's file_id.
        study.metadata.revision = 1;
        plan_.projection = std::move(study);
      }
    } catch (const Error& e) {
      block(item_path(e.path()), std::string(model_file_ ? "the model contract" : "the study") +
                                     " it maps to is refused: " + reason(e));
    }
  }

 private:
  // Why the file's mesh cannot become a support, or empty when it can: a
  // shared mesh with stored coordinates computed by no model, at least one
  // node, either no cell objects at all or all six of them with at least one
  // cell, and the support's name free. Fixed coordinates become a fixed
  // support; coordinates per run or per group a moving one. Per group the
  // support links the group label, so that label must be carried, with its
  // own table. The stored type is decided at /mesh/coordinates.
  //
  // A changing mesh becomes a changing support when the gamut/1 writer can
  // write it again: with every catalog object it always writes, all of its
  // cell objects or none, per run one instance per row, and cells in an
  // empty catalog only beside a cell field or label, which alone declare
  // them there. It may hold no node, with no instance.
  //
  // In a model, the stored mesh can locate results. Computed coordinates
  // are refused here and coordinate inputs at the operation (section 7.4).
  std::string mesh_problem() const {
    const internal::Mesh& m = s_.mesh;
    const File& f = rd_.file();
    const bool changing = m.kind == "changing";
    if (m.kind != "shared" && !changing) return "neither a shared nor a changing mesh";
    const std::string group = m.per_group();
    if (m.per != "fixed" && m.per != "run" && group.empty()) {
      return "coordinates that change other than per run or per group";
    }
    if (!group.empty()) {
      const internal::Label* l = s_.label(group);
      if (l == nullptr || l->role != kGroupRole) {
        return "coordinates per group of something other than a group label";
      }
      if (!label_table(group)) {
        return "coordinates per group of a label without its own same-named category table, "
               "which the support's group link needs";
      }
    }
    std::size_t parts = 0, all = 2 * std::size(kCellParts);
    for (const CellPart& p : kCellParts) {
      parts += std::size_t(f.exists(p.array)) + std::size_t(f.exists(p.dimension));
    }
    if (changing) {
      for (const CatalogPart& p : kCatalogParts) {
        if (p.cells) {
          parts += std::size_t(f.exists(p.path));
          ++all;
        } else if (!f.exists(p.path)) {
          return std::string("a changing mesh without ") + (p.path + 1) +
                 ", which the gamut/1 writer always writes";
        }
      }
    }
    if (parts != 0 && parts != all) {
      return std::string("a partial cell declaration; cell types, offsets and connectivity are "
                         "mapped only together with their three dimensions") +
             (changing ? ", the instances' and rows' starts in the cells and their value dimension"
                       : "");
    }
    if (parts != 0 && !changing && m.n_cells < 1) {
      return "cell arrays without cells, which neither gamut/2 nor the gamut/1 writer holds";
    }
    const FieldKind& cell = *field_kind(Association::Cell);
    if (parts != 0 && changing && m.n_instances == 0 && !holds_fields(cell) &&
        !holds_labels(cell)) {
      return "cells of an empty catalog without a cell field or label, which alone make the "
             "gamut/1 writer declare them";
    }
    if (changing && m.per == "run" && m.n_instances != s_.rows) {
      return "a changing mesh per run whose instances are not one per row, as the gamut/1 "
             "writer stores them";
    }
    if (!m.coordinate_model.empty() || !m.coordinate_output.empty()) {
      return "coordinates a model computes, which this tool does not convert; a contract written "
             "anew can give them as position fields";
    }
    if (model_file_ && !holds_fields(*field_kind(Association::Node)) && !holds_fields(cell)) {
      return "a mesh that locates no field result in this model";
    }
    if (model_file_ && !m.labels.empty()) {
      return "the model has mesh labels, which a contract cannot store";
    }
    if (!changing && m.n_nodes < 1) {
      return "a mesh without nodes, which the gamut/1 writer cannot restore";
    }
    if (m.axes < 1 || static_cast<std::size_t>(m.axes) > kMaxDimensions) {
      return "coordinates of a width gamut/2 does not hold";
    }
    if (s_.name_taken(kLegacySupport)) {
      return std::string("the study already uses the name ") + kLegacySupport +
             ", which its support would take";
    }
    return {};
  }

  // The mesh becomes a support; a shared mesh with fixed coordinates a fixed
  // one, with coordinates per run or per group a moving one, and a changing
  // mesh a changing one. Rows select the instances of the last two, per
  // group by the group label.
  bool mapped_mesh() const { return mesh_problem_.empty(); }
  bool changing_mesh() const { return mapped_mesh() && s_.mesh.kind == "changing"; }
  bool fixed_mesh() const { return mapped_mesh() && !changing_mesh() && s_.mesh.per == "fixed"; }
  bool moving_mesh() const { return mapped_mesh() && !changing_mesh() && s_.mesh.per != "fixed"; }
  bool grouped_mesh() const {
    return (moving_mesh() || changing_mesh()) && !s_.mesh.per_group().empty();
  }

  // The stored instances of a moving or changing mesh: per run one per row,
  // per group the length of a moving mesh's instance dimension, and on a
  // changing mesh one less than its instance starts.
  std::uint64_t instances() const {
    return moving_mesh() && !grouped_mesh() ? rows_
                                            : static_cast<std::uint64_t>(s_.mesh.n_instances);
  }

  // The length of the one-dimensional dataset at `path`, or 0 when it is
  // not one: a changing mesh's value dimension, which no other object states.
  std::uint64_t length_of(const std::string& path) const {
    const internal::DsetInfo info = rd_.file().dataset_shape(path);
    return info.is_dataset && info.shape.size() == 1 ? static_cast<std::uint64_t>(info.shape[0])
                                                     : 0;
  }

  // A changing mesh's counts as its dimensions state them, before any
  // value is read: its instances, nodes, rows and the node values they
  // select, its width, and with cells their count, node references and the
  // cell values its rows select.
  ChangingCounts catalog_counts() const {
    return {instances(),
            static_cast<std::uint64_t>(s_.mesh.n_nodes),
            rows_,
            length_of("/mesh/node_value"),
            static_cast<std::size_t>(s_.mesh.axes),
            cells_,
            cells_ ? cell_length(0) : 0,
            cells_ ? cell_length(2) : 0,
            cells_ ? length_of("/mesh/cell_value") : 0};
  }

  // Reads the whole dataset at `path`, `count` entries, as stored; nothing
  // for none. What the gamut/1 reader, taking one run of a changing mesh at
  // a time, cannot select.
  template <class T>
  void read_whole(const std::string& path, DType type, T* out, std::size_t count) const {
    if (count > 0) rd_.file().read(path, type, {Selection::all()}, out, count * sizeof(T));
  }

  // What the mapped mesh becomes, for its inventory item.
  std::string mesh_text() const {
    if (fixed_mesh()) {
      return cells_ ? "a shared mesh with fixed coordinates and cells; the fixed support mesh, "
                      "its site IDs the node positions and its cell IDs the cell positions, both "
                      "from 0"
                    : "a shared point cloud with fixed coordinates; the fixed support mesh, its "
                      "site IDs the node positions from 0";
    }
    const bool changing = changing_mesh();
    std::string text = changing ? "a changing mesh stored " : "a shared mesh whose coordinates change ";
    text += grouped_mesh() ? "per group; " : "per run; ";
    text += changing ? "the changing support mesh" : "the moving support mesh";
    text += ", its site IDs the node positions";
    text += cells_ ? " and its cell IDs the cell positions, both from 0" : " from 0";
    if (changing) text += " in each instance";
    text += grouped_mesh() ? "; one catalog instance per stored instance, in stored order, its "
                             "ID the code of the category that first takes it"
                           : "; one catalog instance per row, in row order, its ID the row ID";
    return text;
  }

  // Why the coordinates of a moving or changing mesh are not laid out at the
  // lengths the file states, or empty: [row, node, axis] per run and
  // [instance, node, axis] per group on a moving mesh, [node, axis] with its
  // instances end to end on a changing one; every axis after the first
  // fixed, and each attached to its own dimension alone, by object
  // identity. An equal length never stands in for the declared dimension.
  std::string coordinate_layout() const {
    const File& f = rd_.file();
    const internal::DsetInfo info = f.dataset_info("/mesh/coordinates");
    std::vector<std::string> dims = {"/mesh/node", "/mesh/axis"};
    std::vector<hsize_t> shape = {static_cast<hsize_t>(s_.mesh.n_nodes),
                                  static_cast<hsize_t>(s_.mesh.axes)};
    if (moving_mesh()) {
      dims.insert(dims.begin(), grouped_mesh() ? kInstanceScale : "/row");
      shape.insert(shape.begin(), static_cast<hsize_t>(instances()));
    }
    std::vector<std::vector<std::string>> names, keys;
    std::string bracket, prose;
    bool keyed = true;
    for (std::size_t i = 0; i < dims.size(); ++i) {
      const std::string name = dims[i].substr(dims[i].rfind('/') + 1);
      names.push_back({name});
      keys.push_back({f.object_key(dims[i])});
      keyed = keyed && !keys.back()[0].empty();
      bracket += (i == 0 ? "" : ", ") + name;
      prose += (i == 0 ? "" : i + 1 == dims.size() ? " and " : ", ") + name;
    }
    bool fixed_tail = info.maxshape.size() == shape.size();
    for (std::size_t i = 1; fixed_tail && i < shape.size(); ++i) {
      fixed_tail = info.maxshape[i] == shape[i];
    }
    if (info.shape != shape || !fixed_tail) {
      return "a shape or layout other than [" + bracket + "] as the file states";
    }
    if (!keyed || info.scales != names || info.scale_keys != keys) {
      return "not attached to the " + prose + " dimensions alone";
    }
    return {};
  }

  // Why the dataset at `path` (each row's instance, or a changing mesh's
  // row starts) is not one value per row on the row dimension alone, by
  // object identity; or empty.
  std::string row_layout(const std::string& path) const {
    const File& f = rd_.file();
    const internal::DsetInfo info = f.dataset_info(path);
    if (info.shape != std::vector<hsize_t>{static_cast<hsize_t>(rows_)} ||
        info.maxshape.size() != 1) {
      return "a shape or layout other than [row] as the file states";
    }
    const std::string row = f.object_key("/row");
    if (row.empty() || info.scales != std::vector<std::vector<std::string>>{{"row"}} ||
        info.scale_keys != std::vector<std::vector<std::string>>{{row}}) {
      return "not attached to the row dimension alone";
    }
    return {};
  }

  // Numbers a grouped catalog as gamut/1 does (its SPEC.md 4.2): each
  // selector names a stored instance, and one not yet taken is the next by
  // first appearance (X13), so the writer numbers it the same again. Its ID
  // is the code of the row first taking it, when `codes` are known; whether
  // every other row agrees is check_links' to decide. An instance no row
  // takes has no code to be its ID (X13).
  static void number_instances(Support& mesh, const std::vector<std::int64_t>* codes) {
    const std::string path = support_path(mesh.name);
    const std::uint64_t stored = mesh.instance_ids.size();
    std::uint64_t next = 0;
    for (std::size_t r = 0; r < mesh.selectors.size(); ++r) {
      const std::int64_t k = mesh.selectors[r];
      if (k < 0 || static_cast<std::uint64_t>(k) > next || static_cast<std::uint64_t>(k) >= stored) {
        throw Error("X13",
                    path + ": row position " + std::to_string(r) + " takes stored instance " +
                        std::to_string(k) + "; it is one already taken or the next of " +
                        std::to_string(stored) + " by first appearance",
                    path);
      }
      if (static_cast<std::uint64_t>(k) < next) continue;
      if (codes != nullptr) mesh.instance_ids.edit()[next] = (*codes)[r];
      ++next;
    }
    if (next != stored) {
      throw Error("X13",
                  path + ": " + std::to_string(stored - next) +
                      " stored instances no row takes, which have no group code for an ID",
                  path);
    }
  }

  // The cell array or dimension at `n`, an object of a mapped mesh with
  // cells reached by one link; otherwise null.
  const CellPart* cell_part(const Node& n) const {
    if (!cells_ || !n.dataset || n.links != 1) return nullptr;
    for (const CellPart& p : kCellParts) {
      if (n.path == p.array || n.path == p.dimension) return &p;
    }
    return nullptr;
  }

  // The entries of kCellParts[k]'s array and dimension, as the mesh states
  // them: the cells, one more, and the node IDs the connectivity lists.
  std::uint64_t cell_length(std::size_t k) const {
    const auto cells = static_cast<std::uint64_t>(s_.mesh.n_cells);
    return k == 0 ? cells : k == 1 ? cells + 1 : static_cast<std::uint64_t>(s_.mesh.n_conn);
  }

  // The changing-mesh object at `n`, reached by one link, those of the cells
  // only on a mesh with cells; otherwise null.
  const CatalogPart* catalog_part(const Node& n) const {
    if (!changing_mesh() || !n.dataset || n.links != 1) return nullptr;
    for (const CatalogPart& p : kCatalogParts) {
      if (n.path == p.path && (!p.cells || cells_)) return &p;
    }
    return nullptr;
  }

  // A changing mesh's starts, int64 on their own dimension alone: an
  // instance's, one more than the instances, kept exactly; a row's, one per
  // row, mapped to the row offsets.
  Verdict catalog_array(const CatalogPart& p) const {
    const bool rows = std::strcmp(p.dimension, "/row") == 0;
    std::string why = rows ? row_layout(p.path) : one_axis(p.path, instances() + 1, p.dimension);
    if (why.empty()) why = storage_problem(rd_.file(), p.path, H5T_STD_I64LE, rows && rows_ == 0);
    return why.empty() ? Verdict{rows ? kMapped : kPreserved, p.holds} : Verdict{kBlocked, why};
  }

  // Why the dataset at `path` is not one axis of `length` attached to the
  // mesh dimension `dimension` alone, by object identity; or empty. The axis
  // is fixed, but grows on a changing mesh, as the gamut/1 writer makes every
  // dataset of one.
  std::string one_axis(const std::string& path, std::uint64_t length,
                       const char* dimension) const {
    const File& f = rd_.file();
    const internal::DsetInfo info = f.dataset_info(path);
    if (info.shape != std::vector<hsize_t>{static_cast<hsize_t>(length)} ||
        info.maxshape.size() != 1 || (!changing_mesh() && info.maxshape != info.shape)) {
      return "a length or layout other than the mesh states";
    }
    const std::string dim = std::string(dimension).substr(std::strlen("/mesh/"));
    if (info.scales != std::vector<std::vector<std::string>>{{dim}} ||
        info.scale_keys != std::vector<std::vector<std::string>>{{f.object_key(dimension)}}) {
      return "not attached to its own dimension alone";
    }
    return {};
  }

  // A cell array kept exactly: one axis of the length the mesh states, on
  // its own dimension alone, stored in the format's type. An empty changing
  // catalog may hold no cell.
  Verdict cell_array(const CellPart& p, std::size_t k) const {
    std::string why = one_axis(p.array, cell_length(k), p.dimension);
    const hid_t type = k == 0 ? H5T_STD_U8LE : H5T_STD_I64LE;
    if (why.empty()) why = storage_problem(rd_.file(), p.array, type, cell_length(k) == 0);
    const char* holds = changing_mesh() && k == 2 ? kLocalConnectivity : p.holds;
    return why.empty() ? Verdict{kPreserved, holds} : Verdict{kBlocked, why};
  }

  // Whether fields of kind `k` are carried: node fields on a mapped mesh,
  // cell fields only on one with cells.
  bool carries(const FieldKind& k) const {
    return k.association == Association::Cell ? cells_ : mapped_mesh();
  }

  // The field or mesh label at `n`, a dataset directly inside a carried
  // group (`group`: FieldKind::group or FieldKind::labels), reached by one
  // link; otherwise no kind.
  Field member_of(const Node& n, const char* FieldKind::*group) const {
    if (!n.dataset || n.links != 1) return {};
    for (const FieldKind& k : kFieldKinds) {
      const std::string prefix = std::string(k.*group) + "/";
      if (!carries(k) || n.path.compare(0, prefix.size(), prefix) != 0) continue;
      const std::string name = n.path.substr(prefix.size());
      if (!name.empty() && name.find('/') == std::string::npos) return {&k, name};
      return {};
    }
    return {};
  }

  Field field_of(const Node& n) const { return member_of(n, &FieldKind::group); }
  Field label_of(const Node& n) const { return member_of(n, &FieldKind::labels); }

  // The carried group at `n`, reached by one link; otherwise null.
  const FieldKind* group_of(const Node& n, const char* FieldKind::*group) const {
    if (!n.group || n.links != 1) return nullptr;
    for (const FieldKind& k : kFieldKinds) {
      if (carries(k) && n.path == k.*group) return &k;
    }
    return nullptr;
  }

  const FieldKind* field_group(const Node& n) const { return group_of(n, &FieldKind::group); }
  const FieldKind* label_group(const Node& n) const { return group_of(n, &FieldKind::labels); }

  bool holds_fields(const FieldKind& k) const {
    return std::any_of(s_.results.begin(), s_.results.end(),
                       [&](const internal::Result& r) { return r.where == k.where; });
  }

  bool holds_labels(const FieldKind& k) const {
    return std::any_of(s_.mesh.labels.begin(), s_.mesh.labels.end(),
                       [&](const internal::MeshLabel& m) { return m.where == k.where; });
  }

  // The source's mesh label `name`, or null.
  const internal::MeshLabel* mesh_label(const std::string& name) const {
    for (const auto& m : s_.mesh.labels) {
      if (m.name == name) return &m;
    }
    return nullptr;
  }

  // Why the mesh label `name` at location `k` cannot be restored exactly,
  // or empty: a name both writers accept, its same-named dictionary when it
  // has a `category` attribute, one axis on its own mesh dimension (as
  // one_axis decides it) and a stored type of exactly its width. Its codes
  // are decided later.
  std::string mesh_label_problem(const FieldKind& k, const std::string& name,
                                 bool category) const {
    const internal::MeshLabel* m = mesh_label(name);
    if (m == nullptr || m->where != k.where) return "a mesh label the source schema does not list";
    if (!accepted([&] { check_name(name, mesh_label_path(name)); })) {
      return "the label name is outside the format's rules";
    }
    // A nested label can be valid in the source even though the legacy
    // writer reserves its name for a root object.
    if (internal::reserved_root_name(name)) {
      return "the gamut/1 writer reserves this name and cannot restore the label";
    }
    if (category && !mesh_table(name)) {
      return "the label needs its own same-named, nonempty category table, as the gamut/1 "
             "writer gives it";
    }
    const auto length = k.association == Association::Cell
                            ? cell_length(0)
                            : static_cast<std::uint64_t>(s_.mesh.n_nodes);
    const std::string path = label_object(k, name);
    const std::string why = one_axis(path, length, k.scale);
    if (!why.empty()) return why;
    return storage_problem(rd_.file(), path,
                           m->dtype == DType::Int64 ? H5T_STD_I64LE : H5T_STD_I32LE, length == 0);
  }

  // A field kept exactly: [row, node] or [row, cell] at the lengths the
  // file states, its mesh axis fixed, each axis attached to its own
  // dimension alone, by object identity. The scale decides which mesh
  // dimension a field lies on, never a length: four triangles on four
  // nodes give a node field and a cell field the same shape. On a changing
  // mesh, one axis on its value dimension alone, whose length the rows'
  // starts decide.
  std::string field_layout(const FieldKind& k, const std::string& path) const {
    if (changing_mesh()) return one_axis(path, length_of(k.values), k.values);
    const File& f = rd_.file();
    const internal::DsetInfo info = f.dataset_info(path);
    const auto extent = static_cast<hsize_t>(
        k.association == Association::Cell ? cell_length(0)
                                           : static_cast<std::uint64_t>(s_.mesh.n_nodes));
    if (info.shape != std::vector<hsize_t>{static_cast<hsize_t>(rows_), extent} ||
        info.maxshape.size() != 2 || info.maxshape[1] != extent) {
      return std::string("a shape or layout other than [row, ") + k.where + "] as the file states";
    }
    const std::string row = f.object_key("/row"), mesh = f.object_key(k.scale);
    if (row.empty() || mesh.empty() ||
        info.scales != std::vector<std::vector<std::string>>{{"row"}, {k.where}} ||
        info.scale_keys != std::vector<std::vector<std::string>>{{row}, {mesh}}) {
      return std::string("not attached to the row and ") + k.where + " dimensions alone";
    }
    return {};
  }

  // The legacy reader collapses empty strings and absent attributes.
  // The writer would then drop the declaration. Check presence here and
  // leave direction, name and group consistency to the study validator.
  static std::string component_problem(const Node& n, const internal::Result& r, bool field) {
    const auto has = [&](const char* a) {
      return std::find(n.attrs.begin(), n.attrs.end(), a) != n.attrs.end();
    };
    if (!has("vector") && !has("axis")) return {};
    if (!field) return "only node and cell fields can be vector components";
    if (r.vector.empty() || r.axis.empty()) {
      return "a vector component needs both a vector name and an axis";
    }
    return {};
  }

  // The HDF5 path of a gamut/2 refusal's path.
  std::string item_path(const std::string& path) const {
    if (path.compare(0, 6, "label/") == 0) return "/" + path.substr(6);
    const std::string mesh_labels = "mesh_label/";
    if (path.compare(0, mesh_labels.size(), mesh_labels) == 0) {
      const internal::MeshLabel* m = mesh_label(path.substr(mesh_labels.size()));
      const FieldKind* k = m ? field_kind(m->where) : nullptr;
      return k ? label_object(*k, m->name) : "/mesh";
    }
    // A changing support spans the whole mesh group; the others' catalogs or
    // points are its coordinates.
    if (path == support_path(kLegacySupport)) {
      return changing_mesh() ? "/mesh" : "/mesh/coordinates";
    }
    const std::string quantity = "quantity/";
    if (path.compare(0, quantity.size(), quantity) == 0) {
      const std::string name = path.substr(quantity.size());
      for (const FieldKind& k : kFieldKinds) {
        if (carries(k) && s_.result(field_concept(k, name))) return field_object(k, name);
      }
      return "/" + name;
    }
    // A contract's operation is the model of its name.
    const std::string operation = "operation/";
    if (path.compare(0, operation.size(), operation) == 0) {
      const std::string rest = path.substr(operation.size());
      return std::string(kModels) + "/" + rest.substr(0, rest.find('/'));
    }
    if (path == "operation") return kModels;
    return path == "row" ? "/row" : "/";
  }

  // The version 1 writer gives a label and its dictionary the same name.
  // Refuse a different association rather than reproducing just its codes.
  bool label_table(const std::string& name) const {
    const auto* label = s_.label(name);
    return label && label->category == name && s_.tables.count(name) != 0;
  }

  // The same for a mesh label on a mapped mesh. The writer writes no empty
  // table for one: an empty dictionary is read back as none.
  bool mesh_table(const std::string& name) const {
    const internal::MeshLabel* m = mesh_label(name);
    const FieldKind* k = m ? field_kind(m->where) : nullptr;
    if (!k || !carries(*k) || m->category != name) return false;
    const auto table = s_.tables.find(name);
    return table != s_.tables.end() && !table->second.empty();
  }

  bool carried_table(const std::string& name) const {
    return label_table(name) || mesh_table(name);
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
  // `length`, when given, is the one length the restored dimension has.
  Verdict dimension(const std::string& path, const char* detail, bool growable = false,
                    std::optional<std::uint64_t> length = std::nullopt) const {
    const File& file = rd_.file();
    const internal::DsetInfo info = file.dataset_info(path);
    const auto conflict = dimension_conflict(file, path, info, growable);
    if (!conflict.empty()) return {kBlocked, conflict};
    if (length && info.shape[0] != *length) return {kBlocked, "a length other than the mesh states"};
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

  Verdict rounding(const internal::Result& r) {
    // The core checks the scalar dataspace and exact integer type before
    // recording a width. Only the original needs that width on restore.
    if (!r.rounding || !r.rounding->dtype) {
      return {kBlocked, "requires a signed little-endian int32 or int64 scalar"};
    }
    if (!internal::valid_round_bits(r.dtype, r.rounding->bits)) {
      return {kBlocked, "the count must be 1 to 22 on float32 or 1 to 51 on float64"};
    }
    plan_.round_widths.emplace(r.name, *r.rounding->dtype);
    return {kMapped, "the same fraction count in gamut_round_bits, with the original width "
                     "retained for restoration"};
  }

  // A per-key verdict keeps the inspection useful even when some other
  // entry blocks the transfer. Keep at most the format's budget of values.
  Verdict public_notes(const Node& n, std::map<std::string, Verdict>& verdicts) {
    if (n.attrs.empty()) {
      return {kBlocked, "an empty notes group, which the gamut/1 writer cannot restore"};
    }
    Id group(H5Oopen(rd_.file().get(), n.path.c_str(), H5P_DEFAULT));
    if (!group.valid() || n.attrs.size() > kMaxKeyedNotes) {
      const std::string why = !group.valid() ? "the notes group cannot be opened"
                                              : "too many public notes for gamut/2";
      for (const auto& key : n.attrs) verdicts[key] = {kBlocked, why};
      return {kBlocked, why};
    }
    std::size_t bytes = 0;
    for (const auto& key : n.attrs) {
      NoteValue value;
      std::string why = stored_note(group.get(), key, value);
      if (why.empty()) {
        try {
          check_keyed_notes({{key, value}});
          count_note_bytes(bytes, key, value);
          keyed_notes_.emplace(key, std::move(value));
        } catch (const Error& e) {
          why = "gamut/2 refuses this note: " + reason(e);
        }
      }
      verdicts[key] = why.empty() ? Verdict{kPreserved, "the note's key, type and value"}
                                  : Verdict{kBlocked, why};
    }
    return {kMapped, "public notes on the study"};
  }

  // The contract of a model file every item of which is carried: `layout`,
  // the study of no rows, at revision 1, and the operation of each model's
  // ID with the type, repr, inputs and numbers checked at its group and the
  // results naming it as outputs. Validated with the original file_id in
  // place of the one the caller gives it, then left without one.
  Contract contract(Study layout) {
    Contract c;
    c.layout = std::move(layout);
    for (const internal::Model& m : s_.models) {
      const auto numbers = numbers_.find(m.id);
      if (numbers == numbers_.end()) {
        throw Error("M6", "the numbers of the model were not read", "operation/" + m.id);
      }
      Operation op;
      op.type = m.type;
      if (!m.repr.empty()) op.repr = m.repr;   // a stored empty repr is blocked
      op.inputs = m.inputs;
      for (const internal::Result& r : s_.results) {
        if (r.model == m.id) op.outputs.emplace(r.name, r.output);
      }
      op.numbers = std::move(numbers->second);
      c.operations.emplace(m.id, std::move(op));
    }
    c.layout.metadata.revision = 1;
    c.layout.metadata.file_id = s_.file_id;
    validate_contract(c);
    c.layout.metadata.file_id.reset();
    return c;
  }

  // A model becomes the operation of its ID: its numbers are read now, by
  // read_operation_data with every model's data counted together, and
  // kept for the contract. `type`, `inputs` and `repr` are decided apart
  // (model_attribute); any other attribute is one of its numbers.
  Verdict model_group(const Node& n, std::map<std::string, Verdict>& verdicts) {
    const std::string id = n.path.substr(n.top.size() + 1);
    decided_.insert(n.path);
    const auto m = std::find_if(s_.models.begin(), s_.models.end(),
                                [&](const internal::Model& x) { return x.id == id; });
    const internal::Model* model = m == s_.models.end() ? nullptr : &*m;
    std::string why;
    if (model == nullptr) {
      why = "a model group the source schema does not list";
    } else if (!accepted([&] { check_name(id, "operation/" + id); })) {
      why = "the model ID is outside the format's rules for an operation name";
    } else {
      try {
        numbers_.emplace(id, read_operation_data(rd_.file(), n.path, model_data_, true));
      } catch (const Error& e) {
        why = "its numbers cannot be carried: " + reason(e);
      }
    }
    if (!why.empty()) refused_models_.emplace(id, why);
    for (const std::string& a : n.attrs) {
      if (a == "type" || a == "inputs" || a == "repr") {
        verdicts[a] = model_attribute(n.path, a, model);
      } else {
        verdicts[a] = why.empty() ? Verdict{kPreserved, kModelNumber} : Verdict{kBlocked, kModelRefused};
      }
    }
    if (!why.empty()) return {kBlocked, why};
    return {kPreserved, "a model: the operation of the same ID, its numbers exactly as the codec "
                        "reads them"};
  }

  // The model's own attribute `a` as the gamut/1 writer stores it, and what
  // the reader took from it: the type an operation's type may be; the
  // inputs joined by single spaces, each a parameter, an array or a
  // categorical label, none twice; a repr of 1 to kMaxReprBytes bytes.
  Verdict model_attribute(const std::string& path, const std::string& a,
                          const internal::Model* m) const {
    std::string text;
    const std::string why = stored_text(rd_.file(), path, a, text);
    if (!why.empty()) return {kBlocked, why};
    if (m == nullptr) return {kBlocked, "on a model the source schema does not list"};
    const std::string& read = a == "type" ? m->type : a == "repr" ? m->repr : text;
    if (text != read) return {kBlocked, "text the gamut/1 reader does not take as stored"};
    if (a == "type") {
      if (!accepted([&] { check_operator(text, "M2", path); })) {
        return {kBlocked, "a type outside the format's rules: 1 to " +
                              std::to_string(kMaxOperatorBytes) + " bytes of UTF-8 without NUL"};
      }
      return {kPreserved, "the operation's type, exactly; never resolved or run"};
    }
    if (a == "repr") {
      if (text.empty()) {
        return {kBlocked, "an empty repr, which the gamut/1 reader takes as none and gamut/2 "
                          "refuses"};
      }
      if (text.size() > kMaxReprBytes) {
        return {kBlocked, "a repr longer than the " + std::to_string(kMaxReprBytes) +
                              " bytes gamut/2 holds"};
      }
      return {kPreserved, "the operation's description, exactly"};
    }
    std::string joined;
    for (const std::string& in : m->inputs) joined += (joined.empty() ? "" : " ") + in;
    if (text != joined) {
      return {kBlocked, "input names not separated by single spaces, as the gamut/1 writer "
                        "writes them"};
    }
    if (m->inputs.size() > kMaxPorts) {
      return {kBlocked, "more than " + std::to_string(kMaxPorts) +
                            " inputs, the most an operation takes"};
    }
    std::set<std::string> seen;
    for (const std::string& in : m->inputs) {
      if (!seen.insert(in).second) return {kBlocked, "names one input twice"};
      if (in == "coordinates") {
        return {kBlocked, "takes mesh coordinates as an input, which migration does not map"};
      }
      const internal::Label* l = s_.label(in);
      if (l != nullptr && l->role != kCategoricalRole) {
        return {kBlocked, "takes a label whose role is not categorical; a model contract's labels "
                          "are categorical inputs"};
      }
      if (l == nullptr && !s_.parameter(in) && !s_.array(in)) {
        return {kBlocked, "names an input the file does not declare"};
      }
    }
    return {kPreserved, "the operation's inputs, in the order the model takes them"};
  }

  // A result's `model` or `output` as the gamut/1 writer stores it:
  // the operation that gives the result, or the operation's key for it.
  Verdict served(const std::string& path, const std::string& a, const internal::Result& r) const {
    std::string text;
    std::string why = stored_text(rd_.file(), path, a, text);
    if (why.empty() && text != (a == "model" ? r.model : r.output)) {
      why = "text the gamut/1 reader does not take as stored";
    }
    if (!why.empty()) return {kBlocked, why};
    return a == "model" ? Verdict{kPreserved, "the model giving this result: the operation of the "
                                              "same ID"}
                        : Verdict{kPreserved, "the model's key for this result: the operation's "
                                              "output key, exactly"};
  }

  // The ID of the decided model holding the object at `path`, strictly
  // below /models/<id>; empty for any other path.
  std::string holder(const std::string& path) const {
    const std::string prefix = std::string(kModels) + "/";
    if (!model_file_ || path.compare(0, prefix.size(), prefix) != 0) return {};
    const auto slash = path.find('/', prefix.size());
    if (slash == std::string::npos) return {};
    const std::string id = path.substr(prefix.size(), slash - prefix.size());
    return numbers_.count(id) || refused_models_.count(id) ? id : std::string();
  }

  // A writer regenerates this optional CF list. It cannot restore a
  // producer's different set of references.
  Verdict coordinates(const std::string& path) const {
    const std::string expected = s_.cf_coordinates();
    for (const auto& a : rd_.file().attributes(path)) {
      if (a.name != "coordinates") continue;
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

  // Whether the object at `path` is listed and not blocked.
  bool carried(const std::string& path) const {
    const auto pos = objects_.find(path);
    return pos != objects_.end() && plan_.items[pos->second].status != kBlocked;
  }

  void unchecked(const std::string& why) {
    for (const std::string& path : values_) {
      // Each row's instance and start is mapped, not preserved, but still
      // has values.
      if (carried(path)) block(path, "its values were not checked: " + why);
    }
  }

  static std::function<Verdict(const std::string&)> machinery(std::set<std::string> names) {
    return [names](const std::string& a) {
      return names.count(a) ? Verdict{kMapped, kMachineryText}
                            : Verdict{kBlocked, other_attribute(a)};
    };
  }

  Verdict root_attribute(const std::string& a) const {
    if (a == "generalisation_group" && model_file_) {
      return {kBlocked, "a generalisation group, which a model contract does not name: which rows "
                        "trained a model is not its claim"};
    }
    if (a == "generalisation_group" && !s_.generalisation_group.empty()) {
      return {kPreserved, "the group label for holding out whole groups"};
    }
    if (a == "format") return {kMapped, "gamut/1; gamut/2 declares gamut/2"};
    if (a == "kind") {
      return s_.kind == "data" ? Verdict{kMapped, "a data file; a gamut/2 study has no content "
                                                  "attribute"}
                               : Verdict{kMapped, "a model file; a model contract: a layout of no "
                                                  "rows and an operation per model"};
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
                 : Verdict{kBlocked, "longer than a gamut/2 marking holds"};
    }
    return {kBlocked, other_attribute(a)};
  }

  // Why an object outside the mapping is not carried.
  std::string unsupported(const Node& n, const std::string& name) const {
    if (n.path != n.top) {
      if (n.top == "/categories") {
        return "a dictionary carried only as the same-named table of the one label using it";
      }
      if (n.top == "/mesh" && mapped_mesh()) {
        if (!cells_ && within(n.path, "/mesh/cell_fields")) {
          return "cell fields on a mesh without cells, which neither writer holds";
        }
        if (!cells_ && within(n.path, "/mesh/cell_labels")) {
          return "cell labels on a mesh without cells, which neither writer holds";
        }
        if (n.links > 1) return "reached by more than one hard link; an aliased object is not carried";
        if (moving_mesh()) {
          return cells_ ? "not part of a moving mesh gamut/2 carries"
                        : "not part of a moving point cloud gamut/2 carries";
        }
        if (changing_mesh()) {
          return cells_ ? "not part of a changing mesh gamut/2 carries"
                        : "not part of a changing point cloud gamut/2 carries";
        }
        return cells_ ? "not part of a fixed mesh gamut/2 carries"
                      : "not part of a point cloud gamut/2 carries";
      }
      if (n.top == "/notes") {
        return "inside /notes, where the gamut/1 writer stores attributes only; not carried";
      }
      if (n.top == kModels && model_file_) {
        return "inside /models but not part of a model this mapping carries";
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
          {"models", "models in a data file; only a model file's models become operations"},
          {"private", "a producer's private records, never interpreted or carried"},
          {"VTKHDF", "a VTK view, which gamut/2 does not carry"}};
      if (s_.result(name) != nullptr) return "a result stored as a group, which this mapping does not carry";
      const auto it = groups.find(name);
      return it != groups.end() ? it->second : "a group gamut/1 does not define; not carried";
    }
    if (!n.dataset) return "neither a group nor a dataset; not carried";
    if (name.compare(0, 9, "category_") == 0) {
      return "a category dimension without a corresponding label";
    }
    return "not part of the study: it has no role, or one gamut/1 does not define; not carried";
  }

  LegacyPlan& plan_;
  const Reader& rd_;
  const Schema& s_;
  std::uint64_t rows_;
  bool model_file_;            // a model file, projected to a contract
  std::set<std::string> values_;                  // columns with values to inspect
  std::map<std::string, std::size_t> objects_;    // object path -> its item
  std::map<std::string, std::set<std::string>> notes_;   // object path -> its warnings
  KeyedNotes keyed_notes_;     // the accepted public notes; a refused one blocks the plan
  std::string mesh_problem_;   // why the mesh is not mapped; empty when it is
  bool cells_ = false;         // the mapped mesh has cells
  std::map<std::string, internal::Dict> numbers_;        // model ID -> its numbers, accepted
  std::map<std::string, std::string> refused_models_;    // model ID -> why its numbers are not
  DataBudget model_data_;          // the accepted models' data as stored, together
  std::set<std::string> decided_;  // model objects whose verdict is their own content's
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
                              "refused by gamut/1 validation: " + reason(f.rule, f.message)});
      }
      return plan;
    }
    const std::unique_ptr<Reader> reader = Reader::open(path);
    plan.file_id = reader->schema().file_id;
    plan.writer = reader->schema().writer;
    plan.created = reader->schema().created;
    // E11 already verified a shared support against the source geometry.
    // Restoration must reproduce that identity through the original writer.
    // A changing mesh has none (gamut/1 SPEC.md 10.4); one stated is blocked.
    if (reader->schema().mesh.kind == "shared") plan.support_id = reader->schema().mesh.support_id;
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
                          "cannot be inspected: " + reason(e)});
  } catch (...) {
    plan.items.push_back({"/", "", kBlocked, "cannot be inspected: the inspection failed"});
  }
  if (any_blocked(plan)) {
    plan.projection.reset();
    plan.round_widths.clear();
  }
  return plan;
}

}  // namespace exchange
}  // namespace gamut_core
