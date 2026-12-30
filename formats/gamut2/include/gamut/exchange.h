/* The C interface to gamut/2 coupled-study files
 * (formats/gamut2/SPEC.md), in the same library as gamut.h, which
 * reads and writes gamut/1.  Each format has its own calls: these read and
 * write gamut/2 alone, the calls of gamut.h refuse a gamut/2 file, and no
 * call converts one format to the other; the exchange_migrate program
 * does.
 *
 * Conventions are those of gamut.h: every function returning int returns 0
 * on success and nonzero on failure, when it fills *err if err is not NULL;
 * a refusal by gamut/2 carries its rule ("X6") and the path of what it
 * refuses ("quantity/p").  No function keeps a pointer the caller passed.
 * Every effect comes from a call that names it: identifying a file opens
 * no reader, reading a file writes none, a file is published only by the
 * calls that create one, and the library runs no model's software.
 *
 * Binary interface.  Within a major version of the library the layout of
 * every struct here (gamut_exchange_note, _span, _operation,
 * _contract_spec, _dimension, _answer, _request_info, _attribution) and the
 * value of every enumerator are fixed, and a retired value is never reused.
 * What later versions add comes as new types and new functions; no struct
 * grows, so a caller's struct is always read whole and no member is
 * optional by its size.
 *
 * Lifetime.  A gamut_exchange, gamut_exchange_contract or
 * gamut_exchange_request belongs to the caller from the call that returns
 * it until its release.  A view (gamut_exchange_contract_view, _request_view,
 * _attribution_view) and everything it points to belong to the object it
 * was taken from: read-only, valid until that object is released, and never
 * freed on its own.  The string gamut_exchange_format returns is static.
 *
 * Buffers.  Every input array comes with its element count, and every
 * output array with its capacity in elements; nothing is read or written
 * beyond them, and counts are checked against the format's limits before
 * any input is read.  An output string buffer of `size` bytes must hold the
 * string and its NUL; nothing is ever truncated: an output that does not
 * fit fails.  An output pointer may be NULL to skip that output.  Input
 * strings are UTF-8 and NUL-terminated within the format's limits.
 *
 * A handle represents a study.  One made by gamut_exchange_new is built
 * with the builders.  One read by gamut_exchange_open is its file as it was
 * then: once the file's size or times show a change, every read of values is
 * refused.  It is read-only: the builders refuse it, so it cannot be edited and
 * written again under the file_id and revision it was read with.  It may be
 * inspected, written to a new file unchanged, and used as a base, batch,
 * query or model layout; new rows make a new revision
 * (gamut_exchange_create_revision).  A prediction
 * (gamut_exchange_publish_prediction) is never extended, however it was
 * obtained.  A handle is used by one thread at a time.  Creating and
 * opening files take turns with every call of gamut.h that reaches HDF5.
 *
 * New files.  gamut_exchange_create, _create_revision, _create_contract
 * and _publish_prediction share one procedure
 * (SPEC.md section 6.3). On a supported
 * local filesystem the library checks the content, stages the file beside
 * path, reads it back, compares it and flushes it.  Publication takes path
 * in one step that never replaces an existing file.  Until that step the
 * call can fail without publishing.  After it, the call returns 0.  When
 * err is supplied, check err->message even on success.  It is empty or
 * carries a cleanup notice beginning "published; " with no rule.
 *
 * A killed writer can leave an incomplete file or a second name for the
 * published file under "<path>.staging-*".  Check the destination before
 * retrying.  There is no guarantee for network filesystems or power loss.
 *
 * Identity.  A file_id and revision identify one artifact by the
 * producers' convention only.  The library refuses collisions it can see
 * locally (an occupied path, the pairs compared within one call) and keeps
 * no registry: it does not check global identity.  Whoever declares an
 * identity on a new study, or a model, is responsible for it.
 */
#ifndef GAMUT_EXCHANGE_H
#define GAMUT_EXCHANGE_H

#include "gamut/gamut.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Enough bytes for any name or units string and its NUL. */
#define GAMUT_EXCHANGE_NAME_SIZE 256
/* Enough bytes for any long name or method, or for any category of a
 * label or label axis, and its NUL.  A file of version 3.0 holds none longer
 * than a name. */
#define GAMUT_EXCHANGE_LONG_NAME_SIZE 1025
/* Of a description. */
#define GAMUT_EXCHANGE_DESCRIPTION_SIZE 4097
#define GAMUT_EXCHANGE_CATEGORY_SIZE 4097
/* Enough bytes for any metadata string and its NUL. */
#define GAMUT_EXCHANGE_TEXT_SIZE 65536

/* The collections of a study, for gamut_exchange_count and _find. */
enum {
  GAMUT_EXCHANGE_SUPPORTS = 1,
  GAMUT_EXCHANGE_QUANTITIES = 2,
  GAMUT_EXCHANGE_CORRESPONDENCES = 3,
  GAMUT_EXCHANGE_AXES = 4,
  GAMUT_EXCHANGE_ROW_LABELS = 5,
  GAMUT_EXCHANGE_MESH_LABELS = 6,
  GAMUT_EXCHANGE_FRAMES = 7
};

/* The kinds of a fixed axis, for gamut_exchange_axis. */
enum { GAMUT_EXCHANGE_COORDINATES = 1, GAMUT_EXCHANGE_LABELS = 2, GAMUT_EXCHANGE_INDEX = 3 };

/* What a dimension of a quantity is, for gamut_exchange_quantity_dimension:
 * rows, sites or cells of a fixed or moving support, a fixed axis, or sampled
 * sites or cells of a changing support, packed in row order. */
enum {
  GAMUT_EXCHANGE_ROW_DIMENSION = 1,
  GAMUT_EXCHANGE_SITE_DIMENSION = 2,
  GAMUT_EXCHANGE_AXIS_DIMENSION = 3,
  GAMUT_EXCHANGE_SAMPLE_DIMENSION = 4,
  GAMUT_EXCHANGE_CELL_DIMENSION = 5,
  GAMUT_EXCHANGE_CELL_SAMPLE_DIMENSION = 6
};

/* What varies between rows: nothing, the sites themselves, or only
 * their positions. Query the kind with gamut_exchange_support_info. */
enum {
  GAMUT_EXCHANGE_FIXED_SUPPORT = 1,
  GAMUT_EXCHANGE_CHANGING_SUPPORT = 2,
  GAMUT_EXCHANGE_MOVING_SUPPORT = 3,
  GAMUT_EXCHANGE_POSITION_FIELD_SUPPORT = 4
};

/* Why a quantity's value is missing, one uint8 code per value
 * (SPEC.md 2.6).  A missing value is NaN; a present one is finite.  The set
 * is closed: any other code is refused (X12).  GAMUT_EXCHANGE_UNSPECIFIED
 * says the value is certainly missing and gives no cause, as for a result
 * migrated from a gamut/1 NaN; it is never inferred from a row status.
 * GAMUT_EXCHANGE_NOT_APPLICABLE says that the run has nothing there that could
 * have a value, such as the force in a bolt of a design without bolts.  A file for
 * Gamut 3.0 cannot hold it. */
enum {
  GAMUT_EXCHANGE_PRESENT = 0,
  GAMUT_EXCHANGE_NOT_OBSERVED = 1,
  GAMUT_EXCHANGE_FAILED = 2,
  GAMUT_EXCHANGE_WITHHELD = 3,
  GAMUT_EXCHANGE_UNSPECIFIED = 4,
  GAMUT_EXCHANGE_NOT_APPLICABLE = 5
};

typedef struct gamut_exchange gamut_exchange;

/* The format the calls of this header write, "gamut/2", the value of the
 * root attribute format.  A static string.  gamut_format gives gamut/1's. */
GAMUT_API const char* gamut_exchange_format(void);

/* Options of one call, each a key and a value as text.  A new version adds
 * keys, never members.  The calls ending in _with take them; NULL gives the
 * defaults.
 *
 * for_reader   for gamut_exchange_repack alone: "3.0", for a receiver that still
 *              has Gamut 3.0, or "3.1", the latest and the default.  A file for 3.0
 *              has no compression or checksums and the size limits of SPEC.md
 *              section 9.3, and what it cannot hold is refused or left out with a remark
 * compression  "0" to "9": the gzip level of a new file, "4" by default and
 *              "0" for none
 * check        "as_read", the default: opening checks what the file declares,
 *              and each value is checked before it is returned (SPEC.md
 *              section 4.1); or "all": opening checks every rule for every
 *              value and brings the study into memory
 * memory       the bytes that values read from a file may take together,
 *              by default half the computer's memory or 3 GiB, whichever
 *              is greater.  Caller buffers are outside that budget.
 *              A file of version 3.0 has limits of its own instead
 * title, license, references, source: where two studies are joined, the text of the
 *              joined file.  Needed where the added study has another than the
 *              study it is added to; other calls refuse them
 * fill_missing_results "1": append and create_revision may join studies
 *              with different declared floating-point result columns.
 *              Missing columns get NaN and GAMUT_EXCHANGE_UNSPECIFIED.
 *              "0" (default) requires matching columns.
 * marking      output marking for a revision, late results, append or
 *              prediction request. Must be nonblank. Without a choice
 *              all inputs must agree, including on absence.
 * marking_from take the marking of a named input instead: base or batch
 *              for a revision, base or results for late results, model
 *              or query for a request. For append see gamut_append_files_with.
 * use_model_constants "1": gamut_exchange_prepare_request_with takes the contract's
 *              constants, and the supports and axes of results, where the query
 *              states others; "0", the default, refuses such a query (P2)
 * strict       "1": refuse an unresolved comparison in a join (R7), or
 *              a request such as one with an input outside its bounds (P2).
 *              "0", the default, reports it. See SPEC 6 and 8. */
typedef struct gamut_exchange_options gamut_exchange_options;
GAMUT_API int gamut_exchange_options_new(gamut_exchange_options** out, gamut_error* err);
GAMUT_API int gamut_exchange_options_set(gamut_exchange_options* o, const char* key,
                                         const char* value, gamut_error* err);
GAMUT_API void gamut_exchange_options_release(gamut_exchange_options* o);

/* Join remarks. On append, create_revision_with and add_results, pass
 * NULL to omit the list, or a pointer to receive the comparisons and
 * explicit choices of this call. On failure *remarks is NULL. On success
 * release the list with gamut_strings_free, even if it is empty. Marking
 * notices and a successful publication's cleanup notice are separate.
 *
 * Like gamut_append_files. With gamut/2, marking_from is "destination",
 * "source" for a single source, or "source:N" for the Nth source from 1.
 * The selected input must carry a marking. Do not also give marking.
 * fill_missing_results, strict and remarks are for gamut/2 only. */
GAMUT_API int gamut_append_files_with(const char* dst_path, const char* const* src_paths,
                                     int64_t count, const gamut_exchange_options* options,
                                     int64_t* rows_added, gamut_strings** remarks, gamut_error* err);

/* The readers gamut_exchange_identify selects.  Both gamut/1 kinds use
 * gamut_open.  A gamut/2 prediction is a study: check
 * gamut_exchange_attribution_view after opening it.  4 named an earlier
 * model layout and is never reported or reused. */
enum {
  GAMUT_EXCHANGE_V1_DATA = 1,
  GAMUT_EXCHANGE_V1_MODEL = 2,
  GAMUT_EXCHANGE_STUDY = 3,        /* gamut_exchange_open */
  GAMUT_EXCHANGE_CONTRACT = 5      /* gamut_exchange_open_contract */
};

