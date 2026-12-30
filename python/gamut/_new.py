"""Writing a study of either format, run by run or a column at a time: what
`gamut.create` returns for `inputs`, `results` and `meshes`."""

from __future__ import annotations

import contextlib
import ctypes
import itertools
import os
import threading
import warnings
from collections.abc import Iterable, Iterator, Mapping, Sequence
from typing import Any

import numpy as np

from . import _lib
from ._lib import GamutError, b, call, file_path
from ._mesh import Mesh, _numbers, _unmasked
from ._open import REASONS, _alone, _elsewhere, _pointer

# What a name can be declared as whose value is numbers.
_NUMBERS = ("input", "result", "field", "vector")
_READ = "it is being written; close it, and gamut.open reads it"
_NOT_YET = {**dict.fromkeys(("values", "reasons", "mesh", "names", "describe", "n_rows", "row_ids"), _READ),
            "add_runs": "give the runs one at a time with add_run; many at once are columns, of a gamut/2 study with n_rows, "
                        "or of gamut/1 in the earlier form of create"}
_CODES = {word: code for code, word in enumerate(REASONS.tolist())}


def _whole(what: str, given: Any) -> np.ndarray:
    """A list of whole numbers as int64."""
    a = np.array(_lib.int64_exactly(given, what))
    if a.ndim > 1:
        raise GamutError("", f"{what} is one list of whole numbers, not an array of shape {a.shape}")
    return a.reshape(-1)


def _names(given: Any) -> list[str]:
    """One name, or a list of them."""
    return [given] if isinstance(given, str) else list(given)


def _is_text(a: Any) -> bool:
    kind = np.asarray(a).dtype.kind
    return kind in "UST" or kind == "O" and all(isinstance(x, str) for x in np.asarray(a).flat)


def _texts(what: str, values: Any) -> list[str]:
    """One text per value: a category, "true" or "false" for a boolean."""
    _unmasked(what, values)
    if np.ndim(values) > 1:
        raise GamutError("", f"{what}: give one list of categories, not an array of shape {np.shape(values)}", what)
    out = []
    for x in np.asarray(values).reshape(-1).tolist() if not isinstance(values, (list, tuple)) else values:
        if isinstance(x, (bool, np.bool_)):
            x = "true" if x else "false"
        if not isinstance(x, str):
            raise TypeError(f"{what}: a category is text, not {x!r}")
        out.append(_lib.text_of(x))
    return out


def _extents(a: np.ndarray) -> Any:
    return (ctypes.c_int64 * max(a.ndim, 1))(*a.shape)


def _entries(what: str, given: Any) -> dict[str, Any]:
    """A declaration: its units alone, or its entries."""
    if isinstance(given, str):
        return {"units": given}
    if not isinstance(given, Mapping):
        raise TypeError(f"{what}: give its units, or a mapping with \"units\"")
    out = {}
    for key, value in given.items():
        if key == "dtype" and value is not None and not isinstance(value, str):
            value = np.dtype(value).name
        elif isinstance(value, (set, frozenset, tuple)):
            value = list(value)
        out[key] = value
    return out


def _label(what: str, given: Any) -> dict[str, Any]:
    if given is bool:
        return {"role": "categorical", "categories": ["false", "true"]}
    if isinstance(given, str):
        return {"role": given}
    if not isinstance(given, Mapping):
        raise TypeError(f"{what}: give the role of the label, or a mapping, as {{\"categories\": [\"a\", \"b\"]}}")
    return _entries(what, given)


def _constant(what: str, given: Any) -> dict[str, Any]:
    if isinstance(given, (tuple, list)):
        if len(given) != 2:
            raise TypeError(f"{what}: a constant is its value and its units, as (12.5, \"m2\")")
        given = {"value": given[0], "units": given[1]}
    if not isinstance(given, Mapping):
        raise TypeError(f"{what}: a constant is its value and its units, as (12.5, \"m2\")")
    out = _entries(what, given)
    value = out.get("value")
    if isinstance(value, (np.generic, np.ndarray, list)):
        number = _numbers(what, value)
        if number.ndim and "vector" not in out:
            raise TypeError(f"{what}: a constant is one number; in gamut/2 several are a vector, whose directions \"vector\" lists")
        if number.dtype == np.float32:
            out.setdefault("dtype", "float32")
            number = number.astype(np.float64)
        out["value"] = number if number.ndim else number.item()
    if out.get("units") == 1:
        out["units"] = "1"                        # a number without units
    return out


def _mesh_label(what: str, given: Any) -> dict[str, Any]:
    if not isinstance(given, Mapping):
        raise TypeError(f"{what}: give a mapping, as {{\"at\": \"cell\", \"categories\": [\"wall\", \"inlet\"]}}")
    return _entries(what, given)


