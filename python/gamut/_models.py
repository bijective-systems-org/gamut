"""Model files and the plug-in interface (spec section 7): model numbers as
plain dictionaries, model types registered by the application that
evaluates them, and evaluation driven from Python with the core checking
the file and writing the result."""

from __future__ import annotations

import ctypes
import math
import os
import tempfile
import warnings
from typing import Any, Mapping, Sequence

import numpy as np

from . import _lib
from ._lib import GamutError, b, call, file_path
from ._study import (Study, _axes, _columns, _declare_array, _declare_result, _declared, _label_spec, _precision,
                     _set_constant, _spec, open_one as _open)

# --- dictionaries <-> core trees --------------------------------------------


def _to_tree(numbers: Mapping[str, Any]) -> ctypes.c_void_p:
    handle = ctypes.c_void_p()
    call("gamut_tree_new", ctypes.byref(handle))
    try:
        _fill(handle, "", numbers)
    except BaseException:
        _lib._lib.gamut_tree_free(handle)
        raise
    return handle


def _fill(h: ctypes.c_void_p, prefix: str, d: Mapping[str, Any]) -> None:
    for key, value in d.items():
        if not isinstance(key, str):
            raise GamutError("E18", f"model-data keys are strings, not {key!r}")
        if "/" in key:                            # the core would read a path into dictionaries
            raise GamutError("E8", f"model-data key {key!r} holds a '/'; nest a dictionary instead")
        path = f"{prefix}/{key}" if prefix else key
        if value is None:
            call("gamut_tree_set_null", h, b(path))
        elif isinstance(value, (bool, np.bool_)):
            call("gamut_tree_set_bool", h, b(path), 1 if value else 0)
        elif isinstance(value, (int, np.integer)):
            call("gamut_tree_set_int", h, b(path), _lib.int64_value(value, path))
        elif isinstance(value, (float, np.floating)):
            call("gamut_tree_set_float", h, b(path), float(value))
        elif isinstance(value, str):
            call("gamut_tree_set_string", h, b(path), b(value))
        elif isinstance(value, Mapping):
            call("gamut_tree_set_dict", h, b(path))
            _fill(h, path, value)
        elif isinstance(value, (list, tuple)) and value and all(isinstance(x, str) for x in value):
            call("gamut_tree_set_strings", h, b(path), _lib.string_array(list(value)), len(value))
        else:
            _lib.refuse_masked(value, path)
            try:
                arr = np.asarray(value)
            except ValueError as e:   # a ragged list, say
                raise GamutError("E18", f"{path}: not an array of model data ({e})") from None
            if arr.dtype.kind in "iuf":           # in this machine's byte order
                arr = arr.astype(arr.dtype.newbyteorder("="), copy=False)
                if isinstance(value, (list, tuple)):
                    _refuse_mixed(value, arr.dtype, path)
            if arr.dtype.kind in "UST":
                # A list of strings was stored above: text here is mixed with
                # other values, or has more than one axis (spec section 12).
                if isinstance(value, (list, tuple)) or arr.ndim != 1:
                    raise GamutError("E18", f"{path}: text is stored as one list of strings, "
                                             "with no other values in it")
                items = _lib.label_names(arr, path)
                call("gamut_tree_set_strings", h, b(path), _lib.string_array(items), len(items))
                continue
            if arr.dtype == object:
                raise GamutError("E18", f"{path}: {type(value).__name__} is not model data; save "
                                         "returns numbers, text, booleans, arrays and dictionaries")
            if arr.ndim == 0:
                raise GamutError("E18", f"{path}: a zero-dimensional array is stored as the "
                                         "number it holds")
            if arr.dtype == np.bool_:
                arr, code = arr.astype(np.int8), _lib.GAMUT_INT8
            elif arr.dtype == np.int32:
                code = _lib.GAMUT_INT32
            elif arr.dtype.kind in "iu":
                arr, code = _lib.int64_exactly(arr, path), _lib.GAMUT_INT64
            elif arr.dtype == np.float64:
                code = _lib.GAMUT_FLOAT64
            else:
                raise GamutError("E18", f"{path}: model data holds booleans, int32, int64 and "
                                         f"float64 arrays, not {arr.dtype}")
            arr = np.ascontiguousarray(arr)
            shape = (ctypes.c_int64 * arr.ndim)(*arr.shape)
            call("gamut_tree_set_array", h, b(path), code, arr.ctypes.data_as(ctypes.c_void_p),
                 arr.size, arr.ndim, shape)


