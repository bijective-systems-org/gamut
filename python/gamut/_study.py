"""Study files: create and add runs, or open and read.  Every call goes to
the shared core."""

from __future__ import annotations

import contextlib
import ctypes
import functools
import math
import numbers
import os
import threading
import warnings
from typing import Any, Callable, Mapping, Sequence

import numpy as np

from . import _lib
from ._lib import GamutError, Selection, b, call, file_path


def _one_row(row: Any) -> list[int]:
    """One row position, as the one-element list the core reads."""
    if isinstance(row, (bool, np.bool_)) or not isinstance(row, (int, np.integer)):
        raise GamutError("", f"row: one integer position; got {row!r}")
    return [int(row)]


def _spec(value: Any, key: str) -> dict:
    """A declaration given as a plain string (its units) or a mapping."""
    if isinstance(value, Mapping):
        return dict(value)
    return {key: value}


def _label_spec(value: Any) -> dict:
    """A label declared as `bool`, as its role, or as a mapping."""
    if value is bool:
        return {"role": "categorical", "categories": ["false", "true"]}
    if isinstance(value, str):
        return {"role": value}
    return dict(value)


def _whole(name: str) -> bool:
    """Whether a category's name reads as an integer."""
    return name.lstrip("+-").isdigit()


def _columns(given: Any, one_run: bool = False) -> dict[Any, Any]:
    """Columns by name, from a mapping or a DataFrame, or one run's values from
    a mapping or a DataFrame's row; a DataFrame may repeat a name."""
    if not hasattr(given, "items"):
        kind = type(given).__qualname__ if type(given).__module__ == "builtins" else \
            f"{type(given).__module__}.{type(given).__qualname__}"
        raise GamutError("", f"give one value per name, as {{\"alpha\": 2.0}}, not a {kind}" if one_run else
                             "give one column of values per name, as {\"alpha\": [0.0, 2.0]} or a pandas "
                             f"DataFrame, not a {kind}; pandas.DataFrame(runs) makes one from a list of "
                             "dictionaries, one per run")
    items = list(given.items())
    columns = dict(items)
    if len(columns) != len(items):
        seen: set[Any] = set()
        twice = next(name for name, _ in items if name in seen or seen.add(name))
        raise GamutError("E5", f"two columns are called {twice}; give each name once", str(twice))
    return columns


def _set_constant(handle: Any, name: str, value: Any) -> None:
    """A constant, given as its value and units."""
    if not isinstance(value, (tuple, list)) or len(value) != 2:
        raise GamutError("", f"{name}: a constant is its value and its units, as (12.5, \"m2\"); "
                              f"got {value!r}", name)
    number, units = value
    if isinstance(units, np.ndarray) and units.ndim == 0:
        units = units[()]
    if isinstance(units, (int, np.integer)) and not isinstance(units, bool) and units == 1:
        units = "1"                                     # a number without units
    if isinstance(units, (numbers.Number, np.generic, np.ndarray, list, tuple, dict)) and not isinstance(units, str):
        raise GamutError("E7", f"{name}: a constant is its value and its units, as (12.5, \"m2\"); "
                               f"{units!r} is not units (a number without units has \"1\")", name)
    number = _lib.real(number, name)
    if not isinstance(number, np.generic) and getattr(number, "ndim", None) == 0:
        number = np.asarray(number)[()]                 # its NumPy scalar
    if isinstance(number, np.float32):
        call("gamut_set_constant", handle, b(name), b(units), _lib.GAMUT_FLOAT32, float(number), 0)
    elif isinstance(number, (int, np.integer)) and not isinstance(number, (bool, np.bool_)):
        call("gamut_set_constant", handle, b(name), b(units), _lib.GAMUT_INT64, 0.0,
             _lib.int64_value(number, name))
    else:
        call("gamut_set_constant", handle, b(name), b(units), _lib.GAMUT_FLOAT64, float(number), 0)


def _axes(coordinates: Mapping[str, Any] | None) -> int:
    value = (coordinates or {}).get("axes", 3)
    if isinstance(value, bool) or not isinstance(value, (int, np.integer)):
        raise GamutError("E24", f"coordinates: axes is 1, 2 or 3, not {value!r}")
    return int(value)


def _declare_array(handle: Any, name: str, value: Any, dtype: Any = None) -> None:
    """An array (spec section 3.9), declared as `{"units": "K", "length": 200}`
    with optional "role", "lower", "upper" and "dtype"."""
    spec = _spec(value, "units")
    has = "lower" in spec or "upper" in spec
    call("gamut_declare_array", handle, b(name), b(spec.get("role", "design")), b(spec.get("units")),
         _lib.int64_value(spec.get("length", 0), f"{name}: length"),
         _precision(dtype if dtype is not None else spec.get("dtype")), 1 if has else 0,
         float(_lib.real(spec.get("lower", math.nan), f"{name}: lower")),
         float(_lib.real(spec.get("upper", math.nan), f"{name}: upper")))


class _Declaration(dict):
    """A concept's attributes as a reader relies on them: an entry the file
    lacks is refused, rather than a missing key."""

    def __init__(self, name: str, entries: Mapping[str, str]) -> None:
        super().__init__(entries)
        self.name = name

    def __missing__(self, key: str) -> str:
        raise GamutError("", f"{self.name} has no {key}; gamut validate says what the file "
                              "breaks", self.name)


def _declared(study: "Study", name: str) -> _Declaration:
    return _Declaration(name, study.describe(name))


def _declare_result(handle: Any, name: str, spec: dict, where: str, precision: Mapping[str, Any] = {},
                    round_bits: Mapping[str, Any] = {}) -> None:
    """A scalar or a field; an entry for its name in `precision` or
    `round_bits` stands for its own."""
    q = spec.get("q")
    requested = round_bits.get(name, spec.get("round_bits", -1))
    # np.asarray discards a mask. ctypes wraps an out-of-range C int.
    if np.ma.is_masked(requested):
        raise GamutError("E4", f"{name}: round_bits cannot be masked")
    bits = _lib.int64_exactly(requested, f"{name}: round_bits")
    if bits.ndim or ctypes.c_int(int(bits)).value != int(bits):
        raise GamutError("E4", f"{name}: round_bits must be one integer in C int range")
    call("gamut_declare_result", handle, b(name), b(where), b(spec.get("units")),
         _precision(precision.get(name, spec.get("precision"))),
         b(spec.get("of", "")), b(spec.get("statistic", "")), 0 if q is None else 1,
         float(_lib.real(q, f"{name}: q") or 0.0), b(spec.get("method", "")), b(spec.get("with_respect_to", "")),
         b(spec.get("axis", "")), b(spec.get("vector", "")), int(bits),
         b(spec.get("model", "")), b(spec.get("output", "")))


