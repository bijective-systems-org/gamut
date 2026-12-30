/* The C interface of the Gamut core: the one surface every binding
 * (Python, MATLAB, Julia) and C or C++ caller uses.  Opaque handles,
 * caller-allocated buffers, UTF-8 strings, and an error record on every
 * failure.  No C++ type and no HDF5 identifier crosses it.
 *
 * The calls of this header read and write gamut/1 files and refuse a
 * gamut/2 file; gamut/exchange.h, in the same library, reads and writes
 * gamut/2.  gamut_exchange_identify tells which a file is.
 *
 * Within a major version of the library the layout of every struct here
 * (gamut_error, gamut_sel) and the value of every enumerator are fixed.
 * What later versions add comes as new types and new functions; no struct
 * grows.  A handle belongs to the caller from the call that returns it to
 * the call that frees it.
 *
 * Every function returning int returns 0 on success and nonzero on
 * failure, except gamut_units_valid, a test that returns 1 when its units
 * parse and 0 otherwise.  On failure a function that takes err fills *err
 * if err is not NULL.
 *
 * The library keeps no pointer the caller passed after a call returns, with
 * two exceptions.  gamut_set_marking_notice keeps fn and context for later
 * calls, and an evaluation uses its model file until gamut_evaluation_free.
 *
 * Any function may be called from any thread.  Calls that reach a file
 * take turns, one at a time across the process, so threads reading
 * different files do not run in parallel; gamut_set_threads is what reads
 * one large field faster.  A batch, and a geometry, is several calls on one
 * handle: threads that add runs to one file take turns from
 * gamut_batch_begin (or gamut_geometry_begin) to the commit.
 */
#ifndef GAMUT_H
#define GAMUT_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#  if defined(GAMUT_BUILDING)
#    define GAMUT_API __declspec(dllexport)
#  else
#    define GAMUT_API __declspec(dllimport)
#  endif
#else
#  define GAMUT_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* An error: the rule of spec section 16 when one applies ("E7"), a
 * concept path ("node_fields/p") when one applies, and a message. */
typedef struct {
  char rule[8];
  char path[512];
  char message[2048];
} gamut_error;

/* Element types; the numbers are fixed.  GAMUT_AS_GIVEN in a declaration
 * means the dtype of the first values written (precision kept as given),
 * except for a parameter, which is float64 unless declared GAMUT_INT64. */
enum {
  GAMUT_AS_GIVEN = 0,
  GAMUT_UINT8 = 1,
  GAMUT_INT8 = 2,
  GAMUT_INT32 = 3,
  GAMUT_INT64 = 4,
  GAMUT_FLOAT32 = 5,
  GAMUT_FLOAT64 = 6
};

/* A selection along one axis. */
enum { GAMUT_SEL_ALL = 0, GAMUT_SEL_RANGE = 1, GAMUT_SEL_INDEX = 2 };
typedef struct {
  int kind;
  int64_t start, stop;     /* GAMUT_SEL_RANGE: [start, stop) */
  const int64_t* index;    /* GAMUT_SEL_INDEX: strictly increasing */
  int64_t count;
} gamut_sel;

/* The library's version ("3.1.0") and the format the calls of this
 * header write ("gamut/1"); gamut_exchange_format gives gamut/2's.  Static
 * strings; never freed.  The version's first number is the major version
 * the library file is named for (libgamut3, gamut3.dll); a caller that
 * loads the library by path checks it before any other call. */
GAMUT_API const char* gamut_version(void);
GAMUT_API const char* gamut_format(void);
/* 1 when `units` parses by the grammar of spec section 13, else 0. */
GAMUT_API int gamut_units_valid(const char* units);

/* Opaque handles. */
typedef struct gamut_file gamut_file;        /* a file open to write or to read */
typedef struct gamut_strings gamut_strings;  /* a list of UTF-8 strings */

/* --- Writing a data file ------------------------------------------------
 * The output path must not exist; creation never replaces an existing file.
 * mesh_kind: NULL or "" (no mesh), "shared", "changing".
 * per: "fixed", "run" or "group:<label>" (NULL or "" without a mesh). */
