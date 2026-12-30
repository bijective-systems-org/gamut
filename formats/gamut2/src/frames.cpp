// Frames and reference values: their validation, which the builder, the
// writer and the reader share, and what is left without them.
#include "frames.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>
#include <variant>

#include "names.hpp"
#include "types.hpp"

namespace gamut_core {
namespace exchange {

namespace {

void need(bool ok, const char* rule, const std::string& message, const std::string& path) {
  if (!ok) throw Error(rule, message, path);
}

std::string quoted(const std::string& s) {
  return s.size() <= kMaxNameBytes ? "\"" + s + "\"" : "a name of " + std::to_string(s.size()) + " bytes";
}

const char* const kPolar[] = {"r", "theta"};

bool cartesian(const std::string& direction) {
  return std::find(std::begin(kComponentAxes), std::end(kComponentAxes), direction) !=
         std::end(kComponentAxes);
}
bool polar(const std::string& direction) {
  return std::find(std::begin(kPolar), std::end(kPolar), direction) != std::end(kPolar);
}

// "its x axis" and the like, for messages.
std::string axis_of(std::size_t k) { return std::string("its ") + kComponentAxes[k] + " axis"; }

std::string listed(const std::vector<std::string>& names) {
  std::string out;
  for (const std::string& n : names) out += (out.empty() ? "\"" : ", \"") + n + "\"";
  return out;
}

// --- numbers -----------------------------------------------------------------

// The values of a constant or a quantity of one value per row, one row after
// another, whatever their type.
class Column {
 public:
  explicit Column(const Quantity& q)
      : constant_(q.association == Association::Constant), all_present_(q.reasons.empty()),
        reasons_(q.reasons),
        values_(q.values.visit([](const auto& values) -> Values {
          using T = typename std::decay_t<decltype(values)>::value_type;
          return Values(std::in_place_type<Window<T>>, values);
        })) {}

  bool constant() const { return constant_; }
  std::optional<double> at(std::size_t row) {
    const std::size_t i = constant_ ? 0 : row;
    if (!all_present_ && reasons_.at(i) != kPresent) return std::nullopt;
    return std::visit([&](auto& values) { return static_cast<double>(values.at(i)); }, values_);
  }

 private:
  using Values = std::variant<Window<double>, Window<float>, Window<std::int64_t>>;
  bool constant_, all_present_;
  Window<std::uint8_t> reasons_;
  Values values_;
};

// One axis of a frame over the rows.
struct AxisColumns {
  bool same = false;
  std::vector<Column> parts;   // x, y and z of the parent, or none

