// Generated from include/gamut/study.h by generate.py; do not edit.
//
// One set of calls for a study of either format, one declaration per function
// of study.h, which documents each.

use std::os::raw::{c_char, c_int, c_void};

use crate::exchange::{gamut_exchange, gamut_exchange_options};
use crate::{gamut_error, gamut_file, gamut_strings, gamut_tree};

pub const GAMUT_TEXT: c_int = 0;
pub const GAMUT_MESH_OF_ALL: c_int = 0;
pub const GAMUT_MESH_OF_ROW: c_int = 1;
pub const GAMUT_MESH_OF_SHAPE: c_int = 2;
pub const GAMUT_MESH_REFERENCE: c_int = 3;

#[repr(C)]
pub struct gamut_study {
    _private: [u8; 0],
}

#[repr(C)]
pub struct gamut_writer {
    _private: [u8; 0],
}

#[link(name = "gamut3")]
extern "C" {
    pub fn gamut_study_open(path: *const c_char, options: *const gamut_exchange_options, out: *mut *mut gamut_study, err: *mut gamut_error) -> c_int;
    pub fn gamut_study_of(one: *const gamut_file, two: *const gamut_exchange, path: *const c_char, out: *mut *mut gamut_study, err: *mut gamut_error) -> c_int;
    pub fn gamut_study_close(s: *mut gamut_study);
    pub fn gamut_study_count_from(s: *mut gamut_study, first: c_int, err: *mut gamut_error) -> c_int;
    pub fn gamut_study_format(s: *const gamut_study) -> *const c_char;
    pub fn gamut_study_file(s: *const gamut_study) -> *const gamut_file;
    pub fn gamut_study_exchange(s: *const gamut_study) -> *const gamut_exchange;
    pub fn gamut_study_row_ids(s: *const gamut_study, ids: *mut i64, capacity: i64, n: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_study_find_rows(s: *const gamut_study, ids: *const i64, n: i64, rows: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_study_names(s: *const gamut_study, kind: *const c_char, out: *mut *mut gamut_strings, err: *mut gamut_error) -> c_int;
    pub fn gamut_study_describe(s: *const gamut_study, name: *const c_char, out: *mut *mut gamut_tree, err: *mut gamut_error) -> c_int;
    pub fn gamut_study_notes(s: *const gamut_study, out: *mut *mut gamut_tree, err: *mut gamut_error) -> c_int;
    pub fn gamut_study_summary(s: *const gamut_study, out: *mut *mut gamut_strings, err: *mut gamut_error) -> c_int;
    pub fn gamut_study_shape(s: *const gamut_study, name: *const c_char, rows: *const i64, n_rows: i64, where_: *const c_char, sites: *const i64, n_sites: i64, dtype: *mut c_int, rank: *mut c_int, shape: *mut i64, capacity: c_int, err: *mut gamut_error) -> c_int;
    pub fn gamut_study_values(s: *const gamut_study, name: *const c_char, rows: *const i64, n_rows: i64, where_: *const c_char, sites: *const i64, n_sites: i64, dtype: c_int, values: *mut c_void, reasons: *mut u8, capacity: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_study_texts(s: *const gamut_study, name: *const c_char, rows: *const i64, n_rows: i64, where_: *const c_char, sites: *const i64, n_sites: i64, out: *mut *mut gamut_strings, err: *mut gamut_error) -> c_int;
    pub fn gamut_study_mesh_size(s: *const gamut_study, mesh: *const c_char, which: c_int, at: i64, n_points: *mut i64, dimensions: *mut c_int, n_cells: *mut i64, n_corners: *mut i64, has_shape_id: *mut c_int, shape_id: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_study_mesh(s: *const gamut_study, mesh: *const c_char, which: c_int, at: i64, n_points: i64, dimensions: c_int, n_cells: i64, n_corners: i64, points: *mut f64, point_ids: *mut i64, cell_types: *mut u8, cell_offsets: *mut i64, cell_connectivity: *mut i64, cell_ids: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_study_mesh_data(s: *const gamut_study, mesh: *const c_char, where_: *const c_char, out: *mut *mut gamut_strings, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_default_format() -> *const c_char;
    pub fn gamut_writer_new(path: *const c_char, format: *const c_char, out: *mut *mut gamut_writer, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_of(s: *mut gamut_exchange, out: *mut *mut gamut_writer, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_add_to(f: *mut gamut_file, path: *const c_char, out: *mut *mut gamut_writer, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_names(w: *const gamut_writer, kind: *const c_char, out: *mut *mut gamut_strings, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_value_layout(w: *const gamut_writer, name: *const c_char, rank: *mut c_int, mesh_label: *mut c_int, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_row_ids(w: *const gamut_writer, ids: *mut i64, capacity: i64, n: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_count_from(w: *mut gamut_writer, first: c_int, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_set(w: *mut gamut_writer, key: *const c_char, value: *const c_char, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_note(w: *mut gamut_writer, notes: *const gamut_tree, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_declare(w: *mut gamut_writer, kind: *const c_char, name: *const c_char, entries: *const gamut_tree, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_start(w: *mut gamut_writer, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_run(w: *mut gamut_writer, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_value(w: *mut gamut_writer, name: *const c_char, dtype: c_int, rank: c_int, shape: *const i64, values: *const c_void, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_reasons(w: *mut gamut_writer, name: *const c_char, rank: c_int, shape: *const i64, reasons: *const u8, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_reason(w: *mut gamut_writer, name: *const c_char, reason: *const c_char, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_text(w: *mut gamut_writer, name: *const c_char, text: *const c_char, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_mesh(w: *mut gamut_writer, mesh: *const c_char, units: *const c_char, n_points: i64, dimensions: c_int, dtype: c_int, points: *const c_void, point_ids: *const i64, n_cells: i64, cell_types: *const u8, cell_offsets: *const i64, n_corners: i64, cell_connectivity: *const i64, cell_ids: *const i64, has_shape_id: c_int, shape_id: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_mesh_frame(w: *mut gamut_writer, mesh: *const c_char, where_: *const c_char, name: *const c_char, frame: *const c_char, directions: *const *const c_char, n_directions: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_no_mesh(w: *mut gamut_writer, mesh: *const c_char, reason: *const c_char, has_shape_id: c_int, shape_id: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_mesh_data(w: *mut gamut_writer, mesh: *const c_char, where_: *const c_char, name: *const c_char, units: *const c_char, dtype: c_int, rank: c_int, shape: *const i64, values: *const c_void, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_mesh_texts(w: *mut gamut_writer, mesh: *const c_char, where_: *const c_char, name: *const c_char, texts: *const *const c_char, n: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_add(w: *mut gamut_writer, has_row_id: c_int, row_id: i64, id: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_rows(w: *mut gamut_writer, ids: *const i64, n: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_begin_mesh(w: *mut gamut_writer, name: *const c_char, entries: *const gamut_tree, dimensions: c_int, n_shapes: i64, shape_ids: *const i64, shape_of_row: *const i64, n_rows: i64, n_points: *const i64, n_cells: *const i64, n_corners: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_shape(w: *mut gamut_writer, units: *const c_char, n_points: i64, dimensions: c_int, dtype: c_int, points: *const c_void, point_ids: *const i64, n_cells: i64, cell_types: *const u8, cell_offsets: *const i64, n_corners: i64, cell_connectivity: *const i64, cell_ids: *const i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_no_shape(w: *mut gamut_writer, reason: *const c_char, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_begin_quantity(w: *mut gamut_writer, name: *const c_char, entries: *const gamut_tree, dtype: c_int, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_part(w: *mut gamut_writer, dtype: c_int, rank: c_int, shape: *const i64, values: *const c_void, reasons: *const u8, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_label(w: *mut gamut_writer, name: *const c_char, entries: *const gamut_tree, texts: *const *const c_char, codes: *const i64, n: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_end(w: *mut gamut_writer, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_drop(w: *mut gamut_writer, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_move(w: *mut gamut_writer, path: *const c_char, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_finish(w: *mut gamut_writer, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_stop(w: *mut gamut_writer, keep_runs: c_int, err: *mut gamut_error) -> c_int;
    pub fn gamut_writer_free(w: *mut gamut_writer);
}
