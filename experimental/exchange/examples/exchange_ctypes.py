"""ctypes glue over the experimental gamut-draft/2 C interface
(../include/gamut/exchange.h), for the examples in this folder only.

It converts types and nothing more: every rule is the library's. Arrays
cross as they are, never converted or flattened: IDs as int64, numbers as
float64, native byte order, C-contiguous, plain numpy.ndarray (never a
subclass such as a masked array); points as sites x 2, a node
quantity as rows x sites, model weights as output sites x input sites.
Anything else is refused before a call. The library is loaded from the path
the caller gives, and handles are released explicitly, by release() or a
with block.
"""

from __future__ import annotations

import ctypes as C
import os
import sys

import numpy as np

if sys.version_info < (3, 11):
    raise ImportError("these examples need Python 3.11 or later")

NAME_SIZE = 256  # GAMUT_EXCHANGE_NAME_SIZE
TEXT_SIZE = 65536  # GAMUT_EXCHANGE_TEXT_SIZE
SUPPORTS, QUANTITIES = 1, 2  # GAMUT_EXCHANGE_SUPPORTS, _QUANTITIES

_H = C.c_void_p
_HP = C.POINTER(C.c_void_p)
_S = C.c_char_p
_BUF = C.POINTER(C.c_char)
_I64 = C.c_int64
_I64P = C.POINTER(C.c_int64)
_F64P = C.POINTER(C.c_double)
_INTP = C.POINTER(C.c_int)
_SZ = C.c_size_t
_SZP = C.POINTER(C.c_size_t)


class _Error(C.Structure):
    _fields_ = [("rule", C.c_char * 8), ("path", C.c_char * 512), ("message", C.c_char * 2048)]


_ERR = C.POINTER(_Error)

_SIGNATURES = {
    "gamut_exchange_format": (_S, []),
    "gamut_exchange_new": (C.c_int, [_HP, _ERR]),
    "gamut_exchange_release": (None, [_H]),
    "gamut_exchange_set_text": (C.c_int, [_H, _S, _S, _ERR]),
    "gamut_exchange_set_revision": (C.c_int, [_H, _I64, C.c_int, _I64, _ERR]),
    "gamut_exchange_set_rows": (C.c_int, [_H, _I64P, _I64, _ERR]),
    "gamut_exchange_add_support": (C.c_int, [_H, _S, _S, _I64P, _I64, _F64P, _I64, _ERR]),
    "gamut_exchange_add_quantity": (C.c_int, [_H, _S, _S, _S, _F64P, _I64, _ERR]),
    "gamut_exchange_create": (C.c_int, [_H, _S, _ERR]),
    "gamut_exchange_open": (C.c_int, [_S, _HP, _ERR]),
    "gamut_exchange_create_revision": (C.c_int, [_H, _H, _I64, _S, _I64P, _ERR]),
    "gamut_exchange_count": (C.c_int, [_H, C.c_int, _I64P, _ERR]),
    "gamut_exchange_find": (C.c_int, [_H, C.c_int, _S, _I64P, _ERR]),
    "gamut_exchange_get_text": (C.c_int, [_H, _S, _BUF, _SZ, _SZP, _INTP, _ERR]),
    "gamut_exchange_get_revision": (C.c_int, [_H, _INTP, _I64P, _INTP, _I64P, _ERR]),
    "gamut_exchange_rows": (C.c_int, [_H, _I64P, _I64, _I64P, _ERR]),
    "gamut_exchange_support": (C.c_int, [_H, _I64, _BUF, _SZ, _BUF, _SZ, _I64P, _ERR]),
    "gamut_exchange_support_sites": (C.c_int, [_H, _I64, _I64P, _I64, _F64P, _I64, _ERR]),
    "gamut_exchange_quantity": (
        C.c_int, [_H, _I64, _BUF, _SZ, _BUF, _SZ, _BUF, _SZ, _I64P, _ERR]),
    "gamut_exchange_quantity_values": (C.c_int, [_H, _I64, _F64P, _I64, _ERR]),
    "gamut_exchange_create_model": (
        C.c_int, [_H, _S, _S, _S, _I64, _I64, _I64, _F64P, _I64, _F64P, _I64, _S, _ERR]),
    "gamut_exchange_get_attribution": (
        C.c_int,
        [_H, _INTP, _BUF, _SZ, _BUF, _SZ, _I64P, _BUF, _SZ, _I64P, _BUF, _SZ, _BUF, _SZ, _ERR]),
}


