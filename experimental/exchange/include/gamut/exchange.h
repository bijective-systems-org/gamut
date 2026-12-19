/* Experimental: the gamut-draft/2 coupled-study exchange slice
 * (experimental/exchange/SPEC.md).  Built only with
 * GAMUT_EXPERIMENTAL_EXCHANGE=ON, never installed, and not part of the
 * stable interface of gamut.h: the draft format and these functions will
 * change without notice.
 *
 * Conventions are those of gamut.h: every function returning int returns 0
 * on success and nonzero on failure, when it fills *err if err is not NULL;
 * a refusal by the draft carries its rule ("X6") and the path of what it
 * refuses ("quantity/p").  No function keeps a pointer the caller passed.
 *
 * Buffers.  Every input array comes with its element count, and every
 * output array with its capacity in elements; nothing is read or written
 * beyond them, and counts are checked against the draft's limits before
 * any input is read.  An output string buffer of `size` bytes must hold the
 * string and its NUL; nothing is ever truncated: an output that does not
 * fit fails.  An output pointer may be NULL to skip that output.  Input
 * strings are UTF-8 and NUL-terminated within the draft's limits.
 *
 * A handle is an in-memory study.  Building one and reading one from a
 * file give the same thing; either may be inspected, extended and written
 * to a new file.  A handle is used by one thread at a time.  Creating and
 * opening files take turns with every call of gamut.h that reaches HDF5.
 */
#ifndef GAMUT_EXCHANGE_H
#define GAMUT_EXCHANGE_H

#include "gamut/gamut.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Enough bytes for any name or units string and its NUL. */
#define GAMUT_EXCHANGE_NAME_SIZE 256
/* Enough bytes for any metadata string and its NUL. */
#define GAMUT_EXCHANGE_TEXT_SIZE 65536

/* The collections of a study, for gamut_exchange_count and _find. */
enum {
  GAMUT_EXCHANGE_SUPPORTS = 1,
  GAMUT_EXCHANGE_QUANTITIES = 2,
  GAMUT_EXCHANGE_CORRESPONDENCES = 3
};

typedef struct gamut_exchange gamut_exchange;

/* The draft's wire marker, "gamut-draft/2".  A static string. */
GAMUT_API const char* gamut_exchange_format(void);

/* An empty study: no rows, supports, quantities, correspondences or
 * metadata. */
GAMUT_API int gamut_exchange_new(gamut_exchange** out, gamut_error* err);
/* Releases a study; NULL is ignored. */
GAMUT_API void gamut_exchange_release(gamut_exchange* s);

/* --- Building ------------------------------------------------------------
 * Each piece is checked as it is added, by the validation that writing and
 * reading use; a refused piece leaves the study as it was. */

/* key: "file_id" (1 to 255 bytes), "note" or "marking" (1 to 65496 bytes
 * each); value NULL removes it. */
GAMUT_API int gamut_exchange_set_text(gamut_exchange* s, const char* key, const char* value,
                                      gamut_error* err);
/* The revision (>= 1, needs file_id) and, when has_parent is nonzero, the
 * direct parent revision this study derives from (1 <= parent < revision). */
GAMUT_API int gamut_exchange_set_revision(gamut_exchange* s, int64_t revision, int has_parent,
                                          int64_t parent_revision, gamut_error* err);
/* The row IDs, nonnegative and unique; set before any quantity is added. */
GAMUT_API int gamut_exchange_set_rows(gamut_exchange* s, const int64_t* ids, int64_t n,
                                      gamut_error* err);
/* A support of n_sites sites, possibly none: nonnegative unique site IDs,
 * and n_point_values = 2 x n_sites coordinates, (x, y) per site, in units.
 * Every number written is finite and not netCDF's default double fill
 * value. */
GAMUT_API int gamut_exchange_add_support(gamut_exchange* s, const char* name, const char* units,
                                         const int64_t* site_ids, int64_t n_sites,
                                         const double* points, int64_t n_point_values,
                                         gamut_error* err);
/* support NULL or "": a scalar quantity, one value per row.  Otherwise a
 * node quantity on that support, rows x sites values in C order. */
GAMUT_API int gamut_exchange_add_quantity(gamut_exchange* s, const char* name, const char* units,
                                          const char* support, const double* values,
                                          int64_t n_values, gamut_error* err);
/* Pair k claims that site from_sites[k] of from_support is site to_sites[k]
 * of to_support. */