def _axis(what: str, given: Any) -> dict[str, Any]:
    if isinstance(given, int) and not isinstance(given, bool):
        return {"length": given}
    if isinstance(given, (list, tuple)) and len(given) == 2 and isinstance(given[1], str) and not isinstance(given[0], str):
        given = {"coordinates": given[0], "units": given[1]}
    elif isinstance(given, (list, tuple)):
        given = {"labels": given}
    out = _entries(what, given)
    if "coordinates" in out:
        given = _numbers(what, out["coordinates"])
        out["coordinates"] = given.astype(np.float64)
        if given.dtype == np.int64 and np.any(out["coordinates"].astype(object) != given.astype(object)):
            raise GamutError("", f"{what}: a whole number there is too large for float64, which an axis has", what)
        if out["coordinates"].ndim != 1:
            raise GamutError("", f"{what}: coordinates are one list of numbers, not an array of shape "
                                 f"{out['coordinates'].shape}", what)
    elif "labels" in out and not isinstance(out["labels"], str) and \
            any(isinstance(x, (int, float, np.number, list, tuple, np.ndarray)) for x in out["labels"]):
        raise GamutError("", f"{what}: an axis of numbers has units, as ([10.0, 20.0], \"Hz\")", what)
    return out


def _frame(what: str, given: Any) -> dict[str, Any]:
    """A frame: its description alone, or its entries. Numbers for its origin are a pair with
    their units, as ([6.0, 0.0, 0.5], "m")."""
    if isinstance(given, str):
        return {"description": given}
    if not isinstance(given, Mapping):
        raise TypeError(f"{what}: give the description of the frame, or a mapping, as {{\"parent\": \"body\", \"origin\": \"same\"}}")
    out = dict(given)

    def numbers(value: Any) -> np.ndarray:
        a = _numbers(what, value)
        return a.astype(np.float64) if a.dtype == np.float32 else a

    def part(value: Any) -> Any:
        if isinstance(value, (tuple, list)) and len(value) == 2 and isinstance(value[1], str) and not isinstance(value[0], str):
            value = {"value": value[0], "units": value[1]}
        if isinstance(value, Mapping):
            return {k: numbers(v) if k == "value" else v for k, v in value.items()}
        return value if value is None or isinstance(value, str) or not np.ndim(value) else numbers(value)

    if "origin" in out:
        out["origin"] = part(out["origin"])
    if isinstance(out.get("axes"), Mapping):
        out["axes"] = {axis: part(value) for axis, value in out["axes"].items()}
    return out


def _mesh(given: Any, what: str) -> Mesh | str:
    if isinstance(given, (Mesh, str)):      # or the reason why there is none, which the core checks
        return given
    if hasattr(given, "cast_to_unstructured_grid"):
        return Mesh(given)
    raise TypeError(f"{what}: a mesh is a gamut.Mesh or a PyVista mesh, or the reason why there is none, not "
                    f"{type(given).__name__}")


def _reasons(name: str, given: Any) -> np.ndarray:
    """Why each value is missing, in words or codes, as codes."""
    _lib.refuse_masked(given, f"{name} reasons", required=True)
    words = np.asarray(given)
    if words.dtype.kind == "O" and any(not isinstance(w, str) for w in words.flat):
        raise GamutError("", f"{name}: a reason is text, \"\" where there is a value")
    if words.dtype.kind in "iu":              # the codes of gamut.exchange, which the core checks
        if words.size and not 0 <= int(words.min()) <= int(words.max()) < len(REASONS):
            raise GamutError("", f"{name}: a reason code is 0 to {len(REASONS) - 1}, not "
                                 f"{words.min() if words.min() < 0 else words.max()}")
        return np.array(words, dtype=np.uint8, order="C", ndmin=0)
    known, at = np.unique(words, return_inverse=True)
    for word in known.tolist():
        if word not in _CODES:
            raise GamutError("", f"{name}: the reason {word!r} is none of \"\", " + ", ".join(f'"{w}"' for w in REASONS[1:]))
    codes = np.array([_CODES[w] for w in known.tolist()] or [0], dtype=np.uint8)
    return np.asarray(codes[at]).reshape(words.shape)


class _Tree:
    """A declaration as the core takes it, for one call."""

    def __init__(self, entries: Mapping[str, Any]) -> None:
        from ._models import _to_tree
        self._entries, self._make = entries, _to_tree

    def __enter__(self) -> ctypes.c_void_p:
        self._handle = self._make(self._entries)
        return self._handle

    def __exit__(self, *exc: Any) -> None:
        _lib._lib.gamut_tree_free(self._handle)


def _in_frame(study: Runs | Columns, name: str | None, m: Mesh) -> None:
    """Has the core compare the frame that the mesh came with, if any, with the declared one."""
    if m.frame:
        along = _names(m.coordinates or ())
        study._call("gamut_writer_mesh_frame", b(name), None, None, b(m.frame), _lib.string_array(along), len(along))