def safe(text: str | bytes) -> str:
    """Text from a file, shown so that a terminal does not act on it:
    printable ASCII as is, backslash and every other byte as \\xNN."""
    data = text.encode("utf-8") if isinstance(text, str) else bytes(text)
    return "".join(chr(b) if 0x20 <= b < 0x7F and b != 0x5C else f"\\x{b:02X}" for b in data)


class ExchangeError(Exception):
    """A call the library refused: the draft's rule ("P2") when one applies,
    the path of what it refuses ("quantity/T_left"), and its message."""

    def __init__(self, call: str, err: _Error):
        self.call = call
        self.rule = err.rule.decode("ascii", "replace")
        self.path = err.path.decode("utf-8", "replace")
        self.message = err.message.decode("utf-8", "replace")
        where = (f" [{safe(err.rule)}]" if err.rule else "") + (
            f" at {safe(err.path)}" if err.path else "")
        super().__init__(f"{call}{where}: {safe(err.message)}")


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
    if isinstance(value, bool) or not isinstance(value, (int, np.integer)):
        raise TypeError(f"{what}: an integer is required, not {type(value).__name__}")
    if not -(2**63) <= int(value) < 2**63:
        raise ValueError(f"{what}: {int(value)} is outside int64")
    return int(value)


def _array(a: np.ndarray, dtype: type, ndim: int, what: str) -> np.ndarray:
    # Exactly ndarray: a subclass may carry meaning the raw buffer does not,
    # such as a masked array's mask, which would be dropped silently.
    if type(a) is not np.ndarray:
        raise TypeError(f"{what}: a plain numpy.ndarray is required, not "
                        f"{type(a).__module__}.{type(a).__name__} (the draft has no "
                        "masked or missing values)")
    if a.dtype != np.dtype(dtype):
        raise TypeError(f"{what}: dtype {a.dtype} given, native {np.dtype(dtype)} required "
                        "(nothing is converted)")
    if a.ndim != ndim:
        raise ValueError(f"{what}: {a.ndim} axes given, {ndim} required (nothing is reshaped)")
    if not (a.flags.c_contiguous and a.flags.aligned):
        raise ValueError(f"{what}: an aligned C-contiguous array is required")
    return a


def _i64p(a: np.ndarray):
    return a.ctypes.data_as(_I64P)


def _f64p(a: np.ndarray):
    return a.ctypes.data_as(_F64P)


class Library:
    """The built shared library (libgamut), loaded from an explicit path."""

    def __init__(self, path: str | os.PathLike[str]):
        full = os.path.abspath(os.fspath(path))
        if not os.path.isfile(full):
            raise FileNotFoundError(f"no library at {full}")
        self._dll = C.CDLL(full)
        for name, (restype, argtypes) in _SIGNATURES.items():
            fn = getattr(self._dll, name)
            fn.restype, fn.argtypes = restype, argtypes
        self.format = self._dll.gamut_exchange_format().decode("ascii")

    def call(self, name: str, *args) -> _Error:
        """Calls one function, adding the error argument; raises
        ExchangeError on failure. A success returns the error structure,
        whose message may hold a notice."""
        err = _Error()
        if getattr(self._dll, name)(*args, C.byref(err)) != 0:
            raise ExchangeError(name, err)
        return err

    def new_study(self) -> Study:
        h = _H()
        self.call("gamut_exchange_new", C.byref(h))
        return Study(self, h)

    def open_study(self, path: str | os.PathLike[str]) -> Study:
        h = _H()
        self.call("gamut_exchange_open", _path(path), C.byref(h))
        return Study(self, h)


