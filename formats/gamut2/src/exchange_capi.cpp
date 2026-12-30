// The C interface to gamut/2 (gamut/exchange.h):
// each function checks the caller's counts and buffers, catches every
// exception at the boundary and turns it into a gamut_error.
#include "gamut/exchange.h"

#include <cstdint>
#include <cstring>
#include <exception>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "capi_common.hpp"
#include "copy.hpp"
#include "exchange_capi.hpp"
#include "frames.hpp"
#include "handles.hpp"
#include "identify.hpp"
#include "notice.hpp"
#include "publish.hpp"
#include "repack.hpp"
#include "results.hpp"
#include "revision.hpp"
#include "run_log.hpp"
#include "spool.hpp"
#include "storage.hpp"
#include "stored.hpp"
#include "study.hpp"
#include "types.hpp"

using gamut_core::DType;
using gamut_core::Error;
namespace ex = gamut_core::exchange;

namespace {

using gamut_core::internal::clear;
using gamut_core::internal::fail;
using gamut_core::internal::hdf5_mutex;
using gamut_core::internal::Lock;
using namespace gamut_core::exchange::capi;

// Prepare the entire list before publication. On success only the
// ownership of the handle changes. No state belongs to the options.
class JoinReport {
 public:
  explicit JoinReport(gamut_strings** out) : out_(out) {
    if (out_) *out_ = nullptr;
  }
  std::vector<std::string>* prepare() {
    if (!out_) return nullptr;
    list_ = std::make_unique<gamut_strings>();
    return &list_->items;
  }
  void deliver() noexcept {
    if (out_) *out_ = list_.release();
  }

 private:
  gamut_strings** out_;
  std::unique_ptr<gamut_strings> list_;
};

void room(const ex::Study& study, std::size_t have, std::size_t most, const char* what) {
  if (study.version == ex::Version::V3_0 && have >= most) {
    throw Error("X11", std::string("the study already holds ") + std::to_string(have) + " " +
                           what + ", the most an unmarked gamut/2 file holds");
  }
}

// A caller's count of the elements of a piece the study is to hold, checked
// against `most`, then against the bytes the study would hold with them
// (ex::check_bytes_with), before any array of the piece is copied.
void piece_room(const ex::Study& study, ex::Piece piece, int64_t n, std::size_t most,
                const char* what) {
  ex::check_bytes_with(study, piece, count_in(n, most, what));
}

template <class T>
const T& at_index(const std::vector<T>& items, int64_t index, const char* what) {
  need(index >= 0 && static_cast<std::uint64_t>(index) < items.size(),
       std::string("there is no ") + what + " " + std::to_string(index) + "; the study has " +
           std::to_string(items.size()));
  return items[static_cast<std::size_t>(index)];
}

// A caller's array of n strings, the count checked against `most` before
// any is read, and each string as text_in reads it.
std::vector<std::string> names_in(const char* const* names, int64_t n, std::size_t most,
                                  const char* what) {
  const std::size_t count = count_in(n, most, what);
  std::vector<std::string> out;
  if (count == 0) return out;
  need(names != nullptr, std::string("the pointer to the ") + what + " is NULL");
  out.reserve(count);
  for (std::size_t k = 0; k < count; ++k) {
    need(names[k] != nullptr, std::string("entry ") + std::to_string(k) + " of the " + what +
                                  " is NULL");
    out.push_back(text_in(names[k], kMaxInputBytes, what));
  }
  return out;
}

// A new quantity from the caller's strings, declared to the study it joins
// (ex::QuantitySupply), of values of `dtype`. No value is read.
ex::QuantitySupply declare_quantity(const ex::Study& study, const char* name, const char* units,
                                    const char* support, std::vector<std::string> axes,
                                    DType dtype = DType::Float64,
                                    std::optional<ex::Association> at = {}) {
  room(study, study.quantities.size(), ex::kMaxQuantities, "quantities");
  ex::Quantity q;
  q.name = text_in(name, kMaxInputBytes, "the name");
  q.units = text_in(units, kMaxInputBytes, "the units");
  q.support = text_in(support, kMaxInputBytes, "the support");
  q.association = at.value_or(q.support.empty() ? ex::Association::Row : ex::Association::Node);
  q.axes = std::move(axes);
  q.values = ex::QuantityValues::none(dtype);
  return ex::QuantitySupply(study, std::move(q));
}

// A caller's stored width of label codes: GAMUT_INT32 or GAMUT_INT64,
// the core's DType numbers. Any other is refused before anything else is
// read.
DType label_dtype_in(int code) {
  DType t = DType::Int32;
  need(gamut_core::dtype_from_int(code, &t) && (t == DType::Int32 || t == DType::Int64),
       "dtype " + std::to_string(code) +
           " is not a width of label codes; it is GAMUT_INT32 or GAMUT_INT64");
  return t;
}

// The caller's n codes, read as T, the type its dtype names; each widens
// exactly to the int64 the core holds.
template <class T>
std::vector<std::int64_t> codes_in(const void* codes, std::size_t n) {
  if (n == 0) return {};
  need(codes != nullptr, "the pointer to the codes is NULL");
  const T* p = static_cast<const T*>(codes);
  return std::vector<std::int64_t>(p, p + n);
}

// An optional link from the caller: NULL clears it; any other string,
// "" included, is the name it gives.
std::optional<std::string> link_in(const char* label) {
  if (label == nullptr) return std::nullopt;
  return text_in(label, kMaxInputBytes, "the label");
}

// Reports an optional link: present and filled, or absent and untouched.
void link_out(const std::optional<std::string>& link, int* present, char* label,
              std::size_t label_size) {
  if (link) text_fits(*link, label, label_size, "the label");
  put(present, link ? 1 : 0);
  if (link) text_out(*link, label, label_size, "the label");
}

// The caller's values and codes, each pointer checked only when its count,
// already decided, reads from it.
void check_pointers(const void* values, std::size_t n, const void* reasons, std::size_t n_codes) {
  need(n == 0 || values != nullptr, "the pointer to the values is NULL");
  need(n_codes == 0 || reasons != nullptr, "the pointer to the reason codes is NULL");
}

// One quantity, of any shape, supplied whole as values of T, the type it is
// declared with. Its shape and the caller's counts are decided before any
// value or reason is read.
template <class T>
void add_quantity_to(ex::Study& study, const char* name, const char* units, const char* support,
                     std::vector<std::string> axes, const T* values, int64_t n_values,
                     const std::uint8_t* reasons = nullptr, int64_t n_reasons = 0,
                     std::optional<ex::Association> at = {}) {
  ex::QuantitySupply supply =
      declare_quantity(study, name, units, support, std::move(axes), ex::value_dtype<T>(), at);
  const std::size_t n = count_in(n_values, limit(study, ex::kMaxValues), "values");
  const std::size_t n_codes = count_in(n_reasons, limit(study, ex::kMaxValues), "reason codes");
  supply.check_whole(n, n_codes);
  check_pointers(values, n, reasons, n_codes);
  supply.append(values, n, n_codes == 0 ? nullptr : reasons);
  supply.add_to(study);
}

// A constant: its one value read as T, the type it is declared with, once
// its declaration is decided against the study.
template <class T>
void add_constant_to(ex::Study& study, const char* name, const char* units, const T* value) {
  auto supply = declare_quantity(study, name, units, nullptr, {}, ex::value_dtype<T>(),
                                 ex::Association::Constant);
  supply.check_whole(1, 0);
  need(value != nullptr, "the pointer to the value is NULL");
  supply.append(value, 1, nullptr);
  supply.add_to(study);
}

// An undeclared part is NULL. Reject an explicit empty string before
// the core's internal representation would make them indistinguishable.
std::string optional_text_in(const char* part, const char* what) {
  if (part == nullptr) return std::string();
  std::string given = text_in(part, kMaxInputBytes, what);
  if (given.empty()) {
    throw Error("X2", std::string(what) + " is empty. Use NULL to omit it");
  }
  return given;
}

std::size_t missing_in(const ex::Quantity& q) {
  std::size_t missing = 0;
  q.reasons.each_block([&](std::size_t, const std::uint8_t* codes, std::size_t n) {
    for (std::size_t k = 0; k < n; ++k) missing += codes[k] != ex::kPresent ? 1 : 0;
  });
  return missing;
}

// Values are never read without their reasons when `missing` of those read
// are missing, so a NaN is never taken for a number.
void coupled(const ex::Quantity& q, const void* values, const void* reasons, std::size_t missing) {
  need(values == nullptr || reasons != nullptr || missing == 0,
       "\"" + q.name + "\" is missing " + std::to_string(missing) +
           " of the values read; its values are read with their reasons");
}

// A caller's spans, the count checked before any is read: at most one per
// dimension besides the rows.
std::vector<ex::Span> spans_in(const gamut_exchange_span* spans, int64_t n) {
  const std::size_t count = count_in(n, ex::kMaxQuantityAxes + 1, "spans");
  std::vector<ex::Span> out;
  if (count == 0) return out;
  need(spans != nullptr, "the pointer to the spans is NULL");
  out.reserve(count);
  for (std::size_t k = 0; k < count; ++k) {
    need(spans[k].dimension != nullptr,
         "the dimension of span " + std::to_string(k) + " is NULL");
    out.push_back({text_in(spans[k].dimension, kMaxInputBytes, "the dimension"), spans[k].start,
                   spans[k].count});
  }
  return out;
}

// Room for one more axis of n positions, decided before they are copied.
void axis_room(const ex::Study& study, int64_t n, std::size_t most, const char* what) {
  room(study, study.axes.size(), ex::kMaxAxes, "axes");
  piece_room(study, ex::Piece::Axis, n, most, what);
}

void add_axis_to(ex::Study& study, ex::Axis a) {
  ex::check_unused(study, a.name, ex::axis_path(a.name));
  ex::check_axis(a);
  if (study.version == ex::Version::V3_0) {
    ex::check_unmarked_labels(a.labels, ex::axis_path(a.name));
  }
  study.axes.push_back(std::move(a));
}

// A support for a call that describes fixed supports only (`call`): a
// changing one is refused, never described as one set of sites.
const ex::Support& fixed_support_at(const gamut_exchange* s, int64_t index, const char* call) {
  const ex::Support& sup = at_index(study_of(s).supports, index, "support");
  ex::check_fixed(sup, call);
  return sup;
}

// Where one instance of a support is in its arrays. A fixed support is one
// instance, whatever its ID; `points` counts sites.
struct Instance {
  const ex::Support* from = nullptr;   // the support to read it from
  ex::Segment sites, cells, refs;
  std::size_t points = 0;
};

Instance instance_of(const ex::Study& study, const ex::Support& s, int64_t id) {
  Instance out;
  out.from = &s;
  out.sites.count = s.site_ids.size();
  if (s.cells) out.cells.count = s.cells->ids.size();
  need(!s.position_fields(),
       ex::support_path(s.name) + " has no instances; its positions are fields. "
                                  "gamut_exchange_row_positions gives those of a row");
  if (!s.fixed()) {
    const auto at = std::find(s.instance_ids.begin(), s.instance_ids.end(), id);
    if (at == s.instance_ids.end()) {
      throw Error("X13", ex::support_path(s.name) + " has no instance ID " + std::to_string(id),
                  ex::support_path(s.name));
    }
    const auto k = static_cast<std::size_t>(at - s.instance_ids.begin());
    if (s.moving()) {
      out.points = k * s.site_ids.size();
    } else {
      out.sites = ex::instance_sites(s, k);
      out.points = out.sites.first;
      if (s.cells) out.cells = ex::instance_cells(s, k);
      if (study.stored) out.from = &study.stored->instance_source(s.name, k);
    }
  }
  if (s.cells) {
    int64_t ends[2] = {0, 0};
    out.from->cells->offsets.read(out.cells.first, 1, &ends[0]);
    out.from->cells->offsets.read(out.cells.first + out.cells.count, 1, &ends[1]);
    out.refs = {static_cast<std::size_t>(ends[0]), static_cast<std::size_t>(ends[1] - ends[0])};
  }
  return out;
}

// A changing support for a call that describes its catalog or selection.
const ex::Support& changing_support_at(const gamut_exchange* s, int64_t index, const char* call) {
  const ex::Support& sup = at_index(study_of(s).supports, index, "support");
  need(!sup.moving(), "\"" + sup.name + "\" has moving sites; use gamut_exchange_moving_support");
  need(!sup.position_fields(), "\"" + sup.name + "\" takes its positions from fields; use "
                                   "gamut_exchange_row_positions");
  need(sup.changing(), "\"" + sup.name + "\" is a fixed support; " + call +
                           " describes a changing support only, and "
                           "gamut_exchange_support_sites reads a fixed one");
  return sup;
}

// A support whose positions are fields.
const ex::Support& position_support_at(const gamut_exchange* s, int64_t index, const char* call) {
  const ex::Support& sup = at_index(study_of(s).supports, index, "support");
  need(sup.position_fields(), ex::support_path(sup.name) + " is a " + ex::support_kind_name(sup) +
                                  " support; " + call + " describes one whose positions are fields");
  return sup;
}

// A quantity for a call that describes its values as [rows, sites, ...]
// (`call`): cells and changing supports need their own readers.
const ex::Quantity& fixed_quantity_at(const gamut_exchange* s, int64_t index, const char* call) {
  const ex::Study& study = study_of(s);
  const ex::Quantity& q = at_index(study.quantities, index, "quantity");
  ex::check_fixed(study, q, call);
  need(q.association != ex::Association::Cell,
       q.name + " is a cell field; read it with cell_block (cellBlock in MATLAB, "
               "gamut_exchange_cell_block in C)");
  return q;
}

const ex::Quantity& quantity_at(const gamut_exchange* s, int64_t index) {
  return at_index(study_of(s).quantities, index, "quantity");
}

// A quantity for a float64 call whose description implies values per row
// (`call`): a constant, one value without rows, is refused, never read as a
// scalar of one row.
const ex::Quantity& row_quantity_at(const gamut_exchange* s, int64_t index, const char* call) {
  const ex::Quantity& q = fixed_quantity_at(s, index, call);
  need(q.association != ex::Association::Constant,
       "\"" + q.name + "\" is a constant, one value without rows; " + call +
           " describes values per row. gamut_exchange_quantity_info gives its rank, 0, and "
           "gamut_exchange_quantity_typed_values reads its value");
  return q;
}

// What the object `name` of `study` tells people, whatever it is.
template <class S>
auto shown_slot(S& study, const std::string& name) -> decltype(&study.axes.front().shown) {
  decltype(&study.axes.front().shown) found = nullptr;
  const auto look = [&](auto& items) {
    for (auto& item : items) {
      if (item.name == name) found = &item.shown;
    }
  };
  look(study.supports);
  look(study.axes);
  look(study.quantities);
  look(study.correspondences);
  look(study.labels);
  look(study.mesh_labels);
  look(study.frames);
  need(found != nullptr, "the study has nothing named \"" + name + "\"");
  return found;
}

// The caller's outputs of a block, shared by every block call.
struct BlockOut {
  int64_t* extents;
  int64_t extents_capacity;
  void* values;
  int64_t values_capacity;
  uint8_t* reasons;
  int64_t reasons_capacity;
  int64_t* n_values;
  int64_t* n_missing;
};

struct BlockCount {
  std::size_t values = 0;
  std::size_t missing = 0;
};

// Decide every requested output before writing any. A shape or count
// alone needs no values buffer.
BlockCount check_block_out(const ex::Quantity& q, const ex::Block& block, const BlockOut& o,
                           DType dtype, bool stored) {
  if (o.values != nullptr && dtype != q.values.dtype()) {
    throw Error("", q.name + " is stored as " + dtype_name(q.values.dtype()) + ", and was asked for as " +
                        dtype_name(dtype) + "; read it in its stored type");
  }
  BlockCount c;
  c.values = static_cast<std::size_t>(block.shape.size.values());
  if (stored) {
    // The missing values are counted as they are read.
    fits(o.extents, o.extents_capacity, block.shape.dims.size(), "the extents");
    fits(o.values, o.values_capacity, c.values, "the values");
    fits(o.reasons, o.reasons_capacity, c.values, "the reason codes");
    return c;
  }
  if (!q.reasons.empty() &&
      (o.n_missing != nullptr || (o.values != nullptr && o.reasons == nullptr))) {
    ex::Window<std::uint8_t> window(q.reasons);
    block.each_run([&](std::size_t from, std::size_t run) {
      const std::uint8_t* codes = window.at(from, run);
      for (std::size_t k = 0; k < run; ++k) c.missing += codes[k] != ex::kPresent ? 1 : 0;
    });
  }
  coupled(q, o.values, o.reasons, c.missing);
  fits(o.extents, o.extents_capacity, block.shape.dims.size(), "the extents");
  fits(o.values, o.values_capacity, c.values, "the values");
  fits(o.reasons, o.reasons_capacity, c.values, "the reason codes");
  return c;
}

// Writes what check_block_out decided. Only values that a study being built
// has in its file can fail to be read; then no value is left.
void write_block(const ex::Quantity& q, const ex::Block& block, const BlockCount& c,
                 const BlockOut& o) {
  if (o.extents != nullptr) {
    for (std::size_t d = 0; d < block.shape.dims.size(); ++d) {
      o.extents[d] = static_cast<int64_t>(block.shape.dims[d].extent);
    }
  }
  put(o.n_values, count_of(c.values));
  put(o.n_missing, count_of(c.missing));
  if (o.values == nullptr && o.reasons == nullptr) return;
  q.values.visit([&](const auto& values) {
    using T = typename std::decay_t<decltype(values)>::value_type;
    T* out = static_cast<T*>(o.values);
    ex::Window<T> window(values);
    ex::Window<std::uint8_t> codes(q.reasons);
    std::size_t to = 0;
    try {
      block.each_run([&](std::size_t from, std::size_t run) {
        if (out != nullptr) std::copy_n(window.at(from, run), run, out + to);
        if (o.reasons != nullptr) {
          if (q.reasons.empty()) {
            std::memset(o.reasons + to, ex::kPresent, run);
          } else {
            std::copy_n(codes.at(from, run), run, o.reasons + to);
          }
        }
        to += run;
      });
    } catch (...) {
      if (out != nullptr) std::fill(out, out + c.values, ex::no_value<T>());
      throw;
    }
  });
}

// The block of `q` for the caller, from memory or from the study's file.
void block_out(const ex::Study& study, const ex::Quantity& q, const ex::Block& block,
               const BlockOut& o, DType dtype) {
  const bool stored = study.stored != nullptr;
  BlockCount c = check_block_out(q, block, o, dtype, stored);
  if (stored) {
    const bool wants = o.values != nullptr || o.reasons != nullptr;
    if (wants || (o.n_missing != nullptr && !q.reasons.empty())) {
      q.values.visit([&](const auto& values) {
        using T = typename std::decay_t<decltype(values)>::value_type;
        c.missing = study.stored->read_block(
            q, block, static_cast<T*>(o.values), o.reasons,
            [&](std::size_t missing) { coupled(q, o.values, o.reasons, missing); });
      });
    }
    BlockOut rest = o;
    rest.values = nullptr;
    rest.reasons = nullptr;
    write_block(q, block, c, rest);
    return;
  }
  write_block(q, block, c, o);
}

const ex::Axis& axis_of(const gamut_exchange* s, int64_t index, ex::AxisKind kind) {
  const ex::Axis& a = at_index(study_of(s).axes, index, "axis");
  need(a.kind == kind, "\"" + a.name + "\" is a " +
                           (a.kind == ex::AxisKind::Coordinates ? "coordinate"
                            : a.kind == ex::AxisKind::Index ? "positional" : "label") +
                           " axis");
  return a;
}

ex::Association mesh_association(int dimension) {
  need(dimension == GAMUT_EXCHANGE_SITE_DIMENSION || dimension == GAMUT_EXCHANGE_CELL_DIMENSION,
       "a mesh label needs GAMUT_EXCHANGE_SITE_DIMENSION or GAMUT_EXCHANGE_CELL_DIMENSION");
  return dimension == GAMUT_EXCHANGE_CELL_DIMENSION ? ex::Association::Cell : ex::Association::Node;
}

template <class Label>
void label_category_out(const Label& l, int64_t position, char* category, size_t category_size,
                        size_t* length) {
  need(position >= 0 && static_cast<std::uint64_t>(position) < l.categories.size(),
       "there is no category " + std::to_string(position) + "; \"" + l.name + "\" has " +
           std::to_string(l.categories.size()));
  const std::string& v = l.categories[static_cast<std::size_t>(position)];
  text_fits(v, category, category_size, "the category");
  put(length, v.size());
  text_out(v, category, category_size, "the category");
}

template <class Label>
void label_codes_out(const Label& l, int dtype, void* codes, int64_t capacity, int64_t* n_codes) {
  // The caller names the width its buffer holds; only the label's own
  // fills it, so no code is given in another width.
  const DType want = label_dtype_in(dtype);
  need(want == l.dtype, "\"" + l.name + "\" stores " + gamut_core::dtype_name(l.dtype) +
                            " codes and " + gamut_core::dtype_name(want) +
                            " codes are asked for; use the declared width");
  const std::size_t n = l.codes.size();
  fits(codes, capacity, n, "the codes");
  put(n_codes, count_of(n));
  if (codes == nullptr) return;
  if (l.dtype == DType::Int64) {
    array_out(l.codes, static_cast<std::int64_t*>(codes), capacity, "the codes");
  } else {
    // The core checked every code against the declared width.
    auto* out = static_cast<std::int32_t*>(codes);
    l.codes.each_block([&](std::size_t first, const std::int64_t* from, std::size_t count) {
      for (std::size_t r = 0; r < count; ++r) out[first + r] = static_cast<std::int32_t>(from[r]);
    });
  }
}

int add_typed_quantity(std::optional<ex::Association> at, gamut_exchange* s, const char* name,
                       const char* units, const char* support, const char* const* axes,
                       int64_t n_axes, int dtype, const void* values, int64_t n_values,
                       const uint8_t* reasons, int64_t n_reasons, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    // The type first: it says what the caller's array holds, which is read
    // as that type and no other.
    const DType type = quantity_dtype_in(dtype);
    std::vector<std::string> names = names_in(axes, n_axes, ex::kMaxQuantityAxes, "axes");
    switch (type) {
      case DType::Float32:
        add_quantity_to(study, name, units, support, std::move(names),
                        static_cast<const float*>(values), n_values, reasons, n_reasons, at);
        break;
      case DType::Int64:
        add_quantity_to(study, name, units, support, std::move(names),
                        static_cast<const std::int64_t*>(values), n_values, reasons, n_reasons, at);
        break;
      default:
        add_quantity_to(study, name, units, support, std::move(names),
                        static_cast<const double*>(values), n_values, reasons, n_reasons, at);
        break;
    }
    return 0;
  } catch (...) {
    return fail(err);
  }
}

