"""Reading a study of either format by one set of calls: what `gamut.open`
returns."""

from __future__ import annotations

import ctypes
import functools
import os
import threading
from typing import Any, Callable

import numpy as np

from . import _lib
from ._lib import GamutError, b, call
from ._mesh import Mesh, _Data

# Why a value is missing, by the code the core gives; "" where it is there.
REASONS = np.array(["", "not observed", "failed", "withheld", "unspecified", "not applicable"])
_DTYPES = {_lib.GAMUT_FLOAT64: np.float64, _lib.GAMUT_FLOAT32: np.float32, _lib.GAMUT_INT64: np.int64}
_TEXT = 0
_OF_ALL, _OF_ROW, _OF_SHAPE, _REFERENCE = range(4)


class Info(dict):
    """What one name is: a dictionary whose entries also read as fields, so
    `d["units"]` and `d.units` are the same. The dictionary has what applies to the
    name; a field that does not apply is None."""

    def __init__(self, entries: dict[str, Any], older: dict[str, str] = {}) -> None:
        # What describe gave for gamut/1 before stays what it was as an entry.
        # An empty without_rows says every declared member has a row.
        given = {k: v for k, v in entries.items() if v is not None and (v != [] or k == "without_rows")}
        super().__init__({**given, **older})
        self._entries = entries

    def __getattr__(self, name: str) -> Any:
        if name.startswith("_"):
            raise AttributeError(name)
        if name in self._entries:
            return self._entries[name]
        try:
            return self[name]
        except KeyError:
            raise AttributeError(f"{self.get('name') or 'this'} has no {name}; it has {', '.join(self._entries or self)}") from None

    def __dir__(self) -> list[str]:
        return [*super().__dir__(), *self._entries]


# What people look for on a study that is read, and where it is.
_ADD_RUN = ('the study is open to read. Close it and use gamut.open(path, mode="a") to add runs, '
            'or use create_revision to join studies at a new path')
_NOT_HERE = {
    "add_run": _ADD_RUN,
    "add_runs": _ADD_RUN,
    "select": "it is for gamut/1; here compare values, as study.values(\"cl\", rows=study.values(\"alpha\") > 1)",
    "row_count": "it is n_rows here", "get_scalar": "it is values here", "get_parameter": "it is values here",
    "get_field": "it is values here", "get_label": "it is values here", "get_constant": "it is values here",
    "get_points": "it is mesh(row=...).points here", "get_cells": "it is on mesh(row=...) here",
}


def _elsewhere(study: Any, name: str, known: dict[str, str]) -> str:
    what = f"{type(study).__name__!r} object has no attribute {name!r}"
    return f"{what}: {known[name]}" if name in known else what


def _alone(method: Callable[..., Any]) -> Callable[..., Any]:
    """Threads take turns on one study."""
    @functools.wraps(method)
    def held(self: OpenStudy, *args: Any, **kw: Any) -> Any:
        with self._turn:
            return method(self, *args, **kw)
    return held


def _positions(given: Any, n: int, what: str) -> tuple[np.ndarray | None, bool]:
    """What a caller chose of `n` positions, as NumPy would choose them: None
    for all of them, or the positions; and whether it was a single one."""
    if given is None:
        return None, False
    single = isinstance(given, (int, np.integer)) and not isinstance(given, (bool, np.bool_)) or \
        isinstance(given, np.ndarray) and given.ndim == 0
    if isinstance(given, slice):
        start, stop, step = given.indices(n)
        if (start, step) == (0, 1) and stop >= n:
            return None, False
        return np.arange(start, stop, step, dtype=np.int64), False
    _lib.refuse_masked(given, what, required=True)
    asked = np.asarray(given)
    if asked.dtype == np.bool_:
        if asked.shape != (n,):
            raise GamutError("", f"{what}: {asked.size} true or false given for {n}")
        return np.flatnonzero(asked).astype(np.int64), False
    if asked.size and asked.dtype.kind not in "iu" or asked.ndim > 1:
        raise GamutError("", f"{what}: a position, a list of them, a slice, or one true or false for each; got {given!r}")
    if asked.dtype.kind == "u" and asked.size and int(asked.max()) >= 2**63:
        raise GamutError("", f"{what}: no position {asked.max()}; there are {n}")
    at = asked.astype(np.int64).reshape(-1)
    return np.where((at < 0) & (at >= -n), at + n, at), single   # the core names one that is outside