GAMUT_API int gamut_create(const char* path, const char* writer, const char* mesh_kind,
                       const char* per, gamut_file** out, gamut_error* err);
/* An existing data file, to add rows.  The rows go to a copy beside it that
 * replaces it on gamut_close, so a process stopped partway leaves the file
 * as it was (spec section 11.5); a file another process is appending to is
 * refused. For a file with nonempty evaluated_from use gamut_append
 * with rows from a file naming the same model. */
GAMUT_API int gamut_open_append(const char* path, gamut_file** out, gamut_error* err);

/* A new model file (spec section 7).  mesh_kind: NULL or "" or "shared";
 * per: "fixed" or "run". */
GAMUT_API int gamut_create_model(const char* path, const char* writer, const char* mesh_kind,
                             const char* per, gamut_file** out, gamut_error* err);

/* title, license, references, source or portion_marking; trained_on in a
 * model file. */
GAMUT_API int gamut_set_attribute(gamut_file* f, const char* name, const char* value,
                              gamut_error* err);
GAMUT_API int gamut_declare_parameter(gamut_file* f, const char* name, const char* role,
                                  const char* units, int dtype, int has_bounds,
                                  double lower, double upper, const char* run_group,
                                  gamut_error* err);
/* An array (spec section 3.9): `length` values per row, at least 1.  role:
 * "design" or "condition" (NULL or "" is "design"); dtype GAMUT_FLOAT64
 * (or GAMUT_AS_GIVEN) or GAMUT_INT64.  Its values come with the runs, rows x
 * length in C order (gamut_batch_values); it is read by name, with sites
 * selecting its values. */
GAMUT_API int gamut_declare_array(gamut_file* f, const char* name, const char* role,
                                  const char* units, int64_t length, int dtype, int has_bounds,
                                  double lower, double upper, gamut_error* err);
GAMUT_API int gamut_declare_label(gamut_file* f, const char* name, const char* role,
                              const char* const* categories, int64_t n_categories,
                              gamut_error* err);
/* where: "scalar", "node" or "cell".  Empty strings and has_q = 0 mean
 * absent; round_bits < 0 means no rounding.  model and output name what
 * computes the result in a model file (empty in a data file). */
GAMUT_API int gamut_declare_result(gamut_file* f, const char* name, const char* where,
                               const char* units, int dtype, const char* of,
                               const char* statistic, int has_q, double q,
                               const char* method, const char* with_respect_to,
                               const char* axis, const char* vector, int round_bits,
                               const char* model, const char* output, gamut_error* err);
GAMUT_API int gamut_declare_mesh_label(gamut_file* f, const char* name, const char* where,
                                   const char* const* categories, int64_t n_categories,
                                   gamut_error* err);
/* model and output: coordinates computed by a model (a model file whose
 * mesh is per run); empty otherwise. */
GAMUT_API int gamut_declare_coordinates(gamut_file* f, const char* units, int dtype, int axes,
                                    const char* model, const char* output, gamut_error* err);
/* dtype GAMUT_INT64 uses integer_value; GAMUT_FLOAT32 or GAMUT_FLOAT64 float_value. */
GAMUT_API int gamut_set_constant(gamut_file* f, const char* name, const char* units, int dtype,
                             double float_value, int64_t integer_value, gamut_error* err);
GAMUT_API int gamut_set_generalisation_group(gamut_file* f, const char* label, gamut_error* err);
/* gzip_level 0 turns compression off; 1 to 9 with or without shuffle. */
GAMUT_API int gamut_set_compression(gamut_file* f, int gzip_level, int shuffle, gamut_error* err);

/* A geometry is staged, then used by gamut_set_mesh or assigned to batch
 * rows or group members.  Each gamut_geometry_begin starts a new one. */
GAMUT_API int gamut_geometry_begin(gamut_file* f, gamut_error* err);
/* points holds count values, n_nodes x axes in C order; points may be NULL,
 * with count 0, to give only n_nodes and axes (a shared mesh whose
 * coordinates come with the runs). */
GAMUT_API int gamut_geometry_points(gamut_file* f, int dtype, const void* points, int64_t count,
                                int64_t n_nodes, int axes, gamut_error* err);