def _precision(value: Any) -> int:
    if value is None:
        return _lib.GAMUT_AS_GIVEN
    table = {"float32": _lib.GAMUT_FLOAT32, "float64": _lib.GAMUT_FLOAT64,
             "int64": _lib.GAMUT_INT64}
    try:
        return table[str(np.dtype(value)) if not isinstance(value, str) else value]
    except (KeyError, TypeError):
        raise GamutError("E4", f"precision {value!r} is not float32, float64 or int64") from None


def _one_at_a_time(method: Callable[..., Any]) -> Callable[..., Any]:
    """Holds the study while `method` uses its handle, so threads take turns on
    one study: each run goes in whole, and `close` waits for the call another
    thread is in, whose handle the core would free."""
    @functools.wraps(method)
    def held(self: "Study", *args: Any, **kw: Any) -> Any:
        with self._turn:
            opened = self._h is not None
            try:
                return method(self, *args, **kw)
            except GamutError as e:
                self._refused = str(e)
                if opened and self._h is None:    # by a signal handler, which runs on this thread
                    raise GamutError("", f"{self.path} was closed before this call was done" +
                                     ("; what the call was adding is not in the file" if self._writing else "")
                                     ) from None
                raise
    return held


# What reads each kind `describe` names, for a refusal to say.
_GETTERS = {"parameter": ("a parameter", "get_parameter"), "array": ("an array", "get_array"),
            "label": ("a label", "get_label"), "scalar": ("a scalar", "get_scalar"),
            "field": ("a field", "get_field"), "mesh_label": ("a mesh label", "get_mesh_label")}