class OpenStudy:
    """A study open to read, of either format, from `gamut.open`. Use it in a
    `with` block, or call `close()`.

        print(study)                       # what it holds
        study.values("pressure")           # one quantity, every row
        study.values("pressure", rows=1)   # of the second row
        study.mesh(row=1)                  # its mesh, with the values on it

    `rows`, `nodes` and `cells` are positions from 0, chosen as NumPy does: one, a
    list, a slice, or true or false for each. `row_ids` are the numbers the
    producer gave the rows. A gamut/1 study is a `gamut.Study`, which has these
    calls and more; models, predictions, revisions and links between the meshes of a
    gamut/2 file are read with `gamut.exchange`.

    `gamut.OpenStudy(study)` gives these calls to a study of `gamut.exchange`, such as the
    inputs of a request. Closing it leaves that study open."""

    _exchange: Any = None                         # the gamut/2 study
    path: str

    def __init__(self, study: Any, path: Any = "", *, _owned: bool = False) -> None:
        if isinstance(study, (str, os.PathLike)):
            raise TypeError("OpenStudy takes a study of gamut.exchange that is open; gamut.open opens a file")
        if isinstance(study, OpenStudy):
            raise TypeError("this study has the calls of OpenStudy already")
        study.handle                              # a study of gamut.exchange that is open
        self._exchange, self.path, self._owned = study, os.fspath(path), _owned
        self._turn = threading.RLock()
        self._core: ctypes.c_void_p | None = None

    # --- life cycle ----------------------------------------------------------

    def _view(self) -> ctypes.c_void_p:
        """The core's handle for these calls."""
        if self._exchange is None:
            raise GamutError("", f"{self.path} is closed")
        handle = self._exchange.handle            # refused once that study is released
        core = self._core
        if core is None or not core.value:
            core = self._core = ctypes.c_void_p()     # held before it is filled, for a signal handler that closes the study
            call("gamut_study_of", None, handle, b(self.path), ctypes.byref(core))
            if self._core is not core:
                _lib._lib.gamut_study_close(ctypes.c_void_p(core.value))
                raise GamutError("", f"{self.path} is closed")
        return core

    def _forget(self) -> None:
        core, self._core = self._core, None
        if core is not None:
            h = ctypes.c_void_p(core.value)
            core.value = None                     # also where a call that a signal handler interrupted holds it
            _lib._lib.gamut_study_close(h)

    @_alone
    def close(self) -> None:
        """Closes the file. What was read stays."""
        self._forget()
        study, self._exchange = self._exchange, None
        if study is not None and self._owned:
            study.release()

    def __enter__(self) -> OpenStudy:
        return self

    def __exit__(self, *exc: Any) -> None:
        self.close()

    def __del__(self) -> None:
        if getattr(self, "_exchange", None) is not None:
            self.close()

    def __copy__(self) -> Any:
        raise TypeError("a study cannot be copied; open the file again")

    def __deepcopy__(self, memo: Any) -> Any:
        return self.__copy__()

    def __reduce__(self) -> Any:
        raise TypeError("a study cannot be pickled; open the file where it is needed")

    def __getattr__(self, name: str) -> Any:
        """Says where a call is that people look for here."""
        says = _elsewhere(self, name, _NOT_HERE)
        if not name.startswith("_") and self._holds(name):
            says += f"; its values are values({name!r})"
        raise AttributeError(says, name=name, obj=self)

    def _holds(self, name: str) -> bool:
        try:
            return any(name in self.names(kind) for kind in ("inputs", "results", "other", "labels", "constants", "vectors"))
        except (GamutError, AttributeError):      # closed, or not open yet
            return False

    def __getitem__(self, name: Any) -> Any:
        raise TypeError(f"{type(self).__name__!r} object is not subscriptable; the values of a name are values({name!r})"
                        if isinstance(name, str) else f"{type(self).__name__!r} object is not subscriptable")

    def __repr__(self) -> str:
        if self._exchange is None:
            return f"<gamut.OpenStudy {self.path!r}, closed>"
        return f"<gamut.OpenStudy {self.path!r} ({self.format}, {self.n_rows} rows)>"

    def __str__(self) -> str:
        """What the study holds, in a few lines."""
        return repr(self) if self._exchange is None else self._summary()

    @_alone
    def _summary(self) -> str:
        return "\n".join(_lib.strings_out("gamut_study_summary", self._view()))

    # --- what it holds ---------------------------------------------------------

    @property
    def format(self) -> str:
        """"gamut/1" or "gamut/2"."""
        return _lib._lib.gamut_study_format(self._view()).decode()

    @property
    @_alone
    def n_rows(self) -> int:
        """The number of rows: runs, or saved steps of transient runs."""
        n = ctypes.c_int64()
        call("gamut_study_row_ids", self._view(), None, 0, ctypes.byref(n))
        return n.value

    @property
    @_alone
    def row_ids(self) -> np.ndarray:
        """The producer's number for each row."""
        ids = np.empty(self.n_rows, dtype=np.int64)
        call("gamut_study_row_ids", self._view(), _pointer(ids), ids.size, None)
        return ids

    @_alone
    def names(self, kind: str) -> list[str]:
        """The names of one kind: "inputs", "results", "other" (quantities
        whose producer said neither), "labels" (including input labels), "constants", "meshes",
        "mesh_labels", "axes", "vectors" (quantities that are the components of one),
        "correspondences" or "frames".
        In a gamut/2 model or prediction, the operations identify inputs
        even when a field has no role or a label is categorical.
        The inputs of a gamut/1 model come in the order in which it reads them, and
        of a file with several models in that of the first."""
        return _lib.strings_out("gamut_study_names", self._view(), b(kind))

    @_alone
    def describe(self, name: str | None = None) -> Info:
        """What one name is, or without a name the file itself, by fields.

        For a revision, `ancestor_row_counts` gives the number of leading rows
        inherited from each version in `ancestor_version_ids`.

        A quantity or label has `units`; `at`, "row", "node" or "cell", None for a
        constant; `mesh`; `role`, of an input or label or "result"; `dtype`;
        `bounds`; `axes`; `categories`; `relation`, what it is the standard
        deviation, quantile or derivative of; `vector` and `component`; `frame`, whose direction
        the component is; `reference_values`, the names of what it was made with; `run_group`;
        `long_name` and `description`. For a gamut/2 group, `without_rows` lists the
        categories that no row uses, in dictionary order. A vector has `components`, and `directions`, those of its
        columns. A mesh has
        `units`, `dimensions`, `varies` (None where it is the same in every row,
        "points" or "mesh"), `n_shapes`, `n_points` and `n_cells`, and
        `positions`, the vector whose components are its points, if any, and `frame` and
        `coordinates`, which of the coordinates of that frame they are. A frame has `parent`,
        `origin`, `axes` and `cylindrical_axis`: the names of the vectors that hold its origin and its axes, or
        "same" for that of the parent. A field
        that does not apply is None, and is no entry of the dictionary."""
        return Info(self._facts(name))

    def _facts(self, name: str | None) -> dict[str, Any]:
        return _entries(_tree("gamut_study_describe", self._view(), b(name or "")))

    @property
    @_alone
    def notes(self) -> dict[str, Any]:
        """The free public notes of the file."""
        return _tree("gamut_study_notes", self._view())

    # --- a later version -----------------------------------------------------------

    def _coupled(self) -> Any:
        if self._exchange is None:
            raise GamutError("", f"{self.path} is closed")
        return self._exchange

    def _for_join(self, options: dict[str, Any]) -> Any:
        # A closed or older study can fail before the exchange call.
        lines = options.get("remarks")
        if type(lines) is list:
            lines.clear()
        return self._coupled()

    @_alone
    def create_revision(self, batch: Any, revision: int, path: Any, **options: Any) -> tuple[int, str]:
        """Writes a new file with these rows and those of `batch`, another study of
        gamut/2, as revision `revision` of this study. Returns how many rows were
        added and a cleanup notice (empty unless cleanup failed). To see the
        comparisons pass a list as `remarks`. Use `strict=True` to refuse unresolved
        comparisons before writing. Where `batch` has another title, license,
        references or source than this study, give the one that holds for the new file, such as
        source="solver A for runs 1 to 40, solver B for 41 to 60". `notes` adds notes to those
        of this study, or gives one of them another text. `compression` is the gzip level,
        0 to 9 and 4 unless given."""
        return self._for_join(options).create_revision(batch, revision, path, **options)

    @_alone
    def add_results(self, results: Any, revision: int, path: Any, **options: Any) -> Any:
        """Writes a new file with this study and the results that another study of
        gamut/2 holds for some of its rows: quantities this one lacks, and values it is
        missing. `gamut.exchange.Study.add_results` lists the options and what is
        returned."""
        return self._for_join(options).add_results(results, revision, path, **options)

    # --- values ------------------------------------------------------------------

    def _chosen_rows(self, rows: Any, row_ids: Any) -> tuple[np.ndarray | None, bool]:
        if row_ids is None:
            return _positions(rows, self.n_rows, "rows")
        if rows is not None:
            raise GamutError("", "give rows, which are positions, or row_ids, not both")
        ids = _lib.int64_exactly(row_ids, "row_ids")
        flat = np.array(ids).reshape(-1)
        out = np.empty(flat.size, dtype=np.int64)
        call("gamut_study_find_rows", self._view(), _pointer(flat), flat.size, _pointer(out))
        return out, ids.ndim == 0

    def _asked(self, name: str, rows: Any, row_ids: Any, nodes: Any, cells: Any) -> tuple[list[Any], list[int], Any]:
        """The arguments that name a part of `name` for the core, the
        dimensions to drop, and the arrays that the arguments point into."""
        if nodes is not None and cells is not None:
            raise GamutError("", f"{name}: give nodes or cells, not both")
        at, one_row = self._chosen_rows(rows, row_ids)
        where = "cell" if cells is not None else "node" if nodes is not None else None
        sites, one_site = None, False
        site_axis = 0 if name in self.names("mesh_labels") else 1       # which has no rows
        if where is not None:
            args = [self._view(), b(name), _pointer(at), 0 if at is None else at.size, b(where), None, 0]
            # The choice is made among those of the field, once it is known to be there.
            empty = np.empty(0, dtype=np.int64)
            _shape([*args[:5], _pointer(empty), 0])
            _, whole = _shape(args)
            sites, one_site = _positions(nodes if where == "node" else cells, whole[site_axis], where + "s")
        args = [self._view(), b(name), _pointer(at), 0 if at is None else at.size, b(where), _pointer(sites),
                0 if sites is None else sites.size]
        return args, [0] * (one_row and site_axis) + [site_axis] * one_site, (at, sites)

    @_alone
    def values(self, name: str, *, rows: Any = None, row_ids: Any = None, nodes: Any = None,
               cells: Any = None) -> Any:
        """The values of a quantity, label, axis or mesh label, as stored.

        One value per row, or per row and node or cell of its mesh; then its own
        axes; and for a vector one column per direction. A single row has no
        dimension for the rows, and so for a single node or cell. A label gives its
        categories as text. A missing value is NaN, and `reasons` says why.

        `rows` are positions from 0 and `row_ids` the producer's numbers; `nodes` or
        `cells` choose a part of a field. Where each row has a mesh of its own, read
        one row at a time."""
        args, drop, keep = self._asked(name, rows, row_ids, nodes, cells)
        dtype, shape = _shape(args)
        if dtype == _TEXT:
            texts = _lib.strings_out("gamut_study_texts", *args)
            return _dropped(np.array(texts, dtype=str).reshape(shape), drop, shape)
        out = np.empty(shape, dtype=_DTYPES[dtype])
        call("gamut_study_values", *args, dtype, _pointer(out), None, out.size)
        del keep
        return _dropped(out, drop, shape)

    @_alone
    def reasons(self, name: str, *, rows: Any = None, row_ids: Any = None, nodes: Any = None,
                cells: Any = None) -> Any:
        """Why values are missing, in words and in the shape `values` gives: ""
        where one is there, or "not observed", "failed", "withheld", "unspecified"
        or "not applicable". gamut/1 stores no reason, so there it is "unspecified".
        For a changing mesh, give its name for one reason per row. For positions
        stored as fields, give the vector name from `describe(mesh).positions`
        for one reason per coordinate."""
        args, drop, keep = self._asked(name, rows, row_ids, nodes, cells)
        _, shape = _shape(args)
        codes = np.empty(shape, dtype=np.uint8)
        call("gamut_study_values", *args, 0, None, _pointer(codes), codes.size)
        del keep
        return _dropped(REASONS[codes], drop, shape)

    # --- meshes --------------------------------------------------------------------

    @_alone
    def mesh(self, name: str | None = None, *, row: int | None = None, row_id: int | None = None,
             shape_id: int | None = None, reference: bool = False) -> Mesh:
        """The mesh of one row, with the values on it in `point_data` and
        `cell_data`. The name can be left out where the study has one mesh.

        `row` is a position from 0 and `row_id` the producer's number. A mesh that
        is the same in every row needs neither, and then has no data.
        `shape_id` gives a stored shape alone. `reference` gives the shape that a
        mesh with predicted or measured points is compared with.

        The points and cells are read now, and each array of data when it is first
        asked for, so ask before the study is closed."""
        if name is not None and not isinstance(name, str):
            raise TypeError(f"mesh takes the name of a mesh; that of a row is mesh(row={name!r})")
        chosen = [x is not None for x in (row, row_id, shape_id)] + [bool(reference)]
        if sum(chosen) > 1:
            raise GamutError("", "say which mesh by one of row, row_id, shape_id and reference")
        which, at = _OF_ALL, 0
        if row is not None or row_id is not None:
            positions, single = self._chosen_rows(row, row_id)
            if not single or positions is None:
                raise GamutError("", "a mesh is that of one row; give one position or one ID")
            which, at = _OF_ROW, int(positions[0])
        elif shape_id is not None:
            which, at = _OF_SHAPE, _lib.int64_value(shape_id, "shape_id")
        elif reference:
            which = _REFERENCE
        n, cells, corners, shape = (ctypes.c_int64() for _ in range(4))
        dimensions, has_shape = ctypes.c_int(), ctypes.c_int()
        core = self._view()
        call("gamut_study_mesh_size", core, b(name), which, at, ctypes.byref(n), ctypes.byref(dimensions),
             ctypes.byref(cells), ctypes.byref(corners), ctypes.byref(has_shape), ctypes.byref(shape))
        points = np.empty((n.value, dimensions.value))
        ids, cell_ids = np.empty(n.value, np.int64), np.empty(cells.value, np.int64)
        types, offsets = np.empty(cells.value, np.uint8), np.empty(cells.value + 1, np.int64)
        connectivity = np.empty(corners.value, np.int64)
        call("gamut_study_mesh", core, b(name), which, at, n.value, dimensions.value, cells.value, corners.value,
             *map(_pointer, (points, ids, types, offsets, connectivity, cell_ids)))
        out = Mesh(points, (types, offsets, connectivity), point_ids=ids, cell_ids=cell_ids)
        out.name = name or self.names("meshes")[0]
        facts = self._facts(out.name)
        out.units, out.frame, out.coordinates = facts["units"], facts["frame"], facts["coordinates"]
        if out.frame and out.coordinates and "r" in out.coordinates:
            out.cylindrical_axis = self._facts(out.frame)["cylindrical_axis"]
        out.shape_id = shape.value if has_shape.value else None
        if which == _OF_ROW:
            on = {where: _lib.strings_out("gamut_study_mesh_data", core, b(out.name), b(where))
                  for where in ("node", "cell")}

            def read(field: str) -> np.ndarray:
                try:
                    return self.values(field, rows=at)
                except GamutError as e:
                    if "is closed" in e.message:
                        raise GamutError("", f"{field} is read from {self.path} when it is first asked for, and the "
                                             "study is closed; ask for it before") from None
                    raise
            out.point_data = _Data(mesh=out, what="point", names=on["node"], read=read)
            out.cell_data = _Data(mesh=out, what="cell", names=on["cell"], read=read)
            described = {field: self._facts(field) for names in on.values() for field in names}
            out._units = {field: d["units"] for field, d in described.items() if d["units"]}
            for field, d in described.items():
                if d.get("directions") and d["frame"]:
                    # A vector reports only relations common to all its components.
                    related = d["relation"] is not None or any(self._facts(c)["relation"] is not None for c in d["components"])
                    out._along[field] = (d["frame"], d["directions"], d["components"], related)
            out._from = {field: (d.get("frame"), d.get("directions") or [d["component"]]) for field, d in described.items()
                         if d.get("directions") or d.get("component")}
        return out