/* n_cells types, n_offsets offsets (n_cells + 1, or none for no cells) and
 * n_connectivity node numbers, in VTK's convention. */
GAMUT_API int gamut_geometry_cells(gamut_file* f, const uint8_t* types, int64_t n_cells,
                               const int64_t* offsets, int64_t n_offsets,
                               const int64_t* connectivity, int64_t n_connectivity,
                               gamut_error* err);
GAMUT_API int gamut_geometry_label(gamut_file* f, const char* name, const int64_t* values,
                               int64_t n, gamut_error* err);
/* A shared mesh from the staged geometry (cells, fixed labels, and the
 * coordinates when per = fixed). */
GAMUT_API int gamut_set_mesh(gamut_file* f, gamut_error* err);

/* Rows are staged in a batch and committed all or nothing. */
GAMUT_API int gamut_batch_begin(gamut_file* f, int64_t n_rows, gamut_error* err);
/* Parameters, label codes, scalars, and fields (rows x sites, or for a
 * changing mesh every row's values end to end). first_axis is the length of
 * the first axis of the caller's array when it has more than one axis, and 0
 * for a flat array; an array whose first axis is not the batch's rows (a
 * field given sites x rows) is refused. */
GAMUT_API int gamut_batch_values(gamut_file* f, const char* name, int dtype, const void* values,
                             int64_t first_axis, int64_t count, gamut_error* err);
GAMUT_API int gamut_batch_names(gamut_file* f, const char* label, const char* const* names,
                            int64_t count, gamut_error* err);
/* The staged geometry belongs to the next row of the batch (per = run) or
 * to a group member appearing for the first time (per = group). */
GAMUT_API int gamut_batch_geometry_for_row(gamut_file* f, gamut_error* err);
GAMUT_API int gamut_batch_geometry_for_member(gamut_file* f, const char* member, gamut_error* err);
/* On success first_id, if non-NULL, receives the first assigned row id.
 * An empty batch assigns no ids. Ignore first_id in that case.
 * A new file has the runs on the disk afterwards, so that a program that is
 * killed leaves a file with those it had, but for one that is killed in the moment
 * in which the last bytes of a batch are put in place (SPEC.md section 11.6). */
GAMUT_API int gamut_batch_commit(gamut_file* f, int64_t* first_id, gamut_error* err);
GAMUT_API int gamut_flush(gamut_file* f, gamut_error* err);

/* Free-form public notes (spec section 8): text, integers, floats. */
GAMUT_API int gamut_set_note_text(gamut_file* f, const char* key, const char* value, gamut_error* err);
GAMUT_API int gamut_set_note_int(gamut_file* f, const char* key, int64_t value, gamut_error* err);
GAMUT_API int gamut_set_note_float(gamut_file* f, const char* key, double value, gamut_error* err);
/* A producer's own record: bytes no reader interprets. */
GAMUT_API int gamut_set_private(gamut_file* f, const char* name, const void* bytes, int64_t n,
                            gamut_error* err);

/* Closes a file opened by any call and frees the handle; writes what a
 * writer holds.  f may be NULL.  When a writer's close is refused (a model
 * file without a model, a shared mesh never set) the handle stays open:
 * fix what the error names and close again, or gamut_abandon.  When the
 * file cannot be written out (no space left on the device), adding rows,
 * flushing and closing fail and the file is given up: a new file is
 * removed at the path it was created at (the error says so if it could
 * not be, or if another file is there by now), a file being appended to is
 * unchanged.  When another program
 * replaced, changed or removed a file being appended to, closing fails, that
 * program's file stays, and the error names the copy that has the added rows.
 * After either the handle is good only for gamut_abandon. */
GAMUT_API int gamut_close(gamut_file* f, gamut_error* err);
/* Gives up on a file and frees the handle without finishing it: nothing
 * more is written.  remove_file (non-zero) deletes a file this handle
 * created, unless another file has taken its path; a file opened for
 * appending is left as it was.  f may be NULL.
 * For a writer whose earlier call failed and whose file is not wanted. */
GAMUT_API void gamut_abandon(gamut_file* f, int remove_file);

