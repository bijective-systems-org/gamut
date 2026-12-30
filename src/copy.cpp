#include "copy.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <system_error>

#include "codec.hpp"
#include "names.hpp"
#include "notice.hpp"
#include "reader.hpp"
#include "run_log.hpp"
#include "session.hpp"
#include "validate.hpp"
#include "writer.hpp"
#include "../formats/gamut2/src/identify.hpp"
#include "../formats/gamut2/src/publish.hpp"
#include "../formats/gamut2/src/revision.hpp"

namespace gamut_core {
namespace internal {

namespace {

void need(bool ok, const std::string& rule, const std::string& message,
          const std::string& path = "") {
  if (!ok) throw Error(rule, message, path);
}

// Extract, write_copy and the gamut/1 append path read only gamut/1.
enum class Copy { Append, Extract, Rewrite };

void need_one(const std::string& path, Copy operation) {
  // One that cannot be opened says so itself.
  bool two = false;
  for (const auto& a : File::open_read(path).attributes("/")) {
    two = two || (a.name == "format" && a.value.kind() == AttrValue::Kind::Str && a.value.as_text() == "gamut/2");
  }
  if (!two) return;
  const std::string file = "\"" + path + "\" is gamut/2";
  if (operation == Copy::Append) {
    throw Error("E1", file + ". All files in an append must be studies of the same format");
  }
  if (operation == Copy::Rewrite) {
    throw Error("E1", file + ". Use gamut repack to rewrite a whole gamut/2 file");
  }
  if (exchange::identify(path) == exchange::ReaderKind::Contract) {
    throw Error("E1", file + ". A model contract has no study rows to extract");
  }
  throw Error("E1", file + ", and this call is for gamut/1. Extract cannot write selected rows to a new gamut/2 study. "
                          "Use gamut get with --rows to export selected values to CSV or NumPy");
}

// A copy reads every row of its source; a source that breaks a rule could
// be refused halfway, so it is refused before the first row.  Returns the
// source's findings.
Report need_valid(const std::string& path, Copy operation) {
  need_one(path, operation);
  Report r = validate_file(path);
  for (const auto& f : r.findings) {
    if (f.severity != "error") continue;
    throw Error(f.rule, path + " is not a valid file (" + (f.path.empty() ? "" : f.path + ": ") +
                            f.message + "); it is not copied",
                f.path);
  }
  return r;
}

// Throws for a path a copy would leave out, given the rule, the path, why.
using Refuse = std::function<void(const std::string&, const std::string&, const std::string&)>;

// A copy writes each private record as a one-dimensional uint8 dataset of
// that name, without attributes (spec section 17).  Anything else under
// /private would be left out: `refuse` is called at the first such path,
// before the destination exists.
void need_private_copyable(const File& h, const Refuse& refuse) {
  if (!h.exists("/private")) return;
  if (!h.is_group("/private")) refuse("", "private", "private records require a group");
  const std::string group_attr = h.first_attribute("/private");
  if (!group_attr.empty()) {
    refuse("", "private", "it carries the attribute " + group_attr + ", and private records are datasets");
  }
  for (const Member& m : h.members("/private")) {
    const std::string path = "private/" + m.name;
    if (m.kind != LinkKind::Hard) refuse("", path, std::string("it is ") + link_kind_name(m.kind));
    DType t = DType::UInt8;
    const DsetInfo info = m.is_dataset ? h.dataset_info("/" + path, false) : DsetInfo();
    if (!m.is_dataset || info.shape.size() != 1 || !dtype_of(info.type, &t) || t != DType::UInt8) {
      refuse("", path, "a private record is a one-dimensional uint8 dataset, and this is not");
    }
    if (info.has_fill_value_set) refuse("", path, "it carries a custom fill value");
    if (m.links > 1) refuse("", path, "it is one object under " + std::to_string(m.links) + " names");
    checked_count(path, 1, {static_cast<std::int64_t>(info.shape[0])});   // read whole (E26)
    if (const std::string problem = name_problem(m.name); !problem.empty()) {
      refuse("E8", path, "the private record's name" + problem);
    }
    const std::string attr = h.first_attribute("/" + path);
    if (!attr.empty()) refuse("", path, "the private record carries the attribute " + attr);
  }
}

// write_copy keeps the file's identity, so the copy must hold everything the
// source does.  It writes what the schema declares, a note as a scalar
// int64, float64 or fixed-length UTF-8 string (spec section 9.2) and a
// private record as a one-dimensional uint8 dataset, and every dimension
// scale afresh.  Anything else the source holds would be left out: the
// source is refused, at the first such path, before the destination exists.
// `report` is the source's validation; each W5 it holds is something the
// copy would leave out (spec section 17).
std::set<std::string> need_whole(const Reader& r, const Report& report, const std::string& src) {
  auto refuse = [&](const std::string& rule, const std::string& path, const std::string& why) {
    throw Error(rule, src + ": " + (path.empty() ? "" : path + ": ") + why +
                          "; write_copy keeps the file's identity and would leave it out, so it "
                          "writes nothing",
                path);
  };
  for (const auto& f : report.findings) {
    if (f.rule == "W5") refuse("W5", f.path, f.message);
  }
  const File& h = r.file();
  const Schema& s = r.schema();
  if (h.exists("/VTKHDF")) refuse("", "VTKHDF", "a VTKHDF view, which a copy does not carry");
  // The schema represents both a missing text attribute and one with the
  // empty string as "". Remember which were supplied for the full rewrite.
  std::set<std::string> declared;
  for (const RawAttr& a : h.attributes("/")) {
    if (s.kind == "model" && a.name == "evaluated_from") {
      refuse("", "", "evaluated_from belongs to data files");
    }
    if (a.name == "generalisation_group" && s.generalisation_group.empty()) {
      refuse("", "", "generalisation_group names no group label");
    }
    if (a.value.kind() == AttrValue::Kind::Str) declared.insert(a.name);
  }

  // A copy writes each name of an object as an object of its own.
  auto one_name = [&](const Member& m, const std::string& p) {
    if (m.links > 1) refuse("", p, "it is one object under " + std::to_string(m.links) + " names");
  };
  for (const char* g : {"", "categories", "mesh", "mesh/node_labels", "mesh/cell_labels",
                        "mesh/node_fields", "mesh/cell_fields"}) {
    const std::string dir = g;
    for (const Member& m : h.members("/" + dir)) one_name(m, (dir.empty() ? dir : dir + "/") + m.name);
  }

  // A copy names each label's table after its label, and gives a mesh label
  // a table only when the table has entries.
  for (const auto& l : s.labels) {
    if (l.category != l.name) {
      refuse("", l.name, "its category names the table \"" + l.category +
                             "\", and a copy names each label's table after its label");
    }
  }
  for (const auto& ml : s.mesh.labels) {
    const std::string p = mesh_label_path(ml);
    bool has_category = false;
    for (const RawAttr& a : h.attributes("/mesh/" + p)) has_category = has_category || a.name == "category";
    if (!has_category) continue;
    const auto t = s.tables.find(ml.category);
    if (ml.category.empty()) {
      refuse("", p, "its category is empty, and a copy writes none");
    } else if (ml.category != ml.name) {
      refuse("", p, "its category names the table \"" + ml.category +
                        "\", and a copy names each label's table after its label");
    } else if (t == s.tables.end() || t->second.empty()) {
      refuse("", p, "its table has no entries, and a copy gives a mesh label a table only "
                    "when it has some");
    }
  }

  // Optional text in a declaration has no presence bit in the schema.
  // The writer omits it when empty. User dictionary values can be empty.
  auto check_text = [&](const std::string& path, const RawAttr& a) {
    if (!kMachinery.count(a.name) && a.value.kind() == AttrValue::Kind::Str &&
        a.value.as_text().empty()) {
      refuse("", path, "the writer omits the empty " + a.name + " attribute");
    }
  };
  for (const auto& p : s.parameters) {
    for (const RawAttr& a : h.attributes("/" + p.name)) check_text(p.name, a);
  }
  if (!s.mesh.kind.empty()) {
    for (const RawAttr& a : h.attributes("/mesh/coordinates")) check_text("coordinates", a);
  }

  // The CF coordinates attribute a writer gives each scalar and no field
  // (spec section 10.1), its names in any order; a source without one gains it.
  const std::string cf = s.cf_coordinates();
  auto names_in = [](const std::string& list) {
    const auto names = split_spaces(list);
    return std::set<std::string>(names.begin(), names.end());
  };
  for (const auto& x : s.results) {
    const std::string p = result_path(x);
    const std::string want = x.where == "scalar" ? cf : "";
    for (const RawAttr& a : h.attributes(x.where == "scalar" ? "/" + p : "/mesh/" + p)) {
      check_text(p, a);
      if (a.name != "coordinates") continue;
      const bool text = a.value.kind() == AttrValue::Kind::Str;
      if (!want.empty() && text && names_in(a.value.as_text()) == names_in(want)) continue;
      refuse("", p, "its CF coordinates attribute " +
                        (text ? "reads \"" + a.value.as_text() + "\"" : std::string("is not text")) +
                        ", and a copy writes " + (want.empty() ? "none" : "\"" + want + "\""));
    }
  }

  // Tables a label or mesh label uses; the copy writes only those.
  std::set<std::string> used;
  for (const auto& l : s.labels) used.insert(l.category);
  for (const auto& ml : s.mesh.labels) {
    if (!ml.category.empty()) used.insert(ml.category);
  }
  for (const auto& t : s.tables) {
    if (!used.count(t.first)) refuse("", "categories/" + t.first, "a table no label uses");
  }

  // Root datasets: the study's and the scales the copy writes for them.
  std::set<std::string> known = {"row"};
  std::vector<std::string> scales = {"row"};
  for (const auto& p : s.parameters) known.insert(p.name);
  for (const auto& l : s.labels) known.insert(l.name);
  for (const auto& c : s.constants) known.insert(c.name);
  for (const auto& x : s.results) {
    if (x.where == "scalar") known.insert(x.name);
  }
  for (const auto& a : s.arrays) {
    known.insert(a.name);
    scales.push_back(array_scale(a.name).substr(1));
  }
  for (const auto& t : used) scales.push_back("category_" + t);
  known.insert(scales.begin(), scales.end());
  for (const Member& m : h.members("/")) {
    if (m.is_dataset && !known.count(m.name)) refuse("", m.name, "a dataset outside the study");
  }
  if (!s.mesh.kind.empty()) {
    for (const char* n : {"node", "axis", "cell", "cell_plus_one", "index", "instance",
                          "instance_plus_one", "node_value", "cell_value"}) {
      if (h.is_dataset(std::string("/mesh/") + n)) scales.push_back(std::string("mesh/") + n);
    }
  }
  // The objects below are written with only the machinery of spec section
  // 9.1, and a scale other than row (the ids) as a length alone.
  auto machinery_only = [&](const std::string& p, const std::string& what) {
    for (const RawAttr& a : h.attributes("/" + p)) {
      if (!kMachinery.count(a.name)) refuse("", p, what + " carries the attribute " + a.name);
    }
  };
  auto bare_scale = [&](const std::string& p) {
    machinery_only(p, "the dimension scale");
    const std::string why = h.bare_scale_conflict("/" + p);
    if (!why.empty()) refuse("", p, why);
  };
  for (const std::string& p : scales) {
    if (!h.is_dataset("/" + p)) continue;
    if (p == "row") machinery_only(p, "the dimension scale");
    else bare_scale(p);
  }
  // Groups and mesh datasets whose attributes validation does not report.
  for (const char* p : {"categories", "models", "mesh/node_labels", "mesh/cell_labels",
                        "mesh/node_fields", "mesh/cell_fields", "mesh/cell_types",
                        "mesh/cell_offsets", "mesh/cell_connectivity", "mesh/row_instance",
                        "mesh/instance_nodes", "mesh/instance_cells", "mesh/row_node_start",
                        "mesh/row_cell_start"}) {
    machinery_only(p, "it");
  }

  auto record = [&](const std::string& p) {
    auto info = h.dataset_info("/" + p, false);
    if (info.has_fill_value_set) refuse("", p, "it carries a custom fill value");
    return info;
  };

  // Model data as the codec of spec section 12 reads it back: it skips
  // machinery and gamut_ names, and writes each array's scales afresh.
  std::function<void(const std::string&, int)> model_data = [&](const std::string& g, int depth) {
    std::set<std::string> keys;
    for (const RawAttr& a : h.attributes("/" + g)) {
      if (depth == 0 && a.name == "repr") check_text(g, a);
      keys.insert(a.name);
      if (a.value.kind() == AttrValue::Kind::Bool && !a.exact_bool) {
        refuse("", g + "/" + a.name, "a model boolean must be 0 or 1");
      }
      if (kMachinery.count(a.name) || reserved_name(a.name)) {
        refuse("", g, "model data does not read the attribute " + a.name);
      }
      // Read as its one value, and written back as a scalar.
      if (!a.type.scalar_dataspace) {
        refuse("", g, "the attribute " + a.name + " is not a scalar, as model data writes it");
      }
    }
    if (depth >= kMaxDictDepth) return;   // deeper is E26, which validation reports
    const std::vector<Member> members = h.members("/" + g);
    std::set<std::string> array_scales;
    for (const Member& m : members) {
      if (!m.is_dataset || reserved_name(m.name)) continue;
      const std::size_t rank = record(g + "/" + m.name).shape.size();
      for (std::size_t a = 0; a < rank; ++a) array_scales.insert(scale_name(m.name, a));
    }
    for (const Member& m : members) {
      const std::string p = g + "/" + m.name;
      one_name(m, p);
      if (keys.count(m.name)) refuse("", p, "one dictionary key names both an attribute and an object");
      if (reserved_name(m.name)) {
        if (!m.is_dataset || !array_scales.count(m.name)) refuse("", p, "model data does not read it");
        bare_scale(p);
      } else if (m.is_group) {
        model_data(p, depth + 1);
      } else if (m.is_dataset) {
        machinery_only(p, "the model-data array");
      } else {
        refuse("", p, "model data does not read it");
      }
    }
  };
  for (const Member& m : h.members("/models")) {
    const std::string p = "models/" + m.name;
    if (!m.is_group) refuse("", p, "it is not a model");
    one_name(m, p);
    model_data(p, 0);
  }

  if (h.is_group("/notes")) {
    for (const Member& m : h.members("/notes")) {
      refuse("", "notes/" + m.name, "notes are the attributes of /notes, and this is an object in it");
    }
    for (const RawAttr& a : h.attributes("/notes")) {
      const std::string path = "notes/" + a.name;
      if (a.too_large || !(is_spec_text(a) || is_spec_int64(a.type) || is_spec_float64(a.type))) {
        refuse("", path, "a note is a scalar int64, float64 or fixed-length UTF-8 string "
                         "(spec section 9.2), and this one is not");
      }
    }
  }

  need_private_copyable(h, refuse);
  return declared;
}

void need_distinct(const std::string& src, const std::string& dst) {
  std::error_code e;
  const bool same = std::filesystem::equivalent(std::filesystem::u8path(src), std::filesystem::u8path(dst), e);
  need(!same, "", "the source and the destination are one file");
}

Column read_column(const Reader& r, const std::string& path, const Selection& rows, DType t) {
  const std::vector<std::int64_t> shape = r.shape(path, rows, Selection::all());
  Column c;
  c.dtype = t;
  c.count = 1;
  for (const auto x : shape) c.count *= x;
  c.bytes.resize(checked_count(path, dtype_size(t), {c.count}) * dtype_size(t));
  if (c.count > 0) r.read(path, rows, Selection::all(), t, c.bytes.data(), c.bytes.size());
  return c;
}

std::vector<std::int64_t> as_i64(const Column& c) {
  std::vector<std::int64_t> v(static_cast<std::size_t>(c.count));
  if (!v.empty()) std::memcpy(v.data(), c.bytes.data(), v.size() * 8);
  return v;
}

// Mesh-label codes of a source file as the destination's codes, by name
// (spec section 4.3: a mesh label's codes name entries of its table).
// Labels without a table, and copies into a new file, map codes to
// themselves.
using CodeMaps = std::map<std::string, std::vector<std::int64_t>>;

std::vector<std::int64_t> mapped(const std::string& label, std::vector<std::int64_t> codes,
                                 const CodeMaps& maps) {
  const auto it = maps.find(label);
  if (it == maps.end()) return codes;
  for (auto& c : codes) {
    need(c >= 0 && static_cast<std::size_t>(c) < it->second.size(), "E9",
         label + ": a code is outside its table", label);
    c = it->second[static_cast<std::size_t>(c)];
  }
  return codes;
}

// The geometry row `row` uses: its coordinates, and for a changing mesh its
// cells and mesh labels (as the destination's codes).
Geometry geometry_of(const Reader& r, std::int64_t row, const CodeMaps& maps) {
  const Mesh& m = r.schema().mesh;
  const Selection one = Selection::list({row});
  Geometry g;
  g.points = read_column(r, "coordinates", one, m.coordinate_dtype);
  g.axes = m.axes;
  g.n_nodes = g.axes > 0 ? g.points.count / g.axes : 0;
  if (m.kind == "changing") {
    if (m.has_cells == 1) {
      const Column t = read_column(r, "cells/types", one, DType::UInt8);
      g.types.assign(t.bytes.begin(), t.bytes.end());
      g.offsets = as_i64(read_column(r, "cells/offsets", one, DType::Int64));
      g.connectivity = as_i64(read_column(r, "cells/connectivity", one, DType::Int64));
    }
    for (const auto& ml : m.labels) {
      g.labels[ml.name] =
          mapped(ml.name, as_i64(read_column(r, mesh_label_path(ml), one, DType::Int64)), maps);
    }
  }
  return g;
}

bool same_geometry(const Geometry& a, const Geometry& b) {
  return a.points.dtype == b.points.dtype && a.points.bytes == b.points.bytes &&
         a.types == b.types && a.offsets == b.offsets && a.connectivity == b.connectivity &&
         a.labels == b.labels;
}

// The bytes one row of `s` takes in a batch: every column, and for a shared
// mesh its fields and changing coordinates.
std::size_t shared_row_bytes(const Schema& s) {
  const Mesh& m = s.mesh;
  std::size_t n = 8;                                        // the row id
  for (const auto& p : s.parameters) n += dtype_size(p.dtype);
  for (const auto& a : s.arrays) n += dtype_size(a.dtype) * static_cast<std::size_t>(a.length);
  n += 32 * s.labels.size();                                // a name each
  for (const auto& r : s.results) {
    if (r.where == "scalar") {
      n += dtype_size(r.dtype);
    } else if (m.kind == "shared") {
      n += dtype_size(r.dtype) * static_cast<std::size_t>(r.where == "node" ? m.n_nodes : m.n_cells);
    }
  }
  if (m.kind == "shared" && m.per != "fixed") {
    n += dtype_size(m.coordinate_dtype) * static_cast<std::size_t>(m.n_nodes * m.axes);
  }
  return n;
}

// A changing-mesh row's bytes: its instance's nodes and cells times what
// each holds.
std::size_t changing_row_bytes(const Reader& r, std::int64_t row, std::size_t base) {
  const Schema& s = r.schema();
  const Mesh& m = s.mesh;
  const Selection one = Selection::list({row});
  const Selection all = Selection::all();
  const std::size_t nodes = static_cast<std::size_t>(r.shape("coordinates", one, all)[0]);
  std::size_t cells = 0, conn = 0;
  if (m.has_cells == 1) {
    cells = static_cast<std::size_t>(r.shape("cells/types", one, all)[0]);
    conn = static_cast<std::size_t>(r.shape("cells/connectivity", one, all)[0]);
  }
  std::size_t per_node = dtype_size(m.coordinate_dtype) * static_cast<std::size_t>(m.axes);
  std::size_t per_cell = 1 + 8;
  for (const auto& res : s.results) {
    if (res.where == "node") per_node += dtype_size(res.dtype);
    if (res.where == "cell") per_cell += dtype_size(res.dtype);
  }
  for (const auto& ml : m.labels) (ml.where == "node" ? per_node : per_cell) += 8;
  return base + nodes * per_node + cells * per_cell + conn * 8;
}

// Rows of `src`, in batches of about 32 MiB of values, through the
// writer; with `check_only`, every batch is checked and nothing is written.
// Peak memory is a few batches (the values, the writer's converted copy,
// HDF5's working set), whatever the file's size.
//
// A member of a group mesh is given its geometry unless `known` holds it
// (members the destination had, whose geometry check_same compared); given
// again, the writer compares it with what it holds, so two sources cannot
// give one new member two geometries.  Without `known`, every member the
// writer already has is skipped.
void copy_rows(const Reader& src, Writer& w, const std::vector<std::int64_t>& rows,
               bool keep_ids, const CodeMaps& maps, bool check_only,
               const std::set<std::string>* known = nullptr) {
  const Schema& s = src.schema();
  const Mesh& m = s.mesh;
  const std::string group = m.per_group();
  const std::size_t budget = std::size_t(32) << 20;
  const std::size_t base = shared_row_bytes(s);
  std::size_t a = 0;
  while (a < rows.size()) {
    // Rows up to the budget, at least one.
    std::size_t b = a, bytes = 0;
    while (b < rows.size() && (b == a || bytes < budget)) {
      bytes += m.kind == "changing" ? changing_row_bytes(src, rows[b], base) : base;
      ++b;
    }
    const std::vector<std::int64_t> pos(rows.begin() + static_cast<std::ptrdiff_t>(a),
                                        rows.begin() + static_cast<std::ptrdiff_t>(b));
    a = b;
    const Selection sel = Selection::list(pos);
    Batch batch;
    batch.runs = static_cast<std::int64_t>(pos.size());
    if (keep_ids) batch.ids = as_i64(read_column(src, "row", sel, DType::Int64));
    for (const auto& p : s.parameters) batch.values[p.name] = read_column(src, p.name, sel, p.dtype);
    for (const auto& x : s.arrays) batch.values[x.name] = read_column(src, x.name, sel, x.dtype);
    for (const auto& l : s.labels) batch.names[l.name] = src.label_names(l.name, sel);
    for (const auto& r : s.results) {
      if (r.served()) continue;
      if (r.where == "scalar" || m.kind == "shared") {
        batch.values[r.name] = read_column(src, result_path(r), sel, r.dtype);
        continue;
      }
      // A changing mesh: each row's values end to end.
      Column all;
      all.dtype = r.dtype;
      for (const std::int64_t row : pos) {
        const Column one = read_column(src, result_path(r), Selection::list({row}), r.dtype);
        all.bytes.insert(all.bytes.end(), one.bytes.begin(), one.bytes.end());
        all.count += one.count;
      }
      batch.values[r.name] = std::move(all);
    }
    if (!group.empty()) {
      const std::vector<std::string>& members = batch.names.at(group);
      for (std::size_t i = 0; i < pos.size(); ++i) {
        const std::string& name = members[i];
        const bool has = known != nullptr ? known->count(name) == 1 : w.has_member(name);
        if (has || batch.member_geometry.count(name)) continue;
        batch.member_geometry[name] = geometry_of(src, pos[i], maps);
      }
    } else if (m.per == "run") {
      for (const std::int64_t row : pos) batch.run_geometry.push_back(geometry_of(src, row, maps));
    }
    w.add_runs(batch, check_only);
  }
}

// Every declaration of `src` on a new file, with its tables whole (so codes
// keep their meaning), its notes and private records, its mesh and models.
std::unique_ptr<Writer> declare_like(const Reader& src, const std::string& dst,
                                     const std::set<std::string>& declared = {}) {
  const Schema& s = src.schema();
  const Mesh& m = s.mesh;
  const bool model = s.kind == "model";
  const std::string per = m.kind.empty() ? "fixed" : m.per;
  std::unique_ptr<Writer> w = model ? Writer::create_model(dst, s.writer, m.kind, per)
                                    : Writer::create(dst, s.writer, m.kind, per);
  try {
    for (const auto& kv : {std::make_pair("title", s.title), std::make_pair("license", s.license),
                           std::make_pair("references", s.references),
                           std::make_pair("source", s.source),
                           std::make_pair("portion_marking", s.portion_marking),
                           std::make_pair(model ? "trained_on" : "evaluated_from",
                                          model ? s.trained_on : s.evaluated_from)}) {
      if (!kv.second.empty() || declared.count(kv.first)) w->set_attribute(kv.first, kv.second);
    }
    auto table = [&](const std::string& name) {
      const auto it = s.tables.find(name);
      return it == s.tables.end() ? std::vector<std::string>() : it->second;
    };
    // Labels and mesh labels keep their source's width, int32 or int64.
    for (const auto& l : s.labels) w->declare_label(l.name, l.role, table(l.category), l.dtype);
    for (const auto& p : s.parameters) w->declare_parameter(p);
    for (const auto& a : s.arrays) w->declare_array(a);
    if (!m.kind.empty()) {
      w->declare_coordinates(m.coordinate_units, m.coordinate_dtype, m.axes, m.coordinate_model,
                             m.coordinate_output);
      for (const auto& ml : m.labels) w->declare_mesh_label(ml, table(ml.category));
    }
    for (const auto& r : s.results) w->declare_result(r);
    for (const auto& c : s.constants) w->set_constant(c);
    if (!s.generalisation_group.empty()) w->set_generalisation_group(s.generalisation_group);
    for (const auto& kv : src.notes()) {
      if (name_problem(kv.first).empty()) w->set_note(kv.first, kv.second);   // others: W5
    }
    for (const auto& name : src.private_names()) w->set_private(name, src.private_record(name));
    if (m.kind == "shared") {
      const Selection all = Selection::all();
      Geometry g;
      g.n_nodes = m.n_nodes;
      g.axes = m.axes;
      if (m.per == "fixed") g.points = read_column(src, "coordinates", all, m.coordinate_dtype);
      if (m.n_cells > 0) {
        const Column t = read_column(src, "cells/types", all, DType::UInt8);
        g.types.assign(t.bytes.begin(), t.bytes.end());
        g.offsets = as_i64(read_column(src, "cells/offsets", all, DType::Int64));
        g.connectivity = as_i64(read_column(src, "cells/connectivity", all, DType::Int64));
      }
      for (const auto& ml : m.labels) {
        g.labels[ml.name] = as_i64(read_column(src, mesh_label_path(ml), all, DType::Int64));
      }
      w->set_mesh(g);
    }
    for (const auto& md : s.models) {
      w->add_model(md.id, md.type, md.inputs, src.model_numbers(md.id), md.repr);
    }
  } catch (...) {
    w->abandon(true);
    throw;
  }
  return w;
}

// Positions 0..n-1 that `sel` picks out of n rows, increasing.
std::vector<std::int64_t> positions(const Selection& sel, std::int64_t n) {
  const std::int64_t count = sel.count(n, "rows");
  std::vector<std::int64_t> out;
  out.reserve(checked_count("rows", 8, {count}));
  for (const auto& run : sel.runs(n, "rows")) {
    for (std::int64_t i = 0; i < run.second; ++i) out.push_back(run.first + i);
  }
  return out;
}

// What append needs to hold between two files.
// Returns how the source's mesh-label codes become the destination's.
CodeMaps check_same(const Reader& dst, const Reader& src) {
  CodeMaps maps;
  const Schema& d = dst.schema();
  const Schema& s = src.schema();
  auto differ = [](const std::string& what, const std::string& path) {
    throw Error("", "the files differ in " + what + "; append joins files with the same "
                    "declarations",
                path);
  };
  // A model's answers join only the same model file's answers.
  if (d.evaluated_from != s.evaluated_from) {
    auto named = [](const std::string& id) {
      return id.empty() ? std::string("none") : "\"" + id + "\"";
    };
    throw Error("", "the files differ in evaluated_from (the destination's is " +
                        named(d.evaluated_from) + ", the source's " + named(s.evaluated_from) +
                        "); append joins files evaluated from the same model file, or from none",
                "evaluated_from");
  }
  std::set<std::string> dn, sn;
  for (const auto& p : d.parameters) dn.insert(p.name);
  for (const auto& a : d.arrays) dn.insert(a.name);
  for (const auto& l : d.labels) dn.insert(l.name);
  for (const auto& r : d.results) dn.insert(result_path(r));
  for (const auto& c : d.constants) dn.insert(c.name);
  for (const auto& p : s.parameters) sn.insert(p.name);
  for (const auto& a : s.arrays) sn.insert(a.name);
  for (const auto& l : s.labels) sn.insert(l.name);
  for (const auto& r : s.results) sn.insert(result_path(r));
  for (const auto& c : s.constants) sn.insert(c.name);
  for (const auto& n : sn) {
    if (!dn.count(n)) differ("what they declare (" + n + " is only in the source)", n);
  }
  for (const auto& n : dn) {
    if (!sn.count(n)) differ("what they declare (" + n + " is only in the destination)", n);
  }
  // Both files declare every name; a name may still be of another kind in each.
  auto same_kind = [&](const void* q, const std::string& name, const char* kind) {
    if (q == nullptr) differ("what " + name + " is (" + with_article(kind) + " in the source only)", name);
  };
  // Each attribute with its value in the destination and in the source: the
  // first that differs is named with both.
  using Values = std::vector<std::array<std::string, 3>>;
  auto same = [&](const std::string& what, const std::string& path, const Values& values) {
    for (const auto& v : values) {
      if (v[1] == v[2]) continue;
      auto shown = [](const std::string& x) { return x.empty() ? std::string("none") : "\"" + x + "\""; };
      differ("the " + v[0] + " of " + what + " (the destination's is " + shown(v[1]) + ", the source's " +
                 shown(v[2]) + ")", path);
    }
  };
  for (const auto& p : s.parameters) {
    const Parameter* q = d.parameter(p.name);
    same_kind(q, p.name, "parameter");
    same("the parameter " + p.name, p.name, {{"role", q->role, p.role}, {"units", q->units, p.units},
                  {"dtype", dtype_name(q->dtype), dtype_name(p.dtype)},
                  {"run group", q->run_group, p.run_group}});
  }
  for (const auto& a : s.arrays) {
    const Array* q = d.array(a.name);
    same_kind(q, a.name, "array");
    same("the array " + a.name, a.name, {{"role", q->role, a.role}, {"units", q->units, a.units},
                  {"dtype", dtype_name(q->dtype), dtype_name(a.dtype)},
                  {"length", std::to_string(q->length), std::to_string(a.length)}});
  }
  for (const auto& l : s.labels) {
    same_kind(d.label(l.name), l.name, "label");
    need(d.tables.count(d.label(l.name)->category) == 1, "E9",
         l.name + ": in the destination, its category names no table", l.name);
    same("the label " + l.name, l.name, {{"role", d.label(l.name)->role, l.role}});
  }
  for (const auto& r : s.results) {
    const std::string name = result_path(r);
    const Result* q = d.result(name);
    same_kind(q, name, "result");
    const Relation& a = q->relation;
    const Relation& b = r.relation;
    auto number = [](const std::optional<double>& x) { return x ? format_f64_17(*x) : std::string(); };
    same(name, name, {{"location", q->where, r.where}, {"units", q->units, r.units},
                {"dtype", dtype_name(q->dtype), dtype_name(r.dtype)},
                {"vector", q->vector, r.vector}, {"axis", q->axis, r.axis},
                {"relation's of", a.of, b.of}, {"statistic", a.statistic, b.statistic},
                {"q", number(a.q), number(b.q)}, {"method", a.method, b.method},
                {"with_respect_to", a.with_respect_to, b.with_respect_to}, {"axis", a.axis, b.axis}});
  }
  for (const auto& c : s.constants) {
    const Constant* q = d.constant(c.name);
    same_kind(q, c.name, "constant");
    need_known(*q);
    need_known(c);
    same("the constant " + c.name, c.name, {{"units", q->units, c.units}, {"dtype", dtype_name(q->dtype), dtype_name(c.dtype)}});
    // Compared bit for bit, so a NaN constant equals itself.
    if (std::memcmp(&q->f, &c.f, sizeof c.f) != 0 || q->i != c.i) {
      auto value = [](const Constant& x) {
        return x.dtype == DType::Int64 ? std::to_string(x.i) : format_f64_17(x.f);
      };
      differ("the constant " + c.name + " (the destination's is " + value(*q) + ", the source's " +
                 value(c) + ")", c.name);
    }
  }
  if (d.generalisation_group != s.generalisation_group) differ("their generalisation group", "");
  const Mesh& dm = d.mesh;
  const Mesh& sm = s.mesh;
  auto mesh = [](const Mesh& m) {
    if (m.kind.empty()) return std::string("no mesh");
    return m.kind + (m.per == "fixed" ? ", its geometry fixed" : ", a geometry per " + m.per);
  };
  if (dm.kind != sm.kind || dm.per != sm.per) {
    differ("their mesh (the destination's is " + mesh(dm) + "; the source's is " + mesh(sm) + ")", "mesh");
  }
  if (sm.kind.empty()) return maps;
  same("the coordinates", "coordinates", {{"units", dm.coordinate_units, sm.coordinate_units},
                       {"dtype", dtype_name(dm.coordinate_dtype), dtype_name(sm.coordinate_dtype)},
                       {"axes", std::to_string(dm.axes), std::to_string(sm.axes)}});
  std::set<std::string> dl, sl;
  for (const auto& ml : dm.labels) dl.insert(mesh_label_path(ml) + (ml.category.empty() ? "" : "+"));
  for (const auto& ml : sm.labels) sl.insert(mesh_label_path(ml) + (ml.category.empty() ? "" : "+"));
  if (dl != sl) differ("their mesh labels (names, locations or tables)", "mesh");
  // A mesh label's codes name entries of its table (spec section 4.3), so
  // codes are mapped by name; a mesh label's table does not grow, so a name
  // the destination lacks is refused.
  for (const auto& ml : sm.labels) {
    if (ml.category.empty()) continue;
    const MeshLabel* dml = d.mesh_label(mesh_label_path(ml));
    const std::vector<std::string> theirs = dst.table(dml->category);
    std::vector<std::int64_t> to;
    for (const auto& name : src.table(ml.category)) {
      const auto at = std::find(theirs.begin(), theirs.end(), name);
      if (at == theirs.end()) {
        differ("the table of the mesh label " + ml.name + " (\"" + name + "\" is only in the "
               "source)", mesh_label_path(ml));
      }
      to.push_back(static_cast<std::int64_t>(at - theirs.begin()));
    }
    maps[ml.name] = to;
  }
  const Selection all = Selection::all();
  if (sm.kind == "shared") {
    if (dm.support_id != sm.support_id) differ("their mesh (support_id)", "mesh");
    for (const auto& ml : sm.labels) {
      const std::string p = mesh_label_path(ml);
      if (as_i64(read_column(dst, p, all, DType::Int64)) !=
          mapped(ml.name, as_i64(read_column(src, p, all, DType::Int64)), maps)) {
        differ("the mesh label " + p, p);
      }
    }
    // Fixed geometry is the mesh's: rows on other coordinates belong
    // elsewhere.
    if (sm.per == "fixed" &&
        read_column(dst, "coordinates", all, sm.coordinate_dtype).bytes !=
            read_column(src, "coordinates", all, sm.coordinate_dtype).bytes) {
      differ("their coordinates", "coordinates");
    }
  } else if (dm.has_cells != sm.has_cells && s.rows > 0 &&
             (dm.has_cells == 1 || dm.n_instances > 0)) {
    // Fixed by the destination's first instance, or at its close by the
    // cell fields and labels it declared.
    differ(std::string("whether their instances have cells (the destination's ") +
               (dm.has_cells == 1 ? "have" : "have none") + ")",
           "mesh");
  }
  // A member in both files has one geometry.
  const std::string group = sm.per_group();
  if (group.empty() || d.rows == 0) return maps;
  // Each member's first row, by name, read as codes and the table.
  auto first_rows = [&](const Reader& r) {
    const std::vector<std::string> entries = r.table(r.schema().label(group)->category);
    const std::vector<std::int64_t> codes = as_i64(read_column(r, group, all, DType::Int64));
    std::map<std::string, std::int64_t> first;
    for (std::size_t i = 0; i < codes.size(); ++i) {
      // The source was validated, and the destination only opened.
      if (codes[i] < 0 || static_cast<std::size_t>(codes[i]) >= entries.size()) {
        throw Error("E9", group + ": in the destination, row " + std::to_string(i) +
                              " (counting from 0) has code " + std::to_string(codes[i]) +
                              ", outside its table", group);
      }
      first.emplace(entries[static_cast<std::size_t>(codes[i])], static_cast<std::int64_t>(i));
    }
    return first;
  };
  const std::map<std::string, std::int64_t> in_dst = first_rows(dst);
  for (const auto& kv : first_rows(src)) {
    const auto it = in_dst.find(kv.first);
    if (it == in_dst.end()) continue;
    if (!same_geometry(geometry_of(dst, it->second, {}), geometry_of(src, kv.second, maps))) {
      throw Error("", "the " + group + " \"" + kv.first + "\" has other geometry in the source; "
                      "one member has one geometry",
                  group);
    }
  }
  return maps;
}

}  // namespace

void check_marking(const std::string& file_marking, const std::string& rows_marking,
                   const std::optional<std::string>& stated) {
  if (stated) {
    need(!stated->empty(), "", "the marking the result carries is empty; a marking is stated to "
                               "keep one, never to remove one");
    need(valid_utf8(*stated), "E3", "the marking the result carries is not valid UTF-8");
    const std::size_t most = max_root_text_bytes("portion_marking");
    need(stated->size() <= most, "", "the marking the result carries is " +
                                         std::to_string(stated->size()) +
                                         " bytes, and portion_marking holds at most " +
                                         std::to_string(most));
    return;
  }
  if (rows_marking.empty() || rows_marking == file_marking) return;
  throw Error("E27", std::string(file_marking.empty()
                                     ? "the rows carry a portion marking and the file none"
                                     : "the rows carry another portion marking than the file's") +
                         "; state the marking the result carries (the marking argument) to add "
                         "them",
              "portion_marking");
}

namespace {

namespace ex = gamut_core::exchange;

// A stopped writer may have rows which a reader of the study alone cannot
// see. Leave recovery to the writer, also when given a link to the study.
ex::Study for_revision(const std::string& path) {
  std::error_code ec;
  const auto real = std::filesystem::canonical(std::filesystem::u8path(path), ec);
  if (ec) throw Error("E1", "cannot open \"" + path + "\": " + ec.message());
  const std::string file = real.u8string();
  const std::string log = RunLog::beside(file);
  FileState state;
  const std::string error = state_of(log, state);
  need(error.empty(), "", "cannot check \"" + log + "\": " + error);
  need(!state.exists, "", "finish adding runs to \"" + path + "\" before joining files. The runs in \"" +
                           log + "\" are separate from the study");
  const auto kind = ex::identify(file);
  need(kind != ex::ReaderKind::Contract, "", "\"" + path + "\" is a model contract. Append takes studies");
  need(kind == ex::ReaderKind::Study, "E1", "\"" + path + "\" is gamut/1. All files must be gamut/2 studies");
  ex::ReadOptions options;
  options.as_read = true;
  ex::Study study = ex::read_study(file, options);
  const auto& m = study.metadata;
  marking_opened(m.marking.value_or(""), m.file_id.value_or(""), path);
  return study;
}

}  // namespace

std::int64_t append_file(const std::string& dst, const std::string& src,
                         const std::optional<std::string>& marking) {
  return append_files(dst, {src}, marking);
}

std::int64_t append_files(const std::string& dst, const std::vector<std::string>& srcs,
                          const std::optional<std::string>& marking) {
  ex::Stated stated;
  stated.marking.value = marking;
  return append_files_with(dst, srcs, stated);
}

std::int64_t append_files_with(const std::string& dst, const std::vector<std::string>& srcs,
                               const ex::Stated& choices, bool strict, std::vector<std::string>* remarks) {
  const auto& marking = choices.marking.value;
  const auto& marking_from = choices.marking.from;
  need(!srcs.empty(), "", "no source file is given; append takes one or more");
  // With several sources, an error names the one it is about.
  const bool many = srcs.size() > 1;
  const auto source_number = [&](std::size_t k) {
    return many ? "source " + std::to_string(k + 1) + " of " + std::to_string(srcs.size()) + ", " : "";
  };
  const auto prefix = [&](std::size_t k) { return source_number(k) + "\"" + srcs[k] + "\": "; };
  auto about = [&](std::size_t k, auto&& step) {
    try {
      step();
    } catch (const Error& e) {
      if (!many) throw;
      throw Error(e.rule(), prefix(k) + e.what(), e.path());
    }
  };
  const bool two = ex::declares_exchange(dst);
  if (!two) {
    need_one(dst, Copy::Append);
    need(!strict, "", "strict takes gamut/2 studies");
    need(!remarks, "", "join remarks take gamut/2 studies");
    need(!choices.fill_missing_results, "", "fill_missing_results takes gamut/2 studies");
    need(!marking_from, "", "only gamut/2 can take a marking from a named input. For gamut/1 give the output marking");
  }
  for (std::size_t k = 0; k < srcs.size(); ++k) {
    about(k, [&] {
      need_distinct(srcs[k], dst);
      for (std::size_t j = 0; j < k; ++j) {
        std::error_code e;
        need(!std::filesystem::equivalent(std::filesystem::u8path(srcs[j]), std::filesystem::u8path(srcs[k]), e), "",
             "it is source " + std::to_string(j + 1) + " too; a file is appended once");
      }
      if (!two) need_valid(srcs[k], Copy::Append);
    });
  }
  if (two) {
    auto session = AppendSession::lock(dst, srcs);
    std::vector<std::string> local;
    auto& lines = remarks ? *remarks : local;
    bool upgraded = false;
    std::array<char, 1024> cleanup{};
    std::int64_t total = 0;
    {
      ex::Study study = for_revision(dst);
      ex::Stated stated = choices;
      stated.marking.from.reset();
      std::optional<std::size_t> selected;
      std::optional<ex::Study> held;
      if (choices.marking.given()) {
        if (!marking_from || *marking_from == "destination") {
          stated.marking.value = choices.marking.resolve("destination", study.metadata.marking, "source", {}, "R2");
        } else {
          for (std::size_t k = 0; k < srcs.size(); ++k) {
            if ((!many && *marking_from == "source") || *marking_from == "source:" + std::to_string(k + 1)) selected = k;
          }
          need(selected.has_value(), "R2", "take the marking from destination or a source in command order, "
               "such as source:1 for the first source", "marking");
          // Use the same open file for the marking and the rows, even
          // when the selected file is the last of several sources.
          about(*selected, [&] {
            held = for_revision(srcs[*selected]);
            stated.marking.value = choices.marking.resolve("destination", study.metadata.marking,
                                                            *marking_from, held->metadata.marking, "R2");
          });
        }
      }
      std::optional<std::int64_t> revision = ex::next_revision(study.metadata);
      const auto before = study.rows.size();
      upgraded = study.version == ex::Version::V3_0;
      ex::JoinRemarks told;
      for (std::size_t k = 0; k < srcs.size(); ++k) {
        about(k, [&] {
          // A comparison can concern either side. After the first join the base also holds earlier batches.
          told.source(source_number(k) + "base \"" + dst + "\"" + (k ? " with earlier batches" : "") +
                      ", batch \"" + srcs[k] + "\": ");
          ex::Study batch = selected == k ? std::move(*held) : for_revision(srcs[k]);
          study = ex::compose_revision(study, batch, revision, ex::kLatest, &told, stated);
          revision.reset();
        });
      }
      total = static_cast<std::int64_t>(study.rows.size() - before);
      lines = std::move(told).finish(strict);
      ex::publish_study(study, session->place(), cleanup.data(), cleanup.size(), {ex::kLatest, 4});
    }  // Release the readers before replacing the destination on Windows.
    const std::string note = session->publish();
    try {
      if (upgraded) tell(dst, "the new revision needs Gamut 3.1 or later. Gamut 3.0 cannot open it");
      for (const auto& text : lines) tell(dst, text);
      if (cleanup[0]) tell(dst, cleanup.data());
      if (!note.empty()) tell(dst, note);
    } catch (...) {
      // The revision is already in place. A missed notice must not invite a retry.
    }
    return total;
  }
  // What a source must hold against the destination; returns how its
  // mesh-label codes become the destination's.
  auto check = [&](const Reader& d, const Reader& s) {
    need(d.schema().kind == "data" && s.schema().kind == "data", "E16",
         "a model file has no rows; append joins data files");
    CodeMaps maps = check_same(d, s);
    check_marking(d.schema().portion_marking, s.schema().portion_marking, marking);
    return maps;
  };
  std::string evaluated_from;   // the destination's, as the sources were checked against it
  {
    const auto d = Reader::open(dst);
    for (std::size_t k = 0; k < srcs.size(); ++k) {
      about(k, [&] { check(*d, *Reader::open(srcs[k])); });
    }
    evaluated_from = d->schema().evaluated_from;
  }
  // Check each source again against the locked destination, then copy
  // from the same open source. Keep just one source open at a time.
  auto w = Writer::open_append(dst, evaluated_from, srcs);
  // The rows go to a copy that replaces the destination only when every
  // source is in: a failure partway leaves the destination as it was.
  std::int64_t total = 0;
  try {
    auto d = Reader::open(dst);
    std::set<std::string> known;
    const std::string group = d->schema().mesh.per_group();
    if (!group.empty()) {
      const auto t = d->schema().tables.find(d->schema().label(group)->category);
      if (t != d->schema().tables.end()) {
        for (const auto& e : t->second) {
          if (w->has_member(e)) known.insert(e);
        }
      }
    }
    if (marking) w->set_attribute("portion_marking", *marking);
    std::vector<std::string> said;   // once the runs are in the file
    for (std::size_t k = 0; k < srcs.size(); ++k) {
      about(k, [&] {
        const auto s = Reader::open(srcs[k]);
        const CodeMaps maps = check(*d, *s);
        const std::int64_t n = s->schema().rows;
        copy_rows(*s, *w, positions(Selection::all(), n), false, maps, false, &known);
        total += n;
        if (!s->schema().source.empty() && s->schema().source != d->schema().source) {
          said.push_back("the source of \"" + srcs[k] + "\", \"" + s->schema().source + "\", is not in \"" + dst +
                         "\", where its runs now are. A note can say which runs came from where");
        }
        if (s->schema().source.empty() && !d->schema().source.empty()) {
          said.push_back("\"" + srcs[k] + "\" does not say where its runs come from, and in \"" + dst + "\" they now stand under the source \"" +
                         d->schema().source + "\". Where that is not true of them, say so in a note");
        }
        // The file keeps what it says of itself, which can be out of date now.
        const Schema &mine = d->schema(), &theirs = s->schema();
        std::string left;
        const auto also = [&](const std::string& what) { left += (left.empty() ? "" : ", ") + what; };
        if (!theirs.title.empty() && theirs.title != mine.title) also("title");
        if (!theirs.license.empty() && theirs.license != mine.license) also("license");
        if (!theirs.references.empty() && theirs.references != mine.references) also("references");
        const auto has = d->notes();
        for (const auto& note : s->notes()) {
          if (std::find(has.begin(), has.end(), note) == has.end()) also("note \"" + note.first + "\"");
        }
        if (!left.empty()) {
          said.push_back("of \"" + srcs[k] + "\" these are not in \"" + dst + "\", which has its own or none: " + left +
                         ". Its notes can be changed while it is open to add runs");
        }
      });
    }
    d.reset();   // Windows replaces a file only while no one has it open
    w->close();
    for (const std::string& line : said) tell(dst, line);
  } catch (...) {
    w->abandon(false);
    throw;
  }
  return total;
}

void extract_file(const std::string& src, const std::string& dst, const Selection& rows) {
  need_distinct(src, dst);
  need_valid(src, Copy::Extract);
  const auto s = Reader::open(src);
  need(s->schema().kind == "data", "E16", "a model file has no rows to extract");
  // What this library does not know, extract leaves out (spec section 17);
  // a producer's private records it carries, so it never leaves one out.
  need_private_copyable(s->file(), [&](const std::string& rule, const std::string& path,
                                       const std::string& why) {
    throw Error(rule, src + ": " + path + ": " + why +
                          "; extract would leave it out of the private records it copies, so it "
                          "writes nothing",
                path);
  });
  const std::vector<std::int64_t> pos = positions(rows, s->schema().rows);
  auto w = declare_like(*s, dst);
  try {
    copy_rows(*s, *w, pos, true, {}, false);
    w->close();
  } catch (...) {
    w->abandon(true);
    throw;
  }
}

void write_copy_file(const std::string& src, const std::string& dst) {
  need_distinct(src, dst);
  const Report report = need_valid(src, Copy::Rewrite);
  const auto s = Reader::open(src);
  const auto declared = need_whole(*s, report, src);
  auto w = declare_like(*s, dst, declared);
  try {
    w->keep_identity(s->schema().file_id, s->schema().created);
    if (s->schema().kind == "data") {
      copy_rows(*s, *w, positions(Selection::all(), s->schema().rows), true, {}, false);
    }
    // The copy misses what its source does, and says so too (spec section 11.6).
    if (s->schema().unfinished) w->keep_unfinished();
    w->close();
  } catch (...) {
    w->abandon(true);
    throw;
  }
}

}  // namespace internal
}  // namespace gamut_core