def _refuse_mixed(value: Sequence[Any], dtype: np.dtype, path: str) -> None:
    """NumPy reads a boolean beside numbers as 1 or 0, and an integer beside
    a float as a float64, which may be another number (spec section 12)."""
    if set(map(type, value)) == {float}:          # most lists, and some are long
        return
    for x in value:
        if isinstance(x, (list, tuple)):
            _refuse_mixed(x, dtype, path)
            continue
        if isinstance(x, np.ndarray) and x.ndim and x.dtype != object:   # one type: no look at each number
            if x.dtype == np.bool_:
                x = np.True_
            elif dtype.kind == "f" and x.dtype.kind in "iu":
                inexact = x[x.astype(np.float64).astype(object) != x.astype(object)] if np.any(
                    (x > 2**53) | (x < -(2**53))) else x[:0]
                x = inexact.flat[0] if inexact.size else 0
            else:
                continue
        if isinstance(x, (bool, np.bool_)):
            raise GamutError("E18", f"{path}: a list holds booleans or numbers, not both")
        if dtype.kind == "f" and isinstance(x, (int, np.integer)) and int(float(x)) != x:
            raise GamutError("E18", f"{path}: {x} is in a list with other numbers, all kept as float64, which "
                                    "holds every integer only to 2^53; keep the integers in a list of their own")


def _from_tree(h: ctypes.c_void_p, prefix: str = "") -> dict[str, Any]:
    out: dict[str, Any] = {}
    for key in _lib.strings_out("gamut_tree_keys", h, b(prefix)):
        path = f"{prefix}/{key}" if prefix else key
        kind = ctypes.c_int()
        call("gamut_tree_kind", h, b(path), ctypes.byref(kind))
        k = kind.value
        if k == 0:
            out[key] = None
        elif k in (1, 2, 3):
            i, f = ctypes.c_int64(), ctypes.c_double()
            call("gamut_tree_scalar", h, b(path), ctypes.byref(i), ctypes.byref(f))
            out[key] = bool(i.value) if k == 1 else (i.value if k == 2 else f.value)
        elif k == 4:
            out[key] = _lib.strings_out("gamut_tree_strings", h, b(path))[0]
        elif k == 6:
            out[key] = _lib.strings_out("gamut_tree_strings", h, b(path))
        elif k == 7:
            out[key] = _from_tree(h, path)
        else:
            dtype, rank = ctypes.c_int(), ctypes.c_int()
            shape = (ctypes.c_int64 * 8)()
            call("gamut_tree_array_info", h, b(path), ctypes.byref(dtype), ctypes.byref(rank), shape,
                 len(shape))
            np_dtype = {_lib.GAMUT_INT8: np.int8, _lib.GAMUT_INT32: np.int32,
                        _lib.GAMUT_INT64: np.int64, _lib.GAMUT_FLOAT64: np.float64}[dtype.value]
            arr = np.empty(tuple(shape[i] for i in range(rank.value)), dtype=np_dtype)
            call("gamut_tree_array", h, b(path), arr.ctypes.data_as(ctypes.c_void_p), arr.nbytes)
            out[key] = arr.astype(bool) if dtype.value == _lib.GAMUT_INT8 else arr
    return out


# --- the plug-in interface ------------------------------------------------------

_REGISTRY: dict[str, type] = {}


def _full_name(cls: type) -> str:
    return f"{cls.__module__}.{getattr(cls, '__qualname__', type(cls).__qualname__)}"


