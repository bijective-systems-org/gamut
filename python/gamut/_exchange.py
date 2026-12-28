"""The Python layer over the gamut/2 C interface
(formats/gamut2/include/gamut/exchange.h): gamut.exchange in an
installed package, and Library for the examples of a source checkout,
which load it through examples/exchange_ctypes.py with the path of their
build. It imports nothing from the package, so they need none installed.

It converts types and nothing more: every rule is the library's. Arrays
cross as they are, never converted or flattened. Use plain native-order,
C-contiguous numpy.ndarray values. IDs are int64, quantities float32,
int64 or float64, reason codes uint8. A constant has rank zero. Points
have shape (sites, dimensions), with one, two or three coordinates per
site. Other quantities have rows, sites if any and fixed axes in
declared order. On a changing support one packed sample
dimension replaces the rows and sites. Reason codes have exactly the
values' shape. An operation's numbers are named arrays. Shapes
are compared with the extents the library reports, so an array of the
right size but another shape is refused. Anything else is refused before
a call. An answer's values have exactly the extents it declares. The
functions a Library calls are its own objects, so another binding of the
same library, such as the package's gamut/1 layer, keeps its signatures.
Studies, contracts and requests are released explicitly, by release() or
a with block. A view, such as a contract's layout or a request's inputs,
is valid only while its owner is.
"""

from __future__ import annotations

import copyreg
import ctypes as C
import os
from typing import NamedTuple, Self

import numpy as np

# The format this layer reads and writes. A library reporting another, such
# as a development build of an earlier commit, would give its functions
# other meanings.
FORMAT = "gamut/2"
NAME_SIZE = 256  # GAMUT_EXCHANGE_NAME_SIZE
DISPLAY_SIZE = 1025  # GAMUT_EXCHANGE_DISPLAY_SIZE
DESCRIPTION_SIZE = 4097  # GAMUT_EXCHANGE_DESCRIPTION_SIZE
TEXT_SIZE = 65536  # GAMUT_EXCHANGE_TEXT_SIZE
SUPPORTS, QUANTITIES, CORRESPONDENCES, AXES, ROW_LABELS, MESH_LABELS = 1, 2, 3, 4, 5, 6
# GAMUT_EXCHANGE_PRESENT, _NOT_OBSERVED, _FAILED, _WITHHELD, _UNSPECIFIED
PRESENT, NOT_OBSERVED, FAILED, WITHHELD, UNSPECIFIED = 0, 1, 2, 3, 4
REASON_NAMES = {PRESENT: "present", NOT_OBSERVED: "not observed", FAILED: "failed",
                WITHHELD: "withheld", UNSPECIFIED: "unspecified"}
_AXIS_KINDS = {1: "coordinates", 2: "labels", 3: "index"}
_ROW_VALUES, _SITE_VALUES, _CELL_VALUES = 1, 2, 3
_ROLES = {1: "row", 2: "sites", 3: "axis", 4: "samples", 5: "cells", 6: "cell_samples"}
_ROLE_CODES = {name: code for code, name in _ROLES.items()}
# GAMUT_EXCHANGE_FIXED_SUPPORT, _CHANGING_SUPPORT, _MOVING_SUPPORT
_SUPPORT_KINDS = {1: "fixed", 2: "changing", 3: "moving", 4: "position_fields"}
# The readers identify() names: GAMUT_EXCHANGE_V1_DATA, _V1_MODEL, _STUDY, _CONTRACT
V1_DATA, V1_MODEL, STUDY, CONTRACT = 1, 2, 3, 5

_H = C.c_void_p
_HP = C.POINTER(C.c_void_p)
_S = C.c_char_p
_BUF = C.POINTER(C.c_char)
_I64 = C.c_int64
_I64P = C.POINTER(C.c_int64)
_F64P = C.POINTER(C.c_double)
_U8P = C.POINTER(C.c_uint8)
_SP = C.POINTER(C.c_char_p)
_INTP = C.POINTER(C.c_int)
_SZ = C.c_size_t
_SZP = C.POINTER(C.c_size_t)


class MovingSupport(NamedTuple):
    """Row r uses points[selectors[r]] and instance_ids[selectors[r]]."""

    units: str
    instance_ids: np.ndarray
    site_ids: np.ndarray
    points: np.ndarray
    selectors: np.ndarray
    group: str | None


class PositionFieldSupport(NamedTuple):
    """Sites whose positions are the components of `vector`, fields of the
    study. `reference`, [sites, dimensions], is a shape to compare with and no
    row's geometry, or None."""

    units: str
    site_ids: np.ndarray
    dimensions: int
    vector: str
    reference: np.ndarray | None


class Correspondence(NamedTuple):
    """The claim that site from_sites[k] of from_support is site to_sites[k]
    of to_support. Pairs relate sites by ID, never by position."""

    from_support: str
    to_support: str
    from_sites: np.ndarray
    to_sites: np.ndarray


class Cells(NamedTuple):
    """A mesh's cells: cell k has the VTK type types[k] and the sites
    node_ids[offsets[k]:offsets[k + 1]], in order."""

    ids: np.ndarray
    types: np.ndarray
    offsets: np.ndarray
    node_ids: np.ndarray


class ChangingCells(NamedTuple):
    """Instance i owns cells [instance_offsets[i], instance_offsets[i + 1])."""

    instance_offsets: np.ndarray
    ids: np.ndarray
    types: np.ndarray
    offsets: np.ndarray
    node_ids: np.ndarray


class MeshLabel(NamedTuple):
    """One signed ID or dictionary position per site or cell."""

    support: str
    dimension: str
    categories: list[str] | None
    codes: np.ndarray


class ChangingBlock(NamedTuple):
    """Samples in request order. A row's slice applies to both arrays."""

    values: np.ndarray
    reasons: np.ndarray
    instance_ids: np.ndarray
    row_offsets: np.ndarray


class Operation(NamedTuple):
    """One operation of a model contract: the inputs it takes, in order, and
    each result it supplies with the application's output key. numbers maps
    keys to arrays only the application interprets. Creating a contract
    takes numpy arrays, texts, lists of texts, bool, int, float, None and
    dictionaries of these, and Contract.numbers returns them.
    repr is descriptive text. On readback numbers is None. An attribution
    carries neither numbers nor repr."""

    name: str
    type: str
    inputs: list[str]
    results: dict[str, str]
    numbers: dict | None = None
    repr: str | None = None


class Attribution(NamedTuple):
    """What a prediction claims made it: the (file_id, revision) of the
    model and of the query, and each operation's binding in name order."""

    model: tuple[str, int]
    query: tuple[str, int]
    operations: list[Operation]


class Geometry(NamedTuple):
    """One instance of a support: its ID (None where the support has no
    instances), its site IDs, points [sites, dimensions] and cells, or None for a point set. Cell
    offsets start at 0."""

    instance: int | None
    site_ids: np.ndarray
    points: np.ndarray
    cells: Cells | None


class Added(NamedTuple):
    """What Study.add_results wrote: how many values the study did not have,
    how many it had and was given again, how many inputs and row labels both
    hold, which agree (with none, only the row IDs say that a result is in its
    row), the category of its status label for each row of the results (None
    without such a label), and the library's notice after publication."""

    values: int
    repeated: int
    compared: int
    status: dict[int, str] | None
    notice: str


class Expected(NamedTuple):
    """One result a request expects: its units, element type, dimensions
    (role, name, extent) with the rows first, and its site or cell IDs in
    the support's order (None for a row result)."""

    result: str
    units: str
    dtype: np.dtype
    dimensions: list[tuple[str, str, int]]
    entities: np.ndarray | None

    @property
    def shape(self) -> tuple[int, ...]:
        """The shape the answer's values have."""
        return tuple(extent for _, _, extent in self.dimensions)


class Answer(NamedTuple):
    """The application's values for one result and the declaration it
    claims for them: units, dimensions (role, name, extent) with the rows
    first, and int64 site or cell IDs in order (None for a row result).
    values has exactly the declared extents, in the result's element type.
    The library compares every part with the request before it reads a
    value."""

    result: str
    units: str
    dimensions: list[tuple[str, str, int]]
    entities: np.ndarray | None
    values: np.ndarray


class _Error(C.Structure):
    _fields_ = [("rule", C.c_char * 8), ("path", C.c_char * 512), ("message", C.c_char * 2048)]


class _Operation(C.Structure):  # gamut_exchange_operation
    _fields_ = [("name", C.c_char_p), ("type", C.c_char_p), ("repr", C.c_char_p),
                ("inputs", C.POINTER(C.c_char_p)), ("n_inputs", C.c_int64),
                ("results", C.POINTER(C.c_char_p)), ("outputs", C.POINTER(C.c_char_p)),
                ("n_outputs", C.c_int64), ("numbers", C.c_void_p)]


class _ContractSpec(C.Structure):  # gamut_exchange_contract_spec
    _fields_ = [("layout", C.c_void_p), ("file_id", C.c_char_p), ("revision", C.c_int64),
                ("has_parent", C.c_int), ("parent_revision", C.c_int64),
                ("operations", C.POINTER(_Operation)), ("n_operations", C.c_int64)]


class _Attribution(C.Structure):  # gamut_exchange_attribution
    _fields_ = [("model_id", C.c_char_p), ("model_revision", C.c_int64),
                ("query_id", C.c_char_p), ("query_revision", C.c_int64),
                ("operations", C.POINTER(_Operation)), ("n_operations", C.c_int64)]


class _Note(C.Structure):  # gamut_exchange_note
    _fields_ = [("key", _S), ("kind", C.c_int), ("text", _S), ("integer", _I64),
                ("real", C.c_double)]


_NOTE_TEXT, _NOTE_INT64, _NOTE_FLOAT64 = 1, 2, 3


class _Span(C.Structure):  # gamut_exchange_span
    _fields_ = [("dimension", C.c_char_p), ("start", C.c_int64), ("count", C.c_int64)]


class _Dimension(C.Structure):  # gamut_exchange_dimension
    _fields_ = [("role", C.c_int), ("name", C.c_char_p), ("extent", C.c_int64)]


class _Answer(C.Structure):  # gamut_exchange_answer
    _fields_ = [("result", C.c_char_p), ("units", C.c_char_p),
                ("dimensions", C.POINTER(_Dimension)), ("rank", C.c_int64),
                ("entities", C.POINTER(C.c_int64)), ("n_entities", C.c_int64),
                ("dtype", C.c_int), ("n_values", C.c_int64), ("values", C.c_void_p)]


class _RequestInfo(C.Structure):  # gamut_exchange_request_info
    _fields_ = [("inputs", C.c_void_p), ("rows", C.POINTER(C.c_int64)), ("n_rows", C.c_int64),
                ("answers", C.POINTER(_Answer)), ("n_answers", C.c_int64),
                ("model_id", C.c_char_p), ("model_revision", C.c_int64),
                ("query_id", C.c_char_p), ("query_revision", C.c_int64),
                ("result_id", C.c_char_p), ("result_revision", C.c_int64)]


_ERR = C.POINTER(_Error)
_SPANP = C.POINTER(_Span)

_TYPES = {4: np.int64, 5: np.float32, 6: np.float64}  # gamut.h

_DTYPES = {np.dtype(t): code for code, t in _TYPES.items()}
_CODES = {3: np.int32, 4: np.int64}

# Arrays an operation's numbers may hold; GAMUT_UINT8 is raw bytes (gamut.h).
_NUMBERS = {np.dtype(np.uint8): 1, np.dtype(np.int32): 3, np.dtype(np.int64): 4,
            np.dtype(np.float64): 6}
# Arrays read from numbers: GAMUT_INT8 holds booleans, as in gamut/1 model data.
_TREE_ARRAYS = {1: np.uint8, 2: np.int8, 3: np.int32, 4: np.int64, 6: np.float64}
# GAMUT_TREE_NULL, _BOOL, _INT, _FLOAT, _STRING, _NUMBERS, _STRINGS, _DICT
_TREE_NULL, _TREE_BOOL, _TREE_INT, _TREE_FLOAT = 0, 1, 2, 3
_TREE_STRING, _TREE_NUMBERS, _TREE_STRINGS, _TREE_DICT = 4, 5, 6, 7