class Study:
    """A study file open to write (from `create`) or to read (from `open`).

    Writing: `add_run`, `add_runs`, `set_mesh`, `notes`, `set_private`.
    Reading: `kind`, `type`, `addons`, `row_count`, `names`, `describe`,
    `select`, `get_row_ids`, `get_parameter`, `get_array`, `get_label`,
    `get_label_codes`, `get_scalar`, `get_constant`, `get_field`,
    `get_points`, `get_cells`, `get_mesh_label`, `categories`, `table`,
    `related`, `outside`, `notes`, `private_names`, `get_private`,
    `model_numbers`.
    Rows are positions counted from 0; a `rows` argument takes a position,
    a list of them, a slice, or None for every row.

    Arrays it returns are the caller's own; it is a context manager, and
    `close()` releases the file."""

    def __init__(self, handle: ctypes.c_void_p, path: str, writing: bool) -> None:
        self._h = handle
        self.path = path
        self._writing = writing
        self._appender = 0                        # the process that opened it to append, or 0
        self._refused = ""                        # what the last refused call said
        self._group: str | None = None
        self._mesh_kind = ""
        self._per = ""
        self._axes = 3
        self._described: dict[str, dict[str, str]] = {}
        # Writing: the tables, in code order, of the labels with a name that
        # reads as an integer.
        self._numbered: dict[str, list[str]] = {}
        self._tables: dict[str, dict[str, None]] = {}
        self._rows: int | None = None
        self._turn = threading.RLock()            # see _one_at_a_time
        self._closing: Any = None                 # the core's error record of the last close
        if not writing:
            self._mesh_kind = self._info("mesh_kind")
            self._per = self._info("per")

    # --- life cycle -------------------------------------------------------

    @_one_at_a_time
    def close(self) -> None:
        """Finishes the file.  A refused close (a shared mesh never set, a
        model file without a model) keeps it open to fix and close again.
        When another program replaced a file open to append to, that file
        stays, and the error names the copy that has the added runs."""
        if self._h is None:
            return
        # An interrupt can land between the core's return and the next line,
        # or a signal handler that closes the study too, and releasing the
        # handle twice ends the process. The core clears the error first, so
        # what `err` holds says how far it got.
        if self._closing is not None and not self._closing.message:
            self._release()
            return
        err = self._closing = _lib._Error(message=b"not called")
        try:
            call("gamut_close", self._h, err=err)
        except GamutError:
            if self._h is not None:               # else a signal handler closed it first
                raise
        finally:
            if not err.message and self._h is not None:
                self._release()

    @_one_at_a_time
    def _abandon(self, remove: bool) -> None:
        """Releases the file without finishing it; with `remove`, deletes a
        file this handle created.  For giving up after an error."""
        if self._h is not None:
            h = ctypes.c_void_p(self._h.value)
            self._release()
            _lib._lib.gamut_abandon(h, int(remove))

    def _release(self) -> None:
        """Forgets the handle, also where a call on this thread still holds it:
        a signal handler can close the study in the middle of an add_run, whose
        next call the core then refuses instead of using freed memory."""
        h, self._h = self._h, None
        h.value = None

    def __enter__(self) -> "Study":
        return self

    def __repr__(self) -> str:
        if self._h is None:
            return f"<gamut.Study {self.path!r}, closed>"
        if self._writing:
            return f"<gamut.Study {self.path!r}, open to add runs>"
        try:
            return f"<gamut.Study {self.path!r} ({self.kind}, {self.type}, {self.row_count} rows)>"
        except GamutError:                        # a damaged file still prints
            return f"<gamut.Study {self.path!r}>"

    def __exit__(self, exc_type: Any, exc: Any, tb: Any) -> None:
        if exc_type is None:
            # Nothing can be fixed once the block has ended: a file that
            # cannot be finished is discarded, and the refusal raised.
            try:
                self.close()
            except GamutError:
                self._abandon(remove=True)
                raise
            return
        # Leaving on an error: finish the file if it can be finished, else
        # discard a file this study created; the first error stands.
        told = self._refused
        try:
            self.close()
        except GamutError as e:
            self._abandon(remove=True)
            with contextlib.suppress(UserWarning):   # where warnings are errors
                self._warn_not_added(e, told)

    def __del__(self) -> None:
        told = getattr(self, "_refused", "")
        try:
            self.close()
        except Exception as e:
            try:
                self._abandon(remove=False)
                self._warn_not_added(e, told)
            except Exception:
                pass

    def _warn_not_added(self, e: Exception, told: str) -> None:
        """Says why the runs of an append are not in the file where `close`
        failed and its error goes to no one, unless the last refused call
        `told` it. A process forked from the one that opened it adds none."""
        if self._appender == os.getpid() and isinstance(e, GamutError) and str(e) != told:
            warnings.warn(str(e), stacklevel=3)

    def _handle(self) -> ctypes.c_void_p:
        if self._h is None:
            raise GamutError("", f"{self.path} is closed")
        return self._h

    def _need_writer(self) -> None:
        if not self._writing:
            raise GamutError("", f"{self.path} was opened to read; add runs to a file "
                                  "from gamut.create or gamut.open(path, mode='a')")

    def _need_reader(self) -> None:
        if self._writing:
            raise GamutError("", f"{self.path} is open to write; close it and open it "
                                  "with gamut.open to read")

    # --- writing ----------------------------------------------------------

    @_one_at_a_time
    def set_mesh(self, points: Any = None, cells: Any = None,
                 labels: Mapping[str, Any] | None = None, n_nodes: int | None = None) -> None:
        """A shared mesh: its cells (types, offsets, connectivity), its fixed
        mesh labels, and its points when the geometry is fixed.  When the
        coordinates come with the runs, give `n_nodes` instead of points."""
        self._need_writer()
        h = self._handle()
        call("gamut_geometry_begin", h)
        if points is None:
            if n_nodes is None:
                raise GamutError("", "give the points, or n_nodes when the coordinates "
                                      "come with the runs")
            call("gamut_geometry_points", h, _lib.GAMUT_FLOAT64, None, 0,
                 _lib.int64_value(n_nodes, "n_nodes"), self._axes)
        self._stage_geometry(points, cells, labels or {}, nodes_hint=n_nodes)
        call("gamut_set_mesh", h)

    def _stage_geometry(self, points: Any, cells: Any, labels: Mapping[str, Any],
                        nodes_hint: int | None) -> None:
        h = self._handle()
        if points is not None:
            pts = _lib.as_array(points, "points")
            if pts.ndim != 2:
                raise GamutError("E5", "points are nodes x axes")
            call("gamut_geometry_points", h, _lib.dtype_code(pts), pts.ctypes.data_as(ctypes.c_void_p),
                 pts.size, pts.shape[0], pts.shape[1])
        elif nodes_hint is None and cells is not None:
            raise GamutError("", "give the points, or n_nodes through points of the right shape")
        if cells is not None:
            if len(cells) != 3:
                raise GamutError("", "cells are three arrays, (types, offsets, connectivity): a VTK type per "
                                      "cell, where each cell starts with the total last, "
                                      "and the node numbers")
            types, offsets, conn = cells
            t = _lib.int64_exactly(types, "cell types")
            if t.size and (t.min() < 0 or t.max() > 255):
                bad = t[(t < 0) | (t > 255)].flat[0]
                raise GamutError("E6", f"cell types: {bad} is not a VTK cell type (spec section 15)")
            t = np.ascontiguousarray(t.astype(np.uint8))
            o = np.ascontiguousarray(_lib.int64_exactly(offsets, "cell offsets"))
            c = np.ascontiguousarray(_lib.int64_exactly(conn, "cell connectivity"))
            call("gamut_geometry_cells", h, t.ctypes.data_as(ctypes.c_void_p), t.size,
                 o.ctypes.data_as(ctypes.c_void_p), o.size, c.ctypes.data_as(ctypes.c_void_p), c.size)
        for name, values in labels.items():
            _lib.refuse_masked(values, f"mesh label {name}")
            v = np.asarray(values)
            if v.dtype == np.bool_ or v.dtype == object and all(isinstance(x, (bool, np.bool_)) for x in v.flat):
                v = v.astype(np.int64)            # a condition on the points
            v = np.ascontiguousarray(_lib.int64_exactly(v, f"mesh label {name}"))
            if v.size != len(v):
                raise GamutError("E5", f"mesh label {name}: one integer per node or cell, not an "
                                       f"array of shape {v.shape}")
            call("gamut_geometry_label", h, b(name), v.ctypes.data_as(ctypes.c_void_p), len(v))

    def add_run(self, values: Mapping[str, Any], *, fields: Mapping[str, Any] | None = None,
                points: Any = None, cells: Any = None,
                mesh_labels: Mapping[str, Any] | None = None) -> int:
        """Adds one run and returns its id. Give each parameter, scalar
        and array in its declared units and each label by name. An integer
        given for a label is a code, the name's place in the label's table
        counted from 0: with the categories "converged" and "failed", 0 is
        converged and 1 is failed. A boolean given for a label is the name
        "true" or "false", or "True" or "False" where the label has those.
        `fields` gives one value per node or cell."""
        columns = {}
        for name, value in _columns(values, one_run=True).items():
            # Recognize the old (value, units) syntax before NumPy coerces it.
            if isinstance(value, tuple) and len(value) == 2 and isinstance(value[1], str):
                raise GamutError("", f"{name}: pass the value alone to add_run. "
                                     "Convert only if the units differ.", name)
            # One value taken from a labelled array (xarray), as the value itself,
            # and a run's array as add_runs takes a column.
            if getattr(value, "ndim", None) == 0 and not isinstance(value, np.ndarray):
                value = np.asarray(value)
            columns[name] = [_lib.column(value) if hasattr(value, "isna") else value]
        flds = {k: _lib.as_array(v, k) for k, v in (fields or {}).items()}
        if self._mesh_kind != "changing":
            flds = {k: v.reshape(1, -1) for k, v in flds.items()}
        return self._commit(1, columns, flds, [points] if points is not None else None,
                            [cells] if cells is not None else None,
                            [mesh_labels] if mesh_labels is not None else None)[0]

    def add_runs(self, columns: Mapping[str, Any], *, fields: Mapping[str, Any] | None = None,
                 points: Sequence[Any] | None = None, cells: Sequence[Any] | None = None,
                 mesh_labels: Sequence[Mapping[str, Any]] | None = None) -> list[int]:
        """Adds many runs at once: `columns` maps each name to one value per
        run, as a dict of arrays or a pandas DataFrame does, and each array
        to runs x length; `fields` to runs x sites (a changing mesh: every
        run's values end to end); `points`, `cells`, `mesh_labels` one per run
        when the geometry changes (with a group, a run's is its member's).
        Give labels by name: an integer is a code, as in `add_run`.

        Python raises an interrupt (Ctrl-C) once the call has finished, so a
        note on that KeyboardInterrupt says when the runs were added."""
        columns = _columns(columns)
        counts = {name: len(v) if _lib.iterable(v) else 1 for name, v in columns.items()}
        lengths = set(counts.values())
        if len(lengths) != 1:
            given = ", ".join(f"{name} {n}" for name, n in counts.items()) or "no columns"
            raise GamutError("E5", f"every column needs the same number of runs; given {given}")
        return self._commit(lengths.pop(), columns, dict(fields or {}), points, cells,
                            mesh_labels)

    def _note_names(self, label: str, names: Sequence[Any]) -> None:
        """Follows the table of `label` as the core grows it: each new name
        takes the next code."""
        table = self._tables.setdefault(label, {})
        text = (x.decode("utf-8", "replace") if isinstance(x, bytes) else _lib.text_of(x) for x in names)
        new = [x for x in dict.fromkeys(text) if x not in table]
        table.update(dict.fromkeys(new))
        if label in self._numbered:
            self._numbered[label] += new
        elif any(map(_whole, new)):
            self._numbered[label] = list(table)

    def _booleans(self, label: str) -> Sequence[str]:
        """The names that booleans given for `label` take: "True" and "False"
        where its table has them, as a CSV that pandas wrote does, else none
        of their own."""
        table = self._tables.get(label, {})       # looked up, not copied: a label can name every run
        python = "True" in table or "False" in table
        return ("False", "True") if python and not ("true" in table or "false" in table) else ()

    def _refuse_ambiguous(self, label: str, codes: np.ndarray) -> None:
        """An integer given for a label is its code. Where the names are
        numbers too, one that is another name's code is refused rather than
        taken for either."""
        table = self._numbered[label]
        for x in np.unique(codes).tolist():
            if 0 <= x < len(table) and table[x] != str(x):
                raise GamutError("E9", f"{label}: the integer {x} given for a label is a code, here of the "
                                       f"name {table[x]!r}, and this label's names are numbers; give names "
                                       f"as text, as '{x}'", label)

    @_one_at_a_time
    def _commit(self, n: int, columns: Mapping[str, Any], fields: Mapping[str, Any],
                points: Sequence[Any] | None, cells: Sequence[Any] | None,
                mesh_labels: Sequence[Mapping[str, Any]] | None) -> list[int]:
        self._need_writer()
        h = self._handle()
        call("gamut_batch_begin", h, n)
        keep = []
        named: dict[str, list[str]] = {}
        group_names: list[str] | None = None
        for name, vals in columns.items():
            _lib.refuse_masked(vals, name)
            arr = _lib.column(vals)
            if arr.dtype.kind in "UST" or arr.dtype == object or arr.dtype == np.bool_:
                names = _lib.label_names([vals] if isinstance(vals, (str, bytes)) else vals, name,
                                         self._booleans(name))
                call("gamut_batch_names", h, b(name), _lib.string_array(names), len(names))
                named[name] = names
                if name == self._group:
                    group_names = names
                continue
            given = _lib.as_array(arr, name)
            if name in self._numbered and given.dtype.kind in "iu":
                self._refuse_ambiguous(name, given)
            a = given.ravel()
            keep.append(a)
            call("gamut_batch_values", h, b(name), _lib.dtype_code(a), a.ctypes.data_as(ctypes.c_void_p),
                 given.shape[0] if given.ndim > 1 else 0, a.size)
        for name, vals in fields.items():
            given = _lib.as_array(vals, name)
            a = given.ravel()
            keep.append(a)
            call("gamut_batch_values", h, b(name), _lib.dtype_code(a), a.ctypes.data_as(ctypes.c_void_p),
                 given.shape[0] if given.ndim > 1 else 0, a.size)
        points = None if points is None else list(points)
        cells = [None] * n if cells is None else list(cells)
        mesh_labels = [None] * n if mesh_labels is None else list(mesh_labels)
        alone = [i for i, c in enumerate(cells) if c is not None] + [i for i, m in enumerate(mesh_labels) if m]
        if any(points is None or i < len(points) and points[i] is None for i in alone):
            raise GamutError("", "cells and mesh labels come with a run's points; give the points too, or "
                                 "leave them out when the run uses the mesh the file has")
        if points is not None:
            for what, given in (("points", points), ("cells", cells), ("mesh_labels", mesh_labels)):
                if len(given) != n:
                    raise GamutError("E5", f"{what}: {len(given)} given for {n} runs; give one per run")
            if self._group is not None:
                # Every run's geometry, keyed by its member: the core refuses a
                # member given two different geometries in one batch.
                if group_names is None:
                    raise GamutError("E2", f"give {self._group} by name so geometry can be "
                                            "matched to members")
                for i, member in enumerate(group_names):
                    if points[i] is None:
                        continue
                    call("gamut_geometry_begin", h)
                    self._stage_geometry(points[i], cells[i], mesh_labels[i] or {}, None)
                    call("gamut_batch_geometry_for_member", h, b(member))
            else:
                for i in range(len(points)):
                    call("gamut_geometry_begin", h)
                    self._stage_geometry(points[i], cells[i], mesh_labels[i] or {}, None)
                    call("gamut_batch_geometry_for_row", h)
        first = ctypes.c_int64(-1)
        try:
            call("gamut_batch_commit", h, ctypes.byref(first))
            del keep
            for name, names in named.items():
                self._note_names(name, names)
            return list(range(first.value, first.value + n))
        except KeyboardInterrupt as e:
            if n and first.value >= 0:            # raised once the core had added them
                for name, names in named.items():
                    self._note_names(name, names)
                e.add_note(("the run was already added" if n == 1 else f"the {n} runs were already added") +
                           f" to {self.path}; do not add {'it' if n == 1 else 'them'} again")
            raise

    # --- reading ------------------------------------------------------------

    @_one_at_a_time
    def _info(self, key: str) -> str:
        values = _lib.strings_out("gamut_info", self._handle(), b(key))
        return values[0] if values else ""

    @property
    def kind(self) -> str:
        """"data" (runs) or "model" (a fitted model)."""
        self._need_reader()
        return self._info("kind")

    @property
    def type(self) -> str:
        """"table" (no mesh), "shared" or "changing", after the mesh."""
        self._need_reader()
        return self._info("type")

    @property
    @_one_at_a_time
    def addons(self) -> list[str]:
        """What the file holds beyond its type: "time", "uncertainty",
        "gradients"."""
        self._need_reader()
        return _lib.strings_out("gamut_info", self._handle(), b("addons"))

    @property
    def row_count(self) -> int:
        """The number of rows: runs, or saved steps of transient runs."""
        self._need_reader()
        if self._rows is None:
            self._rows = int(self._info("row_count"))
        return self._rows

    @_one_at_a_time
    def names(self, group: str) -> list[str]:
        """The names in a group: "parameters", "arrays", "labels", "scalars",
        "constants", "node_fields", "cell_fields", "node_labels",
        "cell_labels", "tables" or "models"."""
        self._need_reader()
        return _lib.strings_out("gamut_names", self._handle(), b(group))

    @_one_at_a_time
    def describe(self, name: str | None = None) -> dict[str, str]:
        """A concept's attributes as text, or with no name the file's own."""
        self._need_reader()
        key = name or ""
        cached = self._described.get(key)
        if cached is None:
            keys, values = _lib.two_strings_out("gamut_describe", self._handle(), b(key))
            cached = self._described[key] = dict(zip(keys, values))
        return dict(cached)

    @_one_at_a_time
    def model_numbers(self, id: str) -> dict[str, Any]:
        """A model's stored numbers (spec section 12), as the dictionary its
        `save` gave, except that the keys come back in alphabetical order:
        look each number up by its name. The model's type need not be
        registered."""
        self._need_reader()
        from ._models import _from_tree
        handle = ctypes.c_void_p()
        call("gamut_model_numbers", self._handle(), b(id), ctypes.byref(handle))
        try:
            return _from_tree(handle)
        finally:
            _lib._lib.gamut_tree_free(handle)

    @_one_at_a_time
    def _get(self, name: str, rows: Any = None, sites: Any = None,
             dtype: Any = np.float64, squeeze_row: bool = True) -> np.ndarray:
        self._need_reader()
        r = Selection(rows, "rows")
        s = Selection(sites, "sites")
        r.resolve(self.row_count)
        if s._slice is not None:
            # A slice of sites needs their count first.
            s.resolve(self._site_count(name, r))
        out = _lib.read(self._handle(), name, r, s, np.dtype(dtype))
        # One row asked as a single position drops the row axis.
        if squeeze_row and r.single and out.ndim >= 1 and out.shape[0] == 1:
            out = out[0]
        return out

    def _site_count(self, name: str, rows: Selection) -> int:
        # Counted on the first selected row: a shared mesh gives every row
        # the same sites, and all rows' sites at once can pass the read limit
        # when only a few sites are wanted.
        first = None
        if rows.sel.kind == _lib.SEL_ALL:
            first = 0 if self.row_count else None
        elif rows.sel.kind == _lib.SEL_RANGE:
            first = rows.sel.start if rows.sel.stop > rows.sel.start else None
        elif rows._keep is not None and len(rows._keep):
            first = int(rows._keep[0])
        one = rows if first is None else Selection(first, "rows")
        shape = (ctypes.c_int64 * 4)()
        rank = ctypes.c_int()
        all_sites = Selection(None, "sites")
        call("gamut_shape", self._handle(), b(name), one.pointer(), all_sites.pointer(),
             ctypes.byref(rank), shape, len(shape))
        dims = [shape[i] for i in range(rank.value)]
        if name == "coordinates":
            return dims[-2]
        return dims[-1]

    def get_row_ids(self, rows: Any = None) -> np.ndarray:
        """Each row's id, unique in the file and kept when runs are
        extracted to another; not its position."""
        return self._get("row", rows, dtype=np.int64)

    def get_parameter(self, name: str, rows: Any = None) -> np.ndarray:
        """A parameter's value in each row, as stored, in the units
        `describe(name)` gives."""
        d = self.describe(name)
        return self._get(name, rows, dtype=np.int64 if d.get("dtype") == "int64" else np.float64)

    def get_array(self, name: str, rows: Any = None, values: Any = None) -> np.ndarray:
        """An array's values in each row, rows x length (one row asked by
        its position gives its values alone). `values` selects among them.
        `describe(name)` gives their stored units."""
        d = self.describe(name)
        return self._get(name, rows, values, dtype=np.int64 if d.get("dtype") == "int64" else np.float64)

    @_one_at_a_time
    def outside(self, name: str, rows: Any = None) -> np.ndarray:
        """How far each row's value of the parameter `name`, or each value of
        the array `name` (rows x length), lies outside the bounds the file
        declares for it, in its units: 0 inside or on a bound, `value -
        lower` (negative) below, `value - upper` (positive) above, NaN where
        the value is missing.  One with no bounds is refused.  The answer of `evaluate` keeps the model's
        bounds, so this says which of its rows lie outside the range the
        model was fitted on, and how far."""
        self._need_reader()
        r = Selection(rows, "rows")
        r.resolve(self.row_count)
        out = _lib.outside(self._handle(), name, r)
        return out[0] if r.single else out

    @_one_at_a_time
    def get_label(self, name: str, rows: Any = None) -> np.ndarray:
        """A label's category name in each row."""
        self._need_reader()
        r = Selection(rows, "rows")
        r.resolve(self.row_count)
        out = np.array(_lib.strings_out("gamut_label_names", self._handle(), b(name), r.pointer()),
                       dtype=str)
        return out[0] if r.single else out

    def get_label_codes(self, name: str, rows: Any = None) -> np.ndarray:
        """A label's code in each row; `categories(name)[code]` is its name."""
        # Read as integers, any other values would be cut to them.
        if self.describe(name).get("kind") not in ("label", "mesh_label"):
            raise GamutError("", f"no label {name!r}", name)
        return self._get(name, rows, dtype=np.int64)

    def get_scalar(self, name: str, rows: Any = None) -> np.ndarray:
        """A scalar result in each row, NaN where a run has none."""
        if name == "row" or self.describe(name).get("dtype") == "int64":
            return _lib.float64_exactly(self._get(name, rows, dtype=np.int64), name)[()]
        return self._get(name, rows, dtype=self._result_dtype(name))

    def get_constant(self, name: str) -> Any:
        """A constant's one value for the whole study."""
        d = self.describe(name)
        if d.get("kind") != "constant":
            what, use = _GETTERS.get(d.get("kind", ""), ("", ""))
            raise GamutError("", f"{name} is {what}, not a constant; use {use}" if what
                             else f"{name} is not a constant", name)
        if d.get("dtype") == "int64":
            return int(self._get(name, dtype=np.int64))
        return float(self._get(name))

    def get_cells(self, row: int | None = None) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
        """The cells as VTK gives them: a type per cell, offsets (one more
        than the cells), node numbers. A changing mesh needs the `row`."""
        rows = None if row is None else _one_row(row)
        return (self._get("cells/types", rows, dtype=np.uint8),
                self._get("cells/offsets", rows, dtype=np.int64),
                self._get("cells/connectivity", rows, dtype=np.int64))

    def get_points(self, row: int | None = None) -> np.ndarray:
        """Node coordinates, nodes x axes. A geometry that changes with the
        run (per run or per group member) needs the `row`."""
        if row is None and self._per not in ("fixed", ""):
            raise GamutError("", "this mesh's geometry changes; give the row")
        rows = None if row is None else _one_row(row)
        out = self._get("coordinates", rows, dtype=self._coordinate_dtype(), squeeze_row=False)
        if row is not None and self._mesh_kind == "shared":
            out = out[0]
        return out

    def get_field(self, name: str, rows: Any = None, nodes: Any = None, cells: Any = None) -> np.ndarray:
        """A field: runs x nodes (or cells) on a shared mesh, one row's
        values on a changing mesh. `nodes` or `cells` choose sites by
        position, as `rows` chooses rows."""
        if nodes is not None and cells is not None:
            raise GamutError("", f"{name}: give nodes or cells, not both")
        sites = nodes if nodes is not None else cells
        if sites is not None:
            given = "nodes" if nodes is not None else "cells"
            at = self.describe(name).get("location")
            if at in ("node", "cell") and given != at + "s":
                raise GamutError("", f"{name} is a {at} field: choose its sites with "
                                      f"{at}s, not {given}")
        if self._mesh_kind == "changing":
            one = isinstance(rows, (list, tuple, np.ndarray)) and len(rows) == 1
            if not one and (rows is None or _lib.iterable(rows) or isinstance(rows, slice)):
                raise GamutError("", f"{name}: a changing mesh is read one row at a time; "
                                      "reads across rows need a shared mesh")
            rows = list(rows) if one else _one_row(rows)
        # A changing mesh's field has no row axis (one row at a time).
        return self._get(name, rows, sites, dtype=self._result_dtype(name),
                         squeeze_row=self._mesh_kind != "changing")

    def get_mesh_label(self, name: str, row: int | None = None) -> np.ndarray:
        """A mesh label's code per node or cell; `categories(name)` names
        the codes (a zone, a boundary patch)."""
        if self.describe(name).get("kind") != "mesh_label":
            raise GamutError("", f"no mesh label {name!r}", name)
        rows = None if row is None else _one_row(row)
        out = self._get(name, rows, dtype=np.int64, squeeze_row=False)
        return out[0] if row is not None and self._mesh_kind == "shared" else out

    @_one_at_a_time
    def categories(self, name: str) -> list[str]:
        """The category table of a label or mesh label: code c names entry c."""
        table = self.describe(name).get("category")
        if not table:
            raise GamutError("", f"{name} has no category table; its codes are its values")
        return _lib.strings_out("gamut_table", self._handle(), b(table))

    def table(self, names: Sequence[str] | None = None, rows: Any = None) -> dict[str, np.ndarray]:
        """The run table as columns: parameters, labels (as names), scalars.
        An array is not among them unless named; it comes as rows x length."""
        self._need_reader()
        if names is None:
            names = self.names("parameters") + self.names("labels") + self.names("scalars")
        names = _lib.texts(names)
        labels = set(self.names("labels"))
        params = set(self.names("parameters"))
        arrays = set(self.names("arrays"))
        out: dict[str, np.ndarray] = {}
        for n in names:
            if n in labels:
                out[n] = self.get_label(n, rows)
            elif n in params:
                out[n] = self.get_parameter(n, rows)
            elif n in arrays:
                out[n] = self.get_array(n, rows)
            else:
                out[n] = self.get_scalar(n, rows)
        return out

    # --- notes and private records ---------------------------------------------

    @property
    @_one_at_a_time
    def notes(self) -> Any:
        """Free-form public notes: a dict when reading; assign items when
        writing (`study.notes["solver"] = "OpenFOAM v2406"`)."""
        if self._writing:
            return _NotesWriter(self)
        keys, kinds, values = [], [], []
        k, t, v = ctypes.c_void_p(), ctypes.c_void_p(), ctypes.c_void_p()
        call("gamut_notes", self._handle(), ctypes.byref(k), ctypes.byref(t), ctypes.byref(v))
        try:
            for h, dst in ((k, keys), (t, kinds), (v, values)):
                for i in range(_lib._lib.gamut_strings_count(h)):
                    dst.append(_lib._lib.gamut_strings_get(h, i).decode("utf-8", "replace"))
        finally:
            for h in (k, t, v):
                _lib._lib.gamut_strings_free(h)
        cast = {"int": int, "float": float, "bool": lambda x: x == "1", "text": str}
        return {key: cast[kind](val) for key, kind, val in zip(keys, kinds, values)}

    @_one_at_a_time
    def _set_note(self, key: str, value: Any) -> None:
        h = self._handle()
        if isinstance(value, bool) or isinstance(value, (int, np.integer)):
            call("gamut_set_note_int", h, b(key), _lib.int64_value(value, key))
        elif isinstance(value, (float, np.floating)):
            call("gamut_set_note_float", h, b(key), float(value))
        elif isinstance(value, str):
            call("gamut_set_note_text", h, b(key), b(value))
        else:
            raise GamutError("", f"a note is text, an integer or a float, not {type(value).__name__}")

    @_one_at_a_time
    def set_private(self, name: str, data: bytes) -> None:
        """A producer's own record: bytes no other reader interprets."""
        self._need_writer()
        if isinstance(data, (int, np.integer)):   # bytes(5) is five zero bytes
            raise GamutError("", f"{name}: a private record is bytes, not a number", name)
        buf = bytes(data)
        call("gamut_set_private", self._handle(), b(name), buf, len(buf))

    @_one_at_a_time
    def private_names(self) -> list[str]:
        """The names of the producer's own records (`set_private`)."""
        self._need_reader()
        return _lib.strings_out("gamut_private_names", self._handle())

    @_one_at_a_time
    def get_private(self, name: str) -> bytes:
        """A producer's own record, the bytes `set_private` stored."""
        self._need_reader()
        n = ctypes.c_int64()
        call("gamut_get_private", self._handle(), b(name), None, 0, ctypes.byref(n))
        out = ctypes.create_string_buffer(max(n.value, 1))
        call("gamut_get_private", self._handle(), b(name), out, n.value, ctypes.byref(n))
        return out.raw[: n.value]

    @_one_at_a_time
    def select(self, where: str) -> np.ndarray:
        """The positions of the rows `where` selects, e.g.
        "mach > 0.5 and status == converged". See the selection reference
        in `docs/reference/selecting.md` for the conditions `where` accepts."""
        self._need_reader()
        rows = self.row_count
        out = np.empty(rows if 0 < rows <= _lib.MAX_ROWS_SCANNED else 1, dtype=np.int64)
        n = ctypes.c_int64()
        call("gamut_select", self._handle(), b(where), out.ctypes.data_as(ctypes.POINTER(ctypes.c_int64)),
             out.size, ctypes.byref(n))
        return out[: n.value].copy()

    @_one_at_a_time
    def related(self, name: str) -> dict[str, Any]:
        """What describes `name` (spec section 6): its std, its quantiles by
        q, its derivatives by what they are taken with respect to
        ("coordinates:x" for node position along x), and the parts of its
        vector, itself among them. It holds one result of each kind: where
        two are declared as the same one, such as two stds, a warning names
        both."""
        self._need_reader()
        out: dict[str, Any] = {"std": None, "quantiles": {}, "derivatives": {}, "vector": []}
        same: dict[tuple[str, str], list[str]] = {}
        for kind, key, other in zip(*_lib.lists_out("gamut_related", 3, self._handle(), b(name))):
            same.setdefault((kind, key), []).append(other)
            if kind == "std":
                out["std"] = other
            elif kind == "quantile":
                out["quantiles"][float(key)] = other
            elif kind == "derivative":
                out["derivatives"][key] = other
            elif kind == "vector":
                out["vector"].append(other)
        for (kind, key), others in same.items():
            if kind != "vector" and len(others) > 1:
                what = f"{float(key)} quantile" if kind == "quantile" else \
                    f"derivative by {key}" if kind == "derivative" else kind
                warnings.warn(f"{' and '.join(others)} are each declared as the {what} of {name}; related "
                              f"gives only {others[-1]}. Read each by its own name; describe(name) gives its "
                              "method, when it has one", stacklevel=3)
        return out

    def _result_dtype(self, name: str) -> Any:
        return np.float32 if self.describe(name).get("dtype") == "float32" else np.float64

    def _coordinate_dtype(self) -> Any:
        return np.float32 if self.describe("coordinates").get("dtype") == "float32" else np.float64