class Columns:
    """What adds a column at a time: a study of `gamut.create` whose rows were
    given, and one being built with `gamut.exchange`."""

    _turn: Any
    _varying: set[str]

    def _call(self, name: str, *args: Any) -> str:
        raise NotImplementedError

    def _drop(self) -> None:
        """Takes back what was begun, for an error that is raised on: also the exit of a signal handler that closed the study."""
        with contextlib.suppress(GamutError):
            self._call("gamut_writer_drop")

    def _row_count(self) -> int:
        raise NotImplementedError

    def _need_columns(self) -> None:
        pass

    @_alone
    def add_mesh(self, name: str, mesh: Any, *, units: str, varies: str | None = None, shape_ids: Any = None,
                 shape_of_row: Any = None, group: str | None = None, positions: str | None = None,
                 reference: bool = True, counts: Any = None, frame: str | None = None,
                 coordinates: Sequence[str] | None = None,
                 long_name: str | None = None, description: str | None = None) -> None:
        """Adds a mesh to a study written by column.

        `mesh` is one mesh, the same in every row. With `varies`, "points" or "mesh",
        it is one for each row in order, as a list or a generator; or one for each
        shape, where `shape_of_row` says which shape each row has, as a position from
        0. Where it varies as "mesh", the reason in place of one, such as "failed", says why
        there is none. `shape_ids` are your numbers for the shapes, those of the rows unless given. Or `group` names a label of the
        rows, of the role "group", and there is one shape for each of its
        categories, in their order.

        Meshes that differ in their cells are stored one after the other, and their sizes
        must be known first: `counts` gives the numbers of points, the numbers of
        cells and the length of all their connectivity together. Without it they are all
        held in memory to be counted.

        `positions` is for a shape that a model predicts or that was measured with an
        uncertainty: it names the vector that holds the points of each row, which
        is then added as a quantity on this mesh. `mesh` gives the cells, and its own
        points are a shape to compare with, such as the design, unless `reference` is
        False.

        `frame` names the frame that the points are in, and `coordinates` which of its
        coordinates they have, as in `create`."""
        self._need_columns()
        entries = {"units": units, "varies": varies, "positions": positions, "group": group,
                   "frame": frame, "coordinates": None if coordinates is None else _names(coordinates),
                   "long_name": long_name, "description": description}
        if not reference:
            entries["reference"] = False
        arrays: list[str] = []
        reasons: list[str] = []      # of the shapes before the first that is there
        first: Any = None
        if varies is None:
            if isinstance(mesh, str):
                raise TypeError(f"{name}: without varies it is one mesh for every row, not \"{mesh}\"")
            first, rest = _mesh(mesh, name), iter(())
            n_shapes = 1
        else:
            if isinstance(mesh, Mesh) or hasattr(mesh, "cast_to_unstructured_grid") or \
                    isinstance(mesh, str) or not isinstance(mesh, Iterable):
                raise TypeError(f"{name}: it varies, so give a mesh for each row, as a list or a generator")
            if varies == "mesh" and counts is None:
                # A generator can give one mesh each time, which it moved, so each is kept as it is now.
                kept = []
                for m in mesh:
                    m = _mesh(m, name)
                    if not isinstance(m, str):
                        arrays = arrays or [*m.point_data, *m.cell_data]
                        m = m.outline()
                    kept.append(m)
                mesh = kept
                real = [m for m in mesh if not isinstance(m, str)]
                counts = ([0 if isinstance(m, str) else m.n_points for m in mesh],
                          [0 if isinstance(m, str) else m.n_cells for m in mesh], sum(m.cell_connectivity.size for m in real))
            each = iter(mesh)
            # The first that is there says how many coordinates a point has.
            for m in each:
                m = _mesh(m, name)
                if not isinstance(m, str):
                    first = m
                    break
                reasons.append(m)
            rest = each
        rows = None if shape_of_row is None else _whole("shape_of_row", shape_of_row)
        ids = None if shape_ids is None else _whole("shape_ids", shape_ids)
        if counts is not None and varies != "mesh":
            raise GamutError("", f"{name}: counts are for a mesh that varies as \"mesh\"; leave them out")
        if varies is not None:
            if group is not None:
                n_shapes = -1 if counts is None else len(counts[0])
            else:
                n_shapes = len(mesh) if isinstance(mesh, (list, tuple)) else ids.size if ids is not None else \
                    self._row_count() if rows is None else int(rows.max(initial=-1)) + 1
        sizes = [None, None, 0]
        if varies == "mesh" and len(counts) != 3:
            raise GamutError("", f"{name}: counts has three parts, the numbers of points, the numbers of cells and the length "
                                 "of all their connectivity together")
        if varies == "mesh":
            sizes = [*(_whole("counts", c) for c in counts[:2]), int(counts[2])]
            if sizes[0].size != n_shapes or sizes[1].size != n_shapes:
                raise GamutError("", f"{name}: counts has {sizes[0].size} numbers of points and {sizes[1].size} of cells "
                                     f"for {n_shapes} shapes")
        left = arrays or ([] if first is None else [*first.point_data, *first.cell_data])
        begun = False
        try:
            with _Tree(entries) as tree:
                self._call("gamut_writer_begin_mesh", b(name), tree, first.points.shape[1] if first is not None else 3,
                           n_shapes, _pointer(ids), _pointer(rows), 0 if rows is None else rows.size, _pointer(sizes[0]),
                           _pointer(sizes[1]), sizes[2])
            begun = True
            for why in reasons:
                self._call("gamut_writer_no_shape", b(why))
            while first is not None:
                if isinstance(first, str):
                    self._call("gamut_writer_no_shape", b(first))
                    following = next(rest, None)
                    first = None if following is None else _mesh(following, name)
                    continue
                points, own = _points(first)
                _in_frame(self, name, first)
                self._call("gamut_writer_shape", b(first.units), first.n_points, points.shape[1], _lib.dtype_code(points),
                           _pointer(points), own[0], *_cells(first), own[1])
                following = next(rest, None)
                first = None if following is None else _mesh(following, name)
            self._call("gamut_writer_end")
        except BaseException as e:
            if begun or isinstance(e, KeyboardInterrupt):     # and not what another call had begun
                self._drop()
            raise
        if varies == "mesh":
            self._varying.add(name)
        if left:
            warnings.warn(f"{name}: add_mesh stores the mesh and not the arrays on it, which are {', '.join(left[:12])}"
                          f"{' and more' if len(left) > 12 else ''}. Add those that you need with add_quantity or add_label",
                          stacklevel=3)

    @_alone
    def add_frame(self, name: str, description: str | None = None, *, parent: str | None = None, origin: Any = None,
                  axes: Mapping[str, Any] | None = None, cylindrical_axis: str | None = None,
                  long_name: str | None = None) -> None:
        """Adds a frame to a study written by column, by the words of `frames` in `create`.

        It comes after its parent, and before the meshes and quantities that name it. The vectors that hold
        its origin and its axes can follow, with `add_quantity`, and are needed when the study is
        closed."""
        self._need_columns()
        entries = {"description": description, "parent": parent, "origin": origin, "axes": axes,
                   "cylindrical_axis": cylindrical_axis, "long_name": long_name}
        with _Tree(_frame(name, entries)) as tree:
            self._call("gamut_writer_declare", b"frame", b(name), tree)

    @_alone
    def add_quantity(self, name: str, units: str, values: Any, *, role: str | None = None, mesh: str | None = None,
                     at: str | None = None, axes: Sequence[str] = (), dtype: Any = None, reasons: Any = None,
                     lower: float | None = None, upper: float | None = None, vector: Sequence[str] | None = None,
                     frame: str | None = None, component: str | None = None,
                     reference_values: Mapping[str, str] | None = None,
                     of: str | None = None, statistic: str | None = None, q: float | None = None,
                     method: str | None = None, with_respect_to: str | None = None, run_group: str | None = None,
                     long_name: str | None = None, description: str | None = None) -> None:
        """Adds a quantity for all rows to a study written by column.

        `values` is one array: a value per row; or per row and node or cell of
        `mesh`, "node" unless `at` says "cell"; then its `axes`, which `create`
        declares; and for a `vector` one column per direction. Or it is a
        generator or list of parts for one larger than memory: arrays that follow each
        other, each some whole rows or one row. Where each row has a mesh of its
        own, each part is one row.

        `role` is "result", or for an input "design", "condition" or "time"; without
        it the study does not say which it is. `dtype` is that of the values unless
        given.

        A missing value is NaN. `reasons` says why, for each in an array of the same shape, ""
        where there is a value: "not observed", "failed", "withheld", "unspecified" or
        "not applicable", or the codes of `gamut.exchange`; or one of them, which all the
        values that are NaN have. Of parts, each can be a pair, (values, reasons), or for a row that
        has nothing, also for want of a mesh, the reason alone. A NaN
        without a reason is stored as "unspecified", and `close` says how many there are.

        The other words are those of a declaration in `create`."""
        self._need_columns()
        entries = {"units": units, "role": role, "mesh": mesh, "at": at, "axes": _names(axes) or None, "dtype": dtype,
                   "lower": lower, "upper": upper, "vector": None if vector is None else _names(vector), "frame": frame,
                   "component": component, "reference_values": reference_values, "of": of,
                   "statistic": statistic, "q": q, "method": method, "with_respect_to": with_respect_to,
                   "run_group": run_group, "long_name": long_name, "description": description}
        entries = _entries(name, {k: v for k, v in entries.items() if v is not None})
        if isinstance(values, tuple) and len(values) == 2 and reasons is None and not isinstance(values[1], (str, tuple)) and \
                np.ndim(values[1]) and _is_text(values[1]):
            values, reasons = values
        # A list is a table of numbers, and one of arrays, of arrays with their reasons, or with a reason
        # in place of a row, is parts.
        in_parts = isinstance(values, Iterator) or isinstance(values, (list, tuple)) and any(
            isinstance(v, np.ndarray) and v.ndim > 0 or isinstance(v, str) or isinstance(v, tuple) and len(v) == 2 and
            isinstance(v[0], (np.ndarray, list, tuple)) for v in values)
        every = reasons if isinstance(reasons, str) else None
        if in_parts and reasons is not None and every is None:
            raise GamutError("", f"{name}: give the reasons of parts with each part, as (values, reasons)")
        parts = iter(values) if in_parts else iter([(values, None if every else reasons)])
        code, first = _lib.GAMUT_FLOAT64, []
        while dtype is None and (part := next(parts, None)) is not None:
            first.append(self._part(name, part))
            if not isinstance(part, str):         # its type is that of the quantity
                code = _lib.dtype_code(first[-1][0])
                break
        begun = ended = False
        try:
            with _Tree(entries) as tree:
                self._call("gamut_writer_begin_quantity", b(name), tree, code)
            begun = True
            if every is not None:
                self._call("gamut_writer_reason", b(name), b(every))
            for a, codes in itertools.chain(first, (self._part(name, part) for part in parts)):
                self._call("gamut_writer_part", _lib.dtype_code(a), a.ndim, _extents(a), _pointer(a), _pointer(codes))
            ended = True
            self._call("gamut_writer_end")
        except BaseException as e:
            # An interrupt is raised once the core has done what it was called for.
            if ended and isinstance(e, KeyboardInterrupt):
                e.add_note(f"{name} was already added; do not add it again")
            elif begun or isinstance(e, KeyboardInterrupt):   # and not what another call had begun
                self._drop()
            raise

    @staticmethod
    def _part(name: str, part: Any) -> tuple[np.ndarray, np.ndarray | None]:
        if isinstance(part, str):                 # why a row has nothing
            return np.array(np.nan), np.asarray(_reasons(name, part))
        values, reasons = part if isinstance(part, tuple) and len(part) == 2 else (part, None)
        a = _numbers(name, values)
        if isinstance(reasons, str):
            word, reasons = reasons, np.zeros(a.shape, np.uint8)
            reasons[np.isnan(a)] = _reasons(name, [word])[0]
        codes = None if reasons is None else _reasons(name, reasons)
        if codes is not None and codes.shape != a.shape:
            raise GamutError("", f"{name}: reasons have the shape {codes.shape} and the values {a.shape}")
        return a, codes

    @_alone
    def add_label(self, name: str, values: Any, *, role: str | None = None, categories: Sequence[str] | None = None,
                  mesh: str | None = None, at: str | None = None, long_name: str | None = None,
                  description: str | None = None) -> None:
        """Adds a label to a study written by column: a category for each row, as
        text; or with `mesh` and `at`, "node" or "cell", one for each node or cell of
        a mesh, as text or as whole numbers.

        `role` of a label of the rows is "categorical" unless given; `categories` lists
        those that come first, and others follow as they appear. One that `create`
        declared in `labels` needs only its values."""
        self._need_columns()
        entries = {k: v for k, v in (("role", role), ("categories", None if categories is None else _names(categories)),
                                     ("mesh", mesh), ("at", at), ("long_name", long_name),
                                     ("description", description)) if v is not None}
        texts = codes = None
        _unmasked(name, values)
        given = np.asarray(values)
        if given.dtype.kind in "iu":
            if given.ndim > 1 or isinstance(values, (list, tuple)) and any(isinstance(x, (bool, np.bool_)) for x in values):
                raise GamutError("", f"{name}: give one list of whole numbers, or one of categories as text", name)
            codes = np.array(_lib.int64_exactly(given, name)).reshape(-1)
            n = codes.size
        else:
            texts = _texts(name, values)
            n = len(texts)
        with _Tree(entries) as tree:
            self._call("gamut_writer_label", b(name), tree, None if texts is None else _lib.string_array(texts),
                       _pointer(codes), n)