_SIGNATURES = {
    "gamut_exchange_add_row_label": (
        C.c_int, [_H, _S, _S, _SP, _I64, C.c_int, C.c_void_p, _I64, _ERR]),
    "gamut_exchange_row_label": (
        C.c_int, [_H, _I64, _BUF, _SZ, _BUF, _SZ, _I64P, _INTP, _I64P, _ERR]),
    "gamut_exchange_row_label_category": (
        C.c_int, [_H, _I64, _I64, _BUF, _SZ, _SZP, _ERR]),
    "gamut_exchange_row_label_codes": (
        C.c_int, [_H, _I64, C.c_int, C.c_void_p, _I64, _I64P, _ERR]),
    "gamut_exchange_add_mesh_label": (
        C.c_int, [_H, _S, _S, C.c_int, _SP, _I64, C.c_int, C.c_void_p, _I64, _ERR]),
    "gamut_exchange_mesh_label": (
        C.c_int, [_H, _I64, _BUF, _SZ, _BUF, _SZ, _INTP, _I64P, _INTP, _I64P, _ERR]),
    "gamut_exchange_mesh_label_category": (
        C.c_int, [_H, _I64, _I64, _BUF, _SZ, _SZP, _ERR]),
    "gamut_exchange_mesh_label_codes": (
        C.c_int, [_H, _I64, _S, C.c_int, C.c_int, C.c_void_p, _I64, _I64P, _ERR]),
    "gamut_exchange_set_generalisation_group": (C.c_int, [_H, _S, _ERR]),
    "gamut_exchange_get_generalisation_group": (C.c_int, [_H, _INTP, _BUF, _SZ, _ERR]),
    "gamut_exchange_set_run_group": (C.c_int, [_H, _S, _S, _ERR]),
    "gamut_exchange_quantity_run_group": (C.c_int, [_H, _I64, _INTP, _BUF, _SZ, _ERR]),
    "gamut_exchange_declare_result": (C.c_int, [_H, _S, C.c_int, _ERR]),
    "gamut_exchange_quantity_is_result": (C.c_int, [_H, _I64, _INTP, _ERR]),
    "gamut_exchange_declare_input": (C.c_int, [_H, _S, _S, C.c_int, C.c_double, C.c_double, _ERR]),
    "gamut_exchange_quantity_input": (
        C.c_int, [_H, _I64, _INTP, _BUF, _SZ, _INTP, _F64P, _F64P, _ERR]),
    "gamut_exchange_add_constant": (C.c_int, [_H, _S, _S, C.c_int, C.c_void_p, _ERR]),
    "gamut_exchange_quantity_typed_values": (
        C.c_int, [_H, _I64, C.c_int, C.c_void_p, _I64, _U8P, _I64, _I64P, _I64P, _ERR]),
    "gamut_exchange_set_round_bits": (C.c_int, [_H, _S, C.c_int, _I64, _ERR]),
    "gamut_exchange_quantity_round_bits": (C.c_int, [_H, _I64, _INTP, _I64P, _ERR]),
    "gamut_exchange_set_component": (C.c_int, [_H, _S, _S, _S, _ERR]),
    "gamut_exchange_quantity_component": (
        C.c_int, [_H, _I64, _INTP, _BUF, _SZ, _BUF, _SZ, _ERR]),
    "gamut_exchange_set_relation": (
        C.c_int, [_H, _S, _S, _S, _S, C.c_int, C.c_double, _S, _ERR]),
    "gamut_exchange_quantity_relation": (
        C.c_int, [_H, _I64, _INTP, _BUF, _SZ, _BUF, _SZ, _BUF, _SZ, _INTP, _F64P,
                  _BUF, _SZ, _ERR]),
    "gamut_exchange_quantity_dtype": (C.c_int, [_H, _I64, _INTP, _ERR]),
    "gamut_exchange_plan_quantity": (
        C.c_int, [_H, _S, _S, _S, _SP, _I64, C.c_int, C.c_int, _INTP, _I64P, _I64,
                  _I64P, _I64P, _ERR]),
    "gamut_exchange_add_typed_quantity": (
        C.c_int, [_H, _S, _S, _S, _SP, _I64, C.c_int, C.c_void_p, _I64, _U8P, _I64, _ERR]),
    "gamut_exchange_add_cell_quantity": (
        C.c_int, [_H, _S, _S, _S, _SP, _I64, C.c_int, C.c_void_p, _I64, _U8P, _I64, _ERR]),
    "gamut_exchange_changing_cell_block": (
        C.c_int, [_H, _I64, _S, _I64P, _I64, _SPANP, _I64, _I64P, _I64, C.c_int, C.c_void_p,
                  _I64, _U8P, _I64, _I64P, _I64, _I64P, _I64, _I64P, _I64P, _ERR]),
    "gamut_exchange_typed_block": (
        C.c_int, [_H, _I64, _S, _I64P, _I64, _SPANP, _I64, _I64P, _I64, C.c_int, C.c_void_p,
                  _I64, _U8P, _I64, _I64P, _I64, _I64P, _I64, _I64P, _I64P, _ERR]),
    "gamut_exchange_cell_block": (
        C.c_int, [_H, _I64, _S, _I64P, _I64, _SPANP, _I64, _I64P, _I64, C.c_int, C.c_void_p,
                  _I64, _U8P, _I64, _I64P, _I64P, _ERR]),
    "gamut_exchange_format": (_S, []),
    "gamut_exchange_new": (C.c_int, [_HP, _ERR]),
    "gamut_exchange_release": (None, [_H]),
    "gamut_exchange_set_notes": (C.c_int, [_H, C.POINTER(_Note), _I64, _ERR]),
    "gamut_exchange_note_count": (C.c_int, [_H, _I64P, _ERR]),
    "gamut_exchange_note_at": (
        C.c_int, [_H, _I64, _BUF, _SZ, _INTP, _BUF, _SZ, _I64P, _F64P, _ERR]),
    "gamut_exchange_set_text": (C.c_int, [_H, _S, _S, _ERR]),
    "gamut_exchange_set_revision": (C.c_int, [_H, _I64, C.c_int, _I64, _ERR]),
    "gamut_exchange_set_rows": (C.c_int, [_H, _I64P, _I64, _ERR]),
    "gamut_exchange_add_support_nd": (C.c_int, [_H, _S, _S, _I64, _I64P, _I64, _F64P, _I64, _ERR]),
    "gamut_exchange_support_group": (C.c_int, [_H, _I64, _INTP, _BUF, _SZ, _ERR]),
    "gamut_exchange_changing_cell_info": (C.c_int, [_H, _I64, _INTP, _I64P, _I64P, _I64P, _ERR]),
    "gamut_exchange_changing_cells": (
        C.c_int, [_H, _I64, _I64P, _I64, _I64P, _I64, _U8P, _I64, _I64P, _I64, _I64P, _I64, _ERR]),
    "gamut_exchange_set_changing_cells": (
        C.c_int, [_H, _S, _I64P, _I64, _I64P, _I64, _U8P, _I64, _I64P, _I64, _I64P, _I64, _ERR]),
    "gamut_exchange_set_cells": (
        C.c_int, [_H, _S, _I64P, _I64, _U8P, _I64, _I64P, _I64, _I64P, _I64, _ERR]),
    "gamut_exchange_add_position_field_support": (
        C.c_int, [_H, _S, _S, _I64, _I64P, _I64, _F64P, _I64, _S, _ERR]),
    "gamut_exchange_position_field_support": (
        C.c_int, [_H, _I64, _I64, _BUF, _SZ, _I64P, _I64, _INTP, _F64P, _I64, _ERR]),
    "gamut_exchange_row_positions": (C.c_int, [_H, _I64, _I64, _I64, _F64P, _I64, _ERR]),
    "gamut_exchange_add_moving_support": (
        C.c_int, [_H, _S, _S, _I64, _I64P, _I64, _I64P, _I64, _F64P, _I64, _I64P, _I64,
                  _S, _ERR]),
    "gamut_exchange_add_changing_support_with_group": (
        C.c_int, [_H, _S, _S, _I64, _I64P, _I64, _I64P, _I64, _I64P, _I64, _F64P, _I64, _I64P, _I64,
                  _S, _ERR]),
    "gamut_exchange_add_coordinate_axis": (C.c_int, [_H, _S, _S, _F64P, _I64, _ERR]),
    "gamut_exchange_add_index_axis": (C.c_int, [_H, _S, _I64, _ERR]),
    "gamut_exchange_add_label_axis": (C.c_int, [_H, _S, _SP, _I64, _ERR]),
    "gamut_exchange_options_new": (C.c_int, [_HP, _ERR]),
    "gamut_exchange_options_set": (C.c_int, [_H, _S, _S, _ERR]),
    "gamut_exchange_options_release": (None, [_H]),
    "gamut_exchange_set_for_reader": (C.c_int, [_S, _ERR]),
    "gamut_exchange_create_with": (C.c_int, [_H, _S, _H, _ERR]),
    "gamut_exchange_open_with": (C.c_int, [_S, _H, _HP, _ERR]),
    "gamut_exchange_add_results": (
        C.c_int, [_H, _H, _I64, _S, C.c_int, C.c_int, _I64P, _SP, _I64, _H, _I64P, _I64P,
                  _I64P, _ERR]),
    "gamut_exchange_begin_moving_support": (
        C.c_int, [_H, _S, _S, _I64, _I64P, _I64, _I64P, _I64, _I64P, _I64, _S, _ERR]),
    "gamut_exchange_begin_changing_support": (
        C.c_int, [_H, _S, _S, _I64, _I64P, _I64, _I64P, _I64, _I64P, _I64, _I64, _I64P, _I64, _S,
                  _ERR]),
    "gamut_exchange_write_instance": (
        C.c_int, [_H, _I64, _I64P, _I64, _F64P, _I64, _I64P, _U8P, _I64, _I64P, _I64, _I64P, _I64,
                  _ERR]),
    "gamut_exchange_finish_support": (C.c_int, [_H, _ERR]),
    "gamut_exchange_discard_support": (C.c_int, [_H, _ERR]),
    "gamut_exchange_instance_info": (C.c_int, [_H, _I64, _I64, _I64P, _I64P, _I64P, _ERR]),
    "gamut_exchange_instance": (
        C.c_int, [_H, _I64, _I64, _I64, _I64P, _I64, _F64P, _I64, _I64P, _U8P, _I64, _I64P, _I64,
                  _I64P, _I64, _ERR]),
    "gamut_exchange_row_instances": (C.c_int, [_H, _I64, _I64P, _I64, _I64P, _I64, _ERR]),
    "gamut_exchange_repack": (C.c_int, [_S, _S, _SP, _I64, _H, _ERR]),
    "gamut_exchange_new_at": (C.c_int, [_S, _H, _HP, _ERR]),
    "gamut_exchange_begin_typed_quantity": (
        C.c_int, [_H, _S, _S, _S, _SP, _I64, C.c_int, C.c_int, _I64P, _ERR]),
    "gamut_exchange_write_typed_values": (
        C.c_int, [_H, _I64, C.c_int, C.c_void_p, _I64, _U8P, _I64, _ERR]),
    "gamut_exchange_finish_quantity": (C.c_int, [_H, _ERR]),
    "gamut_exchange_discard_quantity": (C.c_int, [_H, _ERR]),
    "gamut_exchange_validate": (C.c_int, [_H, _ERR]),
    "gamut_exchange_checked": (C.c_int, [_H, _INTP, _ERR]),
    "gamut_exchange_set_display_name": (C.c_int, [_H, _S, _S, _ERR]),
    "gamut_exchange_display_name": (C.c_int, [_H, _S, _BUF, _SZ, _SZP, _INTP, _ERR]),
    "gamut_exchange_set_description": (C.c_int, [_H, _S, _S, _ERR]),
    "gamut_exchange_description": (C.c_int, [_H, _S, _BUF, _SZ, _SZP, _INTP, _ERR]),
    "gamut_exchange_create_revision_with": (C.c_int, [_H, _H, _I64, _S, _H, _I64P, _ERR]),
    "gamut_exchange_count": (C.c_int, [_H, C.c_int, _I64P, _ERR]),
    "gamut_exchange_find": (C.c_int, [_H, C.c_int, _S, _I64P, _ERR]),
    "gamut_exchange_get_text": (C.c_int, [_H, _S, _BUF, _SZ, _SZP, _INTP, _ERR]),
    "gamut_exchange_get_revision": (C.c_int, [_H, _INTP, _I64P, _INTP, _I64P, _ERR]),
    "gamut_exchange_rows": (C.c_int, [_H, _I64P, _I64, _I64P, _ERR]),
    "gamut_exchange_support": (C.c_int, [_H, _I64, _BUF, _SZ, _BUF, _SZ, _I64P, _ERR]),
    "gamut_exchange_support_dimensions": (C.c_int, [_H, _I64, _I64P, _ERR]),
    "gamut_exchange_support_sites_nd": (C.c_int, [_H, _I64, _I64, _I64P, _I64, _F64P, _I64, _ERR]),
    "gamut_exchange_cell_counts": (C.c_int, [_H, _I64, _I64P, _I64P, _ERR]),
    "gamut_exchange_cells": (
        C.c_int, [_H, _I64, _I64P, _I64, _U8P, _I64, _I64P, _I64, _I64P, _I64, _ERR]),
    "gamut_exchange_support_info": (
        C.c_int, [_H, _I64, _BUF, _SZ, _BUF, _SZ, _INTP, _I64P, _I64P, _I64P, _ERR]),
    "gamut_exchange_moving_support": (
        C.c_int, [_H, _I64, _I64, _I64P, _I64, _I64P, _I64, _F64P, _I64, _I64P, _I64,
                  _INTP, _BUF, _SZ, _ERR]),
    "gamut_exchange_support_catalog_nd": (
        C.c_int, [_H, _I64, _I64, _I64P, _I64, _I64P, _I64, _I64P, _I64, _F64P, _I64, _ERR]),
    "gamut_exchange_support_selection": (
        C.c_int, [_H, _I64, _I64P, _I64, _I64P, _I64, _I64P, _I64, _I64P, _ERR]),
    "gamut_exchange_quantity": (
        C.c_int, [_H, _I64, _BUF, _SZ, _BUF, _SZ, _BUF, _SZ, _I64P, _ERR]),
    "gamut_exchange_quantity_values": (C.c_int, [_H, _I64, _F64P, _I64, _ERR]),
    "gamut_exchange_quantity_info": (
        C.c_int, [_H, _I64, _BUF, _SZ, _BUF, _SZ, _BUF, _SZ, _I64P, _I64P, _ERR]),
    "gamut_exchange_quantity_dimension": (
        C.c_int, [_H, _I64, _I64, _INTP, _BUF, _SZ, _I64P, _ERR]),
    "gamut_exchange_axis": (C.c_int, [_H, _I64, _BUF, _SZ, _INTP, _BUF, _SZ, _I64P, _ERR]),
    "gamut_exchange_axis_coordinates": (C.c_int, [_H, _I64, _F64P, _I64, _ERR]),
    "gamut_exchange_axis_label": (C.c_int, [_H, _I64, _I64, _BUF, _SZ, _SZP, _ERR]),
    "gamut_exchange_add_correspondence": (C.c_int, [_H, _S, _S, _S, _I64P, _I64P, _I64, _ERR]),
    "gamut_exchange_correspondence": (
        C.c_int, [_H, _I64, _BUF, _SZ, _BUF, _SZ, _BUF, _SZ, _I64P, _ERR]),
    "gamut_exchange_correspondence_pairs": (C.c_int, [_H, _I64, _I64P, _I64P, _I64, _ERR]),
    "gamut_tree_new": (C.c_int, [_HP, _ERR]),
    "gamut_tree_free": (None, [_H]),
    "gamut_tree_set_array": (C.c_int, [_H, _S, C.c_int, C.c_void_p, _I64, C.c_int, _I64P, _ERR]),
    "gamut_tree_set_null": (C.c_int, [_H, _S, _ERR]),
    "gamut_tree_set_bool": (C.c_int, [_H, _S, C.c_int, _ERR]),
    "gamut_tree_set_int": (C.c_int, [_H, _S, _I64, _ERR]),
    "gamut_tree_set_float": (C.c_int, [_H, _S, C.c_double, _ERR]),
    "gamut_tree_set_string": (C.c_int, [_H, _S, _S, _ERR]),
    "gamut_tree_set_strings": (C.c_int, [_H, _S, C.POINTER(_S), _I64, _ERR]),
    "gamut_tree_set_dict": (C.c_int, [_H, _S, _ERR]),
    "gamut_tree_keys": (C.c_int, [_H, _S, _HP, _ERR]),
    "gamut_tree_kind": (C.c_int, [_H, _S, _INTP, _ERR]),
    "gamut_tree_scalar": (C.c_int, [_H, _S, _I64P, _F64P, _ERR]),
    "gamut_tree_strings": (C.c_int, [_H, _S, _HP, _ERR]),
    "gamut_tree_array_info": (C.c_int, [_H, _S, _INTP, _INTP, _I64P, C.c_int, _ERR]),
    "gamut_tree_array": (C.c_int, [_H, _S, C.c_void_p, _I64, _ERR]),
    "gamut_strings_count": (_I64, [_H]),
    "gamut_strings_get": (_S, [_H, _I64]),
    "gamut_strings_free": (None, [_H]),
    "gamut_exchange_identify": (C.c_int, [_S, _INTP, _ERR]),
    "gamut_exchange_create_contract_with": (
        C.c_int, [C.POINTER(_ContractSpec), _S, _H, _ERR]),
    "gamut_exchange_open_contract_with": (C.c_int, [_S, _H, _HP, _ERR]),
    "gamut_exchange_contract_view": (
        C.c_int, [_H, C.POINTER(C.POINTER(_ContractSpec)), _ERR]),
    "gamut_exchange_contract_release": (None, [_H]),
    "gamut_exchange_prepare_request_with": (
        C.c_int, [_H, _H, _I64P, _I64, _S, _I64, _H, _HP, _ERR]),
    "gamut_exchange_request_remark": (C.c_char_p, [_H, _I64]),
    "gamut_exchange_request_view": (C.c_int, [_H, C.POINTER(C.POINTER(_RequestInfo)), _ERR]),
    "gamut_exchange_request_set_text": (C.c_int, [_H, _S, _S, _ERR]),
    "gamut_exchange_request_set_notes": (C.c_int, [_H, C.POINTER(_Note), _I64, _ERR]),
    "gamut_exchange_publish_prediction_with": (
        C.c_int, [_H, _I64P, _I64, C.POINTER(_Answer), _I64, _S, _H, _ERR]),
    "gamut_exchange_request_release": (None, [_H]),
    "gamut_exchange_attribution_view": (
        C.c_int, [_H, C.POINTER(C.POINTER(_Attribution)), _ERR]),
}


