"""A short way to a first gamut/2 study: declare, add runs, write."""

from __future__ import annotations

import os
from collections.abc import Mapping
from typing import Any

import numpy as np

from . import _lib
from ._lib import GamutError
from ._exchange import PRESENT, REASON_NAMES, Library, Study, _int64

_GIVE_REASON = ("For a result that this run does not have, give the reason, such as \"failed\". For a field "
                "that misses some values only, build the study with new_study")
_REASONS = {name: code for code, name in REASON_NAMES.items() if code != PRESENT}


def _parts(what: str, given: Any, required: tuple[str, ...], optional: tuple[str, ...]) -> dict[str, Any]:
    """The declaration of `what`: its units alone or a mapping, with no key unknown."""
    if isinstance(given, str):
        given = {"units": given}
    if not isinstance(given, Mapping):
        raise TypeError(f"{what}: give its units, or a mapping with \"units\"")
    for key in given:
        if key not in required + optional:
            raise ValueError(f"{what}: {key!r} is none of {', '.join(required + optional)}")
    for key in required:
        if key not in given:
            raise ValueError(f"{what}: \"{key}\" is missing")
    return dict(given)


def _numbers(what: str, value: Any) -> np.ndarray:
    """A copy of `value` as float32 if it is that, or as float64 without loss.
    Anything but numbers, lists and arrays of one type is refused: a table, for
    one, would give its column names where its values are wanted."""
    if isinstance(value, (list, tuple)):
        # Each on its own: in one array a boolean or a large whole number beside a
        # fraction would become another number before it could be seen.
        for part in value:
            if not isinstance(part, float):
                _numbers(what, part)
    elif not isinstance(value, (int, float)) and not (hasattr(value, "dtype") and hasattr(value, "__array__")):
        raise TypeError(f"{what}: numbers are needed, as a number, a list or a NumPy array, not "
                        f"{type(value).__name__}")
    try:
        _lib.refuse_masked(value, what)
    except GamutError:
        raise ValueError(f"{what} holds masked values. {_GIVE_REASON}") from None
    a = np.asarray(value)
    if a.dtype.kind not in "fiu":
        raise TypeError(f"{what}: numbers are needed, not {a.dtype}")
    if a.dtype.kind == "f" and a.dtype.itemsize > 8:
        raise TypeError(f"{what}: {a.dtype} does not fit float64; convert it first")
    if a.dtype.kind in "iu" and a.size and (a.max() > 2**53 or a.min() < -2**53):
        raise ValueError(f"{what}: a whole number beyond 2**53 may not fit float64. "
                         "Study.add_typed_quantity stores int64")
    return np.array(a, dtype=np.float32 if a.dtype.kind == "f" and a.dtype.itemsize <= 4 else np.float64)


def _whole(what: str, value: Any) -> np.ndarray:
    """A copy of `value`, one list of whole numbers, as int64."""
    _numbers(what, value)
    a = np.array(_lib.int64_exactly(value, what))
    if a.ndim != 1:
        raise ValueError(f"{what}: one list of whole numbers is needed, not an array of shape {a.shape}")
    return a