# --- calls of the core -----------------------------------------------------------------


def _pointer(a: np.ndarray | None) -> Any:
    return None if a is None else a.ctypes.data_as(ctypes.c_void_p)


def _shape(args: list[Any]) -> tuple[int, tuple[int, ...]]:
    dtype, rank = ctypes.c_int(), ctypes.c_int()
    shape = (ctypes.c_int64 * 16)()
    call("gamut_study_shape", *args, ctypes.byref(dtype), ctypes.byref(rank), shape, len(shape))
    return dtype.value, tuple(shape[: rank.value])


def _dropped(out: np.ndarray, drop: list[int], shape: tuple[int, ...]) -> Any:
    """Without the dimensions of a single row, node or cell; one value alone is
    itself."""
    for axis in sorted(drop, reverse=True):
        out = out[(slice(None),) * axis + (0,)]
    return out[()] if isinstance(out, np.ndarray) and out.ndim == 0 else out


def _tree(name: str, *args: Any) -> dict[str, Any]:
    from ._models import _from_tree
    handle = ctypes.c_void_p()
    call(name, *args, ctypes.byref(handle))
    try:
        return _from_tree(handle)
    finally:
        _lib._lib.gamut_tree_free(handle)


def _entries(d: dict[str, Any]) -> dict[str, Any]:
    """The entries as plain Python: numbers of an array as a tuple."""
    out = {key: tuple(v.tolist()) if isinstance(v, np.ndarray) else v for key, v in d.items()}
    if out.get("relation") is not None:
        out["relation"] = Info(out["relation"])
    return out
