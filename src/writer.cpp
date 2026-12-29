#include "writer.hpp"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <exception>
#include <filesystem>
#include <limits>
#include <new>
#include <random>
#include <set>

#include "chunk.hpp"
#include "codec.hpp"
#include "names.hpp"
#include "nearest.hpp"
#include "notice.hpp"
#include "reader.hpp"
#include "sha256.hpp"
#include "units.hpp"

namespace gamut_core {
namespace internal {

namespace {

// A number given as text, as a spreadsheet's cell often is ("4.0").
std::string given_text(const std::string& name, const char* kind,
                       const std::vector<std::string>& names) {
  return name + " is " + with_article(kind) + ", which takes numbers, and was given text" +
         (names.empty() ? std::string() : " (\"" + names.front() + "\")") +
         "; convert it to a number first";
}

void need(bool ok, const std::string& rule, const std::string& message,
          const std::string& path = {}) {
  if (!ok) throw Error(rule, message, path);
}

// An append follows the largest retained id, even when ids have gaps.
// The position after INT64_MAX fits in uint64_t but cannot name a row.
constexpr std::uint64_t ids_end = static_cast<std::uint64_t>(INT64_MAX) + 1;

std::uint64_t next_after(std::uint64_t next, std::int64_t id) {
  if (id < 0) return next;
  return std::max(next, static_cast<std::uint64_t>(id) + 1);
}

// "2 values given for 1 run": a column that is not one entry per run.
std::string per_run(std::int64_t given, std::int64_t runs, std::string what = "values") {
  if (given == 1) what.pop_back();
  return std::to_string(given) + " " + what + " given for " + std::to_string(runs) +
         (runs == 1 ? " run" : " runs") + "; give one per run";
}


bool is_float(DType t) { return t == DType::Float32 || t == DType::Float64; }
bool is_int(DType t) {
  return t == DType::Int8 || t == DType::Int32 || t == DType::Int64 ||
         t == DType::UInt8;
}

std::int64_t int_at(const Column& c, std::size_t i) {
  switch (c.dtype) {
    case DType::UInt8: return c.bytes[i];
    case DType::Int8: return static_cast<signed char>(c.bytes[i]);
    case DType::Int32: {
      std::int32_t x;
      std::memcpy(&x, &c.bytes[i * 4], 4);
      return x;
    }
    default: {
      std::int64_t x;
      std::memcpy(&x, &c.bytes[i * 8], 8);
      return x;
    }
  }
}

double float_at(const Column& c, std::size_t i) {
  if (c.dtype == DType::Float64) {
    double v;
    std::memcpy(&v, &c.bytes[i * 8], 8);
    return v;
  }
  float f;
  std::memcpy(&f, &c.bytes[i * 4], 4);
  return f;
}

// Converts `c` to `target`: floats among floats, integers among integers
// (range-checked), integers to floats.  Never floats to integers, even
// whole ones: a float given for a code or a count is taken as a mistake.
std::vector<unsigned char> convert(const Column& c, DType target,
                                   const std::string& what) {
  need(c.bytes.size() == static_cast<std::size_t>(c.count) * dtype_size(c.dtype),
       "", what + ": the values do not match their count and dtype", what);
  if (c.dtype == target) return c.bytes;
  const std::size_t n = static_cast<std::size_t>(c.count);
  std::vector<unsigned char> out(n * dtype_size(target));
  if (is_float(c.dtype) && is_float(target)) {
    for (std::size_t i = 0; i < n; ++i) {
      const double v = float_at(c, i);
      if (target == DType::Float64) {
        std::memcpy(&out[i * 8], &v, 8);
      } else {
        const float f = static_cast<float>(v);
        if (!std::isfinite(f) && std::isfinite(v)) {   // need() would format every value
          throw Error("E4", what + ": " + format_f64(v) + " is beyond float32's range and would be "
                                "stored as infinity; declare float64", what);
        }
        std::memcpy(&out[i * 4], &f, 4);
      }
    }
    return out;
  }
  if (is_int(c.dtype) && is_int(target)) {
    for (std::size_t i = 0; i < n; ++i) {
      const std::int64_t v = int_at(c, i);
      switch (target) {
        case DType::Int32: {
          need(v >= INT32_MIN && v <= INT32_MAX, "E4",
               what + ": " + std::to_string(v) + " does not fit in int32", what);
          const std::int32_t x = static_cast<std::int32_t>(v);
          std::memcpy(&out[i * 4], &x, 4);
          break;
        }
        case DType::Int64: std::memcpy(&out[i * 8], &v, 8); break;
        case DType::UInt8:
          need(v >= 0 && v <= 255, "E4",
               what + ": " + std::to_string(v) + " does not fit in uint8", what);
          out[i] = static_cast<unsigned char>(v);
          break;
        default:
          need(v >= -128 && v <= 127, "E4",
               what + ": " + std::to_string(v) + " does not fit in int8", what);
          out[i] = static_cast<unsigned char>(static_cast<signed char>(v));
          break;
      }
    }
    return out;
  }
  if (is_int(c.dtype) && is_float(target)) {
    for (std::size_t i = 0; i < n; ++i) {
      const std::int64_t x = int_at(c, i);
      const double v = static_cast<double>(x);
      if (target == DType::Float64) {
        // A double holds every integer only to 2^53; past it the cast rounds.
        // (A float32 target is a declared precision, and rounds like a double.)
        need(v < 9223372036854775808.0 && static_cast<std::int64_t>(v) == x, "E4",
             what + ": " + std::to_string(x) + " is not exact as a float64, which holds "
                    "every integer only to 2^53", what);
        std::memcpy(&out[i * 8], &v, 8);
      } else {
        const float f = static_cast<float>(v);
        std::memcpy(&out[i * 4], &f, 4);
      }
    }
    return out;
  }
  throw Error("E4", what + ": " + dtype_name(c.dtype) +
                        " values cannot be stored as " + dtype_name(target) +
                        (is_float(c.dtype) ? "; give integers" : ""),
              what);
}

std::vector<std::int64_t> as_i64(const Column& c, const std::string& what) {
  const std::vector<unsigned char> b = convert(c, DType::Int64, what);
  std::vector<std::int64_t> out(static_cast<std::size_t>(c.count));
  if (!out.empty()) std::memcpy(out.data(), b.data(), b.size());
  return out;
}

// Spec section 11.3: keep `bits` explicit mantissa bits, round half to
// even, NaN and infinities unchanged. A value that would round up into
// infinity is cut toward zero instead, the largest finite value kept. Any
// count valid_round_bits refuses leaves the values as they are.
void bitround(std::vector<unsigned char>* bytes, DType t, int bits) {
  if (!valid_round_bits(t, bits)) return;
  if (t == DType::Float32) {
    const int drop = 23 - bits;
    const std::uint32_t half = std::uint32_t(1) << (drop - 1);
    const std::uint32_t mask = ~((std::uint32_t(1) << drop) - 1);
    for (std::size_t i = 0; i + 4 <= bytes->size(); i += 4) {
      std::uint32_t u;
      std::memcpy(&u, &(*bytes)[i], 4);
      if ((u & 0x7f800000u) == 0x7f800000u) continue;
      std::uint32_t r = (u + half - 1 + ((u >> drop) & 1u)) & mask;
      if ((r & 0x7f800000u) == 0x7f800000u) r = u & mask;
      std::memcpy(&(*bytes)[i], &r, 4);
    }
  } else if (t == DType::Float64) {
    const int drop = 52 - bits;
    const std::uint64_t half = std::uint64_t(1) << (drop - 1);
    const std::uint64_t mask = ~((std::uint64_t(1) << drop) - 1);
    for (std::size_t i = 0; i + 8 <= bytes->size(); i += 8) {
      std::uint64_t u;
      std::memcpy(&u, &(*bytes)[i], 8);
      if ((u & 0x7ff0000000000000ull) == 0x7ff0000000000000ull) continue;
      std::uint64_t r = (u + half - 1 + ((u >> drop) & 1u)) & mask;
      if ((r & 0x7ff0000000000000ull) == 0x7ff0000000000000ull) r = u & mask;
      std::memcpy(&(*bytes)[i], &r, 8);
    }
  }
}

std::string root(const std::string& name) { return "/" + name; }

std::string field_path(const Result& r) {
  return (r.where == "node" ? "/mesh/node_fields/" : "/mesh/cell_fields/") +
         r.name;
}

std::string label_dataset(const MeshLabel& m) {
  return (m.where == "node" ? "/mesh/node_labels/" : "/mesh/cell_labels/") +
         m.name;
}

void check_units(const std::string& units, const std::string& path) {
  need(!units.empty(), "E7", path + ": units are required", path);
  need(units_parse(units), "E7",
       path + ": the units \"" + units + "\" do not parse (spec section 13)",
       path);
}

void check_cells(const std::vector<std::uint8_t>& types,
                 const std::vector<std::int64_t>& offsets,
                 const std::vector<std::int64_t>& conn, std::int64_t n_nodes,
                 const std::string& where) {
  const std::size_t n = types.size();
  if (n == 0) {
    need(offsets.empty() && conn.empty(), "E10",
         where + ": it has cell offsets or connectivity and no cells; a mesh that has cells needs at "
                 "least one in every geometry");
    return;
  }
  need(offsets.size() == n + 1, "E10",
       where + ": cell_offsets needs one more entry than there are cells");
  need(offsets[0] == 0, "E10", where + ": cell_offsets must start at 0");
  for (std::size_t j = 0; j < n; ++j) {
    const int want = nodes_of_type(types[j]);
    need(want != 0, "E6",
         where + ": cell " + std::to_string(j) + " has type " +
             std::to_string(types[j]) + ", which is not in spec section 15");
    need(offsets[j + 1] >= offsets[j], "E10",
         where + ": cell_offsets decreases at cell " + std::to_string(j));
    const std::int64_t have = offsets[j + 1] - offsets[j];
    if (want > 0) {
      need(have == want, "E10",
           where + ": cell " + std::to_string(j) + " of type " +
               std::to_string(types[j]) + " has " + std::to_string(have) +
               " nodes and needs " + std::to_string(want));
    } else {
      need(have >= 3, "E10",
           where + ": polygon " + std::to_string(j) + " has fewer than 3 nodes");
    }
  }
  need(offsets.back() == static_cast<std::int64_t>(conn.size()), "E10",
       where + ": cell_offsets must end at the connectivity's length");
  for (const std::int64_t v : conn) {
    need(v >= 0 && v < n_nodes, "E10",
         where + ": node number " + std::to_string(v) + " is outside [0, " +
             std::to_string(n_nodes) + ")");
  }
}

std::string support_id_of(std::int64_t n_nodes,
                          const std::vector<std::uint8_t>& types,
                          const std::vector<std::int64_t>& offsets,
                          const std::vector<std::int64_t>& conn,
                          const std::vector<double>* fixed_cloud) {
  Sha256 h;
  h.update(&n_nodes, 8);
  if (!types.empty()) h.update(types.data(), types.size());
  if (!offsets.empty()) h.update(offsets.data(), offsets.size() * 8);
  if (!conn.empty()) h.update(conn.data(), conn.size() * 8);
  if (fixed_cloud != nullptr && !fixed_cloud->empty()) {
    h.update(fixed_cloud->data(), fixed_cloud->size() * 8);
  }
  return h.hex();
}

// A category table's chunk: the leading rule's, so a table that grows by
// appends rewrites at most 512 entries (spec section 11.4).
std::vector<hsize_t> table_chunk(std::size_t width) { return leading_chunk(width, {}); }

void write_table(File& f, const std::string& name,
                 const std::vector<std::string>& entries,
                 const FilterPipeline& filters) {
  const std::string path = "/categories/" + name;
  const std::string scale = "/category_" + name;
  std::size_t width = 1;
  for (const auto& e : entries) width = std::max(width, e.size());
  const hsize_t n = static_cast<hsize_t>(entries.size());
  f.make_scale(scale, n, true);
  f.create_dataset(path, DType::String, width, {n}, {H5S_UNLIMITED},
                   table_chunk(width), filters);
  f.write_strings(path, 0, entries);
  f.attach_scale(path, scale, 0);
}

}  // namespace

std::vector<unsigned char> converted(const Column& c, DType target, const std::string& what) {
  return convert(c, target, what);
}

void need_present(const std::vector<unsigned char>& bytes, DType dtype, const std::string& name,
                  std::int64_t length) {
  if (dtype != DType::Float64) return;
  for (std::size_t i = 0; i < bytes.size() / 8; ++i) {
    double v;
    std::memcpy(&v, &bytes[i * 8], 8);
    if (!std::isnan(v)) continue;
    const std::size_t width = length == 0 ? 1 : static_cast<std::size_t>(length);
    throw Error("E5", name + ": " + (length == 0 ? "a parameter" : "an array") + " is never missing (run " +
                          std::to_string(i / width) +
                          (length == 0 ? "" : ", value " + std::to_string(i % width)) +
                          ", counting from 0, is NaN)",
                name);
  }
}

std::string new_uuid() {
  std::random_device rd;
  std::mt19937_64 gen((static_cast<std::uint64_t>(rd()) << 32) ^ rd() ^
                      static_cast<std::uint64_t>(
                          std::chrono::high_resolution_clock::now()
                              .time_since_epoch()
                              .count()));
  std::uint64_t a = gen(), b = gen();
  a = (a & 0xffffffffffff0fffull) | 0x0000000000004000ull;   // version 4
  b = (b & 0x3fffffffffffffffull) | 0x8000000000000000ull;   // variant 1
  char out[37];
  std::snprintf(out, sizeof out, "%08x-%04x-%04x-%04x-%012llx",
                static_cast<unsigned>(a >> 32),
                static_cast<unsigned>((a >> 16) & 0xffff),
                static_cast<unsigned>(a & 0xffff),
                static_cast<unsigned>(b >> 48),
                static_cast<unsigned long long>(b & 0xffffffffffffull));
  return out;
}

std::string utc_now() {
  const std::time_t t = std::time(nullptr);
  std::tm tm{};
#if defined(_WIN32)
  gmtime_s(&tm, &t);
#else
  gmtime_r(&t, &tm);
#endif
  char out[32];
  std::strftime(out, sizeof out, "%Y-%m-%dT%H:%M:%SZ", &tm);
  return out;
}

// A dataset whose first axis grows, buffered so rows reach the file in
// whole chunks within a session (spec section 11.4).
struct Writer::Pending {
  std::string path;
  DType dtype = DType::Float64;
  std::size_t entry_bytes = 0;
  std::vector<hsize_t> trailing;
  hsize_t chunk_rows = 1;
  std::int64_t on_disk = 0;
  std::vector<unsigned char> buffer;
  std::int64_t buffered = 0;
  // Of the buffered rows, those that write_pending put in the file and kept here too, in a chunk with
  // room for so many.
  std::int64_t shown = 0, room = 0;
  // The room that `rows` of them need: twice as much each time, so that the chunk seldom moves.
  std::int64_t room_for(std::int64_t rows) const {
    const auto most = static_cast<std::int64_t>(chunk_rows) - static_cast<std::int64_t>(512 / entry_bytes) - 1;
    std::int64_t r = 1;
    while (r < rows) r *= 2;
    return std::min(r, std::max(most, rows));
  }
  std::int64_t total() const { return on_disk + buffered; }
};

std::vector<std::int64_t> Writer::row_ids() const {
  if (schema_.rows == 0) return {};
  const auto it = pending_.find("/row");
  need(file_ && it != pending_.end() && it->second->total() == schema_.rows, "",
       "the study is no longer open to read its row IDs");
  const Pending& p = *it->second;
  // A partially filled chunk may be visible on disk too. The pending
  // buffer owns every ID after the complete prefix.
  std::vector<std::int64_t> ids;
  if (p.on_disk != 0) ids = file_->read_i64("/row");
  need(ids.size() >= static_cast<std::size_t>(p.on_disk), "E1", "the row IDs of the study are incomplete");
  ids.resize(static_cast<std::size_t>(schema_.rows));
  if (p.buffered) {
    std::memcpy(ids.data() + p.on_disk, p.buffer.data(), static_cast<std::size_t>(p.buffered) * sizeof(ids[0]));
  }
  return ids;
}

std::unique_ptr<Writer::Pending> Writer::make_pending(
    const std::string& path, DType t, const std::vector<hsize_t>& trailing,
    hsize_t chunk_rows, std::int64_t on_disk) {
  auto p = std::make_unique<Pending>();
  p->path = path;
  p->dtype = t;
  p->trailing = trailing;
  hsize_t entries = 1;
  for (const hsize_t x : trailing) entries *= x;
  p->entry_bytes = dtype_size(t) * static_cast<std::size_t>(entries);
  p->chunk_rows = chunk_rows == 0 ? 1 : chunk_rows;
  p->on_disk = on_disk;
  return p;
}

std::unique_ptr<Writer> Writer::create(const std::string& path,
                                       const std::string& writer_name,
                                       const std::string& mesh_kind,
                                       const std::string& per) {
  need(mesh_kind.empty() || mesh_kind == "shared" || mesh_kind == "changing",
       "E6", "the mesh kind \"" + mesh_kind + "\" is not shared or changing");
  const bool group = per.size() > 6 && per.compare(0, 6, "group:") == 0;
  if (mesh_kind.empty()) {
    need(per.empty() || per == "fixed", "E6", "a file without a mesh has no per");
  } else {
    need(!per.empty(), "E6", "a mesh needs per: 'fixed', 'run' or 'group:<label>'");
    need(per == "fixed" || per == "run" || group, "E6",
         "per \"" + per + "\" is not fixed, run or group:<label>");
    need(!(mesh_kind == "changing" && per == "fixed"), "E6",
         "a changing mesh changes per run or per group, never fixed");
  }
  need(valid_utf8(writer_name), "E3", "writer is not valid UTF-8");
  need(!path.empty(), "", "the path of the new file is empty");
  std::unique_ptr<Writer> w(new Writer());
  // The whole path now: the file made here is the one removed if it cannot
  // be finished, wherever the program's current folder is by then.
  w->path_ = std::filesystem::absolute(std::filesystem::u8path(path)).u8string();
  w->file_.reset(new File(File::create(w->path_)));
  w->created_ = true;
  Schema& s = w->schema_;
  s.kind = "data";
  s.writer = writer_name;
  s.created = utc_now();
  s.file_id = new_uuid();
  s.mesh.kind = mesh_kind;
  s.mesh.per = mesh_kind.empty() ? "fixed" : per;
  File& f = *w->file_;
  f.write_attr("/", "format", AttrValue::text("gamut/1"));
  f.write_attr("/", "kind", AttrValue::text("data"));
  f.write_attr("/", "writer", AttrValue::text(writer_name));
  f.write_attr("/", "created", AttrValue::text(s.created));
  f.write_attr("/", "file_id", AttrValue::text(s.file_id));
  const std::vector<hsize_t> chunk = leading_chunk(8, {});
  f.create_dataset("/row", DType::Int64, 0, {0}, {H5S_UNLIMITED}, chunk,
                   w->filters_, true);
  f.mark_coordinate_scale("/row", "row");
  w->pending_["/row"] = make_pending("/row", DType::Int64, {}, chunk[0], 0);
  return w;
}

void use_declared_rounding(Result& r) {
  if (!r.rounding) return;
  const std::string path = result_path(r);
  const std::string attr = path + ": _QuantizeBitRoundNumberOfSignificantBits ";
  need(r.rounding->dtype.has_value(), "E3", attr + "must be an int32 or int64 scalar", path);
  need(valid_round_bits(r.dtype, r.rounding->bits), "",
       attr + "is " + std::to_string(r.rounding->bits) + ". New " + dtype_name(r.dtype) +
           " values require a count from 1 to " + (r.dtype == DType::Float32 ? "22" : "51"),
       path);
  r.round_bits = static_cast<int>(r.rounding->bits);
  r.rounding.reset();
}

std::unique_ptr<Writer> Writer::open_append(const std::string& path) {
  return open_append(path, std::string());
}

std::unique_ptr<Writer> Writer::open_append(const std::string& path,
                                            const std::string& evaluated_from,
                                            const std::vector<std::string>& sources) {
  std::unique_ptr<Writer> w(new Writer());
  w->path_ = path;
  // The lock first, so the file cannot change between these checks and the
  // copy.  Everything is read and checked on a read-only handle and the
  // copy is made last, so a refused file costs no copy.  The file itself is
  // never opened to write: the copy replaces it on close.
  w->session_ = AppendSession::lock(path, sources);
  {
    const File f = File::open_read(path);
    w->schema_ = load_schema(f, path);
    need(w->schema_.kind == "data", "E16",
         "runs are appended to data files, and \"" + path + "\" is a model file");
    // A replacement marking still requires a readable original.
    check_root_text(f, "evaluated_from");
    check_root_text(f, "portion_marking");
    // A model's answers take rows only from the same model file's answers,
    // and other files take none of them.
    w->unfinished_ = w->schema_.unfinished;
    const std::string& has = w->schema_.evaluated_from;
    if (has != evaluated_from) {
      throw Error("", evaluated_from.empty()
                          ? "\"" + path + "\" holds answers evaluated from the model file \"" + has +
                                "\" (its evaluated_from); runs join it only from a file evaluated "
                                "from the same model file, through append"
                          : "\"" + path + "\" names " +
                                (has.empty() ? std::string("no model file")
                                             : "the model file \"" + has + "\"") +
                                " in evaluated_from, and the rows were evaluated from \"" +
                                evaluated_from + "\"; append joins files evaluated from the same "
                                "model file",
                  "evaluated_from");
    }
    w->filters_ = pipeline_of(f.dataset_info("/row", false));
    w->datasets_ready_ = true;
    w->schema_.mesh.set_done = !w->schema_.mesh.kind.empty();
    // A fixed layout is valid and read-only (spec section 11.5): everything an
    // append grows, the scales of what it grows included, is checked first.
    // `trailing`: the length of each axis after the first.
    using Shape = std::vector<hsize_t>;
    auto growable = [&](const std::string& p, const DsetInfo& info, const Shape& trailing) {
      need(info.shape.empty() || Shape(info.shape.begin() + 1, info.shape.end()) == trailing, "E5",
           "\"" + p + "\" does not have the shape its place in the file gives it, so no runs can be "
           "added to it");
      need(info.chunked && !info.maxshape.empty() && info.maxshape[0] == H5S_UNLIMITED, "E25",
           "\"" + p + "\" has a fixed size, so this file is read-only; write_copy makes a copy "
           "runs can be added to");
    };
    auto resume = [&](const std::string& p, const Shape& trailing = {}) {
      const DsetInfo info = f.check_written(p);
      if (!info.is_dataset || info.shape.empty()) return;
      DType t;
      need(dtype_of(info.type, &t) && t != DType::String, "E4",
           "\"" + p + "\" is stored as a type this format does not allow, so no runs can be added to it");
      growable(p, info, trailing);
      check_filters(info, p);   // the last chunk is read to add to it
      w->pending_[p] = make_pending(
          p, t, std::vector<hsize_t>(info.shape.begin() + 1, info.shape.end()),
          info.chunk[0], static_cast<std::int64_t>(info.shape[0]));
    };
    const Schema& s = w->schema_;
    // Every scale says how long its dimension is (E19).
    const auto scale_info = [&](const std::string& p) {
      const DsetInfo info = f.dataset_info(p, false);
      need(!info.is_dataset || !info.shape.empty(), "E19",
           "\"" + p + "\" is a scalar, which gives its dimension no length, so no runs can be added to "
           "the file");
      return info;
    };
    const auto says = [&](const std::string& p, const DsetInfo& info, std::int64_t length,
                          const std::string& data) {
      need(info.shape.empty() || static_cast<std::int64_t>(info.shape[0]) == length, "E19",
           "\"" + p + "\" says " + std::to_string(info.shape.empty() ? 0 : info.shape[0]) + " and " +
               data + " hold " + std::to_string(length));
    };
    const auto extends = [&](const std::string& p, const DsetInfo& info) {
      need(info.shape.size() <= 1, "E25",
           "\"" + p + "\" is a coordinate variable with " + std::to_string(info.shape.size()) +
               " axes, whose values an append cannot extend, so this file is read-only; extract makes a "
               "copy without them that runs can be added to");
      growable(p, info, {});
    };
    // A scale an append extends is as long as its data: one that is not
    // would be cut back, which takes HDF5 as long as the length claims.
    auto growable_scale = [&](const std::string& p, std::int64_t length, const std::string& data) {
      const DsetInfo info = scale_info(p);
      if (info.shape.size() > 1) says(p, info, length, data);
      extends(p, info);
      f.need_scale(p);
      says(p, info, length, data);
    };
    const auto fixed_scale = [&](const std::string& p, std::int64_t length, const std::string& data) {
      says(p, scale_info(p), length, data);   // one that is missing is left to validate
    };
    const auto along = [&](const std::string& p) {
      const DsetInfo info = f.dataset_info(p, false);
      return info.shape.empty() ? std::int64_t(0) : static_cast<std::int64_t>(info.shape[0]);
    };
    if (f.is_group("/mesh")) {
      const std::string& kind = s.mesh.kind;
      const std::string& per = s.mesh.per;
      const Label* group = s.label(s.mesh.per_group());
      need((kind == "shared" || kind == "changing") &&
               ((per == "fixed" && kind == "shared") || per == "run" || (group != nullptr && group->role == "group")),
           "E6", "the mesh's kind \"" + kind + "\" and per \"" + per + "\" are not ones this format "
           "has, so no runs can be added to it", "mesh");
    }
    f.need_scale("/row");
    for (const auto& kv : s.tables) {   // a table grows when a run brings a new name
      const std::string p = "/categories/" + kv.first;
      growable(p, f.dataset_info(p, false), {});
      growable_scale("/category_" + kv.first, along(p), "the names of " + p.substr(1));
    }
    if (!s.mesh.kind.empty()) fixed_scale("/mesh/axis", s.mesh.axes, "the coordinates' points");
    if (s.mesh.kind == "shared" && f.exists("/mesh/cell_types")) {
      fixed_scale("/mesh/cell_plus_one", along("/mesh/cell_offsets"), "the cell offsets");
      fixed_scale("/mesh/index", along("/mesh/cell_connectivity"), "the cells");
    }
    // The mesh scales flush() extends, whatever datasets use them; those of the
    // values of a changing mesh are checked below.
    if (s.mesh.kind == "shared" && !s.mesh.per_group().empty()) {
      growable_scale("/mesh/instance", along("/mesh/coordinates"), "the coordinates");
    }
    if (s.mesh.kind == "changing") {
      growable_scale("/mesh/instance_plus_one", along("/mesh/instance_nodes"), "the instances' starts");
      growable_scale("/mesh/node", along("/mesh/coordinates"), "the coordinates");
      extends("/mesh/node_value", scale_info("/mesh/node_value"));
      if (f.exists("/mesh/cell_types")) {
        growable_scale("/mesh/cell", along("/mesh/cell_types"), "the cell types");
        growable_scale("/mesh/cell_plus_one", along("/mesh/cell_offsets"), "the cell offsets");
        growable_scale("/mesh/index", along("/mesh/cell_connectivity"), "the cells");
        extends("/mesh/cell_value", scale_info("/mesh/cell_value"));
      }
    }
    resume("/row");
    // New rows go after the rows a dataset holds, so it must hold the file's.
    auto resume_rows = [&](const std::string& p, const Shape& trailing = {}) {
      resume(p, trailing);
      const auto at = w->pending_.find(p);
      need(at != w->pending_.end() && at->second->on_disk == s.rows, "E5",
           "\"" + p + "\" does not hold the file's " + std::to_string(s.rows) + " rows, so no runs can be "
           "added to it");
    };
    for (const auto& x : s.parameters) resume_rows(root(x.name));
    for (const auto& x : s.arrays) {
      // Runs added by a library that does not know arrays left this one
      // short; adding more would put its rows against other runs (E5).
      need(x.stored_rows == s.rows && x.length >= 1, "E5", array_rows_message(x, s.rows), x.name);
      fixed_scale(array_scale(x.name), x.length, "the runs of " + x.name);
      resume(root(x.name), {static_cast<hsize_t>(x.length)});
    }
    for (const auto& x : s.labels) {
      resume_rows(root(x.name));
    }
    for (auto& r : w->schema_.results) {
      if (r.where == "scalar") resume_rows(root(r.name));
      else if (s.mesh.kind == "shared") {
        resume_rows(field_path(r), {static_cast<hsize_t>(r.where == "node" ? s.mesh.n_nodes : s.mesh.n_cells)});
      }
      else resume(field_path(r));
      use_declared_rounding(r);
    }
    const Mesh& m = s.mesh;
    const Shape points = {static_cast<hsize_t>(m.n_nodes), static_cast<hsize_t>(m.axes)};
    if (m.kind == "shared" && m.per == "run") resume_rows("/mesh/coordinates", points);
    if (m.kind == "shared" && !m.per_group().empty()) resume("/mesh/coordinates", points);
    if (!m.per_group().empty()) resume_rows("/mesh/row_instance");
    if (m.kind == "changing") {
      for (const char* p : {"/mesh/instance_nodes", "/mesh/instance_cells",
                            "/mesh/coordinates", "/mesh/cell_types",
                            "/mesh/cell_offsets", "/mesh/cell_connectivity"}) {
        resume(p, std::string(p) == "/mesh/coordinates" ? Shape{static_cast<hsize_t>(m.axes)} : Shape{});
      }
      resume_rows("/mesh/row_node_start");
      if (f.exists("/mesh/cell_types")) resume_rows("/mesh/row_cell_start");
      for (const auto& ml : m.labels) resume(label_dataset(ml));
      const bool cells = f.exists("/mesh/cell_types");
      // A file without an instance yet takes what its first geometry has.
      w->schema_.mesh.has_cells = cells ? 1 : m.n_instances == 0 ? -1 : 0;
      const std::vector<std::int64_t> cn = f.read_i64("/mesh/instance_nodes");
      const std::vector<std::int64_t> cc = cells ? f.read_i64("/mesh/instance_cells")
                                                 : std::vector<std::int64_t>(cn.size(), 0);
      const auto starts_ok = [&](const std::vector<std::int64_t>& v, std::int64_t end) {
        return v.size() == static_cast<std::size_t>(m.n_instances) + 1 && v.front() == 0 &&
               v.back() == end && std::is_sorted(v.begin(), v.end());
      };
      need(starts_ok(cn, m.n_nodes) && starts_ok(cc, cells ? m.n_cells : 0), "E21",
           "where the instances' nodes and cells start (mesh/instance_nodes, mesh/instance_cells) does "
           "not agree with the mesh");
      for (std::size_t k = 0; k + 1 < cn.size(); ++k) {
        w->instance_nodes_.push_back(cn[k + 1] - cn[k]);
        w->instance_cells_.push_back(cc[k + 1] - cc[k]);
      }
      // The values the rows hold: where the last row's start, and its instance's.
      const auto values = [&](const std::string& what, const std::vector<std::int64_t>& sizes) {
        std::int64_t first = 0, k = s.rows - 1;
        if (s.rows > 0) {
          const std::vector<Selection> last = {Selection::range(s.rows - 1, s.rows)};
          f.read("/mesh/row_" + what + "_start", DType::Int64, last, &first, 8);
          if (!m.per_group().empty()) f.read("/mesh/row_instance", DType::Int64, last, &k, 8);
          need(k >= 0 && k < m.n_instances && first >= 0 &&
                   first <= std::numeric_limits<std::int64_t>::max() - sizes[static_cast<std::size_t>(k)],
               "E21", "the last run's instance or the start of its " + what + " values is not in the mesh");
          first += sizes[static_cast<std::size_t>(k)];
        }
        growable_scale("/mesh/" + what + "_value", first, "the runs' " + what + " fields");
        return first;
      };
      w->node_values_ = values("node", w->instance_nodes_);
      w->cell_values_ = cells ? values("cell", w->instance_cells_) : 0;
      // New values go after the ones a dataset holds, so it must hold those of
      // the runs, or of the instances, before them.
      const auto holds = [&](const std::string& p, std::int64_t length) {
        const auto at = w->pending_.find(p);
        need(at != w->pending_.end() && at->second->on_disk == length, "E19",
             "\"" + p + "\" does not hold the " + std::to_string(length) + " values the mesh gives "
             "it, so no runs can be added to it");
      };
      for (const auto& r : s.results) {
        if (r.where != "scalar") holds(field_path(r), r.where == "node" ? w->node_values_ : w->cell_values_);
      }
      for (const auto& ml : m.labels) holds(label_dataset(ml), ml.where == "node" ? m.n_nodes : m.n_cells);
    }
    w->instances_written_ = m.n_instances;
    if (!m.per_group().empty() && s.rows > 0) {
      const std::vector<std::int64_t> codes = f.read_i64("/" + m.per_group());
      const std::vector<std::int64_t> inst = f.read_i64("/mesh/row_instance");
      for (std::size_t i = 0; i < codes.size() && i < inst.size(); ++i) {
        // What a new run of the same member is counted by.
        need(inst[i] >= 0 && inst[i] < m.n_instances, "E21",
             "row " + std::to_string(i) + "'s instance (mesh/row_instance) is not in the mesh");
        w->member_instance_.emplace(codes[i], inst[i]);
      }
    }
    const std::vector<std::int64_t> ids = f.read_i64("/row");
    for (const std::int64_t id : ids) w->next_id_ = next_after(w->next_id_, id);
  }
  const std::string& copy = w->session_->copy();
  try {
    w->file_.reset(new File(File::open_write(copy)));
  } catch (const Error&) {
    // HDF5 writes to a file as it opens it to write.
    throw Error("", "cannot write the copy of \"" + path + "\" that the runs are added to (no "
                        "space left on the device, or a file its owner may not write?); \"" + path +
                        "\" is unchanged");
  }
  return w;
}

std::unique_ptr<Writer> Writer::create_model(const std::string& path,
                                             const std::string& writer_name,
                                             const std::string& mesh_kind,
                                             const std::string& per) {
  need(mesh_kind.empty() || mesh_kind == "shared", "E6",
       "a model file's mesh is shared (spec section 10.3)");
  need(mesh_kind.empty() || per == "fixed" || per == "run", "E6",
       "a model file's mesh is fixed, or computed per run by a model");
  std::unique_ptr<Writer> w = create(path, writer_name, mesh_kind, mesh_kind.empty() ? "fixed" : per);
  w->model_ = true;
  w->schema_.kind = "model";
  w->file_->replace_attr("/", "kind", AttrValue::text("model"));
  return w;
}

void Writer::need_own_process() const {
  need(!forked(), "", "\"" + path_ + "\" was opened to write by the process this one was forked "
                      "from, which alone can add to it or close it");
}

void Writer::forget_files() {
  // Freeing either would write to the parent's file or remove its copy.
  (void)file_.release();
  (void)session_.release();
  pending_.clear();
  closed_ = true;
}

Writer::~Writer() {
  if (forked()) {
    forget_files();
    return;
  }
  if (!closed_ && file_) {
    try {
      close();
    } catch (...) {
      // A destructor must not throw; close() is the call that reports.
    }
  }
}

void Writer::need_open() const {
  need_own_process();
  need(failure_.empty(), "", failure_);
  need(!closed_, "", "the file is closed");
  need(!finished_, "", "the file is finished and waits to replace the original; close it again");
}

void Writer::need_no_runs(const std::string& what) const {
  need(!datasets_ready_, "", what + " must come before the first run is added");
}

void Writer::check_new_root_name(const std::string& name) const {
  const std::string problem = name_problem(name);
  need(problem.empty(), "E8", "\"" + name + "\"" + problem, name);
  need(!reserved_root_name(name), "E8",
       "\"" + name + "\" is a reserved name (spec section 9.3)", name);
  need(!schema_.name_taken(name), "E8",
       "\"" + name + "\" is already used; names are unique in a file", name);
}

void Writer::set_attribute(const std::string& name, const std::string& value) {
  need_open();
  static const std::set<std::string> allowed = {"title", "license", "references", "source",
                                                "portion_marking"};
  const bool special = (name == "trained_on" && model_) || (name == "evaluated_from" && !model_);
  need(allowed.count(name) == 1 || special, "",
       "\"" + name + "\" is not one of title, license, references, source, portion_marking" +
           std::string(model_ ? ", trained_on" : ", evaluated_from"));
  // The rows an append takes were checked against the file's evaluated_from.
  need(!(session_ && name == "evaluated_from"), "",
       "evaluated_from is set when a file is created, and an append keeps it", name);
  need(valid_utf8(value), "E3", name + " is not valid UTF-8");
  need(value.size() <= max_root_text_bytes(name), "",
       name + " is " + std::to_string(value.size()) + " bytes, and holds at most " +
           std::to_string(max_root_text_bytes(name)));
  writing([&] { file_->replace_attr("/", name, AttrValue::text(value)); return 0; });
  if (name == "title") schema_.title = value;
  if (name == "license") schema_.license = value;
  if (name == "references") schema_.references = value;
  if (name == "source") schema_.source = value;
  if (name == "portion_marking") schema_.portion_marking = value;
  if (name == "trained_on") schema_.trained_on = value;
  if (name == "evaluated_from") schema_.evaluated_from = value;
}

void need_note(const std::string& key, const AttrValue& value) {
  const std::string problem = name_problem(key);
  need(problem.empty(), "E8", "the note key \"" + key + "\"" + problem, key);
  need(value.kind() != AttrValue::Kind::Str || valid_utf8(value.as_text()), "E3",
       key + ": a note is valid UTF-8", key);
  if (value.kind() == AttrValue::Kind::Str) {
    need(value.as_text().size() <= max_text_attribute_bytes(key), "",
         "the note \"" + key + "\" is " + std::to_string(value.as_text().size()) +
             " bytes, and a note holds at most " + std::to_string(max_text_attribute_bytes(key)) +
             "; keep a longer text in a file of its own, or as a private record", key);
  }
}

void Writer::set_note(const std::string& key, const AttrValue& value) {
  need_open();
  need_note(key, value);
  writing([&] {
    file_->make_group("/notes");
    // A note is not a boolean (spec section 9.2): 1 or 0.
    file_->replace_attr("/notes", key,
                        value.kind() == AttrValue::Kind::Bool ? AttrValue::integer(value.as_bool()) : value);
    return 0;
  });
}

void Writer::set_private(const std::string& name, const std::vector<unsigned char>& bytes) {
  writing([&] { store_private(name, bytes); return 0; });
}

void Writer::store_private(const std::string& name, const std::vector<unsigned char>& bytes) {
  need_open();
  const std::string problem = name_problem(name);
  need(problem.empty(), "E8", "the private record \"" + name + "\"" + problem, name);
  const std::string path = "/private/" + name;
  halfway_ = true;
  file_->make_group("/private");
  if (file_->exists(path)) file_->remove_link(path);
  const hsize_t n = static_cast<hsize_t>(bytes.size());
  file_->create_dataset(path, DType::UInt8, 0, {n}, {}, {}, {});
  if (n > 0) file_->write(path, DType::UInt8, {0}, {n}, bytes.data());
  halfway_ = false;
}

void Writer::declare_parameter(const Parameter& p) {
  need_open();
  need_no_runs("declaring a parameter");
  check_new_root_name(p.name);
  need(kParameterRoles.count(p.role) == 1, "",
       p.name + ": the role \"" + p.role + "\" is not design, condition or time",
       p.name);
  check_units(p.units, p.name);
  need(p.dtype == DType::Float64 || p.dtype == DType::Int64, "E4",
       p.name + ": a parameter is float64 or int64", p.name);
  need(p.lower.has_value() == p.upper.has_value(), "E16",
       p.name + ": give both bounds or neither", p.name);
  if (p.lower) {
    need(std::isfinite(*p.lower) && std::isfinite(*p.upper) && *p.lower <= *p.upper,
         "E16", p.name + ": give both bounds as finite numbers with lower <= upper", p.name);
  }
  need(p.run_group.empty() || p.role == "time", "E15",
       p.name + ": run_group belongs on a time parameter", p.name);
  need(!model_ || p.lower.has_value(), "E16",
       p.name + ": a model file's parameters need bounds, the model's domain", p.name);
  schema_.parameters.push_back(p);
}

void Writer::declare_array(const Array& a) {
  need_open();
  need_no_runs("declaring an array");
  check_new_root_name(a.name);
  need(kArrayRoles.count(a.role) == 1, "",
       a.name + ": the role \"" + a.role + "\" is not design or condition (an array is never a time)",
       a.name);
  check_units(a.units, a.name);
  need(a.dtype == DType::Float64 || a.dtype == DType::Int64, "E4",
       a.name + ": an array is float64 or int64", a.name);
  need(a.length >= 1, "E5", a.name + ": an array has a length of at least 1", a.name);
  // One row larger than a read returns could be written but never read back.
  // (The scale of its values, one float32 chunk, also stays under HDF5's 4 GiB.)
  need(static_cast<std::uint64_t>(a.length) < kMaxDatasetBytes / 8, "E26",
       a.name + ": an array of " + std::to_string(a.length) + " values per run is more than one can hold (" +
           std::to_string(kMaxDatasetBytes / 8 - 1) + " values: a run's values must fit one read)",
       a.name);
  need(a.lower.has_value() == a.upper.has_value(), "E16",
       a.name + ": give both bounds or neither", a.name);
  if (a.lower) {
    need(std::isfinite(*a.lower) && std::isfinite(*a.upper) && *a.lower <= *a.upper,
         "E16", a.name + ": give both bounds as finite numbers with lower <= upper", a.name);
  }
  need(!model_ || a.lower.has_value(), "E16",
       a.name + ": a model file's arrays need bounds, the model's domain", a.name);
  schema_.arrays.push_back(a);
}

void Writer::declare_label(const std::string& name, const std::string& role,
                           const std::vector<std::string>& categories, DType dtype) {
  need_open();
  need(dtype == DType::Int32 || dtype == DType::Int64, "E4",
       name + ": label codes must be int32 or int64", name);
  need_no_runs("declaring a label");
  check_new_root_name(name);
  need(kLabelRoles.count(role) == 1, "",
       name + ": the role \"" + role +
           "\" is not group, categorical, status or split",
       name);
  if (role == "status") {
    for (const auto& l : schema_.labels) {
      need(l.role != "status", "E15", "a file has at most one status label", name);
    }
  }
  std::set<std::string> seen;
  for (const auto& c : categories) {
    need(valid_utf8(c), "E4", name + ": a category is not valid UTF-8", name);
    need(seen.insert(c).second, "E9",
         name + ": the category \"" + c + "\" is listed twice", name);
  }
  check_table_budget({{name, categories}}, name);
  Label l;
  l.name = name;
  l.role = role;
  l.category = name;
  l.dtype = dtype;
  schema_.labels.push_back(l);
  schema_.tables[name] = categories;
}

void Writer::declare_result(const Result& r) {
  need_open();
  need_no_runs("declaring a result");
  need(r.where == "scalar" || r.where == "node" || r.where == "cell", "",
       r.name + ": a result is a scalar or a node or cell field", r.name);
  check_new_root_name(r.name);
  const std::string path = result_path(r);
  if (r.where != "scalar") {
    need(!schema_.mesh.kind.empty(), "",
         path + ": a field needs a mesh; create the file with one", path);
  }
  check_units(r.units, path);
  need(r.auto_dtype || is_float(r.dtype), "E4", path + ": results are float32 or float64",
       path);
  if (model_) {
    need(r.served() && !r.output.empty(), "E16",
         path + ": every result of a model file names its model and output", path);
  } else {
    need(!r.served(), "E16", path + ": a data file stores its results", path);
  }
  const Relation& rel = r.relation;
  need(valid_utf8(rel.method), "E3", path + ": method is not valid UTF-8", path);
  need(valid_utf8(r.vector), "E3", path + ": vector is not valid UTF-8", path);
  need(rel.statistic.empty() || rel.statistic == "std" || rel.statistic == "quantile",
       "E12", path + ": statistic is std or quantile", path);
  need(!rel.q || rel.statistic == "quantile", "E12",
       path + ": q belongs to a quantile", path);
  if (rel.statistic == "quantile") {
    need(rel.q && *rel.q > 0.0 && *rel.q < 1.0, "E12",
         path + ": a quantile needs q in (0, 1)", path);
  }
  need(rel.statistic.empty() || rel.with_respect_to.empty(), "E12",
       path + ": a result is a statistic or a derivative, not both", path);
  need((rel.statistic.empty() && rel.with_respect_to.empty()) || !rel.of.empty(),
       "E12", path + ": a relation names its result in of", path);
  need(rel.of.empty() || !rel.statistic.empty() || !rel.with_respect_to.empty(),
       "E12", path + ": of needs a statistic or with_respect_to", path);
  need(rel.with_respect_to != "coordinates" || !rel.axis.empty(), "E12",
       path + ": a derivative with respect to coordinates names its axis", path);
  need(r.vector.empty() || r.where != "scalar", "E13",
       path + ": scalars do not declare vectors", path);
  need(r.vector.empty() == r.axis.empty(), "E13",
       path + ": vector and axis go together", path);
  for (const std::string& a : {r.axis, rel.axis}) {
    need(a.empty() || a == "x" || a == "y" || a == "z", "E13",
         path + ": axis is x, y or z", path);
  }
  // The bound for a precision "as given" is checked again once it is known.
  need(r.round_bits < 0 || valid_round_bits(r.auto_dtype ? DType::Float64 : r.dtype, r.round_bits),
       "", path + ": round_bits keeps 1 to 22 bits of a float32, 1 to 51 of a "
                  "float64",
       path);
  need(!r.rounding || r.round_bits < 0, "",
       path + ": cannot request rounding while copying a stored declaration", path);
  need(!r.rounding || r.rounding->dtype == DType::Int64 ||
           (r.rounding->dtype == DType::Int32 && r.rounding->bits >= INT32_MIN &&
            r.rounding->bits <= INT32_MAX),
       "E3", path + ": _QuantizeBitRoundNumberOfSignificantBits must be an int32 or int64 scalar",
       path);
  schema_.results.push_back(r);
}

void Writer::declare_mesh_label(const MeshLabel& m,
                                const std::vector<std::string>& categories) {
  need_open();
  need(!schema_.mesh.kind.empty(), "", "a mesh label needs a mesh");
  need(m.where == "node" || m.where == "cell", "",
       "a mesh label is at nodes or cells");
  need(!schema_.mesh.set_done && !datasets_ready_, "",
       "mesh labels are declared before the mesh is set and before the first run");
  need(m.dtype == DType::Int32 || m.dtype == DType::Int64, "E4",
       m.name + ": mesh-label codes must be int32 or int64", m.name);
  check_new_root_name(m.name);
  MeshLabel copy = m;
  if (!categories.empty()) {
    std::set<std::string> seen;
    for (const auto& c : categories) {
      need(valid_utf8(c), "E4", m.name + ": a category is not valid UTF-8", m.name);
      need(seen.insert(c).second, "E9",
           m.name + ": the category \"" + c + "\" is listed twice", m.name);
    }
    copy.category = m.name;
    need(schema_.tables.count(m.name) == 0, "E8",
         m.name + ": a table of that name already exists", m.name);
    check_table_budget({{m.name, categories}}, m.name);
    schema_.tables[m.name] = categories;
  }
  schema_.mesh.labels.push_back(copy);
}

void Writer::declare_coordinates(const std::string& units, DType dtype, int axes,
                                 const std::string& model, const std::string& output) {
  need_open();
  need(model.empty() || (model_ && schema_.mesh.per == "run"), "E16",
       "coordinates computed by a model belong to a model file whose mesh is per run");
  need(!model_ || schema_.mesh.per == "fixed" || !model.empty(), "E16",
       "a model file's coordinates per run are computed by a model; name it");
  need(model.empty() || !output.empty(), "E17", "coordinates a model computes name its output");
  need(!schema_.mesh.kind.empty(), "", "coordinates need a mesh");
  need(!schema_.mesh.set_done && !datasets_ready_, "",
       "the coordinates are declared before the mesh is set and before the "
       "first run");
  check_units(units, "coordinates");
  need(axes >= 1 && axes <= 3, "E24", "coordinates have 1 to 3 axes");
  const bool as_given = dtype == DType::String;   // String: "as given"
  need(as_given || is_float(dtype), "E4", "coordinates are float32 or float64");
  // Checked; now recorded (a refused call changes nothing).
  schema_.mesh.coordinate_model = model;
  schema_.mesh.coordinate_output = output;
  schema_.mesh.coordinate_units = units;
  schema_.mesh.coordinate_dtype_auto = as_given;
  schema_.mesh.coordinate_dtype = as_given ? DType::Float64 : dtype;
  schema_.mesh.axes = axes;
}

void Writer::set_constant(const Constant& c) {
  writing([&] { store_constant(c); return 0; });
}

void Writer::store_constant(const Constant& c) {
  need_open();
  check_new_root_name(c.name);
  check_units(c.units, c.name);
  need_known(c);
  need(c.dtype == DType::Float32 || c.dtype == DType::Float64 ||
           c.dtype == DType::Int64,
       "E4", c.name + ": a constant is float32, float64 or int64", c.name);
  const auto v = static_cast<float>(c.f);
  if (c.dtype == DType::Float32 && !std::isfinite(v) && std::isfinite(c.f)) {
    throw Error("E4", c.name + ": " + format_f64(c.f) + " is beyond float32's range and would be "
                          "stored as infinity; declare float64", c.name);
  }
  const std::string p = root(c.name);
  need(!file_->exists(p), "E8", "\"" + c.name + "\" is already used; names are unique in a file", c.name);
  halfway_ = true;
  file_->create_dataset(p, c.dtype, 0, {}, {}, {}, {});
  if (c.dtype == DType::Int64) {
    file_->write(p, DType::Int64, {}, {}, &c.i);
  } else if (c.dtype == DType::Float32) {
    file_->write(p, DType::Float32, {}, {}, &v);
  } else {
    file_->write(p, DType::Float64, {}, {}, &c.f);
  }
  file_->write_attr(p, "role", AttrValue::text("constant"));
  file_->write_attr(p, "units", AttrValue::text(c.units));
  schema_.constants.push_back(c);
  halfway_ = false;
}

void Writer::set_generalisation_group(const std::string& label) {
  need_open();
  const Label* l = schema_.label(label);
  need(l != nullptr && l->role == "group", "E15",
       "the generalisation group must name a group label, and \"" + label +
           "\" is not one");
  writing([&] { file_->replace_attr("/", "generalisation_group", AttrValue::text(label)); return 0; });
  schema_.generalisation_group = label;
}

void Writer::set_mesh(const Geometry& g) {
  writing([&] { store_mesh(g); return 0; });
}

void Writer::store_mesh(const Geometry& g) {
  need_open();
  Mesh& m = schema_.mesh;
  need(m.kind == "shared", "",
       "set_mesh is for a shared mesh; a changing mesh takes its geometry with "
       "each run");
  need(!m.set_done, "", "the mesh is already set");
  need(!m.coordinate_units.empty(), "E7",
       "declare the coordinates (units, precision, axes) before set_mesh");
  need(g.axes == m.axes, "E24",
       "the geometry has " + std::to_string(g.axes) +
           " axes and the coordinates were declared with " + std::to_string(m.axes));
  need(g.n_nodes >= 1, "", "a mesh has at least one node");
  if (m.per == "fixed") {
    need(g.points.count == g.n_nodes * g.axes, "E5",
         "coordinates: expected n_nodes x axes values");
    need(is_float(g.points.dtype), "E4", "coordinates are float32 or float64");
  } else {
    need(g.points.count == 0, "",
         "coordinates that change per run or per group come with the runs");
  }
  check_cells(g.types, g.offsets, g.connectivity, g.n_nodes, "the mesh");
  // Everything is checked and converted before anything is written (a
  // refused call adds nothing).
  check_mesh_labels_fixed(g, g.n_nodes, static_cast<std::int64_t>(g.types.size()));
  std::vector<unsigned char> stored_points;
  if (m.per == "fixed") {
    const DType t = m.coordinate_dtype_auto ? g.points.dtype : m.coordinate_dtype;
    stored_points = convert(g.points, t, "coordinates");
    m.coordinate_dtype = t;
    m.coordinate_dtype_auto = false;
  }
  m.n_nodes = g.n_nodes;
  m.n_cells = static_cast<std::int64_t>(g.types.size());
  m.n_conn = static_cast<std::int64_t>(g.connectivity.size());
  File& f = *file_;
  halfway_ = true;
  f.make_group("/mesh");
  f.make_scale("/mesh/node", static_cast<hsize_t>(m.n_nodes), false);
  f.make_scale("/mesh/axis", static_cast<hsize_t>(m.axes), false);
  if (m.n_cells > 0) {
    const hsize_t nc = static_cast<hsize_t>(m.n_cells);
    const hsize_t ni = static_cast<hsize_t>(m.n_conn);
    f.make_scale("/mesh/cell", nc, false);
    f.make_scale("/mesh/cell_plus_one", nc + 1, false);
    f.make_scale("/mesh/index", ni, false);
    f.create_dataset("/mesh/cell_types", DType::UInt8, 0, {nc}, {},
                     end_to_end_chunk(1, {}), filters_);
    f.write("/mesh/cell_types", DType::UInt8, {0}, {nc}, g.types.data());
    f.attach_scale("/mesh/cell_types", "/mesh/cell", 0);
    f.create_dataset("/mesh/cell_offsets", DType::Int64, 0, {nc + 1}, {},
                     end_to_end_chunk(8, {}), filters_);
    f.write("/mesh/cell_offsets", DType::Int64, {0}, {nc + 1}, g.offsets.data());
    f.attach_scale("/mesh/cell_offsets", "/mesh/cell_plus_one", 0);
    f.create_dataset("/mesh/cell_connectivity", DType::Int64, 0, {ni}, {},
                     end_to_end_chunk(8, {}), filters_);
    f.write("/mesh/cell_connectivity", DType::Int64, {0}, {ni}, g.connectivity.data());
    f.attach_scale("/mesh/cell_connectivity", "/mesh/index", 0);
  }
  std::vector<double> cloud;
  if (m.n_cells == 0 && m.per == "fixed") {
    // Spec section 14 hashes the stored coordinates, widened to float64.
    Column stored;
    stored.dtype = m.coordinate_dtype;
    stored.count = g.points.count;
    stored.bytes = stored_points;
    const std::vector<unsigned char> b = convert(stored, DType::Float64, "coordinates");
    cloud.resize(b.size() / 8);
    if (!cloud.empty()) std::memcpy(cloud.data(), b.data(), b.size());
  }
  m.support_id = support_id_of(m.n_nodes, g.types, g.offsets, g.connectivity,
                               m.n_cells == 0 && m.per == "fixed" ? &cloud : nullptr);
  f.write_attr("/mesh", "kind", AttrValue::text("shared"));
  f.write_attr("/mesh", "per", AttrValue::text(m.per));
  f.write_attr("/mesh", "support_id", AttrValue::text(m.support_id));
  if (m.per == "fixed") {
    const DType t = m.coordinate_dtype;
    const hsize_t n = static_cast<hsize_t>(m.n_nodes);
    const hsize_t a = static_cast<hsize_t>(m.axes);
    f.create_dataset("/mesh/coordinates", t, 0, {n, a}, {},
                     end_to_end_chunk(dtype_size(t), {a}), filters_);
    f.write("/mesh/coordinates", t, {0, 0}, {n, a}, stored_points.data());
    f.attach_scale("/mesh/coordinates", "/mesh/node", 0);
    f.attach_scale("/mesh/coordinates", "/mesh/axis", 1);
    f.write_attr("/mesh/coordinates", "units", AttrValue::text(m.coordinate_units));
  }
  write_mesh_labels_fixed(g);
  m.set_done = true;
  halfway_ = false;
}

void Writer::check_mesh_labels_fixed(const Geometry& g, std::int64_t n_nodes,
                                     std::int64_t n_cells) const {
  const Mesh& m = schema_.mesh;
  for (const auto& ml : m.labels) {
    const auto it = g.labels.find(ml.name);
    const std::string p = mesh_label_path(ml);
    need(it != g.labels.end(), "E2", p + ": the mesh label's values are missing", p);
    need(ml.where == "node" || n_cells > 0, "", p + ": a point cloud has no cells", p);
    const std::size_t len = static_cast<std::size_t>(ml.where == "node" ? n_nodes : n_cells);
    need(it->second.size() == len, "E5", p + ": expected " + std::to_string(len) + " values", p);
    for (const std::int64_t x : it->second) {
      need(ml.dtype == DType::Int64 || (x >= INT32_MIN && x <= INT32_MAX), "E4",
           p + ": a code does not fit in int32", p);
      if (!ml.category.empty()) {
        need(x >= 0 && static_cast<std::size_t>(x) < schema_.tables.at(ml.category).size(), "E9",
             p + ": a code is outside its table", p);
      }
    }
  }
  check_mesh_labels_declared(g);
}

void Writer::check_mesh_labels_declared(const Geometry& g) const {
  for (const auto& kv : g.labels) {
    bool known = false;
    for (const auto& ml : schema_.mesh.labels) known = known || ml.name == kv.first;
    need(known, "E2", kv.first + " is given but not declared as a mesh label", kv.first);
  }
}

void Writer::write_mesh_labels_fixed(const Geometry& g) {
  // check_mesh_labels_fixed() has passed.
  const Mesh& m = schema_.mesh;
  File& f = *file_;
  for (const auto& ml : m.labels) {
    const std::vector<std::int64_t>& codes = g.labels.at(ml.name);
    const hsize_t len = static_cast<hsize_t>(codes.size());
    const std::string p = label_dataset(ml);
    f.create_dataset(p, ml.dtype, 0, {len}, {}, end_to_end_chunk(dtype_size(ml.dtype), {}),
                     filters_);
    if (ml.dtype == DType::Int64) {
      if (len > 0) f.write(p, DType::Int64, {0}, {len}, codes.data());
    } else {
      // Every code was checked to fit in int32.
      std::vector<std::int32_t> v(codes.size());
      for (std::size_t i = 0; i < v.size(); ++i) v[i] = static_cast<std::int32_t>(codes[i]);
      if (len > 0) f.write(p, DType::Int32, {0}, {len}, v.data());
    }
    f.attach_scale(p, ml.where == "node" ? "/mesh/node" : "/mesh/cell", 0);
    if (!ml.category.empty()) f.write_attr(p, "category", AttrValue::text(ml.category));
  }
}

void Writer::create_root_dataset(const std::string& path, DType dtype,
                                 const std::vector<hsize_t>& trailing,
                                 const std::vector<std::string>& trailing_scales) {
  File& f = *file_;
  std::vector<hsize_t> shape = {0}, maxshape = {H5S_UNLIMITED};
  for (const hsize_t t : trailing) {
    shape.push_back(t);
    maxshape.push_back(t);
  }
  const std::vector<hsize_t> chunk = leading_chunk(dtype_size(dtype), trailing);
  f.create_dataset(path, dtype, 0, shape, maxshape, chunk, filters_);
  f.attach_scale(path, "/row", 0);
  for (std::size_t i = 0; i < trailing_scales.size(); ++i) {
    f.attach_scale(path, trailing_scales[i], static_cast<unsigned>(i + 1));
  }
  pending_[path] = make_pending(path, dtype, trailing, chunk[0], 0);
}

void Writer::check_preconditions(Schema& s, const Batch* first) {
  // The structure the first rows need, checked on `s`; nothing here writes.
  const Mesh& m = s.mesh;
  const std::string group = m.per_group();
  if (!group.empty()) {
    const Label* l = s.label(group);
    need(l != nullptr && l->role == "group", "E6", "per = group:" + group + " must name a group label");
  }
  if (m.kind == "shared") {
    need(m.set_done, "E2", "a shared mesh needs set_mesh before the first run");
    for (const auto& r : s.results) {
      need(r.where != "cell" || m.n_cells > 0, "", r.name + ": a point cloud has no cells",
           r.name);
    }
  } else if (m.kind == "changing") {
    need(m.axes >= 1 && m.axes <= 3 && !m.coordinate_units.empty(), "E24",
         "a changing mesh declares its coordinates (units, precision, axes) before the first run");
    if (m.has_cells < 0) {
      // Whether instances have cells is fixed by the first geometry; without
      // one, by whether cell fields or labels were declared.
      const Geometry* g = nullptr;
      if (first != nullptr && !first->run_geometry.empty()) g = &first->run_geometry[0];
      if (first != nullptr && g == nullptr && !first->member_geometry.empty()) {
        g = &first->member_geometry.begin()->second;
      }
      bool cell_things = false;
      for (const auto& r : s.results) cell_things = cell_things || r.where == "cell";
      for (const auto& ml : m.labels) cell_things = cell_things || ml.where == "cell";
      s.mesh.has_cells = g != nullptr ? (g->types.empty() ? 0 : 1) : (cell_things ? 1 : 0);
    }
    if (s.mesh.has_cells == 0) {
      for (const auto& r : s.results) {
        need(r.where != "cell", "", r.name + ": a changing mesh without cells has no cell fields",
             r.name);
      }
      for (const auto& ml : m.labels) {
        need(ml.where != "cell", "", ml.name + ": a changing mesh without cells has no cell labels",
             ml.name);
      }
    }
  }
}

void Writer::resolve_autos(Schema& s, const Batch* first) {
  // Precision as given (spec section 11.1): what was declared "as given"
  // takes the dtype of the first values written, float64 when there are none.
  auto given = [&](const std::string& name) -> const Column* {
    if (first == nullptr) return nullptr;
    const auto it = first->values.find(name);
    return it == first->values.end() ? nullptr : &it->second;
  };
  for (auto& r : s.results) {
    if (!r.auto_dtype) continue;
    const Column* c = given(r.name);
    r.dtype = c != nullptr && c->dtype == DType::Float32 ? DType::Float32 : DType::Float64;
    r.auto_dtype = false;
    r.given_precision = true;
    need(r.round_bits < 0 || valid_round_bits(r.dtype, r.round_bits), "",
         result_path(r) + ": round_bits keeps 1 to 22 bits of a float32, 1 to 51 of a float64",
         result_path(r));
  }
  Mesh& m = s.mesh;
  if (m.coordinate_dtype_auto) {
    const Geometry* g = nullptr;
    if (first != nullptr && !first->run_geometry.empty()) g = &first->run_geometry[0];
    if (first != nullptr && g == nullptr && !first->member_geometry.empty()) {
      g = &first->member_geometry.begin()->second;
    }
    m.coordinate_dtype = g != nullptr && g->points.dtype == DType::Float32 ? DType::Float32
                                                                           : DType::Float64;
    m.coordinate_dtype_auto = false;
    m.coordinate_given = true;
  }
}

void Writer::ensure_datasets(const Batch* first) {
  if (datasets_ready_) return;
  check_relations();
  check_preconditions(schema_, first);
  resolve_autos(schema_, first);
  File& f = *file_;
  Schema& s = schema_;
  Mesh& m = s.mesh;
  halfway_ = true;
  for (const auto& kv : s.tables) write_table(f, kv.first, kv.second, filters_);
  for (const auto& p : s.parameters) {
    const std::string path = root(p.name);
    create_root_dataset(path, p.dtype, {}, {});
    f.write_attr(path, "role", AttrValue::text(p.role));
    f.write_attr(path, "units", AttrValue::text(p.units));
    if (p.lower) f.write_attr(path, "lower", AttrValue::real(*p.lower));
    if (p.upper) f.write_attr(path, "upper", AttrValue::real(*p.upper));
    if (!p.run_group.empty()) f.write_attr(path, "run_group", AttrValue::text(p.run_group));
  }
  for (const auto& a : s.arrays) {
    const std::string path = root(a.name);
    const std::string scale = array_scale(a.name);
    f.make_scale(scale, static_cast<hsize_t>(a.length), false);
    create_root_dataset(path, a.dtype, {static_cast<hsize_t>(a.length)}, {scale});
    f.write_attr(path, "role", AttrValue::text(array_role_word(a.role)));
    f.write_attr(path, "units", AttrValue::text(a.units));
    if (a.lower) f.write_attr(path, "lower", AttrValue::real(*a.lower));
    if (a.upper) f.write_attr(path, "upper", AttrValue::real(*a.upper));
  }
  for (const auto& l : s.labels) {
    const std::string path = root(l.name);
    create_root_dataset(path, l.dtype, {}, {});
    f.write_attr(path, "role", AttrValue::text(l.role));
    f.write_attr(path, "category", AttrValue::text(l.category));
  }
  auto write_result_attrs = [&](const std::string& path, const Result& r) {
    if (r.where == "scalar") f.write_attr(path, "role", AttrValue::text("scalar"));
    f.write_attr(path, "units", AttrValue::text(r.units));
    const Relation& rel = r.relation;
    if (!rel.of.empty()) f.write_attr(path, "of", AttrValue::text(rel.of));
    if (!rel.statistic.empty()) f.write_attr(path, "statistic", AttrValue::text(rel.statistic));
    if (rel.q) f.write_attr(path, "q", AttrValue::real(*rel.q));
    if (!rel.method.empty()) f.write_attr(path, "method", AttrValue::text(rel.method));
    if (!rel.with_respect_to.empty()) {
      f.write_attr(path, "with_respect_to", AttrValue::text(rel.with_respect_to));
    }
    const std::string axis = !rel.axis.empty() ? rel.axis : r.axis;
    if (!axis.empty()) f.write_attr(path, "axis", AttrValue::text(axis));
    if (!r.vector.empty()) f.write_attr(path, "vector", AttrValue::text(r.vector));
    if (!r.model.empty()) f.write_attr(path, "model", AttrValue::text(r.model));
    if (!r.output.empty()) f.write_attr(path, "output", AttrValue::text(r.output));
    const char* bits = "_QuantizeBitRoundNumberOfSignificantBits";
    if (r.rounding && r.rounding->dtype == DType::Int32) {
      f.write_int32_attr(path, bits, static_cast<std::int32_t>(r.rounding->bits));
    } else if (r.rounding) {
      f.write_attr(path, bits, AttrValue::integer(r.rounding->bits));
    } else if (r.round_bits >= 0) {
      f.write_attr(path, bits, AttrValue::integer(r.round_bits));
    }
  };
  for (const auto& r : s.results) {
    if (r.where != "scalar") continue;
    create_root_dataset(root(r.name), r.dtype, {}, {});
    write_result_attrs(root(r.name), r);
  }
  const std::string group = m.per_group();
  if (m.kind == "shared") {
    const hsize_t n = static_cast<hsize_t>(m.n_nodes);
    const hsize_t a = static_cast<hsize_t>(m.axes);
    const DType t = m.coordinate_dtype;
    if (m.per == "run") {
      create_root_dataset("/mesh/coordinates", t, {n, a}, {"/mesh/node", "/mesh/axis"});
    } else if (!group.empty()) {
      f.make_scale("/mesh/instance", 0, true);
      const std::vector<hsize_t> chunk = leading_chunk(dtype_size(t), {n, a});
      f.create_dataset("/mesh/coordinates", t, 0, {0, n, a}, {H5S_UNLIMITED, n, a}, chunk,
                       filters_);
      f.attach_scale("/mesh/coordinates", "/mesh/instance", 0);
      f.attach_scale("/mesh/coordinates", "/mesh/node", 1);
      f.attach_scale("/mesh/coordinates", "/mesh/axis", 2);
      pending_["/mesh/coordinates"] = make_pending("/mesh/coordinates", t, {n, a}, chunk[0], 0);
      create_root_dataset("/mesh/row_instance", DType::Int64, {}, {});
    }
    if (m.per != "fixed") {
      f.write_attr("/mesh/coordinates", "units", AttrValue::text(m.coordinate_units));
      if (!m.coordinate_model.empty()) {
        f.write_attr("/mesh/coordinates", "model", AttrValue::text(m.coordinate_model));
        f.write_attr("/mesh/coordinates", "output", AttrValue::text(m.coordinate_output));
      }
    }
    for (const auto& r : s.results) {
      if (r.where == "scalar") continue;
      const hsize_t len = static_cast<hsize_t>(r.where == "node" ? m.n_nodes : m.n_cells);
      create_root_dataset(field_path(r), r.dtype, {len},
                          {r.where == "node" ? "/mesh/node" : "/mesh/cell"});
      write_result_attrs(field_path(r), r);
    }
  } else if (m.kind == "changing") {
    f.make_group("/mesh");
    const bool cells = m.has_cells == 1;
    for (const char* sc : {"/mesh/instance_plus_one", "/mesh/node", "/mesh/node_value"}) {
      f.make_scale(sc, 0, true);
    }
    if (cells) {
      for (const char* sc : {"/mesh/cell", "/mesh/cell_plus_one", "/mesh/index", "/mesh/cell_value"}) {
        f.make_scale(sc, 0, true);
      }
    }
    f.make_scale("/mesh/axis", static_cast<hsize_t>(m.axes), false);
    create_end_to_end("/mesh/instance_nodes", DType::Int64, {}, "/mesh/instance_plus_one");
    if (cells) create_end_to_end("/mesh/instance_cells", DType::Int64, {}, "/mesh/instance_plus_one");
    create_end_to_end("/mesh/coordinates", m.coordinate_dtype, {static_cast<hsize_t>(m.axes)},
               "/mesh/node", {"/mesh/axis"});
    f.write_attr("/mesh/coordinates", "units", AttrValue::text(m.coordinate_units));
    if (cells) {
      create_end_to_end("/mesh/cell_types", DType::UInt8, {}, "/mesh/cell");
      create_end_to_end("/mesh/cell_offsets", DType::Int64, {}, "/mesh/cell_plus_one");
      create_end_to_end("/mesh/cell_connectivity", DType::Int64, {}, "/mesh/index");
    }
    for (const auto& ml : m.labels) {
      const std::string p = label_dataset(ml);
      create_end_to_end(p, ml.dtype, {}, ml.where == "node" ? "/mesh/node" : "/mesh/cell");
      if (!ml.category.empty()) f.write_attr(p, "category", AttrValue::text(ml.category));
    }
    if (!group.empty()) create_root_dataset("/mesh/row_instance", DType::Int64, {}, {});
    create_root_dataset("/mesh/row_node_start", DType::Int64, {}, {});
    if (cells) create_root_dataset("/mesh/row_cell_start", DType::Int64, {}, {});
    for (const auto& r : s.results) {
      if (r.where == "scalar") continue;
      create_end_to_end(field_path(r), r.dtype, {},
                 r.where == "node" ? "/mesh/node_value" : "/mesh/cell_value");
      write_result_attrs(field_path(r), r);
    }
    const std::int64_t zero = 0;
    const auto* z = reinterpret_cast<const unsigned char*>(&zero);
    append_rows("/mesh/instance_nodes", z, 1, DType::Int64);
    if (cells) {
      append_rows("/mesh/instance_cells", z, 1, DType::Int64);
      append_rows("/mesh/cell_offsets", z, 1, DType::Int64);
    }
    f.write_attr("/mesh", "kind", AttrValue::text("changing"));
    f.write_attr("/mesh", "per", AttrValue::text(m.per));
    m.set_done = true;
  }
  datasets_ready_ = true;
  halfway_ = false;
}

void Writer::create_end_to_end(const std::string& path, DType t,
                               const std::vector<hsize_t>& trailing, const std::string& scale,
                               const std::vector<std::string>& more) {
  File& f = *file_;
  std::vector<hsize_t> shape = {0}, maxshape = {H5S_UNLIMITED};
  for (const hsize_t x : trailing) {
    shape.push_back(x);
    maxshape.push_back(x);
  }
  const std::vector<hsize_t> chunk = end_to_end_chunk(dtype_size(t), trailing);
  f.create_dataset(path, t, 0, shape, maxshape, chunk, filters_);
  f.attach_scale(path, scale, 0);
  for (std::size_t i = 0; i < more.size(); ++i) {
    f.attach_scale(path, more[i], static_cast<unsigned>(i + 1));
  }
  pending_[path] = make_pending(path, t, trailing, chunk[0], 0);
}

// What a changing mesh with cells holds beyond one without, in a file that
// was closed before its first geometry said which it is.
void Writer::add_cell_datasets() {
  halfway_ = true;
  for (const char* sc : {"/mesh/cell", "/mesh/cell_plus_one", "/mesh/index", "/mesh/cell_value"}) {
    file_->make_scale(sc, 0, true);
  }
  create_end_to_end("/mesh/instance_cells", DType::Int64, {}, "/mesh/instance_plus_one");
  create_end_to_end("/mesh/cell_types", DType::UInt8, {}, "/mesh/cell");
  create_end_to_end("/mesh/cell_offsets", DType::Int64, {}, "/mesh/cell_plus_one");
  create_end_to_end("/mesh/cell_connectivity", DType::Int64, {}, "/mesh/index");
  create_root_dataset("/mesh/row_cell_start", DType::Int64, {}, {});
  const std::int64_t zero = 0;
  const auto* z = reinterpret_cast<const unsigned char*>(&zero);
  append_rows("/mesh/instance_cells", z, 1, DType::Int64);
  append_rows("/mesh/cell_offsets", z, 1, DType::Int64);
  halfway_ = false;
}

void Writer::append_rows(const std::string& path, const unsigned char* data,
                         std::int64_t rows, DType mem) {
  if (rows == 0) return;
  auto it = pending_.find(path);
  need(it != pending_.end(), "", "internal: no pending state for " + path);
  Pending& p = *it->second;
  need(mem == p.dtype, "", "internal: dtype mismatch for " + path);
  File& f = *file_;
  while (rows > 0) {
    // The rows to the next chunk border. A whole chunk goes to the file
    // straight from the caller's block; only what does not fill one waits.
    const std::int64_t c = static_cast<std::int64_t>(p.chunk_rows);
    const std::int64_t want = c - p.on_disk % c;
    const std::int64_t take = std::min(rows, want - p.buffered);
    const std::size_t bytes = static_cast<std::size_t>(take) * p.entry_bytes;
    const bool whole = p.buffered + take == want;
    const unsigned char* chunk = data;
    if (!whole || p.buffered > 0) {
      p.buffer.insert(p.buffer.end(), data, data + bytes);
      p.buffered += take;
      chunk = p.buffer.data();
    }
    if (!whole) return;
    if (p.shown > 0) take_back_unfilled();
    data += bytes;
    rows -= take;
    std::vector<hsize_t> shape = {static_cast<hsize_t>(p.on_disk + want)};
    std::vector<hsize_t> start = {static_cast<hsize_t>(p.on_disk)};
    std::vector<hsize_t> count = {static_cast<hsize_t>(want)};
    for (const hsize_t t : p.trailing) {
      shape.push_back(t);
      start.push_back(0);
      count.push_back(t);
    }
    f.set_extent(p.path, shape);
    f.write(p.path, p.dtype, start, count, chunk);
    p.buffer.clear();
    p.buffered = p.shown = 0;
    p.on_disk += want;
  }
}

std::int64_t Writer::code_of(const std::string& table, const std::string& name,
                             std::vector<std::string>* added,
                             std::unordered_map<std::string, std::int64_t>* added_codes) const {
  const auto& known = table_codes(table);
  const auto found = known.find(name);
  if (found != known.end()) return found->second;
  const auto fresh = added_codes->find(name);
  if (fresh != added_codes->end()) return fresh->second;
  need(valid_utf8(name), "E4", table + ": a name is not valid UTF-8", table);
  const auto code = static_cast<std::int64_t>(schema_.tables.at(table).size() + added->size());
  added->push_back(name);
  added_codes->emplace(name, code);
  return code;
}

const std::unordered_map<std::string, std::int64_t>& Writer::table_codes(
    const std::string& table) const {
  // Tables only grow, so the index is extended by the entries it has not
  // seen; the first of two equal entries keeps its code, as a scan found it.
  const auto& entries = schema_.tables.at(table);
  TableCodes& t = table_codes_[table];
  if (t.indexed > entries.size()) t = TableCodes();
  for (; t.indexed < entries.size(); ++t.indexed) {
    t.codes.emplace(entries[t.indexed], static_cast<std::int64_t>(t.indexed));
  }
  return t.codes;
}

void Writer::check_table_budget(const std::map<std::string, std::vector<std::string>>& more,
                                const std::string& path) const {
  const std::size_t most = std::numeric_limits<std::size_t>::max();
  std::size_t names = 0, bytes = 0;
  auto count = [&](const std::string& table, const std::vector<std::string>* entries,
                   const std::vector<std::string>* added) {
    // A table is stored as fixed-length strings as wide as its longest name
    // (or as the table already in the file), and read as count x width.
    std::size_t n = 0, width = 1;
    for (const std::vector<std::string>* v : {entries, added}) {
      if (v == nullptr) continue;
      n += v->size();
      for (const auto& e : *v) width = std::max(width, e.size());
    }
    const std::string h5 = "/categories/" + table;
    if (file_ && file_->exists(h5)) width = std::max(width, file_->dataset_info(h5, false).type.size);
    names += n;
    const std::size_t these = (n != 0 && width > most / n) ? most : n * width;
    bytes = (these > most - bytes) ? most : bytes + these;
  };
  for (const auto& kv : schema_.tables) {
    const auto it = more.find(kv.first);
    count(kv.first, &kv.second, it == more.end() ? nullptr : &it->second);
  }
  for (const auto& kv : more) {
    if (schema_.tables.count(kv.first) == 0) count(kv.first, nullptr, &kv.second);
  }
  need(names <= kMaxTableEntries && bytes <= kMaxTableBytes, "E26",
       "the category tables would hold " + std::to_string(names) + " names in " +
           (bytes == most ? std::string("more bytes than can be counted") : std::to_string(bytes) + " bytes") +
           ", more than a reader reads when a file opens (" + std::to_string(kMaxTableEntries) +
           " names, " + std::to_string(kMaxTableBytes) +
           " bytes, spec section 9.6); use fewer or shorter names",
       path);
}

void Writer::check_codes(const std::string& table) {
  // Those of the file as it was opened to append, once; this session's are checked as they come.
  if (session_ == nullptr || !checked_codes_.insert(table).second) return;
  const auto entries = static_cast<std::int64_t>(schema_.tables.at(table).size());
  constexpr std::int64_t block = std::int64_t(1) << 16;
  std::vector<std::int64_t> codes;
  for (const auto& x : schema_.labels) {
    if (x.category != table) continue;
    const auto stored = pending_.find(root(x.name));
    const std::int64_t rows = stored == pending_.end() ? 0 : stored->second->on_disk;
    for (std::int64_t a = 0; a < rows; a += block) {
      codes.resize(static_cast<std::size_t>(std::min(rows - a, block)));
      file_->read(root(x.name), DType::Int64, {Selection::range(a, a + static_cast<std::int64_t>(codes.size()))},
                  codes.data(), codes.size() * 8);
      for (std::size_t i = 0; i < codes.size(); ++i) {
        if (codes[i] >= 0 && codes[i] < entries) continue;
        checked_codes_.erase(table);
        throw Error("E9", x.name + ": row " + std::to_string(a + static_cast<std::int64_t>(i)) +
                              " (counting from 0) has code " + std::to_string(codes[i]) + ", outside its table, so "
                              "runs with new names cannot be added to this file", x.name);
      }
    }
  }
}

void Writer::grow_table(const std::string& table, const std::vector<std::string>& added) {
  if (added.empty()) return;
  File& f = *file_;
  std::vector<std::string>& entries = schema_.tables[table];
  const std::string path = "/categories/" + table;
  const std::string scale = "/category_" + table;
  const DsetInfo info = f.dataset_info(path, false);
  std::size_t width = info.type.size;
  bool wider = false;
  for (const auto& a : added) {
    if (a.size() > width) {
      width = a.size();
      wider = true;
    }
  }
  const std::size_t old = entries.size();
  const std::string next = "/categories/." + table;
  const bool taken = wider && f.exists(next);
  halfway_ = true;
  if (!wider) {
    entries.insert(entries.end(), added.begin(), added.end());
    f.set_scale_length(scale, entries.size());
    f.set_extent(path, {entries.size()});
    f.write_strings(path, old, added);
    halfway_ = false;
    return;
  }
  // A wider string type is a new dataset (spec section 11.5). It is written
  // beside the old table and takes its place only once whole, so a failure
  // leaves the old table. No table's name starts with a dot. A failed
  // attachment has already lost the scale's REFERENCE_LIST, and its error
  // says the file must be discarded, so it is not undone here.
  try {
    entries.insert(entries.end(), added.begin(), added.end());
    f.create_dataset(next, DType::String, width, {entries.size()}, {H5S_UNLIMITED},
                     table_chunk(width), filters_);
    f.write_strings(next, 0, entries);
  } catch (...) {
    entries.resize(old);
    if (!f.failed()) {
      if (!taken && f.exists(next)) f.remove_link(next);
      halfway_ = false;
    }
    throw;
  }
  f.attach_scale(next, scale, 0);
  f.set_scale_length(scale, entries.size());
  f.detach_scale(path, scale, 0);
  f.remove_link(path);
  f.move_link(next, path);
  halfway_ = false;
}

void Writer::check_relations() const {
  const Schema& s = schema_;
  for (const auto& r : s.results) {
    const std::string path = result_path(r);
    const Relation& rel = r.relation;
    if (!rel.of.empty()) {
      const Result* t = nullptr;
      for (const auto& c : s.results) {
        if (c.name == rel.of) t = &c;
      }
      need(t != nullptr, "E12", path + ": of names \"" + rel.of + "\", which is not a result",
           path);
      need(t->relation.statistic.empty() && t->relation.with_respect_to.empty(), "E12",
           path + ": of names a relation", path);
      if (rel.with_respect_to == "coordinates") {
        need(r.where == "node" && t->where == "scalar", "E12",
             path + ": a derivative with respect to node position is a node field "
                    "whose of is a scalar",
             path);
      } else {
        need(t->where == r.where, "E12",
             path + ": a relation has the location of its of (" + t->where + ")", path);
      }
      if (rel.statistic == "std" || rel.statistic == "quantile") {
        need(t->units == r.units, "E12",
             path + ": a " + rel.statistic + " has the units of its result (" + t->units + ")",
             path);
      }
    }
    if (!rel.with_respect_to.empty() && rel.with_respect_to != "coordinates") {
      need(s.array(rel.with_respect_to) == nullptr, "E12",
           path + ": with_respect_to names the array \"" + rel.with_respect_to +
               "\"; a derivative is with respect to a parameter or coordinates",
           path);
      need(s.parameter(rel.with_respect_to) != nullptr, "E12",
           path + ": with_respect_to names \"" + rel.with_respect_to +
               "\", which is not a parameter",
           path);
    }
    const std::string axis = !rel.axis.empty() ? rel.axis : r.axis;
    if (rel.with_respect_to == "coordinates" && !axis.empty()) {
      const int index = axis == "x" ? 0 : (axis == "y" ? 1 : 2);
      need(index < s.mesh.axes, "E13",
           path + ": axis " + axis + " is not among the coordinates' axes", path);
    }
  }
  std::map<std::string, std::vector<const Result*>> vectors;
  for (const auto& r : s.results) {
    if (!r.vector.empty()) vectors[r.vector].push_back(&r);
  }
  for (const auto& kv : vectors) {
    std::set<std::string> axes;
    for (const Result* r : kv.second) {
      need(r->where == kv.second[0]->where && r->units == kv.second[0]->units, "E13",
           "vector " + kv.first + ": its fields differ in location or units");
      need(axes.insert(r->axis).second, "E13",
           "vector " + kv.first + ": two fields claim axis " + r->axis);
      const int index = r->axis == "x" ? 0 : (r->axis == "y" ? 1 : 2);
      need(index < s.mesh.axes, "E13",
           "vector " + kv.first + ": axis " + r->axis + " is not among the coordinates' axes");
    }
  }
  for (const auto& p : s.parameters) {
    if (p.run_group.empty()) continue;
    const Label* l = s.label(p.run_group);
    need(l != nullptr && l->role == "group", "E15",
         p.name + ": run_group must name a group label", p.name);
  }
}

void Writer::give_up() {
  // HDF5's own error names one call, and says nothing of why.
  const bool unwritten = file_->failed();
  closed_ = true;
  failure_ = "out of memory";   // stays when there is none for the rest
  pending_.clear();
  std::string left;   // of the file, for the message
  if (created_) {
    const bool kept = file_->has_whole_state();
    left = !kept                ? file_->discard(path_)
           : file_->go_back() ? "\"" + path_ + "\" keeps the runs that were added before"
                              : "\"" + path_ + "\" was left as the failed write left it, and may not open";
  }
  file_.reset();
  session_.reset();   // an append's copy goes and the file stays as it was
  std::string rule, path, why = "cannot write the file (no space left on the device?)";
  if (std::current_exception()) {
    try {
      throw;
    } catch (const std::bad_alloc&) {
      why = "out of memory";
    } catch (const Error& e) {
      if (!unwritten) {
        why = e.what();
        rule = e.rule();
        path = e.path();
      }
    } catch (const std::exception& e) {
      if (!unwritten) why = e.what();
    }
  }
  failure_ = why + "; " + (created_ ? left : "\"" + path_ + "\" is unchanged");
  throw Error(rule, failure_, path);
}

template <class Step>
std::int64_t Writer::writing(Step step) {
  need(failure_.empty(), "", failure_);
  std::int64_t result = 0;
  try {
    result = step();
  } catch (...) {
    if (file_ && (file_->failed() || halfway_)) give_up();
    throw;
  }
  if (file_ && file_->failed()) give_up();
  added_ = true;   // what adds nothing puts it back
  return result;
}

void Writer::need_as_given(const Batch& batch) const {
  if (session_ == nullptr) return;
  for (const Result& r : schema_.results) {
    const auto given = batch.values.find(r.name);
    if (given == batch.values.end() || r.dtype != DType::Float32 || !is_int(given->second.dtype)) continue;
    for (std::int64_t i = 0; i < given->second.count; ++i) {
      const std::int64_t x = int_at(given->second, static_cast<std::size_t>(i));
      const float there = static_cast<float>(x);
      if (there < 9223372036854775808.0f && static_cast<std::int64_t>(there) == x) continue;
      throw Error("E4", r.name + ": the whole number " + std::to_string(x) + " is none that float32 holds, the type of " +
                            r.name + " in the file; give it as a float32 that is near enough", r.name);
    }
  }
}

void Writer::tell_of(const Batch& batch) {
  if (batch.runs == 0) return;
  const auto say = [&](const std::string& name, const std::string& what) {
    if (told_.insert(name + what).second) tell(path_, "\"" + path_ + "\": " + name + " " + what);
  };
  for (const Label& l : schema_.labels) {
    // What another language, or pandas, wrote for true and false beside what this one does.
    const auto given = batch.names.find(l.name);
    if (given == batch.names.end()) continue;
    const auto& known = table_codes(l.category);
    for (const auto& [here, there] : {std::pair("true", "True"), std::pair("false", "False")}) {
      if (known.count(there) == 0 || std::find(given->second.begin(), given->second.end(), here) == given->second.end()) continue;
      say(l.name, std::string("has the category \"") + there + "\" and got \"" + here + "\" beside it; give the text \"" + there +
                      "\" to mean the same");
    }
  }
  if (session_ == nullptr) return;
  for (const Parameter& p : schema_.parameters) {
    const auto given = batch.values.find(p.name);
    for (std::int64_t i = 0; given != batch.values.end() && is_float(given->second.dtype) && i < given->second.count; ++i) {
      if (std::isinf(float_at(given->second, static_cast<std::size_t>(i)))) say(p.name, "is an input, and was given as infinity in a run, which is stored");
    }
  }
  for (const Result& r : schema_.results) {
    const auto given = batch.values.find(r.name);
    if (given == batch.values.end()) {
      say(r.name, "was not given with a run, so its value there is NaN");
      continue;
    }
    if (!is_float(given->second.dtype)) continue;
    bool infinite = false, negative = false, rounded = false;
    for (std::int64_t i = 0; i < given->second.count; ++i) {
      const double v = float_at(given->second, static_cast<std::size_t>(i));
      rounded = rounded || (r.dtype == DType::Float32 && !std::isnan(v) && static_cast<float>(v) != v);
      infinite = infinite || std::isinf(v);
      negative = negative || v < 0;
    }
    if (rounded) say(r.name, "is float32 in the file, so its float64 values are rounded");
    if (infinite) say(r.name, "was given as infinity in a run, and is stored so");
    if (negative && r.relation.statistic == "std") say(r.name, "is a standard deviation, and was given a negative value, which is stored");
  }
}

std::int64_t Writer::add_runs(const Batch& batch, bool check_only) {
  const bool before = added_;
  const std::int64_t result = writing([&] { return commit(batch, check_only); });
  if (check_only || batch.runs == 0) added_ = before;
  return result;
}

void Writer::keep() {
  if (session_ != nullptr) return;
  if (!unfinished_) {
    unfinished_ = true;
    file_->write_attr("/", kUnfinished, AttrValue::text(kNotClosed));
  }
  flush();
}

void Writer::flush() {
  need_own_process();
  const bool before = added_;
  writing([&] {
    write_pending();
    if (created_ && unfinished_) file_->whole();
    return 0;
  });
  added_ = before;
}

void Writer::close() {
  if (closed_ && failure_.empty()) return;
  need_own_process();
  writing([&] { finish(); return 0; });
}

// Runs that are added to a file that was removed would be lost without a word.  One that was moved is written where it is.
void Writer::need_file() {
  if (!created_ || moved_ || file_->is_at(path_)) return;
  need(file_->state().named, "",
       "\"" + path_ + "\" is no longer there: something removed or replaced it while it was being written. Its runs are "
           "lost with it; write them to a new file");
  moved_ = true;
  tell(path_, "\"" + path_ + "\" was moved or renamed while it was being written. It is written on where it is now");
}

// A write that fails partway leaves the study unfinished, so a disk without room is found before one starts.
void Writer::need_room(const Batch& batch) const {
  std::uintmax_t bytes = 0;
  for (const auto& kv : batch.values) bytes += kv.second.bytes.size();
  const auto of = [&](const Geometry& g) {
    bytes += g.points.bytes.size() + g.types.size() + 8 * (g.offsets.size() + g.connectivity.size());
    for (const auto& kv : g.labels) bytes += 8 * kv.second.size();
  };
  for (const Geometry& g : batch.run_geometry) of(g);
  for (const auto& kv : batch.member_geometry) of(kv.second);
  std::error_code ec;
  const auto folder = std::filesystem::absolute(std::filesystem::u8path(path_), ec).parent_path();
  const std::filesystem::space_info disk = std::filesystem::space(folder, ec);
  const std::uintmax_t left = disk.available;
  if (ec || left == static_cast<std::uintmax_t>(-1) || disk.capacity == 0) return;   // some do not say
  const std::uintmax_t wanted = bytes + (std::uintmax_t(1) << 20);
  need(left >= wanted, "",
       "the disk of \"" + path_ + "\" has " + std::to_string(left >> 20) + " MB left, and adding this can take " +
           std::to_string((wanted >> 20) + 1) + " MB; nothing was added. Make room and add it again");
}

std::int64_t Writer::commit(const Batch& batch, bool check_only) {
  need_open();
  need(!model_, "E16", "a model file has no runs; evaluate it to get a data file");
  // Before the first rows, the declarations are resolved against this batch
  // (precisions as given, whether a changing mesh has cells) on the schema,
  // and put back if the batch is refused: a refused call adds nothing.
  struct Restore {
    Writer* w;
    std::vector<Parameter> parameters;
    std::vector<Result> results;
    Mesh mesh;
    bool active = false;
    ~Restore() {
      if (active) {
        w->schema_.parameters = std::move(parameters);
        w->schema_.results = std::move(results);
        w->schema_.mesh = std::move(mesh);
      }
    }
  } restore{this, {}, {}, {}, false};
  const bool cells_unsettled = datasets_ready_ && schema_.mesh.kind == "changing" &&
                               schema_.mesh.has_cells < 0 && batch.runs > 0;
  if (cells_unsettled) {
    restore.parameters = schema_.parameters;
    restore.results = schema_.results;
    restore.mesh = schema_.mesh;
    restore.active = true;
    check_preconditions(schema_, &batch);
  }
  if (!datasets_ready_) {
    check_relations();
    restore.parameters = schema_.parameters;
    restore.results = schema_.results;
    restore.mesh = schema_.mesh;
    restore.active = true;
    check_preconditions(schema_, &batch);
    resolve_autos(schema_, &batch);
  }
  const Schema& s = schema_;
  const Mesh& m = s.mesh;
  const std::int64_t n = batch.runs;
  need(n >= 0, "", "a batch has zero or more runs");
  if (n == 0) {   // of columns without values: one that holds some lost its count
    for (const auto& kv : batch.values) {
      need(kv.second.count == 0, "E5", kv.first + ": " + per_run(kv.second.count, 0), kv.first);
    }
    for (const auto& kv : batch.names) {
      need(kv.second.empty(), "E5",
           kv.first + ": " + per_run(static_cast<std::int64_t>(kv.second.size()), 0, "names"), kv.first);
    }
    need(batch.run_geometry.empty() && batch.member_geometry.empty(), "E5",
         "geometry was given for 0 runs");
    // It assigns no id. Keep the hint when it is representable.
    return next_id_ < ids_end ? static_cast<std::int64_t>(next_id_) : 0;
  }
  const std::size_t N = static_cast<std::size_t>(n);
  need(batch.ids.empty() || batch.ids.size() == N, "", "internal: one id per run to keep");
  // Ids kept by a copy are its own; new ids must all fit, or none is given.
  const bool new_ids = batch.ids.empty();
  if (new_ids) {
    const std::uint64_t left = ids_end - next_id_;
    if (static_cast<std::uint64_t>(n) > left) {
      throw Error("", "the batch needs " + std::to_string(n) + " row ids, but only " +
                          std::to_string(left) + " remain in the int64 range");
    }
  }
  // --- check everything before writing anything --------------------------
  // First a name nobody declared: a misspelt one leaves the right one missing.
  std::set<std::string> declared;
  for (const auto& p : s.parameters) declared.insert(p.name);
  for (const auto& a : s.arrays) declared.insert(a.name);
  for (const auto& l : s.labels) declared.insert(l.name);
  for (const auto& r : s.results) declared.insert(r.name);
  for (const auto& c : s.constants) {
    need(batch.values.count(c.name) + batch.names.count(c.name) == 0, "E2",
         c.name + " is a constant of the study; do not give it with the runs", c.name);
  }
  for (const auto& kv : batch.values) {
    need(declared.count(kv.first) == 1, "E2", kv.first + " is given but not declared", kv.first);
  }
  for (const auto& kv : batch.names) {
    need(declared.count(kv.first) == 1, "E2", kv.first + " is given but not declared", kv.first);
  }
  std::map<std::string, std::vector<unsigned char>> root_bytes;
  for (const auto& p : s.parameters) {
    const auto it = batch.values.find(p.name);
    if (it == batch.values.end()) {
      const auto text = batch.names.find(p.name);
      if (text != batch.names.end()) {
        throw Error("E2", given_text(p.name, "parameter", text->second), p.name);
      }
      throw Error("E2", p.name + ": every run needs a value", p.name);
    }
    need(it->second.count == n, "E5", p.name + ": " + per_run(it->second.count, n), p.name);
    root_bytes[p.name] = convert(it->second, p.dtype, p.name);
    need_present(root_bytes[p.name], p.dtype, p.name, 0);
  }
  for (const auto& a : s.arrays) {
    const auto it = batch.values.find(a.name);
    if (it == batch.values.end()) {
      const auto text = batch.names.find(a.name);
      if (text != batch.names.end()) {
        throw Error("E2", given_text(a.name, "array", text->second), a.name);
      }
      throw Error("E2", a.name + ": every run needs its " + std::to_string(a.length) + " values",
                  a.name);
    }
    // Overflow is impossible: a batch's count fits in memory, and length >= 1.
    need(it->second.count % a.length == 0 && it->second.count / a.length == n, "E5",
         a.name + ": " + std::to_string(it->second.count) + " values given for " +
             std::to_string(n) + (n == 1 ? " run" : " runs") + "; give " +
             std::to_string(a.length) + " per run, runs x " + std::to_string(a.length),
         a.name);
    root_bytes[a.name] = convert(it->second, a.dtype, a.name);
    need_present(root_bytes[a.name], a.dtype, a.name, a.length);
  }
  std::map<std::string, std::vector<std::string>> added;
  std::map<std::string, std::unordered_map<std::string, std::int64_t>> added_codes;
  std::map<std::string, std::vector<std::int64_t>> codes;
  for (const auto& l : s.labels) {
    std::vector<std::int64_t>& c = codes[l.name];
    const auto byname = batch.names.find(l.name);
    const auto bycode = batch.values.find(l.name);
    need(!(byname != batch.names.end() && bycode != batch.values.end()), "",
         l.name + ": give names or codes, not both", l.name);
    if (byname != batch.names.end()) {
      need(byname->second.size() == N, "E5",
           l.name + ": " + per_run(static_cast<std::int64_t>(byname->second.size()), n, "names"),
           l.name);
      for (const auto& nm : byname->second) {
        c.push_back(code_of(l.category, nm, &added[l.category], &added_codes[l.category]));
      }
    } else {
      need(bycode != batch.values.end(), "E2", l.name + ": every run needs a value", l.name);
      need(bycode->second.count == n, "E5", l.name + ": " + per_run(bycode->second.count, n, "codes"),
           l.name);
      need(!is_float(bycode->second.dtype), "E4",
           l.name + ": a label takes names as text, or integer codes counted from 0, and was given " +
               dtype_name(bycode->second.dtype) + " values", l.name);
      c = as_i64(bycode->second, l.name);
      const std::int64_t size = static_cast<std::int64_t>(s.tables.at(l.category).size());
      for (const std::int64_t v : c) {
        need(v >= 0 && v < size, "E9",
             l.name + ": code " + std::to_string(v) + " is outside its table; an integer given for a "
                      "label is a code, counted from 0, and a name is given as text",
             l.name);
      }
    }
  }
  for (const auto& r : s.results) {
    if (r.where != "scalar") continue;
    const auto it = batch.values.find(r.name);
    if (it == batch.values.end()) {
      const std::vector<double> nan(N, std::nan(""));
      root_bytes[r.name] = convert(Column::of(DType::Float64, nan.data(), n), r.dtype, r.name);
    } else {
      need(it->second.count == n, "E5", r.name + ": " + per_run(it->second.count, n), r.name);
      need(!(r.given_precision && r.dtype == DType::Float32 && it->second.dtype == DType::Float64),
           "E4", r.name + ": its first values were float32, so it is stored as float32; give "
                          "float32 values, or declare its precision to convert",
           r.name);
      root_bytes[r.name] = convert(it->second, r.dtype, r.name);
    }
    bitround(&root_bytes[r.name], r.dtype, r.round_bits);
  }
  // --- instances (spec sections 4.2 and 5) ----------------------------------
  const std::string group = m.per_group();
  std::vector<std::int64_t> instance_of(N, 0);
  std::vector<const Geometry*> new_geometry;     // in instance order
  if (!group.empty()) {
    const Label* gl = s.label(group);
    const auto& entries = s.tables.at(gl->category);
    const auto& more = added[gl->category];
    std::map<std::int64_t, std::int64_t> fresh;
    for (std::size_t i = 0; i < N; ++i) {
      const std::int64_t code = codes.at(group)[i];
      const auto known_it = member_instance_.find(code);
      if (known_it != member_instance_.end()) {
        instance_of[i] = known_it->second;
        continue;
      }
      const auto fresh_it = fresh.find(code);
      if (fresh_it != fresh.end()) {
        instance_of[i] = fresh_it->second;
        continue;
      }
      const std::int64_t inst = instances_written_ + static_cast<std::int64_t>(fresh.size());
      fresh[code] = inst;
      instance_of[i] = inst;
      const std::string nm = code < static_cast<std::int64_t>(entries.size())
                                 ? entries[static_cast<std::size_t>(code)]
                                 : more[static_cast<std::size_t>(code) - entries.size()];
      const auto g = batch.member_geometry.find(nm);
      need(g != batch.member_geometry.end(), "E2",
           "the " + group + " \"" + nm + "\" appears for the first time and needs its geometry",
           group);
      new_geometry.push_back(&g->second);
    }
    // A member that already has its geometry may be given it again, the
    // same; other geometry is refused (one member has one geometry).
    for (const auto& kv : batch.member_geometry) {
      bool used = false;
      for (const Geometry* g : new_geometry) used = used || g == &kv.second;
      if (used) continue;
      std::int64_t code = -1;
      for (std::size_t k = 0; k < entries.size() + more.size(); ++k) {
        const std::string& e = k < entries.size() ? entries[k] : more[k - entries.size()];
        if (e == kv.first) code = static_cast<std::int64_t>(k);
      }
      const auto stored = member_instance_.find(code);
      need(stored != member_instance_.end(), "",
           "geometry was given for \"" + kv.first + "\", which has no run here", group);
      need(geometry_print(kv.second) == instance_print(stored->second), "",
           "the " + group + " \"" + kv.first + "\" already has other geometry; one member has "
           "one geometry",
           group);
    }
    need(batch.run_geometry.empty(), "",
         "a mesh that changes per group takes geometry by group, not per run");
  } else if (m.per == "run") {
    need(batch.run_geometry.size() == N, "E2",
         "a mesh that changes per run needs one geometry per run");
    need(batch.member_geometry.empty(), "", "a mesh that changes per run takes geometry per run");
    for (std::size_t i = 0; i < N; ++i) {
      instance_of[i] = instances_written_ + static_cast<std::int64_t>(i);
      new_geometry.push_back(&batch.run_geometry[i]);
    }
  } else {
    need(batch.run_geometry.empty() && batch.member_geometry.empty(), "",
         "this file's geometry does not change; give no geometry with the runs");
  }
  for (std::size_t k = 0; k < new_geometry.size(); ++k) {
    const Geometry& g = *new_geometry[k];
    const std::string who =
        "geometry " + std::to_string(instances_written_ + static_cast<std::int64_t>(k));
    need(is_float(g.points.dtype), "E4", who + ": coordinates are float32 or float64");
    need(!(m.coordinate_given && m.coordinate_dtype == DType::Float32 &&
           g.points.dtype == DType::Float64),
         "E4", who + ": the first coordinates were float32, so they are stored as float32; give "
                     "float32 points, or declare their precision to convert", "coordinates");
    if (m.kind == "shared") {
      need(g.n_nodes == m.n_nodes && g.axes == m.axes && g.points.count == m.n_nodes * m.axes,
           "E5", who + ": coordinates must be " + std::to_string(m.n_nodes) + " nodes x " +
                     std::to_string(m.axes) + " axes");
      need(g.types.empty() && g.offsets.empty() && g.connectivity.empty() && g.labels.empty(),
           "", who + ": a shared mesh keeps its cells and mesh labels; give coordinates only");
    } else {
      need(g.axes == m.axes && g.points.count == g.n_nodes * g.axes, "E5",
           who + ": coordinates must be n_nodes x " + std::to_string(m.axes) + " axes");
      need(g.n_nodes >= 1, "E5", who + " has no nodes; every geometry needs at least one");
      // Whether a changing mesh has cells is fixed by its first instance.
      need((g.types.empty() ? 0 : 1) == m.has_cells, "",
           who + (m.has_cells == 1 ? " has no cells; this mesh has cells, so every geometry needs at "
                                     "least one"
                                   : " has cells; this mesh's first geometry had none, so no other can"));
      check_cells(g.types, g.offsets, g.connectivity, g.n_nodes, who);
      check_mesh_labels_declared(g);
      for (const auto& ml : m.labels) {
        const auto it = g.labels.find(ml.name);
        const std::string p = mesh_label_path(ml);
        need(it != g.labels.end(), "E2", who + ": mesh label " + ml.name + " missing", p);
        const std::int64_t len =
            ml.where == "node" ? g.n_nodes : static_cast<std::int64_t>(g.types.size());
        need(static_cast<std::int64_t>(it->second.size()) == len, "E5",
             who + ": mesh label " + ml.name + " expects " + std::to_string(len) + " values", p);
        for (const std::int64_t v : it->second) {
          need(ml.dtype == DType::Int64 || (v >= INT32_MIN && v <= INT32_MAX), "E4",
               who + ": a mesh-label code does not fit in int32", p);
          if (!ml.category.empty()) {
            need(v >= 0 && v < static_cast<std::int64_t>(s.tables.at(ml.category).size()), "E9",
                 who + ": mesh label " + ml.name + " has a code outside its table", p);
          }
        }
      }
    }
  }
  std::vector<std::int64_t> inst_nodes(N, m.n_nodes), inst_cells(N, m.n_cells);
  if (m.kind == "changing") {
    for (std::size_t i = 0; i < N; ++i) {
      const std::int64_t k = instance_of[i];
      if (k < instances_written_) {
        inst_nodes[i] = instance_nodes_[static_cast<std::size_t>(k)];
        inst_cells[i] = instance_cells_[static_cast<std::size_t>(k)];
      } else {
        const Geometry& g = *new_geometry[static_cast<std::size_t>(k - instances_written_)];
        inst_nodes[i] = g.n_nodes;
        inst_cells[i] = static_cast<std::int64_t>(g.types.size());
      }
    }
  }
  std::map<std::string, std::vector<unsigned char>> field_bytes;
  for (const auto& r : s.results) {
    if (r.where == "scalar") continue;
    std::int64_t expected = 0;
    for (std::size_t i = 0; i < N; ++i) expected += r.where == "node" ? inst_nodes[i] : inst_cells[i];
    const auto it = batch.values.find(r.name);
    if (it == batch.values.end()) {
      const std::vector<double> nan(static_cast<std::size_t>(expected), std::nan(""));
      field_bytes[r.name] =
          convert(Column::of(DType::Float64, nan.data(), expected), r.dtype, r.name);
    } else {
      need(it->second.count == expected, "E5",
           result_path(r) + ": expected " + std::to_string(expected) + " values", result_path(r));
      need(!(r.given_precision && r.dtype == DType::Float32 && it->second.dtype == DType::Float64),
           "E4", result_path(r) + ": its first values were float32, so it is stored as float32; "
                                  "give float32 values, or declare its precision to convert",
           result_path(r));
      field_bytes[r.name] = convert(it->second, r.dtype, result_path(r));
    }
    bitround(&field_bytes[r.name], r.dtype, r.round_bits);
  }
  for (const auto& kv : batch.names) {
    if (s.label(kv.first) != nullptr) continue;
    throw Error("E2", given_text(kv.first, "result", kv.second), kv.first);
  }
  check_table_budget(added, "categories");
  for (const auto& kv : added) {
    if (!kv.second.empty()) check_codes(kv.first);
  }
  // the guard puts back what was resolved
  if (check_only) return new_ids ? static_cast<std::int64_t>(next_id_) : batch.ids.front();
  need_file();
  need_room(batch);
  // --- write -----------------------------------------------------------------
  if (!datasets_ready_) {
    restore.active = false;
    ensure_datasets(nullptr);
  } else if (cells_unsettled) {
    restore.active = false;
    if (m.has_cells == 1) add_cell_datasets();
  }
  for (const auto& kv : added) grow_table(kv.first, kv.second);
  std::vector<std::int64_t> ids = batch.ids;
  if (new_ids) {
    ids.resize(N);
    for (std::size_t i = 0; i < N; ++i) ids[i] = static_cast<std::int64_t>(next_id_ + i);
  }
  halfway_ = true;   // until every column holds the batch
  append_rows("/row", reinterpret_cast<const unsigned char*>(ids.data()), n, DType::Int64);
  for (const auto& p : s.parameters) append_rows(root(p.name), root_bytes[p.name].data(), n, p.dtype);
  for (const auto& a : s.arrays) append_rows(root(a.name), root_bytes[a.name].data(), n, a.dtype);
  // Codes in the label's own dtype: a file another writer made may hold int64 (§10.1).
  auto append_codes = [&](const std::string& path, const std::vector<std::int64_t>& codes_in,
                          DType dtype) {
    const auto rows = static_cast<std::int64_t>(codes_in.size());
    if (dtype == DType::Int64) {
      append_rows(path, reinterpret_cast<const unsigned char*>(codes_in.data()), rows, dtype);
      return;
    }
    std::vector<std::int32_t> v(codes_in.begin(), codes_in.end());
    append_rows(path, reinterpret_cast<const unsigned char*>(v.data()), rows, DType::Int32);
  };
  for (const auto& l : s.labels) append_codes(root(l.name), codes[l.name], l.dtype);
  for (const auto& r : s.results) {
    if (r.where == "scalar") append_rows(root(r.name), root_bytes[r.name].data(), n, r.dtype);
  }
  for (const Geometry* gp : new_geometry) {
    const Geometry& g = *gp;
    const std::vector<unsigned char> b = convert(g.points, m.coordinate_dtype, "coordinates");
    if (m.kind == "shared") {
      append_rows("/mesh/coordinates", b.data(), 1, m.coordinate_dtype);
    } else {
      const std::int64_t base =
          m.has_cells == 1 ? pending_.at("/mesh/cell_connectivity")->total() : 0;
      std::vector<std::int64_t> offs;
      if (!g.offsets.empty()) offs.assign(g.offsets.begin() + 1, g.offsets.end());
      for (auto& o : offs) o += base;
      append_rows("/mesh/coordinates", b.data(), g.n_nodes, m.coordinate_dtype);
      for (const auto& ml : m.labels) append_codes(label_dataset(ml), g.labels.at(ml.name), ml.dtype);
      const std::int64_t total_nodes = pending_.at("/mesh/coordinates")->total();
      append_rows("/mesh/instance_nodes", reinterpret_cast<const unsigned char*>(&total_nodes), 1,
                  DType::Int64);
      if (m.has_cells == 1) {
        append_rows("/mesh/cell_types", g.types.data(), static_cast<std::int64_t>(g.types.size()),
                    DType::UInt8);
        append_rows("/mesh/cell_offsets", reinterpret_cast<const unsigned char*>(offs.data()),
                    static_cast<std::int64_t>(offs.size()), DType::Int64);
        append_rows("/mesh/cell_connectivity",
                    reinterpret_cast<const unsigned char*>(g.connectivity.data()),
                    static_cast<std::int64_t>(g.connectivity.size()), DType::Int64);
        const std::int64_t total_cells = pending_.at("/mesh/cell_types")->total();
        append_rows("/mesh/instance_cells", reinterpret_cast<const unsigned char*>(&total_cells), 1,
                    DType::Int64);
      }
      instance_nodes_.push_back(g.n_nodes);
      instance_cells_.push_back(static_cast<std::int64_t>(g.types.size()));
    }
    if (!group.empty()) instance_print_[instances_written_] = geometry_print(g);
    ++instances_written_;
  }
  if (!group.empty()) {
    append_rows("/mesh/row_instance", reinterpret_cast<const unsigned char*>(instance_of.data()), n,
                DType::Int64);
    for (std::size_t i = 0; i < N; ++i) member_instance_.emplace(codes.at(group)[i], instance_of[i]);
  }
  if (m.kind == "changing") {
    std::vector<std::int64_t> ns(N), cs(N);
    for (std::size_t i = 0; i < N; ++i) {
      ns[i] = node_values_;
      cs[i] = cell_values_;
      node_values_ += inst_nodes[i];
      cell_values_ += inst_cells[i];
    }
    append_rows("/mesh/row_node_start", reinterpret_cast<const unsigned char*>(ns.data()), n,
                DType::Int64);
    if (m.has_cells == 1) {
      append_rows("/mesh/row_cell_start", reinterpret_cast<const unsigned char*>(cs.data()), n,
                  DType::Int64);
    }
  }
  for (const auto& r : s.results) {
    if (r.where == "scalar") continue;
    const std::int64_t rows =
        m.kind == "shared"
            ? n
            : static_cast<std::int64_t>(field_bytes[r.name].size() / dtype_size(r.dtype));
    append_rows(field_path(r), field_bytes[r.name].data(), rows, r.dtype);
  }
  const std::int64_t first = ids.front();
  for (const std::int64_t id : ids) next_id_ = next_after(next_id_, id);
  schema_.rows += n;
  schema_.mesh.n_instances = instances_written_;
  halfway_ = false;
  return first;
}

bool Writer::has_member(const std::string& name) const {
  const std::string group = schema_.mesh.per_group();
  if (group.empty()) return false;
  const Label* l = schema_.label(group);
  if (l == nullptr) return false;
  const auto t = schema_.tables.find(l->category);
  if (t == schema_.tables.end()) return false;
  for (std::size_t k = 0; k < t->second.size(); ++k) {
    if (t->second[k] == name) return member_instance_.count(static_cast<std::int64_t>(k)) == 1;
  }
  return false;
}

std::string Writer::geometry_print(const Geometry& g) const {
  // What is stored: the points at the coordinates' dtype, then the cells
  // and the mesh labels (by name, at full width, so values out of a label's
  // range never collide with stored ones).
  check_mesh_labels_declared(g);
  const Mesh& m = schema_.mesh;
  Sha256 h;
  const std::vector<unsigned char> points = convert(g.points, m.coordinate_dtype, "coordinates");
  // The shape too: the same values as 3 x 2 and as 2 x 3 points are not one geometry.
  const std::int64_t sizes[5] = {g.n_nodes, g.axes, static_cast<std::int64_t>(points.size()),
                                 static_cast<std::int64_t>(g.types.size()),
                                 static_cast<std::int64_t>(g.connectivity.size())};
  h.update(sizes, sizeof sizes);
  h.update(points.data(), points.size());
  h.update(g.types.data(), g.types.size());
  h.update(g.offsets.data(), g.offsets.size() * 8);
  h.update(g.connectivity.data(), g.connectivity.size() * 8);
  for (const auto& ml : m.labels) {
    const auto it = g.labels.find(ml.name);
    if (it == g.labels.end()) continue;
    h.update(ml.name.data(), ml.name.size() + 1);
    h.update(it->second.data(), it->second.size() * 8);
  }
  return h.hex();
}

std::string Writer::instance_print(std::int64_t instance) {
  const auto it = instance_print_.find(instance);
  if (it != instance_print_.end()) return it->second;
  // An instance written before this session: read back what is stored.
  flush();
  const Mesh& m = schema_.mesh;
  File& f = *file_;
  const std::size_t item = dtype_size(m.coordinate_dtype);
  Geometry g;
  g.axes = m.axes;
  g.points.dtype = m.coordinate_dtype;
  if (m.kind == "shared") {
    g.n_nodes = m.n_nodes;
    g.points.count = m.n_nodes * m.axes;
    g.points.bytes.resize(static_cast<std::size_t>(g.points.count) * item);
    f.read("/mesh/coordinates", m.coordinate_dtype, {Selection::range(instance, instance + 1)},
           g.points.bytes.data(), g.points.bytes.size());
  } else {
    std::int64_t n0 = 0, c0 = 0;
    for (std::int64_t k = 0; k < instance; ++k) {
      n0 += instance_nodes_[static_cast<std::size_t>(k)];
      c0 += instance_cells_[static_cast<std::size_t>(k)];
    }
    const std::int64_t nn = instance_nodes_[static_cast<std::size_t>(instance)];
    const std::int64_t nc = instance_cells_[static_cast<std::size_t>(instance)];
    g.n_nodes = nn;
    g.points.count = nn * m.axes;
    g.points.bytes.resize(static_cast<std::size_t>(g.points.count) * item);
    f.read("/mesh/coordinates", m.coordinate_dtype, {Selection::range(n0, n0 + nn)},
           g.points.bytes.data(), g.points.bytes.size());
    if (m.has_cells == 1 && nc > 0) {
      g.types.resize(static_cast<std::size_t>(nc));
      f.read("/mesh/cell_types", DType::UInt8, {Selection::range(c0, c0 + nc)}, g.types.data(),
             g.types.size());
      g.offsets.resize(static_cast<std::size_t>(nc + 1));
      f.read("/mesh/cell_offsets", DType::Int64, {Selection::range(c0, c0 + nc + 1)},
             g.offsets.data(), g.offsets.size() * 8);
      const std::int64_t base = g.offsets.front();
      const DsetInfo conn = f.dataset_info("/mesh/cell_connectivity", false);
      need(base >= 0 && g.offsets.back() >= base && conn.shape.size() == 1 &&
               static_cast<hsize_t>(g.offsets.back()) <= conn.shape[0],
           "E10", "mesh/cell_offsets runs past the connectivity");
      for (auto& o : g.offsets) o -= base;
      g.connectivity.resize(static_cast<std::size_t>(g.offsets.back()));
      if (!g.connectivity.empty()) {
        f.read("/mesh/cell_connectivity", DType::Int64,
               {Selection::range(base, base + g.offsets.back())}, g.connectivity.data(),
               g.connectivity.size() * 8);
      }
    }
    for (const auto& ml : m.labels) {
      const bool node = ml.where == "node";
      const std::int64_t a = node ? n0 : c0, n = node ? nn : nc;
      std::vector<std::int64_t> v(static_cast<std::size_t>(n));
      if (n > 0) {
        f.read(label_dataset(ml), DType::Int64, {Selection::range(a, a + n)}, v.data(),
               v.size() * 8);
      }
      g.labels[ml.name] = v;
    }
  }
  return instance_print_[instance] = geometry_print(g);
}

void Writer::keep_identity(const std::string& file_id, const std::string& created) {
  need_open();
  file_->replace_attr("/", "file_id", AttrValue::text(file_id));
  file_->replace_attr("/", "created", AttrValue::text(created));
  schema_.file_id = file_id;
  schema_.created = created;
}

void Writer::keep_unfinished() {
  need_open();
  file_->write_attr("/", kUnfinished, AttrValue::text(kNotClosed));
}

void Writer::add_model(const std::string& id, const std::string& type,
                       const std::vector<std::string>& inputs, const Dict& numbers,
                       const std::string& repr) {
  writing([&] { store_model(id, type, inputs, numbers, repr); return 0; });
}

void Writer::store_model(const std::string& id, const std::string& type,
                         const std::vector<std::string>& inputs, const Dict& numbers,
                         const std::string& repr) {
  need_open();
  need(model_, "E16", "models belong to model files (gamut.create_model)");
  const std::string problem = name_problem(id);
  need(problem.empty(), "E8", "the model id \"" + id + "\"" + problem);
  for (const auto& m : schema_.models) {
    need(m.id != id, "E8", "a model called \"" + id + "\" already exists");
  }
  need(!type.empty(), "E17", id + ": a model names its type");
  need(!inputs.empty(), "E17", id + ": a model lists the inputs it reads");
  std::set<std::string> seen;
  for (const auto& in : inputs) {
    need(seen.insert(in).second, "E17", id + ": the input " + in + " is listed twice");
    need(in == "coordinates" ? !schema_.mesh.kind.empty()
                             : (schema_.parameter(in) != nullptr || schema_.array(in) != nullptr ||
                                schema_.label(in) != nullptr),
         "E17", id + ": the input \"" + in + "\" is not a parameter, an array, a label or coordinates");
  }
  NearestLayout nm;
  if (type == "nearest") {
    nm = nearest_from(numbers);
    check_nearest_inputs(nm, inputs, schema_, id);
  }
  need(valid_utf8(type) && type.find('\0') == std::string::npos, "E3",
       id + ": the type is not valid UTF-8");
  need(valid_utf8(repr) && repr.find('\0') == std::string::npos, "E3",
       id + ": repr is not valid UTF-8");
  // Everything is checked before the model's group exists (a refused call
  // adds nothing); a failure while writing removes the group again.
  check_dict(numbers, true, 0, id);
  const std::string group = "/models/" + id;
  halfway_ = true;
  try {
    file_->make_group(group);
    file_->write_attr(group, "type", AttrValue::text(type));
    std::string joined;
    for (const auto& in : inputs) joined += (joined.empty() ? "" : " ") + in;
    file_->write_attr(group, "inputs", AttrValue::text(joined));
    if (!repr.empty()) file_->write_attr(group, "repr", AttrValue::text(repr));
    write_dict_group(*file_, group, numbers, true);
  } catch (...) {
    if (!file_->failed()) {
      if (file_->exists(group)) file_->remove_link(group);
      halfway_ = false;
    }
    throw;
  }
  Model m;
  m.id = id;
  m.type = type;
  m.inputs = inputs;
  m.repr = repr;
  schema_.models.push_back(m);
  if (type == "nearest") nearest_[id] = std::move(nm);
  halfway_ = false;
}

// Takes the chunks that are not full out of the file.  All of them go before one of them moves or is
// written as it stays, so that they are always behind the rest and leave no holes.
void Writer::take_back_unfilled() {
  for (auto& kv : pending_) {
    Pending& p = *kv.second;
    if (p.shown == 0) continue;
    std::vector<hsize_t> shape = {static_cast<hsize_t>(p.on_disk)};
    shape.insert(shape.end(), p.trailing.begin(), p.trailing.end());
    file_->set_extent(p.path, shape);
    p.shown = 0;
  }
}

void Writer::write_pending() {
  if (closed_ || !file_) return;
  File& f = *file_;
  halfway_ = true;
  if (closing_ || std::any_of(pending_.begin(), pending_.end(), [](const auto& kv) {
        return kv.second->shown > 0 && kv.second->room_for(kv.second->buffered) != kv.second->room;
      })) {
    take_back_unfilled();
  }
  for (auto& kv : pending_) {
    Pending& p = *kv.second;
    if (p.buffered == 0 || (p.shown == p.buffered && !closing_)) continue;
    std::vector<hsize_t> shape = {static_cast<hsize_t>(p.total())};
    std::vector<hsize_t> start = {static_cast<hsize_t>(p.on_disk)};
    std::vector<hsize_t> count = {static_cast<hsize_t>(p.buffered)};
    for (const hsize_t t : p.trailing) {
      shape.push_back(t);
      start.push_back(0);
      count.push_back(t);
    }
    // Compressing a chunk again for every run until it is full would take most of the time of a small
    // run, so it waits until then, or until the file is closed.
    if (created_ && unfinished_ && !closing_ && p.chunk_rows > 1 && p.on_disk % static_cast<std::int64_t>(p.chunk_rows) == 0 &&
        f.write_unfilled(p.path, p.dtype, start[0], count[0], static_cast<hsize_t>(p.room_for(p.buffered)), p.buffer.data())) {
      p.shown = p.buffered;
      p.room = p.room_for(p.buffered);
      continue;
    }
    f.set_extent(p.path, shape);
    f.write(p.path, p.dtype, start, count, p.buffer.data());
    p.on_disk += p.buffered;
    p.buffered = p.shown = 0;
    p.buffer.clear();
  }
  // Scales whose lengths follow the data (spec section 9.4).
  const Mesh& m = schema_.mesh;
  if (datasets_ready_ && m.kind == "shared" && !m.per_group().empty()) {
    f.set_scale_length("/mesh/instance", static_cast<hsize_t>(instances_written_));
  }
  if (datasets_ready_ && m.kind == "changing") {
    auto len = [&](const std::string& p) {
      const DsetInfo i = f.dataset_info(p, false);
      return i.shape.empty() ? hsize_t(0) : i.shape[0];
    };
    f.set_scale_length("/mesh/instance_plus_one", len("/mesh/instance_nodes"));
    f.set_scale_length("/mesh/node", len("/mesh/coordinates"));
    f.set_scale_length("/mesh/node_value", static_cast<hsize_t>(node_values_));
    if (m.has_cells == 1) {
      f.set_scale_length("/mesh/cell", len("/mesh/cell_types"));
      f.set_scale_length("/mesh/cell_plus_one", len("/mesh/cell_offsets"));
      f.set_scale_length("/mesh/index", len("/mesh/cell_connectivity"));
      f.set_scale_length("/mesh/cell_value", static_cast<hsize_t>(cell_values_));
    }
  }
  f.flush();
  halfway_ = false;
}

void Writer::write_cf_coordinates() {
  const std::string joined = schema_.cf_coordinates();
  // The attribute is a convenience for netCDF tools (spec section 10.1), so a
  // table with more names than one attribute holds goes without it.
  if (joined.empty() || joined.size() > max_text_attribute_bytes("coordinates")) return;
  for (const auto& r : schema_.results) {
    if (r.where == "scalar") file_->replace_attr(root(r.name), "coordinates", AttrValue::text(joined));
  }
}

void Writer::abandon(bool remove) {
  if (closed_) return;
  if (forked()) {
    forget_files();
    return;
  }
  closed_ = true;
  pending_.clear();
  if (remove && created_ && file_) (void)file_->discard(path_);
  file_.reset();
  session_.reset();   // the copy goes and the file stays as it was
}

void Writer::publish() {
  std::string note;
  try {
    note = session_->publish(added_);
  } catch (const Error& e) {
    if (session_->ended()) {   // another program changed the file: closing again cannot help
      session_.reset();
      closed_ = true;
      failure_ = e.what();
    }
    throw;
  }
  session_.reset();
  closed_ = true;
  if (!note.empty()) throw Error("", note);
}

void Writer::finish() {
  if (finished_) {   // a rename that failed before: tried again
    publish();
    return;
  }
  need_file();
  // Checked before anything is written, so a refused close can be fixed
  // (add the model, set the mesh) and tried again.
  if (!datasets_ready_) {
    check_relations();
    Schema trial = schema_;
    check_preconditions(trial, nullptr);
  }
  if (model_) {
    need(!schema_.models.empty(), "E16", "a model file holds at least one model; add one with "
                                         "add_model before closing");
    auto has = [&](const std::string& id) {
      for (const auto& m : schema_.models) {
        if (m.id == id) return true;
      }
      return false;
    };
    for (const auto& r : schema_.results) {
      need(has(r.model), "E17", result_path(r) + ": names the model \"" + r.model +
                                    "\", which was never added");
    }
    if (!schema_.mesh.coordinate_model.empty()) {
      need(has(schema_.mesh.coordinate_model), "E17", "coordinates: name a model that was added");
    }
    // A nearest model's output holds, for each point, what one row of the
    // result or coordinates it serves holds (spec section 7.5).
    const Mesh& mesh = schema_.mesh;
    for (const auto& r : schema_.results) {
      const auto it = nearest_.find(r.model);
      if (it == nearest_.end()) continue;
      const std::int64_t per_row = r.where == "scalar" ? 1 : r.where == "node" ? mesh.n_nodes : mesh.n_cells;
      const Relation& rel = r.relation;
      const std::string problem = nearest_request_problem(
          it->second, r.output, request_kind(rel.statistic, rel.q.has_value(), rel.with_respect_to), per_row);
      need(problem.empty(), "E17", result_path(r) + ": the nearest model " + r.model + " serves it, and " + problem);
    }
    if (const auto it = nearest_.find(mesh.coordinate_model); it != nearest_.end()) {
      const std::string problem =
          nearest_request_problem(it->second, mesh.coordinate_output, "values", mesh.n_nodes * mesh.axes);
      need(problem.empty(), "E17", "coordinates: the nearest model " + mesh.coordinate_model +
                                       " computes them, and " + problem);
    }
  }
  ensure_datasets(nullptr);
  closing_ = true;
  flush();
  halfway_ = true;
  write_cf_coordinates();
  if (unfinished_) file_->remove_attr("/", kUnfinished);
  if (session_ == nullptr) file_->whole();
  file_->flush();
  file_->close();
  file_.reset();
  halfway_ = false;
  if (session_) {
    finished_ = true;
    publish();
  }
  closed_ = true;
}

}  // namespace internal
}  // namespace gamut_core