def register_model_type(cls: type) -> type:
    """Registers a model type, so that `evaluate` runs the files that name
    it; usable as a decorator. A file records the type's name and its
    numbers, never its code, so every program that evaluates the file
    registers the type first, under the name the file records, whatever
    software wrote it. Gamut registers none. `create_model` shows the whole
    pattern.

    The class has (SPEC.md section 7.3):

    - `type`: its name in files; name it after your project, as
      `"mylab.polynomial"`.
    - `load(numbers)`: a classmethod, the model from the dictionary `save`
      returned. The keys of every dictionary in it come back in
      alphabetical order (`layer10` before `layer2`): look each number up
      by its name, or let `save` store the list of names in their order.
    - `save()`: the model's numbers, a dictionary of numbers, text,
      booleans, `None`, lists of numbers, of booleans or of text, NumPy
      arrays of booleans, int32, int64 or float64, and dictionaries of
      those.
    - `call(inputs, wanted)`: `inputs` maps each input the model reads to
      an array whose first axis is the row (rows x length for an array,
      rows x nodes x axes for coordinates). A label comes as its codes,
      int64, counted from 0 in the order of its categories in the model
      file, never as names. `wanted` lists what to return,
      each item one of `(output, "values")`, `(output, "std")`,
      `(output, "quantile", q)` or `(output, "derivative", name)`. It
      returns a dictionary keyed by output, each entry holding what was
      wanted: `{"values": ..., "std": ..., "quantiles": {q: ...}, "derivatives": {name: ...}}`.
      Values are a value per row for a scalar and rows x nodes (or cells)
      for a field; a std, a quantile or a derivative has the shape of its
      values, except a scalar's derivative with respect to "coordinates",
      rows x nodes x axes.

    A name registered again stands for the new class from then on. When
    that class is another one, not the same class defined again, a warning
    names both."""
    name = getattr(cls, "type", None)
    if not isinstance(name, str) or not name:
        raise GamutError("", "a model type has a class attribute `type`, its name")
    for method in ("load", "call", "save"):
        if not callable(getattr(cls, method, None)):
            raise GamutError("", f"a model type provides {method}")
    old, new = _full_name(_REGISTRY.get(name, cls)), _full_name(cls)
    if old != new:                       # equal when a notebook cell that defines it runs again
        warnings.warn(f"the model type {name!r} was {old} and is now {new}: evaluate uses {new} for every "
                      "file that names it. Give each class a `type` of its own", stacklevel=2)
    _REGISTRY[name] = cls
    return cls


# --- writing model files ---------------------------------------------------------


class ModelFile(Study):
    """A model file open to write: declarations, then `add_model`."""

    def add_model(self, id: str, model: Any, inputs: Sequence[str], repr: str | None = None) -> None:
        """Stores a model: `id` is the name the results give as their
        "model"; `model` any object with a `type` name and a `save()`
        method, registered or not; `inputs` the parameters, arrays, labels
        or "coordinates" it reads (one alone may be given as its name). The
        file keeps the numbers `model.save()` returns; `repr` is an optional
        one-line description."""
        numbers = model.save()
        if not isinstance(numbers, Mapping):
            raise GamutError("E18", f"{id}: save() gave {type(numbers).__name__}; it returns a "
                                     "dictionary of model data")
        handle = _to_tree(numbers)
        try:
            names = _lib.texts(inputs)
            with self._turn:
                call("gamut_add_model", self._handle(), b(id), b(model.type), _lib.string_array(names),
                     len(names), handle, b(repr or ""))
        finally:
            _lib._lib.gamut_tree_free(handle)


def _trained_on(given: Any) -> bytes:
    """The file_ids as the file holds them, separated by single spaces (spec
    section 8). One text may be that whole attribute, copied from another
    model file."""
    ids = _lib.texts(given)
    for x in given.split(b" " if isinstance(given, bytes) else " ") if isinstance(given, (str, bytes)) else ids:
        text = b(x)
        if not text or b" " in text:
            raise GamutError("", f"trained_on: {x!r} cannot be listed, for spaces separate the file_ids: each holds "
                                 "one character or more and no space; name such a study in `source` instead",
                             "trained_on")
    return b" ".join(map(b, ids))