class Runs:
    """A study created or reopened to add one run at a time."""

    path: str
    format: str
    _turn: Any
    _columns = False
    _declared: dict[str, str]                     # what each name was declared as

    def _call(self, name: str, *args: Any) -> str:
        raise NotImplementedError

    def _drop(self) -> None:
        """Takes back what was begun, for an error that is raised on: also the exit of a signal handler that closed the study."""
        with contextlib.suppress(GamutError):
            self._call("gamut_writer_drop")

    @_alone
    def add_run(self, values: Mapping[str, Any] | None = None, *, mesh: Any = None,
                meshes: Mapping[str, Any] | None = None, reasons: Mapping[str, Any] | None = None,
                row_id: int | None = None, shape_id: Any = None) -> int:
        """Adds one run and returns its row ID.

        `values` gives every input, result and label by name, in the units declared: a
        number, an array for a result on a mesh or with axes, and text for a label.
        For a result that the run does not have, give NaN; or in gamut/2 the reason, "not
        observed", "failed", "withheld", "unspecified", or "not applicable" where the run has
        nothing that could have a value.

        A field can miss some of its values, which are then NaN. In gamut/2 `reasons` says
        why, by name: an array of these words in the shape of the values, "" where there is
        one; or one word for all that are NaN. A NaN without a reason is stored as
        "unspecified", and `close` says how many there are.

        `mesh` is the mesh of the run, a `gamut.Mesh` or a PyVista mesh, or `meshes` gives
        each by name where the study has several. A declared result that is an
        array on it is taken from there; other arrays are left out, with a
        warning the first time. A mesh that is the same in every run is needed once.
        Where every run has a mesh of its own in gamut/2, a run without one says why in its
        place, as mesh="failed", and leaves out the results on it.

        In gamut/2, `row_id` numbers the run, 0, 1, 2 and so on unless given, and
        `shape_id` names the shape that several runs have, so that it is stored once:
        a number, or one by mesh name. A shape without one gets the number of its run.

        A run that is refused leaves nothing behind. Each run is on the disk when this returns,
        so a program that is killed leaves those before: gamut/1 has them in its file, gamut/2 in one
        beside it until `close`."""
        if self._columns:
            raise GamutError("", "this study is written by column; use add_quantity, or create it without n_rows")
        if values is not None and not isinstance(values, Mapping):
            raise TypeError(f"values gives each by its name, as {{\"angle\": 2.0}}, not {type(values).__name__}")
        if reasons is not None and not isinstance(reasons, Mapping):
            raise TypeError(f"reasons gives those of each result by its name, not {type(reasons).__name__}")
        if meshes is not None and not isinstance(meshes, Mapping):
            raise TypeError(f"meshes gives each by its name; give one mesh as mesh=, not meshes={type(meshes).__name__}")
        if mesh is not None and meshes is not None:
            raise GamutError("", "give mesh, or meshes by name, not both")
        given = {None: mesh} if mesh is not None else dict(meshes or {})
        ids = shape_id if isinstance(shape_id, Mapping) else {None: shape_id} if shape_id is not None else {}
        for name in ids:
            if name not in given and not (name is None and len(given) == 1):
                raise GamutError("", "a shape_id goes with a mesh of the run" if name is None else
                                     f"shape_id names {name}, which is not among the meshes of the run")
        got = ctypes.c_int64(-1)
        self._call("gamut_writer_run")
        try:
            for name, value in (values or {}).items():
                self._value(name, value)
            for name, why in (reasons or {}).items():
                if isinstance(why, str):
                    self._call("gamut_writer_reason", b(name), b(why))
                else:
                    codes = _reasons(name, why)
                    self._call("gamut_writer_reasons", b(name), codes.ndim, _extents(codes), _pointer(codes))
            for name, given_mesh in given.items():
                m, number = _mesh(given_mesh, name or "mesh"), ids.get(name, ids.get(None))
                if isinstance(m, str):
                    self._call("gamut_writer_no_mesh", b(name), b(m), number is not None,
                               0 if number is None else _lib.int64_value(number, "shape_id"))
                else:
                    self._mesh(name, m, number)
            remark = self._call("gamut_writer_add", row_id is not None,
                                0 if row_id is None else _lib.int64_value(row_id, "row_id"), ctypes.byref(got))
            if remark:
                warnings.warn(f"{self.path}: {remark}", stacklevel=3)
        except BaseException as e:
            if got.value < 0:
                self._drop()
                raise
            # An interrupt, or a warning that is raised as an error, once the core had added it.
            e.add_note(f"the run was already added to {self.path}, as row {got.value}; do not add it again")
            raise
        return got.value

    def _value(self, name: str, value: Any) -> None:
        if isinstance(value, (bool, np.bool_)):
            value = "true" if value else "false"
        if isinstance(value, np.ndarray) and value.ndim == 0 and value.dtype.kind in "US":
            value = value.item()
        if isinstance(value, str):
            self._call("gamut_writer_text", b(name), b(value))
            return
        # The core refuses a name that no number is given for, and knows the axes that a frame declared.
        try:
            a = _numbers(name, value, self.format)
        except (TypeError, GamutError):
            if self._declared.get(name) in _NUMBERS:
                raise
            a = np.zeros(1)
        self._call("gamut_writer_value", b(name), _lib.dtype_code(a), a.ndim, _extents(a), _pointer(a))

    def _mesh(self, name: str | None, m: Mesh, shape_id: Any) -> None:
        points, ids = _points(m)
        _in_frame(self, name, m)
        self._call("gamut_writer_mesh", b(name), b(m.units), m.n_points, points.shape[1], _lib.dtype_code(points),
                   _pointer(points), ids[0], *_cells(m), ids[1], shape_id is not None,
                   0 if shape_id is None else _lib.int64_value(shape_id, "shape_id"))
        for where, data in (("node", m.point_data), ("cell", m.cell_data)):
            for field in data:
                args = [b(name), b(where), b(field), b(m._units.get(field))]
                if field in m._from:
                    frame, along = m._from[field]
                    self._call("gamut_writer_mesh_frame", *args[:3], b(frame), _lib.string_array(along), len(along))
                if field not in self._declared:
                    a = np.zeros(1)               # named, for the core to say that it is left out
                    self._call("gamut_writer_mesh_data", *args, _lib.dtype_code(a), 1, _extents(a), _pointer(a))
                    continue
                values = np.asarray(data[field])
                if _is_text(values) or values.dtype == np.bool_:
                    texts = _texts(field, values)
                    self._call("gamut_writer_mesh_texts", *args[:3], _lib.string_array(texts), len(texts))
                    continue
                a = _numbers(field, values, self.format)
                self._call("gamut_writer_mesh_data", *args, _lib.dtype_code(a), a.ndim, _extents(a), _pointer(a))