  bool stated() const { return same || !parts.empty(); }
  bool constant() const { return parts.empty() || parts.front().constant(); }
};

double dot(const AxisNumbers& a, const AxisNumbers& b) {
  return (a[0] * b[0] + a[1] * b[1]) + a[2] * b[2];
}

// Written so that no NaN, as of an infinite square less another, passes.
bool close(double value, double want) { return std::fabs(value - want) <= kAxisTolerance; }

void check_rows_of(const Study& study, const Frame& f, const Vectors& vectors) {
  std::array<AxisColumns, 3> axes;
  bool any = false, varies = false;
  for (std::size_t k = 0; k < 3; ++k) {
    axes[k].same = f.axes[k] == kSameAsParent;
    if (f.axes[k].empty() || axes[k].same) continue;
    // A study being built may not have all of it yet.
    const auto found = vectors.find(f.axes[k]);
    if (found == vectors.end()) continue;
    std::array<const Quantity*, 3> by = {};
    for (const Quantity* q : found->second) {
      for (std::size_t c = 0; c < 3; ++c) {
        if (q->component.axis == kComponentAxes[c]) by[c] = q;
      }
    }
    // A component can also be declared before its values are there.
    if (std::any_of(by.begin(), by.end(), [&](const Quantity* q) {
          return q == nullptr || q->values.size() < (q->association == Association::Constant ? 1 : study.rows.size());
        })) {
      continue;
    }
    for (const Quantity* q : by) axes[k].parts.emplace_back(*q);
    any = true;
    varies = varies || !axes[k].constant();
  }
  if (!any) return;
  const auto numbers = [&](std::size_t row, bool constants) {
    FrameAxes out;
    for (std::size_t k = 0; k < 3; ++k) {
      if (!axes[k].stated() || (constants && !axes[k].constant())) continue;
      AxisNumbers v = {};
      if (axes[k].same) {
        v[k] = 1.0;
        out[k] = v;
        continue;
      }
      bool whole = true;
      for (std::size_t c = 0; c < 3; ++c) {
        const std::optional<double> x = axes[k].parts[c].at(row);
        whole = whole && x.has_value();
        v[c] = x.value_or(0.0);
      }
      if (whole) out[k] = v;
    }
    return out;
  };
  // What holds for every row, and with no rows too, first.
  check_frame_axes(f, numbers(0, true), "");
  if (!varies) return;
  Window<std::int64_t> ids(study.rows);
  for (std::size_t r = 0; r < study.rows.size(); ++r) {
    const FrameAxes here = numbers(r, false);
    try {
      check_frame_axes(f, here, "");
    } catch (const Error&) {
      // Again with the row, which only a refusal needs.
      check_frame_axes(f, here, "row ID " + internal::format_i64(ids.at(r)));
      throw;
    }
  }
}

[[noreturn]] void refuse_radius(const std::string& path) {
  throw Error("X7", path + ": the coordinate r is a distance from the cylindrical axis and never negative",
              path);
}

template <class T>
void check_no_negative_radius(const T* values, std::size_t n, const std::string& path) {
  // A missing value is NaN, which isless compares without a floating-point flag.
  if (std::any_of(values, values + n, [](T v) { return std::isless(v, T(0)); })) refuse_radius(path);
}

// --- declarations --------------------------------------------------------------

// In a study whose names each come with one call: whether another thing has the name that is waited for, so
// that nothing can bring it any more.
void check_still_free(const Study& study, const std::string& name, const std::string& what, const std::string& path) {
  need(!names_object(study, name), "X3",
       what + " is " + quoted(name) + ", which is the name of a mesh, a label, an axis, a frame or pairs of points", path);
}

// The origin or an axis of a frame: `name` is a vector whose components are
// numbers of the study or of a row, given in the parent.
void check_frame_vector(const Frame& f, const std::string& name, const std::string& what,
                        bool direction, const Study& study, const Vectors& vectors, Named named) {
  if (name.empty() || name == kSameAsParent) return;
  const std::string path = frame_path(f.name);
  const auto found = vectors.find(name);
  if (found == vectors.end()) {
    // One that is a quantity will not become a vector by itself.
    need(named == Named::Later || (named == Named::Whole && study.find_quantity(name) == nullptr), "X3",
         path + ": " + what + " is " + quoted(name) + ", and the study has no vector of that name" +
             (study.find_quantity(name) != nullptr ? ", only a quantity" : ""),
         path);
    if (named != Named::Whole) return;
    check_still_free(study, name, path + ": " + what, path);
    for (const char* axis : kComponentAxes) {   // the names that its columns will have
      const std::string column = name + "_" + axis;
      need(!names_object(study, column), "X3",
           path + ": " + what + " is " + quoted(name) + ", a vector, and " + quoted(column) + " is something of its own. Give " + quoted(name) +
               " as one, with \"vector\": [\"x\", \"y\", \"z\"] and \"frame\": " + quoted(f.parent),
           path);
    }
    return;
  }
  std::set<std::string> along;
  for (const Quantity* q : found->second) {
    const std::string qp = quantity_path(q->name);
    need(one_per_row(*q), "X3",
         path + ": " + what + " is the vector " + quoted(name) + ", and " + qp + " in it is " +
             quantity_description(*q) + "; it needs one value for the study or one per row",
         path);
    need(q->component.frame == f.parent, "X3",
         path + ": " + what + " is the vector " + quoted(name) + ", which is given in the frame " +
             quoted(q->component.frame) + "; it is given in the parent, " + quoted(f.parent),
         path);
    need(cartesian(q->component.axis), "X3",
         path + ": " + what + " is the vector " + quoted(name) + ", and " + qp + " in it is along " +
             quoted(q->component.axis) + "; its components are along x, y and z, without a minus sign",
         path);
    along.insert(q->component.axis);
    need(!direction || q->units == "1", "X9",
         path + ": " + what + " is the vector " + quoted(name) + " in " + quoted(q->units) +
             "; a direction has the units \"1\"",
         path);
  }
  need(!direction || along.size() == 3 || named == Named::Later, "X3",
       path + ": " + what + " is the vector " + quoted(name) +
           ", which does not have all of x, y and z; a direction needs them",
       path);
}

void check_parents(const Study& study, Named named) {
  std::map<std::string, const Frame*> at;
  for (const Frame& f : study.frames) at.emplace(f.name, &f);
  std::set<std::string> settled;   // leads to a frame without a parent
  for (const Frame& f : study.frames) {
    std::set<std::string> way;
    const Frame* p = &f;
    while (p != nullptr && settled.count(p->name) == 0) {
      const std::string path = frame_path(p->name);
      need(way.insert(p->name).second, "X3",
           path + ": its parents lead back to it; they end at a frame without a parent", path);
      if (p->parent.empty()) break;
      const auto next = at.find(p->parent);
      need(next != at.end() || named == Named::Later, "X3",
           path + " has the parent " + quoted(p->parent) + ", which is not a frame of the study",
           path);
      p = next == at.end() ? nullptr : next->second;
    }
    settled.insert(way.begin(), way.end());
  }
}

// What a quantity was made with.
void check_reference_values(const Quantity& q, const Study& study, const std::map<std::string, const Quantity*>& quantities,
                            const Vectors& vectors, Named named) {
  if (q.reference_values.empty()) return;
  const std::string path = quantity_path(q.name);
  // Room for the attributes that say the rest.
  need(q.reference_values.size() <= kMaxObjectAttributes - 64, "X11",
       path + " has " + std::to_string(q.reference_values.size()) +
           " reference values; an object has at most " + std::to_string(kMaxObjectAttributes) +
           " attributes",
       path);
  static const std::vector<std::string> words = {"area", "length", "dynamic_pressure", "density",
                                                 "speed", "pressure", "temperature", "moment_center"};
  for (const auto& [word, name] : q.reference_values) {
    check_name(word, path);
    if (!(word.size() > 4 && word.compare(0, 4, "own_") == 0) &&
        std::find(words.begin(), words.end(), word) == words.end()) {
      throw Error("X3", path + ": unknown reference word " + quoted(word) + ". Use one of " + listed(words) +
                            ". For a reference of your own, prefix its word with \"own_\", as in \"own_span\". "
                            "Give the name of the value in the study.",
                  path);
    }
    const std::string what = path + ": its reference value " + quoted(word) + " is " + quoted(name);
    const auto found = quantities.find(name);
    const Quantity* one = found == quantities.end() ? nullptr : found->second;
    need(name != q.name && (one != nullptr || q.component.vector.empty() || name != q.component.vector), "X3",
         what + ", which is itself", path);
    std::vector<const Quantity*> parts;
    if (one != nullptr) {
      parts.push_back(one);
    } else if (const auto vector = vectors.find(name); vector != vectors.end()) {
      parts = vector->second;
    } else {
      check_name(name, path);
      need(named == Named::Later || (named == Named::Whole && q.association != Association::Constant), "X3",
           what + ", which is no " + (q.association == Association::Constant ? "" : "constant, quantity or ") + "vector of the study" +
               (q.association == Association::Constant ? " and no constant; a constant is made with constants" : ""), path);
      if (named == Named::Whole) check_still_free(study, name, what, path);
    }
    for (const Quantity* p : parts) {
      const std::string kind = p->name == name ? quantity_description(*p)
                                               : "a vector with " + quoted(p->name) + ", " +
                                                     quantity_description(*p);
      need(one_per_row(*p), "X3",
           what + ", " + kind + "; a reference value is one for the study or one per row", path);
      need(q.association != Association::Constant || p->association == Association::Constant, "X3",
           what + ", " + kind + ", and " + path + " is a constant; a constant is made with constants",
           path);
    }
  }
}

}  // namespace

bool uses_frames(const Study& study) {
  return !study.frames.empty() ||
         std::any_of(study.supports.begin(), study.supports.end(),
                     [](const Support& s) { return !s.frame.empty() || !s.directions.empty(); }) ||
         std::any_of(study.quantities.begin(), study.quantities.end(), [](const Quantity& q) {
           return !q.component.frame.empty() || !q.reference_values.empty();
         });
}

void check_frame_axes(const Frame& f, const FrameAxes& axes, const std::string& where) {
  // Asked for every row, so a message is made only for a refusal.
  const auto refuse = [&](const std::string& what) {
    const std::string path = frame_path(f.name);
    throw Error("X7", path + (where.empty() ? "" : ", " + where) + ": " + what, path);
  };
  const auto name = [&](std::size_t k) {
    return axis_of(k) + (f.axes[k] == kSameAsParent || f.axes[k].empty() ? "" : ", " + quoted(f.axes[k]) + ",");
  };
  for (std::size_t k = 0; k < 3; ++k) {
    if (!axes[k] || close(dot(*axes[k], *axes[k]), 1.0)) continue;
    const AxisNumbers& a = *axes[k];
    refuse(name(k) + " has the length " + shown(std::hypot(a[0], a[1], a[2])) +
           "; the direction of an axis has the length 1");
  }
  for (std::size_t i = 0; i < 3; ++i) {
    for (std::size_t k = i + 1; k < 3; ++k) {
      if (!axes[i] || !axes[k]) continue;
      const double d = dot(*axes[i], *axes[k]);
      if (close(d, 0.0)) continue;
      refuse(std::string("its ") + kComponentAxes[i] + " and " + kComponentAxes[k] +
             " axes are not perpendicular; the product of the two directions is " + shown(d) + " and not 0");
    }
  }
  if (!axes[0] || !axes[1] || !axes[2]) return;
  const AxisNumbers &x = *axes[0], &y = *axes[1], &z = *axes[2];
  const AxisNumbers cross = {y[1] * z[2] - y[2] * z[1], y[2] * z[0] - y[0] * z[2],
                             y[0] * z[1] - y[1] * z[0]};
  // Of three axes that passed the rest it is near 1 or -1.
  if (!(dot(x, cross) > 0.0)) {
    refuse("its axes are left-handed, and every frame is right-handed: z is along x cross y");
  }
}

void check_frame_numbers(const Study& study) {
  if (study.frames.empty()) return;
  const Vectors vectors = vectors_of(study);
  for (const Frame& f : study.frames) check_rows_of(study, f, vectors);
}

void check_frame_numbers(const Study& study, const std::string& vector) {
  if (vector.empty() || study.frames.empty()) return;
  const auto has = [&](const Frame& f) {
    return std::find(f.axes.begin(), f.axes.end(), vector) != f.axes.end();
  };
  if (std::none_of(study.frames.begin(), study.frames.end(), has)) return;
  const Vectors vectors = vectors_of(study);
  for (const Frame& f : study.frames) {
    if (has(f)) check_rows_of(study, f, vectors);
  }
}

void check_frame_declared(const Frame& f) {
  const std::string path = frame_path(f.name);
  check_name(f.name, path);
  if (!f.parent.empty()) check_name(f.parent, path);
  const bool placed = !f.origin.empty() ||
                      std::any_of(f.axes.begin(), f.axes.end(), [](const std::string& a) { return !a.empty(); });
  need(!placed || !f.parent.empty(), "X2",
       path + " has an origin or axes and no parent; they are given in the frame that is its parent",
       path);
  const auto vector = [&](const std::string& name) {
    if (!name.empty() && name != kSameAsParent) check_name(name, path);
  };
  vector(f.origin);
  for (const std::string& a : f.axes) vector(a);
  need(f.cylindrical_axis.empty() || cartesian(f.cylindrical_axis), "X2",
       path + " has the cylindrical axis " + quoted(f.cylindrical_axis) + "; it is x, y or z", path);
}

void check_frames(const Study& study, Named named) {
  const bool made = std::any_of(study.quantities.begin(), study.quantities.end(),
                                [](const Quantity& q) { return !q.reference_values.empty(); });
  if (study.frames.empty() && !made) return;
  const Vectors vectors = vectors_of(study);
  for (const Frame& f : study.frames) {
    check_frame_declared(f);
    check_frame_vector(f, f.origin, "its origin", false, study, vectors, named);
    for (std::size_t k = 0; k < 3; ++k) {
      check_frame_vector(f, f.axes[k], axis_of(k), true, study, vectors, named);
    }
  }
  check_parents(study, named == Named::Whole ? Named::Later : named);
  std::map<std::string, const Quantity*> quantities;
  for (const Quantity& q : study.quantities) quantities.emplace(q.name, &q);
  for (const Quantity& q : study.quantities) check_reference_values(q, study, quantities, vectors, named);
}

void check_frames_about(const Study& study, const std::string& name, Named named) {
  std::map<std::string, const Quantity*> quantities;   // those that are asked for alone
  Vectors vectors;
  const auto find = [&](const std::string& wanted) {
    if (wanted.empty() || wanted == kSameAsParent) return;
    if (const Quantity* q = study.find_quantity(wanted)) {
      quantities.emplace(wanted, q);
    } else if (std::vector<const Quantity*> parts = named_by(study, wanted); !parts.empty()) {
      vectors.emplace(wanted, std::move(parts));
    }
  };
  for (const Frame& f : study.frames) {
    const auto about = [&](const std::string& part) {
      return !part.empty() && name.compare(0, part.size(), part) == 0 && (name.size() == part.size() || name[part.size()] == '_');
    };
    if (!about(f.origin) && std::none_of(f.axes.begin(), f.axes.end(), about)) continue;
    find(f.origin);
    for (const std::string& axis : f.axes) find(axis);
    check_frame_vector(f, f.origin, "its origin", false, study, vectors, named);
    for (std::size_t k = 0; k < 3; ++k) check_frame_vector(f, f.axes[k], axis_of(k), true, study, vectors, named);
  }
  for (const Quantity& q : study.quantities) {
    if (q.reference_values.empty()) continue;
    const auto names = [&](const auto& entry) { return entry.second == name; };
    if (q.name != name && q.component.vector != name &&
        std::none_of(q.reference_values.begin(), q.reference_values.end(), names)) {
      continue;
    }
    for (const auto& entry : q.reference_values) find(entry.second);
    check_reference_values(q, study, quantities, vectors, named);
  }
}

void check_placement_declared(const Support& s) {
  const std::string path = support_path(s.name);
  if (s.frame.empty() && s.directions.empty()) return;
  need(!s.frame.empty() && !s.directions.empty(), "X2",
       path + (s.frame.empty() ? " names its coordinates and no frame" : " names a frame and not its coordinates") +
           "; coordinates are those of a frame, so both are given or neither",
       path);
  check_name(s.frame, path);
  const std::vector<std::string>& d = s.directions;
  const bool radial = std::find(d.begin(), d.end(), "r") != d.end();
  // x, y and z as they follow each other, or r with at most one of them.
  const bool form =
      radial ? d.size() == 1 || (d.size() == 2 && d[0] == "r" && cartesian(d[1]))
             : std::all_of(d.begin(), d.end(), cartesian) &&
                   std::adjacent_find(d.begin(), d.end(), [](const std::string& a, const std::string& b) {
                     return a >= b;
                   }) == d.end();
  need(form, "X2",
       path + " has the coordinates " + quoted(join_names(d)) +
           "; they are of x, y and z in this order, or r, alone or followed by the cylindrical axis of the frame. Put "
           "the columns of the points in that order",
       path);
  need(d.size() == s.dimensions, "X5",
       path + " names " + std::to_string(d.size()) + " coordinates and its points have " +
           std::to_string(s.dimensions),
       path);
}

void check_placement(const Study& study, const Support& s) {
  if (s.frame.empty()) return;
  const std::string path = support_path(s.name);
  const Frame* f = study.find_frame(s.frame);
  need(f != nullptr, "X3", path + " is in the frame " + quoted(s.frame) + ", which the study does not have",
       path);
  if (std::find(s.directions.begin(), s.directions.end(), "r") == s.directions.end()) return;
  need(!f->cylindrical_axis.empty(), "X3",
       path + " has the coordinate r, and " + frame_path(f->name) +
           " does not say which of its axes r is the distance from (cylindrical_axis)",
       path);
  for (const std::string& d : s.directions) {
    need(d == "r" || d == f->cylindrical_axis, "X3",
         path + " has the coordinates " + quoted(join_names(s.directions)) + ", and with r goes only " +
             f->cylindrical_axis + ", the cylindrical axis of " + quoted(f->name),
         path);
  }
}

void check_framed_direction(const Study& study, const Quantity& q) {
  const Component& c = q.component;
  const std::string path = quantity_path(q.name);
  need(!c.axis.empty(), "X2",
       path + " names a frame and no direction of it; give both or neither", path);
  const std::string direction = unsigned_direction(c.axis);
  need(cartesian(direction) || polar(direction), "X2",
       path + " is along " + quoted(c.axis) +
           "; a direction of a frame is x, y, z, r or theta, or one of these after a minus sign",
       path);
  const Frame* f = study.find_frame(c.frame);
  need(f != nullptr, "X3",
       path + " is along " + c.axis + " of the frame " + quoted(c.frame) + ", which the study does not have",
       path);
  if (cartesian(direction)) return;
  need(q.association == Association::Node || q.association == Association::Cell, "X3",
       path + " is " + quantity_description(q) + " along " + c.axis +
           ", which points another way at each place, so only a field can be along it",
       path);
  need(!f->cylindrical_axis.empty(), "X3",
       path + " is along " + c.axis + ", and " + frame_path(f->name) +
           " does not say which of its axes r and theta are about (cylindrical_axis)",
       path);
}

std::string unsigned_direction(const std::string& direction) {
  return !direction.empty() && direction[0] == '-' ? direction.substr(1) : direction;
}

std::string coordinate_name(const Support& s, std::size_t k) {
  return s.directions.empty() ? std::string(kComponentAxes[k]) : s.directions[k];
}

bool first_coordinates(const Support& s) {
  for (std::size_t k = 0; k < s.directions.size(); ++k) {
    if (s.directions[k] != kComponentAxes[k]) return false;
  }
  return true;
}

std::string coordinate_names(const Support& s) {
  return s.directions.empty() ? join_names({kComponentAxes, kComponentAxes + s.dimensions})
                              : join_names(s.directions);
}

bool is_radius(const Study& study, const Quantity& q) {
  if (q.component.axis != "r" || !q.component.frame.empty()) return false;
  const Support* s = study.find_support(q.support);
  return s != nullptr && s->position_fields() && s->position_vector == q.component.vector;
}

void check_radii(const double* values, std::size_t n, const std::string& path) {
  check_no_negative_radius(values, n, path);
}
void check_radii(const float* values, std::size_t n, const std::string& path) {
  check_no_negative_radius(values, n, path);
}
void check_radii(const std::int64_t* values, std::size_t n, const std::string& path) {
  if (std::any_of(values, values + n, [](std::int64_t v) { return v < 0; })) refuse_radius(path);
}

Vectors vectors_of(const Study& study) {
  Vectors out;
  for (const Quantity& q : study.quantities) {
    if (!q.component.vector.empty()) out[q.component.vector].push_back(&q);
  }
  return out;
}

std::string made_with(const Quantity& q) {
  std::string out;
  for (const auto& [word, name] : q.reference_values) {
    out += (out.empty() ? "" : ", ") + word + " " + quoted(name);
  }
  return out.empty() ? "none" : out;
}

std::vector<const Quantity*> named_by(const Study& study, const std::string& name) {
  std::vector<const Quantity*> out;
  if (name.empty()) return out;
  if (const Quantity* q = study.find_quantity(name)) return {q};
  for (const Quantity& q : study.quantities) {
    if (q.component.vector == name) out.push_back(&q);
  }
  return out;
}

Partner partner(const Quantity& column, const Study& first, const Study& second) {
  const Quantity* named = second.find_quantity(column.name);
  const Component& c = column.component;
  if (c.vector.empty()) return {named, false};
  for (const Quantity* q : named_by(second, c.vector)) {
    if (q->component.vector != c.vector || unsigned_direction(q->component.axis) != unsigned_direction(c.axis)) continue;
    if (named != nullptr) return {named, named != q};
    return {q, first.find_quantity(q->name) != nullptr};
  }
  return {named, false};
}

std::set<std::string> directions_of(const Study& study, const std::string& name) {
  std::set<std::string> directions;
  for (const Quantity* q : named_by(study, name)) directions.insert(q->component.axis);
  return directions;
}

std::string effective_frame(const Study& study, const Quantity& q) {
  if (q.component.empty() || !q.component.frame.empty()) return q.component.frame;
  const Support* s = study.find_support(q.support);
  return s == nullptr ? std::string() : s->frame;
}

const Frame& root_of(const Study& study, const std::string& frame) {
  const Frame* f = study.find_frame(frame);
  while (!f->parent.empty()) f = study.find_frame(f->parent);
  return *f;
}

namespace {

// Follows what one thing says to all that it depends on.
class Reach {
 public:
  explicit Reach(const Study& study, const Quantity* from = nullptr, References* names = nullptr)
      : study_(study), from_(from), names_(names) {}