def create_model(path: str, *, writer: str, parameters: Mapping[str, Any] | None = None,
                 arrays: Mapping[str, Any] | None = None, labels: Mapping[str, Any] | None = None, scalars: Mapping[str, Any] | None = None,
                 fields: Mapping[str, Any] | None = None, constants: Mapping[str, Any] | None = None,
                 mesh: str | None = None, per: str = "fixed",
                 coordinates: Mapping[str, Any] | None = None,
                 trained_on: Sequence[str] | None = None, title: str | None = None,
                 license: str | None = None, references: str | None = None,
                 source: str | None = None, portion_marking: str | None = None) -> ModelFile:
    """Creates a model file and returns it open to add models: use it in a
    `with` block, or call `close()`. The destination must not exist.
    A model file holds no runs. It is
    declared as `create` declares a data file (labels, constants, mesh,
    per, coordinates, title, license, references, source,
    portion_marking), except:

    - `parameters`: each needs "lower" and "upper", the range the model
      was fitted on, and a "role", "design" unless given, "condition" or "time", as
      `{"alpha": {"units": "degree", "role": "condition", "lower": 0.0, "upper": 10.0}}`.
      `evaluate` warns (W4) of an input outside it, and evaluates it.
    - `arrays`: likewise, with "lower" and "upper" holding for every value,
      as `{"wall_temperature": {"units": "K", "length": 200, "lower": 250.0,
      "upper": 900.0}}`. A model reads one as rows x length.
    - `scalars`, `fields`: each names the model and the output that
      computes it, as `{"cl": {"units": "1", "model": "fit", "output": "cl"}}`.
      A spread or a derivative is declared as in `create` ("of",
      "statistic", "with_respect_to"), and the model's `call` is asked for
      it. One may give its own "precision" and "round_bits".
    - `trained_on`: the file_id (`study.describe()["file_id"]`) of each
      study the model was fitted on; one alone may be given as text. The
      file separates them by spaces, so one that holds a space is refused.
    - `portion_marking`: a marking the model's author set, as free text;
      `evaluate` copies it into every answer file.

    Then `add_model(id, model, inputs)` stores each model: an object with a
    `type` name and a `save` method. The file keeps the numbers `save`
    returns, never code; a program that evaluates the file registers the
    type first, with `register_model_type`. A dictionary's keys are kept in
    alphabetical order, not in the order `save` gave them. Closing refuses a
    file with no model, or a result whose model was never added.

    The whole pattern, with a model type of one's own:

        import numpy as np
        import gamut

        @gamut.register_model_type
        class Polynomial:
            type = "example.polynomial"        # the name the file records

            def __init__(self, coefficients):
                self.coefficients = np.asarray(coefficients, dtype=float)

            @classmethod
            def load(cls, numbers):            # numbers: the dictionary save returned
                return cls(numbers["coefficients"])

            def save(self):                    # numbers, text, booleans, arrays, dictionaries
                return {"coefficients": self.coefficients}

            def call(self, inputs, wanted):    # an array per input, a value per row
                (x,) = inputs.values()
                return {output: {"values": np.polyval(self.coefficients, x)}
                        for output, *_ in wanted}

        alpha = np.array([0.0, 2.0, 4.0, 6.0])
        with gamut.create_model("lift.gamut", writer="my fit",
                                parameters={"alpha": {"units": "degree", "lower": 0.0, "upper": 6.0}},
                                scalars={"cl": {"units": "1", "model": "fit", "output": "cl"}}) as model:
            model.add_model("fit", Polynomial(np.polyfit(alpha, 0.11 * alpha, 2)), inputs=["alpha"])

        with gamut.evaluate("lift.gamut", {"alpha": [1.0, 5.0]}) as answer:   # an ordinary data file
            print(answer.get_scalar("cl"))
    """
    axes = _axes(coordinates)        # before the file exists: a refusal leaves none
    handle = ctypes.c_void_p()
    study = ModelFile(handle, path, writing=True)
    study._mesh_kind, study._per = mesh or "", per if mesh else ""
    study._axes = axes
    try:
        call("gamut_create_model", file_path(path), b(writer), b(mesh or ""), b(per), ctypes.byref(handle))
        for key, value in (("title", title), ("license", license), ("references", references),
                           ("source", source), ("portion_marking", portion_marking)):
            if value is not None:
                call("gamut_set_attribute", handle, b(key), b(value))
        if trained_on:
            call("gamut_set_attribute", handle, b("trained_on"), _trained_on(trained_on))
        for name, value in (labels or {}).items():
            spec = _label_spec(name, value)
            cats = _lib.texts(spec.get("categories", []))
            call("gamut_declare_label", handle, b(name), b(spec.get("role", "categorical")),
                 _lib.string_array(cats), len(cats))
        for name, value in (parameters or {}).items():
            spec = _spec(name, value, "parameter")
            has = "lower" in spec or "upper" in spec
            call("gamut_declare_parameter", handle, b(name), b(spec.get("role", "design")),
                 b(spec.get("units")), _precision(spec.get("dtype")), 1 if has else 0,
                 float(_lib.real(spec.get("lower", math.nan), f"{name}: lower")),
                 float(_lib.real(spec.get("upper", math.nan), f"{name}: upper")),
                 b(spec.get("run_group", "")))
        for name, value in (arrays or {}).items():
            _declare_array(handle, name, value)
        if coordinates is not None:
            call("gamut_declare_coordinates", handle, b(coordinates.get("units")),
                 _precision(coordinates.get("precision")), int(coordinates.get("axes", 3)),
                 b(coordinates.get("model", "")), b(coordinates.get("output", "")))
        for name, value in (scalars or {}).items():
            _declare_result(handle, name, _spec(name, value, "scalar"), "scalar")
        for name, value in (fields or {}).items():
            spec = _spec(name, value, "field")
            _declare_result(handle, name, spec, spec.get("at", "node"))
        for name, value in (constants or {}).items():
            _set_constant(handle, name, value)
    except BaseException:
        # A half-declared file is not wanted; the declaration error stands. An
        # interrupt is raised once the core has created the file.
        study._abandon(remove=True)
        raise
    return study