class _NotesWriter:
    """`study.notes[key] = value` while writing: text, integers, floats."""

    def __init__(self, study: Study) -> None:
        self._study = study

    def __setitem__(self, key: str, value: Any) -> None:
        self._study._set_note(key, value)


def create(path: str, *, writer: str, parameters: Mapping[str, Any] | None = None,
           arrays: Mapping[str, Any] | None = None, labels: Mapping[str, Any] | None = None, scalars: Mapping[str, Any] | None = None,
           fields: Mapping[str, Any] | None = None, mesh_labels: Mapping[str, Any] | None = None,
           constants: Mapping[str, Any] | None = None, mesh: str | None = None,
           per: str | None = None, coordinates: Mapping[str, Any] | None = None,
           precision: Mapping[str, Any] | None = None, round_bits: Mapping[str, int] | None = None,
           title: str | None = None, license: str | None = None, references: str | None = None,
           source: str | None = None, portion_marking: str | None = None,
           generalisation_group: str | None = None, compression: bool = True) -> Study:
    """Creates a data file and returns it open to add runs: use it in a
    `with` block, or call `close()`. `writer` names the program writing
    it, and everything the file holds is declared here by name. The
    destination must not exist; a refused declaration removes only the new
    file, leaving any existing destination unchanged.

    - `parameters`: inputs that place a run, as
      `{"alpha": {"units": "degree", "role": "condition"}}`, or by their
      units alone, as `{"alpha": "degree"}`. Role "design" (the default),
      "condition" or "time"; optional "lower" and "upper", both or
      neither. float64 whatever the values given, or `"dtype": "int64"`
      for whole numbers such as a count or a seed. A time parameter names the group label that says
      which run each row belongs to, as `"run_group": "run"`.
    - `arrays`: inputs with a fixed number of values per run, as
      `{"wall_temperature": {"units": "K", "length": 200, "role": "condition"}}`.
      Role "design" (the default) or "condition"; optional "lower" and
      "upper", both or neither, which every value lies within;
      `"dtype": "int64"` for counts.
      A run gives its `length` values in order; many runs, runs x length.
    - `labels`: names rather than numbers, as
      `{"status": {"role": "status", "categories": ["converged", "failed"]}}`,
      or by their role alone, as `{"config": "group"}`. Role "categorical"
      (the default), "group", "status" or "split". Only the status
      "converged" marks a run as usable. A name not yet in "categories" is
      added to them. `bool` declares a false/true label.
    - `scalars`: one number per run, as `{"cl": "1"}` (its units), or a
      mapping with "units". One that describes another result, named in
      "of", adds a relation (spec section 6): "statistic" is "std", or
      "quantile" with "q" in (0, 1), with an optional "method", one line on
      how it was obtained; or "with_respect_to" names a parameter.
    - `fields`: one number per node or cell, as
      `{"p": {"units": "Pa", "at": "node"}}`, or `{"p": "Pa"}` at nodes;
      needs a mesh. "at" is "node" (the default) or "cell". A relation as
      for scalars, or a scalar's derivative with respect to node position:
      a node field per axis, with `"with_respect_to": "coordinates"` and
      "axis". A vector is a field per component, each naming the vector and
      its axis ("x", "y", "z"), as
      `{"u": {"units": "m s-1", "vector": "velocity", "axis": "x"}}`.
    - `constants`: one number for the whole study, as
      `{"area": (12.5, "m2")}`; an `int` is stored as int64, a NumPy
      float32 as float32, any other number as float64.
    - `mesh`, `per`: no mesh (a run table); "shared" (one mesh for every
      run) with per "fixed", "run" or `"group:<label>"`; or "changing" (a
      mesh per run) with per "run" or `"group:<label>"`. With a mesh,
      `coordinates={"units": "m", "axes": 2}`: "axes" 1, 2 or 3 (the
      default), and an optional "precision".
    - `mesh_labels`: zones or patches, as
      `{"surface": {"at": "node", "categories": ["field", "wall"]}}`; "at"
      is "node" or "cell" (the default). Without "categories", a code is
      its own name.
    - `generalisation_group`: the group label a fair test holds out whole.
    - `title`, `license`, `references`, `source`: describe the file.
    - `portion_marking`: a marking the author set, as free text; `evaluate`
      copies it into every answer, `extract` and `write_copy` keep it.
      Each of these five texts holds at most 65496 bytes of UTF-8
      (`title`, `license`, `source`) or 65488 (`references`,
      `portion_marking`), the most HDF5 keeps in a file's root (spec
      section 8); a longer one is refused.
    - `precision`, `round_bits`, `compression`: storage; the defaults suit
      most studies. `precision` maps a name to its type: "float64" or
      "int64" for a parameter or an array, "float32" or "float64" for a
      result, which is otherwise kept as given. `round_bits` maps a float
      result to the mantissa bits it keeps (spec section 11.3), as
      `{"p": 12}`. A result may give its own "precision" and "round_bits",
      and the coordinates their "precision". `compression=False` stores
      without gzip (by default level 1, with shuffle).

    A "model" and "output" on a result or the coordinates belong to a model
    file (`create_model`); a data file refuses them (E16).

    Units use the UDUNITS grammar: `1`, `degree`, `m s-1`, `W m-2`."""
    axes = _axes(coordinates)        # before the file exists: a refusal leaves none
    handle = ctypes.c_void_p()
    study = Study(handle, path, writing=True)
    study._mesh_kind = mesh or ""
    study._per = per or ""
    study._group = per[6:] if per and per.startswith("group:") else None
    study._axes = axes
    try:
        call("gamut_create", file_path(path), b(writer), b(mesh or ""), b(per), ctypes.byref(handle))
        precision = dict(precision or {})
        round_bits = dict(round_bits or {})
        if not compression:
            call("gamut_set_compression", handle, 0, 0)
        for key, value in (("title", title), ("license", license),
                           ("references", references), ("source", source),
                           ("portion_marking", portion_marking)):
            if value is not None:
                call("gamut_set_attribute", handle, b(key), b(value))
        for name, value in (labels or {}).items():
            spec = _label_spec(value)
            cats = _lib.texts(spec.get("categories", []))
            call("gamut_declare_label", handle, b(name), b(spec.get("role", "categorical")),
                 _lib.string_array(cats), len(cats))
            study._note_names(name, cats)
        for name, value in (parameters or {}).items():
            spec = _spec(value, "units")
            has = "lower" in spec or "upper" in spec
            call("gamut_declare_parameter", handle, b(name), b(spec.get("role", "design")),
                 b(spec.get("units")), _precision(precision.get(name, spec.get("dtype"))),
                 1 if has else 0, float(_lib.real(spec.get("lower", math.nan), f"{name}: lower")),
                 float(_lib.real(spec.get("upper", math.nan), f"{name}: upper")),
                 b(spec.get("run_group", "")))
        for name, value in (arrays or {}).items():
            _declare_array(handle, name, value, precision.get(name))
        if coordinates is not None:
            call("gamut_declare_coordinates", handle, b(coordinates.get("units")),
                 _precision(coordinates.get("precision")), int(coordinates.get("axes", 3)),
                 b(coordinates.get("model", "")), b(coordinates.get("output", "")))
        for name, value in (mesh_labels or {}).items():
            spec = dict(value)
            cats = _lib.texts(spec.get("categories", []))
            call("gamut_declare_mesh_label", handle, b(name), b(spec.get("at", "cell")),
                 _lib.string_array(cats), len(cats))
        for name, value in (scalars or {}).items():
            _declare_result(handle, name, _spec(value, "units"), "scalar", precision, round_bits)
        for name, value in (fields or {}).items():
            spec = _spec(value, "units")
            _declare_result(handle, name, spec, spec.get("at", "node"), precision, round_bits)
        if generalisation_group is not None:
            call("gamut_set_generalisation_group", handle, b(generalisation_group))
        for name, value in (constants or {}).items():
            _set_constant(handle, name, value)
    except BaseException:
        # A half-declared file is not wanted; the declaration error stands. An
        # interrupt is raised once the core has created the file.
        study._abandon(remove=True)
        raise
    return study