class NewStudy(Runs, Columns):
    """A study being written, of either format, from `gamut.create`; or a gamut/2 one that
    `gamut.open` opened to add runs. Use it in a `with` block, or call `close()`, which finishes the file.

    Give the runs one at a time with `add_run`; or, where `create` was told the rows,
    give the columns with `add_mesh`, `add_quantity` and `add_label`."""

    def __init__(self, path: Any, format: str | None) -> None:
        """A new study; or without a format one that is there, to add runs."""
        self.path = os.fspath(path)
        self.format = format or "gamut/2"
        self._turn = threading.RLock()
        self._columns = False
        self._varying: set[str] = set()           # meshes added with one for each row
        self._declared: dict[str, str] = {}       # what each name was declared as
        self._h: ctypes.c_void_p | None = None
        handle = ctypes.c_void_p()
        if format is not None:
            call("gamut_writer_new", file_path(path), b(format), ctypes.byref(handle))
            self._h = handle
            return
        call("gamut_writer_add_to", None, file_path(path), ctypes.byref(handle))
        self._h = handle
        for kind in ("input", "result", "label", "mesh_label", "mesh", "constant", "axis", "frame"):
            self._declared.update(dict.fromkeys(_lib.strings_out("gamut_writer_names", handle, b(kind)), kind))

    # --- life cycle ------------------------------------------------------------

    def _call(self, name: str, *args: Any) -> str:
        """Calls the core, and returns what it remarks on."""
        if self._h is None:
            raise GamutError("", f"{self.path} is closed")
        err = _lib._Error()
        call(name, self._h, *args, err=err)
        return err.message.decode("utf-8", "replace")

    def _free(self) -> None:
        h, self._h = self._h, None
        if h is not None:
            freed = ctypes.c_void_p(h.value)
            h.value = None                        # also where a call that a signal handler interrupted holds it
            _lib._lib.gamut_writer_free(freed)

    def _count(self) -> int:
        n = ctypes.c_int64()
        self._call("gamut_writer_row_ids", None, 0, ctypes.byref(n))
        return n.value

    @property
    @_alone
    def row_ids(self) -> np.ndarray:
        """The IDs of the runs that the study has so far, as a study opened to add runs
        has some from the start."""
        ids = np.empty(self._count(), np.int64)
        self._call("gamut_writer_row_ids", _pointer(ids), ids.size, None)
        return ids

    @_alone
    def close(self, path: Any = None) -> None:
        """Finishes the file. A new gamut/2 study appears at its path only
        after a successful close. If that path was taken, close it with
        another `path`. If an open reader blocks replacement, close the reader
        and retry. If an append ends with a separate copy, the error names
        it and the session is over."""
        if self._h is None:
            return
        if path is not None:
            self._call("gamut_writer_move", file_path(path))
            self.path = os.fspath(path)
        self._call("gamut_writer_drop")           # a run that a signal handler, which closes the study, interrupted
        remark = self._call("gamut_writer_finish")
        self._free()
        if remark:
            warnings.warn(remark, stacklevel=3)

    def _give_up(self) -> None:
        """Ends it with the runs that it has, or without a file where it has none or was
        written by column."""
        if self._h is not None:
            try:
                self._call("gamut_writer_stop", 1)
            finally:
                self._free()

    def __enter__(self) -> NewStudy:
        return self

    def __exit__(self, kind: Any, error: Any, trace: Any) -> None:
        if kind is None:
            try:
                self.close()
            except BaseException:
                if self.format == "gamut/1":      # it stays unfinished with the runs it has, or goes without one
                    self._free()
                raise
            return
        try:
            self._give_up()
        except GamutError as e:                   # must not hide the error that ended the block
            error.add_note(f"{self.path} was not finished either: {e}")

    def __del__(self) -> None:
        if getattr(self, "_h", None) is None:
            return
        try:
            # The core reports a failed save when there is no caller to receive the error.
            _lib._lib.gamut_writer_stop(self._h, 1, None)
        finally:
            self._free()
        if self._columns:
            warnings.warn(f"{self.path} was not written: its study was never closed. Use it in a with block, or call "
                          "close()", stacklevel=2)

    def __getattr__(self, name: str) -> Any:
        raise AttributeError(_elsewhere(self, name, _NOT_YET), name=name, obj=self)

    def __copy__(self) -> Any:
        raise TypeError("a study being written cannot be copied")

    def __deepcopy__(self, memo: Any) -> Any:
        return self.__copy__()

    def __reduce__(self) -> Any:
        raise TypeError("a study being written cannot be pickled")

    @_alone
    def __repr__(self) -> str:
        state = "closed" if self._h is None else "written by column" if self._columns else f"{self._count()} runs so far"
        return f"<gamut.NewStudy {self.path!r} ({self.format}), {state}>"

    def _need_columns(self) -> None:
        if not self._columns:
            raise GamutError("", "this study is written run by run; to add columns, tell create the rows with n_rows or "
                                 "row_ids (gamut/2)")

    def _row_count(self) -> int:
        return self._rows

    # --- declarations --------------------------------------------------------------

    def _declare(self, kind: str, name: str, entries: Mapping[str, Any]) -> None:
        with _Tree(entries) as tree:
            self._call("gamut_writer_declare", b(kind), b(name), tree)
        self._declared[name] = kind

    def _set(self, key: str, value: Any) -> None:
        self._call("gamut_writer_set", b(key), b(value))

    @property
    def notes(self) -> _Notes:
        """Free public notes: assign items, as `study.notes["solver"] =
        "OpenFOAM v2406"`; text, whole numbers and numbers."""
        return _Notes(self)

    @_alone
    def _note(self, entries: Mapping[str, Any]) -> None:
        with _Tree(entries) as tree:
            self._call("gamut_writer_note", tree)


