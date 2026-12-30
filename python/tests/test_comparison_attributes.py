"""Change one declaration at a time on disk (gamut/2 sections 6 and 8).

Walk the actual objects, including the root. A new attribute requires a
comparison here or an explicit reason for leaving it to another check.
"""

import shutil

import h5py
import numpy as np
import pytest
from gamut import GamutError, exchange
from test_exchange_marked import MARKER, text
from test_exchange_position_fields import ROWS, predicted
from test_exchange_stored import study

# Dimension scales and netCDF plumbing belong to the storage tests.
STORAGE = {"CLASS", "NAME", "DIMENSION_LIST", "REFERENCE_LIST", "_Netcdf4Dimid", "_Netcdf4Coordinates", "_NCProperties"}
# Two contributors normally have different identities and creation records.
# test_exchange_origin checks lineage. A prediction used as a query also
# keeps the identity of its original sources, outside the new request.
IDENTITY = {"file_id", "revision", "version_id", "created", "written_with", "gamut_model_id",
            "gamut_model_revision", "gamut_model_version_id", "gamut_query_id", "gamut_query_revision"}

# Each replacement changes one attribute without rewriting a dataset.
# None removes an optional declaration. A broken reference or an
# impossible shape must fail on reading, before any comparison.
INVALID = {
    "X1": {"format": "gamut/5"},
    "X2": {"gamut_content": "unknown", "gamut_kind": "unknown", "gamut_dtype": "uint64",
           "gamut_table": "2", "gamut_statistic": "other", "gamut_coordinates": "z/y/x"},
    "X3": {"gamut_axes": "absent", "gamut_from": "absent", "gamut_to": "absent", "gamut_support": "absent",
           "gamut_of": "absent", "gamut_origin": "absent", "gamut_parent": "absent", "gamut_frame": "absent",
           "gamut_position_vector": "other"},
    "X7": {"gamut_order": -1},
    "X10": {MARKER: ""},
}
TEXT = {"source", "title", "references", "license", "marking", "note", "gamut_note_lab", "long_name", "gamut_description"}
CHANGES = {
    **{field: value for fields in INVALID.values() for field, value in fields.items()},
    **dict.fromkeys(TEXT, "Other"),
    "generalisation_group": None, "gamut_group": None, "gamut_run_group": None,
    "gamut_round_bits": 18, "gamut_q": .75, "gamut_with_respect_to": "elapsed", "gamut_method": "measured",
    "gamut_component": "-x", "gamut_cylindrical_axis": "y", "gamut_x_axis": None, "gamut_vector": "different",
    "gamut_reference_value_area": None, "gamut_reference_value_moment_center": None, "gamut_reference_value_own_planform": None,
    "units": "rad", "inputs": "other", "outputs": "changed", "results": "other", "type": "changed",
}
ROLES = {b"condition": "design", b"design": "condition", b"result": None, b"time": "design",
         b"status": "categorical", b"group": "categorical"}
BOUNDS = {"gamut_lower", "gamut_upper"}


def rich(path, offset, *, late=False):
    s, rows = study(2, row_offset=offset)
    n = len(rows)
    s.set_text("file_id", path.name)
    for key in ("license", "source", "references", "title", "marking", "note"):
        s.set_text(key, "Demo")
    s.set_notes({"lab": "Research"})
    s.set_generalisation_group("shape")
    s.set_description("wall", "Surface")
    s.set_round_bits("spectrum", 19)
    s.add_frame("body", "z up")
    s.set_support_frame("wall", "body", ["x", "y", "z"])
    for axis, value in zip("xyz", (1., 0., 0.)):
        for vector, unit in (("ex", "1"), ("cg", "m")):
            name = vector + "_" + axis
            s.add_constant(name, unit, np.array(value))
            s.set_frame_component(name, vector, "body", axis)
    s.add_frame("wind", parent="body", origin="cg", axes={"x": "ex"}, cylindrical_axis="x")
    s.add_quantity("cl", "1", np.ones(n), role="result")
    s.set_frame_component("cl", None, "wind", "-y")
    s.set_reference_values("cl", {"area": "area", "moment_center": "cg", "own_planform": "area"})
    s.add_quantity("cl_high", "1", np.ones(n))
    s.set_relation("cl_high", "cl", statistic="quantile", q=.95, method="model")
    s.add_quantity("slope", "1", np.ones(n))
    s.set_relation("slope", "cl", with_respect_to="mach")
    s.add_quantity("elapsed", "s", np.arange(n, dtype=float) + offset)
    s.declare_input("elapsed", "time", (0., 200.))
    s.set_run_group("elapsed", "shape")
    if late:
        s.add_quantity("temperature", "K", np.full(n, 300.))
    s.create(path)