def open(path: str, mode: str = "r", threads: int = 1) -> Study:  # noqa: A001
    """Opens a file to read (mode "r") or to add runs in place (mode "a"),
    as a `Study`; use it in a `with` block, or call `close()`. `threads`
    decompresses large field reads in that many threads. A file with a
    nonempty `evaluated_from` takes rows only through `gamut.append` from
    another file naming the same model."""
    handle = ctypes.c_void_p()
    if mode == "r":
        try:
            call("gamut_open", file_path(path), ctypes.byref(handle))
            study = Study(handle, path, writing=False)
            if threads != 1:
                call("gamut_set_threads", handle, int(threads))
        except BaseException:                     # an interrupt too, raised once the core has opened it
            opened, handle.value = ctypes.c_void_p(handle.value), None   # a study made of it closes nothing
            _lib._lib.gamut_abandon(opened, 0)
            raise
        return study
    if mode == "a":
        reader = open(path, "r")
        kind, per = reader._mesh_kind, reader._per
        tables = {}
        try:
            if reader.kind == "data":
                tables = {name: reader.categories(name) for name in reader.names("labels")}
        finally:
            reader.close()
        study = Study(handle, path, writing=True)
        try:
            call("gamut_open_append", file_path(path), ctypes.byref(handle))
        except BaseException:
            # An interrupt is raised once the core has the file: its lock and
            # its copy would last as long as the process.
            study._abandon(remove=False)
            raise
        study._appender = os.getpid()
        study._mesh_kind, study._per = kind, per
        study._group = per[6:] if per.startswith("group:") else None
        for name, names in tables.items():
            study._note_names(name, names)
        return study
    raise GamutError("", f"mode is 'r' or 'a', not {mode!r}")