/* --- Reading ------------------------------------------------------------- */
GAMUT_API int gamut_open(const char* path, gamut_file** out, gamut_error* err);

/* The notice on opening a marked file (spec section 8).  When a call opens
 * a file whose portion_marking is not empty (gamut_open, gamut_open_append,
 * both files of gamut_append, the source of gamut_extract and
 * gamut_write_copy), the notice goes to the sink once per file per process:
 * a file is its file_id with its marking (its path when it has no file_id),
 * and a file evaluated from a model is known by its evaluated_from, the
 * model file's file_id, so the model file and the answers of many
 * evaluations show their marking once.
 * text is the same block in every language, the marking whole, with CR and
 * CRLF as LF and U+FFFD in place of invalid UTF-8, control characters but
 * LF and TAB, C1 controls and bidirectional overrides and isolates; path is
 * the path the call was given, sanitized the same way.  Both strings are
 * valid only until the sink returns.  The sink is called
 * after the call's work, outside its lock, on failure too, so it may call
 * Gamut; it must not throw or unwind.  Setting a sink, NULL included,
 * forgets which files were shown.  NULL restores the default, text and a
 * line break on stderr; a sink that does nothing turns the notice off, and
 * the program then has any duty to show the marking itself.  The sink also
 * gets what a gamut/2 call has to say of its own work, such as an input
 * outside a model's bounds.  Only a marking's text ends with the line
 * "---- end of portion marking ----", so a program can drop that alone.
 *
 * The library keeps fn and context until another call replaces them, and
 * calls fn on the thread whose call opened the file.  A call underway on
 * another thread may still use the replaced pair after
 * gamut_set_marking_notice returns.  Keep fn and context valid until every
 * call underway at the replacement has returned. */
typedef void (*gamut_notice_fn)(const char* path, const char* text, void* context);
GAMUT_API void gamut_set_marking_notice(gamut_notice_fn fn, void* context);
/* Worker threads for reading fields: raw chunks come through HDF5 one at a
 * time and are decompressed in parallel outside it.  1 (the default) reads
 * serially. */
GAMUT_API int gamut_set_threads(gamut_file* f, int threads, gamut_error* err);
/* key: "format", "kind", "type", "addons", "row_count", or a file-level
 * attribute ("writer", "created", "file_id", "title", "license",
 * "references", "source", "portion_marking", "generalisation_group",
 * "trained_on", "evaluated_from", "support_id", "per", "mesh_kind").  One string, or
 * several for "addons". */
GAMUT_API int gamut_info(const gamut_file* f, const char* key, gamut_strings** out, gamut_error* err);
/* group: "parameters", "arrays", "labels", "scalars", "constants",
 * "node_fields", "cell_fields", "node_labels", "cell_labels", "tables",
 * "models".  They come by alphabet, and not in the order in which a model reads its
 * inputs: gamut_study_names has that one, for "inputs". */
GAMUT_API int gamut_names(const gamut_file* f, const char* group, gamut_strings** out,
                      gamut_error* err);
/* A concept's attributes as two parallel lists. */
GAMUT_API int gamut_describe(const gamut_file* f, const char* name, gamut_strings** keys,
                         gamut_strings** values, gamut_error* err);
/* What describes a result (spec section 6), as three parallel lists, in the
 * order of the file's scalars, node fields and cell fields: kinds ("std",
 * "quantile", "derivative", "vector"), keys (a quantile's q, as describe
 * gives it; what a derivative is with respect to, "coordinates:<axis>" for
 * node position; empty for "std" and "vector") and the results' names.  The
 * parts of a vector are its results without an "of", the result itself
 * among them.  Another concept has nothing describing it; a name that is
 * nothing in the file is refused, as by gamut_describe. */
GAMUT_API int gamut_related(const gamut_file* f, const char* name, gamut_strings** kinds,
                        gamut_strings** keys, gamut_strings** names, gamut_error* err);
