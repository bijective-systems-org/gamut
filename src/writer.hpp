// Writing data files (spec sections 3 to 5, 10, 11): create, declare,
// then add runs, which go to disk in whole chunks as they arrive.
#ifndef GAMUT_CORE_WRITER_HPP
#define GAMUT_CORE_WRITER_HPP

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "h5.hpp"
#include "nearest.hpp"
#include "schema.hpp"
#include "session.hpp"
#include "types.hpp"
#include "value.hpp"

namespace gamut_core {
namespace internal {

// The most bytes a root text attribute named `name` (a title, a portion
// marking) holds: what any text attribute does.
inline std::size_t max_root_text_bytes(const std::string& name) {
  return max_text_attribute_bytes(name);
}

// A typed column of values: `count` elements of `dtype`, packed.
struct Column {
  DType dtype = DType::Float64;
  std::vector<unsigned char> bytes;
  std::int64_t count = 0;

  template <class T>
  static Column of(DType t, const T* values, std::int64_t n) {
    Column c;
    c.dtype = t;
    c.count = n;
    const auto* p = reinterpret_cast<const unsigned char*>(values);
    c.bytes.assign(p, p + static_cast<std::size_t>(n) * sizeof(T));
    return c;
  }
};

// `c` as `target`, by the writer's rule: floats among floats, integers among
// integers (range-checked), integers to floats only when exact (E4); never
// floats to integers.
std::vector<unsigned char> converted(const Column& c, DType target, const std::string& what);
// Refuses a missing value (NaN, E5) among a parameter's stored values, or an
// array's when `length` is not 0, naming the first run that has one.
void need_present(const std::vector<unsigned char>& bytes, DType dtype, const std::string& name,
                  std::int64_t length);

// Refuses a note that a file cannot hold.
void need_note(const std::string& key, const AttrValue& value);

// Only an append or a fresh prediction uses the declaration as an
// instruction. Copying existing values always leaves it as metadata.
void use_declared_rounding(Result& r);

// One geometry: node positions, and for a changing mesh its cells and
// mesh labels.
struct Geometry {
  Column points;                  // n_nodes x axes
  std::int64_t n_nodes = 0;
  int axes = 0;
  std::vector<std::uint8_t> types;
  std::vector<std::int64_t> offsets;     // n_cells + 1
  std::vector<std::int64_t> connectivity;
  std::map<std::string, std::vector<std::int64_t>> labels;   // by path
};

// Runs staged for one commit: all or nothing.
struct Batch {
  std::int64_t runs = 0;
  std::map<std::string, Column> values;                  // by name or path
  std::map<std::string, std::vector<std::string>> names;  // labels by name
  std::vector<Geometry> run_geometry;                     // per = run
  std::map<std::string, Geometry> member_geometry;        // per = group
  // Row ids to keep instead of assigning new ones: copies only (extract,
  // write_copy), from a file that has passed validation.
  std::vector<std::int64_t> ids;
};

class Writer {
 public:
  // A new data file.  `mesh_kind` is "", "shared" or "changing"; `per` is
  // "fixed", "run" or "group:<label>".
  static std::unique_ptr<Writer> create(const std::string& path,
                                        const std::string& writer_name,
                                        const std::string& mesh_kind,
                                        const std::string& per);
  // An existing data file, to add runs: they are written to a copy that
  // replaces the file on close (spec section 11.5).  A file evaluated from
  // a model file (a nonempty evaluated_from) holds that model's answers,
  // and is refused: rows join it only from a file evaluated from the same
  // model file, through append_files.
  static std::unique_ptr<Writer> open_append(const std::string& path);
  // open_append for rows evaluated from the model file `evaluated_from`
  // (empty: rows of no model file).  The file must name the same one, which
  // is checked under the lock, before the copy is made.
  static std::unique_ptr<Writer> open_append(const std::string& path,
                                             const std::string& evaluated_from,
                                             const std::vector<std::string>& sources = {});
  // A new model file (spec section 7): no runs; inputs with bounds; results
  // served by models.  `mesh_kind` is "" or "shared", `per` "fixed" or "run".
  static std::unique_ptr<Writer> create_model(const std::string& path,
                                              const std::string& writer_name,
                                              const std::string& mesh_kind,
                                              const std::string& per);

  ~Writer();

  const Schema& schema() const { return schema_; }
  std::vector<std::int64_t> row_ids() const;