/* Selects the one reader for the file at path from its root declarations:
 * format "gamut/1" with its kind gives GAMUT_EXCHANGE_V1_DATA or _V1_MODEL;
 * format "gamut/2" gives GAMUT_EXCHANGE_STUDY or, for a model contract,
 * GAMUT_EXCHANGE_CONTRACT.  Any other format, none, or a root that
 * declares no one reader fails, and *reader is then 0.  The file is not
 * validated, and its values and model numbers are not read, so the
 * selected reader can still refuse it.  The file is
 * not opened for that reader; the caller calls it.  A gamut/1 root queues
 * its usual portion marking notice.  A gamut/2 study or contract gives the
 * same notice when it is opened (gamut_set_marking_notice), once per file
 * and process. */
GAMUT_API int gamut_exchange_identify(const char* path, int* reader, gamut_error* err);

/* An empty study: no rows, supports, quantities, correspondences or
 * metadata. */
GAMUT_API int gamut_exchange_new(gamut_exchange** out, gamut_error* err);
/* Releases a study; NULL is ignored. */
GAMUT_API void gamut_exchange_release(gamut_exchange* s);

/* --- Building ------------------------------------------------------------
 * Each piece is checked as it is added, by the validation that writing and
 * reading use; a refused piece leaves the study as it was.
 *
 * Counts and bytes given below as limits are those of a file for Gamut 3.0
 * (SPEC.md section 5).  Version 3.1 has none of them (section 5.1): there a
 * label can have any number of categories, of 1 to 4096 bytes and of any
 * spelling, and a study any number of axes, labels, sites and values.  They
 * are checked when the file is written.  The builder
 * checks counts before copying arrays and counts replacement rows in
 * place of the old rows.  A study read from a file is refused, with no
 * rule.  A prediction is refused (P7). */

/* key: "file_id" (1 to 255 bytes), "references" (1 to 65488 bytes),
 * "title", "license", "source", "note" or "marking" (1 to 65496 bytes
 * each), or "computed_from_version_id", which marks a study without file_id
 * as results for the rows of the study of that version id (SPEC.md 6.4), or
 * "derived_from_version_ids", the version ids of the files that a study was
 * made from, such as the family of shapes of a sweep, joined by "/", or,
 * on the layout of a model, "trained_on_version_ids", the version ids of the
 * studies it was trained on, joined by "/"; value NULL removes it.
 *
 * A new file of a study without file_id gets a random one, and revision 1
 * when it has none, so that it can be revised and asked about later. */
GAMUT_API int gamut_exchange_set_text(gamut_exchange* s, const char* key, const char* value,
                                      gamut_error* err);
/* A name for people, 1 to 1024 bytes of UTF-8 without control characters,
 * for the support, axis, quantity, label, correspondence or frame `name`: "L/D"
 * for a quantity named lift_to_drag.  It need not be unique, and nothing
 * refers to it.  NULL removes it.  *length is its length in bytes without
 * the NUL, 0 when there is none. */
GAMUT_API int gamut_exchange_set_long_name(gamut_exchange* s, const char* name,
                                              const char* long_name, gamut_error* err);
/* What the same objects are, in words, 1 to 4096 bytes of UTF-8: a sign
 * convention, the reference of a pressure, a coordinate frame, what an
 * average or a standard deviation was taken over.  A request compares those
 * of the model and the query (gamut_exchange_request_remarks).  NULL removes
 * one.  Otherwise as for a long name. */
GAMUT_API int gamut_exchange_set_description(gamut_exchange* s, const char* name,
                                             const char* description, gamut_error* err);
/* A public note has a key and one value. kind selects the member to
 * read. TEXT takes a non-NULL string, which may be empty. The other
 * members are ignored. A key never sets file metadata such as marking. */
enum {
  GAMUT_EXCHANGE_NOTE_TEXT = 1,
  GAMUT_EXCHANGE_NOTE_INT64 = 2,
  GAMUT_EXCHANGE_NOTE_FLOAT64 = 3
};
typedef struct gamut_exchange_note {
  const char* key;
  int kind;
  const char* text;
  int64_t integer;
  double real;
} gamut_exchange_note;

/* The notes that the caller gives a file that joins two studies, as an option of the
 * call: each is added to those of the study, or takes the place of its note with that
 * key.  Needed where the added file has one that the study lacks or has with another
 * value.  Replaces what was given before. */
GAMUT_API int gamut_exchange_options_set_notes(gamut_exchange_options* o,
                                               const gamut_exchange_note* notes, int64_t count,
                                               gamut_error* err);

/* Replace the whole set, or clear it with count zero. Duplicate keys
 * are refused. A refusal leaves all previous entries in place. */
GAMUT_API int gamut_exchange_set_notes(gamut_exchange* s, const gamut_exchange_note* notes,
                                       int64_t count, gamut_error* err);
/* Enumerate by key in UTF-8 byte order, starting at zero. Only key,
 * kind and the selected value are written. GAMUT_EXCHANGE_NAME_SIZE
 * holds any key and GAMUT_EXCHANGE_TEXT_SIZE any text. */
GAMUT_API int gamut_exchange_note_count(const gamut_exchange* s, int64_t* count, gamut_error* err);
GAMUT_API int gamut_exchange_note_at(const gamut_exchange* s, int64_t index, char* key,
                                     size_t key_size, int* kind, char* text, size_t text_size,
                                     int64_t* integer, double* real, gamut_error* err);

/* The revision (>= 1, needs file_id) and, when has_parent is nonzero, the
 * direct parent revision this study derives from (1 <= parent < revision). */
GAMUT_API int gamut_exchange_set_revision(gamut_exchange* s, int64_t revision, int has_parent,
                                          int64_t parent_revision, gamut_error* err);
/* The row IDs, nonnegative and unique; set before any quantity other than a
 * constant, moving or changing support, or row label is added, and not replaced
 * afterwards. */
GAMUT_API int gamut_exchange_set_rows(gamut_exchange* s, const int64_t* ids, int64_t n,
                                      gamut_error* err);
/* The _nd functions take an explicit coordinate count per site (1, 2 or
 * 3), including for an empty support. Points have shape [n_sites, dimensions]
 * in C order, with one unit for all coordinates. The short forms that
 * omit the dimensions argument take exactly two coordinates per site.
 * Reading with a different count fails before any output is written.
 *
 * A support of n_sites sites, possibly none: nonnegative unique site IDs,
 * and n_point_values = dimensions x n_sites coordinates in site order.
 * The short form takes (x, y) per site.
 * Every number written is finite and not netCDF's default double fill
 * value. */
GAMUT_API int gamut_exchange_add_support(gamut_exchange* s, const char* name, const char* units,
                                         const int64_t* site_ids, int64_t n_sites,
                                         const double* points, int64_t n_point_values,
                                         gamut_error* err);
GAMUT_API int gamut_exchange_add_support_nd(
    gamut_exchange* s, const char* name, const char* units, int64_t dimensions,
    const int64_t* site_ids, int64_t n_sites, const double* points, int64_t n_point_values,
    gamut_error* err);
/* Set the rows first. One set of site IDs, with absolute positions
 * [n_instances, n_sites, dimensions] in C order. Each row selects a
 * zero-based catalog position. Instances have unique IDs and may be
 * selected repeatedly or left unused. A non-NULL group names an existing
 * group label. In this case each instance ID is a dictionary code and
 * each row must select the ID given by its code. Fields still have one
 * value set per row, including rows that share positions. */
GAMUT_API int gamut_exchange_add_moving_support(
    gamut_exchange* s, const char* name, const char* units, int64_t dimensions,
    const int64_t* instance_ids, int64_t n_instances, const int64_t* site_ids, int64_t n_sites,
    const double* points, int64_t n_point_values, const int64_t* selectors, int64_t n_selectors,
    const char* group, gamut_error* err);
/* Add cells once to an existing support that is not changing. Each cell has a local ID
 * and a VTK type. Its ordered site IDs are node_ids[offsets[i]..offsets[i+1])
 * in this support, regardless of their positions in site_ids. Supply
 * n_cells > 0, n_types = n_cells and n_offsets = n_cells + 1. */
GAMUT_API int gamut_exchange_set_cells(
    gamut_exchange* s, const char* support, const int64_t* cell_ids, int64_t n_cells,
    const uint8_t* types, int64_t n_types, const int64_t* offsets, int64_t n_offsets,
    const int64_t* node_ids, int64_t n_node_ids, gamut_error* err);
/* --- Changing supports (SPEC.md section 2.9) -------------------------------
 * A changing support is a catalog of point sets, its instances, from which
 * each row selects one.  A node quantity on it holds, for each row in row
 * order, the sites its instance holds in catalog order, then its fixed
 * axes: the packed shape [samples, A1, ..., Ak], the first dimension a
 * GAMUT_EXCHANGE_SAMPLE_DIMENSION named after the support, of extent the
 * sites selected over all rows (n_samples), the last axis fastest. Node
 * fields share one set of row offsets. Cell fields share their own.
 * Supports vary independently. A selector is a position in
 * the catalog; the instance ID identifies the geometry, and a site ID has
 * meaning within its instance alone.  Equal lengths or IDs never relate two
 * instances or two supports, and a changing support is never read as a
 * fixed one: the calls that describe fixed supports refuse it, and it has
 * no correspondences, models or predictions.
 * gamut_exchange_support_info, _support_catalog and _support_selection
 * write no output unless the request is valid and every requested output
 * fits.
 *
 * gamut_exchange_add_changing_support adds one once the rows are set.
 * This call supplies no reasons for missing instances.  The catalog has
 * n_instances unique nonnegative instance IDs in catalog order;
 * n_geometry = n_instances + 1 offsets, 0 first, strictly increasing to
 * n_sites, instance k holding the sites [geometry[k], geometry[k + 1]), at
 * least one. Concatenate site_ids and points (dimensions x n_sites values)
 * in catalog order. Every instance has the same coordinate count and units.
 * Site IDs are nonnegative and unique within each instance. They can
 * recur in another instance. A row need never select a particular
 * instance. An empty catalog needs zero rows.
 * selectors holds one zero-based catalog position per row (n_selectors =
 * the number of rows), repeats allowed.  The row offsets, rows + 1 entries
 * from 0, are derived: row r's sites are samples [offsets[r], offsets[r +
 * 1]).  At most 2^24 stored sites (so instances) and 2^28 sampled sites.
 * Every count, and the bytes the four int64 vectors and the sites add
 * (X11), is checked before any array is read; structure is refused with
 * X13, IDs with X7. */
GAMUT_API int gamut_exchange_add_changing_support(
    gamut_exchange* s, const char* name, const char* units, const int64_t* instance_ids,
    int64_t n_instances, const int64_t* geometry, int64_t n_geometry, const int64_t* site_ids,
    int64_t n_sites, const double* points, int64_t n_point_values, const int64_t* selectors,
    int64_t n_selectors, gamut_error* err);
GAMUT_API int gamut_exchange_add_changing_support_nd(
    gamut_exchange* s, const char* name, const char* units, int64_t dimensions,
    const int64_t* instance_ids, int64_t n_instances, const int64_t* geometry, int64_t n_geometry,
    const int64_t* site_ids, int64_t n_sites, const double* points, int64_t n_point_values,
    const int64_t* selectors, int64_t n_selectors, gamut_error* err);
/* As above, with an optional group label. When group is non-NULL, each
 * selected instance ID must be the corresponding row's category code. */
GAMUT_API int gamut_exchange_add_changing_support_with_group(
    gamut_exchange* s, const char* name, const char* units, int64_t dimensions,
    const int64_t* instance_ids, int64_t n_instances, const int64_t* geometry, int64_t n_geometry,
    const int64_t* site_ids, int64_t n_sites, const double* points, int64_t n_point_values,
    const int64_t* selectors, int64_t n_selectors, const char* group, gamut_error* err);
/* Add cells to a changing support. instance_offsets partitions the catalog
 * in cell order. Supply one more boundary than instances, starting at zero
 * and ending at n_cells. An instance can have zero cells. Each cell ID and
 * ordered node ID is local to its instance. The n_cells + 1 entries of
 * offsets index node_ids across the whole catalog. */