def safe(text: str | bytes) -> str:
    """Text from a file, shown so that a terminal does not act on it:
    printable ASCII as is, backslash and every other byte as \\xNN."""
    data = text.encode("utf-8") if isinstance(text, str) else bytes(text)
    return "".join(chr(b) if 0x20 <= b < 0x7F and b != 0x5C else f"\\x{b:02X}" for b in data)


def safe_message(text: str | bytes) -> str:
    """A refusal as `safe` shows it, but for the backslashes, which a Windows
    path in it needs to be read."""
    return safe(text).replace("\\x5C", "\\")


class ExchangeError(Exception):
    """A call the library refused: the gamut/2 rule ("P2") when one applies,
    the path of what it refuses ("quantity/T_left"), and its message."""

    def __init__(self, call: str, err: _Error):
        self.call = call
        self.rule = err.rule.decode("ascii", "replace")
        self.path = err.path.decode("utf-8", "replace")
        self.message = err.message.decode("utf-8", "replace")
        where = (f" [{safe(err.rule)}]" if err.rule else "") + (
            f" at {safe(err.path)}" if err.path else "")
        super().__init__(f"{call}{where}: {safe_message(err.message)}")

    def __reduce__(self) -> tuple:
        # Exception rebuilds by calling the class with the one text it holds,
        # so a refusal in a worker process would not reach its parent.
        return copyreg.__newobj__, (type(self), *self.args), self.__dict__


def _optional_text(value: str | None, what: str) -> bytes | None:
    return None if value is None else _text(value, what)


def _text(value: str, what: str) -> bytes:
    if not isinstance(value, str):
        raise TypeError(f"{what}: a str is required, not {type(value).__name__}")
    if "\0" in value:
        raise ValueError(f"{what}: contains a NUL character")
    return value.encode("utf-8")


def _path(value: str | os.PathLike[str]) -> bytes:
    data = os.fsencode(os.fspath(value))
    if b"\0" in data:
        raise ValueError("a path contains a NUL byte")
    return data


def _int64(value: int, what: str) -> int:
    if isinstance(value, (bool, np.timedelta64)) or not isinstance(value, (int, np.integer)):
        raise TypeError(f"{what}: an integer is required, not {type(value).__name__}")
    if not -(2**63) <= int(value) < 2**63:
        raise ValueError(f"{what}: {int(value)} is outside int64")
    return int(value)


def _notes(entries: dict[str, str | int | float]):
    def entry(key, value):
        name = _text(key, "note key")
        if isinstance(value, str):
            return _Note(name, _NOTE_TEXT, _text(value, "note text"))
        if isinstance(value, (float, np.float64)):
            return _Note(name, _NOTE_FLOAT64, real=value)
        return _Note(name, _NOTE_INT64, integer=_int64(value, "note"))

    return (_Note * len(entries))(*(entry(k, v) for k, v in entries.items()))


def _not_plain(a, what: str, *dtypes: str) -> TypeError:
    """The refusal of what is not a plain array of one of these types."""
    given = f"an array of {a.dtype}" if type(a) is np.ndarray else (
        f"a {type(a).__module__}.{type(a).__name__}".replace("a builtins.", "a "))
    if isinstance(a, np.ma.MaskedArray):
        advice = "a mask would be dropped: give missing values by their reason codes, a uint8 array"
    elif getattr(getattr(a, "dtype", None), "kind", "") == "c" or isinstance(a, complex):
        advice = ("a complex value is two numbers: store the real and the imaginary part, for example on "
                  "a label axis with those names")
    elif getattr(getattr(a, "dtype", None), "kind", "") in ("U", "S", "T"):
        advice = "text is stored as the categories of a label"
    else:
        whole = getattr(getattr(a, "dtype", None), "kind", "") in ("i", "u", "b")
        to = "int64" if whole and "int64" in dtypes else dtypes[-1]
        advice = f"nothing is converted here; numpy.asarray(x, numpy.{to}) makes one"
    wanted = " or ".join(filter(None, [", ".join(dtypes[:-1]), dtypes[-1]]))
    return TypeError(f"{what}: a plain numpy.ndarray of native {wanted} is required, not {given} ({advice})")


def _array(a: np.ndarray, dtype: type, ndim: int, what: str) -> np.ndarray:
    # Exactly ndarray: a subclass may carry meaning the raw buffer does not,
    # such as a masked array's mask, which would be dropped silently.
    if type(a) is not np.ndarray:
        raise _not_plain(a, what, np.dtype(dtype).name)
    if a.dtype != np.dtype(dtype):
        raise TypeError(f"{what}: dtype {a.dtype} given, native {np.dtype(dtype)} required "
                        "(nothing is converted)")
    if a.ndim != ndim:
        raise ValueError(f"{what}: {a.ndim} axes given, {ndim} required (nothing is reshaped)")
    if not (a.flags.c_contiguous and a.flags.aligned):
        raise ValueError(f"{what}: an aligned C-contiguous array is required")
    return a


def _points(name, site_ids, points):
    _array(points, np.float64, 2, f"{name} points")
    if points.shape[0] != site_ids.size:
        raise ValueError(f"{name} points: shape {points.shape} given, "
                         f"expected one row per site ({site_ids.size})")


def _dtype_code(name, values):
    if type(values) is not np.ndarray or values.dtype not in _TYPES.values():
        raise _not_plain(values, name, "float32", "int64", "float64")
    return next(k for k, t in _TYPES.items() if t == values.dtype)


def _code_dtype(name, codes):
    if type(codes) is not np.ndarray or codes.dtype not in _CODES.values():
        raise _not_plain(codes, name, "int32", "int64")
    dtype = next(k for k, t in _CODES.items() if t == codes.dtype)
    _array(codes, _CODES[dtype], 1, name)
    return dtype


def _i64p(a: np.ndarray):
    return a.ctypes.data_as(_I64P)


def _f64p(a: np.ndarray):
    return a.ctypes.data_as(_F64P)


def _u8p(a: np.ndarray):
    return a.ctypes.data_as(_U8P)


def _names(values, what: str) -> list[bytes]:
    # Preserve order, and require the same axes for encoding and shape checks.
    if type(values) not in (list, tuple):
        raise TypeError(f"{what}: supply an ordered list or tuple of names")
    return [_text(v, what) for v in values]


def _strings(encoded: list[bytes]):
    """A const char* const* array, or NULL when empty."""
    return (C.c_char_p * len(encoded))(*encoded) if encoded else None


def _operation(op: _Operation) -> Operation:
    """A binding the library holds, without numbers."""
    def names(items, n):
        return [items[k].decode("utf-8") for k in range(n)]

    results = names(op.results, op.n_outputs)
    return Operation(op.name.decode("utf-8"), op.type.decode("utf-8"),
                     names(op.inputs, op.n_inputs),
                     dict(zip(results, names(op.outputs, op.n_outputs))),
                     repr=None if op.repr is None else op.repr.decode("utf-8"))


def _copied(items, n: int) -> np.ndarray:
    """n int64 values the library owns, copied."""
    if n == 0:
        return np.empty(0, dtype=np.int64)
    return np.ctypeslib.as_array(items, shape=(n,)).copy()


def _dimensions(dimensions, what: str) -> list[_Dimension]:
    if type(dimensions) not in (list, tuple):
        raise TypeError(f"{what} dimensions: supply an ordered list of (role, name, extent)")
    out = []
    for d in dimensions:
        if type(d) not in (list, tuple) or len(d) != 3:
            raise TypeError(f"{what}: each dimension is (role, name, extent)")
        role, name, extent = d
        if not isinstance(role, str) or role not in _ROLE_CODES:
            raise ValueError(f"{what}: dimension role {role!r} given, one of "
                             f"{', '.join(_ROLE_CODES)} required")
        out.append(_Dimension(_ROLE_CODES[role], _text(name, f"{what} dimension name"),
                              _int64(extent, f"{what} extent")))
    return out


class Library:
    """The built shared library (libgamut3), loaded from an explicit path."""

    def __init__(self, path: str | os.PathLike[str]):
        full = os.path.abspath(os.fspath(path))
        if not os.path.isfile(full):
            raise FileNotFoundError(f"no library at {full}")
        self._bind(C.CDLL(full), full)

    @classmethod
    def _loaded(cls, dll: C.CDLL, path: str) -> Library:
        """The gamut/2 interface of a library another binding has loaded."""
        lib = cls.__new__(cls)
        lib._bind(dll, path)
        return lib

    def _bind(self, dll: C.CDLL, path: str) -> None:
        self._dll, self.path, self._fn = dll, path, {}
        for name, (restype, argtypes) in _SIGNATURES.items():
            try:
                # Indexing makes a new function object: attribute access
                # would share, and retype, the one another binding uses.
                fn = dll[name]
            except AttributeError:
                raise ValueError(f"{path} lacks {name}. Use the core from the same release "
                                 "as this Python package.") from None
            fn.restype, fn.argtypes = restype, argtypes
            self._fn[name] = fn
        self.format = self._fn["gamut_exchange_format"]().decode("ascii", "replace")
        if self.format != FORMAT:
            raise ValueError(f"{path} writes {safe(self.format)}, not {FORMAT}. "
                             "Use the core from the same release as this Python package.")

    def call(self, name: str, *args) -> _Error:
        """Calls one function, adding the error argument; raises
        ExchangeError on failure. A success returns the error structure,
        whose message may hold a notice."""
        err = _Error()
        if self._fn[name](*args, C.byref(err)) != 0:
            raise ExchangeError(name, err)
        return err

    def _strings(self, name: str, *args) -> list[str]:
        """Calls a function whose last output is a gamut_strings list."""
        h = _H()
        self.call(name, *args, C.byref(h))
        try:
            return [self._fn["gamut_strings_get"](h, k).decode("utf-8")
                    for k in range(self._fn["gamut_strings_count"](h))]
        finally:
            self._fn["gamut_strings_free"](h)

    def _numbers(self, tree: int, prefix: str = "") -> dict:
        """A copy of the data dictionary at `prefix` of a tree the caller
        keeps alive: arrays as stored, uint8 as raw bytes."""
        out = {}
        for key in self._strings("gamut_tree_keys", tree, _text(prefix, "numbers key")):
            path = f"{prefix}/{key}" if prefix else key
            at, kind = _text(path, "numbers key"), C.c_int()
            self.call("gamut_tree_kind", tree, at, C.byref(kind))
            if kind.value == _TREE_NULL:
                out[key] = None
            elif kind.value in (_TREE_BOOL, _TREE_INT, _TREE_FLOAT):
                integer, real = _I64(), C.c_double()
                self.call("gamut_tree_scalar", tree, at, C.byref(integer), C.byref(real))
                out[key] = {_TREE_BOOL: bool(integer.value), _TREE_INT: integer.value,
                            _TREE_FLOAT: real.value}[kind.value]
            elif kind.value == _TREE_STRING:
                out[key] = self._strings("gamut_tree_strings", tree, at)[0]
            elif kind.value == _TREE_STRINGS:
                out[key] = self._strings("gamut_tree_strings", tree, at)
            elif kind.value == _TREE_DICT:
                out[key] = self._numbers(tree, path)
            elif kind.value == _TREE_NUMBERS:
                dtype, rank, shape = C.c_int(), C.c_int(), (_I64 * 32)()
                self.call("gamut_tree_array_info", tree, at, C.byref(dtype), C.byref(rank), shape,
                          len(shape))
                if dtype.value not in _TREE_ARRAYS:
                    raise ValueError(f"numbers {safe(path)}: unknown element type {dtype.value}. "
                                     "Use this code with a library from the same checkout.")
                a = np.empty(tuple(shape[:rank.value]), dtype=_TREE_ARRAYS[dtype.value])
                self.call("gamut_tree_array", tree, at, a.ctypes.data, a.nbytes)
                out[key] = a.astype(bool) if a.dtype == np.int8 else a
            else:
                raise ValueError(f"numbers {safe(path)}: unknown kind {kind.value}. Use this "
                                 "code with a library from the same checkout.")
        return out

    def _tree(self, numbers: dict) -> int | None:
        """A gamut_tree holding `numbers`, for the caller to free, or None,
        an empty dictionary, when there are none."""
        if type(numbers) is not dict:
            raise TypeError("numbers: supply a dictionary")
        if not numbers:
            return None
        h = _H()
        self.call("gamut_tree_new", C.byref(h))
        try:
            self._fill_tree(h, numbers, "")
        except BaseException:
            self._fn["gamut_tree_free"](h)
            raise
        return h.value

    def _fill_tree(self, h, numbers: dict, prefix: str) -> None:
        for key, a in numbers.items():
            what = f"numbers {prefix}{key}"
            if isinstance(key, str) and "/" in key:   # a path into dictionaries to the core
                raise ValueError(f"{what}: a key holds no '/'")
            at = _text(prefix + key if isinstance(key, str) else key, "numbers key")
            if a is None:
                self.call("gamut_tree_set_null", h, at)
            elif type(a) is bool:
                self.call("gamut_tree_set_bool", h, at, a)
            elif type(a) is int:
                self.call("gamut_tree_set_int", h, at, _int64(a, what))
            elif type(a) is float:
                self.call("gamut_tree_set_float", h, at, a)
            elif type(a) is str:
                self.call("gamut_tree_set_string", h, at, _text(a, what))
            elif type(a) is list and all(type(x) is str for x in a):
                items = (_S * max(len(a), 1))(*[_text(x, what) for x in a])
                self.call("gamut_tree_set_strings", h, at, items, len(a))
            elif type(a) is dict:
                self.call("gamut_tree_set_dict", h, at)
                self._fill_tree(h, a, f"{prefix}{key}/")
            elif type(a) is np.ndarray and (a.dtype in _NUMBERS or a.dtype == bool):
                _array(a, a.dtype, a.ndim, what)
                shape = np.array(a.shape, dtype=np.int64)
                self.call("gamut_tree_set_array", h, at, _NUMBERS.get(a.dtype, 2),
                          a.ctypes.data, a.size, a.ndim, _i64p(shape))
            else:
                raise TypeError(f"{what}: a native bool, uint8, int32, int64 or float64 array, a "
                                "text, a list of texts, a bool, int or float, None or a "
                                "dictionary of these is required")

    def new_study(self, path: str | os.PathLike[str] | None = None, *,
                  compression: int | None = None, shuffle: bool | None = None) -> Study:
        """An empty study to build. With `path` it is built straight into
        that new file: values go to the disk as they are supplied, so the
        study can be larger than memory, and create(path) finishes it. The
        options are then given here and not to create."""
        h = _H()
        if path is None:
            if compression is not None or shuffle is not None:
                raise ValueError("compression and shuffle belong to a study built into a file; "
                                 "give them to create, or give new_study a path")
            self.call("gamut_exchange_new", C.byref(h))
        else:
            with _Options(self, compression=compression, shuffle=shuffle) as options:
                self.call("gamut_exchange_new_at", _path(path), options, C.byref(h))
        return Study(self, h)

    def open_study(self, path: str | os.PathLike[str], *, check: str = "as_read",
                   memory: int | None = None) -> Study:
        """A gamut/2 study or prediction file as a study the builders
        refuse. Its values stay in the file and each is checked before it is
        returned; check="all" checks the whole file first and brings it into
        memory. `memory` bounds the bytes that values may take together, half
        of the computer's memory unless given."""
        h = _H()
        with _Options(self, check=check, memory=memory) as options:
            self.call("gamut_exchange_open_with", _path(path), options, C.byref(h))
        return Study(self, h)

    def open_contract(self, path: str | os.PathLike[str], *,
                      memory: int | None = None) -> Contract:
        """A gamut/2 model contract file, checked. Opening it runs
        nothing."""
        h = _H()
        with _Options(self, memory=memory) as options:
            self.call("gamut_exchange_open_contract_with", _path(path), options, C.byref(h))
        return Contract(self, h)

    def set_for_reader(self, version: str) -> None:
        """The version of gamut/2 that this process writes from now on where
        a call does not say: "3.1", or "3.0" for receivers that have Gamut
        3.0."""
        self.call("gamut_exchange_set_for_reader", _text(version, "version"))

    def repack(self, source: str | os.PathLike[str], path: str | os.PathLike[str], *,
               complete: tuple[str, ...] = (), memory: int | None = None,
               for_reader: str | None = None, compression: int | None = None,
               shuffle: bool | None = None) -> str:
        """Writes the study or model at `source` again to a new file at
        `path` as Gamut stores it, every value checked: a file that netCDF,
        xarray, h5py or h5repack saved, one of version 3.0 to compress, or
        one for a reader that has Gamut 3.0 (for_reader="3.0"). `complete`
        names arrays that you know to be wholly written where the file does
        not show it; a refusal lists them. Returns the library's notice
        after publication."""
        names = _names(complete, "complete")
        with _Options(self, memory=memory, for_reader=for_reader, compression=compression,
                      shuffle=shuffle) as options:
            err = self.call("gamut_exchange_repack", _path(source), _path(path), _strings(names),
                            len(names), options)
        return err.message.decode("utf-8", "replace")

    def identify(self, path: str | os.PathLike[str]) -> int:
        """The reader a file declares, from its root alone: V1_DATA or
        V1_MODEL (gamut/1, gamut.open), STUDY (open_study) or
        CONTRACT (open_contract). Nothing else is checked: open the file
        before using it."""
        reader = C.c_int()
        self.call("gamut_exchange_identify", _path(path), C.byref(reader))
        return reader.value