class More(Runs):
    """The runs of a gamut/1 study that `gamut.open` opened to add them, whose file is
    `handle`."""

    format = "gamut/1"

    def __init__(self, handle: Any, path: Any, declared: dict[str, str]) -> None:
        self.path, self._declared = os.fspath(path), declared
        self._turn = threading.RLock()
        self._h = ctypes.c_void_p()
        if not handle:                            # NULL would open the file anew
            raise GamutError("", f"{self.path} is closed")
        call("gamut_writer_add_to", handle, file_path(path), ctypes.byref(self._h))
        if not handle:                            # closed by a signal handler meanwhile
            raise GamutError("", f"{self.path} is closed")

    def _call(self, name: str, *args: Any) -> str:
        err = _lib._Error()
        call(name, self._h, *args, err=err)
        return err.message.decode("utf-8", "replace")

    def end(self) -> None:
        """Frees what adds the runs, before its file is."""
        h = getattr(self, "_h", None)
        if h:
            freed = ctypes.c_void_p(h.value)
            h.value = None                        # also where a call that a signal handler interrupted holds it
            _lib._lib.gamut_writer_free(freed)

    __del__ = end


class Added(Columns):
    """The columns of a study that is being built with `gamut.exchange`."""

    def __init__(self, study: Any) -> None:
        self._study, self._turn, self._varying = study, threading.RLock(), set()
        self._h = ctypes.c_void_p()
        call("gamut_writer_of", study.handle, ctypes.byref(self._h))

    def _call(self, name: str, *args: Any) -> str:
        if not self._h:
            self._study.handle                    # refused, as it is released
        call(name, self._h, *args)
        return ""

    def _row_count(self) -> int:
        return self._study.row_count()

    def end(self) -> None:
        """Frees what adds the columns, before its study is."""
        h, self._h = getattr(self, "_h", None), None
        if h:
            _lib._lib.gamut_writer_free(h)

    __del__ = end