GAMUT_API int gamut_exchange_set_changing_cells(
    gamut_exchange* s, const char* support, const int64_t* instance_offsets, int64_t n_boundaries,
    const int64_t* cell_ids, int64_t n_cells, const uint8_t* types, int64_t n_types,
    const int64_t* offsets, int64_t n_offsets, const int64_t* node_ids, int64_t n_node_ids,
    gamut_error* err);
/* support NULL or "": a scalar quantity, one value per row.  Otherwise a
 * node quantity on that support, rows x sites values in C order, or on a
 * changing support n_samples values.  Every value is present; a quantity
 * missing values is added with gamut_exchange_add_quantity_with_reasons. */
GAMUT_API int gamut_exchange_add_quantity(gamut_exchange* s, const char* name, const char* units,
                                          const char* support, const double* values,
                                          int64_t n_values, gamut_error* err);
/* A fixed numeric axis of n coordinates, possibly none, independent of rows
 * and supports: finite, unique, not netCDF's default double fill value,
 * kept in the caller's order; units are the coordinates'.  At most 2^24
 * coordinates, and 64 axes per study. */
GAMUT_API int gamut_exchange_add_coordinate_axis(gamut_exchange* s, const char* name,
                                                 const char* units, const double* coordinates,
                                                 int64_t n, gamut_error* err);
/* A fixed labeled axis of n labels, possibly none, kept in the caller's
 * order: unique, and in a file for 3.0 at most 256, each 1 to 64 bytes and a
 * legal name (so never holding '/').  A label axis has no units. */
GAMUT_API int gamut_exchange_add_label_axis(gamut_exchange* s, const char* name,
                                            const char* const* labels, int64_t n,
                                            gamut_error* err);
/* An ordered axis with positions 0 through n-1, no coordinates or labels. */
GAMUT_API int gamut_exchange_add_index_axis(gamut_exchange* s, const char* name,
                                            int64_t n, gamut_error* err);
/* A quantity with fixed axes.  Its dimensions are the rows; when support is
 * neither NULL nor "", that support's sites (for a changing support, the
 * one sampled-site dimension in place of both); then axes[0] to
 * axes[n_axes - 1], at most 8 different axes of the study.  values holds
 * the product of their extents in C order, the last dimension fastest;
 * the product of the nonzero extents is at most 2^28, even when another
 * extent is 0.  Without a support it is an array quantity.  With n_axes 0
 * this is gamut_exchange_add_quantity. */
GAMUT_API int gamut_exchange_add_quantity_on_axes(gamut_exchange* s, const char* name,
                                                  const char* units, const char* support,
                                                  const char* const* axes, int64_t n_axes,
                                                  const double* values, int64_t n_values,
                                                  gamut_error* err);
/* gamut_exchange_add_quantity_on_axes with a reason code per value:
 * reasons[k] is a GAMUT_EXCHANGE_* code for values[k].  n_reasons is 0
 * or n_values, checked before either array is read.  A missing value is NaN
 * (X12); a present one is finite and not netCDF's default double fill
 * value (X8).  With n_reasons 0, or every code GAMUT_EXCHANGE_PRESENT,
 * every value is present and the quantity holds no reasons. */
GAMUT_API int gamut_exchange_add_quantity_with_reasons(
    gamut_exchange* s, const char* name, const char* units, const char* support,
    const char* const* axes, int64_t n_axes, const double* values, int64_t n_values,
    const uint8_t* reasons, int64_t n_reasons, gamut_error* err);
/* Shape before supplying any values. Choose where the quantity lives.
 * A constant takes no support or axes. Row values have no support. Site
 * and cell values name a support, including when samples are packed.
 * The declaration is checked as for adding the quantity, without
 * reserving its name or changing the study. Recheck after any edits.
 *
 * In C order, roles[k] is a GAMUT_EXCHANGE_*_DIMENSION and extents[k]
 * its length. Axis dimensions follow axes in order. Either array may be
 * NULL. Each requested array must hold rank entries. Space for n_axes + 2
 * always suffices. A constant has rank zero and n_values one. No outputs
 * change on failure. */
enum {
  GAMUT_EXCHANGE_ROW_VALUES = 1,
  GAMUT_EXCHANGE_SITE_VALUES = 2,
  GAMUT_EXCHANGE_CELL_VALUES = 3,
  GAMUT_EXCHANGE_CONSTANT = 4
};
GAMUT_API int gamut_exchange_plan_quantity(
    gamut_exchange* s, const char* name, const char* units, const char* support,
    const char* const* axes, int64_t n_axes, int dtype, int association,
    int* roles, int64_t* extents, int64_t capacity, int64_t* rank, int64_t* n_values,
    gamut_error* err);

/* --- Typed quantities --------------------------------------------------------
 * A quantity's values have one element type, kept exactly: GAMUT_FLOAT64
 * (every call above), GAMUT_FLOAT32 or GAMUT_INT64, the codes of gamut.h.  No call converts
 * values from one type to another.  The calls that take or give double
 * values (gamut_exchange_add_quantity*, _write_values,
 * _quantity_values*, _quantity_block, _changing_block) work on float64
 * quantities only; asked for the values of another type they fail, with no
 * rule, and write nothing. Use gamut_exchange_quantity_info and
 * gamut_exchange_quantity_dimension for the shape of any quantity.
 *
 * gamut_exchange_add_typed_quantity adds a row or node quantity. A
 * support name always declares a node field. For cells, use
 * gamut_exchange_add_cell_quantity. The rules of
 * gamut_exchange_add_quantity_with_reasons apply with values pointing
 * to n_values elements of the C type named by dtype (double, float or
 * int64_t), read as that type.  dtype is
 * checked first; any other code, GAMUT_AS_GIVEN included, fails.  A present
 * floating value is finite and not netCDF's default fill value of its type
 * (X8); a missing one is NaN beside its nonzero code (X12).  An int64 value
 * is never netCDF's default int64 fill value, -9223372036854775806 (X8), and
 * is never missing: a nonzero code is refused (X12), and all-present codes
 * leave the quantity without reasons.  Every 64 bits of an int64 or float64
 * value, and the sign of a zero, are kept. */
GAMUT_API int gamut_exchange_add_typed_quantity(gamut_exchange* s, const char* name,
                                                const char* units, const char* support,
                                                const char* const* axes, int64_t n_axes,
                                                int dtype, const void* values, int64_t n_values,
                                                const uint8_t* reasons, int64_t n_reasons,
                                                gamut_error* err);
/* A field on the cells of a named support. On a fixed or moving support
 * use [rows, cells, A1, ..., Ak] in the order of gamut_exchange_cells.
 * On a changing support use [cell samples, A1, ..., Ak] in row order.
 * Element types, fixed axes, counts and missing reasons follow
 * gamut_exchange_add_typed_quantity. Cell fields are supplied whole.
 * Read shared cells with gamut_exchange_cell_block and changing cells
 * with gamut_exchange_changing_cell_block. Node calls refuse both. */
GAMUT_API int gamut_exchange_add_cell_quantity(
    gamut_exchange* s, const char* name, const char* units, const char* support,
    const char* const* axes, int64_t n_axes, int dtype, const void* values, int64_t n_values,
    const uint8_t* reasons, int64_t n_reasons, gamut_error* err);
/* --- Constants -----------------------------------------------------------------
 * A constant is one named value with units for the whole study (a reference
 * area, a fixed freestream value), never repeated per row.  It is a quantity
 * with no dimension: it shares the quantities' namespace, collection and
 * limits, and its units and element type follow the rules for quantities.
 * It has no support, fixed axes, missing value, input declaration or
 * relation.  It may be added before or after the rows are set.
 *
 * gamut_exchange_add_constant adds one.  dtype is GAMUT_FLOAT64,
 * GAMUT_FLOAT32 or GAMUT_INT64, checked first, and value points to one
 * element of that C type, read as that type and kept bit for bit: a
 * floating value finite and not netCDF's default fill value of its type, an
 * int64 not netCDF's default int64 fill value (X8).
 *
 * gamut_exchange_quantity_info identifies a constant: support "", *rank 0
 * and *n_values 1; every other quantity has rank 1 or more.  Read its type
 * with gamut_exchange_quantity_dtype and its value with
 * gamut_exchange_quantity_typed_values.  The calls that imply values per
 * row (gamut_exchange_quantity, _quantity_values,
 * _quantity_values_with_reasons and every block call) fail for a constant,
 * with no rule; it is never an input or an operation's result.  A revision requires the same constant, of the same type, units
 * and value bit for bit, in base and batch, and keeps its one value. */
GAMUT_API int gamut_exchange_add_constant(gamut_exchange* s, const char* name, const char* units,
                                          int dtype, const void* value, gamut_error* err);
/* --- Relations -----------------------------------------------------------------
 * A result may describe another quantity (gamut/2 section 2.5.4) by its
 * uncertainty or its partial derivative with respect to a scalar input.
 * The library checks the declaration and the sign of a present standard
 * deviation. It never infers a relation from names or computes the result.
 *
 * of names a scalar, array, node or cell quantity with the same association,
 * support (if any) and ordered fixed axes (X3).  It cannot be a constant or
 * a relation.  A statistic in a marked study can describe an input.  A
 * derivative describes a result.  In contracts and predictions both
 * quantities must be bound as results.
 * Exactly one of statistic and with_respect_to is given (X2):
 * - statistic "std" or "quantile" (X2) is an uncertainty, in the units of
 *   of (X9).  A present standard deviation is nonnegative (X7).
 *   A quantile gives q, its probability, above 0 and below 1
 *   (X7); has_q is nonzero for a quantile only (X2).  method, optional,
 *   says how it was obtained: 1 to 1024 bytes of UTF-8 on one line (X3),
 *   at most 255 in a file for 3.0.
 * - with_respect_to names a scalar input, a scalar quantity declaring a
 *   role (X3): a derivative, whose units are the producer's, not checked.
 *   It gives no q or method (X2).
 * The quantity carrying the relation is a scalar, array, node or cell quantity
 * declaring no role (X2).
 *
 * gamut_exchange_set_relation sets the relation of the quantity named
 * `quantity`, already in the study, replacing any it had: of, statistic,
 * method and with_respect_to NULL with has_q 0 clears it; a part given as
 * "" is refused (X2), never taken for NULL.  It is decided whole against
 * the study, including relations that name this quantity, and a refusal
 * leaves the study as it was.  Where a derivative is declared,
 * gamut_exchange_declare_input refuses to make its target an input or
 * remove the input role of its with_respect_to.  A revision requires
 * the same relation in base and batch (R3).
 *
 * gamut_exchange_quantity_relation describes the relation of quantity
 * `index`: *present is 1 when it has one, when of, statistic, method and
 * with_respect_to (GAMUT_EXCHANGE_NAME_SIZE bytes hold any but the method,
 * GAMUT_EXCHANGE_LONG_NAME_SIZE that; an undeclared part is "") and *has_q are filled, and q too when *has_q is 1; 0
 * otherwise, when every other output is left as it is.  Nothing is written
 * unless every requested string fits. */
GAMUT_API int gamut_exchange_set_relation(gamut_exchange* s, const char* quantity, const char* of,
                                          const char* statistic, const char* method, int has_q,
                                          double q, const char* with_respect_to,
                                          gamut_error* err);
GAMUT_API int gamut_exchange_quantity_relation(const gamut_exchange* s, int64_t index,
                                               int* present, char* of, size_t of_size,
                                               char* statistic, size_t statistic_size,
                                               char* method, size_t method_size, int* has_q,
                                               double* q, char* with_respect_to,
                                               size_t with_respect_to_size, gamut_error* err);