  void set_attribute(const std::string& name, const std::string& value);
  void declare_parameter(const Parameter& p);
  void declare_array(const Array& a);
  // New labels use int32. A lossless restoration may need int64 (§10.1).
  void declare_label(const std::string& name, const std::string& role,
                     const std::vector<std::string>& categories, DType dtype = DType::Int32);
  void declare_result(const Result& r);
  // Codes are stored at `m.dtype`, int32 or int64 (E4). A new MeshLabel is
  // int32; a copy or a lossless restoration keeps its source's width (§11.1).
  void declare_mesh_label(const MeshLabel& m,
                          const std::vector<std::string>& categories);
  // The coordinates' units, precision and axis count (1 to 3), before
  // set_mesh or the first run.
  void declare_coordinates(const std::string& units, DType dtype, int axes,
                           const std::string& model = "", const std::string& output = "");
  // A model of a model file: its type, the inputs it reads, its numbers.
  void add_model(const std::string& id, const std::string& type,
                 const std::vector<std::string>& inputs, const Dict& numbers,
                 const std::string& repr);
  void set_constant(const Constant& c);
  void set_generalisation_group(const std::string& label);
  void set_compression(const FilterPipeline& filters) { filters_ = filters; }
  // A free-form public attribute under /notes (spec section 8).
  void set_note(const std::string& key, const AttrValue& value);
  // A producer's own record under /private, bytes no reader interprets.
  void set_private(const std::string& name, const std::vector<unsigned char>& bytes);

  // A shared mesh: its cells, its fixed mesh labels and, when per is
  // fixed, its coordinates.  When the coordinates change, `points` is
  // empty and `n_nodes` says how many nodes each geometry has.
  void set_mesh(const Geometry& g);

  // Commits a batch; returns the id of its first run.  With `check_only`,
  // makes every check and writes nothing (a copy checks all its batches
  // before the first is written).
  std::int64_t add_runs(const Batch& batch, bool check_only = false);
  // For runs that a caller adds to an existing file: refuses a whole number that the type in the file would
  // change, and tells once of what a new study would have refused and programs of Gamut 3.0 may give.
  void need_as_given(const Batch& batch) const;
  void tell_of(const Batch& batch);

  // Whether the group member `name` already has its geometry here.
  bool has_member(const std::string& name) const;
  // A rewrite of one file keeps its identity: file_id and created.
  void keep_identity(const std::string& file_id, const std::string& created);
  void keep_unfinished();

  // Writes every staged partial chunk.  Reading through the same handle
  // flushes first.  When appending, the runs reach the file on close.
  //
  // When a call finds that HDF5 could not write the file out (a full disk is
  // the usual reason), or stops with only part of what it adds written, the
  // file cannot be finished: the writer releases it, removes the new file or
  // the copy an append was writing, and the error says which.  Every later
  // call but abandon repeats that error.
  void flush();
  // Puts the runs of a new file on the disk, so that a program that is stopped leaves those
  // it had.  Where that takes long, as with a thousand results, runs that follow each other
  // at once share it: it takes a tenth of the time at most.
  void keep();
  void close();
  // A fingerprint of a geometry as it would be stored: points at the
  // coordinates' dtype, cells, mesh labels.
  std::string geometry_print(const Geometry& g) const;
  // Releases the file without finishing it; with `remove`, deletes a file
  // this writer created.  An append leaves the file as it was.  For giving
  // up after an error.
  void abandon(bool remove);

 private:
  Writer() = default;
  struct Pending;
  static std::unique_ptr<Pending> make_pending(const std::string& path, DType t,
                                               const std::vector<hsize_t>& trailing,
                                               hsize_t chunk_rows,
                                               std::int64_t on_disk);