# --- evaluation ---------------------------------------------------------------------


class _Temporary(Study):
    """An evaluated file in memory: a temporary file removed on close."""

    def __init__(self, handle, path, directory):
        super().__init__(handle, path, writing=False)
        self._directory = directory

    def close(self) -> None:
        super().close()
        self._directory.cleanup()


def _input(ev: ctypes.c_void_p, name: str) -> np.ndarray:
    """An input as a model reads it, from the evaluation."""
    code, rank = ctypes.c_int(), ctypes.c_int()
    shape = (ctypes.c_int64 * 3)()
    call("gamut_evaluation_input_info", ev, b(name), ctypes.byref(code), ctypes.byref(rank), shape, 3)
    out = np.empty(tuple(shape[: rank.value]), dtype=np.int64 if code.value == _lib.GAMUT_INT64 else np.float64)
    call("gamut_evaluation_input", ev, b(name), out.ctypes.data_as(ctypes.c_void_p), out.nbytes)
    return out


def _registered(m: Study, model_id: str) -> tuple[type, list[str]]:
    """The registered type of one model, by the name its file records, and
    the inputs it reads."""
    d = _declared(m, f"models/{model_id}")
    cls = _REGISTRY.get(d["type"])
    if cls is None:
        raise GamutError("", f"the model {model_id} is of type {d['type']!r}, whose software is not "
                              "registered here (register_model_type)")
    return cls, d["inputs"].split()


def _run(m: Study, ev: ctypes.c_void_p, model_id: str, cls: type, inputs: list[str]) -> None:
    """Calls one model of a registered type with what it reads, and gives the
    evaluation each answer it is asked for."""
    model = cls.load(m.model_numbers(model_id))
    given = {k: _input(ev, k) for k in inputs}
    outputs, kinds, keys = _lib.lists_out("gamut_evaluation_requests", 3, ev, b(model_id))
    wanted = [(o, "quantile", float(y)) if k == "quantile" else (o, k, y) if k == "derivative" else (o, k)
              for o, k, y in zip(outputs, kinds, keys)]
    result = model.call(given, wanted)
    shape_of = "call returns a dictionary keyed by output, as {\"cl\": {\"values\": ...}}"
    if not isinstance(result, Mapping):
        raise GamutError("", f"the model {model_id} gave {type(result).__name__}; {shape_of}")
    for (o, k, y), ask in zip(zip(outputs, kinds, keys), wanted):
        record = result.get(o)
        if record is None:
            raise GamutError("", f"the model {model_id} gave no output {o}")
        if not isinstance(record, Mapping):
            raise GamutError("", f"the model {model_id} gave {type(record).__name__} for {o}; {shape_of}")
        if k == "values":
            values = record.get("values")
        elif k == "std":
            values = record.get("std")
        elif k == "quantile":
            values = record.get("quantiles", {}).get(ask[2])
        else:
            values = record.get("derivatives", {}).get(y)
        if values is None:
            asked = {"quantile": f"quantile {ask[-1]}", "derivative": f"derivative by {y}"}.get(k, k)
            text = [q for q in record.get("quantiles", {}) if isinstance(q, str)] if k == "quantile" else []
            hint = f"; quantiles are keyed by q as a number, not as text such as {text[0]!r}" if text else ""
            raise GamutError("", f"the model {model_id} gave no {asked} for {o}{hint}")
        arr = _lib.as_array(values, f"the model {model_id}'s {k} for {o}")
        shape = (ctypes.c_int64 * arr.ndim)(*arr.shape)
        call("gamut_evaluation_answer_array", ev, b(model_id), b(o), b(k), b(y), _lib.dtype_code(arr),
             arr.ctypes.data_as(ctypes.c_void_p), arr.size, arr.ndim, shape)