/* name: a parameter, array, label, scalar, constant, field or mesh label,
 * or "row", "coordinates", "cells/types", "cells/offsets",
 * "cells/connectivity".  rows and sites may be NULL (everything); an
 * array's sites are its values.  shape has
 * room for `capacity` extents; *rank is always set, and a capacity below it
 * is refused (4 is always enough).  gamut_read converts to dtype and fills out
 * from the start, in C order; out_bytes is its capacity, at least the product
 * of the shape times the dtype's size.  A value that dtype does not hold is
 * changed without an error: float32 rounds, an integer type drops a fraction,
 * cuts a large number to its limit and makes a number of NaN, and float64
 * rounds an int64 beyond 2^53.  gamut_describe gives the stored dtype. */
GAMUT_API int gamut_shape(const gamut_file* f, const char* name, const gamut_sel* rows,
                      const gamut_sel* sites, int* rank, int64_t* shape, int capacity,
                      gamut_error* err);
GAMUT_API int gamut_read(const gamut_file* f, const char* name, const gamut_sel* rows,
                     const gamut_sel* sites, int dtype, void* out, int64_t out_bytes,
                     gamut_error* err);
GAMUT_API int gamut_label_names(const gamut_file* f, const char* label, const gamut_sel* rows,
                            gamut_strings** out, gamut_error* err);
/* How far each selected row's value of the parameter or array `name` lies
 * outside the bounds the file declares for it, in its units: 0 inside or
 * on a bound, value - lower below, value - upper above, NaN where the
 * value is missing.  One without bounds is refused.  out has the shape
 * gamut_shape gives it (rows, or rows x length); out_bytes is its
 * capacity. */
GAMUT_API int gamut_outside(const gamut_file* f, const char* name, const gamut_sel* rows,
                        double* out, int64_t out_bytes, gamut_error* err);
GAMUT_API int gamut_table(const gamut_file* f, const char* table, gamut_strings** out,
                      gamut_error* err);
/* The positions of the rows `where` selects (docs/reference/selecting.md),
 * written to out (room for `capacity`, at least the row count); *n says how many. */
GAMUT_API int gamut_select(const gamut_file* f, const char* where, int64_t* out, int64_t capacity,
                       int64_t* n, gamut_error* err);

/* --- Models ----------------------------------------------------------------
 * A model's numbers cross the interface as a tree: a dictionary built and
 * read by key paths ("a/b" for nested dictionaries). */
typedef struct gamut_tree gamut_tree;
enum { GAMUT_TREE_NULL = 0, GAMUT_TREE_BOOL = 1, GAMUT_TREE_INT = 2, GAMUT_TREE_FLOAT = 3,
       GAMUT_TREE_STRING = 4, GAMUT_TREE_NUMBERS = 5, GAMUT_TREE_STRINGS = 6, GAMUT_TREE_DICT = 7,
       GAMUT_TREE_ABSENT = -1 };
GAMUT_API int gamut_tree_new(gamut_tree** out, gamut_error* err);
GAMUT_API void gamut_tree_free(gamut_tree* t);
GAMUT_API int gamut_tree_set_null(gamut_tree* t, const char* key, gamut_error* err);
GAMUT_API int gamut_tree_set_bool(gamut_tree* t, const char* key, int value, gamut_error* err);
GAMUT_API int gamut_tree_set_int(gamut_tree* t, const char* key, int64_t value, gamut_error* err);
GAMUT_API int gamut_tree_set_float(gamut_tree* t, const char* key, double value, gamut_error* err);
GAMUT_API int gamut_tree_set_string(gamut_tree* t, const char* key, const char* value, gamut_error* err);
/* dtype GAMUT_INT8 (booleans), GAMUT_INT32, GAMUT_INT64 or GAMUT_FLOAT64; data
 * holds count values, the product of the shape, in C order.  A tree can also
 * hold GAMUT_UINT8 raw bytes, for a gamut/2 operation (gamut/exchange.h);
 * gamut_add_model refuses them. */
GAMUT_API int gamut_tree_set_array(gamut_tree* t, const char* key, int dtype, const void* data,
                               int64_t count, int rank, const int64_t* shape, gamut_error* err);
GAMUT_API int gamut_tree_set_strings(gamut_tree* t, const char* key, const char* const* items,
                                 int64_t n, gamut_error* err);