/* --- Declared precision --------------------------------------------------
 * Record the producer's BitRound mantissa count for a floating result.
 * This never rounds a value. Use 1 to 22 for float32 or 1 to 51 for
 * float64. Pass present = 0 to clear it. Failure leaves it unchanged.
 * The reader sets *present to 0 or 1 and writes *bits only if present. */
GAMUT_API int gamut_exchange_set_round_bits(gamut_exchange* s, const char* quantity,
                                            int present, int64_t bits, gamut_error* err);
GAMUT_API int gamut_exchange_quantity_round_bits(const gamut_exchange* s, int64_t index,
                                                 int* present, int64_t* bits, gamut_error* err);

/* --- Vector components ----------------------------------------------------
 * A field can name its vector and its component along a coordinate
 * axis ("x", "y" or "z"). A vector may be incomplete. Its fields
 * have the same support, site or cell location, ordered axes and units.
 * The axis must exist on that support and occur only once in the vector.
 * In a contract, bind the quantity name of each component.
 *
 * Set both strings on an existing field, or pass two NULLs to clear
 * the pair. An empty string is invalid. On failure nothing changes.
 * The reader reports *present = 0 and leaves both strings untouched
 * for a quantity without a component. Otherwise it sets *present = 1
 * and copies the requested strings if both fit.  It fails for a component along
 * another direction than x, y and z of the first three coordinates of its
 * support, such as one of a frame: gamut_exchange_quantity_frame_component
 * describes every component. */
GAMUT_API int gamut_exchange_set_component(gamut_exchange* s, const char* quantity,
                                           const char* vector, const char* axis, gamut_error* err);
GAMUT_API int gamut_exchange_quantity_component(const gamut_exchange* s, int64_t index,
                                                int* present, char* vector, size_t vector_size,
                                                char* axis, size_t axis_size, gamut_error* err);

/* --- Frames (SPEC.md sections 2.11 and 2.5.5) ----------------------------------
 * A frame is a named coordinate frame: an origin and three perpendicular axes,
 * right-handed.  It has no values.  Quantities and supports name it to say along
 * which axes a number is given and where points are.  The library checks what is
 * stated and converts nothing.  Frames need version 3.1 of the format.  A file for
 * 3.0 leaves them out, which the call that writes it reports.
 *
 * gamut_exchange_add_frame adds one.  Every part but the name is NULL where it is
 * not stated, and "" is refused (X2).  parent is the frame that the origin and the
 * axes are given in, and is needed with either (X2).  origin and the axes are each the
 * name of a vector, or "gamut_same" where it is that of the parent.  An origin is
 * the position of this frame's origin, along x, y and z of the parent as far as it is
 * known.  An axis is the direction of that axis, with all of x, y and z in the units
 * "1".  Their components are constants or have one value per row, and name the parent as
 * their frame (X3).  cylindrical_axis, "x", "y" or "z", is the axis that r and theta
 * are about.
 *
 * The parent and the vectors can be added after the frame, and are needed when the study
 * is written.  Quantities and supports name a frame that is there.  In each row an axis has the
 * length 1 and two axes are perpendicular, both within 0.002, and three are
 * right-handed (X7).  A row that misses a value of an axis is passed over for that axis.
 * This is checked as soon as an axis has its values, and again when the study is written.
 *
 * gamut_exchange_frame describes frame `index` (GAMUT_EXCHANGE_FRAMES for count and
 * find).  GAMUT_EXCHANGE_NAME_SIZE bytes hold any part, "" is one that is not stated,
 * and nothing is written unless every requested string fits. */
GAMUT_API int gamut_exchange_add_frame(gamut_exchange* s, const char* name, const char* parent,
                                       const char* origin, const char* x_axis,
                                       const char* y_axis, const char* z_axis,
                                       const char* cylindrical_axis, gamut_error* err);
GAMUT_API int gamut_exchange_frame(const gamut_exchange* s, int64_t index, char* name,
                                   size_t name_size, char* parent, size_t parent_size,
                                   char* origin, size_t origin_size, char* x_axis,
                                   size_t x_axis_size, char* y_axis, size_t y_axis_size,
                                   char* z_axis, size_t z_axis_size, char* cylindrical_axis,
                                   size_t cylindrical_axis_size, gamut_error* err);
/* The frame that the points of a support, of any kind, are in, and the names of their
 * coordinates in that frame, one for each in stored order, joined by "/": of x, y and z in
 * this order, such as "x/z", or r, alone or followed by the cylindrical axis of the frame,
 * such as "r/x".  Both NULL take the statement back.  No r is
 * negative (X7).  Fields on the support that are components and name no frame are
 * along these coordinates, by these names.
 *
 * The reader sets *present to 0 or 1 and fills both strings, which
 * GAMUT_EXCHANGE_NAME_SIZE bytes hold, only when it is 1. */
GAMUT_API int gamut_exchange_set_support_frame(gamut_exchange* s, const char* support,
                                               const char* frame, const char* coordinates,
                                               gamut_error* err);
GAMUT_API int gamut_exchange_support_frame(const gamut_exchange* s, int64_t index, int* present,
                                           char* frame, size_t frame_size, char* coordinates,
                                           size_t coordinates_size, gamut_error* err);
/* Along which direction of a frame a quantity of any kind is given: "x", "y", "z",
 * "r" or "theta", or one of them after a minus sign, as "-z" for a force that is
 * positive upward in a frame with z down.  Only fields are along r or theta (X3).
 * vector names the vector that it is a component of, or is NULL for one component by
 * itself.  The components of one vector have the same units, frame and reference values
 * and different directions.  The name of a vector with a frame is that of nothing else
 * in the study (X3).  With frame NULL this is gamut_exchange_set_component, and with all
 * three NULL it clears the component.  A quantity that describes another states
 * the direction and the frame of that one, or none (X2).
 *
 * gamut_exchange_quantity_frame_component describes the component of any quantity:
 * *present is 0 without one, when the strings are left as they are.  vector and frame
 * are "" where there is none.  A component without a frame is along a coordinate of
 * its support, and so in the support's frame where gamut_exchange_support_frame gives
 * one. */
GAMUT_API int gamut_exchange_set_frame_component(gamut_exchange* s, const char* quantity,
                                                 const char* vector, const char* frame,
                                                 const char* direction, gamut_error* err);
GAMUT_API int gamut_exchange_quantity_frame_component(const gamut_exchange* s, int64_t index,
                                                      int* present, char* vector,
                                                      size_t vector_size, char* frame,
                                                      size_t frame_size, char* direction,
                                                      size_t direction_size, gamut_error* err);

/* --- Reference values (SPEC.md section 2.5.8) ----------------------------------
 * Use a word from section 2.5.8, such as "area" or "moment_center", or prefix
 * a word of your own with "own_", as in "own_span". Each word names
 * a constant, a quantity with one value per row, or a vector of such values.
 * A constant refers only to constants (X3). A file for 3.0 leaves them out.
 *
 * gamut_exchange_set_reference_values replaces the whole set of the quantity, or of every
 * component of the vector, that `quantity` names, or clears it with n zero.  Where a
 * vector without a frame has the name of a quantity, the quantity is meant.  What
 * names names can be added later and is needed when the study is written.
 * The components of a vector have the same set (X3).  Coefficients that were divided by different
 * lengths are therefore quantities of their own, not one vector.
 *
 * gamut_exchange_reference_value gives entry `position` of quantity `index`, from 0, in
 * byte order of the words.  GAMUT_EXCHANGE_NAME_SIZE bytes hold either string. */
GAMUT_API int gamut_exchange_set_reference_values(gamut_exchange* s, const char* quantity,
                                                  const char* const* words,
                                                  const char* const* names, int64_t n,
                                                  gamut_error* err);
GAMUT_API int gamut_exchange_reference_value_count(const gamut_exchange* s, int64_t index,
                                                   int64_t* n, gamut_error* err);
GAMUT_API int gamut_exchange_reference_value(const gamut_exchange* s, int64_t index,
                                             int64_t position, char* word, size_t word_size,
                                             char* name, size_t name_size, gamut_error* err);

/* --- Input declarations --------------------------------------------------------
 * A quantity may declare that it is an explanatory input of the study: its
 * role is "design", "condition" or "time", optionally with a lower and an
 * upper limit.  Any quantity but a constant, of any element type and with no
 * missing value, declares one; a time is a scalar quantity, and an input
 * field needs version 3.1 of the format.  The limits
 * are finite, not netCDF's default double fill value, lower <= upper, and
 * kept bit for bit; they describe the input, and no value is checked
 * against them.  A quantity that declares nothing has no role and no limits.
 *
 * gamut_exchange_declare_input sets the declaration of the quantity named
 * `quantity`, already in the study, replacing any it had: role NULL
 * declares nothing, and then has_limits is 0; has_limits nonzero gives the
 * limits lower and upper, which are read only then.  A role of "" is
 * refused, never taken for NULL.  The whole declaration is decided before
 * the quantity changes (X2, X7, X8, X12); a refusal leaves it as it was.
 * A quantity with a run group (see Group links below) keeps the role
 * "time": a declaration without it is refused (X2), never applied with the
 * link dropped.  A role on a quantity that carries or is described by a
 * relation, or no role on a derivative's with_respect_to, is refused (see
 * Relations above).  It is a builder, refusing what the builders refuse.
 *
 * gamut_exchange_quantity_input describes the declaration of quantity
 * `index`: *declared is 1 when it has a role, when role (role_size bytes;
 * GAMUT_EXCHANGE_NAME_SIZE hold any) and *has_limits are filled, and lower
 * and upper too when *has_limits is 1; 0 otherwise, when every other output
 * is left as it is.  Nothing is written unless role fits. */
GAMUT_API int gamut_exchange_declare_input(gamut_exchange* s, const char* quantity,
                                           const char* role, int has_limits, double lower,
                                           double upper, gamut_error* err);
GAMUT_API int gamut_exchange_quantity_input(const gamut_exchange* s, int64_t index,
                                            int* declared, char* role, size_t role_size,
                                            int* has_limits, double* lower, double* upper,
                                            gamut_error* err);
/* --- Supplying a quantity in parts (SPEC.md section 2.8) -------------------
 * A quantity may be supplied in consecutive blocks.  The study holds its
 * values in memory exactly as gamut_exchange_add_quantity_with_reasons
 * would.  A study larger than memory is written with gamut_writer_rows of
 * gamut/study.h, which puts them into its file.
 *
 * gamut_exchange_begin_quantity declares a float64 row or, with a support
 * name, node quantity, checked as
 * gamut_exchange_add_quantity_with_reasons checks a declaration, and sets
 * *n_values to the number of values its dimensions hold, possibly 0.  It
 * is then pending: one per study, never readable.  Until
 * gamut_exchange_finish_quantity adds it or gamut_exchange_discard_quantity
 * drops it, every other call on the study fails with no rule and writes no
 * output: the study is not read, built, published, revised, or used as a
 * layout or query.  Releasing the study drops it too.
 *
 * gamut_exchange_write_values appends values [first, first + n_values) of
 * the whole quantity in C order, the last dimension fastest, regardless of
 * where rows begin.  first is the number of values written so far, and
 * the block holds 1 or more values and ends at or before *n_values.
 * reasons is NULL with n_reasons 0 for values all present, or holds one
 * code per value, as gamut_exchange_add_quantity_with_reasons takes them.
 * Every count and value is checked before anything changes.  A refused
 * block changes nothing, so the same or a corrected block may follow.
 *
 * gamut_exchange_finish_quantity adds the quantity once all *n_values
 * values are written, and fails, leaving it pending, otherwise (X5).  The
 * pending quantity is added only by this call. */
GAMUT_API int gamut_exchange_begin_quantity(gamut_exchange* s, const char* name,
                                            const char* units, const char* support,
                                            const char* const* axes, int64_t n_axes,
                                            int64_t* n_values, gamut_error* err);