class Runs:
    """Runs collected in memory and written as one gamut/2 study
    (`exchange.new_runs`)."""

    def __init__(self, library: Library, inputs: Mapping[str, Any], results: Mapping[str, Any],
                 supports: Mapping[str, Any], first_row: int = 0):
        self._library = library
        self._first = _int64(first_row, "first_row")
        self._inputs = {n: _parts(f"input {n}", d, ("units",), ("role", "lower", "upper", "dtype"))
                        for n, d in inputs.items()}
        self._results = {n: _parts(f"result {n}", d, ("units",), ("support", "at", "dtype"))
                         for n, d in results.items()}
        self._supports = {}
        for name, d in supports.items():
            d = _parts(f"support {name}", d, ("units", "points"), ("cells",))
            points = np.array(_numbers(f"support {name} points", d["points"]), dtype=np.float64)
            if points.ndim != 2:
                raise ValueError(f"support {name}: points are sites x dimensions, not of shape {points.shape}")
            cells = None
            if d.get("cells") is not None:
                if not isinstance(d["cells"], (list, tuple)) or len(d["cells"]) != 3:
                    raise ValueError(f"support {name}: cells are three arrays, (types, offsets, connectivity)")
                cells = [_whole(f"support {name} cell {k}", part)
                         for k, part in zip(("types", "offsets", "connectivity"), d["cells"])]
                if cells[0].size and not 0 <= cells[0].min() <= cells[0].max() <= 255:
                    raise ValueError(f"support {name}: a cell type is a VTK type from 0 to 255")
            self._supports[name] = (d["units"], points, cells)
        for name, d in self._inputs.items():
            if not isinstance(d.setdefault("role", "design"), str):
                raise TypeError(f"input {name}: the role is \"design\", \"condition\" or \"time\", not {d['role']!r}")
            if ("lower" in d) != ("upper" in d):
                raise ValueError(f"input {name}: give both \"lower\" and \"upper\", or neither")
            for end in ("lower", "upper"):
                if end in d:
                    a = _numbers(f"input {name} {end}", d[end])
                    if a.shape != ():
                        raise ValueError(f"input {name}: \"{end}\" is one number")
                    d[end] = float(a)
        for name, d in (*self._inputs.items(), *self._results.items()):
            if "dtype" in d:
                if d["dtype"] not in ("float32", "float64", np.float32, np.float64):
                    raise ValueError(f"{name}: \"dtype\" is \"float32\" or \"float64\". "
                                     "Study.add_typed_quantity stores int64")
                d["dtype"] = np.dtype(d["dtype"])
        for name in self._inputs.keys() & self._results.keys():
            raise ValueError(f"{name} is both an input and a result")
        self._shapes = {name: () for name in self._inputs}
        for name, d in self._results.items():
            support, at = d.get("support"), d.get("at", "site")
            if support is None:
                if "at" in d:
                    raise ValueError(f"result {name}: \"at\" needs a \"support\"")
                self._shapes[name] = ()
                continue
            if support not in self._supports:
                raise ValueError(f"result {name}: {support!r} is none of the supports")
            if at not in ("site", "cell"):
                raise ValueError(f"result {name}: \"at\" is \"site\" or \"cell\", not {at!r}")
            _, points, cells = self._supports[support]
            if at == "cell" and cells is None:
                raise ValueError(f"result {name}: {support} has no cells")
            self._shapes[name] = (len(points) if at == "site" else cells[0].size,)
        self._rows: list[dict[str, np.ndarray | int]] = []
        self.study().release()    # the core decides the declarations now, before any run

    def add_run(self, values: Mapping[str, Any]) -> int:
        """Adds one run and returns its row ID. `values` gives
        every input and every result by name, in its units: a number, or for a
        result on a support one number per site or cell in order. The arrays
        are copied. For a result that a run does not have, give the reason
        instead: "not observed", "failed", "withheld" or "unspecified"."""
        for name in values:
            if name not in self._shapes:
                raise ValueError(f"{name} is not declared as an input or a result")
        row: dict[str, np.ndarray | int] = {}
        for name, shape in self._shapes.items():
            if name not in values:
                raise ValueError(f"{name} is missing. " + (
                    "Every run has its inputs" if name in self._inputs else
                    "For a result that this run does not have, give the reason, such as \"failed\""))
            value = values[name]
            if isinstance(value, str):
                if name in self._inputs:
                    raise ValueError(f"{name} is an input, which is never missing; {value!r} is no number")
                if value not in _REASONS:
                    raise ValueError(f"{name}: a missing result has one of the reasons "
                                     f"{', '.join(_REASONS)}, not {value!r}")
                if shape == (0,):
                    raise ValueError(f"{name} has no {self._results[name].get('at', 'site')} on "
                                     f"{self._results[name]['support']}, so no reason can be stored")
                row[name] = _REASONS[value]
                continue
            a = _numbers(name, value)
            if a.shape != shape:
                support = self._results.get(name, {}).get("support")
                raise ValueError(f"{name}: " + (
                    f"one number is needed, not an array of shape {a.shape}" if not shape else
                    f"{shape[0]} numbers are needed, one per {self._results[name].get('at', 'site')} of "
                    f"{support}, not an array of shape {a.shape}"))
            if not np.isfinite(a).all():
                raise ValueError(f"{name} holds NaN or infinity. {_GIVE_REASON}")
            dtype = (self._inputs.get(name) or self._results[name]).get("dtype", a.dtype)
            with np.errstate(over="ignore"):
                row[name] = a.astype(dtype)
            if not np.isfinite(row[name]).all():
                raise ValueError(f"{name} holds a number too large for float32")
        self._rows.append(row)
        return self._first + len(self._rows) - 1

    def study(self) -> Study:
        """The runs so far as a study that can still be built: add to it what
        `new_runs` does not cover, such as notes, constants, axes or a
        correspondence, then write it with its own `create`."""
        s = self._library.new_study()
        try:
            s.set_rows(self._first + np.arange(len(self._rows), dtype=np.int64))
            for name, (units, points, cells) in self._supports.items():
                s.add_support(name, units, np.arange(len(points), dtype=np.int64), points)
                if cells is not None:
                    types, offsets, connectivity = cells
                    s.set_cells(name, np.arange(types.size, dtype=np.int64), types.astype(np.uint8),
                                offsets, connectivity)
            for name, shape in self._shapes.items():
                given = [row[name] for row in self._rows]
                arrays = [a for a in given if not isinstance(a, int)]
                d = self._inputs.get(name) or self._results[name]
                dtype = d.get("dtype") or (np.result_type(*arrays) if arrays else np.float64)
                values = np.full((len(given), *shape), np.nan, dtype)
                reasons = np.zeros(values.shape, np.uint8)
                for k, a in enumerate(given):
                    if isinstance(a, int):
                        reasons[k] = a
                    else:
                        values[k] = a
                missing = reasons if reasons.any() else None
                if d.get("at") == "cell":
                    s.add_cell_quantity(name, d["units"], values, d["support"], reasons=missing)
                else:
                    s.add_typed_quantity(name, d["units"], values, support=d.get("support"), reasons=missing)
                if name in self._inputs:
                    s.declare_input(name, d["role"], (d["lower"], d["upper"]) if "lower" in d else None)
                else:
                    s.declare_result(name)
        except BaseException:
            s.release()
            raise
        return s

    def create(self, path: str | os.PathLike[str], **options: Any) -> str:
        """Writes every run so far to a new file, with the options of
        `Study.create`, and returns its notice. Nothing is on the disk before
        this call."""
        with self.study() as s:
            return s.create(path, **options)