GAMUT_API int gamut_tree_set_dict(gamut_tree* t, const char* key, gamut_error* err);
/* The keys of the dictionary at key ("" for the root). */
GAMUT_API int gamut_tree_keys(const gamut_tree* t, const char* key, gamut_strings** out, gamut_error* err);
GAMUT_API int gamut_tree_kind(const gamut_tree* t, const char* key, int* kind, gamut_error* err);
/* Booleans and integers in *integer, floats in *real. */
GAMUT_API int gamut_tree_scalar(const gamut_tree* t, const char* key, int64_t* integer, double* real,
                            gamut_error* err);
/* A string (one item) or a list of strings. */
GAMUT_API int gamut_tree_strings(const gamut_tree* t, const char* key, gamut_strings** out,
                             gamut_error* err);
/* shape has room for `capacity` extents; *rank is always set, and a
 * capacity below it is refused (8 is always enough). */
GAMUT_API int gamut_tree_array_info(const gamut_tree* t, const char* key, int* dtype, int* rank,
                                int64_t* shape, int capacity, gamut_error* err);
/* out_bytes is the capacity of out, at least the array's size. */
GAMUT_API int gamut_tree_array(const gamut_tree* t, const char* key, void* out, int64_t out_bytes,
                           gamut_error* err);

/* Adds a model to a model file: its type, the inputs it reads (parameters,
 * arrays, labels, "coordinates"), its numbers, and an optional one-line
 * repr. */
GAMUT_API int gamut_add_model(gamut_file* f, const char* id, const char* type,
                          const char* const* inputs, int64_t n_inputs, const gamut_tree* numbers,
                          const char* repr, gamut_error* err);
/* A model's type and inputs come from gamut_names(f, "models") and
 * gamut_describe(f, "models/<id>"); its numbers from here. */
GAMUT_API int gamut_model_numbers(const gamut_file* f, const char* id, gamut_tree** out, gamut_error* err);

/* The stored data of a model of type "nearest" (spec section 7.5).  These
 * check the format only; the library computes no model of any type.
 * gamut_nearest_check refuses numbers that break section 7.5 (E17).
 * gamut_nearest_output_size gives the values per point an output holds, and
 * refuses an output that does not exist (E17). */
GAMUT_API int gamut_nearest_check(const gamut_tree* numbers, gamut_error* err);
GAMUT_API int gamut_nearest_output_size(const gamut_tree* numbers, const char* output,
                                    int64_t* per_row, gamut_error* err);

/* Evaluation driven by the caller (spec section 7.4), into a new data file
 * at out_path, which must not exist and is declared at once (a model file it
 * cannot declare is refused before any model runs).  Give the model file's
 * inputs for `rows` rows, then gamut_evaluation_ready checks them (every parameter and
 * label given, none unknown, each the same length, label names in the model
 * file's tables, numbers exact in their dtype) and lists the W4 findings
 * (inputs outside a parameter's bounds, which are evaluated) and the models
 * the caller runs: every model a result or the coordinates name, whatever
 * its type, as the library computes none.  For each of those, the caller
 * reads the inputs the model reads, calls it, and gives back each request's
 * answer; gamut_evaluation_finish then writes the data file.  The model file
 * stays open until gamut_evaluation_free. */
typedef struct gamut_evaluation gamut_evaluation;
/* Start here. This symbol is absent from cores that can compute an
 * answer internally and bypass the application's evaluator. */
GAMUT_API int gamut_evaluation_begin_external(const gamut_file* model, int64_t rows,
                                             const char* out_path, gamut_evaluation** out,
                                             gamut_error* err);
/* A parameter's values (rows of them, in dtype), or an array's (rows x
 * length, C order), or a label's names. */
GAMUT_API int gamut_evaluation_values(gamut_evaluation* ev, const char* name, int dtype,
                                  const void* values, int64_t count, gamut_error* err);
/* gamut_evaluation_values, with first_axis as in gamut_batch_values: the
 * extent of the first axis of the caller's array, 0 for a flat one; an
 * array given length x rows is refused. */
GAMUT_API int gamut_evaluation_array(gamut_evaluation* ev, const char* name, int dtype,
                                     const void* values, int64_t first_axis, int64_t count,
                                     gamut_error* err);