GAMUT_API int gamut_exchange_write_values(gamut_exchange* s, int64_t first, const double* values,
                                          int64_t n_values, const uint8_t* reasons,
                                          int64_t n_reasons, gamut_error* err);
GAMUT_API int gamut_exchange_finish_quantity(gamut_exchange* s, gamut_error* err);
/* Drops the pending quantity; the study is as it was before
 * gamut_exchange_begin_quantity.  Fails when none is pending. */
GAMUT_API int gamut_exchange_discard_quantity(gamut_exchange* s, gamut_error* err);

/* Pair k claims that site from_sites[k] of from_support is site to_sites[k]
 * of to_support. */
GAMUT_API int gamut_exchange_add_correspondence(gamut_exchange* s, const char* name,
                                                const char* from_support, const char* to_support,
                                                const int64_t* from_sites, const int64_t* to_sites,
                                                int64_t n_pairs, gamut_error* err);

/* --- Row labels ------------------------------------------------------------
 * A row label gives each row one category of an ordered dictionary: codes[r]
 * is the zero-based position in categories of row r's category.  Every row
 * has a code and none is missing.  The dictionary holds unique entries, at
 * least one, in the caller's order, with the limits of a label axis's labels
 * in a file for 3.0.  role is "group",
 * "categorical", "design", "condition", "result", "split" or "status" (X2); a study holds at most one status
 * label (X2).  A label's name shares the one namespace of supports, axes,
 * quantities and correspondences.
 * The library gives no category a meaning and selects no row by one.
 *
 * dtype is the stored width of the codes, GAMUT_INT32 or GAMUT_INT64, and
 * the C type the codes buffer holds (int32_t or int64_t); any other code
 * fails first.  No code is converted to another width: reading the codes
 * takes the label's own dtype.  The byte limit (X11) counts 8 bytes per
 * code whatever the width, as the core holds them.
 *
 * gamut_exchange_add_row_label adds one once the rows are set, n_codes
 * being the number of rows (X5); the rows are not replaced afterwards.
 * Every count and the bytes are checked before any array is read, then
 * the whole label (X3 for names, X7 for an empty or repeated dictionary or
 * a code outside it, X11 past the limits).  A refusal leaves the study as
 * it was. */
GAMUT_API int gamut_exchange_add_row_label(gamut_exchange* s, const char* name, const char* role,
                                           const char* const* categories, int64_t n_categories,
                                           int dtype, const void* codes, int64_t n_codes,
                                           gamut_error* err);
/* Row label `index`: its name and role (GAMUT_EXCHANGE_NAME_SIZE bytes
 * hold either), *n_categories its dictionary's entries, *dtype its stored
 * width (GAMUT_INT32 or GAMUT_INT64) and *n_codes its codes, one per row.
 * Nothing is written unless both strings fit. */
GAMUT_API int gamut_exchange_row_label(const gamut_exchange* s, int64_t index, char* name,
                                       size_t name_size, char* role, size_t role_size,
                                       int64_t* n_categories, int* dtype, int64_t* n_codes,
                                       gamut_error* err);
/* The dictionary entry at `position` of row label `index`;
 * GAMUT_EXCHANGE_CATEGORY_SIZE bytes hold any.  *length is its length in bytes
 * without the NUL. */
GAMUT_API int gamut_exchange_row_label_category(const gamut_exchange* s, int64_t index,
                                                int64_t position, char* category,
                                                size_t category_size, size_t* length,
                                                gamut_error* err);
/* The codes of row label `index` in row order.  dtype names the type of the
 * caller's buffer and must be the label's own (gamut_exchange_row_label);
 * another fails.  codes, when not NULL, receives *n_codes elements of that
 * C type (capacity counted in elements).  Pass NULL for the count alone.
 * Nothing is written unless the type matches and the codes fit. */
GAMUT_API int gamut_exchange_row_label_codes(const gamut_exchange* s, int64_t index, int dtype,
                                             void* codes, int64_t capacity, int64_t* n_codes,
                                             gamut_error* err);

/* --- Mesh labels (SPEC.md section 2.10) ---------------------------------------
 * One code per stored site or cell, in catalog order for a changing
 * support. This holds even with no rows. dimension is GAMUT_EXCHANGE_SITE_DIMENSION or
 * GAMUT_EXCHANGE_CELL_DIMENSION. dtype is GAMUT_INT32 or GAMUT_INT64.
 * With n_categories 0, the codes are signed identifiers. Otherwise each
 * code is a zero-based position in the ordered dictionary. Neither form
 * carries a row role, units or missing reasons. */
GAMUT_API int gamut_exchange_add_mesh_label(
    gamut_exchange* s, const char* name, const char* support, int dimension,
    const char* const* categories, int64_t n_categories, int dtype, const void* codes,
    int64_t n_codes, gamut_error* err);
/* Query the support, dimension and width before requesting codes. Use
 * GAMUT_EXCHANGE_MESH_LABELS for count and find. Pass NULL for unwanted
 * outputs. Nothing is written unless the requested strings fit. */
GAMUT_API int gamut_exchange_mesh_label(
    const gamut_exchange* s, int64_t index, char* name, size_t name_size, char* support,
    size_t support_size, int* dimension, int64_t* n_categories, int* dtype,
    int64_t* n_codes, gamut_error* err);
/* One dictionary entry, as for gamut_exchange_row_label_category. */
GAMUT_API int gamut_exchange_mesh_label_category(
    const gamut_exchange* s, int64_t index, int64_t position, char* category,
    size_t category_size, size_t* length, gamut_error* err);
/* Codes in the declared type, in site or cell order. Requires the expected
 * support and dimension even if lengths match. capacity counts elements.
 * Pass NULL for codes to query the count. No output changes on failure. */
GAMUT_API int gamut_exchange_mesh_label_codes(
    const gamut_exchange* s, int64_t index, const char* support, int dimension, int dtype,
    void* codes, int64_t capacity, int64_t* n_codes, gamut_error* err);

/* --- Group links -------------------------------------------------------------
 * Two optional links name a row label of the role "group" (X3 for any other
 * name, "" included): the study's generalisation group, and the run group of
 * a time input, a scalar quantity declaring the role "time" (X2 for any
 * other quantity).  They are claims the producer records; the library
 * selects, splits or weighs no row by them.  Each is set or cleared whole:
 * label NULL clears it, and a refusal leaves the study as it was.  Both are
 * builders, refusing what the builders refuse.  A revision requires the
 * same links in base and batch (R3). A prediction holds neither (P7).
 *
 * The getters set *present to 1 and fill label when the link is set, and
 * *present to 0, leaving label as it is, otherwise.  Nothing is written
 * unless label fits. */
GAMUT_API int gamut_exchange_set_generalisation_group(gamut_exchange* s, const char* label,
                                                      gamut_error* err);
GAMUT_API int gamut_exchange_get_generalisation_group(const gamut_exchange* s, int* present,
                                                      char* label, size_t label_size,
                                                      gamut_error* err);
/* The run group of the quantity named `quantity`. */
GAMUT_API int gamut_exchange_set_run_group(gamut_exchange* s, const char* quantity,
                                           const char* label, gamut_error* err);
/* The run group of quantity `index`. */
GAMUT_API int gamut_exchange_quantity_run_group(const gamut_exchange* s, int64_t index,
                                                int* present, char* label, size_t label_size,
                                                gamut_error* err);

/* --- Files ---------------------------------------------------------------- */

/* Publishes the study as a new file at path (see New files above).  A
 * success may report in err->message what could not be tidied away. */
GAMUT_API int gamut_exchange_create(const gamut_exchange* s, const char* path, gamut_error* err);
GAMUT_API int gamut_exchange_create_with(const gamut_exchange* s, const char* path,
                                         const gamut_exchange_options* options, gamut_error* err);
/* Opens a study.  Its file stays open until the study is released, and is not
 * opened again by its path.  Every call reads
 * what it returns from the file and checks it first, with what it depends
 * on.  A value that fails is never returned.  A failure of the file is
 * reported again to every later call that needs the same object, while
 * other objects can still be read.  A failure to fit the memory budget (V2)
 * and a wrong request have no such effect.  After a failed read the buffers
 * for values and reasons hold what they held or no value: NaN or netCDF's
 * default int64 fill value, each with code 4.  Calls that
 * return a whole array bring it into memory only when it fits the budget;
 * the block calls fill the caller's arrays and take a bounded buffer besides.
 *
 * With the option check "all", and for every file of version 3.0, the whole
 * file is checked and read into memory first, and closed. */
GAMUT_API int gamut_exchange_open(const char* path, gamut_exchange** out, gamut_error* err);
GAMUT_API int gamut_exchange_open_with(const char* path, const gamut_exchange_options* options,
                                       gamut_exchange** out, gamut_error* err);
/* Checks every rule for every value of a study, also of one whose values are
 * larger than memory.  0 says the study is valid.  V2 says
 * that a budget stopped it before it was decided.  *all in
 * gamut_exchange_checked is 1 once this has succeeded, and for every study in
 * memory. */
GAMUT_API int gamut_exchange_validate(gamut_exchange* s, gamut_error* err);
GAMUT_API int gamut_exchange_checked(const gamut_exchange* s, int* all, gamut_error* err);

/* --- Revisions (SPEC.md section 6) ----------------------------------------
 * Writes to a new file at path revision `revision` of base: base's rows
 * and then batch's, with base's file_id, note, keyed notes, description
 * and, by default, marking. The base's revision is below `revision` and becomes the
 * parent. A base without file_id gets a new one and counts as revision 1.  The batch's own identity is left behind.  It has
 * no conflicting note. Differences in keyed notes or marking require an
 * explicit choice in the options (R2). A title, license,
 * references or source that differs from base's is settled by the option of that name (R2). Supply new row IDs and the same supports,
 * axes, quantities (unless fill_missing_results applies), input declarations, run groups, relationships,
 * vector components, reference values, declared precision, correspondences, row
 * labels (role), frames and generalisation group (rules R1 to R4).  A frame or a
 * reference value that only one of the two states is a difference (R3).  Categories are matched
 * by name: the revision has base's and then those that only batch has, and the codes
 * of batch are written as theirs.  Match stable sites and cells by local ID in
 * any order, keeping the base order.  Each cell must have the same type
 * and ordered site IDs (R3).  Repeat each mesh label with the same
 * declaration and the same code at each site or cell ID (R3).
 * Moving and changing supports repeat the group link, if any. Append
 * new instances in batch order and translate selectors by instance ID.
 * A shared instance keeps the same positions by site ID. On a changing
 * support match sites, cells and mesh label codes within each shared
 * instance. Values and reasons follow the resulting local site or cell
 * order. Where only one of the two says that a quantity is a result, or
 * whether a category was set or found, the new file says it too, and the
 * call reports that. See SPEC.md section 6.1. Neither input changes.
 * The file is published as every new file is (see New files
 * above).  On success *appended, when not NULL, is the number of rows
 * batch added; it is not set otherwise. */
GAMUT_API int gamut_exchange_create_revision(const gamut_exchange* base,
                                             const gamut_exchange* batch, int64_t revision,
                                             const char* path, int64_t* appended,
                                             gamut_error* err);
GAMUT_API int gamut_exchange_create_revision_with(const gamut_exchange* base,
                                                  const gamut_exchange* batch, int64_t revision,
                                                  const char* path,
                                                  const gamut_exchange_options* options,
                                                  int64_t* appended, gamut_strings** remarks, gamut_error* err);

