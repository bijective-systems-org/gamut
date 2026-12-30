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

#include "frames.hpp"
#include "geometry_supply.hpp"
#include "gamut/exchange.h"
#include "storage.hpp"
#include "marker.hpp"
#include "publish.hpp"
#include "study.hpp"
#include "types.hpp"
#include "notice.hpp"

// The steps by which gamut/study.h adds and reads what a study holds.  They are written as the
// calls of gamut/exchange.h are, and only the library has them.
extern "C" {
/* A quantity without a role is one whose producer did not say what it is.
 * gamut_exchange_declare_result with result 1 states that `quantity`, a row
 * quantity or field, is a result, in place of any input declaration; 0 states
 * nothing.  gamut_exchange_declare_input takes the statement back.
 * *result is 1 where a file says so, in a model or a prediction by an
 * operation that gives the quantity, and 0 where it does not say, or where
 * the quantity is an input or a constant.  A file for Gamut 3.0 cannot hold
 * the statement and leaves it out, which the call that writes it reports. */
int gamut_exchange_declare_result(gamut_exchange* s, const char* quantity, int result,
                                            gamut_error* err);

/* Add a position-field support: one set of sites whose positions differ from
 * row to row and are fields of the study. Use it for a shape that a model
 * computes or takes, or one that was measured with an uncertainty. `vector`
 * names the vector (gamut_exchange_set_component) whose components are the
 * absolute positions: a node field on this support, without other axes, for
 * each of the `dimensions` directions, float32 or float64 and in `units`.
 * They may be added in any order and are needed when the study is written.
 * A relation to one, such as a standard deviation, says how certain the
 * position is along that direction.
 * reference_points, [n_sites, dimensions], is an optional shape to compare
 * with, such as the design or the mean of a family. It is never the
 * geometry of a row. Pass NULL and 0 for none. A file for Gamut 3.0 has no
 * such support (X2). */
int gamut_exchange_add_position_field_support(
    gamut_exchange* s, const char* name, const char* units, int64_t dimensions,
    const int64_t* site_ids, int64_t n_sites, const double* reference_points,
    int64_t n_point_values, const char* vector, gamut_error* err);

/* The positions of the sites of a position-field support in one row,
 * [sites, dimensions], from its position fields. A float32 position is
 * widened. If any is missing the row has no shape: the call fails, and
 * points then holds no value. The fields can still be read as any other. */
int gamut_exchange_row_positions(const gamut_exchange* s, int64_t index, int64_t row_id,
                                           int64_t dimensions, double* points,
                                           int64_t points_capacity, gamut_error* err);

/* An empty study that is built straight into its new file, for a study larger
 * than memory.  Quantities of a megabyte and more go to the disk as they are
 * supplied, whole or in parts, into a staging file beside path, with the
 * compression that options give.  gamut_exchange_create with the same path
 * and no options finishes and publishes it.  A study released before that
 * leaves nothing.  path must be free.  The file is of version 3.1. */
int gamut_exchange_new_at(const char* path, const gamut_exchange_options* options,
                          gamut_exchange** out, gamut_error* err);

/* --- Supplying a support by instance (SPEC.md section 2.8) ------------------
 * A moving or changing support given one instance at a time, for geometry
 * larger than memory in a study made with gamut_exchange_new_at.  The first
 * call declares everything but what the instances bring.  A moving support
 * then takes the points of each; its cells, shared by all instances, follow
 * with gamut_exchange_set_cells.  A changing support takes the site IDs,
 * points and cells of each: site_offsets and cell_offsets, n_instances + 1
 * each, count the sites and cells before each instance, and n_node_ids is
 * the number of node IDs of all cells.  cell_offsets NULL with 0 declares no
 * cells.
 *
 * gamut_exchange_write_instance gives the next instance, in the order of
 * instance_ids.  The cell offsets of an instance start at 0.  What does not
 * apply is NULL with 0.  A refused instance changes nothing.
 * gamut_exchange_finish_support checks the support as the call that takes it
 * whole does, and adds it.  Until then, or until
 * gamut_exchange_discard_support drops it, every other call on the study
 * fails, as for a pending quantity. */
int gamut_exchange_begin_moving_support(
    gamut_exchange* s, const char* name, const char* units, int64_t dimensions,
    const int64_t* instance_ids, int64_t n_instances, const int64_t* site_ids, int64_t n_sites,
    const int64_t* selectors, int64_t n_selectors, const char* group, gamut_error* err);

int gamut_exchange_begin_changing_support(
    gamut_exchange* s, const char* name, const char* units, int64_t dimensions,
    const int64_t* instance_ids, int64_t n_instances, const int64_t* site_offsets,
    int64_t n_site_offsets, const int64_t* cell_offsets, int64_t n_cell_offsets,
    int64_t n_node_ids, const int64_t* selectors, int64_t n_selectors, const char* group,
    gamut_error* err);

int gamut_exchange_write_instance(
    gamut_exchange* s, int64_t instance_id, const int64_t* site_ids, int64_t n_sites,
    const double* points, int64_t n_point_values, const int64_t* cell_ids, const uint8_t* types,
    int64_t n_cells, const int64_t* offsets, int64_t n_offsets, const int64_t* node_ids,
    int64_t n_node_ids, gamut_error* err);

/* The next instance of a changing support where it has no sites, with the
 * reason code that says why, in the place of gamut_exchange_write_instance. */
int gamut_exchange_write_no_instance(gamut_exchange* s, int64_t instance_id, int reason,
                                     gamut_error* err);

int gamut_exchange_finish_support(gamut_exchange* s, gamut_error* err);

int gamut_exchange_discard_support(gamut_exchange* s, gamut_error* err);

/* One instance of a support alone: its sites, points and cells, with cell
 * offsets from 0.  For a fixed support, which is one instance, instance_id
 * has no effect.  This reads no other instance of a study opened with check
 * "as_read" beyond what checking the IDs needs.  *n_cells and *n_node_ids
 * are 0 without cells.  site_ids needs *n_sites, points dimensions x
 * *n_sites, cell_ids and types *n_cells each, offsets *n_cells + 1 and
 * node_ids *n_node_ids; NULL omits one.  gamut_exchange_row_instances gives
 * the instance of a row. */
int gamut_exchange_instance_info(const gamut_exchange* s, int64_t index,
                                           int64_t instance_id, int64_t* n_sites,
                                           int64_t* n_cells, int64_t* n_node_ids,
                                           gamut_error* err);

/* The same for a quantity of any kind and element type: dtype is
 * GAMUT_FLOAT64, GAMUT_FLOAT32 or GAMUT_INT64, given again with each block,
 * and association is GAMUT_EXCHANGE_ROW_VALUES, _SITE_VALUES or
 * _CELL_VALUES. */
int gamut_exchange_begin_typed_quantity(gamut_exchange* s, const char* name,
                                                  const char* units, const char* support,
                                                  const char* const* axes, int64_t n_axes,
                                                  int dtype, int association, int64_t* n_values,
                                                  gamut_error* err);

int gamut_exchange_write_typed_values(gamut_exchange* s, int64_t first, int dtype,
                                                const void* values, int64_t n_values,
                                                const uint8_t* reasons, int64_t n_reasons,
                                                gamut_error* err);

int gamut_exchange_instance(const gamut_exchange* s, int64_t index,
                                      int64_t instance_id, int64_t dimensions,
                                      int64_t* site_ids, int64_t sites_capacity, double* points,
                                      int64_t points_capacity, int64_t* cell_ids, uint8_t* types,
                                      int64_t cells_capacity, int64_t* offsets,
                                      int64_t offsets_capacity, int64_t* node_ids,
                                      int64_t node_ids_capacity, gamut_error* err);

}  // extern "C"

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