class _Options:
    """The options of one call as the library takes them; None leaves one at
    its default."""

    def __init__(self, lib: Library, **options):
        self._lib, self._handle = lib, None
        self._given = {k: v for k, v in options.items() if v is not None}

    def __enter__(self) -> C.c_void_p | None:
        if not self._given:
            return None
        self._handle = _H()
        self._lib.call("gamut_exchange_options_new", C.byref(self._handle))
        try:
            for key, value in self._given.items():
                if type(value) is bool:
                    value = int(value)
                elif not isinstance(value, str):
                    value = _int64(value, key)
                self._lib.call("gamut_exchange_options_set", self._handle, _text(key, key),
                               _text(str(value), key))
        except BaseException:
            self.__exit__()
            raise
        return self._handle

    def __exit__(self, *exc) -> None:
        if self._handle is not None:
            self._lib._fn["gamut_exchange_options_release"](self._handle)
            self._handle = None


class _Handle:
    """Exactly one Python owner per native handle. A view keeps the owner
    alive, but cannot outlive an explicit release of that owner."""

    _release: str
    _what: str

    def __init__(self, lib: Library, handle: C.c_void_p, owner: Contract | Request | None = None):
        self._lib, self._h, self._owner = lib, handle, owner

    def __copy__(self):
        raise TypeError(f"a {self._what} handle cannot be copied")

    def __deepcopy__(self, memo):
        raise TypeError(f"a {self._what} handle cannot be copied")

    def __enter__(self) -> Self:
        return self

    def __exit__(self, *exc) -> None:
        self.release()

    def __del__(self) -> None:
        if getattr(self, "_h", None) is not None:
            self.release()

    def release(self) -> None:
        """Release the handle once. Releasing a view leaves its owner open."""
        h, self._h = self._h, None
        if h is not None and self._owner is None:
            self._lib._fn[self._release](h)

    def _live(self) -> C.c_void_p:
        if self._owner is not None:
            self._owner._live()
        if self._h is None:
            raise ValueError(f"this {self._what} has been released")
        return self._h


def _study(value, what: str) -> C.c_void_p:
    """The handle of a study given to another call."""
    if not isinstance(value, Study):
        raise TypeError(f"{what}: a study of gamut.exchange is required (new_study or open_study), "
                        f"not a {type(value).__module__}.{type(value).__name__}")
    return value.handle