def inventory(path):
    found = []
    with h5py.File(path) as f:
        def visit(name, obj):
            found.extend((name, key) for key in obj.attrs if key not in STORAGE)

        visit("/", f)
        f.visititems(visit)
    return found


@pytest.fixture(scope="module")
def files(tmp_path_factory):
    folder = tmp_path_factory.mktemp("comparisons")
    rich(folder / "first", 0)
    rich(folder / "second", 100)
    rich(folder / "late", 0, late=True)
    predicted(folder)
    return folder


def test_inventory(files):
    fields = set()
    for path in ("first", "late", "shape.gamut", "shapes.gamut"):
        fields.update(key for _, key in inventory(files / path))
    assert fields == CHANGES.keys() | BOUNDS | IDENTITY | {"gamut_labels", "gamut_role"}


def change(source, path, name, key):
    shutil.copyfile(source, path)
    with h5py.File(path, "r+", libver=("v110", "v110")) as f:
        obj = f[name]
        old = obj.attrs[key]
        if key in BOUNDS:
            value = old + (1. if key == "gamut_upper" else -1.)
        elif key == "gamut_labels":
            value = old.decode().replace("/", "_new/", 1)
        elif key == "gamut_role":
            value = ROLES[old]
        else:
            value = CHANGES[key]
        if value is None:
            del obj.attrs[key]
        elif isinstance(value, str):
            text(obj, key, value)
        else:
            obj.attrs.modify(key, value)
        assert key not in obj.attrs or old != obj.attrs[key], (name, key)


def invalid(name, key, kind):
    for rule, fields in INVALID.items():
        if key in fields:
            return rule
    # A single change can break a vector, a dependent quantity, a
    # grouped time input or an operation with several results.
    if kind == "study":
        if key == "gamut_role":
            return {"elapsed": "X2", "shape": "X3"}.get(name)
        if key == "gamut_component" and name != "cl":
            return "X3" if name.endswith("_x") else "X2"
        if key == "gamut_vector" and name.startswith("ex_"):
            return "X3"
        if key == "units" and (name.startswith(("cg_", "ex_")) or name in {"cl", "cl_high", "temp", "temp_std"}):
            return "X9"
    else:
        if key == "gamut_component":
            return "X2"
        if key == "gamut_vector":
            return "X3"
        if key == "units" and name != "load":
            return "X9"
        if key in {"inputs", "results"} or (key == "outputs" and name.endswith("along_y")):
            return "M6" if kind == "model" else "P7"
    return None


def changed(files, folder, source, kind):
    """Yield each valid single change. Reject impossible ones on read."""
    path = folder / "changed"
    for name, key in inventory(files / source):
        if key in IDENTITY and name == "/":
            continue
        change(files / source, path, name, key)
        rule = invalid(name, key, kind)
        if rule:
            with pytest.raises(GamutError) as e:
                if kind == "model":
                    exchange.open_contract(path)
                else:
                    exchange.open_study(path, check="all")
            assert e.value.rule == rule, (name, key, e.value)
        else:
            yield path, name, key