  void need_open() const;
  // Whether this is a copy a fork made of a writer another process has.
  bool forked() const { return process_id() != process_; }
  void need_own_process() const;
  // In a forked child: lets go of everything without touching a file.
  void forget_files();
  void add_cell_datasets();
  void create_end_to_end(const std::string& path, DType t, const std::vector<hsize_t>& trailing,
                         const std::string& scale, const std::vector<std::string>& more = {});
  std::int64_t commit(const Batch& batch, bool check_only);
  void store_mesh(const Geometry& g);
  void store_model(const std::string& id, const std::string& type,
                   const std::vector<std::string>& inputs, const Dict& numbers,
                   const std::string& repr);
  void store_constant(const Constant& c);
  void store_private(const std::string& name, const std::vector<unsigned char>& bytes);
  void write_pending();
  void take_back_unfilled();
  void finish();
  void publish();   // an append's copy replaces the file, and the writer is closed
  // Runs a step that writes to the disk, and gives the file up if HDF5
  // could not write it out meanwhile, or if the step stopped halfway.
  template <class Step>
  std::int64_t writing(Step step);
  [[noreturn]] void give_up();
  void need_room(const Batch& batch) const;
  void need_file();
  bool moved_ = false;     // need_file found the file elsewhere, and said so
  std::set<std::string> told_;   // by tell_of
  void need_no_runs(const std::string& what) const;
  void check_new_root_name(const std::string& name) const;
  void ensure_datasets(const Batch* first);
  // What must hold before the first rows create datasets, checked on `s`
  // (where it fixes whether a changing mesh has cells); writes nothing.
  static void check_preconditions(Schema& s, const Batch* first);
  static void resolve_autos(Schema& s, const Batch* first);
  void check_mesh_labels_declared(const Geometry& g) const;   // E2 for a label nobody declared
  void check_mesh_labels_fixed(const Geometry& g, std::int64_t n_nodes,
                               std::int64_t n_cells) const;
  void create_root_dataset(const std::string& path, DType dtype,
                           const std::vector<hsize_t>& trailing,
                           const std::vector<std::string>& trailing_scales);
  void append_rows(const std::string& path, const unsigned char* data,
                   std::int64_t rows, DType mem);
  void grow_table(const std::string& table,
                  const std::vector<std::string>& added);
  // A name's code in `table`, or a new code for it, kept in `added` (and
  // `added_codes`) until the batch is written.
  std::int64_t code_of(const std::string& table, const std::string& name,
                       std::vector<std::string>* added,
                       std::unordered_map<std::string, std::int64_t>* added_codes) const;
  // A table's codes by name, extended as the table grows, so that finding a
  // name does not scan the table.
  const std::unordered_map<std::string, std::int64_t>& table_codes(const std::string& table) const;
  // The category tables are read when a file opens, under one budget (spec
  // section 9.6): E26 when they would pass it with `more`, names not yet
  // written, so that no file is written that cannot be opened.
  void check_table_budget(const std::map<std::string, std::vector<std::string>>& more,
                          const std::string& path) const;
  // Before a table of a file being appended to grows: a code past its end
  // names nothing, and would be given the name that the new runs add there.
  void check_codes(const std::string& table);
  void write_mesh_labels_fixed(const Geometry& g);
  void check_relations() const;
  void write_cf_coordinates();

  const long long process_ = process_id();
  std::unique_ptr<File> file_;
  std::string path_;
  std::unique_ptr<AppendSession> session_;   // appending: the copy written
  bool unfinished_ = false;   // the file says so (spec section 11.6)
  bool closing_ = false;      // finish() writes what is left as it stays
  bool added_ = false;   // appending: whether anything was, so that the copy is worth keeping
  bool finished_ = false;                    // appending: the copy is complete
  Schema schema_;
  FilterPipeline filters_ = default_pipeline();
  bool closed_ = false;
  bool halfway_ = false;                     // what a step writes is in the file in part
  std::string failure_;                      // set once the file was given up
  bool model_ = false;
  bool created_ = false;
  bool datasets_ready_ = false;
  struct TableCodes {
    std::size_t indexed = 0;
    std::unordered_map<std::string, std::int64_t> codes;
  };
  mutable std::map<std::string, TableCodes> table_codes_;
  std::set<std::string> checked_codes_;   // the tables check_codes has passed
  std::uint64_t next_id_ = 0;           // one past the largest retained row id
  std::int64_t instances_written_ = 0;   // per-group or per-run geometries on disk
  std::int64_t node_values_ = 0;         // changing mesh: entries in node fields
  std::int64_t cell_values_ = 0;
  std::vector<std::int64_t> instance_nodes_, instance_cells_;   // changing
  std::map<std::int64_t, std::int64_t> member_instance_;   // per group: code -> instance
  // Per group: a fingerprint of each instance's stored geometry, so a
  // member given its geometry again is checked without keeping it.
  std::map<std::int64_t, std::string> instance_print_;
  std::string instance_print(std::int64_t instance);
  std::map<std::string, std::unique_ptr<Pending>> pending_;
  // A model file's nearest models, by id: what their outputs hold is
  // checked on close against the results and coordinates they serve.
  std::map<std::string, NearestLayout> nearest_;
};

// A random version 4 UUID, lower case.
std::string new_uuid();
// The current time as ISO 8601 UTC, to the second.
std::string utc_now();

}  // namespace internal
}  // namespace gamut_core

#endif  // GAMUT_CORE_WRITER_HPP