/* --- Adding results (SPEC.md section 6.4) ---------------------------------
 * Results that arrive after their study: writes revision `revision` of base
 * to a new file at path, with what another study, `results`, holds
 * for rows of base.  It adds quantities that base lacks and fills in values
 * that base is missing.  Nothing that base holds changes, and no row is
 * added.
 *
 * Rows are joined by row ID, instances, sites and cells by theirs.  Inputs,
 * labels, constants and geometry that both hold are equal (R3), except a
 * status label, where base's stands.  A value that base has already may be
 * given again with the same bits; another is refused (R6).
 *
 * That the two belong together is shown by computed_from_version_id
 * (gamut_exchange_set_text) in results, the version id of base or of an ancestor
 * that held every supplied row. Otherwise, including an id in added_version_ids,
 * assume_same_study must be nonzero. It cannot override an ancestor's row count
 * or a disagreement in the values (R5, R6).
 *
 * missing_reason, a GAMUT_EXCHANGE_* reason code, says why a new quantity
 * misses the rows of base that results lack; 0 where results have them all.
 * status_rows and status_categories, n_status each, give rows of results
 * another category of base's status label; NULL and 0 for none.  Look at the
 * status of the rows filled in: a row can still say it failed.
 *
 * A new quantity brings its frame and its reference values, with constants that base
 * lacks.  Nothing is added to what base says of a frame, a support or a quantity (R3).
 * A new row label has the role "result" and every row of base (R5).  A row
 * whose shape base has in part, on a support whose positions are fields, is
 * completed by a results file that gives all of its positions (R5).
 *
 * *added is the number of values base did not have, *repeated that of the
 * values given again, and *compared that of the inputs and row labels
 * (other than of the roles status and result) that both hold, which agree. With none compared, only the row IDs say that a
 * result is in its row. */
GAMUT_API int gamut_exchange_add_results(const gamut_exchange* base,
                                         const gamut_exchange* results, int64_t revision,
                                         const char* path, int assume_same_study, int missing_reason,
                                         const int64_t* status_rows,
                                         const char* const* status_categories, int64_t n_status,
                                         const gamut_exchange_options* options, int64_t* added,
                                         int64_t* repeated, int64_t* compared,
                                         gamut_strings** remarks, gamut_error* err);

/* --- Repacking (SPEC.md section 3.3) -------------------------------------
 * Reads the study or model at from, checks every value and writes it again
 * to a new file at to, as this library stores it: to restore a file that
 * netCDF, xarray, h5py or h5repack saved, to compress a file of version 3.0,
 * or with the option for_reader to write one for a reader that still has it.
 * Copying a conforming marked file keeps its version id, even with different
 * compression.  A marked copy of an unmarked file or one recovered from
 * other storage gets a new id.  A copy for 3.0 has no version id.  Check
 * the notice for declarations that the copy leaves out (section 2.4.1).
 *
 * Another program's file may use any storage and form of text that section
 * 3.3 lists.  Where nothing in it shows whether every value of an array was
 * written, the call is refused (X5) and names those arrays.  complete names
 * the ones you know to be complete, n_complete of them: a quantity, label or
 * other array of the file, or model data by its path in the file. */
GAMUT_API int gamut_exchange_repack(const char* from, const char* to,
                                    const char* const* complete, int64_t n_complete,
                                    const gamut_exchange_options* options, gamut_error* err);

/* --- Inspecting -----------------------------------------------------------
 * Collections are indexed from 0, in the order in which the producer added
 * their members.  A file of version 3.0 does not hold that order, and lists
 * them in byte order of the names. */

GAMUT_API int gamut_exchange_count(const gamut_exchange* s, int what, int64_t* n,
                                   gamut_error* err);
/* The index of the named member of a collection; failure when it has none. */
GAMUT_API int gamut_exchange_find(const gamut_exchange* s, int what, const char* name,
                                  int64_t* index, gamut_error* err);
/* *present is 1 when the key is set; *length is its length in bytes
 * without the NUL (0 when absent).  Beside the keys of
 * gamut_exchange_set_text: "format_version", "3.0" or "3.1"; "version_id",
 * the id the library gave the file (SPEC.md 2.4.1); "added_version_ids", of
 * the files whose rows or results went into a revision; "ancestor_row_counts";
 * "ancestor_version_ids",
 * those of the versions it grew from, the newest first, joined by "/"; and
 * in a prediction "model_version_id" and "query_version_id", of a source
 * that has one. */
GAMUT_API int gamut_exchange_get_text(const gamut_exchange* s, const char* key, char* value,
                                      size_t size, size_t* length, int* present,
                                      gamut_error* err);
GAMUT_API int gamut_exchange_get_revision(const gamut_exchange* s, int* has_revision,
                                          int64_t* revision, int* has_parent,
                                          int64_t* parent_revision, gamut_error* err);
/* *n is the number of rows; ids, when not NULL, needs capacity >= *n. */
GAMUT_API int gamut_exchange_rows(const gamut_exchange* s, int64_t* ids, int64_t capacity,
                                  int64_t* n, gamut_error* err);
/* A fixed support only, without the cells that it may have:
 * gamut_exchange_cells gives those. For a catalog of positions or changing
 * sites, use gamut_exchange_support_info to choose the reader. */
GAMUT_API int gamut_exchange_support(const gamut_exchange* s, int64_t index, char* name,
                                     size_t name_size, char* units, size_t units_size,
                                     int64_t* n_sites, gamut_error* err);
/* Query the coordinate count per site of any support. */
GAMUT_API int gamut_exchange_support_dimensions(
    const gamut_exchange* s, int64_t index, int64_t* dimensions, gamut_error* err);
/* Fixed sites only. Allocate n_sites IDs and dimensions x n_sites values.
 * Use _nd for any width, or the short form for two coordinates per site. */
GAMUT_API int gamut_exchange_support_sites(const gamut_exchange* s, int64_t index,
                                           int64_t* site_ids, int64_t ids_capacity,
                                           double* points, int64_t points_capacity,
                                           gamut_error* err);
GAMUT_API int gamut_exchange_support_sites_nd(
    const gamut_exchange* s, int64_t index, int64_t dimensions, int64_t* site_ids,
    int64_t ids_capacity, double* points, int64_t points_capacity, gamut_error* err);
/* Both counts are zero if there are no cells. These two calls require
 * shared connectivity. For instance-local cells use changing_cell_info
 * and changing_cells. */
GAMUT_API int gamut_exchange_cell_counts(const gamut_exchange* s, int64_t index, int64_t* n_cells,
                                          int64_t* n_node_ids, gamut_error* err);
/* For a support with cells, allocate n_cells IDs and types, n_cells + 1
 * offsets and n_node_ids site IDs. Pass NULL for any unwanted output. */
GAMUT_API int gamut_exchange_cells(
    const gamut_exchange* s, int64_t index, int64_t* cell_ids, int64_t ids_capacity,
    uint8_t* types, int64_t types_capacity, int64_t* offsets, int64_t offsets_capacity,
    int64_t* node_ids, int64_t nodes_capacity, gamut_error* err);
/* Optional group link on a support. When absent, *has_group is zero and
 * the name buffer is untouched. */
GAMUT_API int gamut_exchange_support_group(const gamut_exchange* s, int64_t index, int* has_group,
                                           char* group, size_t group_size, gamut_error* err);
/* Stored cells and references, then the number of cells sampled across
 * all rows, on a changing support. An empty catalog can declare cells
 * (*has_cells = 1) or omit them entirely (*has_cells = 0). */
GAMUT_API int gamut_exchange_changing_cell_info(
    const gamut_exchange* s, int64_t index, int* has_cells, int64_t* n_cells,
    int64_t* n_node_ids, int64_t* n_samples, gamut_error* err);
/* Copy the catalog with its boundaries (n_instances + 1). As in
 * gamut_exchange_set_changing_cells, offsets has n_cells + 1 entries.
 * Only instance_offsets is required. No output changes on failure. */
GAMUT_API int gamut_exchange_changing_cells(
    const gamut_exchange* s, int64_t index, int64_t* instance_offsets, int64_t boundaries_capacity,
    int64_t* cell_ids, int64_t ids_capacity, uint8_t* types, int64_t types_capacity,
    int64_t* offsets, int64_t offsets_capacity, int64_t* node_ids, int64_t nodes_capacity,
    gamut_error* err);
/* Any support: *kind is GAMUT_EXCHANGE_FIXED_SUPPORT, _MOVING_SUPPORT,
 * _CHANGING_SUPPORT or _POSITION_FIELD_SUPPORT. *n_sites counts site IDs.
 * Moving supports have *n_instances sets of positions on these sites and zero packed samples.
 * For a changing support *n_instances is the catalog's
 * length and *n_samples the sites its rows select in total, the first
 * extent of each of its node fields. Use gamut_exchange_changing_cell_info
 * for cell samples. Both counts are zero for the other two kinds. */
GAMUT_API int gamut_exchange_support_info(const gamut_exchange* s, int64_t index, char* name,
                                          size_t name_size, char* units, size_t units_size,
                                          int* kind, int64_t* n_instances, int64_t* n_sites,
                                          int64_t* n_samples, gamut_error* err);
/* A moving support only. Use the counts above, the coordinate width
 * from gamut_exchange_support_dimensions and one selector per row.
 * Capacities count individual elements. Either omit an output (NULL)
 * or allow room for the whole vector. If no group is named, *has_group
 * is 0 and the group buffer is untouched. */
GAMUT_API int gamut_exchange_moving_support(
    const gamut_exchange* s, int64_t index, int64_t dimensions, int64_t* instance_ids,
    int64_t instances_capacity, int64_t* site_ids, int64_t sites_capacity,
    double* points, int64_t points_capacity, int64_t* selectors, int64_t selectors_capacity,
    int* has_group, char* group, size_t group_size, gamut_error* err);
/* A changing support's catalog, as gamut_exchange_add_changing_support takes
 * it: instance_ids needs n_instances, geometry n_instances + 1, site_ids
 * n_sites and points dimensions x n_sites (2 x n_sites without _nd). A fixed
 * support fails. */
GAMUT_API int gamut_exchange_support_catalog(const gamut_exchange* s, int64_t index,
                                             int64_t* instance_ids, int64_t instances_capacity,
                                             int64_t* geometry, int64_t geometry_capacity,
                                             int64_t* site_ids, int64_t sites_capacity,
                                             double* points, int64_t points_capacity,
                                             gamut_error* err);
GAMUT_API int gamut_exchange_support_catalog_nd(
    const gamut_exchange* s, int64_t index, int64_t dimensions, int64_t* instance_ids,
    int64_t instances_capacity, int64_t* geometry, int64_t geometry_capacity, int64_t* site_ids,
    int64_t sites_capacity, double* points, int64_t points_capacity, gamut_error* err);
/* The rows of a changing support whose IDs row_ids holds, in that order,
 * each once; n_rows 0 selects none.  instance_ids (capacity >= n_rows)
 * receives the ID of the instance each row selects, whose sites are that
 * instance's in the catalog.  row_offsets (capacity >= n_rows + 1)
 * receives 0, then each row's sampled sites added.  *n_samples is the last
 * offset.  A fixed or moving support fails.  This describes geometry only, and
 * serves supports that hold no quantity. Always split field values by the
 * offsets returned with them. A cell field has its own offsets. */
GAMUT_API int gamut_exchange_support_selection(const gamut_exchange* s, int64_t index,
                                               const int64_t* row_ids, int64_t n_rows,
                                               int64_t* instance_ids, int64_t ids_capacity,
                                               int64_t* row_offsets, int64_t offsets_capacity,
                                               int64_t* n_samples, gamut_error* err);
/* A scalar (support "") or a node quantity of [rows, sites] on a fixed
 * or moving support. Other shapes and cell fields fail. For all quantities use
 * gamut_exchange_quantity_info. */
GAMUT_API int gamut_exchange_quantity(const gamut_exchange* s, int64_t index, char* name,
                                      size_t name_size, char* units, size_t units_size,
                                      char* support, size_t support_size, int64_t* n_values,
                                      gamut_error* err);