def test_every_study_declaration(files, tmp_path):
    out = tmp_path / "joined"
    with exchange.open_study(files / "second", check="all") as other:
        with exchange.open_study(files / "first", check="all") as same:
            baseline = []
            same.create_revision(other, 2, out, remarks=baseline)
            assert not any("limits" in line or "only the" in line for line in baseline)
            out.unlink()
        for path, name, key in changed(files, tmp_path, "first", "study"):
            with exchange.open_study(path, check="all") as modified:
                for left, right in ((modified, other), (other, modified)):
                    lines = []
                    if key in BOUNDS or (name, key) in {("cl", "gamut_role"), ("shape", "gamut_labels")}:
                        left.create_revision(right, 2, out, remarks=lines)
                        with exchange.open_study(out, check="all") as result:
                            if key in BOUNDS:
                                assert any(name in line and "limits" in line for line in lines)
                                assert result.input(name) == modified.input(name)
                            elif key == "gamut_role":
                                assert any('only the' in line and '"cl"' in line for line in lines)
                            else:
                                assert {"a", "a_new"} <= set(result.row_label("shape")[1])
                        out.unlink()
                    else:
                        rule = "R2" if key in TEXT and name != "body" else "R3"
                        with pytest.raises(GamutError) as e:
                            left.create_revision(right, 2, out, remarks=lines)
                        assert e.value.rule == rule, (name, key, e.value)
                        assert not lines and not out.exists()


@pytest.mark.parametrize("side", ["first", "late"])
def test_declarations_repeated_in_late_results(files, tmp_path, side):
    base, late = files / "first", files / "late"
    out = tmp_path / "joined"
    for path, name, key in changed(files, tmp_path, side, "study"):
        if name == "temperature":
            continue   # A new quantity has no declaration to compare it with.
        a, b = (path, late) if side == "first" else (base, path)
        with exchange.open_study(a, check="all") as left, exchange.open_study(b, check="all") as right:
            lines = []
            # Late results may repeat narrower bounds and omit the
            # study's holdout group. Either file can declare a result.
            if ((key in BOUNDS and side == "first") or (key == "generalisation_group" and side == "late")
                    or (name, key) == ("cl", "gamut_role")):
                left.add_results(right, 2, out, assume_same_study=True, remarks=lines)
                with exchange.open_study(out, check="all") as result:
                    assert result.generalisation_group() == "shape"
                    if key in BOUNDS:
                        assert any(name in line and "limits" in line for line in lines)
                        assert result.input(name) == left.input(name)
                    if key == "gamut_role":
                        assert any('"cl"' in line and "results" in line for line in lines)
                out.unlink()
            else:
                rule = "R2" if key in TEXT and name == "/" else "R3"
                with pytest.raises(GamutError) as e:
                    left.add_results(right, 2, out, assume_same_study=True, remarks=lines)
                assert e.value.rule == rule, (name, key, e.value)
                assert not out.exists() and not lines


@pytest.mark.parametrize("kind", ["model", "prediction"])
def test_a_prediction_as_a_query(files, tmp_path, kind):
    model, query = files / "shape.gamut", files / "shapes.gamut"
    with exchange.open_contract(model) as m, exchange.open_study(query, check="all") as q:
        assert m.prepare_request(q, ROWS, "same", 1, strict=True).remarks() == []
    source = model if kind == "model" else query
    for path, name, key in changed(files, tmp_path, source, kind):
        a, b = (path, query) if kind == "model" else (model, path)
        with exchange.open_contract(a) as m, exchange.open_study(b, check="all") as q:
            if key in {"units", "gamut_role"}:
                with pytest.raises(GamutError) as e:
                    m.prepare_request(q, ROWS, "other", 1)
                assert e.value.rule == "P2" and "load" in str(e.value)
                continue
            with m.prepare_request(q, ROWS, "other", 1, strict=True) as request:
                if key == "gamut_q":
                    # This statistic is a measurement, not an input.
                    query_q, model_q = (0.95, 0.75) if kind == "model" else (0.75, 0.95)
                    assert any(name in line and f"quantile {query_q}" in line.partition("in the query")[0]
                               and f"quantile {model_q}" in line.partition("in the query")[2]
                               and "in the model" in line for line in request.remarks())
                elif key in BOUNDS:
                    # Only the model sets the domain of a request.
                    assert m.layout().input(name) != q.input(name)
                    assert request.inputs().input(name) == m.layout().input(name)
                else:
                    # Operation bindings belong to their respective producers.
                    assert key in {"type", "outputs"}, (name, key)
                    operations = m.operations() if kind == "model" else q.attribution().operations
                    op = next(o for o in operations if o.name == name.split("/")[-1])
                    assert (op.type if key == "type" else op.results["x_wing"]) == "changed"