GAMUT_API int gamut_evaluation_names(gamut_evaluation* ev, const char* name, const char* const* names,
                                 int64_t count, gamut_error* err);
/* rows x nodes x axes, for a model that reads geometry the file does not
 * store for every row.  They are the data file's coordinates, per run.
 * values holds count values in C order; only the count is checked. */
GAMUT_API int gamut_evaluation_coordinates(gamut_evaluation* ev, int dtype, const void* values,
                                       int64_t count, gamut_error* err);
/* gamut_evaluation_coordinates, with the caller's array's `rank` (1 to 3)
 * extents at `shape`, rows first. The extents must be rows x nodes x axes
 * in order. Trailing extents of 1 may be added or omitted. A wrong count or
 * shape gives E5 before reading `values`. */
GAMUT_API int gamut_evaluation_coordinates_array(gamut_evaluation* ev, int dtype, const void* values,
                                                 int64_t count, int rank, const int64_t* shape,
                                                 gamut_error* err);
GAMUT_API int gamut_evaluation_ready(gamut_evaluation* ev, gamut_strings** warnings,
                                 gamut_strings** models, gamut_error* err);
/* What a model is asked for, as three parallel lists: outputs, kinds
 * ("values", "std", "quantile", "derivative") and keys (a quantile's q as
 * %.17g; what a derivative is with respect to; empty otherwise). */
GAMUT_API int gamut_evaluation_requests(const gamut_evaluation* ev, const char* model_id,
                                    gamut_strings** outputs, gamut_strings** kinds,
                                    gamut_strings** keys, gamut_error* err);
/* An input as a model reads it: a parameter in its dtype (rows), an array
 * in its dtype (rows x length), a label's codes (int64), coordinates
 * (float64, rows x nodes x axes).  shape has room for
 * `capacity` extents (3 is always enough); out_bytes is out's capacity. */
GAMUT_API int gamut_evaluation_input_info(const gamut_evaluation* ev, const char* name, int* dtype,
                                      int* rank, int64_t* shape, int capacity, gamut_error* err);
GAMUT_API int gamut_evaluation_input(const gamut_evaluation* ev, const char* name, void* out,
                                 int64_t out_bytes, gamut_error* err);
/* A model's answer to one request, in dtype: rows values for a scalar,
 * rows x sites for a field, rows x nodes x axes for coordinates and
 * a scalar's derivative with respect to coordinates.  It is
 * written at the result's declared precision, converted as written values
 * are (E4 for a value that is not exact there). Supply `count` values
 * in C order and the original array's `rank` (1 to 3)
 * extents at `shape`, rows first. The extents must match the requested
 * shape in order. Trailing extents of 1 may be added or omitted. A wrong
 * count or shape gives E5 before reading `values`. A refusal leaves any
 * previous answer intact and the caller may retry. */
GAMUT_API int gamut_evaluation_answer_array(gamut_evaluation* ev, const char* model_id,
                                        const char* output, const char* kind, const char* key,
                                        int dtype, const void* values, int64_t count, int rank,
                                        const int64_t* shape, gamut_error* err);
/* Writes the rows and closes the data file.  A request left unanswered is
 * refused and can still be answered; a failure writing the rows removes
 * the file.  Freeing an evaluation that was not finished removes its file. */
GAMUT_API int gamut_evaluation_finish(gamut_evaluation* ev, gamut_error* err);
GAMUT_API void gamut_evaluation_free(gamut_evaluation* ev);

/* --- Checking ------------------------------------------------------------- */
/* Copies between files.  Each validates its source
 * first and checks everything before the first row is written.
 * gamut_append joins studies of the same format at dst. For gamut/2,
 * it publishes one revision (section 6 of the gamut/2 specification)
 * in place of dst. Row IDs are preserved and must be disjoint. Markings
 * must agree. Each source must contain at least one row.
 * For gamut/1, it adds src's rows to dst in place (new ids continuing dst's,
 * tables merged by name); both need the same declarations, mesh and
 * member geometry. Both must name the same model in evaluated_from, or
 * both have no reference (absent or empty). gamut_extract writes the
 * selected rows of src as a new file, ids kept, tables whole. It refuses
 * private records it cannot copy whole.  gamut_write_copy rewrites src as dst with
 * the default layout, keeping its identity (file_id, created); a source
 * holding anything the copy would leave out (spec section 17) is refused,
 * naming the first such object in the message, before dst is created. */