const std::optional<ex::Cells>& shared_cells_at(const gamut_exchange* s, int64_t index) {
  const auto& sup = at_index(study_of(s).supports, index, "support");
  need(!sup.changing() || !sup.cells,
       sup.name + " has cells local to each instance. Use gamut_exchange_changing_cells");
  return sup.cells;
}

void copy_cells(const ex::Cells& cells, int64_t* cell_ids, int64_t ids_capacity,
                uint8_t* types, int64_t types_capacity, int64_t* offsets, int64_t offsets_capacity,
                int64_t* node_ids, int64_t nodes_capacity) {
  fits(cell_ids, ids_capacity, cells.ids.size(), "the cell IDs");
  fits(types, types_capacity, cells.types.size(), "the cell types");
  fits(offsets, offsets_capacity, cells.offsets.size(), "the cell offsets");
  fits(node_ids, nodes_capacity, cells.node_ids.size(), "the cell node IDs");
  array_out(cells.ids, cell_ids, ids_capacity, "the cell IDs");
  array_out(cells.types, types, types_capacity, "the cell types");
  array_out(cells.offsets, offsets, offsets_capacity, "the cell offsets");
  array_out(cells.node_ids, node_ids, nodes_capacity, "the cell node IDs");
}

// The dense row/node reader and both segmented readers use the same
// buffer checks. A site-only reader must never return cell samples.
int read_block(ex::Association expected, const gamut_exchange* s, int64_t index,
               const char* support, const int64_t* row_ids, int64_t n_rows,
               const gamut_exchange_span* spans, int64_t n_spans, int64_t* extents,
               int64_t extents_capacity, int dtype, void* values, int64_t values_capacity,
               uint8_t* reasons, int64_t reasons_capacity, int64_t* instance_ids,
               int64_t ids_capacity, int64_t* row_offsets, int64_t offsets_capacity,
               int64_t* n_values, int64_t* n_missing, gamut_error* err) {
  try {
    clear(err);
    const ex::Study& study = study_of(s);
    need(support || expected != ex::Association::Cell,
         "a changing cell field requires the support name");
    const ex::Quantity& q = support ? quantity_at(s, index)
                                    : fixed_quantity_at(s, index, "gamut_exchange_quantity_block");
    const DType type = quantity_dtype_in(dtype);
    if (support == nullptr) {
      need(!instance_ids && !row_offsets, "a dense block has no instance IDs or row offsets");
    } else {
      ex::check_changing(study, q, text_in(support, kMaxInputBytes, "the support"), expected);
    }
    const std::size_t n = count_in(n_rows, limit(study, ex::kMaxRows), "row IDs");
    // Samples leave only with the boundaries of the rows they were read for.
    need(!support || (values == nullptr && reasons == nullptr) ||
             (row_offsets != nullptr && (n == 0 || instance_ids != nullptr)),
         "values and reason codes of \"" + q.name +
             "\" are returned only with the row offsets and instance IDs of the same rows");
    fits(instance_ids, ids_capacity, n, "the instance IDs");
    fits(row_offsets, offsets_capacity, n + 1, "the row offsets");
    const ex::Block block =
        ex::select_block(study, q, rows_in(study, row_ids, n_rows),
                         spans_in(spans, n_spans));
    const BlockOut o{extents, extents_capacity, values,   values_capacity,
                     reasons, reasons_capacity, n_values, n_missing};
    block_out(study, q, block, o, type);
    if (support == nullptr) return 0;
    // The offsets and IDs of the block's own segments, in its row order.
    array_out(block.instance_ids, instance_ids, ids_capacity, "the instance IDs");
    if (row_offsets != nullptr) {
      int64_t at = 0;
      row_offsets[0] = 0;
      for (std::size_t k = 0; k < block.segments.size(); ++k) {
        at += static_cast<int64_t>(block.segments[k].count);
        row_offsets[k + 1] = at;
      }
    }
    return 0;
  } catch (...) {
    return fail(err);
  }
}

}  // namespace

namespace gamut_core {
namespace exchange {
namespace capi {

KeyedNotes notes_in(const gamut_exchange_note* notes, int64_t count, Version version) {
  const auto size = count_in(
      count, version == Version::V3_0 ? kMaxKeyedNotes : kMaxMarkedNotes, "public notes");
  need(notes || !size, "the notes pointer is NULL");
  KeyedNotes result;
  std::size_t bytes = 0;
  for (std::size_t i = 0; i < size; ++i) {
    const auto& n = notes[i];
    const auto key = text_in(n.key, kMaxNameBytes, "the note key");
    auto entry = result.try_emplace(key);
    if (!entry.second) throw Error("X3", "duplicate note key " + key, keyed_note_path(key));
    auto& value = entry.first->second;
    switch (n.kind) {
      case GAMUT_EXCHANGE_NOTE_TEXT:
        need(n.text != nullptr, "the note text is NULL");
        value = text_in(n.text, kMaxInputBytes, "the note text");
        break;
      case GAMUT_EXCHANGE_NOTE_INT64: value = n.integer; break;
      case GAMUT_EXCHANGE_NOTE_FLOAT64: value = n.real; break;
      default: throw Error("", "unknown public note kind " + std::to_string(n.kind));
    }
    count_note_bytes(bytes, key, value);
  }
  check_keyed_notes(result, version);
  return result;
}

void note_out(const KeyedNotes& notes, int64_t index, char* key, std::size_t key_size, int* kind,
              char* text, std::size_t text_size, int64_t* integer, double* real) {
  need(index >= 0 && index < count_of(notes.size()), "public note index out of range");
  const auto& entry = *std::next(notes.begin(), index);
  const auto* str = std::get_if<std::string>(&entry.second);
  if (str) text_fits(*str, text, text_size, "the note text");
  text_out(entry.first, key, key_size, "the note key");
  if (str) {
    put(kind, int{GAMUT_EXCHANGE_NOTE_TEXT});
    text_out(*str, text, text_size, "the note text");
  } else if (const auto* number = std::get_if<int64_t>(&entry.second)) {
    put(kind, int{GAMUT_EXCHANGE_NOTE_INT64});
    put(integer, *number);
  } else {
    put(kind, int{GAMUT_EXCHANGE_NOTE_FLOAT64});
    put(real, std::get<double>(entry.second));
  }
}

}  // namespace capi
}  // namespace exchange
}  // namespace gamut_core