/* All values of a float64 row or dense node quantity, in C order. Use
 * gamut_exchange_quantity_values_with_reasons if any may be missing.
 * Both calls refuse cell fields and fields on changing supports.
 * See gamut_exchange_quantity_dimension for the block readers. */
GAMUT_API int gamut_exchange_quantity_values(const gamut_exchange* s, int64_t index,
                                             double* values, int64_t capacity, gamut_error* err);
/* Values and reasons for a float64 row or dense node quantity, in C order,
 * each needing the quantity's n_values: a missing value is NaN beside its
 * nonzero code; a quantity with every value present gives every code 0.
 * *n_missing is the number of missing values.  values may be NULL, and
 * reasons may be NULL unless reading values with missing entries.
 * Nothing is written unless both requested arrays fit. */
GAMUT_API int gamut_exchange_quantity_values_with_reasons(const gamut_exchange* s, int64_t index,
                                                          double* values,
                                                          int64_t values_capacity,
                                                          uint8_t* reasons,
                                                          int64_t reasons_capacity,
                                                          int64_t* n_missing, gamut_error* err);
/* The element type of any quantity: GAMUT_FLOAT64, GAMUT_FLOAT32 or
 * GAMUT_INT64. */
GAMUT_API int gamut_exchange_quantity_dtype(const gamut_exchange* s, int64_t index, int* dtype,
                                            gamut_error* err);
/* Values and reasons for a constant, row or dense node quantity of any
 * type.  dtype names the type of the caller's values buffer and must be the
 * quantity's own (gamut_exchange_quantity_dtype); another fails, so no value
 * is converted or read as another type.  values receives n_values elements
 * of that C type (double, float or int64_t) as stored, values_capacity
 * counted in elements.  *n_values is the quantity's number of values,
 * *n_missing its missing ones (never any for int64).  Pass NULL for values
 * and reasons to read the counts. Cell fields and quantities on changing
 * supports require their own block calls.  Nothing is written unless the type
 * matches and every requested output fits. */
GAMUT_API int gamut_exchange_quantity_typed_values(const gamut_exchange* s, int64_t index,
                                                   int dtype, void* values,
                                                   int64_t values_capacity, uint8_t* reasons,
                                                   int64_t reasons_capacity, int64_t* n_values,
                                                   int64_t* n_missing, gamut_error* err);
/* Any quantity: support is "" for constants and row quantities. *rank
 * counts the dimensions (at most 10), including all fixed axes. On a
 * changing support a single sample dimension replaces the row and site
 * or cell dimensions. *n_values is the product of the extents. Only a
 * constant has *rank 0 and one value. */
GAMUT_API int gamut_exchange_quantity_info(const gamut_exchange* s, int64_t index, char* name,
                                           size_t name_size, char* units, size_t units_size,
                                           char* support, size_t support_size, int64_t* rank,
                                           int64_t* n_values, gamut_error* err);
/* Dimension d of a quantity, 0 <= d < rank: what it is (a
 * GAMUT_EXCHANGE_*_DIMENSION), its name ("row", the support's or the
 * axis's) and its extent. For fields the following dimension names the
 * support and identifies the reader. Each role has prefix GAMUT_EXCHANGE_.
 *
 * Support         Field   d  Role                   Block reader
 * changing        node    0  SAMPLE_DIMENSION       gamut_exchange_typed_block
 * changing        cell    0  CELL_SAMPLE_DIMENSION  gamut_exchange_changing_cell_block
 * any other       node    1  SITE_DIMENSION         gamut_exchange_typed_block
 * any other       cell    1  CELL_DIMENSION         gamut_exchange_cell_block
 *
 * For changing fields, the extent counts the selected sites or cells
 * across all rows. Pass the support name when reading their blocks. */
GAMUT_API int gamut_exchange_quantity_dimension(const gamut_exchange* s, int64_t index,
                                                int64_t d, int* role, char* name,
                                                size_t name_size, int64_t* extent,
                                                gamut_error* err);

/* Positions [start, start + count) of the non-row dimension named
 * `dimension`, as gamut_exchange_quantity_dimension names it. */
typedef struct gamut_exchange_span {
  const char* dimension;
  int64_t start;
  int64_t count;
} gamut_exchange_span;

/* A block of a row quantity or a node field on fixed or moving sites,
 * with its reason codes.  Its rows are those whose IDs row_ids holds, in
 * that order, each once.  n_rows 0 selects none.  Supply at most one span
 * per non-row dimension, in any order.  Omitted dimensions are read in
 * full.  The block keeps the quantity's rank and dimension order, even for
 * empty and singleton selections. For cells and changing supports see
 * the reader list at gamut_exchange_quantity_dimension.
 *
 * extents receives one entry per dimension.  Obtain the rank from
 * gamut_exchange_quantity_info.  *n_values is the product of the extents.
 * *n_missing counts missing values in the block.  values and reasons are
 * in C order.  Outputs may be NULL except that reading values requires
 * a reason buffer if the block contains missing entries.  Pass NULL for
 * both arrays to get the shape before allocating them.
 * Nothing is written unless the selection is valid and every requested
 * output fits. */
GAMUT_API int gamut_exchange_quantity_block(const gamut_exchange* s, int64_t index,
                                            const int64_t* row_ids, int64_t n_rows,
                                            const gamut_exchange_span* spans, int64_t n_spans,
                                            int64_t* extents, int64_t extents_capacity,
                                            double* values, int64_t values_capacity,
                                            uint8_t* reasons, int64_t reasons_capacity,
                                            int64_t* n_values, int64_t* n_missing,
                                            gamut_error* err);
/* A float64 node field on a changing support, with the segmentation of
 * its own rows.  The arguments and outputs are gamut_exchange_quantity_block's,
 * with support after index and instance_ids and row_offsets after reasons.
 *
 * support names the changing support the caller expects the quantity on;
 * any other support, even one of identical counts, or none
 * (NULL or "") fails before anything is read or written.  Each selected
 * row brings all its sampled sites, in the request's order, so extents[0]
 * is their total; the sample dimension takes no span, and a span of a
 * fixed axis leaves the offsets as they are.
 *
 * instance_ids (capacity >= n_rows) receives the ID of the instance each
 * requested row selects; row_offsets (capacity >= n_rows + 1) receives 0
 * and then each row's sampled sites added, so row k occupies positions
 * [row_offsets[k], row_offsets[k + 1]) of the sample dimension and
 * row_offsets[n_rows] == extents[0].  Both come from the selection that
 * copies the values, never from another call.  Requesting values or
 * reasons requires row_offsets and, when n_rows > 0, instance_ids.
 * For the shape alone pass NULL for values, reasons, instance_ids and
 * row_offsets. For the row boundaries and IDs alone supply row_offsets
 * and instance_ids and pass NULL for values and reasons. With n_rows 0
 * the offsets are {0} and extents[0] is 0. The trailing axes remain.
 *
 * Values need their reasons when the block misses any.  Every count,
 * capacity and pointer is decided before any output, counts and extents
 * included, is written.  Of a study read from a file the values are checked,
 * and missing ones counted, as they are read: a failure then leaves no value,
 * NaN or netCDF's default int64 fill value with code 4, in the buffers. */
GAMUT_API int gamut_exchange_changing_block(
    const gamut_exchange* s, int64_t index, const char* support, const int64_t* row_ids,
    int64_t n_rows, const gamut_exchange_span* spans, int64_t n_spans, int64_t* extents,
    int64_t extents_capacity, double* values, int64_t values_capacity, uint8_t* reasons,
    int64_t reasons_capacity, int64_t* instance_ids, int64_t ids_capacity, int64_t* row_offsets,
    int64_t offsets_capacity, int64_t* n_values, int64_t* n_missing, gamut_error* err);
/* Select row or node values in the quantity's native type. Give NULL support and
 * no instance or offset buffers for a dense block, or the expected support
 * name and the same buffers as gamut_exchange_changing_block for a changing
 * one. dtype is GAMUT_FLOAT64, GAMUT_FLOAT32 or GAMUT_INT64. A values
 * buffer must have the quantity's declared dtype. Capacities count elements. */
GAMUT_API int gamut_exchange_typed_block(
    const gamut_exchange* s, int64_t index, const char* support, const int64_t* row_ids,
    int64_t n_rows, const gamut_exchange_span* spans, int64_t n_spans, int64_t* extents,
    int64_t extents_capacity, int dtype, void* values, int64_t values_capacity, uint8_t* reasons,
    int64_t reasons_capacity, int64_t* instance_ids, int64_t ids_capacity, int64_t* row_offsets,
    int64_t offsets_capacity, int64_t* n_values, int64_t* n_missing, gamut_error* err);
/* A typed block of a cell field on a changing support. Use this field's
 * row offsets, in cell samples, with the returned instance IDs. As for
 * changing sites, select complete rows and optionally span fixed axes.
 * Both segmentation buffers are required when copying values or reasons
 * (zero rows still needs the single zero offset). */
GAMUT_API int gamut_exchange_changing_cell_block(
    const gamut_exchange* s, int64_t index, const char* support, const int64_t* row_ids,
    int64_t n_rows, const gamut_exchange_span* spans, int64_t n_spans, int64_t* extents,
    int64_t extents_capacity, int dtype, void* values, int64_t values_capacity, uint8_t* reasons,
    int64_t reasons_capacity, int64_t* instance_ids, int64_t ids_capacity, int64_t* row_offsets,
    int64_t offsets_capacity, int64_t* n_values, int64_t* n_missing, gamut_error* err);
/* A typed block of a cell field on the expected fixed or moving support. Select
 * rows by ID. A span naming support selects cells by position. The
 * remaining spans select fixed axes as in gamut_exchange_typed_block.
 * Values and missing reasons have the same shape. Pass NULL for values
 * and reasons to query extents. No output changes on failure, except when
 * reading a file fails: extents and counts may then be set, and the values
 * hold no value, as gamut_exchange_changing_block says. Do not use the
 * reasons of a failed call. */
GAMUT_API int gamut_exchange_cell_block(
    const gamut_exchange* s, int64_t index, const char* support, const int64_t* row_ids,
    int64_t n_rows, const gamut_exchange_span* spans, int64_t n_spans, int64_t* extents,
    int64_t extents_capacity, int dtype, void* values, int64_t values_capacity, uint8_t* reasons,
    int64_t reasons_capacity, int64_t* n_values, int64_t* n_missing, gamut_error* err);
/* A fixed axis: GAMUT_EXCHANGE_COORDINATES, _LABELS or _INDEX. Only
 * coordinates have units. *length gives the number of positions. The positions
 * of an index axis are 0 to *length - 1: asking for its length checks that the
 * file has them. */
GAMUT_API int gamut_exchange_axis(const gamut_exchange* s, int64_t index, char* name,
                                  size_t name_size, int* kind, char* units, size_t units_size,
                                  int64_t* length, gamut_error* err);
/* A coordinate axis's coordinates in order; capacity >= length.  A label
 * axis fails. */
GAMUT_API int gamut_exchange_axis_coordinates(const gamut_exchange* s, int64_t index,
                                              double* coordinates, int64_t capacity,
                                              gamut_error* err);
/* The label at `position` of a label axis; GAMUT_EXCHANGE_CATEGORY_SIZE bytes
 * hold any.  *length is its length in bytes without the NUL.  A coordinate
 * axis fails. */
GAMUT_API int gamut_exchange_axis_label(const gamut_exchange* s, int64_t index, int64_t position,
                                        char* label, size_t label_size, size_t* length,
                                        gamut_error* err);
GAMUT_API int gamut_exchange_correspondence(const gamut_exchange* s, int64_t index, char* name,
                                            size_t name_size, char* from_support,
                                            size_t from_size, char* to_support, size_t to_size,
                                            int64_t* n_pairs, gamut_error* err);
