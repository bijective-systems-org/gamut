#include "evaluate.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <unordered_map>

#include "names.hpp"
#include "nearest.hpp"

namespace gamut_core {
namespace internal {

// A setup that fails part way removes the file it created.
std::unique_ptr<Writer> begin_evaluation(const Reader& model, const std::string& out_path,
                                         bool per_run) {
  const Schema& s = model.schema();
  if (s.kind != "model") throw Error("E16", "only a model file is evaluated");
  if (s.file_id.empty()) {
    throw Error("E2", "evaluation needs the model file's file_id to record evaluated_from", "file_id");
  }
  // Check the stored encoding before copying a declaration into the answer.
  const auto inherited = {std::make_pair("title", s.title), std::make_pair("license", s.license),
                          std::make_pair("references", s.references),
                          std::make_pair("source", s.source),
                          std::make_pair("portion_marking", s.portion_marking)};
  check_root_text(model.file(), "file_id");
  for (const auto& kv : inherited) check_root_text(model.file(), kv.first);
  const std::string per = s.mesh.kind.empty() ? "fixed" : per_run ? "run" : s.mesh.per;
  auto w = Writer::create(out_path, "gamut evaluate", s.mesh.kind, per);
  try {
    for (const auto& kv : inherited) {
      if (!kv.second.empty()) w->set_attribute(kv.first, kv.second);
    }
    w->set_attribute("evaluated_from", s.file_id);
    for (const auto& l : s.labels) {
      const auto it = s.tables.find(l.category);
      w->declare_label(l.name, l.role,
                       it == s.tables.end() ? std::vector<std::string>() : it->second, l.dtype);
    }
    for (const auto& p : s.parameters) w->declare_parameter(p);
    for (const auto& a : s.arrays) w->declare_array(a);
    if (!s.mesh.kind.empty()) {
      w->declare_coordinates(s.mesh.coordinate_units, s.mesh.coordinate_dtype, s.mesh.axes);
      for (const auto& ml : s.mesh.labels) {
        const auto it = s.tables.find(ml.category);
        w->declare_mesh_label(ml, it == s.tables.end() ? std::vector<std::string>() : it->second);
      }
    }
    for (const auto& r : s.results) {
      Result copy = r;
      copy.model.clear();
      copy.output.clear();
      use_declared_rounding(copy);
      w->declare_result(copy);
    }
    for (const auto& c : s.constants) w->set_constant(c);
    if (s.mesh.kind == "shared") {
      Geometry g;
      g.n_nodes = s.mesh.n_nodes;
      g.axes = s.mesh.axes;
      const auto all = Selection::all();
      if (per == "fixed") {
        std::vector<double> pts(checked_count("coordinates", 8, {s.mesh.n_nodes, s.mesh.axes}));
        model.read("coordinates", all, all, DType::Float64, pts.data(), pts.size() * 8);
        g.points = Column::of(DType::Float64, pts.data(), static_cast<std::int64_t>(pts.size()));
      }
      if (s.mesh.n_cells > 0) {
        std::vector<std::int64_t> types(checked_count("cells/types", 8, {s.mesh.n_cells}));
        model.read("cells/types", all, all, DType::Int64, types.data(), types.size() * 8);
        g.types.assign(types.begin(), types.end());
        g.offsets.resize(checked_count("cells/offsets", 8, {s.mesh.n_cells + 1}));
        model.read("cells/offsets", all, all, DType::Int64, g.offsets.data(), g.offsets.size() * 8);
        g.connectivity.resize(checked_count("cells/connectivity", 8, {s.mesh.n_conn}));
        model.read("cells/connectivity", all, all, DType::Int64, g.connectivity.data(),
                   g.connectivity.size() * 8);
      }
      for (const auto& ml : s.mesh.labels) {
        const std::size_t n = checked_count(mesh_label_path(ml), 8,
                                            {ml.where == "node" ? s.mesh.n_nodes : s.mesh.n_cells});
        std::vector<std::int64_t> v(n);
        model.read(mesh_label_path(ml), all, all, DType::Int64, v.data(), n * 8);
        g.labels[ml.name] = v;
      }
      w->set_mesh(g);
    }
  } catch (...) {
    w->abandon(true);
    throw;
  }
  return w;
}

namespace {

std::vector<double> doubles(const Column& c, const std::string& what) {
  const std::vector<unsigned char> b = converted(c, DType::Float64, what);
  std::vector<double> out(static_cast<std::size_t>(c.count));
  if (!out.empty()) std::memcpy(out.data(), b.data(), b.size());
  return out;
}

std::vector<std::int64_t> integers(const Column& c) {
  std::vector<std::int64_t> out(static_cast<std::size_t>(c.count));
  if (!out.empty()) std::memcpy(out.data(), c.bytes.data(), out.size() * 8);
  return out;
}

// A request as messages say it: "values of cl", "quantile 0.05 of cl",
// "derivative of cl with respect to mach".
std::string asked_text(const Request& r) {
  if (r.kind == "derivative") return "derivative of " + r.output + " with respect to " + r.key;
  double q = 0.0;
  const bool quantile = r.kind == "quantile" && parse_f64(r.key, &q);
  return r.kind + (quantile ? " " + format_f64(q) : "") + " of " + r.output;
}

// The position along the coordinates' axis of a derivative with respect to
// node position (spec section 6): E12 off the nodes or without an axis, E13
// for an axis the coordinates do not have.
std::size_t coordinate_axis(const Result& r, const Mesh& m) {
  const std::string& axis = r.relation.axis;
  if (r.where != "node") {
    throw Error("E12", r.name + ": a derivative with respect to node position is a node field", r.name);
  }
  if (axis.empty()) throw Error("E12", r.name + ": a derivative with respect to coordinates names its axis", r.name);
  const int index = axis == "x" ? 0 : axis == "y" ? 1 : axis == "z" ? 2 : -1;
  if (index < 0 || index >= m.axes) {
    throw Error("E13", r.name + ": axis " + axis + " is not among the coordinates' axes", r.name);
  }
  return static_cast<std::size_t>(index);
}

// One axis of a (row, node, axis) answer: a (row, node) field in the
// answer's own dtype, which the writer converts as any written values.
Column axis_of(const Column& c, std::size_t axis, int axes, const std::string& what) {
  const std::size_t item = dtype_size(c.dtype);
  const std::size_t n = static_cast<std::size_t>(c.count);
  const std::size_t width = static_cast<std::size_t>(axes);
  if (item == 0 || axes <= 0 || axis >= width || c.count < 0 || n % width != 0 ||
      c.bytes.size() / item != n || c.bytes.size() % item != 0) {
    throw Error("E5", what + ": the answer is not rows x nodes x " + std::to_string(axes) + " values", what);
  }
  Column out;
  out.dtype = c.dtype;
  out.count = static_cast<std::int64_t>(n / width);
  out.bytes.resize(n / width * item);
  for (std::size_t i = 0; i < n / width; ++i) {
    std::memcpy(out.bytes.data() + i * item, c.bytes.data() + (i * width + axis) * item, item);
  }
  return out;
}

// An answer's axes after rows as text: "1" for a scalar's none.
std::string extents(const std::vector<std::int64_t>& axes) {
  std::string t;
  for (const auto x : axes) t += (t.empty() ? "" : " x ") + std::to_string(x);
  return t.empty() ? "1" : t;
}

// Axes compared as an answer's are: trailing extents of 1 are the same as
// none, and nothing else is normalized.
bool same_axes(const std::vector<std::int64_t>& a, const std::vector<std::int64_t>& b) {
  for (std::size_t i = 0; i < std::max(a.size(), b.size()); ++i) {
    if ((i < a.size() ? a[i] : 1) != (i < b.size() ? b[i] : 1)) return false;
  }
  return true;
}

// An array given rows first, checked before any value is read: 1 to 3
// extents at `shape`, each `expected`'s, an omitted or added trailing
// extent being 1 (E5).  `what` says who gave it, `layout` names the axes.
void check_extents(const std::string& what, const std::string& layout, const std::vector<std::int64_t>& expected,
                   int rank, const std::int64_t* shape, const std::string& subject) {
  if (rank < 1 || rank > 3) {
    throw Error("E5", what + " with " + std::to_string(rank) + " axes, not 1 to 3", subject);
  }
  if (shape == nullptr) throw Error("E5", what + " with no shape", subject);
  const std::vector<std::int64_t> given(shape, shape + rank);
  if (!same_axes(given, expected)) {
    throw Error("E5", what + " as " + extents(given) + ", not " + layout + " (" + extents(expected) + ")",
                subject);
  }
}

}  // namespace

Evaluation::Evaluation(const Reader& model, std::int64_t rows, const std::string& out_path)
    : model_(model), rows_(rows), out_path_(out_path) {
  if (model.schema().kind != "model") throw Error("E16", "only a model file is evaluated");
  if (rows < 0) throw Error("E5", "the number of rows is negative");
  writer_ = begin_evaluation(model, out_path);
}

Evaluation::~Evaluation() {
  if (writer_ == nullptr) return;
  try {
    writer_->abandon(true);
  } catch (...) {
    // Removing an unfinished file is best effort; nothing is left to report to.
  }
}

void Evaluation::values(const std::string& name, const Column& given, std::int64_t first_axis) {
  const Schema& s = model_.schema();
  const Parameter* p = s.parameter(name);
  const Array* a = s.array(name);
  if (p == nullptr && a == nullptr) {
    if (s.label(name) != nullptr) throw Error("E2", name + " is a label: give its names", name);
    throw Error("E2", name + " is not an input of this model", name);
  }
  if (first_axis != 0 && first_axis != rows_) {
    throw Error("E5", name + ": the array's first axis has " + std::to_string(first_axis) +
                          " entries for " + std::to_string(rows_) + " rows; give rows first" +
                          (a != nullptr ? " (an array is rows x " + std::to_string(a->length) + ")" : ""),
                name);
  }
  if (parameters_.count(name) != 0) throw Error("E2", name + " was given twice", name);
  if (a != nullptr) {
    // rows x length; length >= 1, so the division is exact or the count is wrong.
    if (given.count % a->length != 0 || given.count / a->length != rows_) {
      throw Error("E5", name + " has " + std::to_string(given.count) + " values; an array of length " +
                            std::to_string(a->length) + " needs rows x " + std::to_string(a->length) +
                            " (" + std::to_string(rows_) + " rows)",
                  name);
    }
  } else if (given.count != rows_) {
    throw Error("E5", name + " has " + std::to_string(given.count) + " values for " +
                          std::to_string(rows_) + " rows; every input needs the same number",
                name);
  }
  const DType dtype = a != nullptr ? a->dtype : p->dtype;
  Column c;
  c.dtype = dtype;
  c.count = given.count;
  c.bytes = converted(given, dtype, name);
  need_present(c.bytes, dtype, name, a != nullptr ? a->length : 0);
  parameters_[name] = std::move(c);
  ready_ = false;
}

void Evaluation::names(const std::string& name, const std::vector<std::string>& given) {
  const Schema& s = model_.schema();
  const Label* l = s.label(name);
  if (l == nullptr) {
    if (s.parameter(name) != nullptr) throw Error("E2", name + " is a parameter: give its values", name);
    if (s.array(name) != nullptr) throw Error("E2", name + " is an array: give its values", name);
    throw Error("E2", name + " is not an input of this model", name);
  }
  if (static_cast<std::int64_t>(given.size()) != rows_) {
    throw Error("E5", name + " has " + std::to_string(given.size()) + " names for " +
                          std::to_string(rows_) + " rows; every input needs the same number",
                name);
  }
  if (label_codes_.count(name) != 0) throw Error("E2", name + " was given twice", name);
  std::unordered_map<std::string, std::int64_t> code_of;
  if (const auto table = s.tables.find(l->category); table != s.tables.end()) {
    std::int64_t code = 0;
    for (const auto& entry : table->second) code_of.emplace(entry, code++);
  }
  std::vector<std::int64_t> codes;
  for (const auto& g : given) {
    const auto at = code_of.find(g);
    if (at == code_of.end()) throw Error("E9", name + ": \"" + g + "\" is not in the model's table", name);
    codes.push_back(at->second);
  }
  label_names_[name] = given;
  label_codes_[name] = std::move(codes);
  ready_ = false;
}

std::vector<std::int64_t> Evaluation::coordinates_extents(std::int64_t count) const {
  const Mesh& m = model_.schema().mesh;
  if (m.kind.empty()) throw Error("E2", "this model file has no mesh, so it takes no coordinates", "coordinates");
  const auto want = static_cast<std::int64_t>(checked_count("coordinates", 8, {rows_, m.n_nodes, m.axes}));
  if (count != want) {
    throw Error("E5", "coordinates have " + std::to_string(count) + " values, not rows x nodes x axes (" +
                          std::to_string(rows_) + " x " + std::to_string(m.n_nodes) + " x " +
                          std::to_string(m.axes) + ")",
                "coordinates");
  }
  return {rows_, m.n_nodes, m.axes};
}

void Evaluation::coordinates_shape(std::int64_t count, int rank, const std::int64_t* shape) {
  check_extents("coordinates were given", "rows x nodes x axes", coordinates_extents(count), rank, shape,
                "coordinates");
}

void Evaluation::coordinates(const Column& given) {
  coordinates_extents(given.count);
  const Mesh& m = model_.schema().mesh;
  std::vector<double> v = doubles(given, "coordinates");
  // Given coordinates are the data file's, per run (spec section 7.4): a
  // fixed mesh's file, declared with its stored ones, is declared again.
  if (!coordinates_given_ && m.kind == "shared" && m.per == "fixed") {
    if (writer_ == nullptr) throw Error("", "the evaluation is finished");
    writer_->abandon(true);
    writer_.reset();
    writer_ = begin_evaluation(model_, out_path_, true);
  }
  coordinates_ = std::move(v);
  coordinates_given_ = true;
  coordinates_stored_ = false;
  ready_ = false;
}

bool Evaluation::coordinates_available() const {
  return coordinates_given_ || coordinates_stored_;
}

Evaluation::Asked& Evaluation::asked(const std::string& model_id, const Request& r) {
  for (auto& a : asked_) {
    if (a.model == model_id && a.request == r) return a;
  }
  throw Error("", "the model " + model_id + " was not asked for the " + asked_text(r));
}

const Evaluation::Asked* Evaluation::asked_for(const Result& r) const {
  for (const auto& a : asked_) {
    if (a.model != r.model || a.request.output != r.output) continue;
    const Relation& rel = r.relation;
    const bool match = rel.statistic == "std" ? a.request.kind == "std"
                       : rel.statistic == "quantile" && rel.q
                           ? a.request.kind == "quantile" && a.request.key == format_f64_17(*rel.q)
                       : !rel.with_respect_to.empty()
                           ? a.request.kind == "derivative" && a.request.key == rel.with_respect_to
                           : a.request.kind == "values";
    if (match) return &a;
  }
  return nullptr;
}

void Evaluation::ready() {
  ready_ = false;   // a refused ready exposes no models and no requests
  const Schema& s = model_.schema();
  for (const auto& p : s.parameters) {
    if (parameters_.count(p.name) == 0) throw Error("E2", "the input " + p.name + " is missing", p.name);
  }
  for (const auto& a : s.arrays) {
    if (parameters_.count(a.name) == 0) throw Error("E2", "the input " + a.name + " is missing", a.name);
  }
  for (const auto& l : s.labels) {
    if (label_codes_.count(l.name) == 0) throw Error("E2", "the input " + l.name + " is missing", l.name);
  }
  // Inputs outside the range a model was fitted on are evaluated, and reported.
  warnings_.clear();
  // Rows with a value outside [lower, upper]: one value of a parameter per
  // row, `width` values of an array.
  auto outside = [&](const std::string& name, const std::optional<double>& lower,
                     const std::optional<double>& upper, std::int64_t width) {
    if (!lower || !upper) return;
    const Column& c = parameters_.at(name);
    std::vector<char> row_out(static_cast<std::size_t>(rows_), 0);
    std::int64_t values = 0;
    auto mark = [&](std::size_t i, bool out) {
      if (!out) return;
      ++values;
      row_out[i / static_cast<std::size_t>(width)] = 1;
    };
    if (c.dtype == DType::Int64) {
      const std::vector<std::int64_t> v = integers(c);
      for (std::size_t i = 0; i < v.size(); ++i) {
        mark(i, compare_int64(v[i], *lower) < 0 || compare_int64(v[i], *upper) > 0);
      }
    } else {
      const std::vector<double> v = doubles(c, name);
      for (std::size_t i = 0; i < v.size(); ++i) mark(i, v[i] < *lower || v[i] > *upper);
    }
    std::int64_t rows = 0;
    for (const char r : row_out) rows += r;
    if (rows == 0) return;
    std::string what = std::to_string(rows) + " of " + std::to_string(rows_) + " rows";
    if (width > 1) what += " (" + std::to_string(values) + (values == 1 ? " value)" : " values)");
    warnings_.push_back("W4: " + name + " is outside the model's domain [" + format_f64(*lower) + ", " +
                        format_f64(*upper) + "] in " + what);
  };
  for (const auto& p : s.parameters) outside(p.name, p.lower, p.upper, 1);
  for (const auto& a : s.arrays) outside(a.name, a.lower, a.upper, a.length);
  // A shared mesh's stored coordinates, for every row, when none are given.
  if (!coordinates_given_ && s.mesh.kind == "shared" && s.mesh.per == "fixed") {
    const auto all = Selection::all();
    std::vector<double> pts(checked_count("coordinates", 8, {s.mesh.n_nodes, s.mesh.axes}));
    model_.read("coordinates", all, all, DType::Float64, pts.data(), pts.size() * 8);
    coordinates_.clear();
    coordinates_.reserve(checked_count("coordinates", 8, {rows_, s.mesh.n_nodes, s.mesh.axes}));
    for (std::int64_t i = 0; i < rows_; ++i) coordinates_.insert(coordinates_.end(), pts.begin(), pts.end());
    coordinates_stored_ = true;
  }
  // What each model is asked for: its results' values, spreads, quantiles
  // and derivatives, and computed coordinates.
  asked_.clear();
  requests_.clear();
  order_.clear();
  // axes: the answer's axes after rows, none for a scalar.
  auto ask = [&](const std::string& model, const Request& r, const std::vector<std::int64_t>& axes) {
    for (const auto& a : asked_) {
      if (a.model != model || !(a.request == r)) continue;
      // One answer cannot be read in two shapes (a scalar and a field, or
      // nodes and nodes x axes of the same product, say).
      if (!same_axes(a.axes, axes)) {
        throw Error("E17", "the model " + model + "'s output " + r.output + " is read with " +
                               extents(a.axes) + " and with " + extents(axes) + " values per row", model);
      }
      return;
    }
    // Refuse an impossible answer before dispatch, including the product
    // compared in answer(). The caller chooses the value type.
    std::int64_t per_row = 1;
    for (const auto x : axes) per_row *= x;   // nodes x axes checked by the caller
    checked_count(r.output, 1, {rows_, per_row});
    if (requests_.count(model) == 0) order_.push_back(model);
    requests_[model].push_back(r);
    Asked a;
    a.model = model;
    a.request = r;
    a.per_row = per_row;
    a.axes = axes;
    asked_.push_back(std::move(a));
  };
  for (const char* where : {"scalar", "node", "cell"}) {
    for (const auto& r : s.results) {
      if (r.where != where || r.model.empty()) continue;
      Request q;
      q.output = r.output;
      const Relation& rel = r.relation;
      if (rel.statistic == "std") {
        q.kind = "std";
      } else if (rel.statistic == "quantile" && rel.q) {
        q.kind = "quantile";
        q.key = format_f64_17(*rel.q);
      } else if (!rel.with_respect_to.empty()) {
        q.kind = "derivative";
        q.key = rel.with_respect_to;
      } else {
        q.kind = "values";
      }
      // A scalar's derivative with respect to node position is one answer,
      // (row, node, axis), whichever axes its results declare (spec
      // section 7.3); each result takes its axis on finish.
      if (rel.with_respect_to == "coordinates") {
        coordinate_axis(r, s.mesh);
        checked_count(r.name, 8, {s.mesh.n_nodes, s.mesh.axes});
        ask(r.model, q, {s.mesh.n_nodes, s.mesh.axes});
        continue;
      }
      if (r.where == "scalar") {
        ask(r.model, q, {});
      } else {
        ask(r.model, q, {r.where == "node" ? s.mesh.n_nodes : s.mesh.n_cells});
      }
    }
  }
  if (!s.mesh.coordinate_model.empty()) {
    checked_count("coordinates", 8, {s.mesh.n_nodes, s.mesh.axes});
    ask(s.mesh.coordinate_model, Request{s.mesh.coordinate_output, "values", ""},
        {s.mesh.n_nodes, s.mesh.axes});
  }
  // Each model exists and can read what it reads.  The core runs none of
  // them: whatever its type, the caller answers every request.
  bool coordinates_read = false;
  for (const auto& id : order_) {
    const Model* m = nullptr;
    for (const auto& candidate : s.models) {
      if (candidate.id == id) m = &candidate;
    }
    if (m == nullptr) throw Error("E17", "a result names the model " + id + ", which does not exist", id);
    if (m->type.empty() || m->inputs.empty()) {
      throw Error("E17", "the model " + id + " must declare its type and inputs", id);
    }
    for (const auto& in : m->inputs) {
      if (in != "coordinates" && !parameters_.count(in) && !label_codes_.count(in)) {
        throw Error("E17", "the model " + id + " names an undeclared input " + in, id);
      }
      if (in == "coordinates" && !coordinates_available()) {
        throw Error("E2", "the model " + id + " reads coordinates, which were not given", id);
      }
      coordinates_read = coordinates_read || in == "coordinates";
    }
    // A legacy nearest model's stored data is format (spec section 7.5,
    // E17), checked as the writer checks it whoever answers: the core
    // computes nothing from it.
    if (m->type == "nearest") {
      NearestLayout nm;
      try {
        nm = nearest_from(model_.model_numbers(id));
      } catch (const Error& e) {
        throw Error(e.rule().empty() ? "E17" : e.rule(), "the model " + id + ": " + e.what(), id);
      }
      check_nearest_inputs(nm, m->inputs, s, id);
      for (const auto& a : asked_) {
        if (a.model != id) continue;
        const std::string problem = nearest_request_problem(nm, a.request.output, a.request.kind, a.per_row);
        if (!problem.empty()) throw Error("E17", "the model " + id + ": " + problem, id);
      }
    }
  }
  if (coordinates_given_ && !coordinates_read) {
    warnings_.push_back(std::string("coordinates were given, but no model that computes these results reads "
                                    "them: the results are computed without them, and the new file's mesh is ") +
                        (s.mesh.coordinate_model.empty()
                             ? "the one given"
                             : "the one the model " + s.mesh.coordinate_model + " computes, not the one given"));
  }
  ready_ = true;
}

std::vector<std::string> Evaluation::models() const {
  return ready_ ? order_ : std::vector<std::string>();
}

const std::vector<Request>& Evaluation::requests(const std::string& model_id) const {
  if (!ready_) throw Error("", "the evaluation is not ready: give the inputs and call ready");
  const auto it = requests_.find(model_id);
  if (it == requests_.end()) throw Error("", "the model " + model_id + " is asked for nothing", model_id);
  return it->second;
}

DType Evaluation::input_dtype(const std::string& name) const {
  if (const auto it = parameters_.find(name); it != parameters_.end()) return it->second.dtype;
  if (label_codes_.count(name)) return DType::Int64;
  if (name == "coordinates" && coordinates_available()) return DType::Float64;
  throw Error("E2", name + " is not an input given to this evaluation", name);
}

std::vector<std::int64_t> Evaluation::input_shape(const std::string& name) const {
  if (name == "coordinates" && coordinates_available()) {
    const Mesh& m = model_.schema().mesh;
    return {rows_, m.n_nodes, m.axes};
  }
  input_dtype(name);
  if (const Array* a = model_.schema().array(name)) return {rows_, a->length};
  return {rows_};
}

const std::vector<unsigned char>& Evaluation::input(const std::string& name) const {
  if (const auto it = parameters_.find(name); it != parameters_.end()) return it->second.bytes;
  auto& bytes = inputs_[name];
  if (const auto it = label_codes_.find(name); it != label_codes_.end()) {
    bytes.resize(it->second.size() * 8);
    if (!bytes.empty()) std::memcpy(bytes.data(), it->second.data(), bytes.size());
    return bytes;
  }
  if (name == "coordinates" && coordinates_available()) {
    bytes.resize(coordinates_.size() * 8);
    if (!bytes.empty()) std::memcpy(bytes.data(), coordinates_.data(), bytes.size());
    return bytes;
  }
  throw Error("E2", name + " is not an input given to this evaluation", name);
}

Evaluation::Asked& Evaluation::counted(const std::string& model_id, const Request& r, std::int64_t count) {
  if (!ready_) throw Error("", "the evaluation is not ready: give the inputs and call ready");
  Asked& a = asked(model_id, r);
  if (count != rows_ * a.per_row) {
    throw Error("E5", "the model " + model_id + " gave " + std::to_string(count) + " values for the " +
                          asked_text(r) + ", not " + std::to_string(rows_ * a.per_row) +
                          " (rows x " + std::to_string(a.per_row) + ")",
                model_id);
  }
  return a;
}

void Evaluation::answer_shape(const std::string& model_id, const Request& r, std::int64_t count, int rank,
                              const std::int64_t* shape) {
  const Asked& a = counted(model_id, r, count);
  std::vector<std::int64_t> expected{rows_};
  expected.insert(expected.end(), a.axes.begin(), a.axes.end());
  check_extents("the model " + model_id + " gave the " + asked_text(r), "rows x " + extents(a.axes),
                expected, rank, shape, model_id);
}

void Evaluation::answer(const std::string& model_id, const Request& r, const Column& given) {
  Asked& a = counted(model_id, r, given.count);
  a.answer = given;   // converted as the writer converts written values, on finish
  a.answered = true;
}

void Evaluation::finish() {
  if (!ready_) throw Error("", "the evaluation is not ready: give the inputs and call ready");
  if (writer_ == nullptr) throw Error("", "the evaluation is finished");
  const Schema& s = model_.schema();
  for (const auto& a : asked_) {
    if (!a.answered) throw Error("", "the model " + a.model + " gave no " + asked_text(a.request), a.model);
  }
  Batch b;
  b.runs = rows_;
  for (const auto& p : s.parameters) b.values[p.name] = parameters_.at(p.name);
  for (const auto& a : s.arrays) b.values[a.name] = parameters_.at(a.name);
  for (const auto& l : s.labels) b.names[l.name] = label_names_.at(l.name);
  for (const auto& r : s.results) {
    const Asked* a = asked_for(r);
    if (a == nullptr) throw Error("E17", r.name + " is computed by no model the file holds", r.name);
    b.values[r.name] = r.relation.with_respect_to == "coordinates"
                           ? axis_of(a->answer, coordinate_axis(r, s.mesh), s.mesh.axes, r.name)
                           : a->answer;
  }
  if (s.mesh.kind == "shared" && (s.mesh.per == "run" || coordinates_given_)) {
    Column source;
    if (!s.mesh.coordinate_model.empty()) {
      source = asked(s.mesh.coordinate_model, Request{s.mesh.coordinate_output, "values", ""}).answer;
    } else if (coordinates_given_) {
      source = Column::of(DType::Float64, coordinates_.data(), static_cast<std::int64_t>(coordinates_.size()));
    } else {
      throw Error("E2", "this model file's geometry changes per run; give coordinates", "coordinates");
    }
    // Geometry is stored as floats: integer coordinates become float64 where exact.
    if (source.dtype != DType::Float32 && source.dtype != DType::Float64) {
      source.bytes = converted(source, DType::Float64, "coordinates");
      source.dtype = DType::Float64;
    }
    const std::int64_t each = s.mesh.n_nodes * s.mesh.axes;
    const std::size_t width = dtype_size(source.dtype) * static_cast<std::size_t>(each);
    for (std::int64_t i = 0; i < rows_; ++i) {
      Geometry g;
      g.n_nodes = s.mesh.n_nodes;
      g.axes = s.mesh.axes;
      g.points.dtype = source.dtype;
      g.points.count = each;
      const auto first = source.bytes.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(i) * width);
      g.points.bytes.assign(first, first + static_cast<std::ptrdiff_t>(width));
      b.run_geometry.push_back(std::move(g));
    }
  }
  std::unique_ptr<Writer> w = std::move(writer_);
  try {
    w->add_runs(b);
    w->close();
  } catch (...) {
    w->abandon(true);
    throw;
  }
}

}  // namespace internal
}  // namespace gamut_core