  void place(const std::string& name) {
    for (const Frame* f = study_.find_frame(name); f != nullptr && frames_.insert(f->name).second; f = study_.find_frame(f->parent)) {
      take(f->origin, ReferenceKind::Position);
      for (const std::string& axis : f->axes) take(axis);
    }
  }
  void follow(const Quantity& q) { open_.push_back(&q); }
  std::set<std::string> all() {
    while (!open_.empty()) {
      const Quantity& x = *open_.back();
      open_.pop_back();
      if (!followed_.insert(&x).second) continue;
      for (const auto& [word, name] : x.reference_values) {
        take(name, word == "moment_center" ? ReferenceKind::Position : ReferenceKind::Value);
      }
      place(x.component.frame);
      if (const Support* s = study_.find_support(x.support)) place(s->frame);
      // A deviation is of its value, and a derivative also with respect to another.
      for (const std::string* name : {&x.relation.of, &x.relation.with_respect_to}) {
        if (const Quantity* of = study_.find_quantity(*name)) follow(*of);
      }
    }
    return std::move(out_);
  }

 private:
  void take(const std::string& name, ReferenceKind kind = ReferenceKind::Value) {
    if (name.empty() || name == kSameAsParent) return;
    if (names_) names_->emplace(name, kind);
    for (const Quantity* part : named_by(study_, name)) {
      if (part != from_ && out_.insert(part->name).second) follow(*part);
    }
  }

