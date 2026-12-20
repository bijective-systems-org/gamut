// What the C functions of gamut/exchange.h share at their boundary: the
// study handle, and the checks of the caller's strings, arrays and buffers.
// Internal.
#ifndef GAMUT_EXCHANGE_CAPI_HPP
#define GAMUT_EXCHANGE_CAPI_HPP

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#include "gamut/exchange.h"
#include "study.hpp"
#include "types.hpp"

// A study handle. `opened` marks one read by gamut_exchange_open: a snapshot
// of a file, whose content belongs to the file_id and revision it carries.
// While `pending` holds a quantity supplied in parts, the study is reached
// only through the calls that write, finish or discard it.
struct gamut_exchange {
  gamut_core::exchange::Study study;
  bool opened = false;
  std::optional<gamut_core::exchange::QuantitySupply> pending;
};

namespace gamut_core {
namespace exchange {
namespace capi {

// Longest input strings read, a path and any other; longer ones are
// refused before they are copied, shorter ones by the draft's own limits.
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
    throw Error("X11", std::to_string(n) + " " + what + " are more than this draft takes (" +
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
  return s->study;
}

inline Study& study_of(gamut_exchange* s) {
  settled(s);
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
  throw Error("", "unknown metadata key " + key);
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