class Study(_Handle):
    """One in-memory study. A contract's layout or a request's inputs
    give a read-only view of the study held by that owner."""

    _release, _what = "gamut_exchange_release", "study"

    @property
    def handle(self) -> C.c_void_p:
        """The library's handle, valid until this study is released."""
        return self._live()

    def _call(self, name: str, *args) -> _Error:
        return self._lib.call(name, self.handle, *args)

    # Building

    def set_notes(self, entries: dict[str, str | int | float]) -> None:
        """Replace all public notes. An empty dictionary clears them."""
        notes = _notes(entries)
        self._call("gamut_exchange_set_notes", notes, len(notes))

    def set_text(self, key: str, value: str | None) -> None:
        """Set one text of the file, or remove it with None. key is
        "file_id", "title", "license", "source", "references", "note" or
        "marking". A study to be saved gets a file_id and revision 1 when it
        has none. A results file names the study it was computed from in
        "computed_from_version_id". A study names the files it was made from,
        such as the family of shapes of a sweep, in "derived_from_version_ids",
        and a model's layout the studies it was trained on in
        "trained_on_version_ids", both joined by "/"."""
        self._call("gamut_exchange_set_text", _text(key, "key"),
                   None if value is None else _text(value, key))

    def set_display_name(self, name: str, display: str | None) -> None:
        """A name for people, such as "L/D", for the support, axis, quantity,
        label or correspondence `name`; None removes it. Nothing refers to
        it."""
        self._call("gamut_exchange_set_display_name", _text(name, "name"),
                   _optional_text(display, "display name"))

    def display_name(self, name: str) -> str | None:
        """The name for people of `name`, or None."""
        return self._shown("gamut_exchange_display_name", name, DISPLAY_SIZE)

    def set_description(self, name: str, description: str | None) -> None:
        """What a support, axis, quantity, label or correspondence is, in words
        of at most 4096 bytes; None removes it. Say what its name and units leave
        open: a sign convention, gauge or absolute pressure, a coordinate frame,
        what a mean or a standard deviation was taken over."""
        self._call("gamut_exchange_set_description", _text(name, "name"),
                   _optional_text(description, "description"))

    def description(self, name: str) -> str | None:
        """What `name` is, in the producer's words, or None."""
        return self._shown("gamut_exchange_description", name, DESCRIPTION_SIZE)

    def _shown(self, call: str, name: str, size: int) -> str | None:
        shown, length, present = C.create_string_buffer(size), _SZ(), C.c_int()
        self._call(call, _text(name, "name"), shown, size, C.byref(length), C.byref(present))
        return shown.raw[: length.value].decode("utf-8") if present.value else None

    def validate(self) -> None:
        """Checks every rule for every value, also of a study larger than
        memory. Raises on the first violation."""
        self._call("gamut_exchange_validate")

    @property
    def checked(self) -> bool:
        """Whether every value has been checked: False for an opened study
        until validate has succeeded, unless it was opened with check="all"."""
        every = C.c_int()
        self._call("gamut_exchange_checked", C.byref(every))
        return bool(every.value)

    def set_revision(self, revision: int, parent: int | None = None) -> None:
        """Number this study, from 1, under its file_id, which is set first;
        parent is the earlier revision it derives from."""
        self._call("gamut_exchange_set_revision", _int64(revision, "revision"),
                   0 if parent is None else 1, 0 if parent is None else _int64(parent, "parent"))

    def set_rows(self, ids: np.ndarray) -> None:
        """The int64 row IDs, unique and not negative, in row order. Set them
        before any quantity, row label, or moving or changing support."""
        _array(ids, np.int64, 1, "row IDs")
        self._call("gamut_exchange_set_rows", _i64p(ids), ids.size)

    def add_support(self, name: str, units: str, site_ids: np.ndarray,
                    points: np.ndarray) -> None:
        """A fixed support: int64 site IDs and float64 points
        [sites, dimensions], one, two or three coordinates per site."""
        _array(site_ids, np.int64, 1, f"{name} site IDs")
        _points(name, site_ids, points)
        self._call("gamut_exchange_add_support_nd", _text(name, "name"), _text(units, "units"),
                   points.shape[1], _i64p(site_ids), site_ids.size, _f64p(points), points.size)

    def add_moving_support(self, name: str, units: str, instance_ids: np.ndarray,
                           site_ids: np.ndarray, points: np.ndarray, selectors: np.ndarray,
                           group: str | None = None) -> None:
        """Absolute positions [instances, sites, dimensions], one selector per row.
        With a group, the selected instance ID equals the row's dictionary code."""
        _array(instance_ids, np.int64, 1, f"{name} instance IDs")
        _array(site_ids, np.int64, 1, f"{name} site IDs")
        _array(selectors, np.int64, 1, f"{name} selectors")
        _array(points, np.float64, 3, f"{name} points")
        if points.shape[:2] != (instance_ids.size, site_ids.size):
            raise ValueError(f"{name} points: expected one point per instance and site")
        self._call("gamut_exchange_add_moving_support", _text(name, "name"), _text(units, "units"),
                   points.shape[2], _i64p(instance_ids), instance_ids.size,
                   _i64p(site_ids), site_ids.size, _f64p(points), points.size,
                   _i64p(selectors), selectors.size, None if group is None else _text(group, "group"))

    def add_position_field_support(self, name: str, units: str, site_ids: np.ndarray, vector: str,
                                   *, dimensions: int | None = None,
                                   reference: np.ndarray | None = None) -> None:
        """A support whose positions differ from row to row and are fields: for a
        shape that a model computes or takes, or one measured with an
        uncertainty. Then add one field per direction, [rows, sites] in
        `units`, and name each with `set_component(field, vector, "x")`. A
        standard deviation or quantile of such a field (`set_relation`) says how
        certain the position is.
        `reference`, float64 [sites, dimensions], is a shape to compare with,
        such as the design. No row has it as its geometry. Without one, give
        `dimensions`."""
        _array(site_ids, np.int64, 1, f"{name} site IDs")
        if reference is not None:
            _points(name, site_ids, reference)
            if dimensions not in (None, reference.shape[1]):
                raise ValueError(f"{name}: dimensions is {dimensions} and the reference has "
                                 f"{reference.shape[1]} coordinates per site")
            dimensions = reference.shape[1]
        elif dimensions is None:
            raise ValueError(f"{name}: give dimensions, 1, 2 or 3, or a reference shape")
        self._call("gamut_exchange_add_position_field_support", _text(name, "name"),
                   _text(units, "units"), _int64(dimensions, "dimensions"), _i64p(site_ids),
                   site_ids.size, None if reference is None else _f64p(reference),
                   0 if reference is None else reference.size, _text(vector, "vector"))

    def set_cells(self, support: str, ids: np.ndarray, types: np.ndarray,
                  offsets: np.ndarray, node_ids: np.ndarray) -> None:
        """Add ordered cells to a support that is not changing. Each node ID refers to a site."""
        self._set_cells(support, ids, types, offsets, node_ids, None)

    def set_changing_cells(self, support: str, instance_offsets: np.ndarray, ids: np.ndarray,
                           types: np.ndarray, offsets: np.ndarray, node_ids: np.ndarray) -> None:
        """Cell boundaries by instance, then incidence by local site ID."""
        _array(instance_offsets, np.int64, 1, "instance offsets")
        self._set_cells(support, ids, types, offsets, node_ids, instance_offsets)

    def _set_cells(self, support, ids, types, offsets, node_ids, instance_offsets):
        for a, what in ((ids, "cell IDs"), (offsets, "cell offsets"), (node_ids, "node IDs")):
            _array(a, np.int64, 1, what)
        _array(types, np.uint8, 1, "cell types")
        call, prefix = "gamut_exchange_set_cells", ()
        if instance_offsets is not None:
            call = "gamut_exchange_set_changing_cells"
            prefix = (_i64p(instance_offsets), instance_offsets.size)
        self._call(call, _text(support, "support"), *prefix, _i64p(ids), ids.size,
                   _u8p(types), types.size, _i64p(offsets), offsets.size,
                   _i64p(node_ids), node_ids.size)

    def add_changing_support(self, name: str, units: str, instance_ids: np.ndarray,
                             geometry: np.ndarray, site_ids: np.ndarray, points: np.ndarray,
                             selectors: np.ndarray, group: str | None = None) -> None:
        """A changing support, after the rows are set: a catalog of instance
        IDs, geometry offsets into the concatenated site IDs and points
        [sites, dimensions], and one zero-based catalog position per row. The library
        derives the row offsets and decides every structural rule."""
        for what, a in (("instance IDs", instance_ids), ("geometry offsets", geometry),
                        ("site IDs", site_ids), ("selectors", selectors)):
            _array(a, np.int64, 1, f"{name} {what}")
        _points(name, site_ids, points)
        self._call("gamut_exchange_add_changing_support_with_group", _text(name, "name"),
                   _text(units, "units"), points.shape[1], _i64p(instance_ids), instance_ids.size,
                   _i64p(geometry), geometry.size, _i64p(site_ids), site_ids.size,
                   _f64p(points), points.size, _i64p(selectors), selectors.size,
                   None if group is None else _text(group, "group"))

    def add_quantity(self, name: str, units: str, values: np.ndarray,
                     support: str | None = None) -> None:
        """A scalar quantity (values [rows]) or, on a support, a node quantity:
        values [rows, sites], or [samples] on a changing support."""
        self._add_values(name, units, values, (), support, None, 6)

    def add_coordinate_axis(self, name: str, units: str, coordinates: np.ndarray) -> None:
        """A fixed numeric axis, its coordinates kept in the given order."""
        _array(coordinates, np.float64, 1, f"{name} coordinates")
        self._call("gamut_exchange_add_coordinate_axis", _text(name, "name"),
                   _text(units, "units"), _f64p(coordinates), coordinates.size)

    def add_index_axis(self, name: str, length: int) -> None:
        """Positions with no physical coordinates or labels."""
        self._call("gamut_exchange_add_index_axis", _text(name, "name"), _int64(length, "length"))

    def add_label_axis(self, name: str, labels: list[str] | tuple[str, ...]) -> None:
        """A fixed labeled axis, its labels kept in the given order."""
        encoded = _names(labels, f"{name} labels")
        self._call("gamut_exchange_add_label_axis", _text(name, "name"), _strings(encoded),
                   len(encoded))

    def add_correspondence(self, name: str, from_support: str, to_support: str,
                           from_sites: np.ndarray, to_sites: np.ndarray) -> None:
        """Pair k claims that site from_sites[k] of from_support is site
        to_sites[k] of to_support. Both are int64 site IDs, one per pair."""
        _array(from_sites, np.int64, 1, f"{name} from site IDs")
        _array(to_sites, np.int64, 1, f"{name} to site IDs")
        # C reads both lists at one count.
        if from_sites.size != to_sites.size:
            raise ValueError(f"{name}: {from_sites.size} from site IDs and {to_sites.size} to "
                             "site IDs given; each pair holds one of each")
        self._call("gamut_exchange_add_correspondence", _text(name, "name"),
                   _text(from_support, "from support"), _text(to_support, "to support"),
                   _i64p(from_sites), _i64p(to_sites), from_sites.size)

    def add_typed_quantity(self, name: str, units: str, values: np.ndarray,
                           axes: tuple[str, ...] = (), support: str | None = None,
                           reasons: np.ndarray | None = None) -> None:
        """Supply native float32, int64 or float64 values per row or per node.
        reasons, when given, is uint8 of the same shape: 0 where the value is
        present, and beside a missing float, which is NaN, 1 (not observed),
        2 (failed), 3 (withheld) or 4 (unspecified)."""
        self._add_values(name, units, values, axes, support, reasons, _dtype_code(name, values))

    def add_quantity_in_parts(self, name: str, units: str, dtype: np.dtype | type, parts,
                              axes: tuple[str, ...] = (), support: str | None = None, *,
                              cells: bool = False) -> None:
        """A quantity supplied a part at a time, for one larger than memory.
        `parts` gives arrays of `dtype`, or (values, reasons) pairs of equal
        shape, that follow each other in the order of add_typed_quantity.
        Each is some whole rows, [k, sites, axes...], or one row,
        [sites, axes...] (on a changing support samples in place of rows and
        sites), or any number of values as a flat array in C order. A part
        that is refused drops the whole quantity."""
        dtype = np.dtype(dtype)
        if dtype not in _DTYPES:
            raise TypeError(f"{name}: dtype is float64, float32 or int64, not {dtype}")
        if cells and support is None:
            raise ValueError(f"{name}: a cell quantity names its support")
        given = _names(axes, f"{name} axes")
        where = 3 if cells else 1 if support is None else 2
        declaration = (_text(name, "name"), _text(units, "units"), _optional_text(support, "support"),
                       _strings(given), len(given), _DTYPES[dtype], where)
        extents, rank = (_I64 * (len(given) + 2))(), _I64()
        self._call("gamut_exchange_plan_quantity", *declaration, None, extents, len(extents),
                   C.byref(rank), None)
        row = tuple(extents[1:rank.value])
        self._call("gamut_exchange_begin_typed_quantity", *declaration, C.byref(_I64()))
        try:
            first = 0
            for part in parts:
                values, reasons = part if type(part) is tuple else (part, None)
                _array(values, dtype, getattr(values, "ndim", 1), f"{name} values")
                if values.ndim != 1 and values.shape != row and values.shape[1:] != row:
                    raise ValueError(f"{name}: a part of shape {values.shape} given; it is whole rows, "
                                     f"(k, {', '.join(map(str, row))}), or one row of shape {row}, or "
                                     "flat (nothing is reshaped)")
                if values.ndim != 1 and first % max(1, int(np.prod(row, dtype=np.int64))):
                    raise ValueError(f"{name}: rows are given where part of a row is written; finish "
                                     "that row with a flat part first")
                if reasons is not None:
                    _array(reasons, np.uint8, values.ndim, f"{name} reasons")
                    if reasons.shape != values.shape:
                        raise ValueError(f"{name}: reasons of shape {reasons.shape} beside "
                                         f"values of shape {values.shape}")
                if not values.size:
                    continue
                self._call("gamut_exchange_write_typed_values", first, _DTYPES[dtype],
                           values.ctypes.data, values.size,
                           None if reasons is None else _u8p(reasons),
                           0 if reasons is None else reasons.size)
                first += values.size
            self._call("gamut_exchange_finish_quantity")
        except BaseException:
            self._call("gamut_exchange_discard_quantity")
            raise

    def add_moving_support_in_parts(self, name: str, units: str, instance_ids: np.ndarray,
                                    site_ids: np.ndarray, points, selectors: np.ndarray, *,
                                    dimensions: int = 3, group: str | None = None) -> None:
        """A moving support whose positions do not fit in memory together.
        `points` gives one float64 array [sites, dimensions] for each
        instance, in the order of instance_ids; the rest is as
        add_moving_support takes it. In a study from new_study(path) each
        goes to the disk as it comes."""
        for what, ids in (("site IDs", site_ids), ("instance IDs", instance_ids),
                          ("selectors", selectors)):
            _array(ids, np.int64, 1, f"{name} {what}")
        self._call("gamut_exchange_begin_moving_support", _text(name, "name"),
                   _text(units, "units"), _int64(dimensions, "dimensions"), _i64p(instance_ids),
                   instance_ids.size, _i64p(site_ids), site_ids.size, _i64p(selectors),
                   selectors.size, _optional_text(group, "group"))
        self._supply_instances(name, instance_ids, ((None, p, None) for p in points), dimensions)

    def add_changing_support_in_parts(self, name: str, units: str, instance_ids: np.ndarray,
                                      site_counts: np.ndarray, instances, selectors: np.ndarray, *,
                                      dimensions: int = 3, cell_counts: np.ndarray | None = None,
                                      node_id_count: int = 0, group: str | None = None) -> None:
        """A changing support whose meshes do not fit in memory together.
        `instances` gives (site IDs, points, Cells or None) for each instance,
        in the order of instance_ids, with cell offsets from 0. site_counts
        and cell_counts are the sites and cells of each, and node_id_count
        the node IDs of all cells together. In a study from new_study(path)
        each goes to the disk as it comes."""
        _array(instance_ids, np.int64, 1, f"{name} instance IDs")
        _array(selectors, np.int64, 1, f"{name} selectors")
        ends = []
        for what, counts in (("site counts", site_counts), ("cell counts", cell_counts)):
            if counts is None:
                ends.append(None)
                continue
            _array(counts, np.int64, 1, f"{name} {what}")
            if counts.size != instance_ids.size:
                raise ValueError(f"{name}: {counts.size} {what} for {instance_ids.size} instances")
            ends.append(np.concatenate([np.zeros(1, np.int64), np.cumsum(counts)]))
        sites, cells = ends
        self._call("gamut_exchange_begin_changing_support", _text(name, "name"),
                   _text(units, "units"), _int64(dimensions, "dimensions"), _i64p(instance_ids),
                   instance_ids.size, _i64p(sites), sites.size,
                   None if cells is None else _i64p(cells), 0 if cells is None else cells.size,
                   _int64(node_id_count, "node_id_count"), _i64p(selectors), selectors.size,
                   _optional_text(group, "group"))
        self._supply_instances(name, instance_ids, instances, dimensions)

    def _supply_instances(self, name, instance_ids, parts, dimensions):
        none = np.empty(0, dtype=np.int64)
        try:
            given = 0
            for given, (sites, points, cells) in enumerate(parts, 1):
                if given > instance_ids.size:
                    raise ValueError(f"{name}: more parts than its {instance_ids.size} instances")
                at = int(instance_ids[given - 1])
                sites = none if sites is None else _array(sites, np.int64, 1, f"{name} site IDs")
                _array(points, np.float64, 2, f"{name} points")
                if points.shape[1] != dimensions:
                    raise ValueError(f"{name}, instance {at}: points of shape {points.shape} given "
                                     f"for {dimensions} dimensions")
                ids, types, offsets, nodes = (none, np.empty(0, np.uint8), none, none) \
                    if cells is None else cells
                for what, array, dtype in (("cell IDs", ids, np.int64), ("cell types", types, np.uint8),
                                           ("cell offsets", offsets, np.int64),
                                           ("node IDs", nodes, np.int64)):
                    _array(array, dtype, 1, f"{name} {what}")
                if ids.size != types.size:
                    raise ValueError(f"{name}, instance {at}: {ids.size} cell IDs and {types.size} types")
                self._call("gamut_exchange_write_instance", at, _i64p(sites), sites.size,
                           _f64p(points), points.size, _i64p(ids), _u8p(types), ids.size,
                           _i64p(offsets), offsets.size, _i64p(nodes), nodes.size)
            self._call("gamut_exchange_finish_support")
        except BaseException:
            self._call("gamut_exchange_discard_support")
            raise

    def add_cell_quantity(self, name: str, units: str, values: np.ndarray, support: str,
                          axes: tuple[str, ...] = (), reasons: np.ndarray | None = None) -> None:
        """Values [rows, cells, axes...] or [cell samples, axes...] on changing cells."""
        self._add_values(name, units, values, axes, support, reasons, _dtype_code(name, values),
                         cells=True)

    def add_constant(self, name: str, units: str, value: np.ndarray) -> None:
        """One native value for the entire study, including a study with zero rows."""
        code = _dtype_code(name, value)
        _array(value, _TYPES[code], 0, name)
        self._call("gamut_exchange_add_constant", _text(name, "name"), _text(units, "units"),
                   code, value.ctypes.data)

    def dtype(self, name: str) -> np.dtype:
        """The element type a quantity stores: float64, float32 or int64."""
        code = C.c_int()
        self._call("gamut_exchange_quantity_dtype", self._find(QUANTITIES, name), C.byref(code))
        return np.dtype(_TYPES[code.value])

    def constant(self, name: str) -> np.ndarray:
        """Return a rank-zero array with the recorded precision."""
        if self.describe(name)[2]:
            raise ValueError(f"{name} has dimensions, expected a constant")
        i, code = self._find(QUANTITIES, name), C.c_int()
        self._call("gamut_exchange_quantity_dtype", i, C.byref(code))
        value = np.empty((), dtype=_TYPES[code.value])
        self._call("gamut_exchange_quantity_typed_values", i, code.value, value.ctypes.data,
                   1, None, 0, None, None)
        return value

    def set_round_bits(self, name: str, bits: int | None) -> None:
        """Record a prior BitRound declaration or clear it. Values stay unchanged."""
        self._call("gamut_exchange_set_round_bits", _text(name, "name"),
                   int(bits is not None), 0 if bits is None else _int64(bits, "round_bits"))

    def round_bits(self, name: str) -> int | None:
        """Return the declared mantissa count, if any."""
        present, bits = C.c_int(), _I64()
        self._call("gamut_exchange_quantity_round_bits", self._find(QUANTITIES, name),
                   C.byref(present), C.byref(bits))
        return bits.value if present.value else None

    def set_component(self, name: str, vector: str | None, axis: str | None) -> None:
        """Name a field's vector and direction. Pass two None values to clear both."""
        self._call("gamut_exchange_set_component", _text(name, "name"),
                   _optional_text(vector, "vector"), _optional_text(axis, "axis"))

    def component(self, name: str) -> tuple[str, str] | None:
        """Return (vector name, axis) if the producer declared both."""
        vector = C.create_string_buffer(NAME_SIZE)
        axis = C.create_string_buffer(NAME_SIZE)
        present = C.c_int()
        self._call("gamut_exchange_quantity_component", self._find(QUANTITIES, name),
                   C.byref(present), vector, NAME_SIZE, axis, NAME_SIZE)
        if not present.value:
            return None
        return vector.value.decode("utf-8"), axis.value.decode("utf-8")

    def set_relation(self, name: str, of: str | None, *, statistic: str | None = None,
                     q: float | None = None, method: str | None = None,
                     with_respect_to: str | None = None) -> None:
        """Describe a result by name. Pass only of=None to clear a declaration."""
        self._call("gamut_exchange_set_relation", _text(name, "name"), _optional_text(of, "of"),
                   _optional_text(statistic, "statistic"), _optional_text(method, "method"),
                   q is not None, 0. if q is None else q,
                   _optional_text(with_respect_to, "with_respect_to"))

    def relation(self, name: str) -> dict[str, str | float] | None:
        """Return only the fields the producer declared."""
        fields = {k: C.create_string_buffer(DISPLAY_SIZE)
                  for k in ("of", "statistic", "method", "with_respect_to")}
        present, has_q, q = C.c_int(), C.c_int(), C.c_double()
        self._call("gamut_exchange_quantity_relation", self._find(QUANTITIES, name),
                   C.byref(present), fields["of"], DISPLAY_SIZE, fields["statistic"], DISPLAY_SIZE,
                   fields["method"], DISPLAY_SIZE, C.byref(has_q), C.byref(q),
                   fields["with_respect_to"], DISPLAY_SIZE)
        if not present.value:
            return None
        result = {k: v.value.decode("utf-8") for k, v in fields.items() if v.value}
        if has_q.value:
            result["q"] = q.value
        return result

    def add_quantity_on_axes(self, name: str, units: str, values: np.ndarray,
                             axes: list[str] | tuple[str, ...], support: str | None = None,
                             reasons: np.ndarray | None = None) -> None:
        """A quantity with fixed axes: values [rows, axes...] or, on a support,
        [rows, sites, axes...] (fixed or moving) or [samples, axes...] (changing), C
        order. reasons, when given, is uint8 of the same shape, a reason code
        per value. None means every value is present. The library decides
        whether values and codes agree."""
        self._add_values(name, units, values, axes, support, reasons, 6)

    def _add_values(self, name, units, values, axes, support, reasons, code, *, cells=False):
        encoded = _names(axes, f"{name} axes")
        declaration = (_text(name, "name"), _text(units, "units"),
                       None if support is None else _text(support, "support"),
                       _strings(encoded), len(encoded), code)
        association = _CELL_VALUES if cells else _ROW_VALUES if support is None else _SITE_VALUES
        capacity = len(encoded) + 2
        roles, extents, rank = (C.c_int * capacity)(), (_I64 * capacity)(), _I64()
        self._call("gamut_exchange_plan_quantity", *declaration, association,
                   roles, extents, capacity, C.byref(rank), None)
        want = tuple(extents[:rank.value])
        _array(values, _TYPES[code], len(want), name)
        if values.shape != want:
            shown = ", ".join(_ROLES[r] for r in roles[:rank.value])
            why = ("this study has no rows: call set_rows first, or give zero rows in a contract's layout"
                   if _ROLES[roles[0]] == "row" and not self.row_count() else "nothing is reshaped")
            raise ValueError(f"{name}: shape {values.shape} given, {want} required for "
                             f"{shown} ({why})")
        if reasons is not None:
            _array(reasons, np.uint8, len(want), f"{name} reasons")
            if reasons.shape != values.shape:
                raise ValueError(f"{name} reasons: shape {reasons.shape} given, the values' "
                                 f"{values.shape} required")
        writer = "gamut_exchange_add_cell_quantity" if cells else "gamut_exchange_add_typed_quantity"
        self._call(writer, *declaration, values.ctypes.data, values.size,
                   None if reasons is None else _u8p(reasons),
                   0 if reasons is None else reasons.size)

    def declare_input(self, name: str, role: str | None,
                      bounds: tuple[float, float] | None = None) -> None:
        """Declare an existing row quantity or field as an input: role "design",
        "condition" or, for a scalar, "time", and optionally its (lower, upper) bounds, both of them, in its units.
        role=None clears the declaration."""
        try:
            lo, hi = map(C.c_double, (0.0, 0.0) if bounds is None else bounds)
        except (TypeError, ValueError):
            raise TypeError(f"{name}: bounds are two numbers, (lower, upper), or None for no "
                            f"bounds, not {bounds!r}") from None
        self._call("gamut_exchange_declare_input", _text(name, "name"),
                   None if role is None else _text(role, "role"), bounds is not None, lo, hi)

    def declare_result(self, name: str, result: bool = True) -> None:
        """State that an existing row quantity or field is a result, in place
        of an input declaration. A quantity without either is one of which
        nobody said what it is. result=False states nothing."""
        if not isinstance(result, bool):
            raise TypeError(f"{name}: result is True or False, not {result!r}")
        self._call("gamut_exchange_declare_result", _text(name, "name"), result)

    def is_result(self, name: str) -> bool:
        """Whether the file says that this quantity is a result. False where
        it does not say, and for an input or a constant. In a model or a
        prediction an operation that gives the quantity says it."""
        out = C.c_int()
        self._call("gamut_exchange_quantity_is_result", self._find(QUANTITIES, name), C.byref(out))
        return bool(out.value)

    def input(self, name: str) -> tuple[str, tuple[float, float] | None] | None:
        """Declared input role and optional limits, or None when no input was
        declared. `is_result` tells a stated result from one of which nobody
        said what it is."""
        present, limited = C.c_int(), C.c_int()
        role = C.create_string_buffer(NAME_SIZE)
        lo, hi = C.c_double(), C.c_double()
        self._call("gamut_exchange_quantity_input", self._find(QUANTITIES, name),
                   C.byref(present), role, NAME_SIZE, C.byref(limited), C.byref(lo), C.byref(hi))
        if present.value:
            return role.value.decode("utf-8"), (lo.value, hi.value) if limited.value else None
        return None

    def add_row_label(self, name: str, role: str, categories: list[str], codes: np.ndarray) -> None:
        """One code per row, int32 or int64, each indexing the supplied list
        of categories from 0. role is "group", "split", "status", or for
        a category "categorical". "design" and "condition" say that the
        category was set, "result" that it was found."""
        dtype = _code_dtype(name, codes)
        entries = _names(categories, "categories")
        self._call("gamut_exchange_add_row_label", _text(name, "name"), _text(role, "role"),
                   _strings(entries), len(entries), dtype, codes.ctypes.data, codes.size)

    def row_label(self, name: str) -> tuple[str, list[str], np.ndarray]:
        """The role, ordered dictionary and native codes in row order."""
        i = self._find(ROW_LABELS, name)
        role, categories, dtype, size = self._row_label_info(i)
        codes = np.empty(size, dtype=_CODES[dtype])
        self._call("gamut_exchange_row_label_codes", i, dtype, codes.ctypes.data, size, None)
        return role, categories, codes

    def _row_label_info(self, i: int) -> tuple[str, list[str], int, int]:
        """(role, categories, code type, codes) of row label i, the codes counted."""
        role = C.create_string_buffer(NAME_SIZE)
        n, dtype, size = _I64(), C.c_int(), _I64()
        self._call("gamut_exchange_row_label", i, None, 0, role, NAME_SIZE, C.byref(n),
                   C.byref(dtype), C.byref(size))
        categories = self._categories("gamut_exchange_row_label_category", i, n.value)
        return role.value.decode("utf-8"), categories, dtype.value, size.value

    def _categories(self, reader, i, count):
        return [self._entry(reader, i, k) for k in range(count)]

    def _entry(self, reader, i, k):
        """Entry k of the categories of member i, of any length."""
        length = _SZ()
        self._call(reader, i, k, None, 0, C.byref(length))
        entry = C.create_string_buffer(length.value + 1)
        self._call(reader, i, k, entry, len(entry), None)
        return entry.raw[: length.value].decode("utf-8")

    def add_mesh_label(self, name: str, support: str, dimension: str, codes: np.ndarray,
                       categories: list[str] | None = None) -> None:
        """Label stored "sites" or "cells" in catalog order. Omit categories for signed IDs."""
        if dimension not in ("sites", "cells"):
            raise ValueError(f"{name}: dimension must be 'sites' or 'cells'")
        role = next(k for k, v in _ROLES.items() if v == dimension)
        dtype = _code_dtype(name, codes)
        entries = [] if categories is None else _names(categories, "categories")
        if categories is not None and not entries:
            raise ValueError(f"{name}: give at least one category or omit the dictionary")
        self._call("gamut_exchange_add_mesh_label", _text(name, "name"), _text(support, "support"),
                   role, _strings(entries), len(entries), dtype, codes.ctypes.data, codes.size)

    def mesh_label(self, name: str) -> MeshLabel:
        """The support, dimension, optional ordered dictionary and native codes."""
        i = self._find(MESH_LABELS, name)
        support, dimension, categories, dtype, size = self._mesh_label_info(i)
        codes = np.empty(size, dtype=_CODES[dtype])
        self._call("gamut_exchange_mesh_label_codes", i, _text(support, "support"),
                   _ROLE_CODES[dimension], dtype, codes.ctypes.data, size, None)
        return MeshLabel(support, dimension, categories, codes)

    def _mesh_label_info(self, i: int) -> tuple[str, str, list[str] | None, int, int]:
        """(support, dimension, categories, code type, codes) of mesh label i, the
        codes counted. Signed IDs have no categories (None)."""
        support = C.create_string_buffer(NAME_SIZE)
        role, n, dtype, size = C.c_int(), _I64(), C.c_int(), _I64()
        self._call("gamut_exchange_mesh_label", i, None, 0, support, NAME_SIZE, C.byref(role),
                   C.byref(n), C.byref(dtype), C.byref(size))
        categories = self._categories("gamut_exchange_mesh_label_category", i, n.value)
        return (support.value.decode("utf-8"), _ROLES[role.value], categories or None,
                dtype.value, size.value)

    def set_generalisation_group(self, label: str | None) -> None:
        """Name the row label of role "group" whose groups a fair test holds
        out whole, or clear it with None."""
        self._call("gamut_exchange_set_generalisation_group",
                   None if label is None else _text(label, "label"))

    def generalisation_group(self) -> str | None:
        """The row label whose groups a fair test holds out whole, or None."""
        present, label = C.c_int(), C.create_string_buffer(NAME_SIZE)
        self._call("gamut_exchange_get_generalisation_group", C.byref(present), label, NAME_SIZE)
        return label.value.decode("utf-8") if present.value else None

    def set_run_group(self, name: str, label: str | None) -> None:
        """Name the row label of role "group" that says which run each row of
        a time input belongs to, or clear it with None. Declare the input's
        role "time" first."""
        self._call("gamut_exchange_set_run_group", _text(name, "name"),
                   None if label is None else _text(label, "label"))

    def run_group(self, name: str) -> str | None:
        """The row label that says which run each row of a time input belongs
        to, or None."""
        present, label = C.c_int(), C.create_string_buffer(NAME_SIZE)
        self._call("gamut_exchange_quantity_run_group", self._find(QUANTITIES, name),
                   C.byref(present), label, NAME_SIZE)
        return label.value.decode("utf-8") if present.value else None

    # Files

    def create(self, path: str | os.PathLike[str], *, for_reader: str | None = None,
               compression: int | None = None, shuffle: bool | None = None) -> str:
        """Publishes this study at a new path. Returns the library's notice
        after publication ("" when it has none); a failure raises and
        publishes nothing.

        `for_reader` "3.0" writes a file that Gamut 3.0 opens, without
        compression and within its limits. `compression` is the gzip level, 0
        to 9 and 4 unless given; `shuffle` False compresses the values without
        ordering their bytes first."""
        with _Options(self._lib, for_reader=for_reader, compression=compression,
                      shuffle=shuffle) as options:
            err = self._call("gamut_exchange_create_with", _path(path), options)
        return err.message.decode("utf-8", "replace")

    def create_revision(self, batch: Study, revision: int,
                        path: str | os.PathLike[str], *, for_reader: str | None = None,
                        compression: int | None = None,
                        shuffle: bool | None = None) -> tuple[int, str]:
        """Publishes revision `revision` of this study with batch's rows at a
        new path. Returns the rows added and the library's notice after
        publication ("" when it has none); a failure raises and publishes
        nothing. The options are those of create."""
        appended = _I64(-1)
        with _Options(self._lib, for_reader=for_reader, compression=compression,
                      shuffle=shuffle) as options:
            err = self._call("gamut_exchange_create_revision_with", _study(batch, "batch"),
                             _int64(revision, "revision"), _path(path), options,
                             C.byref(appended))
        return appended.value, err.message.decode("utf-8", "replace")

    def add_results(self, results: Study, revision: int, path: str | os.PathLike[str], *,
                    belong: bool = False, missing: str | None = None,
                    status: dict[int, str] | None = None, for_reader: str | None = None,
                    compression: int | None = None, shuffle: bool | None = None) -> Added:
        """Publishes revision `revision` of this study at a new path with the
        results that another study, `results`, holds for some of
        its rows: quantities this study lacks, and values it is missing.
        Nothing it holds changes. Rows, instances, sites and cells are
        matched by ID, and inputs, constants and geometry that both hold must
        agree.

        `results` names the study it was computed from in the text
        "computed_from_version_id" (this study's "version_id", or that of a
        version it grew from); without it, or where it names another version,
        belong=True is your word for it.
        `missing` is the reason, one of REASON_NAMES, why a new quantity
        misses the rows that `results` lacks. `status` gives rows of
        `results` another category of the status label. Look at the status
        returned: a row that was filled in can still say it failed."""
        reason = 0
        if missing is not None:
            codes = {name: code for code, name in REASON_NAMES.items() if code != PRESENT}
            if missing not in codes:
                raise ValueError(f"missing: one of {', '.join(codes)}, not {missing!r}")
            reason = codes[missing]
        changed = {} if status is None else status
        rows = np.array([_int64(r, "status row") for r in changed], dtype=np.int64)
        categories = _names(list(changed.values()), "status categories")
        added, repeated, compared = _I64(), _I64(), _I64()
        with _Options(self._lib, for_reader=for_reader, compression=compression,
                      shuffle=shuffle) as options:
            err = self._call("gamut_exchange_add_results", _study(results, "results"),
                             _int64(revision, "revision"), _path(path), int(belong), reason,
                             _i64p(rows), _strings(categories), rows.size, options,
                             C.byref(added), C.byref(repeated), C.byref(compared))
        shown = None
        for name in self.names(ROW_LABELS):
            role, given, codes = self.row_label(name)
            if role == "status":
                now = dict(zip(self.rows().tolist(), (given[c] for c in codes)))
                now.update(changed)
                shown = {r: now[r] for r in results.rows().tolist()}
        return Added(added.value, repeated.value, compared.value, shown, err.message.decode("utf-8", "replace"))

    def create_contract(self, model_id: str, revision: int,
                        operations: list[Operation] | tuple[Operation, ...],
                        path: str | os.PathLike[str], *, parent: int | None = None,
                        for_reader: str | None = None, compression: int | None = None,
                        shuffle: bool | None = None) -> str:
        """Publishes a model contract at a new path. This study, without rows,
        is its layout, and each operation binds its quantities
        by name. Returns the library's notice after publication ("" when it
        has none); a failure raises and publishes nothing. The options are
        those of create."""
        if type(operations) not in (list, tuple):
            raise TypeError("operations: supply an ordered list or tuple")
        trees = []
        try:
            ops = (_Operation * len(operations))()
            for slot, op in zip(ops, operations):
                if type(op) is not Operation or type(op.results) is not dict:
                    raise TypeError("each operation is an Operation, its results a dictionary")
                inputs = _names(op.inputs, f"{op.name} inputs")
                results = _names(list(op.results), f"{op.name} results")
                outputs = _names(list(op.results.values()), f"{op.name} outputs")
                tree = self._lib._tree({} if op.numbers is None else op.numbers)
                if tree is not None:
                    trees.append(tree)
                slot.name = _text(op.name, "operation name")
                slot.type = _text(op.type, "operation type")
                slot.repr = _optional_text(op.repr, f"{op.name} repr")
                slot.inputs, slot.n_inputs = _strings(inputs), len(inputs)
                slot.results, slot.outputs = _strings(results), _strings(outputs)
                slot.n_outputs, slot.numbers = len(results), tree
            spec = _ContractSpec(self.handle.value, _text(model_id, "model_id"),
                                 _int64(revision, "revision"), parent is not None,
                                 0 if parent is None else _int64(parent, "parent"),
                                 ops, len(ops))
            with _Options(self._lib, for_reader=for_reader, compression=compression,
                          shuffle=shuffle) as options:
                err = self._lib.call("gamut_exchange_create_contract_with", C.byref(spec),
                                     _path(path), options)
        finally:
            for tree in trees:
                self._lib._fn["gamut_tree_free"](tree)
        return err.message.decode("utf-8", "replace")

    # Inspecting

    def notes(self) -> dict[str, str | int | float]:
        """Producer annotations. Read the file's marking separately with text("marking")."""
        count = _I64()
        self._call("gamut_exchange_note_count", C.byref(count))
        key, text = C.create_string_buffer(NAME_SIZE), C.create_string_buffer(TEXT_SIZE)
        kind, integer, real = C.c_int(), _I64(), C.c_double()
        result = {}
        for i in range(count.value):
            self._call("gamut_exchange_note_at", i, key, NAME_SIZE, C.byref(kind), text,
                       TEXT_SIZE, C.byref(integer), C.byref(real))
            if kind.value == _NOTE_TEXT:
                value = text.value.decode("utf-8")
            elif kind.value == _NOTE_INT64:
                value = integer.value
            elif kind.value == _NOTE_FLOAT64:
                value = real.value
            else:
                raise ValueError(f"unknown public note kind {kind.value}")
            result[key.value.decode("utf-8")] = value
        return result

    def text(self, key: str) -> str | None:
        """One text of the file, or None when it has none. key is "file_id",
        "title", "license", "source", "references", "note", "marking" or
        another that set_text takes, or one that the library writes: "format_version",
        "version_id", "ancestor_version_ids" and "ancestor_row_counts" (the rows
        each had), "added_version_ids" (the files whose rows or results went into
        this one), "created" (when this version was made, in UTC), "writer", and in a prediction "model_version_id" and
        "query_version_id"."""
        buf = C.create_string_buffer(TEXT_SIZE)
        length, present = _SZ(), C.c_int()
        self._call("gamut_exchange_get_text", _text(key, "key"), buf, TEXT_SIZE,
                   C.byref(length), C.byref(present))
        return buf.raw[: length.value].decode("utf-8") if present.value else None

    def revision(self) -> tuple[int | None, int | None]:
        """(revision, parent revision), each None when not given."""
        has, rev, has_parent, parent = C.c_int(), _I64(), C.c_int(), _I64()
        self._call("gamut_exchange_get_revision", C.byref(has), C.byref(rev),
                   C.byref(has_parent), C.byref(parent))
        return (rev.value if has.value else None, parent.value if has_parent.value else None)

    def row_count(self) -> int:
        """The number of rows."""
        n = _I64()
        self._call("gamut_exchange_rows", None, 0, C.byref(n))
        return n.value

    def rows(self) -> np.ndarray:
        """The int64 row IDs, in row order."""
        ids = np.empty(self.row_count(), dtype=np.int64)
        n = _I64()
        self._call("gamut_exchange_rows", _i64p(ids), ids.size, C.byref(n))
        return ids

    def names(self, what: int) -> list[str]:
        """The names of the supports (SUPPORTS), quantities (QUANTITIES),
        correspondences (CORRESPONDENCES), fixed axes (AXES), row labels
        (ROW_LABELS) or mesh labels (MESH_LABELS)."""
        listed = {
            SUPPORTS: ("gamut_exchange_support_info", [None, 0, None, None, None, None]),
            QUANTITIES: ("gamut_exchange_quantity_info", [None, 0, None, 0, None, None]),
            CORRESPONDENCES: ("gamut_exchange_correspondence", [None, 0, None, 0, None]),
            ROW_LABELS: ("gamut_exchange_row_label", [None, 0, None, None, None]),
            MESH_LABELS: ("gamut_exchange_mesh_label", [None, 0, None, None, None, None]),
            AXES: ("gamut_exchange_axis", [None, None, 0, None]),
        }
        if what not in listed:
            raise ValueError(f"names takes SUPPORTS, QUANTITIES, CORRESPONDENCES, AXES, ROW_LABELS or "
                             f"MESH_LABELS of gamut.exchange, as names(exchange.QUANTITIES), not {what!r}")
        fn, rest = listed[what]
        n = _I64()
        self._call("gamut_exchange_count", what, C.byref(n))
        out = []
        for i in range(n.value):
            name = C.create_string_buffer(NAME_SIZE)
            self._call(fn, i, name, NAME_SIZE, *rest)
            out.append(name.value.decode("utf-8"))
        return out

    def _find(self, what: int, name: str) -> int:
        index = _I64()
        self._call("gamut_exchange_find", what, _text(name, "name"), C.byref(index))
        return index.value

    def _site_dimensions(self, index: int) -> int:
        dimensions = _I64()
        self._call("gamut_exchange_support_dimensions", index, C.byref(dimensions))
        return dimensions.value

    def support_info(self, name: str) -> tuple[str, str, int, int, int]:
        """(kind, units, instances, stored sites, samples) of any support:
        kind "fixed", "moving", "changing" or "position_fields". Only changing
        supports count packed samples. Only moving and changing supports have
        instances."""
        kind, units = C.c_int(), C.create_string_buffer(NAME_SIZE)
        n_instances, n_sites, n_samples = _I64(), _I64(), _I64()
        self._call("gamut_exchange_support_info", self._find(SUPPORTS, name), None, 0, units,
                   NAME_SIZE, C.byref(kind), C.byref(n_instances), C.byref(n_sites),
                   C.byref(n_samples))
        if kind.value not in _SUPPORT_KINDS:
            raise ValueError(f"Unknown support kind {kind.value}. Use the examples from "
                             "the same checkout as the library.")
        return (_SUPPORT_KINDS[kind.value], units.value.decode("utf-8"), n_instances.value,
                n_sites.value, n_samples.value)

    def support_group(self, name: str) -> str | None:
        """The row label whose codes identify instances, if declared."""
        present, group = C.c_int(), C.create_string_buffer(NAME_SIZE)
        self._call("gamut_exchange_support_group", self._find(SUPPORTS, name),
                   C.byref(present), group, NAME_SIZE)
        return group.value.decode("utf-8") if present.value else None

    def _changing_counts(self, name):
        present, n, refs, samples = C.c_int(), _I64(), _I64(), _I64()
        self._call("gamut_exchange_changing_cell_info", self._find(SUPPORTS, name),
                   C.byref(present), C.byref(n), C.byref(refs), C.byref(samples))
        return bool(present.value), n.value, refs.value, samples.value

    def cells(self, name: str) -> Cells | None:
        """Shared cell IDs, VTK types, offsets and ordered node IDs, or None for a point set."""
        i = self._find(SUPPORTS, name)
        n, refs = self._cell_counts(i)
        return self._cells(i, n, refs, None) if n else None

    def _cell_counts(self, i: int) -> tuple[int, int]:
        """(cells, node references) of support i, not a changing one."""
        n, refs = _I64(), _I64()
        self._call("gamut_exchange_cell_counts", i, C.byref(n), C.byref(refs))
        return n.value, refs.value

    def changing_cells(self, name: str) -> ChangingCells | None:
        """All cells in catalog order. Cell and node IDs are local to each instance."""
        present, n, refs, _ = self._changing_counts(name)
        if not present:
            return None
        boundaries = np.empty(self.support_info(name)[2] + 1, dtype=np.int64)
        cells = self._cells(self._find(SUPPORTS, name), n, refs, boundaries)
        return ChangingCells(boundaries, *cells)

    def _cells(self, i, n, refs, boundaries):
        ids = np.empty(n, dtype=np.int64)
        types = np.empty(n, dtype=np.uint8)
        offsets = np.empty(n + 1, dtype=np.int64)
        nodes = np.empty(refs, dtype=np.int64)
        call, prefix = "gamut_exchange_cells", ()
        if boundaries is not None:
            call = "gamut_exchange_changing_cells"
            prefix = (_i64p(boundaries), boundaries.size)
        self._call(call, i, *prefix, _i64p(ids), ids.size, _u8p(types), types.size,
                   _i64p(offsets), offsets.size, _i64p(nodes), nodes.size)
        return Cells(ids, types, offsets, nodes)

    def moving_support(self, name: str) -> MovingSupport:
        """Return the position catalog and each row's zero-based catalog position."""
        i = self._find(SUPPORTS, name)
        kind, units, n_instances, n_sites, _ = self.support_info(name)
        # The dimensions of a changing catalog never form a rectangle.
        if kind != "moving":
            raise ValueError(f"{name} is a {kind} support")
        instances = np.empty(n_instances, dtype=np.int64)
        sites = np.empty(n_sites, dtype=np.int64)
        points = np.empty((n_instances, n_sites, self._site_dimensions(i)), dtype=np.float64)
        selectors = np.empty(self.row_count(), dtype=np.int64)
        present, group = C.c_int(), C.create_string_buffer(NAME_SIZE)
        self._call("gamut_exchange_moving_support", i, points.shape[2], _i64p(instances),
                   instances.size, _i64p(sites), sites.size, _f64p(points), points.size,
                   _i64p(selectors), selectors.size, C.byref(present), group, NAME_SIZE)
        return MovingSupport(units, instances, sites, points, selectors,
                             group.value.decode("utf-8") if present.value else None)

    def position_field_support(self, name: str) -> PositionFieldSupport:
        """The vector whose components are the positions, and the reference shape.
        `geometry(name, row=...)` gives the shape of a row."""
        i = self._find(SUPPORTS, name)
        kind, units, _, n_sites, _ = self.support_info(name)
        if kind != "position_fields":
            raise ValueError(f"{name} is a {kind} support")
        sites = np.empty(n_sites, dtype=np.int64)
        vector, referenced = self._position_vector(i)
        points = np.empty((n_sites, self._site_dimensions(i)), dtype=np.float64)
        self._call("gamut_exchange_position_field_support", i, points.shape[1], None, 0,
                   _i64p(sites), sites.size, None, _f64p(points) if referenced else None, points.size)
        return PositionFieldSupport(units, sites, points.shape[1], vector, points if referenced else None)

    def _position_vector(self, i: int) -> tuple[str, bool]:
        """(position vector, whether there is a reference shape) of support i,
        from its declaration alone."""
        present, vector = C.c_int(), C.create_string_buffer(NAME_SIZE)
        self._call("gamut_exchange_position_field_support", i, self._site_dimensions(i), vector,
                   NAME_SIZE, None, 0, C.byref(present), None, 0)
        return vector.value.decode("utf-8"), bool(present.value)

    def geometry(self, name: str, *, row: int | None = None,
                 instance: int | None = None) -> Geometry:
        """The sites, points and cells of a support that one row has, or one
        instance of its catalog, read alone. A fixed support takes neither.
        Where the positions are fields, a row with a missing one is refused."""
        i = self._find(SUPPORTS, name)
        kind = self.support_info(name)[0]
        if kind == "position_fields":
            if row is None or instance is not None:
                raise ValueError(f"{name} takes its positions from fields and has no instances: "
                                 "give a row")
            sites = np.empty(self.support_info(name)[3], dtype=np.int64)
            points = np.empty((sites.size, self._site_dimensions(i)), dtype=np.float64)
            # The site IDs alone: a damaged reference shape is none of the row's.
            self._call("gamut_exchange_position_field_support", i, points.shape[1], None, 0,
                       _i64p(sites), sites.size, None, None, 0)
            self._call("gamut_exchange_row_positions", i, _int64(row, "row"), points.shape[1],
                       _f64p(points), points.size)
            return Geometry(None, sites, points, self.cells(name))
        if kind == "fixed":
            if instance is not None or row is not None:
                raise ValueError(f"{name} is a fixed support, the same for every row: give neither a "
                                 "row nor an instance")
            at = 0
        elif (row is None) == (instance is None):
            raise ValueError(f"{name} is a {kind} support: give either a row or an instance")
        elif row is not None:
            rows, ids = np.array([_int64(row, "row")], dtype=np.int64), np.empty(1, dtype=np.int64)
            self._call("gamut_exchange_row_instances", i, _i64p(rows), 1, _i64p(ids), 1)
            at = int(ids[0])
        else:
            at = _int64(instance, "instance")
        n_sites, n_cells, refs = _I64(), _I64(), _I64()
        self._call("gamut_exchange_instance_info", i, at, C.byref(n_sites), C.byref(n_cells),
                   C.byref(refs))
        has_cells = self._changing_counts(name)[0] if kind == "changing" else \
            self._cell_counts(i)[0] > 0
        n = n_cells.value
        sites = np.empty(n_sites.value, dtype=np.int64)
        points = np.empty((n_sites.value, self._site_dimensions(i)), dtype=np.float64)
        cells = Cells(np.empty(n, dtype=np.int64), np.empty(n, dtype=np.uint8),
                      np.zeros(n + 1, dtype=np.int64), np.empty(refs.value, dtype=np.int64))
        self._call("gamut_exchange_instance", i, at, points.shape[1], _i64p(sites), sites.size,
                   _f64p(points), points.size, _i64p(cells[0]), _u8p(cells[1]), n,
                   _i64p(cells[2]), n + 1, _i64p(cells[3]), cells[3].size)
        return Geometry(None if kind == "fixed" else at, sites, points,
                        cells if has_cells else None)

    def catalog(self, name: str) -> tuple[str, np.ndarray, np.ndarray, np.ndarray, np.ndarray]:
        """(units, instance IDs, geometry offsets, site IDs, points [sites, dimensions])
        of a changing support, in catalog order. Instance k holds the sites
        [geometry[k], geometry[k + 1]). A fixed support is refused."""
        i = self._find(SUPPORTS, name)
        _, units, n_instances, n_sites, _ = self.support_info(name)
        ids = np.empty(n_instances, dtype=np.int64)
        geometry = np.empty(n_instances + 1, dtype=np.int64)
        site_ids = np.empty(n_sites, dtype=np.int64)
        points = np.empty((n_sites, self._site_dimensions(i)), dtype=np.float64)
        self._call("gamut_exchange_support_catalog_nd", i, points.shape[1],
                   _i64p(ids), ids.size, _i64p(geometry),
                   geometry.size, _i64p(site_ids), site_ids.size, _f64p(points), points.size)
        return units, ids, geometry, site_ids, points

    def selection(self, name: str, rows: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
        """Inspect geometry by row, even for a support without fields.
        Read changing_block() for nodes or changing_cell_block() for cells.
        Each field block has its own instance IDs and row offsets."""
        _array(rows, np.int64, 1, "row IDs")
        i = self._find(SUPPORTS, name)
        ids = np.empty(rows.size, dtype=np.int64)
        offsets = np.empty(rows.size + 1, dtype=np.int64)
        self._call("gamut_exchange_support_selection", i, _i64p(rows), rows.size, _i64p(ids),
                   ids.size, _i64p(offsets), offsets.size, None)
        return ids, offsets

    def axis(self, name: str) -> tuple[str, str, np.ndarray | list[str]]:
        """("coordinates", units, float64 coordinates) or ("labels", "",
        labels) or ("index", "", integer positions) in stored order."""
        i = self._find(AXES, name)
        kind, units, n = self._axis_info(i)
        if kind == "index":
            positions = np.arange(n, dtype=np.int64)
        elif kind == "coordinates":
            positions = np.empty(n, dtype=np.float64)
            self._call("gamut_exchange_axis_coordinates", i, _f64p(positions), positions.size)
        else:
            positions = self._categories("gamut_exchange_axis_label", i, n)
        return kind, units, positions

    def _axis_info(self, i: int) -> tuple[str, str, int]:
        """(kind, units, length) of axis i."""
        kind, units, n = C.c_int(), C.create_string_buffer(NAME_SIZE), _I64()
        self._call("gamut_exchange_axis", i, None, 0, C.byref(kind), units, NAME_SIZE,
                   C.byref(n))
        return _AXIS_KINDS[kind.value], units.value.decode("utf-8"), n.value

    def correspondence(self, name: str) -> Correspondence:
        """A correspondence, its pairs in stored order."""
        i = self._find(CORRESPONDENCES, name)
        start, end, n = self._correspondence_info(i)
        from_sites = np.empty(n, dtype=np.int64)
        to_sites = np.empty(n, dtype=np.int64)
        self._call("gamut_exchange_correspondence_pairs", i, _i64p(from_sites), _i64p(to_sites), n)
        return Correspondence(start, end, from_sites, to_sites)

    def _correspondence_info(self, i: int) -> tuple[str, str, int]:
        """(from support, to support, pairs) of correspondence i, the pairs counted."""
        start, end = C.create_string_buffer(NAME_SIZE), C.create_string_buffer(NAME_SIZE)
        n = _I64()
        self._call("gamut_exchange_correspondence", i, None, 0, start, NAME_SIZE, end, NAME_SIZE,
                   C.byref(n))
        return start.value.decode("utf-8"), end.value.decode("utf-8"), n.value

    def describe(self, name: str) -> tuple[str, str | None, list[tuple[str, str, int]]]:
        """(units, support or None, dimensions) of any quantity. Each
        dimension is (role, name, extent), role "row", "sites", "cells", "samples", "cell_samples"
        (a changing support's, in place of rows and sites) or "axis", in
        stored order."""
        i = self._find(QUANTITIES, name)
        units, support = C.create_string_buffer(NAME_SIZE), C.create_string_buffer(NAME_SIZE)
        rank = _I64()
        self._call("gamut_exchange_quantity_info", i, None, 0, units, NAME_SIZE, support,
                   NAME_SIZE, C.byref(rank), None)
        dims = []
        for d in range(rank.value):
            role, dim, extent = C.c_int(), C.create_string_buffer(NAME_SIZE), _I64()
            self._call("gamut_exchange_quantity_dimension", i, d, C.byref(role), dim,
                       NAME_SIZE, C.byref(extent))
            dims.append((_ROLES[role.value], dim.value.decode("utf-8"), extent.value))
        return units.value.decode("utf-8"), support.value.decode("utf-8") or None, dims

    def block(self, name: str, rows: np.ndarray,
              spans: dict[str, tuple[int, int]] | None = None) -> tuple[np.ndarray, np.ndarray]:
        """Row or node values and reason codes in the requested row order.
        Each span gives (start, count) along a named dimension."""
        return self._read_block(name, None, rows, spans)

    def cell_block(self, name: str, support: str, rows: np.ndarray,
                   spans: dict[str, tuple[int, int]] | None = None) -> tuple[np.ndarray, np.ndarray]:
        """Cell values and reason codes. A span on the support selects cells in storage order."""
        return self._read_block(name, _text(support, "support"), rows, spans, cells=True)

    def changing_block(self, name: str, support: str, rows: np.ndarray,
                       spans: dict[str, tuple[int, int]] | None = None) -> ChangingBlock:
        """Read one field on the expected support. Row k occupies samples
        [row_offsets[k], row_offsets[k+1]) in instance_ids[k] site order.
        Spans select only the fixed axes after the sample dimension."""
        return self._read_block(name, _text(support, "support"), rows, spans)

    def changing_cell_block(self, name: str, support: str, rows: np.ndarray,
                            spans: dict[str, tuple[int, int]] | None = None) -> ChangingBlock:
        """Read entire cell segments in request order with their instance IDs and offsets."""
        return self._read_block(name, _text(support, "support"), rows, spans,
                                cells=True, packed=True)

    def _read_block(self, name, support, rows, spans, *, cells=False, packed=False):
        _array(rows, np.int64, 1, "row IDs")
        i = self._find(QUANTITIES, name)
        rank = _I64()
        self._call("gamut_exchange_quantity_info", i, None, 0, None, 0, None, 0,
                   C.byref(rank), None)
        if spans is None:
            spans = {}
        if type(spans) is not dict:
            raise TypeError("spans must be a dictionary keyed by dimension")
        items = []
        for d, pair in spans.items():
            if type(pair) not in (list, tuple) or len(pair) != 2:
                raise TypeError(f"{d}: supply a (start, count) pair")
            start, count = pair
            items.append((_text(d, "dimension"), _int64(start, f"{d} start"),
                          _int64(count, f"{d} count")))
        span_array = (_Span * len(items))(*(_Span(*item) for item in items)) if items else None
        extents = np.empty(rank.value, dtype=np.int64)
        # Ask for dimensions before allocating either value plane.
        dense = (cells and not packed) or support is None
        reader = "gamut_exchange_typed_block"
        if cells:
            reader = "gamut_exchange_changing_cell_block" if packed else "gamut_exchange_cell_block"
        tail = (None, None) if cells and dense else (None, 0, None, 0, None, None)
        dtype = C.c_int()
        self._call("gamut_exchange_quantity_dtype", i, C.byref(dtype))
        args = (i, support, _i64p(rows), rows.size, span_array, len(items),
                _i64p(extents), extents.size, dtype.value)
        self._call(reader, *args, None, 0, None, 0, *tail)
        shape = tuple(int(e) for e in extents)
        values = np.empty(shape, dtype=_TYPES[dtype.value])
        reasons = np.empty(shape, dtype=np.uint8)
        output = (values.ctypes.data, values.size, _u8p(reasons), reasons.size)
        if dense:
            self._call(reader, *args, *output, *tail)
            return values, reasons
        ids = np.empty(rows.size, dtype=np.int64)
        offsets = np.empty(rows.size + 1, dtype=np.int64)
        self._call(reader, *args, *output, _i64p(ids), ids.size, _i64p(offsets), offsets.size,
                   None, None)
        return ChangingBlock(values, reasons, ids, offsets)

    def support(self, name: str) -> tuple[str, np.ndarray, np.ndarray]:
        """(units, site IDs, points [sites, dimensions]) of a fixed support,
        the same for every row. It leaves out the cells of a mesh:
        geometry() gives sites, points and cells together, for a support of any
        kind."""
        i = self._find(SUPPORTS, name)
        units, n = C.create_string_buffer(NAME_SIZE), _I64()
        self._call("gamut_exchange_support", i, None, 0, units, NAME_SIZE, C.byref(n))
        ids = np.empty(n.value, dtype=np.int64)
        points = np.empty((n.value, self._site_dimensions(i)), dtype=np.float64)
        self._call("gamut_exchange_support_sites_nd", i, points.shape[1],
                   _i64p(ids), ids.size, _f64p(points),
                   points.size)
        return units.value.decode("utf-8"), ids, points

    def quantity(self, name: str) -> tuple[str, str | None, np.ndarray]:
        """(units, support or None, values [rows] or [rows, sites]) of a
        scalar or a node field with no trailing axes on a fixed or moving support.
        Use describe() and the corresponding block read for other shapes."""
        i = self._find(QUANTITIES, name)
        units, support = C.create_string_buffer(NAME_SIZE), C.create_string_buffer(NAME_SIZE)
        n = _I64()
        self._call("gamut_exchange_quantity", i, None, 0, units, NAME_SIZE, support, NAME_SIZE,
                   C.byref(n))
        values = np.empty(n.value, dtype=np.float64)
        self._call("gamut_exchange_quantity_values", i, _f64p(values), values.size)
        on = support.value.decode("utf-8") or None
        if on is not None:
            values = values.reshape(tuple(n for _, _, n in self.describe(name)[2]))
        return units.value.decode("utf-8"), on, values

    def attribution(self) -> Attribution | None:
        """What a prediction from a model contract claims made it, or None
        for any other study. The claim is its producer's; no reader
        verifies it."""
        view = C.POINTER(_Attribution)()
        self._call("gamut_exchange_attribution_view", C.byref(view))
        if not view:
            return None
        a = view.contents
        return Attribution((a.model_id.decode("utf-8"), a.model_revision),
                           (a.query_id.decode("utf-8"), a.query_revision),
                           [_operation(a.operations[k]) for k in range(a.n_operations)])


class _Owner(_Handle):
    """A contract or request which supplies a borrowed view."""

    def __init__(self, lib: Library, handle: C.c_void_p, view, viewer: str):
        super().__init__(lib, handle)
        self._view = view
        try:
            lib.call(viewer, handle, C.byref(view))
        except BaseException:
            self.release()
            raise

    def _contents(self):
        self._live()
        return self._view.contents


class Contract(_Owner):
    """An open model contract (gamut_exchange_contract*): a layout of no
    rows and the operations that bind its quantities. Opening, reading or
    copying it runs nothing."""

    _release, _what = "gamut_exchange_contract_release", "contract"

    def __init__(self, lib: Library, handle: C.c_void_p):
        super().__init__(lib, handle, C.POINTER(_ContractSpec)(), "gamut_exchange_contract_view")

    def identity(self) -> tuple[str, int]:
        """The model's (file_id, revision)."""
        spec = self._contents()
        return spec.file_id.decode("utf-8"), spec.revision

    def parent_revision(self) -> int | None:
        """The revision of the model this one derives from, or None."""
        spec = self._contents()
        return spec.parent_revision if spec.has_parent else None

    def layout(self) -> Study:
        """A view of the declarations: quantities, supports, axes, labels and
        constants, with the model's marking and notes."""
        return Study(self._lib, C.c_void_p(self._contents().layout), self)

    def operations(self) -> list[Operation]:
        """Each operation's binding in name order, numbers None."""
        spec = self._contents()
        return [_operation(spec.operations[k]) for k in range(spec.n_operations)]

    def numbers(self, operation: str) -> dict:
        """A copy of the named operation's data, which only the application
        interprets: arrays as stored, uint8 as raw bytes. Keys come in
        alphabetical order, not in the order they were given."""
        spec = self._contents()
        for k in range(spec.n_operations):
            op = spec.operations[k]
            if op.name.decode("utf-8") == operation:
                return {} if not op.numbers else self._lib._numbers(op.numbers)
        raise ValueError(f"the contract has no operation {safe(operation)}")

    def copy(self, path: str | os.PathLike[str], *, for_reader: str | None = None,
             compression: int | None = None, shuffle: bool | None = None) -> str:
        """Publishes the whole contract unchanged at a new path. Returns the
        library's notice after publication ("" when it has none). The options
        are those of Study.create."""
        self._live()
        with _Options(self._lib, for_reader=for_reader, compression=compression,
                      shuffle=shuffle) as options:
            err = self._lib.call("gamut_exchange_create_contract_with", self._view, _path(path),
                                 options)
        return err.message.decode("utf-8", "replace")

    def prepare_request(self, query: Study, rows: np.ndarray, result_id: str,
                        result_revision: int, *, model_values: bool = False,
                        strict: bool = False) -> Request:
        """Checks a request to apply every operation to the rows of query
        whose int64 IDs rows holds, in that order, for a result identified
        as (result_id, result_revision). Nothing is computed. The request
        stays valid after this contract and query are released.

        A query that states another value of a constant than the contract, or
        another support or axis of a result, is refused. model_values=True asks
        for the contract's.

        Request.remarks() says what else to look at: inputs outside the
        contract's bounds, a description or a reference shape that differs, and
        the status of the rows. All but the status is also shown on sys.stderr
        as the request is made. strict=True refuses it instead."""
        _array(rows, np.int64, 1, "row IDs")
        h = _H()
        with _Options(self._lib, strict=strict, model_values=model_values) as options:
            self._lib.call("gamut_exchange_prepare_request_with", self._live(),
                           _study(query, "query"), _i64p(rows), rows.size,
                           _text(result_id, "result_id"),
                           _int64(result_revision, "result_revision"), options, C.byref(h))
        return Request(self._lib, h)


class Request(_Owner):
    """A checked request (gamut_exchange_request*): a snapshot that owns
    everything it holds. The application computes from it and publishes
    its answers; the library computes nothing."""

    _release, _what = "gamut_exchange_request_release", "request"

    def __init__(self, lib: Library, handle: C.c_void_p):
        super().__init__(lib, handle, C.POINTER(_RequestInfo)(), "gamut_exchange_request_view")

    def inputs(self) -> Study:
        """A view of the selected study: the requested rows in order, each
        input with the contract's declaration and the query's values, the
        supports, axes and labels they use, and the contract's constants.
        It has no identity and is read-only."""
        return Study(self._lib, C.c_void_p(self._contents().inputs), self)

    def remarks(self) -> list[str]:
        """What to look at, a sentence each. First what model_values accepted: a
        constant, or a support or axis of a result, that is another in the
        query. Then inputs outside the contract's bounds, and descriptions and
        reference shapes that differ. Last, how many of the requested rows have
        each category of the query's status label."""
        out = []
        while (text := self._lib._fn["gamut_exchange_request_remark"](
                self._live(), len(out))) is not None:
            out.append(text.decode("utf-8"))
        return out

    def set_text(self, key: str, value: str | None) -> None:
        """What you say of the prediction in words: key "source" for the
        program that computed it, "title", "license", "references" or "note".
        None removes it. The predictions published from here on have it."""
        self._lib.call("gamut_exchange_request_set_text", self._live(), _text(key, "key"),
                       None if value is None else _text(value, key))

    def set_notes(self, entries: dict[str, str | int | float]) -> None:
        """Replace all public notes of the prediction, as `Study.set_notes`
        does."""
        notes = _notes(entries)
        self._lib.call("gamut_exchange_request_set_notes", self._live(), notes, len(notes))

    def rows(self) -> np.ndarray:
        """The requested row IDs in the requested order."""
        info = self._contents()
        return _copied(info.rows, info.n_rows)

    def expected(self) -> list[Expected]:
        """Each result in the contract layout's order, as an answer must
        declare it."""
        info = self._contents()
        out = []
        for k in range(info.n_answers):
            a = info.answers[k]
            dims = [a.dimensions[d] for d in range(a.rank)]
            out.append(Expected(a.result.decode("utf-8"), a.units.decode("utf-8"),
                                np.dtype(_TYPES[a.dtype]),
                                [(_ROLES[d.role], d.name.decode("utf-8"), d.extent) for d in dims],
                                _copied(a.entities, a.n_entities) if a.n_entities else None))
        return out

    def model(self) -> tuple[str, int]:
        """The (file_id, revision) of the model contract."""
        info = self._contents()
        return info.model_id.decode("utf-8"), info.model_revision

    def query(self) -> tuple[str, int]:
        """The (file_id, revision) of the study whose rows are asked."""
        info = self._contents()
        return info.query_id.decode("utf-8"), info.query_revision

    def result(self) -> tuple[str, int]:
        """The (file_id, revision) the prediction will have."""
        info = self._contents()
        return info.result_id.decode("utf-8"), info.result_revision

    def publish(self, rows: np.ndarray, answers: list[Answer] | tuple[Answer, ...],
                path: str | os.PathLike[str], *, for_reader: str | None = None,
                compression: int | None = None, shuffle: bool | None = None) -> str:
        """Publishes one answer per result, in any order, for the request's
        rows in its order, with an attribution naming both sources and every
        binding. Returns the library's notice after publication ("" when it
        has none). A refusal publishes nothing and leaves the request as it
        was, to answer again. The options are those of Study.create."""
        _array(rows, np.int64, 1, "row IDs")
        if type(answers) not in (list, tuple):
            raise TypeError("answers: supply an ordered list or tuple")
        given, keep = (_Answer * len(answers))(), []
        for slot, a in zip(given, answers):
            if type(a) is not Answer:
                raise TypeError("each answer is an Answer")
            what = _text(a.result, "result").decode("utf-8")
            code = _dtype_code(what, a.values)
            dims = _dimensions(a.dimensions, what)
            shape = tuple(d.extent for d in dims)
            _array(a.values, _TYPES[code], len(shape), f"{what} values")
            if a.values.shape != shape:
                raise ValueError(f"{what}: values of shape {a.values.shape} given for the declared "
                                 f"extents {shape} (nothing is reshaped)")
            dimensions = (_Dimension * len(dims))(*dims) if dims else None
            entities = a.entities
            if entities is not None:
                _array(entities, np.int64, 1, f"{what} entity IDs")
            slot.result, slot.units = _text(a.result, "result"), _text(a.units, f"{what} units")
            slot.dimensions, slot.rank = dimensions, len(dims)
            slot.entities = None if entities is None or not entities.size else _i64p(entities)
            slot.n_entities = 0 if entities is None else entities.size
            slot.dtype, slot.n_values, slot.values = code, a.values.size, a.values.ctypes.data
            keep.append((dims, dimensions, entities, a.values))
        with _Options(self._lib, for_reader=for_reader, compression=compression,
                      shuffle=shuffle) as options:
            err = self._lib.call("gamut_exchange_publish_prediction_with", self._live(),
                                 _i64p(rows), rows.size, given, len(given), _path(path), options)
        return err.message.decode("utf-8", "replace")