  const Study& study_;
  const Quantity* from_;
  References* names_;
  std::set<std::string> out_, frames_;
  std::set<const Quantity*> followed_;
  std::vector<const Quantity*> open_;   // whose own words are still to be followed
};

}  // namespace

std::vector<const Frame*> frames_in_use(const Study& study) {
  std::set<const Frame*> seen;
  std::vector<const Frame*> frames;
  const auto visit = [&](const std::string& name) {
    if (name.empty()) return;
    for (const Frame* f = study.find_frame(name); f && seen.insert(f).second; f = study.find_frame(f->parent)) {
      frames.push_back(f);
    }
  };
  for (const Support& s : study.supports) visit(s.frame);
  for (const Quantity& q : study.quantities) visit(q.component.frame);
  return frames;
}

References references_of(const Study& study, const Quantity& q) {
  References names;
  Reach reach(study, &q, &names);
  reach.follow(q);
  reach.all();
  return names;
}

References references_of(const Study& study, const Support& s) {
  References names;
  Reach reach(study, nullptr, &names);
  reach.place(s.frame);
  reach.all();
  return names;
}

std::set<std::string> depends_on(const Study& study, const Quantity& q) {
  Reach reach(study, &q);
  for (const Frame& f : study.frames) {
    const auto part = [&](const std::string& name) { return !name.empty() && (name == q.name || name == q.component.vector); };
    if (part(f.origin) || std::any_of(f.axes.begin(), f.axes.end(), part)) reach.place(f.name);
  }
  reach.follow(q);
  return reach.all();
}

std::set<std::string> depends_on(const Study& study, const Support& s) {
  Reach reach(study);
  reach.place(s.frame);
  return reach.all();
}

double relative_difference(const std::vector<double>& a, const std::vector<double>& b) {
  // Scale both vectors together before subtraction. Either norm, or the
  // difference itself, can overflow even when every component is finite.
  double scale = 0;
  for (std::size_t k = 0; k < a.size(); ++k) {
    scale = std::max(scale, std::max(std::fabs(a[k]), std::fabs(b[k])));
  }
  if (scale == 0) return 0;
  double apart = 0, first = 0, second = 0;
  for (std::size_t k = 0; k < a.size(); ++k) {
    const double x = a[k] / scale, y = b[k] / scale;
    apart = std::hypot(apart, x - y);
    first = std::hypot(first, x);
    second = std::hypot(second, y);
  }
  return apart / std::max(first, second);
}

bool same_but_rounded(const std::vector<double>& a, const std::vector<double>& b) {
  return relative_difference(a, b) <= kRounding;
}

bool one_per_row(const Quantity& q) {
  return q.association == Association::Constant || (q.association == Association::Row && q.axes.empty());
}

bool names_framed_vector(const Study& study, const std::string& name) {
  return std::any_of(study.quantities.begin(), study.quantities.end(), [&](const Quantity& q) {
    return !q.component.frame.empty() && q.component.vector == name;
  });
}

void add_frame(Study& study, Frame f) {
  check_unused(study, f.name, frame_path(f.name));
  check_frame_declared(f);
  study.frames.push_back(std::move(f));
  try {
    check_frames(study, Named::Later);
    check_rows_of(study, study.frames.back(), vectors_of(study));
  } catch (...) {
    study.frames.pop_back();
    throw;
  }
}

void set_support_frame(Study& study, const std::string& support, const std::string& frame,
                       const std::vector<std::string>& directions) {
  const auto at = std::find_if(study.supports.begin(), study.supports.end(),
                               [&](const Support& s) { return s.name == support; });
  need(at != study.supports.end(), "X3", "the study has no support " + quoted(support),
       support_path(support));
  std::string next_frame = frame;
  std::vector<std::string> next_directions = directions;
  std::swap(at->frame, next_frame);
  std::swap(at->directions, next_directions);
  try {
    check_placement_declared(*at);
    check_placement(study, *at);
    // The fields on it are along the coordinates by their names.
    check_components(study);
    if (std::find(directions.begin(), directions.end(), "r") != directions.end()) {
      at->points.each_block([&](std::size_t first, const double* points, std::size_t n) {
        check_points(*at, points, first, n);
      });
      for (const Quantity& q : study.quantities) {
        if (!is_radius(study, q) || q.support != support) continue;
        q.values.visit([&](const auto& values) {
          values.each_block([&](std::size_t, const auto* block, std::size_t n) {
            check_radii(block, n, quantity_path(q.name));
          });
        });
      }
    }
  } catch (...) {
    std::swap(at->frame, next_frame);
    std::swap(at->directions, next_directions);
    throw;
  }
}

void set_reference_values(Study& study, const std::string& name, const ReferenceValues& values) {
  std::vector<Quantity*> on;
  for (Quantity& q : study.quantities) {
    if (q.name == name) on = {&q};
  }
  if (on.empty()) {
    for (Quantity& q : study.quantities) {
      if (!name.empty() && q.component.vector == name) on.push_back(&q);
    }
  }
  need(!on.empty(), "", "the study has no quantity or vector " + quoted(name), "");
  std::vector<ReferenceValues> next(on.size(), values);
  const auto exchange = [&] {
    for (std::size_t k = 0; k < on.size(); ++k) on[k]->reference_values.swap(next[k]);
  };
  exchange();
  try {
    check_components(study);
    check_frames_about(study, name, Named::Later);
  } catch (...) {
    exchange();
    throw;
  }
}

bool component_without_frames(const Study& study, const Quantity& q) {
  const Component& c = q.component;
  if (c.vector.empty()) return false;
  const Support* s = study.find_support(q.support);
  if (s == nullptr) return false;
  if (!c.frame.empty() && c.frame != s->frame) return false;
  if (!first_coordinates(*s)) return false;
  for (std::size_t k = 0; k < s->dimensions; ++k) {
    if (c.axis == kComponentAxes[k]) return true;
  }
  return false;
}

std::vector<std::string> frames_left_out(const Study& study) {
  std::vector<std::string> out, frames, supports, plain, made;
  for (const Frame& f : study.frames) frames.push_back(f.name);
  for (const Support& s : study.supports) {
    if (!s.frame.empty()) supports.push_back(s.name);
  }
  for (const Quantity& q : study.quantities) {
    if (!q.component.empty() && !component_without_frames(study, q)) plain.push_back(q.name);
    if (!q.reference_values.empty()) made.push_back(q.name);
  }
  if (!frames.empty()) out.push_back("the frames " + listed(frames));
  if (!supports.empty()) {
    out.push_back("which frame the points of these are in, and which of its coordinates they have: " +
                  listed(supports));
  }
  if (!plain.empty()) {
    out.push_back("the direction of these, which the file has as plain quantities: " + listed(plain));
  }
  if (!made.empty()) out.push_back("the reference values of " + listed(made));
  return out;
}

void leave_out_frames(Study& study) {
  if (!uses_frames(study)) return;
  for (Quantity& q : study.quantities) {
    if (q.component.empty()) continue;
    if (component_without_frames(study, q)) {
      q.component.frame.clear();
    } else {
      q.component = Component();
    }
  }
  for (Quantity& q : study.quantities) q.reference_values.clear();
  for (Support& s : study.supports) {
    s.frame.clear();
    s.directions.clear();
  }
  study.frames.clear();
}

void leave_out_unnamed(Study& part, const Study& whole) {
  const auto has = [&](const std::string& name) {
    if (name.empty() || name == kSameAsParent) return true;
    const std::vector<const Quantity*> all = named_by(whole, name);
    return std::all_of(all.begin(), all.end(),
                       [&](const Quantity* q) { return part.find_quantity(q->name) != nullptr; });
  };
  for (Frame& f : part.frames) {
    if (!has(f.origin)) f.origin.clear();
    for (std::string& a : f.axes) {
      if (!has(a)) a.clear();
    }
  }
  for (Quantity& q : part.quantities) {
    for (auto at = q.reference_values.begin(); at != q.reference_values.end();) {
      at = has(at->second) ? std::next(at) : q.reference_values.erase(at);
    }
  }
}

}  // namespace exchange
}  // namespace gamut_core