extern "C" {

const char* gamut_exchange_format(void) { return ex::kExchangeFormat; }

int gamut_exchange_identify(const char* path, int* reader, gamut_error* err) {
  const gamut_core::internal::DeliverNotices notices;
  try {
    clear(err);
    need(reader != nullptr, "reader is NULL");
    *reader = 0;
    const Lock lock(hdf5_mutex());
    switch (ex::identify(text_in(path, kMaxPathBytes, "the path"))) {
      case ex::ReaderKind::LegacyData:
        *reader = GAMUT_EXCHANGE_V1_DATA;
        break;
      case ex::ReaderKind::LegacyModel:
        *reader = GAMUT_EXCHANGE_V1_MODEL;
        break;
      case ex::ReaderKind::Study:
        *reader = GAMUT_EXCHANGE_STUDY;
        break;
      case ex::ReaderKind::Contract:
        *reader = GAMUT_EXCHANGE_CONTRACT;
        break;
    }
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_options_new(gamut_exchange_options** out, gamut_error* err) {
  try {
    clear(err);
    need(out != nullptr, "out is NULL");
    *out = new gamut_exchange_options;
    return 0;
  } catch (...) {
    return fail(err);
  }
}

void gamut_exchange_options_release(gamut_exchange_options* o) { delete o; }

int gamut_append_files_with(const char* dst_path, const char* const* src_paths, int64_t count,
                            const gamut_exchange_options* options, int64_t* rows_added, gamut_strings** remarks,
                            gamut_error* err) {
  JoinReport report(remarks);
  const gamut_core::internal::DeliverNotices notices;
  try {
    const Lock lock(hdf5_mutex());
    clear(err);
    need(count >= 0 && (count == 0 || src_paths != nullptr), "src_paths holds count source paths");
    if (options) {
      need(!options->version && !options->level && !options->memory && !options->as_read &&
               !options->use_model_constants && options->stated.texts.empty() &&
               options->stated.notes.empty(),
           "append takes only marking, marking_from, strict and fill_missing_results. To change notes or descriptive text, use create_revision");
    }
    std::vector<std::string> paths;
    for (int64_t k = 0; k < count; ++k) paths.push_back(text_in(src_paths[k], kMaxPathBytes, "the source path"));
    const auto n = gamut_core::internal::append_files_with(text_in(dst_path, kMaxPathBytes, "the destination path"),
                                                           paths, options ? options->stated : ex::Stated{},
                                                           options && options->strict, report.prepare());
    report.deliver();
    put(rows_added, n);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_options_set(gamut_exchange_options* o, const char* key, const char* value,
                               gamut_error* err) {
  try {
    clear(err);
    need(o != nullptr, "the options are NULL");
    const std::string name = text_in(key, ex::kMaxNameBytes, "the option");
    set_option(*o, name, text_in(value, ex::kMaxTextBytes, name.c_str()));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_options_set_notes(gamut_exchange_options* o, const gamut_exchange_note* notes,
                                     int64_t count, gamut_error* err) {
  try {
    clear(err);
    need(o != nullptr, "the options are NULL");
    o->stated.notes = notes_in(notes, count, ex::kLatest);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_validate(gamut_exchange* s, gamut_error* err) {
  try {
    const Lock lock(hdf5_mutex());
    clear(err);
    const ex::Study& study = study_of(static_cast<const gamut_exchange*>(s));
    if (study.stored) {
      study.stored->check_all();
    } else {
      ex::validate(study);
    }
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_checked(const gamut_exchange* s, int* all, gamut_error* err) {
  try {
    clear(err);
    const ex::Study& study = study_of(s);
    put(all, !study.stored || study.stored->all_checked() ? 1 : 0);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_new(gamut_exchange** out, gamut_error* err) {
  try {
    clear(err);
    need(out != nullptr, "out is NULL");
    *out = new gamut_exchange();
    return 0;
  } catch (...) {
    return fail(err);
  }
}

void gamut_exchange_release(gamut_exchange* s) {
  if (s == nullptr) return;
  // It may close a file.
  const Lock lock(hdf5_mutex());
  delete s;
}

int gamut_exchange_set_text(gamut_exchange* s, const char* key, const char* value,
                            gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    ex::Metadata next = study.metadata;
    const std::string given = text_in(key, ex::kMaxNameBytes, "the key");
    std::optional<std::string> text;
    if (value != nullptr) text = text_in(value, kMaxInputBytes, "the value");
    if (given == kDerivedFromKey) {
      next.derived_from = text ? ex::split_names(*text) : std::vector<std::string>();
    } else if (given == kTrainedOnKey) {
      next.trained_on = text ? ex::split_names(*text) : std::vector<std::string>();
    } else {
      *text_slot(next, given) = std::move(text);
    }
    ex::check_metadata(next);
    study.metadata = std::move(next);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

namespace {

int set_shown(gamut_exchange* s, const char* name, const char* value, std::string ex::Shown::*part,
              const std::string& what, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    const std::string given = value ? text_in(value, kMaxInputBytes, ("the " + what).c_str()) : "";
    need(value == nullptr || !given.empty(), "the " + what + " is empty; NULL removes it");
    const std::string named = text_in(name, kMaxInputBytes, "the name");
    ex::Shown* slot = shown_slot(study, named);
    ex::Shown next = *slot;
    next.*part = given;
    ex::check_shown(next, named);
    *slot = std::move(next);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int shown_out(const gamut_exchange* s, const char* name, char* value, size_t size, size_t* length,
              int* present, std::string ex::Shown::*part, const char* what, gamut_error* err) {
  try {
    clear(err);
    const std::string& given =
        shown_slot(study_of(s), text_in(name, kMaxInputBytes, "the name"))->*part;
    if (!given.empty()) text_out(given, value, size, what);
    put(length, given.size());
    put(present, given.empty() ? 0 : 1);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

}  // namespace

int gamut_exchange_set_long_name(gamut_exchange* s, const char* name, const char* long_name,
                                    gamut_error* err) {
  return set_shown(s, name, long_name, &ex::Shown::name, "long name", err);
}

int gamut_exchange_set_description(gamut_exchange* s, const char* name, const char* description,
                                   gamut_error* err) {
  return set_shown(s, name, description, &ex::Shown::description, "description", err);
}

int gamut_exchange_set_notes(gamut_exchange* s, const gamut_exchange_note* notes,
                             int64_t count, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    study.metadata.keyed_notes = notes_in(notes, count, study.version);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_note_count(const gamut_exchange* s, int64_t* count, gamut_error* err) {
  try {
    clear(err);
    put(count, count_of(study_of(s).metadata.keyed_notes.size()));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_note_at(
    const gamut_exchange* s, int64_t index, char* key, size_t key_size, int* kind,
    char* text, size_t text_size, int64_t* integer, double* real, gamut_error* err) {
  try {
    clear(err);
    note_out(study_of(s).metadata.keyed_notes, index, key, key_size, kind, text, text_size,
             integer, real);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_set_revision(gamut_exchange* s, int64_t revision, int has_parent,
                                int64_t parent_revision, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    ex::Metadata next = study.metadata;
    next.revision = revision;
    next.parent_revision = has_parent != 0 ? std::optional<std::int64_t>(parent_revision)
                                           : std::nullopt;
    ex::check_metadata(next);
    study.metadata = std::move(next);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_set_rows(gamut_exchange* s, const int64_t* ids, int64_t n, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    ex::check_replacement_rows(study, count_in(n, limit(study, ex::kMaxRows), "row IDs"));
    std::vector<std::int64_t> rows = array_in(ids, n, limit(study, ex::kMaxRows), "row IDs");
    ex::check_rows(rows);
    study.rows = std::move(rows);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_add_support(gamut_exchange* s, const char* name, const char* units,
                               const int64_t* site_ids, int64_t n_sites, const double* points,
                               int64_t n_point_values, gamut_error* err) {
  return gamut_exchange_add_support_nd(s, name, units, 2, site_ids, n_sites, points,
                                       n_point_values, err);
}

int gamut_exchange_add_support_nd(
    gamut_exchange* s, const char* name, const char* units, int64_t dimensions,
    const int64_t* site_ids, int64_t n_sites, const double* points, int64_t n_point_values,
    gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    room(study, study.supports.size(), ex::kMaxSupports, "supports");
    ex::Support sup;
    sup.name = text_in(name, kMaxInputBytes, "the name");
    sup.units = text_in(units, kMaxInputBytes, "the units");
    const auto count = count_in(n_sites, limit(study, ex::kMaxSites), "site IDs");
    sup.dimensions = count_in(dimensions, SIZE_MAX, "dimensions");
    ex::check_site_counts(count, count_in(n_point_values, limit(study, ex::kMaxDimensions * ex::kMaxSites), "coordinates"),
                          ex::support_path(sup.name), sup.dimensions);
    ex::check_bytes_with(study, ex::Piece::Support, count, sup.dimensions);
    sup.site_ids = array_in(site_ids, n_sites, limit(study, ex::kMaxSites), "site IDs");
    sup.points = array_in(points, n_point_values, limit(study, ex::kMaxDimensions * ex::kMaxSites), "coordinates");
    ex::check_unused(study, sup.name, ex::support_path(sup.name));
    ex::check_support(sup);
    study.supports.push_back(std::move(sup));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_add_position_field_support(
    gamut_exchange* s, const char* name, const char* units, int64_t dimensions,
    const int64_t* site_ids, int64_t n_sites, const double* reference_points,
    int64_t n_point_values, const char* vector, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    ex::Support sup;
    sup.kind = ex::SupportKind::PositionFields;
    sup.name = text_in(name, kMaxInputBytes, "the name");
    if (study.version == ex::Version::V3_0) ex::check_unmarked_kind(sup);
    sup.units = text_in(units, kMaxInputBytes, "the units");
    sup.position_vector = text_in(vector, kMaxInputBytes, "the vector");
    sup.dimensions = count_in(dimensions, SIZE_MAX, "dimensions");
    sup.reference = reference_points != nullptr;
    need(sup.reference || n_point_values == 0,
         "the reference points are NULL and counted; pass NULL and 0 for no reference shape");
    sup.site_ids = array_in(site_ids, n_sites, limit(study, ex::kMaxSites), "site IDs");
    if (sup.reference) {
      sup.points = array_in(reference_points, n_point_values,
                            limit(study, ex::kMaxDimensions * ex::kMaxSites), "coordinates");
    }
    ex::check_unused(study, sup.name, ex::support_path(sup.name));
    ex::check_support(sup);
    study.supports.push_back(std::move(sup));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_set_cells(
    gamut_exchange* s, const char* support, const int64_t* cell_ids, int64_t n_cells,
    const uint8_t* types, int64_t n_types, const int64_t* offsets, int64_t n_offsets,
    const int64_t* node_ids, int64_t n_node_ids, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    const auto name = text_in(support, kMaxInputBytes, "the support");
    const auto count = count_in(n_cells, limit(study, ex::kMaxSites), "cell IDs");
    const auto refs = count_in(n_node_ids, limit(study, ex::kMaxValues), "cell node IDs");
    ex::check_cell_counts(count, count_in(n_types, limit(study, ex::kMaxSites), "cell types"),
                          count_in(n_offsets, limit(study, ex::kMaxSites + 1), "cell offsets"),
                          refs, ex::support_path(name));
    ex::check_cell_bytes_with(study, count, refs);
    ex::set_cells(study, name, {array_in(cell_ids, n_cells, limit(study, ex::kMaxSites), "cell IDs"),
                                array_in(types, n_types, limit(study, ex::kMaxSites), "cell types"),
                                array_in(offsets, n_offsets, limit(study, ex::kMaxSites + 1), "cell offsets"),
                                array_in(node_ids, n_node_ids, limit(study, ex::kMaxValues), "cell node IDs")});
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_set_changing_cells(
    gamut_exchange* s, const char* support, const int64_t* instance_offsets, int64_t n_boundaries,
    const int64_t* cell_ids, int64_t n_cells, const uint8_t* types, int64_t n_types,
    const int64_t* offsets, int64_t n_offsets, const int64_t* node_ids, int64_t n_node_ids,
    gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    const auto name = text_in(support, kMaxInputBytes, "the support");
    const ex::ChangingCellCounts counts{
        count_in(n_cells, limit(study, ex::kMaxSites), "cell IDs"),
        count_in(n_types, limit(study, ex::kMaxSites), "cell types"),
        count_in(n_offsets, limit(study, ex::kMaxSites + 1), "cell offsets"),
        count_in(n_node_ids, limit(study, ex::kMaxValues), "cell node IDs"),
        count_in(n_boundaries, limit(study, ex::kMaxSites + 1), "instance boundaries")};
    ex::check_changing_cell_bytes_with(study, name, counts);
    ex::set_changing_cells(
        study, name, {array_in(cell_ids, n_cells, limit(study, ex::kMaxSites), "cell IDs"),
                      array_in(types, n_types, limit(study, ex::kMaxSites), "cell types"),
                      array_in(offsets, n_offsets, limit(study, ex::kMaxSites + 1), "cell offsets"),
                      array_in(node_ids, n_node_ids, limit(study, ex::kMaxValues), "cell node IDs"),
                      array_in(instance_offsets, n_boundaries, limit(study, ex::kMaxSites + 1),
                               "instance boundaries")});
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_add_moving_support(
    gamut_exchange* s, const char* name, const char* units, int64_t dimensions,
    const int64_t* instance_ids, int64_t n_instances, const int64_t* site_ids, int64_t n_sites,
    const double* points, int64_t n_point_values, const int64_t* selectors, int64_t n_selectors,
    const char* group, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    ex::Support sup;
    sup.kind = ex::SupportKind::Moving;
    room(study, study.supports.size(), ex::kMaxSupports, "supports");
    sup.name = text_in(name, kMaxInputBytes, "the name");
    sup.units = text_in(units, kMaxInputBytes, "the units");
    sup.group = link_in(group);
    sup.dimensions = count_in(dimensions, SIZE_MAX, "dimensions");
    // Check the whole shape and the study budget before touching a buffer.
    const ex::MovingCounts counts{count_in(n_instances, limit(study, ex::kMaxSites), "instance IDs"),
                                  count_in(n_sites, limit(study, ex::kMaxSites), "site IDs"),
                                  count_in(n_selectors, limit(study, ex::kMaxRows), "selectors"),
                                  count_in(n_point_values, limit(study, ex::kMaxValues), "coordinates"),
                                  sup.dimensions};
    ex::check_moving_bytes_with(study, counts, ex::support_path(sup.name));
    sup.instance_ids = array_in(instance_ids, n_instances, limit(study, ex::kMaxSites), "instance IDs");
    sup.site_ids = array_in(site_ids, n_sites, limit(study, ex::kMaxSites), "site IDs");
    sup.points = array_in(points, n_point_values, limit(study, ex::kMaxValues), "coordinates");
    sup.selectors = array_in(selectors, n_selectors, limit(study, ex::kMaxRows), "selectors");
    ex::add_moving_support(study, std::move(sup));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_add_changing_support(gamut_exchange* s, const char* name, const char* units,
                                        const int64_t* instance_ids, int64_t n_instances,
                                        const int64_t* geometry, int64_t n_geometry,
                                        const int64_t* site_ids, int64_t n_sites,
                                        const double* points, int64_t n_point_values,
                                        const int64_t* selectors, int64_t n_selectors,
                                        gamut_error* err) {
  return gamut_exchange_add_changing_support_nd(
      s, name, units, 2, instance_ids, n_instances, geometry, n_geometry, site_ids, n_sites,
      points, n_point_values, selectors, n_selectors, err);
}

int gamut_exchange_add_changing_support_nd(
    gamut_exchange* s, const char* name, const char* units, int64_t dimensions,
    const int64_t* instance_ids, int64_t n_instances, const int64_t* geometry, int64_t n_geometry,
    const int64_t* site_ids, int64_t n_sites, const double* points, int64_t n_point_values,
    const int64_t* selectors, int64_t n_selectors, gamut_error* err) {
  return gamut_exchange_add_changing_support_with_group(
      s, name, units, dimensions, instance_ids, n_instances, geometry, n_geometry, site_ids,
      n_sites, points, n_point_values, selectors, n_selectors, nullptr, err);
}

int gamut_exchange_add_changing_support_with_group(
    gamut_exchange* s, const char* name, const char* units, int64_t dimensions,
    const int64_t* instance_ids, int64_t n_instances, const int64_t* geometry, int64_t n_geometry,
    const int64_t* site_ids, int64_t n_sites, const double* points, int64_t n_point_values,
    const int64_t* selectors, int64_t n_selectors, const char* group, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    room(study, study.supports.size(), ex::kMaxSupports, "supports");
    std::string sup_name = text_in(name, kMaxInputBytes, "the name");
    std::string sup_units = text_in(units, kMaxInputBytes, "the units");
    const std::string path = ex::support_path(sup_name);
    ex::check_unused(study, sup_name, path);
    // Every length, and the bytes they make with the derived row offsets,
    // before any array is read.
    const ex::CatalogCounts c{count_in(n_instances, limit(study, ex::kMaxSites), "instance IDs"),
                              count_in(n_geometry, limit(study, ex::kMaxSites + 1), "geometry offsets"),
                              count_in(n_sites, limit(study, ex::kMaxSites), "site IDs"),
                              count_in(n_selectors, limit(study, ex::kMaxRows), "selectors"),
                              count_in(dimensions, SIZE_MAX, "dimensions")};
    ex::check_site_counts(c.sites, count_in(n_point_values, limit(study, ex::kMaxDimensions * ex::kMaxSites), "coordinates"),
                          path, c.dimensions);
    ex::check_catalog_bytes_with(study, c, path);
    ex::Support sup = ex::changing_support(
        std::move(sup_name), std::move(sup_units),
        array_in(instance_ids, n_instances, limit(study, ex::kMaxSites), "instance IDs"),
        array_in(geometry, n_geometry, limit(study, ex::kMaxSites + 1), "geometry offsets"),
        array_in(site_ids, n_sites, limit(study, ex::kMaxSites), "site IDs"),
        array_in(points, n_point_values, limit(study, ex::kMaxDimensions * ex::kMaxSites), "coordinates"),
        array_in(selectors, n_selectors, limit(study, ex::kMaxRows), "selectors"), c.dimensions, link_in(group));
    ex::add_changing_support(study, std::move(sup));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_begin_moving_support(gamut_exchange* s, const char* name, const char* units,
                                        int64_t dimensions, const int64_t* instance_ids,
                                        int64_t n_instances, const int64_t* site_ids,
                                        int64_t n_sites, const int64_t* selectors,
                                        int64_t n_selectors, const char* group,
                                        gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    room(study, study.supports.size(), ex::kMaxSupports, "supports");
    ex::Support sup;
    sup.kind = ex::SupportKind::Moving;
    sup.name = text_in(name, kMaxInputBytes, "the name");
    sup.units = text_in(units, kMaxInputBytes, "the units");
    sup.group = link_in(group);
    sup.dimensions = count_in(dimensions, SIZE_MAX, "dimensions");
    const std::size_t sites = limit(study, ex::kMaxSites);
    sup.instance_ids = array_in(instance_ids, n_instances, sites, "instance IDs");
    sup.site_ids = array_in(site_ids, n_sites, sites, "site IDs");
    sup.selectors = array_in(selectors, n_selectors, limit(study, ex::kMaxRows), "selectors");
    s->geometry.emplace(study, std::move(sup), 0);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_begin_changing_support(
    gamut_exchange* s, const char* name, const char* units, int64_t dimensions,
    const int64_t* instance_ids, int64_t n_instances, const int64_t* site_offsets,
    int64_t n_site_offsets, const int64_t* cell_offsets, int64_t n_cell_offsets,
    int64_t n_node_ids, const int64_t* selectors, int64_t n_selectors, const char* group,
    gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    room(study, study.supports.size(), ex::kMaxSupports, "supports");
    ex::Support sup;
    sup.kind = ex::SupportKind::Changing;
    sup.name = text_in(name, kMaxInputBytes, "the name");
    sup.units = text_in(units, kMaxInputBytes, "the units");
    sup.group = link_in(group);
    sup.dimensions = count_in(dimensions, SIZE_MAX, "dimensions");
    const std::size_t most = limit(study, ex::kMaxSites);
    sup.instance_ids = array_in(instance_ids, n_instances, most, "instance IDs");
    sup.geometry = array_in(site_offsets, n_site_offsets, most + 1, "site offsets");
    if (cell_offsets != nullptr || n_cell_offsets != 0) {
      sup.cells.emplace();
      sup.cells->instance_offsets = array_in(cell_offsets, n_cell_offsets, most + 1, "cell offsets");
    }
    const std::size_t refs = count_in(n_node_ids, limit(study, ex::kMaxValues), "cell node IDs");
    need(sup.cells || refs == 0, "node IDs are declared without cells");
    sup.selectors = array_in(selectors, n_selectors, limit(study, ex::kMaxRows), "selectors");
    s->geometry.emplace(study, std::move(sup), refs);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_write_instance(gamut_exchange* s, int64_t instance_id, const int64_t* site_ids,
                                  int64_t n_sites, const double* points, int64_t n_point_values,
                                  const int64_t* cell_ids, const uint8_t* types, int64_t n_cells,
                                  const int64_t* offsets, int64_t n_offsets,
                                  const int64_t* node_ids, int64_t n_node_ids, gamut_error* err) {
  try {
    clear(err);
    ex::GeometrySupply& supply = geometry_of(s);
    const auto given = [](const void* p, int64_t n, const char* what) {
      const std::size_t count = count_in(n, kAnyCount, what);
      need(count == 0 || p != nullptr, std::string("the pointer to the ") + what + " is NULL");
      return count;
    };
    ex::InstancePart part;
    part.sites = given(site_ids, n_sites, "site IDs");
    part.coordinates = given(points, n_point_values, "coordinates");
    part.cells = given(cell_ids, n_cells, "cell IDs");
    given(types, n_cells, "cell types");
    part.n_offsets = given(offsets, n_offsets, "cell offsets");
    part.refs = given(node_ids, n_node_ids, "cell node IDs");
    part.site_ids = site_ids;
    part.points = points;
    part.cell_ids = cell_ids;
    part.types = types;
    part.offsets = offsets;
    part.node_ids = node_ids;
    supply.append(instance_id, part);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_write_no_instance(gamut_exchange* s, int64_t instance_id, int reason,
                                     gamut_error* err) {
  try {
    clear(err);
    need(reason >= 0 && reason <= 255, "reason " + std::to_string(reason) + " is no reason code");
    geometry_of(s).append_none(instance_id, static_cast<std::uint8_t>(reason));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_finish_support(gamut_exchange* s, gamut_error* err) {
  try {
    const Lock lock(hdf5_mutex());
    clear(err);
    geometry_of(s).add_to(s->study);
    s->geometry.reset();
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_discard_support(gamut_exchange* s, gamut_error* err) {
  try {
    clear(err);
    geometry_of(s);
    s->geometry.reset();
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_add_quantity(gamut_exchange* s, const char* name, const char* units,
                                const char* support, const double* values, int64_t n_values,
                                gamut_error* err) {
  try {
    clear(err);
    add_quantity_to(buildable(s), name, units, support, {}, values, n_values);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_add_quantity_on_axes(gamut_exchange* s, const char* name, const char* units,
                                        const char* support, const char* const* axes,
                                        int64_t n_axes, const double* values, int64_t n_values,
                                        gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    add_quantity_to(study, name, units, support,
                    names_in(axes, n_axes, ex::kMaxQuantityAxes, "axes"), values, n_values);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_add_quantity_with_reasons(gamut_exchange* s, const char* name,
                                             const char* units, const char* support,
                                             const char* const* axes, int64_t n_axes,
                                             const double* values, int64_t n_values,
                                             const uint8_t* reasons, int64_t n_reasons,
                                             gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    add_quantity_to(study, name, units, support,
                    names_in(axes, n_axes, ex::kMaxQuantityAxes, "axes"), values, n_values,
                    reasons, n_reasons);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_plan_quantity(
    gamut_exchange* s, const char* name, const char* units, const char* support,
    const char* const* axes, int64_t n_axes, int dtype, int association,
    int* roles, int64_t* extents, int64_t capacity, int64_t* rank, int64_t* n_values,
    gamut_error* err) {
  try {
    clear(err);
    const ex::Study& study = buildable(s);
    const DType type = quantity_dtype_in(dtype);
    ex::Association at;
    switch (association) {
      case GAMUT_EXCHANGE_ROW_VALUES: at = ex::Association::Row; break;
      case GAMUT_EXCHANGE_SITE_VALUES: at = ex::Association::Node; break;
      case GAMUT_EXCHANGE_CELL_VALUES: at = ex::Association::Cell; break;
      case GAMUT_EXCHANGE_CONSTANT: at = ex::Association::Constant; break;
      default: throw Error("", "unknown quantity association " + std::to_string(association));
    }
    const auto supply = declare_quantity(
        study, name, units, support, names_in(axes, n_axes, ex::kMaxQuantityAxes, "axes"), type, at);
    const auto& dims = supply.shape().dims;
    fits(roles, capacity, dims.size(), "the roles");
    fits(extents, capacity, dims.size(), "the extents");
    for (std::size_t k = 0; k < dims.size(); ++k) {
      if (roles) roles[k] = role_of(dims[k].role);
      if (extents) extents[k] = static_cast<int64_t>(dims[k].extent);
    }
    put(rank, count_of(dims.size()));
    put(n_values, count_of(supply.expected()));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_add_typed_quantity(gamut_exchange* s, const char* name, const char* units,
                                      const char* support, const char* const* axes,
                                      int64_t n_axes, int dtype, const void* values,
                                      int64_t n_values, const uint8_t* reasons, int64_t n_reasons,
                                      gamut_error* err) {
  return add_typed_quantity(std::nullopt, s, name, units, support, axes, n_axes,
                            dtype, values, n_values, reasons, n_reasons, err);
}

int gamut_exchange_add_cell_quantity(
    gamut_exchange* s, const char* name, const char* units, const char* support,
    const char* const* axes, int64_t n_axes, int dtype, const void* values, int64_t n_values,
    const uint8_t* reasons, int64_t n_reasons, gamut_error* err) {
  return add_typed_quantity(ex::Association::Cell, s, name, units, support, axes, n_axes,
                            dtype, values, n_values, reasons, n_reasons, err);
}

int gamut_exchange_add_constant(gamut_exchange* s, const char* name, const char* units, int dtype,
                                const void* value, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    // The type first: it says what the caller's value is, read as that type.
    switch (quantity_dtype_in(dtype)) {
      case DType::Float32:
        add_constant_to(study, name, units, static_cast<const float*>(value));
        break;
      case DType::Int64:
        add_constant_to(study, name, units, static_cast<const std::int64_t*>(value));
        break;
      default:
        add_constant_to(study, name, units, static_cast<const double*>(value));
        break;
    }
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_set_relation(gamut_exchange* s, const char* quantity, const char* of,
                                const char* statistic, const char* method, int has_q, double q,
                                const char* with_respect_to, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    const std::string name = text_in(quantity, kMaxInputBytes, "the quantity");
    ex::Relation r;
    r.of = optional_text_in(of, "of");
    r.statistic = optional_text_in(statistic, "the statistic");
    r.method = optional_text_in(method, "the method");
    r.with_respect_to = optional_text_in(with_respect_to, "with_respect_to");
    if (has_q != 0) r.q = q;
    // Every part NULL and no q clears it; anything else is decided whole.
    ex::set_relation(study, name, std::move(r));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_quantity_relation(const gamut_exchange* s, int64_t index, int* present,
                                     char* of, size_t of_size, char* statistic,
                                     size_t statistic_size, char* method, size_t method_size,
                                     int* has_q, double* q, char* with_respect_to,
                                     size_t with_respect_to_size, gamut_error* err) {
  try {
    clear(err);
    const ex::Relation& r = quantity_at(s, index).relation;
    const bool any = !r.empty();
    if (any) {
      text_fits(r.of, of, of_size, "of");
      text_fits(r.statistic, statistic, statistic_size, "the statistic");
      text_fits(r.method, method, method_size, "the method");
      text_fits(r.with_respect_to, with_respect_to, with_respect_to_size, "with_respect_to");
    }
    put(present, any ? 1 : 0);
    if (!any) return 0;
    text_out(r.of, of, of_size, "of");
    text_out(r.statistic, statistic, statistic_size, "the statistic");
    text_out(r.method, method, method_size, "the method");
    text_out(r.with_respect_to, with_respect_to, with_respect_to_size, "with_respect_to");
    put(has_q, r.q ? 1 : 0);
    if (r.q) put(q, *r.q);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_set_round_bits(gamut_exchange* s, const char* quantity, int present,
                                  int64_t bits, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    const std::string name = text_in(quantity, kMaxInputBytes, "the quantity");
    ex::set_round_bits(study, name, present ? std::optional<std::int64_t>(bits) : std::nullopt);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_quantity_round_bits(const gamut_exchange* s, int64_t index, int* present,
                                       int64_t* bits, gamut_error* err) {
  try {
    clear(err);
    const auto& count = quantity_at(s, index).round_bits;
    put(present, count ? 1 : 0);
    if (count) put(bits, *count);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_set_component(gamut_exchange* s, const char* quantity,
                                 const char* vector, const char* axis, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    const std::string name = text_in(quantity, kMaxInputBytes, "the quantity");
    ex::set_component(study, name, {optional_text_in(vector, "the vector"),
                                    optional_text_in(axis, "the component axis")});
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_quantity_component(const gamut_exchange* s, int64_t index, int* present,
                                       char* vector, size_t vector_size, char* axis,
                                       size_t axis_size, gamut_error* err) {
  try {
    clear(err);
    const ex::Component& c = quantity_at(s, index).component;
    if (c.empty()) {
      put(present, 0);
      return 0;
    }
    // Who asks here takes x, y and z for the coordinates of the support.
    need(ex::component_without_frames(study_of(s), quantity_at(s, index)),
         "\"" + quantity_at(s, index).name + "\" is along " + c.axis +
             (c.frame.empty() ? " of a support that names its coordinates" : " of the frame \"" + c.frame + "\"") +
             "; gamut_exchange_quantity_frame_component describes it");
    text_fits(c.vector, vector, vector_size, "the vector");
    text_fits(c.axis, axis, axis_size, "the component axis");
    put(present, 1);
    text_out(c.vector, vector, vector_size, "the vector");
    text_out(c.axis, axis, axis_size, "the component axis");
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_declare_input(gamut_exchange* s, const char* quantity, const char* role,
                                 int has_limits, double lower, double upper, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    const std::string name = text_in(quantity, kMaxInputBytes, "the quantity");
    // NULL and "" stay apart: the core refuses an empty role.
    std::optional<std::string> given;
    if (role != nullptr) given = text_in(role, kMaxInputBytes, "the role");
    const bool limited = has_limits != 0;
    ex::declare_input(study, name, given, limited ? std::optional<double>(lower) : std::nullopt,
                      limited ? std::optional<double>(upper) : std::nullopt);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_quantity_input(const gamut_exchange* s, int64_t index, int* declared,
                                  char* role, size_t role_size, int* has_limits, double* lower,
                                  double* upper, gamut_error* err) {
  try {
    clear(err);
    const ex::Quantity& q = quantity_at(s, index);
    const bool any = !q.role.empty();
    if (any) text_fits(q.role, role, role_size, "the role");
    put(declared, any ? 1 : 0);
    if (!any) return 0;
    text_out(q.role, role, role_size, "the role");
    put(has_limits, q.lower ? 1 : 0);
    if (q.lower) {
      put(lower, *q.lower);
      put(upper, *q.upper);
    }
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_declare_result(gamut_exchange* s, const char* quantity, int result,
                                  gamut_error* err) {
  try {
    clear(err);
    need(result == 0 || result == 1, "result must be 0 or 1");
    ex::declare_result(buildable(s), text_in(quantity, kMaxInputBytes, "the quantity"), result != 0);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_new_at(const char* path, const gamut_exchange_options* options,
                          gamut_exchange** out, gamut_error* err) {
  try {
    const Lock lock(hdf5_mutex());
    clear(err);
    need(out != nullptr, "out is NULL");
    *out = nullptr;
    const std::string target = text_in(path, kMaxPathBytes, "the path");
    need(!target.empty(), "the path is empty");
    auto handle = std::make_unique<gamut_exchange>();
    handle->study.version = ex::kLatest;
    handle->study.spool = ex::Spool::begin(target, write_options(options));
    *out = handle.release();
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_begin_typed_quantity(gamut_exchange* s, const char* name, const char* units,
                                        const char* support, const char* const* axes,
                                        int64_t n_axes, int dtype, int association,
                                        int64_t* n_values, gamut_error* err) {
  try {
    clear(err);
    const ex::Study& study = buildable(s);
    const DType type = quantity_dtype_in(dtype);
    need(association >= GAMUT_EXCHANGE_ROW_VALUES && association <= GAMUT_EXCHANGE_CELL_VALUES,
         "association " + std::to_string(association) +
             " is not GAMUT_EXCHANGE_ROW_VALUES, _SITE_VALUES or _CELL_VALUES");
    const ex::Association at = association == GAMUT_EXCHANGE_ROW_VALUES    ? ex::Association::Row
                               : association == GAMUT_EXCHANGE_SITE_VALUES ? ex::Association::Node
                                                                           : ex::Association::Cell;
    ex::QuantitySupply supply = declare_quantity(
        study, name, units, support, names_in(axes, n_axes, ex::kMaxQuantityAxes, "axes"), type,
        at);
    const std::size_t expected = supply.expected();
    s->pending.emplace(std::move(supply));
    put(n_values, count_of(expected));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_write_typed_values(gamut_exchange* s, int64_t first, int dtype,
                                      const void* values, int64_t n_values,
                                      const uint8_t* reasons, int64_t n_reasons,
                                      gamut_error* err) {
  try {
    clear(err);
    ex::QuantitySupply& p = pending_of(s);
    const DType type = quantity_dtype_in(dtype);
    const std::size_t n = count_in(n_values, kAnyCount, "values");
    const std::size_t n_codes = count_in(n_reasons, kAnyCount, "reason codes");
    p.check_block(first, n, n_codes);
    check_pointers(values, n, reasons, n_codes);
    const std::uint8_t* codes = n_codes == 0 ? nullptr : reasons;
    switch (type) {
      case DType::Float32: p.append(static_cast<const float*>(values), n, codes); break;
      case DType::Int64: p.append(static_cast<const std::int64_t*>(values), n, codes); break;
      default: p.append(static_cast<const double*>(values), n, codes); break;
    }
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_begin_quantity(gamut_exchange* s, const char* name, const char* units,
                                  const char* support, const char* const* axes, int64_t n_axes,
                                  int64_t* n_values, gamut_error* err) {
  try {
    clear(err);
    const ex::Study& study = buildable(s);
    ex::QuantitySupply supply = declare_quantity(
        study, name, units, support, names_in(axes, n_axes, ex::kMaxQuantityAxes, "axes"));
    const std::size_t expected = supply.expected();
    s->pending.emplace(std::move(supply));
    put(n_values, count_of(expected));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_write_values(gamut_exchange* s, int64_t first, const double* values,
                                int64_t n_values, const uint8_t* reasons, int64_t n_reasons,
                                gamut_error* err) {
  try {
    clear(err);
    ex::QuantitySupply& p = pending_of(s);
    const std::size_t n = count_in(n_values, kAnyCount, "values");
    const std::size_t n_codes = count_in(n_reasons, kAnyCount, "reason codes");
    p.check_block(first, n, n_codes);
    check_pointers(values, n, reasons, n_codes);
    p.append(values, n, n_codes == 0 ? nullptr : reasons);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_finish_quantity(gamut_exchange* s, gamut_error* err) {
  try {
    clear(err);
    ex::QuantitySupply& supply = pending_of(s);
    supply.add_to(s->study);
    s->pending.reset();
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_discard_quantity(gamut_exchange* s, gamut_error* err) {
  try {
    clear(err);
    pending_of(s);
    s->pending.reset();
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_add_coordinate_axis(gamut_exchange* s, const char* name, const char* units,
                                       const double* coordinates, int64_t n, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    ex::Axis a;
    a.name = text_in(name, kMaxInputBytes, "the name");
    a.units = text_in(units, kMaxInputBytes, "the units");
    axis_room(study, n, limit(study, ex::kMaxAxisLength), "coordinates");
    a.coordinates = array_in(coordinates, n, limit(study, ex::kMaxAxisLength), "coordinates");
    add_axis_to(study, std::move(a));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_add_index_axis(gamut_exchange* s, const char* name, int64_t n,
                                  gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    ex::Axis a;
    a.name = text_in(name, kMaxInputBytes, "the name");
    a.kind = ex::AxisKind::Index;
    axis_room(study, n, limit(study, ex::kMaxAxisLength), "positions");
    a.length = static_cast<std::size_t>(n);
    add_axis_to(study, std::move(a));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_add_label_axis(gamut_exchange* s, const char* name, const char* const* labels,
                                  int64_t n, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    ex::Axis a;
    a.name = text_in(name, kMaxInputBytes, "the name");
    a.kind = ex::AxisKind::Labels;
    axis_room(study, n, limit(study, ex::kMaxLabels), "labels");
    a.labels = names_in(labels, n, limit(study, ex::kMaxLabels), "labels");
    add_axis_to(study, std::move(a));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_add_correspondence(gamut_exchange* s, const char* name,
                                      const char* from_support, const char* to_support,
                                      const int64_t* from_sites, const int64_t* to_sites,
                                      int64_t n_pairs, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    room(study, study.correspondences.size(), ex::kMaxCorrespondences, "correspondences");
    ex::Correspondence c;
    c.name = text_in(name, kMaxInputBytes, "the name");
    c.from = text_in(from_support, kMaxInputBytes, "the from support");
    c.to = text_in(to_support, kMaxInputBytes, "the to support");
    piece_room(study, ex::Piece::Correspondence, n_pairs, limit(study, ex::kMaxSites), "from site IDs");
    c.from_sites = array_in(from_sites, n_pairs, limit(study, ex::kMaxSites), "from site IDs");
    c.to_sites = array_in(to_sites, n_pairs, limit(study, ex::kMaxSites), "to site IDs");
    ex::check_unused(study, c.name, ex::correspondence_path(c.name));
    ex::check_correspondence(study, c);
    study.correspondences.push_back(std::move(c));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_add_row_label(gamut_exchange* s, const char* name, const char* role,
                                 const char* const* categories, int64_t n_categories, int dtype,
                                 const void* codes, int64_t n_codes, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    // The width first: it says what the caller's codes hold.
    ex::RowLabel l;
    l.dtype = label_dtype_in(dtype);
    l.name = text_in(name, kMaxInputBytes, "the name");
    l.role = text_in(role, kMaxInputBytes, "the role");
    room(study, study.labels.size(), ex::kMaxRowLabels, "row labels");
    l.categories = names_in(categories, n_categories, limit(study, ex::kMaxLabels), "categories");
    // One code per row and their bytes, before any code is read.
    const std::size_t n = count_in(n_codes, limit(study, ex::kMaxRows), "codes");
    const std::string path = ex::label_path(l.name);
    if (n != study.rows.size()) {
      throw Error("X5",
                  path + " is given " + std::to_string(n) + " codes for " +
                      std::to_string(study.rows.size()) + " rows; it has one per row",
                  path);
    }
    ex::check_bytes_with(study, ex::Piece::Label, n);
    l.codes = l.dtype == DType::Int64 ? codes_in<std::int64_t>(codes, n)
                                      : codes_in<std::int32_t>(codes, n);
    ex::add_row_label(study, std::move(l));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_row_label(const gamut_exchange* s, int64_t index, char* name,
                             size_t name_size, char* role, size_t role_size,
                             int64_t* n_categories, int* dtype, int64_t* n_codes,
                             gamut_error* err) {
  try {
    clear(err);
    const ex::RowLabel& l = at_index(study_of(s).labels, index, "row label");
    text_fits(l.name, name, name_size, "the name");
    text_fits(l.role, role, role_size, "the role");
    text_out(l.name, name, name_size, "the name");
    text_out(l.role, role, role_size, "the role");
    put(n_categories, count_of(l.categories.size()));
    put(dtype, static_cast<int>(l.dtype));
    put(n_codes, count_of(l.codes.size()));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_row_label_category(const gamut_exchange* s, int64_t index, int64_t position,
                                      char* category, size_t category_size, size_t* length,
                                      gamut_error* err) {
  try {
    clear(err);
    const ex::RowLabel& l = at_index(study_of(s).labels, index, "row label");
    if (study_of(s).stored) study_of(s).stored->decide_row_label(l.name);
    label_category_out(l, position, category, category_size, length);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_row_label_codes(const gamut_exchange* s, int64_t index, int dtype,
                                   void* codes, int64_t capacity, int64_t* n_codes,
                                   gamut_error* err) {
  try {
    clear(err);
    const ex::RowLabel& l = at_index(study_of(s).labels, index, "row label");
    label_codes_out(l, dtype, codes, capacity, n_codes);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_add_mesh_label(
    gamut_exchange* s, const char* name, const char* support, int dimension,
    const char* const* categories, int64_t n_categories, int dtype, const void* codes,
    int64_t n_codes, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    room(study, study.mesh_labels.size(), ex::kMaxMeshLabels, "mesh labels");
    ex::MeshLabel l;
    l.dtype = label_dtype_in(dtype);
    l.name = text_in(name, kMaxInputBytes, "the name");
    l.support = text_in(support, kMaxInputBytes, "the support");
    l.association = mesh_association(dimension);
    l.categories = names_in(categories, n_categories, limit(study, ex::kMaxLabels), "categories");
    const std::size_t n = count_in(n_codes, limit(study, ex::kMaxSites), "codes");
    const std::size_t expected = ex::check_mesh_label_shape(study, l);
    if (n != expected) {
      const std::string path = ex::mesh_label_path(l.name);
      throw Error("X5", path + " is given " + std::to_string(n) + " codes and needs " +
                            std::to_string(expected), path);
    }
    ex::check_bytes_with(study, ex::Piece::Label, n);
    l.codes = l.dtype == DType::Int64 ? codes_in<std::int64_t>(codes, n)
                                      : codes_in<std::int32_t>(codes, n);
    ex::add_mesh_label(study, std::move(l));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_mesh_label(
    const gamut_exchange* s, int64_t index, char* name, size_t name_size, char* support,
    size_t support_size, int* dimension, int64_t* n_categories, int* dtype,
    int64_t* n_codes, gamut_error* err) {
  try {
    clear(err);
    const auto& l = at_index(study_of(s).mesh_labels, index, "mesh label");
    text_fits(l.name, name, name_size, "the name");
    text_fits(l.support, support, support_size, "the support");
    text_out(l.name, name, name_size, "the name");
    text_out(l.support, support, support_size, "the support");
    put(dimension, l.association == ex::Association::Cell ? int(GAMUT_EXCHANGE_CELL_DIMENSION)
                                                         : int(GAMUT_EXCHANGE_SITE_DIMENSION));
    put(n_categories, count_of(l.categories.size()));
    put(dtype, static_cast<int>(l.dtype));
    put(n_codes, count_of(l.codes.size()));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_mesh_label_category(
    const gamut_exchange* s, int64_t index, int64_t position, char* category,
    size_t category_size, size_t* length, gamut_error* err) {
  try {
    clear(err);
    const auto& l = at_index(study_of(s).mesh_labels, index, "mesh label");
    if (study_of(s).stored) {
      study_of(s).stored->decide_mesh_label(static_cast<std::size_t>(index));
    }
    label_category_out(l, position, category, category_size, length);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_mesh_label_codes(
    const gamut_exchange* s, int64_t index, const char* support, int dimension, int dtype,
    void* codes, int64_t capacity, int64_t* n_codes, gamut_error* err) {
  try {
    clear(err);
    const auto& l = at_index(study_of(s).mesh_labels, index, "mesh label");
    need(l.support == text_in(support, kMaxInputBytes, "the support") &&
             l.association == mesh_association(dimension),
         l.name + " does not label the requested dimension of that support");
    label_codes_out(l, dtype, codes, capacity, n_codes);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_set_generalisation_group(gamut_exchange* s, const char* label,
                                            gamut_error* err) {
  try {
    clear(err);
    ex::set_generalisation_group(buildable(s), link_in(label));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_get_generalisation_group(const gamut_exchange* s, int* present, char* label,
                                            size_t label_size, gamut_error* err) {
  try {
    clear(err);
    link_out(study_of(s).generalisation_group, present, label, label_size);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_set_run_group(gamut_exchange* s, const char* quantity, const char* label,
                                 gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = buildable(s);
    ex::set_run_group(study, text_in(quantity, kMaxInputBytes, "the quantity"), link_in(label));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_quantity_run_group(const gamut_exchange* s, int64_t index, int* present,
                                      char* label, size_t label_size, gamut_error* err) {
  try {
    clear(err);
    link_out(quantity_at(s, index).run_group, present, label, label_size);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_create(const gamut_exchange* s, const char* path, gamut_error* err) {
  return gamut_exchange_create_with(s, path, nullptr, err);
}

int gamut_exchange_create_with(const gamut_exchange* s, const char* path,
                               const gamut_exchange_options* options, gamut_error* err) {
  const gamut_core::internal::DeliverNotices notices;
  try {
    const Lock lock(hdf5_mutex());
    clear(err);
    const ex::Study& study = study_of(s);
    // Once published, nothing here throws: what was left untidied goes
    // straight into the cleared message.
    const std::string target = text_in(path, kMaxPathBytes, "the path");
    if (study.spool && !study.spool->finished() && ex::same_path(study.spool->path(), target)) {
      need(options == nullptr,
           "the options of this file were given when it was begun with gamut_exchange_new_at");
      Saving saving(s, ex::kLatest);
      const ex::Version version = study.spool->options().version;
      ex::publish_spooled(saving.study(), *study.spool, message_of(err), message_size(err));
      tell_left_out(target, saving.study(), version);
      saving.done();
      return 0;
    }
    // The file a study was begun with keeps its options, also when a failure
    // has sent the study elsewhere meanwhile.
    const bool begun = study.spool && options == nullptr && ex::same_path(study.spool->path(), target);
    const ex::WriteOptions how = begun ? study.spool->options() : write_options(options);
    Saving saving(s, how.version);
    ex::publish_study(saving.study(), target, message_of(err), message_size(err), how);
    // A study being built has its version ids beside it.
    tell_left_out(target, how.version == ex::Version::V3_0 ? saved_study(s) : saving.study(), how.version);
    saving.done();
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_open(const char* path, gamut_exchange** out, gamut_error* err) {
  return gamut_exchange_open_with(path, nullptr, out, err);
}

int gamut_exchange_open_with(const char* path, const gamut_exchange_options* options,
                             gamut_exchange** out, gamut_error* err) {
  const gamut_core::internal::DeliverNotices notices;
  try {
    const Lock lock(hdf5_mutex());
    clear(err);
    need(out != nullptr, "out is NULL");
    *out = nullptr;
    auto handle = std::make_unique<gamut_exchange>();
    const std::string from = text_in(path, kMaxPathBytes, "the path");
    handle->study = ex::read_study(from, read_options(options));
    handle->opened = true;
    const ex::Metadata& m = handle->study.metadata;
    gamut_core::internal::marking_opened(m.marking.value_or(""), m.file_id.value_or(""), from);
    if (auto issue = ex::repeated_statistic(handle->study)) gamut_core::internal::tell(from, issue->what());
    const std::string runs = gamut_core::internal::RunLog::beside(from);
    if (gamut_core::internal::RunLog::left_at(runs)) {
      gamut_core::internal::tell(from, "\"" + runs + "\" remains beside \"" + from +
                                      "\". Open the study to add runs to check whether it already contains them and resume if needed");
    }
    *out = handle.release();
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_create_revision(const gamut_exchange* base, const gamut_exchange* batch,
                                   int64_t revision, const char* path, int64_t* appended,
                                   gamut_error* err) {
  return gamut_exchange_create_revision_with(base, batch, revision, path, nullptr, appended, nullptr, err);
}

int gamut_exchange_create_revision_with(const gamut_exchange* base, const gamut_exchange* batch,
                                        int64_t revision, const char* path,
                                        const gamut_exchange_options* options, int64_t* appended,
                                        gamut_strings** remarks, gamut_error* err) {
  JoinReport report(remarks);
  const gamut_core::internal::DeliverNotices notices;
  try {
    const Lock lock(hdf5_mutex());
    clear(err);
    const std::string target = text_in(path, kMaxPathBytes, "the path");
    need(!target.empty(), "the path is empty");
    const ex::Study& rows = own_study(batch);
    const ex::WriteOptions how = write_options(options, true);
    ex::JoinRemarks findings;
    const ex::Study next = ex::compose_revision(own_study(base), rows, revision, how.version, &findings,
                                                options != nullptr ? options->stated : ex::Stated());
    std::string gone = ex::left_out(next, how.version);
    if (!gone.empty()) findings.compare(std::move(gone));
    auto told = std::move(findings).finish(options && options->strict);
    const auto n = count_of(rows.rows.size());
    auto* list = report.prepare();
    ex::publish_study(next, target, message_of(err), message_size(err), how);
    tell_of(target, told);
    if (list) list->swap(told);
    report.deliver();
    put(appended, n);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_add_results(const gamut_exchange* base, const gamut_exchange* results,
                               int64_t revision, const char* path, int assume_same_study,
                               int missing_reason, const int64_t* status_rows,
                               const char* const* status_categories, int64_t n_status,
                               const gamut_exchange_options* options, int64_t* added,
                               int64_t* repeated, int64_t* compared, gamut_strings** remarks, gamut_error* err) {
  JoinReport report(remarks);
  const gamut_core::internal::DeliverNotices notices;
  try {
    const Lock lock(hdf5_mutex());
    clear(err);
    const std::string target = text_in(path, kMaxPathBytes, "the path");
    need(!target.empty(), "the path is empty");
    ex::ResultsOptions how;
    how.belong = assume_same_study != 0;
    need(missing_reason >= 0 && missing_reason <= GAMUT_EXCHANGE_NOT_APPLICABLE,
         "missing_reason " + std::to_string(missing_reason) +
             " is not 0 or a reason code GAMUT_EXCHANGE_NOT_OBSERVED to _NOT_APPLICABLE");
    if (missing_reason != 0) how.missing = static_cast<std::uint8_t>(missing_reason);
    const std::vector<std::int64_t> rows = rows_in(study_of(results), status_rows, n_status, "R5");
    const std::vector<std::string> categories =
        names_in(status_categories, n_status, kAnyCount, "status categories");
    for (std::size_t k = 0; k < rows.size(); ++k) how.status.emplace_back(rows[k], categories[k]);
    if (options != nullptr) how.stated = options->stated;
    need(!how.stated.fill_missing_results, "fill_missing_results is for append and create_revision");
    const ex::WriteOptions how_written = write_options(options, true);
    ex::AddedResults out =
        ex::add_results(own_study(base), own_study(results), revision, how);
    auto told = std::move(out.told).finish(options && options->strict);
    auto* list = report.prepare();
    ex::publish_study(out.next, target, message_of(err), message_size(err), how_written);
    tell_of(target, told);
    if (list) list->swap(told);
    report.deliver();
    put(added, static_cast<int64_t>(out.added));
    put(repeated, static_cast<int64_t>(out.repeated));
    put(compared, static_cast<int64_t>(out.compared));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_repack(const char* from, const char* to, const char* const* complete,
                          int64_t n_complete, const gamut_exchange_options* options,
                          gamut_error* err) {
  const gamut_core::internal::DeliverNotices notices;
  try {
    const Lock lock(hdf5_mutex());
    clear(err);
    const std::string source = text_in(from, kMaxPathBytes, "the path");
    const std::string target = text_in(to, kMaxPathBytes, "the path of the new file");
    need(!source.empty() && !target.empty(), "the path is empty");
    const std::vector<std::string> names =
        names_in(complete, n_complete, kAnyCount, "complete arrays");
    std::vector<std::string> told;
    ex::repack(source, target, {names.begin(), names.end()}, read_options(options),
               write_options(options, false, true), message_of(err), message_size(err), told);
    tell_of(target, told);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_count(const gamut_exchange* s, int what, int64_t* n, gamut_error* err) {
  try {
    clear(err);
    const ex::Study& study = study_of(s);
    switch (what) {
      case GAMUT_EXCHANGE_SUPPORTS: put(n, count_of(study.supports.size())); break;
      case GAMUT_EXCHANGE_QUANTITIES: put(n, count_of(study.quantities.size())); break;
      case GAMUT_EXCHANGE_CORRESPONDENCES: put(n, count_of(study.correspondences.size())); break;
      case GAMUT_EXCHANGE_AXES: put(n, count_of(study.axes.size())); break;
      case GAMUT_EXCHANGE_ROW_LABELS: put(n, count_of(study.labels.size())); break;
      case GAMUT_EXCHANGE_MESH_LABELS: put(n, count_of(study.mesh_labels.size())); break;
      case GAMUT_EXCHANGE_FRAMES: put(n, count_of(study.frames.size())); break;
      default: throw Error("", "collection " + std::to_string(what) + " is unknown");
    }
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_find(const gamut_exchange* s, int what, const char* name, int64_t* index,
                        gamut_error* err) {
  try {
    clear(err);
    const ex::Study& study = study_of(s);
    const std::string wanted = text_in(name, kMaxInputBytes, "the name");
    const auto search = [&](const auto& items, const char* kind) {
      for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].name == wanted) {
          put(index, count_of(i));
          return;
        }
      }
      throw Error("", std::string("the study has no ") + kind + " \"" + wanted + "\"");
    };
    switch (what) {
      case GAMUT_EXCHANGE_SUPPORTS: search(study.supports, "support"); break;
      case GAMUT_EXCHANGE_QUANTITIES: search(study.quantities, "quantity"); break;
      case GAMUT_EXCHANGE_CORRESPONDENCES:
        search(study.correspondences, "correspondence");
        break;
      case GAMUT_EXCHANGE_AXES: search(study.axes, "axis"); break;
      case GAMUT_EXCHANGE_ROW_LABELS: search(study.labels, "row label"); break;
      case GAMUT_EXCHANGE_MESH_LABELS: search(study.mesh_labels, "mesh label"); break;
      case GAMUT_EXCHANGE_FRAMES: search(study.frames, "frame"); break;
      default: throw Error("", "collection " + std::to_string(what) + " is unknown");
    }
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_get_text(const gamut_exchange* s, const char* key, char* value, size_t size,
                            size_t* length, int* present, gamut_error* err) {
  try {
    clear(err);
    metadata_out(saved_study(s), key, value, size, length, present);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_get_revision(const gamut_exchange* s, int* has_revision, int64_t* revision,
                                int* has_parent, int64_t* parent_revision, gamut_error* err) {
  try {
    clear(err);
    const ex::Metadata m = saved_study(s).metadata;
    put(has_revision, m.revision ? 1 : 0);
    put(revision, m.revision.value_or(0));
    put(has_parent, m.parent_revision ? 1 : 0);
    put(parent_revision, m.parent_revision.value_or(0));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_rows(const gamut_exchange* s, int64_t* ids, int64_t capacity, int64_t* n,
                        gamut_error* err) {
  try {
    clear(err);
    const ex::Study& study = study_of(s);
    put(n, count_of(study.rows.size()));
    array_out(study.rows, ids, capacity, "the row IDs");
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_support(const gamut_exchange* s, int64_t index, char* name, size_t name_size,
                           char* units, size_t units_size, int64_t* n_sites, gamut_error* err) {
  try {
    clear(err);
    const ex::Support& sup = fixed_support_at(s, index, "gamut_exchange_support");
    text_fits(sup.name, name, name_size, "the name");
    text_fits(sup.units, units, units_size, "the units");
    text_out(sup.name, name, name_size, "the name");
    text_out(sup.units, units, units_size, "the units");
    put(n_sites, count_of(sup.site_ids.size()));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_support_dimensions(
    const gamut_exchange* s, int64_t index, int64_t* dimensions, gamut_error* err) {
  try {
    clear(err);
    const ex::Support& sup = at_index(study_of(s).supports, index, "support");
    put(dimensions, count_of(sup.dimensions));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_support_sites(const gamut_exchange* s, int64_t index, int64_t* site_ids,
                                 int64_t ids_capacity, double* points, int64_t points_capacity,
                                 gamut_error* err) {
  return gamut_exchange_support_sites_nd(s, index, 2, site_ids, ids_capacity, points,
                                         points_capacity, err);
}

int gamut_exchange_support_sites_nd(
    const gamut_exchange* s, int64_t index, int64_t dimensions, int64_t* site_ids,
    int64_t ids_capacity, double* points, int64_t points_capacity, gamut_error* err) {
  try {
    clear(err);
    const ex::Support& sup = fixed_support_at(s, index, "gamut_exchange_support_sites");
    expect_dimensions(sup, dimensions);
    fits(site_ids, ids_capacity, sup.site_ids.size(), "the site IDs");
    fits(points, points_capacity, sup.points.size(), "the coordinates");
    array_out(sup.site_ids, site_ids, ids_capacity, "the site IDs");
    array_out(sup.points, points, points_capacity, "the coordinates");
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_cell_counts(const gamut_exchange* s, int64_t index, int64_t* n_cells,
                                int64_t* n_node_ids, gamut_error* err) {
  try {
    clear(err);
    const auto& cells = shared_cells_at(s, index);
    put(n_cells, cells ? count_of(cells->ids.size()) : 0);
    put(n_node_ids, cells ? count_of(cells->node_ids.size()) : 0);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_cells(
    const gamut_exchange* s, int64_t index, int64_t* cell_ids, int64_t ids_capacity,
    uint8_t* types, int64_t types_capacity, int64_t* offsets, int64_t offsets_capacity,
    int64_t* node_ids, int64_t nodes_capacity, gamut_error* err) {
  try {
    clear(err);
    const auto& cells = shared_cells_at(s, index);
    need(cells.has_value(), "the support has no cells");
    copy_cells(*cells, cell_ids, ids_capacity, types, types_capacity, offsets, offsets_capacity,
               node_ids, nodes_capacity);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_support_group(const gamut_exchange* s, int64_t index, int* has_group,
                                           char* group, size_t group_size, gamut_error* err) {
  try {
    clear(err);
    const auto& sup = at_index(study_of(s).supports, index, "support");
    link_out(sup.group, has_group, group, group_size);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_changing_cell_info(
    const gamut_exchange* s, int64_t index, int* has_cells, int64_t* n_cells,
    int64_t* n_node_ids, int64_t* n_samples, gamut_error* err) {
  try {
    clear(err);
    const auto& c = changing_support_at(s, index, "gamut_exchange_changing_cell_info").cells;
    put(has_cells, c ? 1 : 0);
    put(n_cells, c ? count_of(c->ids.size()) : 0);
    put(n_node_ids, c ? count_of(c->node_ids.size()) : 0);
    put(n_samples, c ? c->row_offsets.back() : int64_t{0});
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_changing_cells(
    const gamut_exchange* s, int64_t index, int64_t* instance_offsets, int64_t boundaries_capacity,
    int64_t* cell_ids, int64_t ids_capacity, uint8_t* types, int64_t types_capacity,
    int64_t* offsets, int64_t offsets_capacity, int64_t* node_ids, int64_t nodes_capacity,
    gamut_error* err) {
  try {
    clear(err);
    const auto& c = changing_support_at(s, index, "gamut_exchange_changing_cells").cells;
    need(c.has_value(), "the support has no cells");
    need(instance_offsets != nullptr, "local cells require the instance boundaries");
    fits(instance_offsets, boundaries_capacity, c->instance_offsets.size(), "the cell boundaries");
    copy_cells(*c, cell_ids, ids_capacity, types, types_capacity, offsets, offsets_capacity,
               node_ids, nodes_capacity);
    array_out(c->instance_offsets, instance_offsets, boundaries_capacity, "the cell boundaries");
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_support_info(const gamut_exchange* s, int64_t index, char* name,
                                size_t name_size, char* units, size_t units_size, int* kind,
                                int64_t* n_instances, int64_t* n_sites, int64_t* n_samples,
                                gamut_error* err) {
  try {
    clear(err);
    const ex::Support& sup = at_index(study_of(s).supports, index, "support");
    const ex::ChangingCounts c = sup.changing() ? ex::changing_counts(sup) : ex::ChangingCounts();
    text_fits(sup.name, name, name_size, "the name");
    text_fits(sup.units, units, units_size, "the units");
    text_out(sup.name, name, name_size, "the name");
    text_out(sup.units, units, units_size, "the units");
    const int code = sup.changing() ? GAMUT_EXCHANGE_CHANGING_SUPPORT
                     : sup.moving() ? GAMUT_EXCHANGE_MOVING_SUPPORT
                     : sup.position_fields() ? GAMUT_EXCHANGE_POSITION_FIELD_SUPPORT
                                             : GAMUT_EXCHANGE_FIXED_SUPPORT;
    put(kind, code);
    put(n_instances, count_of(sup.instance_ids.size()));
    put(n_sites, count_of(sup.site_ids.size()));
    put(n_samples, static_cast<int64_t>(c.samples));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_row_positions(const gamut_exchange* s, int64_t index, int64_t row_id,
                                 int64_t dimensions, double* points, int64_t points_capacity,
                                 gamut_error* err) {
  try {
    clear(err);
    const ex::Study& study = study_of(s);
    const ex::Support& sup = position_support_at(s, index, "gamut_exchange_row_positions");
    expect_dimensions(sup, dimensions);
    const std::size_t d = sup.dimensions, sites = sup.site_ids.size();
    need(points != nullptr, "the points are NULL");
    fits(points, points_capacity, d * sites, "the coordinates");
    // Decided before any value is read: a study being built may not have
    // all of its position fields yet.
    const auto fields = ex::position_components(study, sup);
    // The row too: an unknown one leaves the buffer as it is.
    ex::row_positions(study, {row_id}, "", "the study");
    // A part of the sites at a time, so that the caller's buffer is all that
    // grows with the mesh.
    const std::size_t part = std::min(sites, std::size_t(1) << 16);
    std::vector<double> given(part);
    std::vector<float> narrow(part);
    std::vector<uint8_t> reasons(part);
    try {
      for (std::size_t c = 0; c < d; ++c) {
        const ex::Quantity& q = *fields[c];
        const DType type = q.values.dtype();
        for (std::size_t at = 0; at < sites; at += part) {
          const std::size_t n = std::min(part, sites - at);
          const ex::Block here =
              ex::select_block(study, q, {row_id}, {{sup.name, count_of(at), count_of(n)}});
          void* into = type == DType::Float32 ? static_cast<void*>(narrow.data()) : given.data();
          const BlockOut o{nullptr, 0, into, count_of(n), reasons.data(), count_of(n),
                           nullptr, nullptr};
          block_out(study, q, here, o, type);
          for (std::size_t i = 0; i < n; ++i) {
            if (reasons[i] != ex::kPresent) {
              throw Error("", ex::support_path(sup.name) + " has no shape in row ID " +
                                  std::to_string(row_id) + ": " + ex::quantity_path(q.name) +
                                  " has no value for site ID " +
                                  std::to_string(sup.site_ids[at + i]) +
                                  ". The fields on it can still be read",
                          ex::support_path(sup.name));
            }
            points[(at + i) * d + c] = type == DType::Float32 ? double(narrow[i]) : given[i];
          }
        }
      }
    } catch (...) {
      // Never part of a shape.
      std::fill(points, points + d * sites, ex::no_value<double>());
      throw;
    }
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_moving_support(
    const gamut_exchange* s, int64_t index, int64_t dimensions, int64_t* instance_ids,
    int64_t instances_capacity, int64_t* site_ids, int64_t sites_capacity,
    double* points, int64_t points_capacity, int64_t* selectors, int64_t selectors_capacity,
    int* has_group, char* group, size_t group_size, gamut_error* err) {
  try {
    clear(err);
    const ex::Support& sup = at_index(study_of(s).supports, index, "support");
    need(sup.moving(), "gamut_exchange_moving_support requires a moving support");
    expect_dimensions(sup, dimensions);
    fits(instance_ids, instances_capacity, sup.instance_ids.size(), "the instance IDs");
    fits(site_ids, sites_capacity, sup.site_ids.size(), "the site IDs");
    fits(points, points_capacity, sup.points.size(), "the coordinates");
    fits(selectors, selectors_capacity, sup.selectors.size(), "the selectors");
    link_out(sup.group, has_group, group, group_size);
    array_out(sup.instance_ids, instance_ids, instances_capacity, "the instance IDs");
    array_out(sup.site_ids, site_ids, sites_capacity, "the site IDs");
    array_out(sup.points, points, points_capacity, "the coordinates");
    array_out(sup.selectors, selectors, selectors_capacity, "the selectors");
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_support_catalog(const gamut_exchange* s, int64_t index, int64_t* instance_ids,
                                   int64_t instances_capacity, int64_t* geometry,
                                   int64_t geometry_capacity, int64_t* site_ids,
                                   int64_t sites_capacity, double* points,
                                   int64_t points_capacity, gamut_error* err) {
  return gamut_exchange_support_catalog_nd(
      s, index, 2, instance_ids, instances_capacity, geometry, geometry_capacity, site_ids,
      sites_capacity, points, points_capacity, err);
}

int gamut_exchange_support_catalog_nd(
    const gamut_exchange* s, int64_t index, int64_t dimensions, int64_t* instance_ids,
    int64_t instances_capacity, int64_t* geometry, int64_t geometry_capacity, int64_t* site_ids,
    int64_t sites_capacity, double* points, int64_t points_capacity, gamut_error* err) {
  try {
    clear(err);
    const ex::Support& sup = changing_support_at(s, index, "gamut_exchange_support_catalog");
    expect_dimensions(sup, dimensions);
    fits(instance_ids, instances_capacity, sup.instance_ids.size(), "the instance IDs");
    fits(geometry, geometry_capacity, sup.geometry.size(), "the geometry offsets");
    fits(site_ids, sites_capacity, sup.site_ids.size(), "the site IDs");
    fits(points, points_capacity, sup.points.size(), "the coordinates");
    array_out(sup.instance_ids, instance_ids, instances_capacity, "the instance IDs");
    array_out(sup.geometry, geometry, geometry_capacity, "the geometry offsets");
    array_out(sup.site_ids, site_ids, sites_capacity, "the site IDs");
    array_out(sup.points, points, points_capacity, "the coordinates");
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_instance_info(const gamut_exchange* s, int64_t index, int64_t instance_id,
                                 int64_t* n_sites, int64_t* n_cells, int64_t* n_node_ids,
                                 gamut_error* err) {
  try {
    clear(err);
    const ex::Support& sup = at_index(study_of(s).supports, index, "support");
    const Instance k = instance_of(study_of(s), sup, instance_id);
    put(n_sites, count_of(k.sites.count));
    put(n_cells, count_of(k.cells.count));
    put(n_node_ids, count_of(k.refs.count));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_instance(const gamut_exchange* s, int64_t index, int64_t instance_id,
                            int64_t dimensions, int64_t* site_ids, int64_t sites_capacity,
                            double* points, int64_t points_capacity, int64_t* cell_ids,
                            uint8_t* types, int64_t cells_capacity, int64_t* offsets,
                            int64_t offsets_capacity, int64_t* node_ids,
                            int64_t node_ids_capacity, gamut_error* err) {
  try {
    clear(err);
    const ex::Support& sup = at_index(study_of(s).supports, index, "support");
    expect_dimensions(sup, dimensions);
    const Instance k = instance_of(study_of(s), sup, instance_id);
    const std::size_t d = sup.dimensions;
    const std::size_t n_offsets = sup.cells ? k.cells.count + 1 : 0;
    fits(site_ids, sites_capacity, k.sites.count, "the site IDs");
    fits(points, points_capacity, d * k.sites.count, "the coordinates");
    fits(cell_ids, cells_capacity, k.cells.count, "the cell IDs");
    fits(types, cells_capacity, k.cells.count, "the cell types");
    fits(offsets, offsets_capacity, n_offsets, "the cell offsets");
    fits(node_ids, node_ids_capacity, k.refs.count, "the cell node IDs");
    const ex::Support& from = *k.from;
    const auto none = [](auto* out, std::size_t n) {
      using T = std::remove_pointer_t<decltype(out)>;
      if (out != nullptr) std::fill(out, out + n, ex::no_value<T>());
    };
    try {
    if (site_ids != nullptr) from.site_ids.read(k.sites.first, k.sites.count, site_ids);
    if (points != nullptr) {
      const std::size_t n = d * k.sites.count;
      from.points.read(d * k.points, n, points);
      ex::check_numbers(points, d * k.points, n, "coordinate", ex::support_path(sup.name));
    }
    if (!sup.cells) return 0;
    const ex::Cells& c = *from.cells;
    if (cell_ids != nullptr) c.ids.read(k.cells.first, k.cells.count, cell_ids);
    if (types != nullptr) c.types.read(k.cells.first, k.cells.count, types);
    if (offsets != nullptr) {
      c.offsets.read(k.cells.first, n_offsets, offsets);
      for (std::size_t j = 0; j < n_offsets; ++j) offsets[j] -= static_cast<int64_t>(k.refs.first);
    }
    if (node_ids != nullptr) c.node_ids.read(k.refs.first, k.refs.count, node_ids);
    } catch (...) {
      none(site_ids, k.sites.count);
      none(points, d * k.sites.count);
      none(cell_ids, k.cells.count);
      none(types, k.cells.count);
      none(offsets, n_offsets);
      none(node_ids, k.refs.count);
      const ex::Study& study = study_of(s);
      if (study.stored) study.stored->instance_failed(sup.name, std::current_exception());
      throw;
    }
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_support_selection(const gamut_exchange* s, int64_t index,
                                     const int64_t* row_ids, int64_t n_rows,
                                     int64_t* instance_ids, int64_t ids_capacity,
                                     int64_t* row_offsets, int64_t offsets_capacity,
                                     int64_t* n_samples, gamut_error* err) {
  try {
    clear(err);
    const ex::Study& study = study_of(s);
    const ex::Support& sup = changing_support_at(s, index, "gamut_exchange_support_selection");
    const std::size_t n = count_in(n_rows, limit(study, ex::kMaxRows), "row IDs");
    // The caller's capacities, for n rows, before their IDs are read.
    fits(instance_ids, ids_capacity, n, "the instance IDs");
    fits(row_offsets, offsets_capacity, n + 1, "the row offsets");
    const ex::SupportSelection sel =
        ex::select_support(study, sup.name, rows_in(study, row_ids, n_rows));
    array_out(sel.instance_ids, instance_ids, ids_capacity, "the instance IDs");
    array_out(sel.row_offsets, row_offsets, offsets_capacity, "the row offsets");
    put(n_samples, sel.row_offsets.back());
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_quantity(const gamut_exchange* s, int64_t index, char* name, size_t name_size,
                            char* units, size_t units_size, char* support, size_t support_size,
                            int64_t* n_values, gamut_error* err) {
  try {
    clear(err);
    const ex::Quantity& q = row_quantity_at(s, index, "gamut_exchange_quantity");
    // Its values would read as a scalar or node quantity's, so it is never
    // described as one.
    need(q.axes.empty(), "\"" + q.name +
                             "\" has fixed axes; gamut_exchange_quantity_info and "
                             "gamut_exchange_quantity_dimension describe it");
    text_fits(q.name, name, name_size, "the name");
    text_fits(q.units, units, units_size, "the units");
    text_fits(q.support, support, support_size, "the support");
    text_out(q.name, name, name_size, "the name");
    text_out(q.units, units, units_size, "the units");
    text_out(q.support, support, support_size, "the support");
    put(n_values, count_of(q.values.size()));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_quantity_info(const gamut_exchange* s, int64_t index, char* name,
                                 size_t name_size, char* units, size_t units_size, char* support,
                                 size_t support_size, int64_t* rank, int64_t* n_values,
                                 gamut_error* err) {
  try {
    clear(err);
    const ex::Study& study = study_of(s);
    const ex::Quantity& q = quantity_at(s, index);
    const std::size_t dims = ex::shape_of(study, q).dims.size();
    text_fits(q.name, name, name_size, "the name");
    text_fits(q.units, units, units_size, "the units");
    text_fits(q.support, support, support_size, "the support");
    text_out(q.name, name, name_size, "the name");
    text_out(q.units, units, units_size, "the units");
    text_out(q.support, support, support_size, "the support");
    put(rank, count_of(dims));
    put(n_values, count_of(q.values.size()));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_quantity_dimension(const gamut_exchange* s, int64_t index, int64_t d,
                                      int* role, char* name, size_t name_size, int64_t* extent,
                                      gamut_error* err) {
  try {
    clear(err);
    const ex::Study& study = study_of(s);
    const ex::Quantity& q = quantity_at(s, index);
    const ex::QuantityShape shape = ex::shape_of(study, q);
    const std::vector<ex::Dimension>& dims = shape.dims;
    need(d >= 0 && static_cast<std::uint64_t>(d) < dims.size(),
         "there is no dimension " + std::to_string(d) + "; \"" + q.name + "\" has " +
             std::to_string(dims.size()));
    const ex::Dimension& at = dims[static_cast<std::size_t>(d)];
    // Everything decided before the first output is written.
    const int what = role_of(at.role);
    text_out(at.name, name, name_size, "the name");
    put(role, what);
    put(extent, static_cast<int64_t>(at.extent));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_quantity_block(const gamut_exchange* s, int64_t index, const int64_t* row_ids,
                                  int64_t n_rows, const gamut_exchange_span* spans,
                                  int64_t n_spans, int64_t* extents, int64_t extents_capacity,
                                  double* values, int64_t values_capacity, uint8_t* reasons,
                                  int64_t reasons_capacity, int64_t* n_values,
                                  int64_t* n_missing, gamut_error* err) {
  return gamut_exchange_typed_block(s, index, nullptr, row_ids, n_rows, spans, n_spans,
                                    extents, extents_capacity, GAMUT_FLOAT64, values, values_capacity,
                                    reasons, reasons_capacity, nullptr, 0, nullptr, 0,
                                    n_values, n_missing, err);
}

int gamut_exchange_changing_block(const gamut_exchange* s, int64_t index, const char* support,
                                  const int64_t* row_ids, int64_t n_rows,
                                  const gamut_exchange_span* spans, int64_t n_spans,
                                  int64_t* extents, int64_t extents_capacity, double* values,
                                  int64_t values_capacity, uint8_t* reasons,
                                  int64_t reasons_capacity, int64_t* instance_ids,
                                  int64_t ids_capacity, int64_t* row_offsets,
                                  int64_t offsets_capacity, int64_t* n_values,
                                  int64_t* n_missing, gamut_error* err) {
  return gamut_exchange_typed_block(s, index, support ? support : "", row_ids, n_rows, spans,
                                    n_spans, extents, extents_capacity, GAMUT_FLOAT64, values,
                                    values_capacity, reasons, reasons_capacity, instance_ids,
                                    ids_capacity, row_offsets, offsets_capacity, n_values, n_missing, err);
}

int gamut_exchange_typed_block(
    const gamut_exchange* s, int64_t index, const char* support, const int64_t* row_ids,
    int64_t n_rows, const gamut_exchange_span* spans, int64_t n_spans, int64_t* extents,
    int64_t extents_capacity, int dtype, void* values, int64_t values_capacity, uint8_t* reasons,
    int64_t reasons_capacity, int64_t* instance_ids, int64_t ids_capacity, int64_t* row_offsets,
    int64_t offsets_capacity, int64_t* n_values, int64_t* n_missing, gamut_error* err) {
  return read_block(ex::Association::Node, s, index, support, row_ids, n_rows, spans, n_spans,
                    extents, extents_capacity, dtype, values, values_capacity, reasons,
                    reasons_capacity, instance_ids, ids_capacity, row_offsets, offsets_capacity,
                    n_values, n_missing, err);
}

int gamut_exchange_changing_cell_block(
    const gamut_exchange* s, int64_t index, const char* support, const int64_t* row_ids,
    int64_t n_rows, const gamut_exchange_span* spans, int64_t n_spans, int64_t* extents,
    int64_t extents_capacity, int dtype, void* values, int64_t values_capacity, uint8_t* reasons,
    int64_t reasons_capacity, int64_t* instance_ids, int64_t ids_capacity, int64_t* row_offsets,
    int64_t offsets_capacity, int64_t* n_values, int64_t* n_missing, gamut_error* err) {
  return read_block(ex::Association::Cell, s, index, support, row_ids, n_rows, spans, n_spans,
                    extents, extents_capacity, dtype, values, values_capacity, reasons,
                    reasons_capacity, instance_ids, ids_capacity, row_offsets, offsets_capacity,
                    n_values, n_missing, err);
}

int gamut_exchange_cell_block(
    const gamut_exchange* s, int64_t index, const char* support, const int64_t* row_ids,
    int64_t n_rows, const gamut_exchange_span* spans, int64_t n_spans, int64_t* extents,
    int64_t extents_capacity, int dtype, void* values, int64_t values_capacity, uint8_t* reasons,
    int64_t reasons_capacity, int64_t* n_values, int64_t* n_missing, gamut_error* err) {
  try {
    clear(err);
    const ex::Study& study = study_of(s);
    const ex::Quantity& q = quantity_at(s, index);
    need(q.association == ex::Association::Cell, q.name + " is not a cell field");
    need(q.support == text_in(support, kMaxInputBytes, "the support"),
         q.name + " is a cell field on " + q.support + ", not the requested support");
    ex::check_fixed(study, q, "gamut_exchange_cell_block");
    const DType type = quantity_dtype_in(dtype);
    const ex::Block selected =
        ex::select_block(study, q, rows_in(study, row_ids, n_rows),
                         spans_in(spans, n_spans));
    const BlockOut o{extents, extents_capacity, values,   values_capacity,
                     reasons, reasons_capacity, n_values, n_missing};
    block_out(study, q, selected, o, type);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_axis(const gamut_exchange* s, int64_t index, char* name, size_t name_size,
                        int* kind, char* units, size_t units_size, int64_t* length,
                        gamut_error* err) {
  try {
    clear(err);
    const ex::Axis& a = at_index(study_of(s).axes, index, "axis");
    text_fits(a.name, name, name_size, "the name");
    text_fits(a.units, units, units_size, "the units");
    text_out(a.name, name, name_size, "the name");
    // An index axis has no call for its positions: its length stands for them.
    if (length != nullptr && a.kind == ex::AxisKind::Index && study_of(s).stored) {
      study_of(s).stored->decide_axis(static_cast<std::size_t>(index));
    }
    text_out(a.units, units, units_size, "the units");
    put(kind, a.kind == ex::AxisKind::Coordinates ? int(GAMUT_EXCHANGE_COORDINATES)
              : a.kind == ex::AxisKind::Index ? int(GAMUT_EXCHANGE_INDEX)
                                               : int(GAMUT_EXCHANGE_LABELS));
    put(length, count_of(a.size()));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_axis_coordinates(const gamut_exchange* s, int64_t index, double* coordinates,
                                    int64_t capacity, gamut_error* err) {
  try {
    clear(err);
    const ex::Axis& a = axis_of(s, index, ex::AxisKind::Coordinates);
    array_out(a.coordinates, coordinates, capacity, "the coordinates");
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_axis_label(const gamut_exchange* s, int64_t index, int64_t position,
                              char* label, size_t label_size, size_t* length, gamut_error* err) {
  try {
    clear(err);
    const ex::Axis& a = axis_of(s, index, ex::AxisKind::Labels);
    if (study_of(s).stored) study_of(s).stored->decide_axis(static_cast<std::size_t>(index));
    need(position >= 0 && static_cast<std::uint64_t>(position) < a.labels.size(),
         "there is no label " + std::to_string(position) + "; \"" + a.name + "\" has " +
             std::to_string(a.labels.size()));
    const std::string& v = a.labels[static_cast<std::size_t>(position)];
    put(length, v.size());
    text_out(v, label, label_size, "the label");
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_quantity_values(const gamut_exchange* s, int64_t index, double* values,
                                   int64_t capacity, gamut_error* err) {
  try {
    clear(err);
    const ex::Quantity& q = row_quantity_at(s, index, "gamut_exchange_quantity_values");
    // Float64 only: another type is refused, never converted to double.
    const ex::Array<double>& f64 = ex::float64_values(q, "gamut_exchange_quantity_values");
    // A caller unaware of missing values would take their NaNs for numbers.
    need(q.reasons.empty(), "\"" + q.name + "\" is missing " + std::to_string(missing_in(q)) +
                                " values; gamut_exchange_quantity_values_with_reasons reads "
                                "them with their reasons");
    array_out(f64, values, capacity, "the values");
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_quantity_values_with_reasons(const gamut_exchange* s, int64_t index,
                                                double* values, int64_t values_capacity,
                                                uint8_t* reasons, int64_t reasons_capacity,
                                                int64_t* n_missing, gamut_error* err) {
  try {
    clear(err);
    const char* call = "gamut_exchange_quantity_values_with_reasons";
    const ex::Quantity& q = row_quantity_at(s, index, call);
    // The values are float64 and are read from a float64 quantity only; the
    // reasons and count of any quantity are read.
    if (values != nullptr) ex::float64_values(q, call);
    const std::size_t missing = missing_in(q);
    coupled(q, values, reasons, missing);
    fits(values, values_capacity, q.values.size(), "the values");
    fits(reasons, reasons_capacity, q.values.size(), "the reason codes");
    put(n_missing, count_of(missing));
    if (values != nullptr) array_out(*q.values.as<double>(), values, values_capacity, "the values");
    if (reasons != nullptr && q.reasons.empty()) {
      std::memset(reasons, ex::kPresent, q.values.size());
    } else {
      array_out(q.reasons, reasons, reasons_capacity, "the reason codes");
    }
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_quantity_dtype(const gamut_exchange* s, int64_t index, int* dtype,
                                  gamut_error* err) {
  try {
    clear(err);
    const ex::Quantity& q = quantity_at(s, index);
    put(dtype, static_cast<int>(q.values.dtype()));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_quantity_typed_values(const gamut_exchange* s, int64_t index, int dtype,
                                         void* values, int64_t values_capacity, uint8_t* reasons,
                                         int64_t reasons_capacity, int64_t* n_values,
                                         int64_t* n_missing, gamut_error* err) {
  try {
    clear(err);
    const ex::Quantity& q = fixed_quantity_at(s, index, "gamut_exchange_quantity_typed_values");
    // The caller names the type its buffer holds; only a quantity of that
    // type fills it, so no value is converted or read as another type.
    const DType want = quantity_dtype_in(dtype);
    const DType held = q.values.dtype();
    need(want == held, "\"" + q.name + "\" holds " + gamut_core::dtype_name(held) +
                           " values and " + gamut_core::dtype_name(want) +
                           " values are asked for; values are never converted. "
                           "gamut_exchange_quantity_dtype gives the type");
    const std::size_t n = q.values.size();
    const std::size_t missing = missing_in(q);
    coupled(q, values, reasons, missing);
    fits(values, values_capacity, n, "the values");
    fits(reasons, reasons_capacity, n, "the reason codes");
    put(n_values, count_of(n));
    put(n_missing, count_of(missing));
    if (values != nullptr) {
      q.values.visit([&](const auto& v) {
        using T = typename std::decay_t<decltype(v)>::value_type;
        read_or_none(v, static_cast<T*>(values));
      });
    }
    if (reasons != nullptr && q.reasons.empty()) {
      std::memset(reasons, ex::kPresent, n);
    } else {
      array_out(q.reasons, reasons, reasons_capacity, "the reason codes");
    }
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_correspondence(const gamut_exchange* s, int64_t index, char* name,
                                  size_t name_size, char* from_support, size_t from_size,
                                  char* to_support, size_t to_size, int64_t* n_pairs,
                                  gamut_error* err) {
  try {
    clear(err);
    const ex::Correspondence& c =
        at_index(study_of(s).correspondences, index, "correspondence");
    text_fits(c.name, name, name_size, "the name");
    text_fits(c.from, from_support, from_size, "the from support");
    text_fits(c.to, to_support, to_size, "the to support");
    text_out(c.name, name, name_size, "the name");
    text_out(c.from, from_support, from_size, "the from support");
    text_out(c.to, to_support, to_size, "the to support");
    put(n_pairs, count_of(c.from_sites.size()));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_correspondence_pairs(const gamut_exchange* s, int64_t index,
                                        int64_t* from_sites, int64_t* to_sites, int64_t capacity,
                                        gamut_error* err) {
  try {
    clear(err);
    const ex::Correspondence& c =
        at_index(study_of(s).correspondences, index, "correspondence");
    array_out(c.from_sites, from_sites, capacity, "the from site IDs");
    array_out(c.to_sites, to_sites, capacity, "the to site IDs");
    return 0;
  } catch (...) {
    return fail(err);
  }
}

}  // extern "C"