class _Notes:
    def __init__(self, study: NewStudy) -> None:
        self._study = study

    def __setitem__(self, key: str, value: Any) -> None:
        self._study._note({key: value})


def _points(m: Mesh) -> tuple[np.ndarray, tuple[Any, Any]]:
    """The points as stored, and the IDs of points and cells where the mesh has its
    own. C reads as many as the counts say, so what was changed since is checked."""
    points = m.points
    ids = []
    for what, own, n in (("point_ids", m._point_ids, m.n_points), ("cell_ids", m._cell_ids, m.n_cells)):
        if own is not None and own.size != n:
            raise GamutError("", f"the mesh has {own.size} {what} for {n} {what[:-4]}s; give those of the new {what[:-4]}s")
        ids.append(None if own is None else _pointer(own))
    return points, (ids[0], ids[1])


def _cells(m: Mesh) -> list[Any]:
    types, offsets, corners = m.celltypes, m.cell_offsets, m.cell_connectivity
    if offsets.size != types.size + 1:
        raise GamutError("", f"the mesh has {types.size} celltypes and {offsets.size} cell_offsets; there is one more of these")
    return [types.size, _pointer(types), _pointer(offsets), corners.size, _pointer(corners)]


def new_study(path: Any, format: str, *, inputs: Any, results: Any, meshes: Any, labels: Any, mesh_labels: Any,
              constants: Any, axes: Any, frames: Any, notes: Any, n_rows: Any, row_ids: Any, compression: Any,
              texts: Mapping[str, Any]) -> NewStudy:
    """The study `create` returns for these declarations, each checked."""
    study = NewStudy(path, format)
    try:
        for key, value in texts.items():
            if value is not None:
                study._set(key, value)
        if compression is not True:
            level = 0 if compression is False else _lib.int64_value(compression, "compression")
            study._set("compression", str(level))
        # Axes, frames and meshes first: quantities name them.
        for kind, given, entries in (("axis", axes, _axis), ("frame", frames, _frame), ("mesh", meshes, _entries), ("label", labels, _label),
                                     ("mesh_label", mesh_labels, _mesh_label), ("input", inputs, _entries),
                                     ("result", results, _entries), ("constant", constants, _constant)):
            if given is not None and not isinstance(given, Mapping):
                raise TypeError(f"{kind}: give a mapping of names to declarations, not {type(given).__name__}")
            for name, value in (given or {}).items():
                study._declare(kind, name, entries(name, value))
        if notes is not None:
            if not isinstance(notes, Mapping):
                raise TypeError(f"notes gives each by its key, as {{\"solver\": \"OpenFOAM\"}}, not {type(notes).__name__}")
            study._note(notes)
        if n_rows is not None or row_ids is not None:
            ids = None if row_ids is None else _whole("row_ids", row_ids)
            n = _lib.int64_value(n_rows, "n_rows") if n_rows is not None else ids.size
            if ids is not None and ids.size != n:
                raise GamutError("", f"n_rows is {n} and row_ids has {ids.size}")
            study._call("gamut_writer_rows", _pointer(ids), n)
            study._columns, study._rows = True, n
        study._call("gamut_writer_start")
    except BaseException:
        study._free()
        raise
    return study
