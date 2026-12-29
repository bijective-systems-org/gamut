// Frames and reference values (SPEC.md 2.11, 2.5.5 and 2.5.8): what they may
// say, the numbers of the axes, and what a file for 3.0 keeps of them.
// Internal.
#ifndef GAMUT_EXCHANGE_FRAMES_HPP
#define GAMUT_EXCHANGE_FRAMES_HPP

#include <array>
#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "study.hpp"

namespace gamut_core {
namespace exchange {

// Whether the study says anything of frames or reference values, which no
// file of version 3.0 can. The one place that answers it.
bool uses_frames(const Study& study);

// How far a component along an axis may be from perpendicular, and the square
// of its length from 1: what rounding a direction to three decimals makes.
const double kAxisTolerance = 0.002;

// One direction, x, y and z of the parent, and those of a frame in one row, each
// absent where it is not stated.
using AxisNumbers = std::array<double, 3>;
using FrameAxes = std::array<std::optional<AxisNumbers>, 3>;

// The axes of `f` in one row: each of length 1, any two perpendicular, three
// right-handed (X7). Lengths come first, so that a message names the first
// cause. `where` follows the frame in it, such as "row ID 3", or is empty.
void check_frame_axes(const Frame& f, const FrameAxes& axes, const std::string& where);

// The same for every row of `study`, its declarations decided. An axis that
// misses a value in a row is passed over there. With `vector`, only of the
// frames that have it as an axis. In bounded memory.
void check_frame_numbers(const Study& study);
void check_frame_numbers(const Study& study, const std::string& vector);

// Whether what a frame or a reference value names has to be there already. A
// study being built can get it later; it is needed when the study is written.
// Whole: as Later, for a study in which each vector and each constant comes with one call, so that one that is
// there and cannot be what it is named for never will be.
enum class Named { Now, Later, Whole };

// Every frame and reference value of `study`, declarations alone: parents that
// are frames and lead to one without a parent, origins, axes, and what the
// quantities were made with (X2, X3, X9). Frames, components and supports are
// valid each by itself.
void check_frames(const Study& study, Named named = Named::Now);
// The same of the frames and quantities alone that are, or name, the quantity, vector or other thing
// `name`, which is new or says something new: what the rest say was decided before.
void check_frames_about(const Study& study, const std::string& name, Named named);
// One frame by itself.
void check_frame_declared(const Frame& f);
// The frame of a support and the names of its coordinates, by themselves (X2,
// X5), and in the study (X3).
void check_placement_declared(const Support& s);
void check_placement(const Study& study, const Support& s);
// The direction of a quantity that names a frame (X2, X3).
void check_framed_direction(const Study& study, const Quantity& q);

// The direction without its minus sign.
std::string unsigned_direction(const std::string& direction);
// The name of coordinate `k` of `s`: as it says, or x, y or z.
std::string coordinate_name(const Support& s, std::size_t k);
// Its coordinates are x, x and y, or x, y and z, named or not.
bool first_coordinates(const Support& s);
// "r/x", as gamut_coordinates has them.
std::string coordinate_names(const Support& s);
// Whether `q` is the coordinate r of the points of its support, which is never
// negative, and the check of that (X7).
bool is_radius(const Study& study, const Quantity& q);
void check_radii(const double* values, std::size_t n, const std::string& path);
void check_radii(const float* values, std::size_t n, const std::string& path);
void check_radii(const std::int64_t* values, std::size_t n, const std::string& path);

// The vectors of a study by name, each with its components.
using Vectors = std::map<std::string, std::vector<const Quantity*>>;
Vectors vectors_of(const Study& study);
// What `name` stands for as an origin, an axis or a reference value: the
// quantity of that name, or the components of the vector; empty for neither.
std::vector<const Quantity*> named_by(const Study& study, const std::string& name);

// A column consumed by name must keep that binding. For comparison alone,
// components can also correspond through the vector and unsigned direction.
// A collision on either side is a disagreement, never a choice of binding.
struct Partner {
  const Quantity* column;
  bool conflict;
};
Partner partner(const Quantity& column, const Study& first, const Study& second);
std::set<std::string> directions_of(const Study& study, const std::string& name);
// The frame that a quantity is along a direction of: its own, or for a component that names none
// that of its support; or "".
std::string effective_frame(const Study& study, const Quantity& q);
// The frame without a parent that `frame` leads to; both are of the study.
const Frame& root_of(const Study& study, const std::string& frame);
// Frames that place a support or a quantity, including their parents,
// in first-use order.
std::vector<const Frame*> frames_in_use(const Study& study);
// The names of all quantities that `q` depends on for its meaning, however many steps away: what it was
// made with, the origins and axes of its frame, of that of its mesh and of their parents, for one that
// describes another what that and what it is a derivative by depend on, for an axis or an origin those that share its frame, and what
// each of these depends on in turn.  Every rule that keeps a value and its meaning together asks this.
std::set<std::string> depends_on(const Study& study, const Quantity& q);
// The same of a mesh: what places it.
std::set<std::string> depends_on(const Study& study, const Support& s);

// The declarations used to interpret a quantity. Keep a reference to one
// component distinct from a reference to its vector. A frame that merely
// uses the quantity need not participate in a model request. A use as a
// position belongs to the declaration that names it, not to every use.
enum class ReferenceKind { Value, Position };
using References = std::set<std::pair<std::string, ReferenceKind>>;
References references_of(const Study& study, const Quantity& q);
References references_of(const Study& study, const Support& s);

// How far two numbers for one thing may be apart, of the length of the vector in one row: what rounding to
// six decimals and another order of the same operations make.
const double kRounding = 1e-6;
double relative_difference(const std::vector<double>& a, const std::vector<double>& b);
// Whether the numbers of one vector, or one number, are the same in one row but for that.
bool same_but_rounded(const std::vector<double>& a, const std::vector<double>& b);
// Its reference values for a message: each word and name, or "none".
std::string made_with(const Quantity& q);
// One value for the study, or one per row.
bool one_per_row(const Quantity& q);
// The name of a vector that names a frame is that of no object.
bool names_framed_vector(const Study& study, const std::string& name);

// --- building ----------------------------------------------------------------
// Each is decided whole, and leaves the study unchanged when it is refused.
// What a frame names can come after it. What names a frame cannot.
void add_frame(Study& study, Frame f);
// Both empty take the statement back.
void set_support_frame(Study& study, const std::string& support, const std::string& frame,
                       const std::vector<std::string>& directions);
// In place of all those that the quantity has, or all components of the vector
// `name` where no object has that name.
void set_reference_values(Study& study, const std::string& name, const ReferenceValues& values);

// --- without them ------------------------------------------------------------
// Whether the component of `q` says the same in a file that has no frames: a
// vector along a coordinate of the support, by the names x, y and z.
bool component_without_frames(const Study& study, const Quantity& q);
// What a file for 3.0 leaves out of them, a phrase each, and leaving it out.
std::vector<std::string> frames_left_out(const Study& study);
void leave_out_frames(Study& study);
// Takes from `part`, some of the objects of `whole` with all its frames, what
// names an object that it does not have.
void leave_out_unnamed(Study& part, const Study& whole);

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_FRAMES_HPP
