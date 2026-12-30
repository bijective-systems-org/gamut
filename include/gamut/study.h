/* One set of calls for a study of either format, gamut/1 or gamut/2: what it
 * holds, the values of a quantity, the mesh of a row, and writing one run by
 * run or a column at a time.  gamut.h and gamut/exchange.h, in the same
 * library, have what is particular to each format, and their conventions for
 * errors, strings, buffers and threads hold here.
 *
 * Words.  A quantity is an input, a result, a constant or neither; it has one
 * value per row, or one per node or cell of a mesh in each row.  A mesh is
 * points, with or without cells.  "node" says that values are at the points of
 * a mesh; "point" is accepted and means the same.
 *
 * Positions and IDs.  Rows, points and cells are positions, counted from 0, or
 * from 1 once gamut_study_count_from or gamut_writer_count_from says so.
 * What is called an id is the producer's own number, never a position.
 *
 * Success may carry a remark: when err is supplied, err->message is then not
 * empty although the call returned 0. */
#ifndef GAMUT_STUDY_H
#define GAMUT_STUDY_H

#include "gamut/exchange.h"

#ifdef __cplusplus
extern "C" {
#endif

/* --- Reading ------------------------------------------------------------- */
typedef struct gamut_study gamut_study;

/* Opens the study at path, of either format.  options are those of
 * gamut_exchange_open_with, or NULL; a gamut/1 file takes none, and one that is
 * set is refused.  A model of gamut/2 is not a study and is refused.  Close it
 * with gamut_study_close. */
GAMUT_API int gamut_study_open(const char* path, const gamut_exchange_options* options,
                               gamut_study** out, gamut_error* err);
/* The same calls for a study that is open already: exactly one of the two is
 * given.  It stays the caller's, and is closed after this one.  path is what
 * messages call it. */
GAMUT_API int gamut_study_of(const gamut_file* one, const gamut_exchange* two, const char* path,
                             gamut_study** out, gamut_error* err);
/* NULL is ignored. */
GAMUT_API void gamut_study_close(gamut_study* s);
/* first is 0, the default, or 1: where rows, points and cells are counted
 * from in what is given and returned, and in messages. */
GAMUT_API int gamut_study_count_from(gamut_study* s, int first, gamut_error* err);
/* "gamut/1" or "gamut/2", a static string. */
GAMUT_API const char* gamut_study_format(const gamut_study* s);
/* What the study was opened as, for the calls of the other two headers: one of
 * them is NULL.  Neither is closed by the caller of gamut_study_open. */
GAMUT_API const gamut_file* gamut_study_file(const gamut_study* s);
GAMUT_API const gamut_exchange* gamut_study_exchange(const gamut_study* s);

/* *n rows, and their IDs when ids is not NULL (capacity elements). */
GAMUT_API int gamut_study_row_ids(const gamut_study* s, int64_t* ids, int64_t capacity, int64_t* n,
                                  gamut_error* err);
/* The positions of the n rows whose IDs ids holds. */
GAMUT_API int gamut_study_find_rows(const gamut_study* s, const int64_t* ids, int64_t n,
                                    int64_t* rows, gamut_error* err);
/* The names of one kind: "inputs", "results", "other" (quantities whose
 * producer said neither), "labels" (including input labels),
 * "constants", "meshes", "mesh_labels",
 * "axes", "vectors" (quantities that are the components of one),
 * "correspondences" or "frames". In a gamut/2 model or prediction, the
 * operations identify inputs even when a field has no role or a label is categorical.  The inputs of a gamut/1 model come in the order in which it reads
 * them, and of a file with several models in that of the first.  A gamut/1 study has one mesh at most, called "mesh", and
 * also the groups of gamut_names. */
GAMUT_API int gamut_study_names(const gamut_study* s, const char* kind, gamut_strings** out,
                                gamut_error* err);
/* What one name is, as a dictionary (gamut_tree_keys), or with name NULL or ""
 * the file itself.  What does not apply is null, and every key of its kind is
 * there.
 *
 * A quantity, label or vector: name; units; at, "row", "node", "cell" or null
 * for a constant; mesh; role, of an input, a label, or "result"; dtype; bounds,
 * two numbers; axes, the names of the axes it has beside rows and mesh; length,
 * the values per row of a gamut/1 array; categories; without_rows, the categories
 * of a gamut/2 group used by no row, in dictionary order; relation, a dictionary of
 * of, statistic, q, method, with_respect_to and axis; vector and component, the
 * direction, of a component; components of a vector, and directions, those of its
 * columns; frame, whose directions they are, which is that of the mesh where a component
 * names none; reference_values, a dictionary of the names of what it was made with, by the
 * producer's words; run_group; long_name; description.
 * A mesh: name; units; dimensions; varies, null where it is the same in every
 * row, "points" or "mesh"; positions, the vector whose components are its points;
 * has_reference; n_shapes; group; n_points and n_cells, null where they differ
 * from row to row; frame, that its points are in, and coordinates, the names of
 * theirs in that frame; long_name; description.
 * A frame: name; parent, the frame that the rest is given in; origin and axes, a dictionary
 * of x, y and z, each the name of a vector, or "same" for that of the parent, and left
 * out where it is not stated; cylindrical_axis, that r and theta are about; long_name; description.
 * It has no values.
 * An axis: name; units; kind, "coordinates", "labels" or "index"; length;
 * long_name; description.
 * The file: format; kind, "study", "prediction" or, of gamut/1, "model"; n_rows; its
 * texts; and of gamut/2 its version_id, revision and where it comes from:
 * parent_revision, ancestor_version_ids, ancestor_row_counts (int64), added_version_ids,
 * computed_from_version_id, derived_from_version_ids, and of a prediction model
 * and query, dictionaries of file_id, revision and version_id.
 * Of a vector, an entry in which its components differ is null. */
GAMUT_API int gamut_study_describe(const gamut_study* s, const char* name, gamut_tree** out,
                                   gamut_error* err);
/* The free public notes of the file, as a dictionary. */
GAMUT_API int gamut_study_notes(const gamut_study* s, gamut_tree** out, gamut_error* err);
/* What the study holds in a few lines of text, one string each. */
GAMUT_API int gamut_study_summary(const gamut_study* s, gamut_strings** out, gamut_error* err);

/* Of gamut_study_shape: values that are text, which gamut_study_texts reads. */
enum { GAMUT_TEXT = 0 };
/* The shape and type of the values of one name, for the rows chosen and, of a
 * field, the nodes or cells chosen.
 *
 * rows NULL is every row; otherwise n_rows positions, in any order.  sites NULL
 * is every node or cell; otherwise n_sites positions, and where is "node" or
 * "cell", which must be where the field is.
 *
 * The dimensions are the rows; the nodes or cells; the axes; and for a vector its
 * components.  A constant has none.  An axis has its positions, and takes no rows.
 * A mesh label has the nodes or cells of its mesh, also where one row is named, as
 * it must be where the mesh is another one in each row.  A field on such a mesh is
 * read one row at a time.
 *
 * *rank is always set, and a capacity below it is refused; 11 is enough.
 * *dtype is GAMUT_FLOAT64, _FLOAT32 or _INT64 as stored, or GAMUT_TEXT for
 * a label with categories or an axis of labels. */
GAMUT_API int gamut_study_shape(const gamut_study* s, const char* name, const int64_t* rows,
                                int64_t n_rows, const char* where, const int64_t* sites,
                                int64_t n_sites, int* dtype, int* rank, int64_t* shape,
                                int capacity, gamut_error* err);
/* The values, in C order and in the type that gamut_study_shape gives, and why
 * a value is missing: a GAMUT_EXCHANGE_* reason code for each, 0 where it is
 * there.  A missing value is NaN.  gamut/1 keeps no reason, so a missing one
 * there is GAMUT_EXCHANGE_UNSPECIFIED.  values or reasons can be NULL. */
GAMUT_API int gamut_study_values(const gamut_study* s, const char* name, const int64_t* rows,
                                 int64_t n_rows, const char* where, const int64_t* sites,
                                 int64_t n_sites, int dtype, void* values, uint8_t* reasons,
                                 int64_t capacity, gamut_error* err);
/* The values that are text, in the same order. */
GAMUT_API int gamut_study_texts(const gamut_study* s, const char* name, const int64_t* rows,
                                int64_t n_rows, const char* where, const int64_t* sites,
                                int64_t n_sites, gamut_strings** out, gamut_error* err);

/* Which shape of a mesh: the one that every row has, that of the row at a
 * position, the stored one with an ID (gamut/2), or the reference shape of a
 * mesh whose points are a result, which is no row's. */
enum { GAMUT_MESH_OF_ALL = 0, GAMUT_MESH_OF_ROW = 1, GAMUT_MESH_OF_SHAPE = 2,
       GAMUT_MESH_REFERENCE = 3 };
/* The sizes of one mesh.  mesh NULL or "" is the one mesh of the study.  which
 * is a GAMUT_MESH_* and at the row position or the shape ID.  *n_corners is the
 * length of the connectivity.  *has_shape_id is 1 for a shape that has an ID. */
GAMUT_API int gamut_study_mesh_size(const gamut_study* s, const char* mesh, int which, int64_t at,
                                    int64_t* n_points, int* dimensions, int64_t* n_cells,
                                    int64_t* n_corners, int* has_shape_id, int64_t* shape_id,
                                    gamut_error* err);
/* The mesh itself, into arrays of those sizes: points, n_points x dimensions in
 * C order; the IDs of the points; for each cell its VTK type and ID; n_cells + 1
 * offsets, where each cell starts in the connectivity and last its length; and
 * the points of the cells one after the other, as positions among the points.
 * Without cells, offsets has one entry.  Any array can be NULL.  The sizes are
 * given again and must be those of this mesh. */
GAMUT_API int gamut_study_mesh(const gamut_study* s, const char* mesh, int which, int64_t at,
                               int64_t n_points, int dimensions, int64_t n_cells,
                               int64_t n_corners, double* points, int64_t* point_ids,
                               uint8_t* cell_types, int64_t* cell_offsets,
                               int64_t* cell_connectivity, int64_t* cell_ids, gamut_error* err);
/* The names of what is on a mesh at its nodes or cells: fields, vectors in place
 * of their components, and mesh labels, each read by gamut_study_values or
 * _texts. */
GAMUT_API int gamut_study_mesh_data(const gamut_study* s, const char* mesh, const char* where,
                                    gamut_strings** out, gamut_error* err);

/* --- Writing --------------------------------------------------------------
 * A new study is declared, then given its runs one at a time or its columns one
 * at a time, then finished.  What is given is stored exactly or refused: a word
 * that a declaration does not know, a value for a name that is not declared, a
 * mesh that moved where it was declared fixed. */
typedef struct gamut_writer gamut_writer;

/* The default for the study writer, "gamut/2". Static storage. The earlier
 * gamut_create and gamut_format calls still refer to gamut/1. */
GAMUT_API const char* gamut_writer_default_format(void);
/* format is "gamut/1", "gamut/2" or NULL for the default.
 * path must be free. Nothing is written
 * before the first call after the declarations. */
GAMUT_API int gamut_writer_new(const char* path, const char* format, gamut_writer** out,
                               gamut_error* err);
/* The calls below that add a column, for a study of gamut/exchange.h that is
 * being built: the layout of a model, or results that arrive after their study.
 * Its rows are set already.  s stays the caller's, who finishes it, and is
 * released after this writer. */
GAMUT_API int gamut_writer_of(gamut_exchange* s, gamut_writer** out, gamut_error* err);
/* A study that is there, to add runs with the same calls: what it declares
 * is as if it had been declared here, and a mesh that is the same in every row is
 * not needed again.  f NULL opens the file at path; gamut_writer_finish then puts
 * the study with its new runs in its place, and gamut_writer_stop without
 * keep_runs leaves it as it was.  Until then the file stays as it is, whatever
 * becomes of the program, and another program that would add to it is refused.
 * Otherwise f is a gamut/1 file, open with gamut_open_append; it stays the
 * caller's, who closes it after this writer.
 *
 * A gamut/2 study gets the next revision number and a version_id of its own, and
 * names the version before among its ancestors.  Of a study that a program left
 * unfinished, new or added to, this takes up the runs that are kept beside path
 * (gamut_writer_add), and a notice says how many. Recovery checks the base
 * version or, for a 3.0 study, its checksum. If the output version was
 * already saved, its runs are not added twice. A mismatch keeps both files. */
GAMUT_API int gamut_writer_add_to(gamut_file* f, const char* path, gamut_writer** out,
                                  gamut_error* err);
/* What is declared as one kind, in the words of gamut_writer_declare; the vectors of a
 * study that runs are added to are among the results. */
GAMUT_API int gamut_writer_names(const gamut_writer* w, const char* kind, gamut_strings** out,
                                 gamut_error* err);
/* Shape of a value in one run, also for the column being written. For callers whose
 * arrays omit singleton dimensions. rank is 0 for a scalar, -1 for a name that
 * takes no run value. mesh_label distinguishes category codes from numbers. */
GAMUT_API int gamut_writer_value_layout(const gamut_writer* w, const char* name, int* rank,
                                        int* mesh_label, gamut_error* err);
/* As gamut_study_row_ids, of the rows that the study has so far. */
GAMUT_API int gamut_writer_row_ids(const gamut_writer* w, int64_t* ids, int64_t capacity,
                                   int64_t* n, gamut_error* err);
/* As gamut_study_count_from. */
GAMUT_API int gamut_writer_count_from(gamut_writer* w, int first, gamut_error* err);
/* A text about the file: "writer", the name of your program, for gamut/1
 * alone, which takes "source" or Gamut's own name without it; "source", "title", "license", "references",
 * "portion_marking"; "generalisation_group", a label of the role group.  For
 * gamut/2 also where the study comes from: "file_id" and "revision", with
 * "parent_revision", which one artifact keeps through its versions;
 * "computed_from_version_id", the study whose rows late results are for;
 * "derived_from_version_ids", the files it was made from, a "/" between them.
 * Or how to store it: "compression", "0" to "9". */
GAMUT_API int gamut_writer_set(gamut_writer* w, const char* key, const char* value,
                               gamut_error* err);
/* Free public notes: text, whole numbers and numbers by key. */
GAMUT_API int gamut_writer_note(gamut_writer* w, const gamut_tree* notes, gamut_error* err);
/* Declares one name before the first run.  An unknown word in entries, or
 * one that does not apply, is refused, and the message lists those that do.
 *
 * kind "input" or "result": units; mesh, needed where the study has several; at,
 *   "node" or "cell" of a field ("node" unless given, where mesh is); dtype
 *   "float32", "float64" or "int64"; long_name; description; axes, names of
 *   declared axes; vector, the directions of its columns in the order "r", "theta",
 *   "x", "y", "z", each a coordinate of its mesh or, with frame, a direction of
 *   that frame, which can have a minus sign for the opposite one, as "-z"; or component, one
 *   direction of frame that a single value is along; reference_values, a dictionary of names of
 *   constants, of quantities with one value per row or of vectors of them, by words of the caller's.
 *   With a frame a vector need not be on a mesh.  gamut/1 has no frames and no reference values.
 *   Of an input: role, "design" for what is built, "time", or "condition" for everything else that
 *   is set; lower and upper; run_group, the group label of a time; length, the
 *   values per row of an array in gamut/1.  Of a result: of, with statistic
 *   "std" or "quantile", q and method, or with_respect_to an input; axis, of a
 *   derivative by "coordinates" in gamut/1.
 * kind "label": role, "categorical" unless given; categories; long_name;
 *   description.
 * kind "mesh": units; varies, "points" or "mesh", or left out where every row
 *   has the same; group, a label of the role "group" whose categories each have
 *   one shape, stored once, which every run brings; frame, that the points are in, with
 *   coordinates, the names of theirs: of "x", "y", "z", all three unless given, or "r", alone or
 *   followed by the cylindrical axis; long_name; description.
 *   gamut/1 has one, called "mesh".
 * kind "mesh_label": mesh; at; categories, without which a value is a whole
 *   number; long_name; description.  Its values come with the mesh.
 * kind "constant": value; units; dtype; vector with a value for each direction, component,
 *   frame and reference_values as above; long_name; description.
 * kind "axis" (gamut/2): coordinates and units, or labels, or length; long_name;
 *   description.
 * kind "frame" (gamut/2): a right-handed coordinate frame.  parent; origin and axes, given in the
 *   parent: axes is a dictionary of any of x, y and z.  Each is the name of a vector, "same" for
 *   that of the parent, or three numbers, a dictionary of value and units for an origin, which become the
 *   constant <frame>_origin or <frame>_x_axis.  cylindrical_axis, "x", "y" or "z", that r and theta are
 *   about; long_name; description.  An axis is a direction of length 1, and any two are at right
 *   angles, within 0.002.  A vector that an axis names and nothing declares is declared by it, with one
 *   value per row and no role, and every run gives it.  In a study written by column a
 *   frame can also be declared after gamut_writer_rows or gamut_writer_of, after its parent and before
 *   what names it; the vectors that it names can follow, and are needed when the study is finished. */
GAMUT_API int gamut_writer_declare(gamut_writer* w, const char* kind, const char* name,
                                   const gamut_tree* entries, gamut_error* err);
/* Ends the declarations and checks them together.  The first run or column does
 * so too. */
GAMUT_API int gamut_writer_start(gamut_writer* w, gamut_error* err);

/* One run: gamut_writer_run begins it and drops one that was begun and not
 * added; then each value, reason, text and mesh; then gamut_writer_add checks
 * it whole and adds it, or refuses it and keeps nothing of it.
 *
 * values has the shape of one row: rank 0 for one number, the axes, and for a
 * field the nodes or cells first; a vector has its components last. */
GAMUT_API int gamut_writer_run(gamut_writer* w, gamut_error* err);
GAMUT_API int gamut_writer_value(gamut_writer* w, const char* name, int dtype, int rank,
                                 const int64_t* shape, const void* values, gamut_error* err);
/* Why some values of a result are missing (gamut/2): a GAMUT_EXCHANGE_* reason code for
 * each, in the shape of the values, which are NaN where one is missing; or one
 * reason, in the words of gamut_writer_text, for all that are NaN.  The values come from
 * gamut_writer_value or from the mesh.  Without either, NaN is stored as "unspecified",
 * and once the study is finished a notice says how many there are of each result. */
GAMUT_API int gamut_writer_reasons(gamut_writer* w, const char* name, int rank,
                                   const int64_t* shape, const uint8_t* reasons, gamut_error* err);
GAMUT_API int gamut_writer_reason(gamut_writer* w, const char* name, const char* reason,
                                  gamut_error* err);
/* The category of a label, or why the run has no value of a result: "not
 * observed", "failed", "withheld", "unspecified" or "not applicable".  gamut/1
 * keeps no reason, so it takes "unspecified" alone, or NaN. */
GAMUT_API int gamut_writer_text(gamut_writer* w, const char* name, const char* text,
                                gamut_error* err);
/* A mesh of the run; mesh NULL or "" is the one declared.  units are those of its
 * points where the caller knows them, and must be the declared ones; otherwise
 * NULL.  points is GAMUT_FLOAT64 or GAMUT_FLOAT32.  point_ids and cell_ids NULL count them.  A mesh that is the
 * same in every row is needed once.  shape_id, with has_shape_id nonzero, names a
 * shape that several runs share; it is stored once (gamut/2).  Where a group says
 * which shape a run has, leave it out. */
GAMUT_API int gamut_writer_mesh(gamut_writer* w, const char* mesh, const char* units,
                                int64_t n_points, int dimensions, int dtype, const void* points, const int64_t* point_ids,
                                int64_t n_cells, const uint8_t* cell_types,
                                const int64_t* cell_offsets, int64_t n_corners,
                                const int64_t* cell_connectivity, const int64_t* cell_ids,
                                int has_shape_id, int64_t shape_id, gamut_error* err);
/* The frame that a mesh of the caller is in, where the caller knows it, as from the study that it was read
 * from: it must be the declared one, and so must the directions of the columns, or of the coordinates of
 * its points.  where and name NULL are the points; otherwise "node" or "cell" and the values name on it.
 * frame NULL is not known.  This only checks, before or after the mesh is given; while a mesh is written by
 * column, it is that one.  gamut/1 has no frames, so any frame is refused. */
GAMUT_API int gamut_writer_mesh_frame(gamut_writer* w, const char* mesh, const char* where, const char* name,
                                      const char* frame, const char* const* directions, int64_t n_directions,
                                      gamut_error* err);
/* Or why the run has no such mesh, in the words of gamut_writer_text, where varies
 * is "mesh" (gamut/2).  The results on it are then left out, and gamut_study_values
 * gives the reason under the name of the mesh, one per row. */
GAMUT_API int gamut_writer_no_mesh(gamut_writer* w, const char* mesh, const char* reason,
                                   int has_shape_id, int64_t shape_id, gamut_error* err);
/* An array on that mesh, at "node" or "cell".  One that is declared is the
 * run's value; others are left out, and the first time each is remarked on.
 * units, where the caller knows them and else NULL, have to be those declared. */
GAMUT_API int gamut_writer_mesh_data(gamut_writer* w, const char* mesh, const char* where,
                                     const char* name, const char* units, int dtype, int rank,
                                     const int64_t* shape, const void* values, gamut_error* err);
GAMUT_API int gamut_writer_mesh_texts(gamut_writer* w, const char* mesh, const char* where,
                                      const char* name, const char* const* texts, int64_t n,
                                      gamut_error* err);
/* row_id, with has_row_id nonzero, numbers the row (gamut/2); give it for every
 * run or for none.  *id is the ID the run got.  The run is on the disk after this, so
 * that a program that is killed leaves the runs it had: gamut/1 has it in its file, but for a
 * kill in the moment in which the last bytes of a run are put in place.  gamut/2 keeps the runs
 * in a file beside the study, <path>.unfinished, until gamut_writer_finish writes the study and
 * removes it; gamut_writer_add_to takes them up. */
GAMUT_API int gamut_writer_add(gamut_writer* w, int has_row_id, int64_t row_id, int64_t* id,
                               gamut_error* err);

/* A column at a time (gamut/2), for data that is at hand by column or larger than
 * memory: gives the rows first, after which inputs, results and meshes are not
 * declared but added.  ids NULL counts n rows from 0. */
GAMUT_API int gamut_writer_rows(gamut_writer* w, const int64_t* ids, int64_t n, gamut_error* err);
/* A mesh, in shapes given one after the other.  entries as for a mesh to
 * declare, and one more.  positions names the vector whose components will be its
 * points, given as a result or an input: the one shape is then a reference to
 * compare with, no row's own, or with reference false gives only the cells.  With
 * group, a label that was added, the shapes are those of its categories in their
 * order; shape_ids and shape_of_row are then NULL, and n_shapes can be -1 for as
 * many as there are.
 *
 * Without varies there is one shape.  Otherwise there are n_shapes, with the IDs
 * shape_ids, or NULL to count them; shape_of_row gives the position of the shape
 * of each row, or NULL where row k has shape k.  Where varies is "mesh",
 * n_points and n_cells count those of each shape and n_corners all entries of
 * the connectivity; otherwise they are NULL and 0. */
GAMUT_API int gamut_writer_begin_mesh(gamut_writer* w, const char* name, const gamut_tree* entries,
                                      int dimensions, int64_t n_shapes, const int64_t* shape_ids,
                                      const int64_t* shape_of_row, int64_t n_rows,
                                      const int64_t* n_points, const int64_t* n_cells,
                                      int64_t n_corners, gamut_error* err);
GAMUT_API int gamut_writer_shape(gamut_writer* w, const char* units, int64_t n_points,
                                 int dimensions, int dtype,
                                 const void* points, const int64_t* point_ids, int64_t n_cells,
                                 const uint8_t* cell_types, const int64_t* cell_offsets,
                                 int64_t n_corners, const int64_t* cell_connectivity,
                                 const int64_t* cell_ids, gamut_error* err);
/* Or why there is no such shape, where varies is "mesh" and it was counted with 0
 * points and cells. */
GAMUT_API int gamut_writer_no_shape(gamut_writer* w, const char* reason, gamut_error* err);
/* A quantity, in parts: entries as for an input or result to declare, and role,
 * which is "result" for a result; without it the study does not say which it is.
 * dtype is the type of the values given, and what is stored unless entries say.
 *
 * Each part is some whole rows, [k, nodes or cells, axes..., components], or one
 * row without its first dimension.  Where the mesh is another in each row, a
 * part is one row.  A part that is refused leaves those before it.
 *
 * reasons has a code for each value, or is NULL.  A value that is NaN is then
 * stored as "unspecified", or with what gamut_writer_reason said after the
 * quantity was begun, and gamut_writer_end tells how many said nothing. */
GAMUT_API int gamut_writer_begin_quantity(gamut_writer* w, const char* name,
                                          const gamut_tree* entries, int dtype, gamut_error* err);
GAMUT_API int gamut_writer_part(gamut_writer* w, int dtype, int rank, const int64_t* shape,
                                const void* values, const uint8_t* reasons, gamut_error* err);
/* The categories of a label for all rows, or of a mesh label for all its nodes
 * or cells: entries as to declare it.  codes in place of texts are the values of
 * a mesh label without categories. */
GAMUT_API int gamut_writer_label(gamut_writer* w, const char* name, const gamut_tree* entries,
                                 const char* const* texts, const int64_t* codes, int64_t n,
                                 gamut_error* err);
/* Ends the mesh or quantity that was begun, checked whole.  It is refused while
 * shapes or rows are missing, which can then be given.  Any other refusal takes
 * it back, as gamut_writer_drop does, which also drops a run that was begun: the
 * study is then as it was before. */
GAMUT_API int gamut_writer_end(gamut_writer* w, gamut_error* err);
GAMUT_API int gamut_writer_drop(gamut_writer* w, gamut_error* err);

/* Another path for a gamut/2 study that is not finished, as when its own was taken
 * meanwhile. */
GAMUT_API int gamut_writer_move(gamut_writer* w, const char* path, gamut_error* err);
/* Finishes the file. If an open reader blocks replacement, close the reader
 * and retry finish. If the disk fills while finishing a gamut/2 study of
 * runs, free space and retry. If an append ends with a separate copy, the
 * error names it and the session is over. */
GAMUT_API int gamut_writer_finish(gamut_writer* w, gamut_error* err);
/* Ends a study that its caller gives up.  keep_runs nonzero finishes it with the runs that
 * it has, if any, and a notice says so; a study written by column is then dropped, as its columns
 * are not all there. With err NULL, a failed save of unfinished gamut/2 runs issues a
 * notice unless finish already reported it. With keep_runs zero nothing of the new runs
 * stays, and a study that was added to stays as it was. */
GAMUT_API int gamut_writer_stop(gamut_writer* w, int keep_runs, gamut_error* err);
/* Frees w.  Of one that is neither finished nor stopped, the runs stay as a killed program
 * leaves them.  NULL is ignored. */
GAMUT_API void gamut_writer_free(gamut_writer* w);

#ifdef __cplusplus
}
#endif

#endif /* GAMUT_STUDY_H */