class Study:
    """One in-memory study handle (gamut_exchange*)."""

    def __init__(self, lib: Library, handle: C.c_void_p):
        self._lib, self._h = lib, handle

    def __enter__(self) -> Study:
        return self

    def __exit__(self, *exc) -> None:
        self.release()

    def release(self) -> None:
        if self._h is not None:
            self._lib._dll.gamut_exchange_release(self._h)
            self._h = None

    @property
    def handle(self) -> C.c_void_p:
        if self._h is None:
            raise ValueError("this study has been released")
        return self._h

    def _call(self, name: str, *args) -> _Error:
        return self._lib.call(name, self.handle, *args)

    # Building

    def set_text(self, key: str, value: str | None) -> None:
        self._call("gamut_exchange_set_text", _text(key, "key"),
                   None if value is None else _text(value, key))

    def set_revision(self, revision: int, parent: int | None = None) -> None:
        self._call("gamut_exchange_set_revision", _int64(revision, "revision"),
                   0 if parent is None else 1, 0 if parent is None else _int64(parent, "parent"))

    def set_rows(self, ids: np.ndarray) -> None:
        _array(ids, np.int64, 1, "row IDs")
        self._call("gamut_exchange_set_rows", _i64p(ids), ids.size)

    def add_support(self, name: str, units: str, site_ids: np.ndarray,
                    points: np.ndarray) -> None:
        _array(site_ids, np.int64, 1, f"{name} site IDs")
        _array(points, np.float64, 2, f"{name} points")
        if points.shape != (site_ids.size, 2):
            raise ValueError(f"{name} points: shape {points.shape} given, "
                             f"({site_ids.size}, 2) required, (x, y) per site")
        self._call("gamut_exchange_add_support", _text(name, "name"), _text(units, "units"),
                   _i64p(site_ids), site_ids.size, _f64p(points), points.size)

    def add_quantity(self, name: str, units: str, values: np.ndarray,
                     support: str | None = None) -> None:
        """A scalar quantity (values [rows]) or, on a support, a node quantity
        (values [rows, sites], C order)."""
        if support is None:
            _array(values, np.float64, 1, name)
        else:
            _array(values, np.float64, 2, name)
            want = (self.row_count(), self._site_count(support))
            if values.shape != want:
                raise ValueError(f"{name}: shape {values.shape} given, {want} required "
                                 "(rows, sites of the support)")
        self._call("gamut_exchange_add_quantity", _text(name, "name"), _text(units, "units"),
                   None if support is None else _text(support, "support"),
                   _f64p(values), values.size)

    # Files

    def create(self, path: str | os.PathLike[str]) -> str:
        """Publishes this study at a new path. Returns the library's notice
        after publication ("" when it has none); a failure raises and
        publishes nothing."""
        err = self._call("gamut_exchange_create", _path(path))
        return err.message.decode("utf-8", "replace")

    def create_revision(self, batch: Study, revision: int,
                        path: str | os.PathLike[str]) -> tuple[int, str]:
        """Publishes revision `revision` of this study with batch's rows at a
        new path. Returns the rows added and the library's notice after
        publication ("" when it has none); a failure raises and publishes
        nothing."""
        appended = _I64(-1)
        err = self._call("gamut_exchange_create_revision", batch.handle,
                         _int64(revision, "revision"), _path(path), C.byref(appended))
        return appended.value, err.message.decode("utf-8", "replace")

    def create_model(self, input: str, output: str, model_id: str, revision: int,
                     weights: np.ndarray, bias: np.ndarray,
                     path: str | os.PathLike[str]) -> str:
        """Publishes a model taking this study's supports, the two
        quantities' units and its marking. weights is [output site, input
        site]. Returns the notice after publication, as create does."""
        _array(weights, np.float64, 2, "weights")
        _array(bias, np.float64, 1, "bias")
        n_outputs, n_inputs = weights.shape
        err = self._call("gamut_exchange_create_model", _text(input, "input"),
                         _text(output, "output"), _text(model_id, "model_id"),
                         _int64(revision, "revision"), n_outputs, n_inputs, _f64p(weights),
                         weights.size, _f64p(bias), bias.size, _path(path))
        return err.message.decode("utf-8", "replace")

    # Inspecting

    def text(self, key: str) -> str | None:
        buf = C.create_string_buffer(TEXT_SIZE)
        length, present = _SZ(), C.c_int()
        self._call("gamut_exchange_get_text", _text(key, "key"), buf, TEXT_SIZE,
                   C.byref(length), C.byref(present))
        return buf.raw[: length.value].decode("utf-8") if present.value else None

    def revision(self) -> tuple[int | None, int | None]:
        has, rev, has_parent, parent = C.c_int(), _I64(), C.c_int(), _I64()
        self._call("gamut_exchange_get_revision", C.byref(has), C.byref(rev),
                   C.byref(has_parent), C.byref(parent))
        return (rev.value if has.value else None, parent.value if has_parent.value else None)

    def row_count(self) -> int:
        n = _I64()
        self._call("gamut_exchange_rows", None, 0, C.byref(n))
        return n.value

    def rows(self) -> np.ndarray:
        ids = np.empty(self.row_count(), dtype=np.int64)
        n = _I64()
        self._call("gamut_exchange_rows", _i64p(ids), ids.size, C.byref(n))
        return ids

    def names(self, what: int) -> list[str]:
        """The names of the supports (SUPPORTS) or quantities (QUANTITIES)."""
        n = _I64()
        self._call("gamut_exchange_count", what, C.byref(n))
        fn = "gamut_exchange_support" if what == SUPPORTS else "gamut_exchange_quantity"
        out = []
        for i in range(n.value):
            name = C.create_string_buffer(NAME_SIZE)
            rest = [None, 0, None] if what == SUPPORTS else [None, 0, None, 0, None]
            self._call(fn, i, name, NAME_SIZE, *rest)
            out.append(name.value.decode("utf-8"))
        return out

    def _find(self, what: int, name: str) -> int:
        index = _I64()
        self._call("gamut_exchange_find", what, _text(name, "name"), C.byref(index))
        return index.value

    def _site_count(self, support: str) -> int:
        n = _I64()
        self._call("gamut_exchange_support", self._find(SUPPORTS, support), None, 0, None, 0,
                   C.byref(n))
        return n.value

    def support(self, name: str) -> tuple[str, np.ndarray, np.ndarray]:
        """(units, site IDs, points [sites, 2])."""
        i = self._find(SUPPORTS, name)
        units, n = C.create_string_buffer(NAME_SIZE), _I64()
        self._call("gamut_exchange_support", i, None, 0, units, NAME_SIZE, C.byref(n))
        ids = np.empty(n.value, dtype=np.int64)
        points = np.empty((n.value, 2), dtype=np.float64)
        self._call("gamut_exchange_support_sites", i, _i64p(ids), ids.size, _f64p(points),
                   points.size)
        return units.value.decode("utf-8"), ids, points

    def quantity(self, name: str) -> tuple[str, str | None, np.ndarray]:
        """(units, support or None, values [rows] or [rows, sites])."""
        i = self._find(QUANTITIES, name)
        units, support = C.create_string_buffer(NAME_SIZE), C.create_string_buffer(NAME_SIZE)
        n = _I64()
        self._call("gamut_exchange_quantity", i, None, 0, units, NAME_SIZE, support, NAME_SIZE,
                   C.byref(n))
        values = np.empty(n.value, dtype=np.float64)
        self._call("gamut_exchange_quantity_values", i, _f64p(values), values.size)
        on = support.value.decode("utf-8") or None
        if on is not None:
            values = values.reshape(self.row_count(), self._site_count(on))
        return units.value.decode("utf-8"), on, values

    def attribution(self) -> dict | None:
        """What a prediction declares made it, or None for any other study."""
        present = C.c_int()
        op, model, query, inp, out = (C.create_string_buffer(NAME_SIZE) for _ in range(5))
        model_rev, query_rev = _I64(), _I64()
        self._call("gamut_exchange_get_attribution", C.byref(present), op, NAME_SIZE, model,
                   NAME_SIZE, C.byref(model_rev), query, NAME_SIZE, C.byref(query_rev), inp,
                   NAME_SIZE, out, NAME_SIZE)
        if not present.value:
            return None
        return {"operator": op.value.decode("utf-8"),
                "model": (model.value.decode("utf-8"), model_rev.value),
                "query": (query.value.decode("utf-8"), query_rev.value),
                "input": inp.value.decode("utf-8"), "output": out.value.decode("utf-8")}
