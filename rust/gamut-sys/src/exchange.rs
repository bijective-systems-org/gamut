// Generated from formats/gamut2/include/gamut/exchange.h by generate.py; do not edit.
//
// The gamut/2 coupled-study exchange, one declaration per function of
// exchange.h, which documents each.  Its functions are in the core
// beside those of gamut.h.

use std::os::raw::{c_char, c_int, c_void};

use crate::{gamut_error, gamut_tree};

pub const GAMUT_EXCHANGE_NAME_SIZE: c_int = 256;
pub const GAMUT_EXCHANGE_DISPLAY_SIZE: c_int = 1025;
pub const GAMUT_EXCHANGE_DESCRIPTION_SIZE: c_int = 4097;
pub const GAMUT_EXCHANGE_CATEGORY_SIZE: c_int = 4097;
pub const GAMUT_EXCHANGE_TEXT_SIZE: c_int = 65536;
pub const GAMUT_EXCHANGE_SUPPORTS: c_int = 1;
pub const GAMUT_EXCHANGE_QUANTITIES: c_int = 2;
pub const GAMUT_EXCHANGE_CORRESPONDENCES: c_int = 3;
pub const GAMUT_EXCHANGE_AXES: c_int = 4;
pub const GAMUT_EXCHANGE_ROW_LABELS: c_int = 5;
pub const GAMUT_EXCHANGE_MESH_LABELS: c_int = 6;
pub const GAMUT_EXCHANGE_COORDINATES: c_int = 1;
pub const GAMUT_EXCHANGE_LABELS: c_int = 2;
pub const GAMUT_EXCHANGE_INDEX: c_int = 3;
pub const GAMUT_EXCHANGE_ROW_DIMENSION: c_int = 1;
pub const GAMUT_EXCHANGE_SITE_DIMENSION: c_int = 2;
pub const GAMUT_EXCHANGE_AXIS_DIMENSION: c_int = 3;
pub const GAMUT_EXCHANGE_SAMPLE_DIMENSION: c_int = 4;
pub const GAMUT_EXCHANGE_CELL_DIMENSION: c_int = 5;
pub const GAMUT_EXCHANGE_CELL_SAMPLE_DIMENSION: c_int = 6;
pub const GAMUT_EXCHANGE_FIXED_SUPPORT: c_int = 1;
pub const GAMUT_EXCHANGE_CHANGING_SUPPORT: c_int = 2;
pub const GAMUT_EXCHANGE_MOVING_SUPPORT: c_int = 3;
pub const GAMUT_EXCHANGE_POSITION_FIELD_SUPPORT: c_int = 4;
pub const GAMUT_EXCHANGE_PRESENT: c_int = 0;
pub const GAMUT_EXCHANGE_NOT_OBSERVED: c_int = 1;
pub const GAMUT_EXCHANGE_FAILED: c_int = 2;
pub const GAMUT_EXCHANGE_WITHHELD: c_int = 3;
pub const GAMUT_EXCHANGE_UNSPECIFIED: c_int = 4;
pub const GAMUT_EXCHANGE_V1_DATA: c_int = 1;
pub const GAMUT_EXCHANGE_V1_MODEL: c_int = 2;
pub const GAMUT_EXCHANGE_STUDY: c_int = 3;
pub const GAMUT_EXCHANGE_CONTRACT: c_int = 5;
pub const GAMUT_EXCHANGE_NOTE_TEXT: c_int = 1;
pub const GAMUT_EXCHANGE_NOTE_INT64: c_int = 2;
pub const GAMUT_EXCHANGE_NOTE_FLOAT64: c_int = 3;
pub const GAMUT_EXCHANGE_ROW_VALUES: c_int = 1;
pub const GAMUT_EXCHANGE_SITE_VALUES: c_int = 2;
pub const GAMUT_EXCHANGE_CELL_VALUES: c_int = 3;
pub const GAMUT_EXCHANGE_CONSTANT: c_int = 4;

