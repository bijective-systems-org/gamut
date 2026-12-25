// What the C functions of gamut/exchange.h share at their boundary: the
// study handle, and the checks of the caller's strings, arrays and buffers.
// Internal.
#ifndef GAMUT_EXCHANGE_CAPI_HPP
#define GAMUT_EXCHANGE_CAPI_HPP

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "gamut/exchange.h"
#include "study.hpp"
#include "types.hpp"

namespace gamut_core {
namespace exchange {
namespace capi {

// The arrays of names the C view of one binding points into.
struct BindingNames {
  std::vector<const char*> inputs, results, outputs;
};

// The C view of a prediction's attribution, borrowing the study's strings,
// which never change once the study holds an attribution.
struct AttributionView {
  std::vector<BindingNames> names;
  std::vector<gamut_exchange_operation> operations;
  gamut_exchange_attribution view{};
};

}  // namespace capi
}  // namespace exchange
}  // namespace gamut_core

// A study handle. `opened` marks one read by gamut_exchange_open: a snapshot
// of a file, whose content belongs to the file_id and revision it carries.
// While `pending` holds a quantity supplied in parts, the study is reached
// only through the calls that write, finish or discard it. `borrowed`, when
// set, is the study reached in place of `study`, owned by the handle that
// owns this one, which is opened. `attribution` is made when first asked for.
struct gamut_exchange {
  gamut_core::exchange::Study study;
  bool opened = false;
  std::optional<gamut_core::exchange::QuantitySupply> pending;
  const gamut_core::exchange::Study* borrowed = nullptr;
  mutable std::unique_ptr<const gamut_core::exchange::capi::AttributionView> attribution;
};