def evaluate(model_path: str, inputs: Mapping[str, Any], path: str | None = None,
             coordinates: Any = None) -> Study:
    """Evaluates a model file on a table of inputs (spec section 7.4) and
    returns the resulting data file, open to read. An explicit `path` must
    not exist. `inputs` maps each
    parameter to values and each label to names from the model file's
    table, all of one length.  An array is given as rows x length.  Values
    are in the units the model file declares (`describe(name)["units"]`);
    nothing converts them. `coordinates` (rows x nodes x axes) are for a
    model that reads `coordinates`, to predict on geometry the file does
    not store.  Register each required type with `register_model_type`.
    A missing type is reported by name before any evaluator runs. An
    input outside a parameter's bounds is evaluated, with a warning (W4),
    and the answer's `outside(name)` says how far each row lies outside.
    Without `path` the data file is temporary and removed when closed:
    read it in a `with` block, or give `path` to keep it."""
    inputs = _columns(inputs)
    with _open(model_path) as m:
        labels, params = set(m.names("labels")), set(m.names("parameters"))
        arrays = set(m.names("arrays"))
        # The rows are counted on a parameter or a label: one run's array may be a plain vector.
        first = next((v for k, v in inputs.items() if k in labels | params),
                     next(iter(inputs.values()), coordinates))
        n = len(np.atleast_1d(np.asarray(first))) if first is not None else 0
        # The core checks the inputs and writes the answer; this layer
        # converts values and calls each model's registered type.
        out_path, temporary, directory = path, path is None, None
        if temporary:
            # Python empties the folder of an answer never closed as it ends,
            # before the answer lets go of its file, which Windows refuses:
            # the answer removes both.
            directory = tempfile.TemporaryDirectory(prefix="gamut-evaluate-", ignore_cleanup_errors=True)
            out_path = os.path.join(directory.name, "result.gamut")
        ev = ctypes.c_void_p()
        try:
            try:
                call("gamut_evaluation_begin_external", m._handle(), n, file_path(out_path), ctypes.byref(ev))
                for name, given in inputs.items():
                    if name in labels:
                        names = _lib.label_names(given if _lib.iterable(given) else [given], name,
                                                  m.categories(name))
                        call("gamut_evaluation_names", ev, b(name), _lib.string_array(names), len(names))
                    elif name in arrays:
                        int64 = m.describe(name).get("dtype") == "int64"
                        given = np.asarray(_lib.int64_exactly(given, name) if int64
                                           else _lib.float64_exactly(given, name))
                        col = np.ascontiguousarray(given)
                        call("gamut_evaluation_array", ev, b(name), _lib.dtype_code(col),
                             col.ctypes.data_as(ctypes.c_void_p), given.shape[0] if given.ndim > 1 else 0,
                             col.size)
                    elif name not in params:          # the core says what it is not
                        call("gamut_evaluation_values", ev, b(name), _lib.GAMUT_FLOAT64, None, 0)
                    else:
                        int64 = m.describe(name).get("dtype") == "int64"
                        col = np.ascontiguousarray(np.atleast_1d(
                            _lib.int64_exactly(given, name) if int64 else _lib.float64_exactly(given, name)))
                        call("gamut_evaluation_values", ev, b(name), _lib.dtype_code(col),
                             col.ctypes.data_as(ctypes.c_void_p), col.size)
                if coordinates is not None:
                    pts = np.ascontiguousarray(_lib.float64_exactly(coordinates, "coordinates"))
                    shape = (ctypes.c_int64 * pts.ndim)(*pts.shape)
                    call("gamut_evaluation_coordinates_array", ev, _lib.GAMUT_FLOAT64,
                         pts.ctypes.data_as(ctypes.c_void_p), pts.size, pts.ndim, shape)
                found, models = _lib.lists_out("gamut_evaluation_ready", 2, ev)
                types = {model_id: _registered(m, model_id) for model_id in models}
                for finding in found:
                    warnings.warn(finding, stacklevel=2)
                for model_id, (cls, reads) in types.items():
                    _run(m, ev, model_id, cls, reads)
                call("gamut_evaluation_finish", ev)
            finally:
                # Freed once, before the folder goes: an unfinished evaluation
                # removes its file, and Windows removes no folder holding an
                # open file.
                _lib._lib.gamut_evaluation_free(ev)
        except BaseException:
            if directory is not None:
                directory.cleanup()
            raise
    if temporary:
        handle = ctypes.c_void_p()
        call("gamut_open", b(out_path), ctypes.byref(handle))
        return _Temporary(handle, out_path, directory)
    return _open(out_path)