GAMUT_API int gamut_append(const char* dst_path, const char* src_path, int64_t* rows_added,
                       gamut_error* err);
/* gamut_append, and the result's portion marking (spec section 11.5).
 * For gamut/2, a nonblank marking states the result's marking. NULL
 * requires agreement. To select an input see gamut_append_files_with
 * in gamut/exchange.h. For gamut/1:
 * With marking NULL, a source whose marking is not the destination's (an
 * empty marking is none) is refused (E27) and an unmarked source takes the
 * destination's.  With marking, the caller states the result's marking:
 * not empty and valid UTF-8; the destination is marked with it and the rows
 * added, whatever the two files carried.  Either way every check comes
 * before the destination is opened to write. */
GAMUT_API int gamut_append_marked(const char* dst_path, const char* src_path, const char* marking,
                              int64_t* rows_added, gamut_error* err);
/* gamut_append_marked for `count` sources (one or more) at once, in order:
 * one append session, so the destination gets all of their rows or none.
 * For gamut/2, all sources contribute to the same revision.
 * Every source is checked before the destination is opened to write; a
 * source given twice, or that is the destination, is refused, and an
 * error about one source names it.  rows_added is the total. */
GAMUT_API int gamut_append_files(const char* dst_path, const char* const* src_paths,
                                 int64_t count, const char* marking, int64_t* rows_added,
                                 gamut_error* err);
/* The marking checks of gamut_append_marked for rows from elsewhere (a
 * document), on the destination open to read, before it is opened to add
 * runs: with marking NULL, refuses (E27) rows_marking (NULL or empty: none)
 * when it is set and is not the file's; with marking, refuses one that is
 * empty, not UTF-8 or too long for portion_marking, and the caller then
 * sets it with gamut_set_attribute after adding the rows. */
GAMUT_API int gamut_check_marking(const gamut_file* f, const char* rows_marking, const char* marking,
                              gamut_error* err);
GAMUT_API int gamut_extract(const char* src_path, const char* dst_path, const gamut_sel* rows,
                        gamut_error* err);
GAMUT_API int gamut_write_copy(const char* src_path, const char* dst_path, gamut_error* err);

typedef struct gamut_report gamut_report;   /* the findings of a validation */
/* Validates a file of either format, gamut/1 against its spec section 16.  A
 * file that breaks rules is not a failure of this call: its findings are in the
 * report.  The call fails only for a bad argument.  The check of a gamut/2 file
 * reads every value and stops at the first error, so its report has at most one
 * finding. */
GAMUT_API int gamut_validate(const char* path, gamut_report** out, gamut_error* err);
GAMUT_API int64_t gamut_report_count(const gamut_report* r);
/* Pointers stay valid until gamut_report_free. */
GAMUT_API int gamut_report_get(const gamut_report* r, int64_t i, const char** rule,
                           const char** severity, const char** path, const char** message);
GAMUT_API void gamut_report_free(gamut_report* r);

/* Notes as three parallel lists: keys, kinds ("text", "int", "float",
 * "bool") and values as text (floats in %.17g). */
GAMUT_API int gamut_notes(const gamut_file* f, gamut_strings** keys, gamut_strings** kinds,
                      gamut_strings** values, gamut_error* err);
GAMUT_API int gamut_private_names(const gamut_file* f, gamut_strings** out, gamut_error* err);
/* Writes up to capacity bytes; *n is the record's size (call with
 * capacity 0 to learn it). */
GAMUT_API int gamut_get_private(const gamut_file* f, const char* name, void* out, int64_t capacity,
                            int64_t* n, gamut_error* err);

/* --- Strings --------------------------------------------------------------- */
GAMUT_API int64_t gamut_strings_count(const gamut_strings* s);
GAMUT_API const char* gamut_strings_get(const gamut_strings* s, int64_t i);
GAMUT_API void gamut_strings_free(gamut_strings* s);

#ifdef __cplusplus
}
#endif

#endif /* GAMUT_H */