GAMUT_API int gamut_exchange_add_correspondence(gamut_exchange* s, const char* name,
                                                const char* from_support, const char* to_support,
                                                const int64_t* from_sites, const int64_t* to_sites,
                                                int64_t n_pairs, gamut_error* err);

/* --- Files ---------------------------------------------------------------- */

/* Writes the study to a new file at path; an existing file is never
 * replaced, and an incomplete file is removed. */
GAMUT_API int gamut_exchange_create(const gamut_exchange* s, const char* path, gamut_error* err);
/* Reads a whole file, checked against the draft, into a new study. */
GAMUT_API int gamut_exchange_open(const char* path, gamut_exchange** out, gamut_error* err);

/* --- Revisions (SPEC.md section 6) ----------------------------------------
 * Writes to a new file at path revision `revision` of base: base's rows
 * and then batch's, under base's file_id, note and marking, with base's
 * revision as its parent.  base has a file_id and a revision below
 * `revision`; batch has no file_id, revision, parent_revision or note, the
 * marking of base, rows none of which base has, and exactly the supports,
 * quantities and correspondences of base (rules R1 to R4).  Neither study
 * changes.  An existing file is never replaced, and on failure nothing is
 * left at path.  On success *appended, when not NULL, is the number of
 * rows batch added; it is not set otherwise.  A success whose staged copy
 * could not be tidied away afterwards still returns 0, and fills
 * err->message (with no rule) with what is left. */
GAMUT_API int gamut_exchange_create_revision(const gamut_exchange* base,
                                             const gamut_exchange* batch, int64_t revision,
                                             const char* path, int64_t* appended,
                                             gamut_error* err);

/* --- Inspecting -----------------------------------------------------------
 * Collections are indexed from 0; a study read from a file lists each in
 * byte order of the names. */

GAMUT_API int gamut_exchange_count(const gamut_exchange* s, int what, int64_t* n,
                                   gamut_error* err);
/* The index of the named member of a collection; failure when it has none. */
GAMUT_API int gamut_exchange_find(const gamut_exchange* s, int what, const char* name,
                                  int64_t* index, gamut_error* err);
/* *present is 1 when the key is set; *length is its length in bytes
 * without the NUL (0 when absent). */
GAMUT_API int gamut_exchange_get_text(const gamut_exchange* s, const char* key, char* value,
                                      size_t size, size_t* length, int* present,
                                      gamut_error* err);
GAMUT_API int gamut_exchange_get_revision(const gamut_exchange* s, int* has_revision,
                                          int64_t* revision, int* has_parent,
                                          int64_t* parent_revision, gamut_error* err);
/* *n is the number of rows; ids, when not NULL, needs capacity >= *n. */
GAMUT_API int gamut_exchange_rows(const gamut_exchange* s, int64_t* ids, int64_t capacity,
                                  int64_t* n, gamut_error* err);
GAMUT_API int gamut_exchange_support(const gamut_exchange* s, int64_t index, char* name,
                                     size_t name_size, char* units, size_t units_size,
                                     int64_t* n_sites, gamut_error* err);
/* site_ids needs n_sites, points 2 x n_sites. */
GAMUT_API int gamut_exchange_support_sites(const gamut_exchange* s, int64_t index,
                                           int64_t* site_ids, int64_t ids_capacity,
                                           double* points, int64_t points_capacity,
                                           gamut_error* err);
/* support is "" for a scalar quantity. */
GAMUT_API int gamut_exchange_quantity(const gamut_exchange* s, int64_t index, char* name,
                                      size_t name_size, char* units, size_t units_size,
                                      char* support, size_t support_size, int64_t* n_values,
                                      gamut_error* err);
GAMUT_API int gamut_exchange_quantity_values(const gamut_exchange* s, int64_t index,
                                             double* values, int64_t capacity, gamut_error* err);
GAMUT_API int gamut_exchange_correspondence(const gamut_exchange* s, int64_t index, char* name,
                                            size_t name_size, char* from_support,
                                            size_t from_size, char* to_support, size_t to_size,
                                            int64_t* n_pairs, gamut_error* err);
GAMUT_API int gamut_exchange_correspondence_pairs(const gamut_exchange* s, int64_t index,
                                                  int64_t* from_sites, int64_t* to_sites,
                                                  int64_t capacity, gamut_error* err);

#ifdef __cplusplus
}
#endif

#endif /* GAMUT_EXCHANGE_H */