#[repr(C)]
#[derive(Clone, Copy)]
pub struct gamut_exchange_note {
    pub key: *const c_char,
    pub kind: c_int,
    pub text: *const c_char,
    pub integer: i64,
    pub real: f64,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct gamut_exchange_span {
    pub dimension: *const c_char,
    pub start: i64,
    pub count: i64,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct gamut_exchange_operation {
    pub name: *const c_char,
    pub type_: *const c_char,
    pub repr: *const c_char,
    pub inputs: *const *const c_char,
    pub n_inputs: i64,
    pub results: *const *const c_char,
    pub outputs: *const *const c_char,
    pub n_outputs: i64,
    pub numbers: *const gamut_tree,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct gamut_exchange_contract_spec {
    pub layout: *const gamut_exchange,
    pub file_id: *const c_char,
    pub revision: i64,
    pub has_parent: c_int,
    pub parent_revision: i64,
    pub operations: *const gamut_exchange_operation,
    pub n_operations: i64,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct gamut_exchange_dimension {
    pub role: c_int,
    pub name: *const c_char,
    pub extent: i64,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct gamut_exchange_answer {
    pub result: *const c_char,
    pub units: *const c_char,
    pub dimensions: *const gamut_exchange_dimension,
    pub rank: i64,
    pub entities: *const i64,
    pub n_entities: i64,
    pub dtype: c_int,
    pub n_values: i64,
    pub values: *const c_void,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct gamut_exchange_request_info {
    pub inputs: *const gamut_exchange,
    pub rows: *const i64,
    pub n_rows: i64,
    pub answers: *const gamut_exchange_answer,
    pub n_answers: i64,
    pub model_id: *const c_char,
    pub model_revision: i64,
    pub query_id: *const c_char,
    pub query_revision: i64,
    pub result_id: *const c_char,
    pub result_revision: i64,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct gamut_exchange_attribution {
    pub model_id: *const c_char,
    pub model_revision: i64,
    pub query_id: *const c_char,
    pub query_revision: i64,
    pub operations: *const gamut_exchange_operation,
    pub n_operations: i64,
}

#[repr(C)]
pub struct gamut_exchange {
    _private: [u8; 0],
}

#[repr(C)]
pub struct gamut_exchange_options {
    _private: [u8; 0],
}

#[repr(C)]
pub struct gamut_exchange_contract {
    _private: [u8; 0],
}

#[repr(C)]
pub struct gamut_exchange_request {
    _private: [u8; 0],
}

#[link(name = "gamut3")]
extern "C" {
    pub fn gamut_exchange_set_for_reader(version: *const c_char, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_format() -> *const c_char;
    pub fn gamut_exchange_options_new(out: *mut *mut gamut_exchange_options, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_options_set(o: *mut gamut_exchange_options, key: *const c_char, value: *const c_char, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_options_release(o: *mut gamut_exchange_options);
    pub fn gamut_exchange_identify(path: *const c_char, reader: *mut c_int, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_new(out: *mut *mut gamut_exchange, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_new_at(path: *const c_char, options: *const gamut_exchange_options, out: *mut *mut gamut_exchange, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_release(s: *mut gamut_exchange);
    pub fn gamut_exchange_set_text(s: *mut gamut_exchange, key: *const c_char, value: *const c_char, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_set_display_name(s: *mut gamut_exchange, name: *const c_char, display: *const c_char, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_display_name(s: *const gamut_exchange, name: *const c_char, display: *mut c_char, display_size: usize, length: *mut usize, present: *mut c_int, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_set_description(s: *mut gamut_exchange, name: *const c_char, description: *const c_char, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_description(s: *const gamut_exchange, name: *const c_char, description: *mut c_char, size: usize, length: *mut usize, present: *mut c_int, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_set_notes(s: *mut gamut_exchange, notes: *const gamut_exchange_note, count: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_note_count(s: *const gamut_exchange, count: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_note_at(s: *const gamut_exchange, index: i64, key: *mut c_char, key_size: usize, kind: *mut c_int, text: *mut c_char, text_size: usize, integer: *mut i64, real: *mut f64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_set_revision(s: *mut gamut_exchange, revision: i64, has_parent: c_int, parent_revision: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_set_rows(s: *mut gamut_exchange, ids: *const i64, n: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_add_support(s: *mut gamut_exchange, name: *const c_char, units: *const c_char, site_ids: *const i64, n_sites: i64, points: *const f64, n_point_values: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_add_support_nd(s: *mut gamut_exchange, name: *const c_char, units: *const c_char, dimensions: i64, site_ids: *const i64, n_sites: i64, points: *const f64, n_point_values: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_add_moving_support(s: *mut gamut_exchange, name: *const c_char, units: *const c_char, dimensions: i64, instance_ids: *const i64, n_instances: i64, site_ids: *const i64, n_sites: i64, points: *const f64, n_point_values: i64, selectors: *const i64, n_selectors: i64, group: *const c_char, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_add_position_field_support(s: *mut gamut_exchange, name: *const c_char, units: *const c_char, dimensions: i64, site_ids: *const i64, n_sites: i64, reference_points: *const f64, n_point_values: i64, vector: *const c_char, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_set_cells(s: *mut gamut_exchange, support: *const c_char, cell_ids: *const i64, n_cells: i64, types: *const u8, n_types: i64, offsets: *const i64, n_offsets: i64, node_ids: *const i64, n_node_ids: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_add_changing_support(s: *mut gamut_exchange, name: *const c_char, units: *const c_char, instance_ids: *const i64, n_instances: i64, geometry: *const i64, n_geometry: i64, site_ids: *const i64, n_sites: i64, points: *const f64, n_point_values: i64, selectors: *const i64, n_selectors: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_add_changing_support_nd(s: *mut gamut_exchange, name: *const c_char, units: *const c_char, dimensions: i64, instance_ids: *const i64, n_instances: i64, geometry: *const i64, n_geometry: i64, site_ids: *const i64, n_sites: i64, points: *const f64, n_point_values: i64, selectors: *const i64, n_selectors: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_add_changing_support_with_group(s: *mut gamut_exchange, name: *const c_char, units: *const c_char, dimensions: i64, instance_ids: *const i64, n_instances: i64, geometry: *const i64, n_geometry: i64, site_ids: *const i64, n_sites: i64, points: *const f64, n_point_values: i64, selectors: *const i64, n_selectors: i64, group: *const c_char, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_set_changing_cells(s: *mut gamut_exchange, support: *const c_char, instance_offsets: *const i64, n_boundaries: i64, cell_ids: *const i64, n_cells: i64, types: *const u8, n_types: i64, offsets: *const i64, n_offsets: i64, node_ids: *const i64, n_node_ids: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_add_quantity(s: *mut gamut_exchange, name: *const c_char, units: *const c_char, support: *const c_char, values: *const f64, n_values: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_add_coordinate_axis(s: *mut gamut_exchange, name: *const c_char, units: *const c_char, coordinates: *const f64, n: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_add_label_axis(s: *mut gamut_exchange, name: *const c_char, labels: *const *const c_char, n: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_add_index_axis(s: *mut gamut_exchange, name: *const c_char, n: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_add_quantity_on_axes(s: *mut gamut_exchange, name: *const c_char, units: *const c_char, support: *const c_char, axes: *const *const c_char, n_axes: i64, values: *const f64, n_values: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_add_quantity_with_reasons(s: *mut gamut_exchange, name: *const c_char, units: *const c_char, support: *const c_char, axes: *const *const c_char, n_axes: i64, values: *const f64, n_values: i64, reasons: *const u8, n_reasons: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_plan_quantity(s: *mut gamut_exchange, name: *const c_char, units: *const c_char, support: *const c_char, axes: *const *const c_char, n_axes: i64, dtype: c_int, association: c_int, roles: *mut c_int, extents: *mut i64, capacity: i64, rank: *mut i64, n_values: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_add_typed_quantity(s: *mut gamut_exchange, name: *const c_char, units: *const c_char, support: *const c_char, axes: *const *const c_char, n_axes: i64, dtype: c_int, values: *const c_void, n_values: i64, reasons: *const u8, n_reasons: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_add_cell_quantity(s: *mut gamut_exchange, name: *const c_char, units: *const c_char, support: *const c_char, axes: *const *const c_char, n_axes: i64, dtype: c_int, values: *const c_void, n_values: i64, reasons: *const u8, n_reasons: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_add_constant(s: *mut gamut_exchange, name: *const c_char, units: *const c_char, dtype: c_int, value: *const c_void, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_set_relation(s: *mut gamut_exchange, quantity: *const c_char, of: *const c_char, statistic: *const c_char, method: *const c_char, has_q: c_int, q: f64, with_respect_to: *const c_char, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_quantity_relation(s: *const gamut_exchange, index: i64, present: *mut c_int, of: *mut c_char, of_size: usize, statistic: *mut c_char, statistic_size: usize, method: *mut c_char, method_size: usize, has_q: *mut c_int, q: *mut f64, with_respect_to: *mut c_char, with_respect_to_size: usize, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_set_round_bits(s: *mut gamut_exchange, quantity: *const c_char, present: c_int, bits: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_quantity_round_bits(s: *const gamut_exchange, index: i64, present: *mut c_int, bits: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_set_component(s: *mut gamut_exchange, quantity: *const c_char, vector: *const c_char, axis: *const c_char, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_quantity_component(s: *const gamut_exchange, index: i64, present: *mut c_int, vector: *mut c_char, vector_size: usize, axis: *mut c_char, axis_size: usize, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_declare_input(s: *mut gamut_exchange, quantity: *const c_char, role: *const c_char, has_limits: c_int, lower: f64, upper: f64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_quantity_input(s: *const gamut_exchange, index: i64, declared: *mut c_int, role: *mut c_char, role_size: usize, has_limits: *mut c_int, lower: *mut f64, upper: *mut f64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_declare_result(s: *mut gamut_exchange, quantity: *const c_char, result: c_int, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_quantity_is_result(s: *const gamut_exchange, index: i64, result: *mut c_int, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_begin_quantity(s: *mut gamut_exchange, name: *const c_char, units: *const c_char, support: *const c_char, axes: *const *const c_char, n_axes: i64, n_values: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_write_values(s: *mut gamut_exchange, first: i64, values: *const f64, n_values: i64, reasons: *const u8, n_reasons: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_begin_typed_quantity(s: *mut gamut_exchange, name: *const c_char, units: *const c_char, support: *const c_char, axes: *const *const c_char, n_axes: i64, dtype: c_int, association: c_int, n_values: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_write_typed_values(s: *mut gamut_exchange, first: i64, dtype: c_int, values: *const c_void, n_values: i64, reasons: *const u8, n_reasons: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_finish_quantity(s: *mut gamut_exchange, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_discard_quantity(s: *mut gamut_exchange, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_begin_moving_support(s: *mut gamut_exchange, name: *const c_char, units: *const c_char, dimensions: i64, instance_ids: *const i64, n_instances: i64, site_ids: *const i64, n_sites: i64, selectors: *const i64, n_selectors: i64, group: *const c_char, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_begin_changing_support(s: *mut gamut_exchange, name: *const c_char, units: *const c_char, dimensions: i64, instance_ids: *const i64, n_instances: i64, site_offsets: *const i64, n_site_offsets: i64, cell_offsets: *const i64, n_cell_offsets: i64, n_node_ids: i64, selectors: *const i64, n_selectors: i64, group: *const c_char, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_write_instance(s: *mut gamut_exchange, instance_id: i64, site_ids: *const i64, n_sites: i64, points: *const f64, n_point_values: i64, cell_ids: *const i64, types: *const u8, n_cells: i64, offsets: *const i64, n_offsets: i64, node_ids: *const i64, n_node_ids: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_finish_support(s: *mut gamut_exchange, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_discard_support(s: *mut gamut_exchange, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_add_correspondence(s: *mut gamut_exchange, name: *const c_char, from_support: *const c_char, to_support: *const c_char, from_sites: *const i64, to_sites: *const i64, n_pairs: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_add_row_label(s: *mut gamut_exchange, name: *const c_char, role: *const c_char, categories: *const *const c_char, n_categories: i64, dtype: c_int, codes: *const c_void, n_codes: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_row_label(s: *const gamut_exchange, index: i64, name: *mut c_char, name_size: usize, role: *mut c_char, role_size: usize, n_categories: *mut i64, dtype: *mut c_int, n_codes: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_row_label_category(s: *const gamut_exchange, index: i64, position: i64, category: *mut c_char, category_size: usize, length: *mut usize, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_row_label_codes(s: *const gamut_exchange, index: i64, dtype: c_int, codes: *mut c_void, capacity: i64, n_codes: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_add_mesh_label(s: *mut gamut_exchange, name: *const c_char, support: *const c_char, dimension: c_int, categories: *const *const c_char, n_categories: i64, dtype: c_int, codes: *const c_void, n_codes: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_mesh_label(s: *const gamut_exchange, index: i64, name: *mut c_char, name_size: usize, support: *mut c_char, support_size: usize, dimension: *mut c_int, n_categories: *mut i64, dtype: *mut c_int, n_codes: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_mesh_label_category(s: *const gamut_exchange, index: i64, position: i64, category: *mut c_char, category_size: usize, length: *mut usize, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_mesh_label_codes(s: *const gamut_exchange, index: i64, support: *const c_char, dimension: c_int, dtype: c_int, codes: *mut c_void, capacity: i64, n_codes: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_set_generalisation_group(s: *mut gamut_exchange, label: *const c_char, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_get_generalisation_group(s: *const gamut_exchange, present: *mut c_int, label: *mut c_char, label_size: usize, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_set_run_group(s: *mut gamut_exchange, quantity: *const c_char, label: *const c_char, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_quantity_run_group(s: *const gamut_exchange, index: i64, present: *mut c_int, label: *mut c_char, label_size: usize, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_create(s: *const gamut_exchange, path: *const c_char, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_create_with(s: *const gamut_exchange, path: *const c_char, options: *const gamut_exchange_options, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_open(path: *const c_char, out: *mut *mut gamut_exchange, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_open_with(path: *const c_char, options: *const gamut_exchange_options, out: *mut *mut gamut_exchange, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_validate(s: *mut gamut_exchange, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_checked(s: *const gamut_exchange, all: *mut c_int, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_create_revision(base: *const gamut_exchange, batch: *const gamut_exchange, revision: i64, path: *const c_char, appended: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_create_revision_with(base: *const gamut_exchange, batch: *const gamut_exchange, revision: i64, path: *const c_char, options: *const gamut_exchange_options, appended: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_add_results(base: *const gamut_exchange, results: *const gamut_exchange, revision: i64, path: *const c_char, belong: c_int, missing_reason: c_int, status_rows: *const i64, status_categories: *const *const c_char, n_status: i64, options: *const gamut_exchange_options, added: *mut i64, repeated: *mut i64, compared: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_repack(from: *const c_char, to: *const c_char, complete: *const *const c_char, n_complete: i64, options: *const gamut_exchange_options, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_count(s: *const gamut_exchange, what: c_int, n: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_find(s: *const gamut_exchange, what: c_int, name: *const c_char, index: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_get_text(s: *const gamut_exchange, key: *const c_char, value: *mut c_char, size: usize, length: *mut usize, present: *mut c_int, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_get_revision(s: *const gamut_exchange, has_revision: *mut c_int, revision: *mut i64, has_parent: *mut c_int, parent_revision: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_rows(s: *const gamut_exchange, ids: *mut i64, capacity: i64, n: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_support(s: *const gamut_exchange, index: i64, name: *mut c_char, name_size: usize, units: *mut c_char, units_size: usize, n_sites: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_support_dimensions(s: *const gamut_exchange, index: i64, dimensions: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_support_sites(s: *const gamut_exchange, index: i64, site_ids: *mut i64, ids_capacity: i64, points: *mut f64, points_capacity: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_support_sites_nd(s: *const gamut_exchange, index: i64, dimensions: i64, site_ids: *mut i64, ids_capacity: i64, points: *mut f64, points_capacity: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_cell_counts(s: *const gamut_exchange, index: i64, n_cells: *mut i64, n_node_ids: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_cells(s: *const gamut_exchange, index: i64, cell_ids: *mut i64, ids_capacity: i64, types: *mut u8, types_capacity: i64, offsets: *mut i64, offsets_capacity: i64, node_ids: *mut i64, nodes_capacity: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_support_group(s: *const gamut_exchange, index: i64, has_group: *mut c_int, group: *mut c_char, group_size: usize, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_changing_cell_info(s: *const gamut_exchange, index: i64, has_cells: *mut c_int, n_cells: *mut i64, n_node_ids: *mut i64, n_samples: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_changing_cells(s: *const gamut_exchange, index: i64, instance_offsets: *mut i64, boundaries_capacity: i64, cell_ids: *mut i64, ids_capacity: i64, types: *mut u8, types_capacity: i64, offsets: *mut i64, offsets_capacity: i64, node_ids: *mut i64, nodes_capacity: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_support_info(s: *const gamut_exchange, index: i64, name: *mut c_char, name_size: usize, units: *mut c_char, units_size: usize, kind: *mut c_int, n_instances: *mut i64, n_sites: *mut i64, n_samples: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_position_field_support(s: *const gamut_exchange, index: i64, dimensions: i64, vector: *mut c_char, vector_size: usize, site_ids: *mut i64, sites_capacity: i64, has_reference: *mut c_int, reference_points: *mut f64, points_capacity: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_row_positions(s: *const gamut_exchange, index: i64, row_id: i64, dimensions: i64, points: *mut f64, points_capacity: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_moving_support(s: *const gamut_exchange, index: i64, dimensions: i64, instance_ids: *mut i64, instances_capacity: i64, site_ids: *mut i64, sites_capacity: i64, points: *mut f64, points_capacity: i64, selectors: *mut i64, selectors_capacity: i64, has_group: *mut c_int, group: *mut c_char, group_size: usize, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_support_catalog(s: *const gamut_exchange, index: i64, instance_ids: *mut i64, instances_capacity: i64, geometry: *mut i64, geometry_capacity: i64, site_ids: *mut i64, sites_capacity: i64, points: *mut f64, points_capacity: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_support_catalog_nd(s: *const gamut_exchange, index: i64, dimensions: i64, instance_ids: *mut i64, instances_capacity: i64, geometry: *mut i64, geometry_capacity: i64, site_ids: *mut i64, sites_capacity: i64, points: *mut f64, points_capacity: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_instance_info(s: *const gamut_exchange, index: i64, instance_id: i64, n_sites: *mut i64, n_cells: *mut i64, n_node_ids: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_instance(s: *const gamut_exchange, index: i64, instance_id: i64, dimensions: i64, site_ids: *mut i64, sites_capacity: i64, points: *mut f64, points_capacity: i64, cell_ids: *mut i64, types: *mut u8, cells_capacity: i64, offsets: *mut i64, offsets_capacity: i64, node_ids: *mut i64, node_ids_capacity: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_row_instances(s: *const gamut_exchange, index: i64, row_ids: *const i64, n_rows: i64, instance_ids: *mut i64, capacity: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_support_selection(s: *const gamut_exchange, index: i64, row_ids: *const i64, n_rows: i64, instance_ids: *mut i64, ids_capacity: i64, row_offsets: *mut i64, offsets_capacity: i64, n_samples: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_quantity(s: *const gamut_exchange, index: i64, name: *mut c_char, name_size: usize, units: *mut c_char, units_size: usize, support: *mut c_char, support_size: usize, n_values: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_quantity_values(s: *const gamut_exchange, index: i64, values: *mut f64, capacity: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_quantity_values_with_reasons(s: *const gamut_exchange, index: i64, values: *mut f64, values_capacity: i64, reasons: *mut u8, reasons_capacity: i64, n_missing: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_quantity_dtype(s: *const gamut_exchange, index: i64, dtype: *mut c_int, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_quantity_typed_values(s: *const gamut_exchange, index: i64, dtype: c_int, values: *mut c_void, values_capacity: i64, reasons: *mut u8, reasons_capacity: i64, n_values: *mut i64, n_missing: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_quantity_info(s: *const gamut_exchange, index: i64, name: *mut c_char, name_size: usize, units: *mut c_char, units_size: usize, support: *mut c_char, support_size: usize, rank: *mut i64, n_values: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_quantity_dimension(s: *const gamut_exchange, index: i64, d: i64, role: *mut c_int, name: *mut c_char, name_size: usize, extent: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_quantity_block(s: *const gamut_exchange, index: i64, row_ids: *const i64, n_rows: i64, spans: *const gamut_exchange_span, n_spans: i64, extents: *mut i64, extents_capacity: i64, values: *mut f64, values_capacity: i64, reasons: *mut u8, reasons_capacity: i64, n_values: *mut i64, n_missing: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_changing_block(s: *const gamut_exchange, index: i64, support: *const c_char, row_ids: *const i64, n_rows: i64, spans: *const gamut_exchange_span, n_spans: i64, extents: *mut i64, extents_capacity: i64, values: *mut f64, values_capacity: i64, reasons: *mut u8, reasons_capacity: i64, instance_ids: *mut i64, ids_capacity: i64, row_offsets: *mut i64, offsets_capacity: i64, n_values: *mut i64, n_missing: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_typed_block(s: *const gamut_exchange, index: i64, support: *const c_char, row_ids: *const i64, n_rows: i64, spans: *const gamut_exchange_span, n_spans: i64, extents: *mut i64, extents_capacity: i64, dtype: c_int, values: *mut c_void, values_capacity: i64, reasons: *mut u8, reasons_capacity: i64, instance_ids: *mut i64, ids_capacity: i64, row_offsets: *mut i64, offsets_capacity: i64, n_values: *mut i64, n_missing: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_changing_cell_block(s: *const gamut_exchange, index: i64, support: *const c_char, row_ids: *const i64, n_rows: i64, spans: *const gamut_exchange_span, n_spans: i64, extents: *mut i64, extents_capacity: i64, dtype: c_int, values: *mut c_void, values_capacity: i64, reasons: *mut u8, reasons_capacity: i64, instance_ids: *mut i64, ids_capacity: i64, row_offsets: *mut i64, offsets_capacity: i64, n_values: *mut i64, n_missing: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_cell_block(s: *const gamut_exchange, index: i64, support: *const c_char, row_ids: *const i64, n_rows: i64, spans: *const gamut_exchange_span, n_spans: i64, extents: *mut i64, extents_capacity: i64, dtype: c_int, values: *mut c_void, values_capacity: i64, reasons: *mut u8, reasons_capacity: i64, n_values: *mut i64, n_missing: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_axis(s: *const gamut_exchange, index: i64, name: *mut c_char, name_size: usize, kind: *mut c_int, units: *mut c_char, units_size: usize, length: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_axis_coordinates(s: *const gamut_exchange, index: i64, coordinates: *mut f64, capacity: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_axis_label(s: *const gamut_exchange, index: i64, position: i64, label: *mut c_char, label_size: usize, length: *mut usize, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_correspondence(s: *const gamut_exchange, index: i64, name: *mut c_char, name_size: usize, from_support: *mut c_char, from_size: usize, to_support: *mut c_char, to_size: usize, n_pairs: *mut i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_correspondence_pairs(s: *const gamut_exchange, index: i64, from_sites: *mut i64, to_sites: *mut i64, capacity: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_create_contract(spec: *const gamut_exchange_contract_spec, path: *const c_char, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_create_contract_with(spec: *const gamut_exchange_contract_spec, path: *const c_char, options: *const gamut_exchange_options, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_open_contract(path: *const c_char, out: *mut *mut gamut_exchange_contract, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_open_contract_with(path: *const c_char, options: *const gamut_exchange_options, out: *mut *mut gamut_exchange_contract, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_contract_view(c: *const gamut_exchange_contract, out: *mut *const gamut_exchange_contract_spec, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_contract_release(c: *mut gamut_exchange_contract);
    pub fn gamut_exchange_prepare_request(c: *const gamut_exchange_contract, query: *const gamut_exchange, rows: *const i64, n_rows: i64, result_id: *const c_char, result_revision: i64, out: *mut *mut gamut_exchange_request, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_prepare_request_with(c: *const gamut_exchange_contract, query: *const gamut_exchange, rows: *const i64, n_rows: i64, result_id: *const c_char, result_revision: i64, options: *const gamut_exchange_options, out: *mut *mut gamut_exchange_request, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_request_remark(r: *const gamut_exchange_request, k: i64) -> *const c_char;
    pub fn gamut_exchange_request_view(r: *const gamut_exchange_request, out: *mut *const gamut_exchange_request_info, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_request_set_text(r: *mut gamut_exchange_request, key: *const c_char, value: *const c_char, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_request_set_notes(r: *mut gamut_exchange_request, notes: *const gamut_exchange_note, count: i64, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_publish_prediction(r: *const gamut_exchange_request, rows: *const i64, n_rows: i64, answers: *const gamut_exchange_answer, n_answers: i64, path: *const c_char, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_publish_prediction_with(r: *const gamut_exchange_request, rows: *const i64, n_rows: i64, answers: *const gamut_exchange_answer, n_answers: i64, path: *const c_char, options: *const gamut_exchange_options, err: *mut gamut_error) -> c_int;
    pub fn gamut_exchange_request_release(r: *mut gamut_exchange_request);
    pub fn gamut_exchange_attribution_view(s: *const gamut_exchange, out: *mut *const gamut_exchange_attribution, err: *mut gamut_error) -> c_int;
}