GAMUT_API int gamut_exchange_correspondence_pairs(const gamut_exchange* s, int64_t index,
                                                  int64_t* from_sites, int64_t* to_sites,
                                                  int64_t capacity, gamut_error* err);

/* --- Model contracts (SPEC.md section 7) ---------------------------------
 * Operations bind quantities declared using the same builders as a study.
 * Fields can share fixed supports.
 *
 * Direction.  An operation's inputs are what it takes and its results what
 * it gives; apart from constants, which are never bound, every quantity is
 * one or the other, taken by at least one operation or given by exactly
 * one, never both.  A row role (gamut_exchange_declare_input) describes a
 * row input: a scalar or array quantity with a role, and limits, is an
 * input, and one without a role is a result.  Whether a field is an input or
 * a result is read from the bindings alone, by finding its name in some
 * operation's inputs or results; one that is an input can have a role with
 * limits from version 3.1 on.  A row label is
 * an input, of the role "categorical", "design" or "condition".
 *
 * Input order belongs to the operation.  Results and outputs are paired by
 * position; outputs are the keys the application uses for those results.
 * repr is descriptive text or NULL.  numbers is a data dictionary
 * (gamut.h), never an evaluator.  Here its arrays may also be GAMUT_UINT8,
 * raw bytes kept exactly; a gamut/1 model file refuses them.  A NULL
 * dictionary on input means an empty dictionary. */
typedef struct {
  const char* name;
  const char* type;
  const char* repr;
  const char* const* inputs;
  int64_t n_inputs;
  const char* const* results;
  const char* const* outputs;
  int64_t n_outputs;
  const gamut_tree* numbers;
} gamut_exchange_operation;

/* layout has zero rows and no identity of its own. Its metadata, including
 * the marking and notes, belongs to the model. Read file_id and revision
 * from this view. With has_parent = 0, parent_revision is ignored. */
typedef struct {
  const gamut_exchange* layout;
  const char* file_id;
  int64_t revision;
  int has_parent;
  int64_t parent_revision;
  const gamut_exchange_operation* operations;
  int64_t n_operations;
} gamut_exchange_contract_spec;

typedef struct gamut_exchange_contract gamut_exchange_contract;

GAMUT_API int gamut_exchange_create_contract(const gamut_exchange_contract_spec* spec,
                                             const char* path, gamut_error* err);
GAMUT_API int gamut_exchange_create_contract_with(const gamut_exchange_contract_spec* spec,
                                                  const char* path,
                                                  const gamut_exchange_options* options,
                                                  gamut_error* err);
GAMUT_API int gamut_exchange_open_contract(const char* path, gamut_exchange_contract** out,
                                           gamut_error* err);
/* A model is always read whole, whatever the option check says. */
GAMUT_API int gamut_exchange_open_contract_with(const char* path,
                                                const gamut_exchange_options* options,
                                                gamut_exchange_contract** out, gamut_error* err);
/* On success *out and everything it points to, including the layout and
 * trees, belong to c. They are read-only and valid until c is released.
 * Release only c. Operations and result names are in name order. To copy
 * the entire model, pass *out unchanged to gamut_exchange_create_contract. */
GAMUT_API int gamut_exchange_contract_view(const gamut_exchange_contract* c,
                                           const gamut_exchange_contract_spec** out,
                                           gamut_error* err);
GAMUT_API void gamut_exchange_contract_release(gamut_exchange_contract* c);

/* --- Predictions from a model contract (SPEC.md sections 7.4 and 8) -------
 * A prediction is made in two steps, and the application computes between
 * them.  The library computes nothing.
 *
 * gamut_exchange_prepare_request checks a request to apply every operation
 * of c to the rows of query named in rows, in that order, for a result
 * identified as result_id, revision result_revision, and returns it in
 * *out (NULL on failure).  Each input an operation takes is found in query
 * by name (P2). A row input may omit its role and limits. Those supplied
 * must agree. Each quantity has the same element type and units, on the
 * same support when present, with the same site IDs in order and the same
 * cells, and the same points on a fixed one; on the same axes, with the same positions in
 * order.  A component is along the same direction of the same frame.  What both say of
 * a frame, or of what an input was made with, is the same (P2), and what only one of them
 * says is a remark.  Match a row label by category name.  Each requested
 * row needs a category in the contract and uses its code there.  Sites,
 * cells and axis positions stay in order.  Query results can be inputs,
 * but never supply the answers.  The whole query is checked first.
 * It has a file_id and revision, and the
 * pair is not the contract's (P1). When markings differ, choose the
 * prediction's marking in the options (P4).
 * Each row is a row of query, requested once, at least one (P3), with every
 * input value present (P8).  result_id is neither source's file_id (P5).
 * The result's size is within the format's limits (X11).
 *
 * The request is a snapshot that owns everything it holds.  It stays valid
 * after c and query are released and is never changed by a call.  Read
 * what an evaluator needs of the contract, such as the points of a result's
 * support, labels, axes and each operation's input order, output keys and
 * numbers, from gamut_exchange_contract_view before releasing c.  A request
 * is used by one thread at a time. */

/* One dimension of a result: a GAMUT_EXCHANGE_*_DIMENSION, the name
 * gamut_exchange_quantity_dimension gives it, and its extent. */
typedef struct {
  int role;
  const char* name;
  int64_t extent;
} gamut_exchange_dimension;

/* One result's answer.  result names a result the contract declares, never
 * an operation's output key, which results may share.  dimensions holds its
 * rank dimensions in order, the rows first.  entities holds its n_entities
 * site IDs, or cell IDs for a cell result, in the support's order, and is
 * NULL with n_entities 0 for a row result.  dtype is GAMUT_FLOAT64,
 * GAMUT_FLOAT32 or GAMUT_INT64, and values points to n_values elements of
 * that C type in C order, the product of the extents. */
typedef struct {
  const char* result;
  const char* units;
  const gamut_exchange_dimension* dimensions;
  int64_t rank;
  const int64_t* entities;
  int64_t n_entities;
  int dtype;
  int64_t n_values;
  const void* values;
} gamut_exchange_answer;

/* What a request holds.  inputs is the selected study: the requested rows,
 * the marking, each input with the contract's declaration and the query's
 * values for those rows, the supports, axes and labels they use, and the
 * contract's constants.  It has no identity.  Inspect it as any study; it
 * is read-only and is never released on its own.  rows are its row IDs.
 * answers describes each result, in the contract layout's order, as an
 * answer gives it, with values NULL.  The identities are the contract's,
 * the query's and the result's. */
typedef struct {
  const gamut_exchange* inputs;
  const int64_t* rows;
  int64_t n_rows;
  const gamut_exchange_answer* answers;
  int64_t n_answers;
  const char* model_id;
  int64_t model_revision;
  const char* query_id;
  int64_t query_revision;
  const char* result_id;
  int64_t result_revision;
} gamut_exchange_request_info;

typedef struct gamut_exchange_request gamut_exchange_request;

GAMUT_API int gamut_exchange_prepare_request(const gamut_exchange_contract* c,
                                             const gamut_exchange* query, const int64_t* rows,
                                             int64_t n_rows, const char* result_id,
                                             int64_t result_revision,
                                             gamut_exchange_request** out, gamut_error* err);
GAMUT_API int gamut_exchange_prepare_request_with(const gamut_exchange_contract* c,
                                                  const gamut_exchange* query,
                                                  const int64_t* rows, int64_t n_rows,
                                                  const char* result_id, int64_t result_revision,
                                                  const gamut_exchange_options* options,
                                                  gamut_exchange_request** out, gamut_error* err);
/* Remark k of the request, from 0, or NULL after the last, a sentence each.
 * First what the option use_model_constants accepted: a constant, or a support or axis
 * that only results use, that is another in the query.  Then what the option
 * strict refuses (P2): an input outside its bounds, a reference shape, a long
 * name or a description that is another in the query or that only the query
 * gives. The request also reports what only the contract describes,
 * independent results with different declarations, unused categorical
 * labels and the contract's note. These do not prevent a prediction.
 * Comparisons with computed values are reported at publication.
 * Last how many of the requested
 * rows have each category of the query's status label, if it has one.
 * All but the last are also given to the function of
 * gamut_set_marking_notice, by default on standard error, when the request is
 * made.  The text belongs to r. */
GAMUT_API const char* gamut_exchange_request_remark(const gamut_exchange_request* r, int64_t k);
/* On success *out and everything it points to belong to r.  They are
 * read-only and valid until r is released. */
GAMUT_API int gamut_exchange_request_view(const gamut_exchange_request* r,
                                          const gamut_exchange_request_info** out,
                                          gamut_error* err);
/* What the application says of the prediction in words, such as the program
 * that computed it: key "title", "license", "source", "references" or "note";
 * value NULL removes it.  Notes as gamut_exchange_set_notes takes them.  Each
 * prediction published from this request has them.  A file for Gamut 3.0
 * cannot, and is refused (P7). */
GAMUT_API int gamut_exchange_request_set_text(gamut_exchange_request* r, const char* key,
                                              const char* value, gamut_error* err);
GAMUT_API int gamut_exchange_request_set_notes(gamut_exchange_request* r,
                                               const gamut_exchange_note* notes, int64_t count,
                                               gamut_error* err);
/* Writes the application's answers as a new study file at path.  rows are
 * the request's row IDs in its order.  answers holds one answer per result
 * in any order: copy the request's descriptions and point each values at
 * the data.  Every count is checked against the format's limits before the
 * array it describes is read (X11).  Then, before any value is read: the
 * rows (P9); each answer names a result once, with its units, dtype,
 * dimensions in order (role, name and extent each), entity IDs in order and
 * value count (P9); every result is answered (P9).  Then every value is
 * present: finite and not netCDF's default fill value of its type (P6).
 * Nothing is converted, reordered, reshaped or filled in.
 *
 * The study: identity result_id, revision result_revision, no parent; the
 * request's inputs, then the supports and axes only results use and the
 * answers, each in the contract layout's order; and an attribution naming
 * the contract's and the query's file_id and revision and every operation's
 * binding.  The attribution is the application's claim, which no reader
 * verifies.  The file is published as every new file is (see New files
 * above).  A refusal leaves the request as it was, so the answers may be
 * corrected and published again. */
GAMUT_API int gamut_exchange_publish_prediction(const gamut_exchange_request* r,
                                                const int64_t* rows, int64_t n_rows,
                                                const gamut_exchange_answer* answers,
                                                int64_t n_answers, const char* path,
                                                gamut_error* err);
GAMUT_API int gamut_exchange_publish_prediction_with(const gamut_exchange_request* r,
                                                     const int64_t* rows, int64_t n_rows,
                                                     const gamut_exchange_answer* answers,
                                                     int64_t n_answers, const char* path,
                                                     const gamut_exchange_options* options,
                                                     gamut_error* err);
/* Releases a request and its view; NULL is ignored. */
GAMUT_API void gamut_exchange_request_release(gamut_exchange_request* r);

/* What a prediction from a contract claims about its making: the
 * contract's and the query's file_id and revision, and each operation's
 * binding in name order, with repr and numbers NULL, which a prediction
 * does not carry. */
typedef struct {
  const char* model_id;
  int64_t model_revision;
  const char* query_id;
  int64_t query_revision;
  const gamut_exchange_operation* operations;
  int64_t n_operations;
} gamut_exchange_attribution;

/* *out is NULL for a study that is not a prediction.  For a prediction it
 * points to its attribution, which belongs to s, read-only and valid until
 * s is released.  Reading refuses an attribution that names the same
 * file_id and revision for the contract and the query (P1). */
GAMUT_API int gamut_exchange_attribution_view(const gamut_exchange* s,
                                              const gamut_exchange_attribution** out,
                                              gamut_error* err);

#ifdef __cplusplus
}
#endif

#endif /* GAMUT_EXCHANGE_H */
