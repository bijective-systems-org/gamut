// The C interface to frames and reference values (gamut/exchange.h).
#include <cstdint>
#include <iterator>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "capi_common.hpp"
#include "exchange_capi.hpp"
#include "frames.hpp"
#include "gamut/exchange.h"
#include "stored.hpp"
#include "study.hpp"

using gamut_core::Error;
namespace ex = gamut_core::exchange;

namespace {

using gamut_core::internal::clear;
using gamut_core::internal::fail;
using namespace gamut_core::exchange::capi;

template <class T>
std::size_t index_in(const std::vector<T>& items, int64_t index, const char* what) {
  need(index >= 0 && static_cast<std::uint64_t>(index) < items.size(),
       std::string("there is no ") + what + " " + std::to_string(index) + "; the study has " +
           std::to_string(items.size()));
  return static_cast<std::size_t>(index);
}

// A part that is not stated is NULL, never "".
std::string part_in(const char* part, const char* what) {
  if (part == nullptr) return std::string();
  std::string given = text_in(part, kMaxInputBytes, what);
  if (given.empty()) throw Error("X2", std::string(what) + " is empty. Use NULL to omit it");
  return given;
}

// Where a caller wants texts, all of them together: none is written unless
// each fits.
struct TextOut {
  const std::string* value;
  char* out;
  std::size_t size;
  const char* what;
};
void texts_out(const std::vector<TextOut>& texts) {
  for (const TextOut& t : texts) text_fits(*t.value, t.out, t.size, t.what);
  for (const TextOut& t : texts) text_out(*t.value, t.out, t.size, t.what);
}

}  // namespace

extern "C" {

int gamut_exchange_add_frame(gamut_exchange* s, const char* name, const char* parent,
                             const char* origin, const char* x_axis, const char* y_axis,
                             const char* z_axis, const char* cylindrical_axis, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    ex::Frame f;
    f.name = text_in(name, kMaxInputBytes, "the name");
    f.parent = part_in(parent, "the parent");
    f.origin = part_in(origin, "the origin");
    f.axes = {part_in(x_axis, "the x axis"), part_in(y_axis, "the y axis"), part_in(z_axis, "the z axis")};
    f.cylindrical_axis = part_in(cylindrical_axis, "the cylindrical axis");
    ex::add_frame(study, std::move(f));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_frame(const gamut_exchange* s, int64_t index, char* name, size_t name_size,
                         char* parent, size_t parent_size, char* origin, size_t origin_size,
                         char* x_axis, size_t x_axis_size, char* y_axis, size_t y_axis_size,
                         char* z_axis, size_t z_axis_size, char* cylindrical_axis,
                         size_t cylindrical_axis_size, gamut_error* err) {
  try {
    clear(err);
    const ex::Study& study = study_of(s);
    const std::size_t i = index_in(study.frames, index, "frame");
    const ex::Frame& f = study.frames[i];
    if (study.stored) study.stored->need_frame(i);
    texts_out({{&f.name, name, name_size, "the name"},
               {&f.parent, parent, parent_size, "the parent"},
               {&f.origin, origin, origin_size, "the origin"},
               {&f.axes[0], x_axis, x_axis_size, "the x axis"},
               {&f.axes[1], y_axis, y_axis_size, "the y axis"},
               {&f.axes[2], z_axis, z_axis_size, "the z axis"},
               {&f.cylindrical_axis, cylindrical_axis, cylindrical_axis_size, "the cylindrical axis"}});
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_set_support_frame(gamut_exchange* s, const char* support, const char* frame,
                                     const char* coordinates, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    const std::string name = text_in(support, kMaxInputBytes, "the support");
    const std::string given = part_in(frame, "the frame");
    ex::set_support_frame(study, name, given, ex::split_names(part_in(coordinates, "the list of coordinates")));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_support_frame(const gamut_exchange* s, int64_t index, int* present, char* frame,
                                 size_t frame_size, char* coordinates, size_t coordinates_size,
                                 gamut_error* err) {
  try {
    clear(err);
    const ex::Study& study = study_of(s);
    const ex::Support& sup = study.supports[index_in(study.supports, index, "support")];
    if (!sup.frame.empty()) {
      const std::string names = ex::join_names(sup.directions);
      texts_out({{&sup.frame, frame, frame_size, "the frame"},
                 {&names, coordinates, coordinates_size, "the coordinates"}});
    }
    put(present, sup.frame.empty() ? 0 : 1);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_set_frame_component(gamut_exchange* s, const char* quantity, const char* vector,
                                       const char* frame, const char* direction, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    const std::string name = text_in(quantity, kMaxInputBytes, "the quantity");
    ex::set_component(study, name, {part_in(vector, "the vector"), part_in(direction, "the direction"),
                                    part_in(frame, "the frame")});
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_quantity_frame_component(const gamut_exchange* s, int64_t index, int* present,
                                            char* vector, size_t vector_size, char* frame,
                                            size_t frame_size, char* direction,
                                            size_t direction_size, gamut_error* err) {
  try {
    clear(err);
    const ex::Study& study = study_of(s);
    const ex::Component& c = study.quantities[index_in(study.quantities, index, "quantity")].component;
    if (!c.empty()) {
      texts_out({{&c.vector, vector, vector_size, "the vector"},
                 {&c.frame, frame, frame_size, "the frame"},
                 {&c.axis, direction, direction_size, "the direction"}});
    }
    put(present, c.empty() ? 0 : 1);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_set_reference_values(gamut_exchange* s, const char* quantity,
                                        const char* const* words, const char* const* names,
                                        int64_t n, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    const std::string of = text_in(quantity, kMaxInputBytes, "the quantity");
    const std::size_t count = count_in(n, ex::kMaxObjectAttributes, "reference values");
    need(count == 0 || (words != nullptr && names != nullptr),
         "the pointer to the words or the names of the reference values is NULL");
    std::map<std::string, std::string> values;
    for (std::size_t k = 0; k < count; ++k) {
      const std::string word = text_in(words[k], kMaxInputBytes, "the word of a reference value");
      if (!values.emplace(word, text_in(names[k], kMaxInputBytes, "the name of a reference value")).second) {
        throw Error("X3", "the reference value \"" + word + "\" is given twice", ex::quantity_path(of));
      }
    }
    ex::set_reference_values(study, of, {values.begin(), values.end()});
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_reference_value_count(const gamut_exchange* s, int64_t index, int64_t* n,
                                         gamut_error* err) {
  try {
    clear(err);
    const ex::Study& study = study_of(s);
    put(n, count_of(study.quantities[index_in(study.quantities, index, "quantity")].reference_values.size()));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_reference_value(const gamut_exchange* s, int64_t index, int64_t position,
                                   char* word, size_t word_size, char* name, size_t name_size,
                                   gamut_error* err) {
  try {
    clear(err);
    const ex::Study& study = study_of(s);
    const ex::Quantity& q = study.quantities[index_in(study.quantities, index, "quantity")];
    const ex::ReferenceValues& values = q.reference_values;
    need(position >= 0 && position < count_of(values.size()),
         "\"" + q.name + "\" has no reference value " + std::to_string(position) + "; it has " +
             std::to_string(values.size()));
    const auto at = std::next(values.begin(), position);
    texts_out({{&at->first, word, word_size, "the word"}, {&at->second, name, name_size, "the name"}});
    return 0;
  } catch (...) {
    return fail(err);
  }
}

}  // extern "C"