namespace gamut_core {
namespace exchange {
namespace capi {

// Longest input strings read, a path and any other; longer ones are
// refused before they are copied, shorter ones by the format's own limits.
const std::size_t kMaxInputBytes = std::size_t(1) << 16;
const std::size_t kMaxPathBytes = std::size_t(1) << 15;

inline void need(bool ok, const std::string& message) {
  if (!ok) throw Error("", message);
}

// A caller's string, NULL as empty, read no further than `most` bytes: a
// longer one is refused before it is copied.
inline std::string text_in(const char* s, std::size_t most, const char* what) {
  if (s == nullptr) return std::string();
  std::size_t n = 0;
  while (n <= most && s[n] != '\0') ++n;
  if (n > most) {
    throw Error("X11", std::string(what) + " is longer than " + std::to_string(most) + " bytes");
  }
  return std::string(s, n);
}

// A caller's count, checked against `most` before anything is read.
inline std::size_t count_in(int64_t n, std::size_t most, const char* what) {
  need(n >= 0, std::string("a negative count of ") + what);
  if (static_cast<std::uint64_t>(n) > most) {
    throw Error("X11", std::to_string(n) + " " + what + " are more than gamut/2 takes (" +
                           std::to_string(most) + ")");
  }
  return static_cast<std::size_t>(n);
}

// A caller's array of `n` elements, checked against `most` before it is
// read.
template <class T>
std::vector<T> array_in(const T* p, int64_t n, std::size_t most, const char* what) {
  const std::size_t count = count_in(n, most, what);
  if (count == 0) return std::vector<T>();
  need(p != nullptr, std::string("the pointer to the ") + what + " is NULL");
  return std::vector<T>(p, p + count);
}

// Fails, with no rule, unless `size` bytes hold `v` and its NUL for an
// output the caller asked for (out not NULL). Writes nothing, so a call
// decides every output before it writes any.
inline void text_fits(const std::string& v, const char* out, std::size_t size, const char* what) {
  if (out == nullptr || size > v.size()) return;
  throw Error("", std::string(what) + " needs a buffer of " + std::to_string(v.size() + 1) +
                      " bytes and was given " + std::to_string(size));
}

inline void text_out(const std::string& v, char* out, std::size_t size, const char* what) {
  if (out == nullptr) return;
  text_fits(v, out, size, what);
  std::memcpy(out, v.data(), v.size());
  out[v.size()] = '\0';
}

// Fails, with no rule, unless `capacity` holds `n` elements of an output
// the caller asked for (out not NULL).
inline void fits(const void* out, int64_t capacity, std::size_t n, const char* what) {
  if (out == nullptr || (capacity >= 0 && static_cast<std::uint64_t>(capacity) >= n)) return;
  throw Error("", std::string(what) + " need room for " + std::to_string(n) +
                      " values and the buffer holds " + std::to_string(capacity));
}

template <class T>
void array_out(const std::vector<T>& v, T* out, int64_t capacity, const char* what) {
  if (out == nullptr) return;
  fits(out, capacity, v.size(), what);
  if (!v.empty()) std::memcpy(out, v.data(), v.size() * sizeof(T));
}

template <class T>
void put(T* out, T value) {
  if (out != nullptr) *out = value;
}

inline int64_t count_of(std::size_t n) { return static_cast<int64_t>(n); }

// A caller's element type of quantity values: one of the gamut.h codes
// GAMUT_FLOAT64, GAMUT_FLOAT32 and GAMUT_INT64, which are the core's DType
// numbers. Any other, GAMUT_AS_GIVEN included, is refused before anything
// else is read.
inline DType quantity_dtype_in(int code) {
  DType t = DType::Float64;
  need(dtype_from_int(code, &t) &&
           (t == DType::Float64 || t == DType::Float32 || t == DType::Int64),
       "dtype " + std::to_string(code) +
           " is not an element type of quantity values; it is GAMUT_FLOAT64, GAMUT_FLOAT32 or "
           "GAMUT_INT64");
  return t;
}

// A dimension's role as gamut/exchange.h codes it, and back.
inline int role_of(DimensionRole role) {
  switch (role) {
    case DimensionRole::Row: return GAMUT_EXCHANGE_ROW_DIMENSION;
    case DimensionRole::Sites: return GAMUT_EXCHANGE_SITE_DIMENSION;
    case DimensionRole::Cells: return GAMUT_EXCHANGE_CELL_DIMENSION;
    case DimensionRole::Samples: return GAMUT_EXCHANGE_SAMPLE_DIMENSION;
    case DimensionRole::CellSamples: return GAMUT_EXCHANGE_CELL_SAMPLE_DIMENSION;
    case DimensionRole::Axis: break;
  }
  return GAMUT_EXCHANGE_AXIS_DIMENSION;
}

inline DimensionRole role_in(int code) {
  switch (code) {
    case GAMUT_EXCHANGE_ROW_DIMENSION: return DimensionRole::Row;
    case GAMUT_EXCHANGE_SITE_DIMENSION: return DimensionRole::Sites;
    case GAMUT_EXCHANGE_AXIS_DIMENSION: return DimensionRole::Axis;
    case GAMUT_EXCHANGE_SAMPLE_DIMENSION: return DimensionRole::Samples;
    case GAMUT_EXCHANGE_CELL_DIMENSION: return DimensionRole::Cells;
    case GAMUT_EXCHANGE_CELL_SAMPLE_DIMENSION: return DimensionRole::CellSamples;
    default:
      throw Error("", "dimension role " + std::to_string(code) +
                          " is unknown; it is a GAMUT_EXCHANGE_*_DIMENSION");
  }
}

// The C view of the binding `b` of the operation `name`, borrowing their
// strings, with its arrays in `p`; no repr or numbers.
inline gamut_exchange_operation binding_view(const std::string& name, const Binding& b,
                                             BindingNames& p) {
  for (const auto& in : b.inputs) p.inputs.push_back(in.c_str());
  for (const auto& pair : b.outputs) {
    p.results.push_back(pair.first.c_str());
    p.outputs.push_back(pair.second.c_str());
  }
  return {name.c_str(),      b.type.c_str(),   nullptr,
          p.inputs.data(),   count_of(p.inputs.size()),
          p.results.data(),  p.outputs.data(), count_of(p.outputs.size()),
          nullptr};
}

inline void expect_dimensions(const Support& support, int64_t dimensions) {
  if (dimensions != count_of(support.dimensions)) {
    throw Error("X5", support_path(support.name) + " has " + std::to_string(support.dimensions) +
                          " coordinates per site, requested " + std::to_string(dimensions));
  }
}

// Where a successful publication reports what it could not tidy: the error
// record's message, or nowhere without a record.
inline char* message_of(gamut_error* err) { return err != nullptr ? err->message : nullptr; }
inline std::size_t message_size(const gamut_error* err) {
  return err != nullptr ? sizeof err->message : 0;
}

// Every call but those of a pending quantity reaches a study through
// study_of, so none reads, changes, publishes or queries one whose
// quantity is half written.
inline const Study& settled(const gamut_exchange* s) {
  need(s != nullptr, "the study is NULL");
  if (s->pending) {
    throw Error("", "quantity \"" + s->pending->quantity().name +
                        "\" is being written in parts; the study is not used until "
                        "gamut_exchange_finish_quantity adds it or "
                        "gamut_exchange_discard_quantity drops it");
  }
  return s->borrowed != nullptr ? *s->borrowed : s->study;
}

inline Study& study_of(gamut_exchange* s) {
  settled(s);
  need(s->borrowed == nullptr, "the study belongs to a request and is read-only");
  return s->study;
}

inline const Study& study_of(const gamut_exchange* s) { return settled(s); }

// The quantity being written in parts.
inline QuantitySupply& pending_of(gamut_exchange* s) {
  need(s != nullptr, "the study is NULL");
  need(s->pending.has_value(),
       "no quantity is being written in parts; gamut_exchange_begin_quantity starts one");
  return *s->pending;
}

// A study a builder may change: one made by gamut_exchange_new, never one
// read from a file, and never a prediction, whose content is fixed by the
// attribution it carries (SPEC.md section 8). A prediction is refused by P7
// however it was obtained.
inline Study& buildable(gamut_exchange* s) {
  Study& study = study_of(s);
  if (study.attribution) {
    throw Error("P7",
                "the study is a prediction; its rows, quantities and identity are fixed by its "
                "attribution and are not changed by a builder",
                "attribution");
  }
  need(!s->opened,
       "the study was read from a file and is not changed by a builder; it may be inspected, "
       "written again unchanged, or used as a base, batch, query or layout, and a new revision "
       "is made with gamut_exchange_create_revision");
  return study;
}

KeyedNotes notes_in(const gamut_exchange_note* notes, int64_t count);
void note_out(const KeyedNotes& notes, int64_t index, char* key, std::size_t key_size, int* kind,
              char* text, std::size_t text_size, int64_t* integer, double* real);

// The metadata string a key names.
template <class M>
auto text_slot(M& m, const std::string& key) -> decltype(&m.file_id) {
  if (key == "file_id") return &m.file_id;
  if (key == "note") return &m.note;
  if (key == "marking") return &m.marking;
  if (key == "title") return &m.title;
  if (key == "license") return &m.license;
  if (key == "references") return &m.references;
  if (key == "source") return &m.source;
  throw Error("", "unknown metadata key " + key +
                      "; expected file_id, title, license, source, references, note or marking");
}

// A short buffer leaves the text and both optional outputs untouched.
inline void metadata_out(const Metadata& md, const char* key, char* value, std::size_t size,
                         std::size_t* length, int* present) {
  const auto& slot = *text_slot(md, text_in(key, kMaxNameBytes, "the key"));
  if (slot) text_out(*slot, value, size, "the value");
  put(present, slot ? 1 : 0);
  put(length, slot ? slot->size() : std::size_t{0});
}

}  // namespace capi
}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_CAPI_HPP