// What a caller asks of a file to write or read, beyond the defaults. An
// option of the other kind is kept and has no effect, so one set of options
// can serve both.
struct gamut_exchange_options {
  std::optional<gamut_core::exchange::Version> version;
  std::optional<int> level;
  std::optional<std::uint64_t> memory;
  std::optional<bool> as_read;
  bool strict = false;
  bool use_model_constants = false;
  gamut_core::exchange::Stated stated;   // of the file that joins two studies
};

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
  // The same for a support whose instances are supplied one at a time.
  std::optional<gamut_core::exchange::GeometrySupply> geometry;
  const gamut_core::exchange::Study* borrowed = nullptr;
  // The view of the contract whose layout this is.
  const gamut_exchange_contract_spec* of_contract = nullptr;
  // What the files saved of a study being built were given: an identity where
  // the caller set none, for good, and a version while the study is what it was
  // when that was saved.
  mutable std::optional<std::string> file_id, version_id, created;
  mutable std::unique_ptr<const gamut_core::exchange::Study> saved;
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

// More elements than any computer's memory holds: a larger count from a
// caller is a mistake, refused before the array beside it is read.
const std::size_t kAnyCount = (std::size_t(1) << 40) - 1;
// The most of a count that `study` takes: `old`, the limit of an unmarked
// file, when it is held to one, and otherwise what a count can be.
inline std::size_t limit(const Study& study, std::size_t old) {
  return study.version == Version::V3_0 ? old : kAnyCount;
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

// All of `v` into `out`, which holds no value of it when a check fails.
template <class T>
void read_or_none(const Array<T>& v, T* out) {
  try {
    v.read(0, v.size(), out);
  } catch (...) {
    std::fill(out, out + v.size(), no_value<T>());
    throw;
  }
}

template <class T>
void array_out(const Array<T>& v, T* out, int64_t capacity, const char* what) {
  if (out == nullptr) return;
  fits(out, capacity, v.size(), what);
  read_or_none(v, out);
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

// A version of the format that this library writes, by its number.
inline Version version_in(const char* version) {
  const std::string given = text_in(version, kMaxNameBytes, "the version");
  if (given == "3.0") return Version::V3_0;
  if (given == "3.1") return Version::V3_1;
  throw Error("", "\"" + given + "\" is not a version of gamut/2 this library writes; it is "
                  "\"3.0\" or \"3.1\"");
}

// A whole number of an option, between `least` and `most`.
inline std::uint64_t option_number(const std::string& key, const std::string& value,
                                   std::uint64_t least, std::uint64_t most) {
  std::uint64_t n = 0;
  bool ok = !value.empty() && value.size() <= 19;
  for (const char c : value) {
    ok = ok && c >= '0' && c <= '9';
    if (ok) n = 10 * n + static_cast<std::uint64_t>(c - '0');
  }
  need(ok && n >= least && n <= most,
       "the option " + key + " is \"" + value + "\"; it is a whole number from " +
           std::to_string(least) + " to " + std::to_string(most));
  return n;
}

inline void set_option(gamut_exchange_options& o, const std::string& key,
                       const std::string& value) {
  if (key == "for_reader") {
    o.version = version_in(value.c_str());
  } else if (key == "compression") {
    o.level = static_cast<int>(option_number(key, value, 0, 9));
  } else if (key == "memory") {
    o.memory = option_number(key, value, 1, kMaxCount);
  } else if (key == "check") {
    need(value == "all" || value == "as_read",
         "the option check is \"" + value + "\"; it is \"all\" or \"as_read\"");
    o.as_read = value == "as_read";
  } else if (key == "strict") {
    o.strict = option_number(key, value, 0, 1) == 1;
  } else if (key == "use_model_constants") {
    o.use_model_constants = option_number(key, value, 0, 1) == 1;
  } else if (key == "fill_missing_results") {
    o.stated.fill_missing_results = option_number(key, value, 0, 1) == 1;
  } else if (key == "marking") {
    o.stated.marking.value = value;
  } else if (key == "marking_from") {
    o.stated.marking.from = value;
  } else if (key == "title" || key == "license" || key == "references" || key == "source") {
    o.stated.texts[key] = value;
  } else {
    throw Error("", "\"" + key + "\" is not an option; the options are compression, "
                    "check, memory, use_model_constants, strict, fill_missing_results, for gamut_exchange_repack also "
                    "for_reader, marking and marking_from for joins and requests, and where two studies are "
                    "joined title, license, references and source");
  }
}

// `joins`: the call puts two studies into one file; `repacks`: it writes one file again.
inline WriteOptions write_options(const gamut_exchange_options* o, bool joins = false, bool repacks = false) {
  WriteOptions out;
  if (o == nullptr) return out;
  need(joins || !o->stated.fill_missing_results, "fill_missing_results is for append and create_revision");
  need(joins || !o->strict, "strict is for joins and prediction requests");
  need(joins || !o->stated.marking.given(), "set marking or marking_from when joining studies or preparing a request");
  need(joins || o->stated.notes.empty(), "notes are an option of a call that joins two studies; elsewhere the study has them");
  need(joins || o->stated.texts.empty(), "title, license, references and source are options of a call that joins two "
                                  "studies; elsewhere they are texts of the study");
  need(repacks || !o->version, "for_reader is an option of repack alone, which writes a finished file again");
  if (o->version) out.version = *o->version;
  if (o->level) out.level = *o->level;
  need(out.version != Version::V3_0 || !o->level, "a file for Gamut 3.0 has no compression; leave out compression, or for_reader");
  return out;
}

inline ReadOptions read_options(const gamut_exchange_options* o) {
  ReadOptions out;
  out.as_read = true;   // unless the caller asks for the whole file at once
  if (o == nullptr) return out;
  need(!o->stated.marking.given(), "marking and marking_from choose an output marking. Omit them when opening a file");
  need(!o->stated.fill_missing_results, "fill_missing_results is for append and create_revision");
  need(!o->strict, "strict is for joins and prediction requests");
  if (o->memory) out.memory = *o->memory;
  if (o->as_read) out.as_read = *o->as_read;
  return out;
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
  if (s->geometry) {
    throw Error("", "support \"" + s->geometry->name() +
                        "\" is being written by instance; the study is not used until "
                        "gamut_exchange_finish_support adds it or "
                        "gamut_exchange_discard_support drops it");
  }
  return s->borrowed != nullptr ? *s->borrowed : s->study;
}

inline Study& study_of(gamut_exchange* s) {
  settled(s);
  need(s->borrowed == nullptr, "the study belongs to a request and is read-only");
  return s->study;
}

inline const Study& study_of(const gamut_exchange* s) { return settled(s); }

// Whether a study being built is what it was when it was last saved. Its
// arrays are shared with what is kept of it until they are changed, so this
// compares declarations.
inline bool as_saved(const gamut_exchange* s) {
  return s->saved != nullptr && same_study(*s->saved, s->study);
}

// The study as the files saved of it say it is.
inline Study saved_study(const gamut_exchange* s) {
  Study study = study_of(s);
  Metadata& m = study.metadata;
  if (s->borrowed != nullptr || s->opened) return study;
  if (!m.file_id && !m.computed_from && s->file_id) m.file_id = s->file_id;
  if (!as_saved(s)) return study;
  if (m.file_id && !m.revision) m.revision = 1;
  m.version_id = s->version_id;
  m.created = s->created;
  // A study held to 3.0 can have been saved for a later version all the same.
  if (m.version_id) study.version = kLatest;
  return study;
}

// The same for one that another file is made of. The layout of a model is a
// study of its own there: the model's versions are not its past.
inline Study own_study(const gamut_exchange* s) {
  Study study = saved_study(s);
  if (s->of_contract != nullptr) {
    Metadata& m = study.metadata;
    m.version_id.reset();
    m.created.reset();
    m.trained_on.clear();
  }
  return study;
}

// The same for a file about to be saved, whose identity and version are made
// here when there are none, so that every file of one content has the same.
// The handle has them once done() says that the file was published.
class Saving {
 public:
  Saving(const gamut_exchange* s, Version version) : s_(s), study_(own_study(s)) {
    if (s->of_contract != nullptr || s->borrowed != nullptr || s->opened) return;
    if (version == Version::V3_0) {
      study_ = s->study;
      return;
    }
    if (as_saved(s)) return;
    kept_ = std::make_unique<const Study>(s->study);
    assign_new_version(study_.metadata);
  }
  const Study& study() const { return study_; }
  void done() noexcept {
    if (!kept_) return;
    if (!kept_->metadata.file_id && study_.metadata.file_id) {
      s_->file_id.swap(study_.metadata.file_id);
    }
    s_->version_id.swap(study_.metadata.version_id);
    s_->created.swap(study_.metadata.created);
    s_->saved = std::move(kept_);
  }

 private:
  const gamut_exchange* s_;
  Study study_;
  std::unique_ptr<const Study> kept_;
};

// The support being written by instance.
inline GeometrySupply& geometry_of(gamut_exchange* s) {
  need(s != nullptr, "the study is NULL");
  need(s->geometry.has_value(),
       "no support is being written by instance; gamut_exchange_begin_moving_support or "
       "gamut_exchange_begin_changing_support starts one");
  return *s->geometry;
}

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

// The row IDs a caller selects from `study`, each once: more than it has
// rows are refused before any is read.
inline std::vector<std::int64_t> rows_in(const Study& study, const std::int64_t* ids, int64_t n,
                                         const char* rule = "") {
  const std::size_t count = count_in(n, limit(study, kMaxRows), "row IDs");
  if (count > study.rows.size()) {
    throw Error(rule, std::to_string(count) + " rows are requested, each once, and the study has " +
                          std::to_string(study.rows.size()),
                "row");
  }
  return array_in(ids, n, count, "row IDs");
}

KeyedNotes notes_in(const gamut_exchange_note* notes, int64_t count, Version version);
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
  if (key == "computed_from_version_id") return &m.computed_from;
  throw Error("", "unknown metadata key " + key +
                      "; expected file_id, title, license, source, references, note, marking, "
                      "computed_from_version_id, derived_from_version_ids or trained_on_version_ids");
}

// A short buffer leaves the text and both optional outputs untouched.
// Beside the texts a caller sets: the version of the format, and the version
// ids of the file, its ancestors and a prediction's sources, which the
// library makes.
// The lists of version ids: the library makes a file's ancestors, and the
// caller names what a model was trained on and what a study was made from.
const char kTrainedOnKey[] = "trained_on_version_ids";
const char kDerivedFromKey[] = "derived_from_version_ids";

inline void metadata_out(const Study& study, const char* key, char* value, std::size_t size,
                         std::size_t* length, int* present) {
  const Metadata& md = study.metadata;
  const std::string given = text_in(key, kMaxNameBytes, "the key");
  std::optional<std::string> made;
  if (given == "format_version") {
    made = version_text(study.version);
  } else if (given == "ancestor_version_ids" && !md.ancestors.empty()) {
    made = join_names(md.ancestors);
  } else if (given == "ancestor_row_counts" && !md.ancestors.empty()) {
    made = join_counts(md.ancestor_rows);
  } else if (given == "added_version_ids" && !md.added.empty()) {
    made = join_names(md.added);
  } else if (given == kTrainedOnKey && !md.trained_on.empty()) {
    made = join_names(md.trained_on);
  } else if (given == kDerivedFromKey && !md.derived_from.empty()) {
    made = join_names(md.derived_from);
  } else if (given == "created") {
    made = md.created;
  } else if (given == "written_with") {
    made = md.writer;
  }
  const bool source = given == "model_version_id" || given == "query_version_id";
  if (source && study.attribution) {
    made = given == "model_version_id" ? study.attribution->model_version_id
                                       : study.attribution->query_version_id;
  }
  const bool computed = made || source || given == "ancestor_version_ids" ||
                        given == "ancestor_row_counts" || given == "added_version_ids" ||
                        given == kTrainedOnKey || given == kDerivedFromKey ||
                        given == "created" || given == "written_with";
  const auto& slot = computed ? made
                     : given == "version_id" ? md.version_id : *text_slot(md, given);
  if (slot) text_out(*slot, value, size, "the value");
  put(present, slot ? 1 : 0);
  put(length, slot ? slot->size() : std::size_t{0});
}

// Whether a file says that `q` is a result: by a statement, or in a model or a
// prediction by an operation that gives it.
inline bool stated_result(const gamut_exchange* s, const Quantity& q) {
  bool is = q.result;
  const Study& study = study_of(s);
  if (study.attribution) {
    for (const auto& op : study.attribution->operations) is = is || op.second.outputs.count(q.name);
  }
  if (s->of_contract != nullptr) {
    const gamut_exchange_contract_spec& c = *s->of_contract;
    for (int64_t k = 0; k < c.n_operations; ++k) {
      const gamut_exchange_operation& op = c.operations[k];
      for (int64_t j = 0; j < op.n_outputs; ++j) is = is || q.name == op.results[j];
    }
  }
  return is;
}

// What a person should know of the file that was just written, as notices.
// The file stands, so this never fails.
inline void tell_of(const std::string& path, const std::vector<std::string>& told) noexcept {
  try {
    if (told.empty()) return;
    std::string text = "\"" + path + "\" was written";
    for (const std::string& t : told) text += "\n  " + t;
    gamut_core::internal::tell(path, text);
  } catch (...) {
  }
}

// The same of what a file for Gamut 3.0 cannot say of `study`.
inline void tell_left_out(const std::string& path, const Study& study, Version version,
                          bool model = false) noexcept {
  try {
    const std::string text = left_out(study, version, model);
    if (!text.empty()) tell_of(path, {text});
  } catch (...) {
  }
}

}  // namespace capi
}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_CAPI_HPP
