"""The calls that studies of both formats share: gamut.open, gamut.create,
gamut.Mesh. What is written is read back as given, what cannot be stored as
given is refused, and reading agrees with the calls of each format."""

from __future__ import annotations

import copy
import json
import os
import pickle
import subprocess
import sys
import warnings

import numpy as np
import pytest

import gamut
from gamut import cli, exchange

BOTH = pytest.mark.parametrize("fmt", ["gamut/1", "gamut/2"])
NAN = float("nan")


def ids(*values):
    return np.array(values, dtype=np.int64)


def grid(n=3, moved=0.0, **data):
    """Triangles on n x n points, all of them raised by `moved` times x."""
    x, y = np.meshgrid(np.arange(n, dtype=float), np.arange(n, dtype=float))
    points = np.stack([x.ravel(), y.ravel(), moved * x.ravel()], axis=1)
    corners = [j * n + i + c for j in range(n - 1) for i in range(n - 1) for c in (0, 1, n, 1, n + 1, n)]
    count = len(corners) // 3
    return gamut.Mesh(points, ([5] * count, range(0, 3 * count + 1, 3), corners), **data)


def the_mesh(fmt):
    """gamut/1 has one mesh and no name for it."""
    return "wing" if fmt == "gamut/2" else "mesh"


def writer(fmt):
    return {"writer": "tests"} if fmt == "gamut/1" else {}


def new(path, fmt, *, varies=None, **more):
    return gamut.create(path, format=fmt, inputs={"angle": {"units": "degree", "role": "condition"}},
                        results={"cl": "1", "pressure": {"units": "Pa", "at": "cell"},
                                 "temperature": {"units": "K", "at": "node"}},
                        meshes={the_mesh(fmt): {"units": "m", "varies": varies}}, **{**writer(fmt), **more})


def solved(angle, n=3, moved=0.0):
    m = grid(n, moved)
    return gamut.Mesh(m.points, (m.celltypes, m.cell_offsets, m.cell_connectivity),
                      cell_data={"pressure": angle + np.arange(m.n_cells, dtype=float)},
                      point_data={"temperature": 100 * angle + np.arange(m.n_points, dtype=float)})


def refused(what, call, *args, **kw):
    with pytest.raises((gamut.GamutError, TypeError)) as e:
        call(*args, **kw)
    assert what in str(e.value), str(e.value)
    return str(e.value)


# --- runs, written and read ---------------------------------------------------------


def test_new_writer_defaults_to_two_and_earlier_calls_still_write_one(tmp_path):
    for name, declared, expected in [
        ("new", {"results": {"cl": "1"}, "source": "t"}, "gamut/2"),
        ("explicit", {"results": {"cl": "1"}, "format": "gamut/1", "writer": "t"}, "gamut/1"),
        ("earlier", {"scalars": {"cl": "1"}, "writer": "t"}, "gamut/1"),
    ]:
        path = tmp_path / name
        with gamut.create(path, **declared) as s:
            s.add_run({"cl": 0.25})
        with gamut.open(path) as s:
            assert s.format == expected
            np.testing.assert_array_equal(s.values("cl"), [0.25])
    assert gamut.FORMAT == "gamut/1"
    with pytest.raises(gamut.GamutError, match="format"):
        gamut.create(tmp_path / "empty", format="", results={"cl": "1"})


@BOTH
def test_the_same_code_reads_what_the_same_code_wrote(tmp_path, fmt):
    path, name = tmp_path / "s.gamut", the_mesh(fmt)
    with new(path, fmt, varies="points") as study:
        assert [study.add_run({"angle": a, "cl": 0.1 * a}, mesh=solved(a, moved=a)) for a in (1.0, 2.0, 3.0)] == [0, 1, 2]
    with gamut.open(path) as study:
        assert (study.format, study.n_rows, study.row_ids.tolist()) == (fmt, 3, [0, 1, 2])
        assert study.names("inputs") == ["angle"] and sorted(study.names("results")) == ["cl", "pressure", "temperature"]
        assert study.names("meshes") == [name]
        assert study.values("angle").tolist() == [1, 2, 3] and study.values("cl", rows=1) == 0.2
        for row, angle in enumerate((1.0, 2.0, 3.0)):
            given, mesh = solved(angle, moved=angle), study.mesh(row=row)
            np.testing.assert_array_equal(mesh.points, given.points)
            for what in ("celltypes", "cell_offsets", "cell_connectivity"):
                np.testing.assert_array_equal(getattr(mesh, what), getattr(given, what))
            np.testing.assert_array_equal(mesh.cell_data["pressure"], given.cell_data["pressure"])
            np.testing.assert_array_equal(study.values("temperature", rows=row), given.point_data["temperature"])
        whole = study.values("pressure")
        assert whole.shape == (3, 8)
        np.testing.assert_array_equal(study.values("pressure", rows=[2, 0, 2], cells=[5, 1]), whole[[2, 0, 2]][:, [5, 1]])
        np.testing.assert_array_equal(study.values("pressure", rows=slice(None, None, -1), cells=-1), whole[::-1, -1])
        np.testing.assert_array_equal(study.values("pressure", rows=whole[:, 0] > 1), whole[1:])
        assert study.describe("pressure").at == "cell" and study.describe("pressure")["mesh"] == name
        assert study.describe("angle").role == "condition" and study.describe("cl").role == "result"
        assert study.describe("cl").at == "row" and "mesh" not in study.describe("cl")
        held = study.describe(name)
        assert (held.units, held.varies, held.n_points, held.n_cells) == ("m", "points", 9, 8)
        text = str(study)
    assert text.splitlines()[0] == f"Study '{path}' ({fmt})"
    for line in ("rows      3, IDs 0, 1, 2", "inputs    angle        degree  one per row, condition",
                 f"pressure     Pa      in the cells of {'the mesh' if fmt == 'gamut/1' else 'wing'}",
                 "same points and cells, other positions per row, 9 points, 8 cells"):
        assert line in text


@BOTH
def test_reasons(tmp_path, fmt):
    path = tmp_path / "s.gamut"
    with new(path, fmt) as study:
        study.add_run({"angle": 1.0, "cl": 0.1}, mesh=solved(1.0))
        lost = {"cl": "withheld", "pressure": "failed"}
        if fmt == "gamut/1":                      # which has no place for why
            assert "Give NaN" in refused("\"withheld\"", study.add_run, {"angle": 2.0, **lost, "temperature": np.zeros(9)})
            lost = {"cl": NAN, "pressure": "unspecified"}
        study.add_run({"angle": 2.0, **lost, "temperature": np.zeros(9)})
    with gamut.open(path) as study:
        kept = {"gamut/1": ("unspecified",) * 2, "gamut/2": ("withheld", "failed")}[fmt]
        assert study.reasons("cl").tolist() == ["", kept[0]] and study.reasons("cl", rows=1) == kept[0]
        assert set(study.reasons("pressure", rows=1)) == {kept[1]} and set(study.reasons("pressure", rows=0)) == {""}
        assert np.isnan(study.values("pressure", rows=1)).all() and np.isnan(study.values("cl", rows=1))


@BOTH
def test_a_run_that_does_not_match_what_was_declared_is_refused_whole(tmp_path, fmt):
    path, name = tmp_path / "s.gamut", the_mesh(fmt)
    with new(path, fmt) as study:
        study.add_run({"angle": 1.0, "cl": 0.1}, mesh=solved(1.0))
        for what, values, mesh in (
                (f"the points of {name} moved", {"angle": 2.0, "cl": 0.2}, solved(2.0, moved=1.0)),
                (f"{name}", {"angle": 2.0, "cl": 0.2}, solved(2.0, n=4)),
                ("mach", {"angle": 2.0, "cl": 0.2, "mach": 0.3}, solved(2.0)),
                ("given twice", {"angle": 2.0, "cl": 0.2, "pressure": np.zeros(8)}, solved(2.0)),
                ("given twice", {"angle": 2.0, "cl": 0.2, "pressure": NAN}, solved(2.0)),
                ("angle", {"cl": 0.2}, solved(2.0)),
                ("cl", {"angle": 2.0}, solved(2.0)),
                ("angle", {"angle": NAN, "cl": 0.2}, solved(2.0)),
                ("angle", {"angle": True, "cl": 0.2}, solved(2.0)),
                ("pressure", {"angle": 2.0, "cl": 0.2, "pressure": np.zeros(7), "temperature": np.zeros(9)}, None),
                ("broken", {"angle": 2.0, "cl": "broken"}, solved(2.0))):
            assert "run 1" in refused(what, study.add_run, values, mesh=mesh)
        assert study.add_run({"angle": 3.0, "cl": 0.3}, mesh=solved(3.0)) == 1
    with gamut.open(path) as study:
        assert study.values("angle").tolist() == [1, 3]
        np.testing.assert_array_equal(study.values("pressure", rows=1), solved(3.0).cell_data["pressure"])


@BOTH
def test_an_array_that_was_not_declared_is_left_out_and_named_once(tmp_path, fmt):
    mesh = solved(1.0)
    mesh.cell_data = {**mesh.cell_data, "Normals": np.zeros((8, 3))}
    with new(tmp_path / "s.gamut", fmt) as study:
        with pytest.warns(UserWarning, match="not declared, so not stored: Normals .in the cells of"):
            study.add_run({"angle": 1.0, "cl": 0.1}, mesh=mesh)
        with warnings.catch_warnings():
            warnings.simplefilter("error")
            study.add_run({"angle": 2.0, "cl": 0.1}, mesh=mesh)


@BOTH
def test_an_error_in_the_block(tmp_path, fmt):
    """Both formats retain the runs finished before an exception."""
    path = tmp_path / "s.gamut"
    with pytest.raises(RuntimeError):
        with new(path, fmt) as study:
            study.add_run({"angle": 1.0, "cl": 0.1}, mesh=solved(1.0))
            raise RuntimeError
    assert list(tmp_path.iterdir()) == [path]
    with gamut.open(path) as study:
        assert study.values("angle").tolist() == [1]


@BOTH
def test_vectors_and_relations(tmp_path, fmt):
    path, name = tmp_path / "s.gamut", the_mesh(fmt)
    velocity = np.arange(27.0).reshape(9, 3)
    mesh = grid()
    mesh.point_data = {"velocity": velocity}
    field = {"units": "m s-1", "at": "node", "vector": ["x", "y", "z"]}
    with gamut.create(path, format=fmt, inputs={"mach": {"units": "1", "role": "design"}},
                      results={"velocity": field, "spread": {**field, "of": "velocity", "statistic": "std"}, "cl": "1",
                               "cl_high": {"units": "1", "of": "cl", "statistic": "quantile", "q": 0.95, "method": "m"},
                               "cl_mach": {"units": "1", "of": "cl", "with_respect_to": "mach"}},
                      meshes={name: {"units": "m"}}, **writer(fmt)) as study:
        for k in range(2):
            study.add_run({"mach": 0.3 + k, "spread": velocity / 10, "cl": 1.0, "cl_high": 2.0, "cl_mach": 3.0}, mesh=mesh)
        refused("velocity", study.add_run, {"mach": 1.0, "velocity": velocity[:, :2], "spread": velocity, "cl": 1.0,
                                            "cl_high": 2.0, "cl_mach": 3.0})
    with gamut.open(path) as study:
        assert sorted(study.names("vectors")) == ["spread", "velocity"]
        assert study.describe("velocity").components == ["velocity_x", "velocity_y", "velocity_z"]
        assert study.describe("velocity_y").vector == "velocity" and study.describe("velocity_y").component == "y"
        assert study.values("velocity").shape == (2, 9, 3)
        np.testing.assert_array_equal(study.values("velocity", rows=1), velocity)
        np.testing.assert_array_equal(study.mesh(row=0).point_data["spread"], velocity / 10)
        np.testing.assert_array_equal(study.values("velocity_z", rows=0), velocity[:, 2])
        assert study.describe("spread_x").relation.of == "velocity_x" and study.describe("spread_x").relation.statistic == "std"
        high, slope = study.describe("cl_high").relation, study.describe("cl_mach").relation
        assert (high.of, high.statistic, high.q, high.method) == ("cl", "quantile", 0.95, "m")
        assert (slope.of, slope.with_respect_to) == ("cl", "mach")


@BOTH
def test_labels_constants_types_and_notes(tmp_path, fmt):
    path, name = tmp_path / "s.gamut", the_mesh(fmt)
    mesh = grid()
    mesh.cell_data = {"zone": np.array(["skin"] * 7 + ["spar"]), "part": np.arange(8)}
    shown = {"long_name": "Blades", "description": "How many"} if fmt == "gamut/2" else {}
    with gamut.create(path, format=fmt, inputs={"count": {"units": "1", "dtype": "int64", "role": "design", **shown}},
                      results={"cl": {"units": "1", "dtype": "float32"}},
                      labels={"case": "group", "ok": bool, "status": {"role": "status", "categories": ["converged"]}},
                      mesh_labels={"zone": {"at": "cell", "categories": ["spar", "skin"]}, "part": {"at": "cell"}},
                      constants={"area": (2.5, "m2"), "blades": {"value": 3, "units": "1"}}, meshes={name: "m"},
                      generalisation_group="case", title="T", notes={"run_by": "me", "n": 3}, **writer(fmt)) as study:
        study.add_run({"count": 2**53 + 1, "cl": 0.1, "case": "a", "ok": True, "status": "converged"}, mesh=mesh)
        study.add_run({"count": 4, "cl": 0.2, "case": "b", "ok": False, "status": "failed"}, mesh=mesh)
    with gamut.open(path) as study:
        assert study.values("count").tolist() == [2**53 + 1, 4] and study.values("count").dtype == np.int64
        assert study.values("cl").dtype == np.float32 and study.values("cl", rows=0) == np.float32(0.1)
        assert study.values("case").tolist() == ["a", "b"] and study.values("ok").tolist() == ["true", "false"]
        assert study.values("status", rows=1) == "failed" and study.describe("status").categories == ["converged", "failed"]
        assert study.values("zone").tolist() == ["skin"] * 7 + ["spar"] and study.values("zone", cells=7) == "spar"
        assert study.values("part", cells=[3, 1]).tolist() == [3, 1] and study.describe("part").categories is None
        assert study.values("area") == 2.5 and study.values("blades") == 3 and study.describe("area").at is None
        assert study.describe("count").long_name == shown.get("long_name")
        assert study.describe("count").description == shown.get("description")
        assert study.describe("case").role == "group" and study.describe()["title"] == "T"
        assert study.notes == {"run_by": "me", "n": 3}


@BOTH
@pytest.mark.parametrize("arguments, what", [
    ({"results": {"cl": {"units": "1", "unit": "1"}}}, "unit"),
    ({"results": {"cl": {}}}, "units"),
    ({"results": {"cl": "furlongz per"}}, "cl"),
    ({"results": {"cl": {"units": "1", "of": "cd", "statistic": "std"}}}, "cd"),
    ({"results": {"cl": {"units": "1", "dtype": "float16"}}}, "float16"),
    ({"results": {"cl": {"units": "1", "role": "design"}}}, "role"),
    ({"results": {"p": {"units": "Pa", "at": "edge"}}}, "edge"),
    ({"results": {"cl": "1"}, "inputs": {"cl": {"units": "1", "role": "design"}}}, "\"cl\" is declared twice"),
    ({"inputs": {"a": {"units": "1", "role": "result"}}}, "role"),
    ({"inputs": {"a": "1"}}, "a: say its role: \"design\" for what is built"),
    ({"inputs": {"a": {"units": "1", "role": "design", "lower": 1.0}}}, "upper"),
    ({"labels": {"case": "grup"}}, "grup"),
    ({"labels": {"case": {"role": "group", "category": ["a"]}}}, "category"),
    ({"constants": {"k": 3.0}}, "its value and its units"),
    ({"mesh_labels": {"zone": {"categories": ["a"]}}}, "zone"),
    ({"compression": 12}, "12"),
])
def test_declarations_that_are_refused(tmp_path, fmt, arguments, what):
    name = the_mesh(fmt)
    asked = {"results": {"y": "1"}, "meshes": {name: "m"}, **writer(fmt), **arguments}
    with pytest.raises((gamut.GamutError, TypeError), match=what):      # TypeError: not a declaration at all
        gamut.create(tmp_path / "s.gamut", format=fmt, **asked)
    assert list(tmp_path.iterdir()) == []


@BOTH
def test_a_mesh_declaration_that_is_refused(tmp_path, fmt):
    name = the_mesh(fmt)
    for given, what in (({"units": "m", "varies": "point"}, "varies"), ({"varies": "points"}, "units"),
                        ({"units": "m", "moves": True}, "moves")):
        refused(what, gamut.create, tmp_path / "s.gamut", format=fmt, results={"y": "1"}, meshes={name: given}, **writer(fmt))
    path = tmp_path / "there.gamut"
    path.write_text("mine")
    refused("there.gamut", gamut.create, path, format=fmt, results={"y": "1"}, **writer(fmt))
    assert path.read_text() == "mine"


def test_what_a_format_has_no_place_for_is_refused(tmp_path):
    path = tmp_path / "s.gamut"
    refused("wing", gamut.create, path, format="gamut/1", writer="t", results={"y": "1"}, meshes={"wing": "m"})
    refused("source", gamut.create, path, writer="t", results={"y": "1"}, format="gamut/2")
    refused("format", gamut.create, path, results={"y": "1"}, format="gamut/3")
    refused("gamut/2", gamut.create, path, format="gamut/1", writer="t", n_rows=3)
    refused("scalars", gamut.create, path, writer="t", results={"y": "1"}, scalars={"x": "1"})
    refused("row_id", new(path, "gamut/1").add_run, {"angle": 1.0, "cl": 1.0}, mesh=solved(1.0), row_id=7)


@pytest.mark.parametrize("pair", [[np.uint64(2**53 + 1), np.int64(7)], (2**53 + 1, 7.0),
                                  [np.array(2**53 + 1), np.float32(7)]])
def test_id_lists_keep_each_integer_before_numpy_chooses_a_common_type(tmp_path, pair):
    # If the first ID rounds down, it selects a different, valid measurement.
    path = tmp_path / "measurements"
    with gamut.create(path, row_ids=[2**53, *pair]) as s:
        s.add_quantity("pressure", "Pa", [10.0, 20.0, 30.0])
    with gamut.open(path) as s:
        assert s.row_ids.tolist() == [2**53, 2**53 + 1, 7]
        assert s.values("pressure", row_ids=pair).tolist() == [20.0, 30.0]
    assert gamut.Mesh(np.zeros((2, 2)), point_ids=pair).point_ids.tolist() == [2**53 + 1, 7]


def test_a_number_cannot_turn_a_boolean_into_an_id(tmp_path):
    for given in ([True, 7], (np.bool_(False), 7.0)):
        refused("row_ids", gamut.create, tmp_path / "study", row_ids=given)


@pytest.mark.parametrize("reasons", [["", "not applicable"], [0, 5]])
def test_a_mask_cannot_hide_a_missing_value_reason(tmp_path, reasons):
    with gamut.create(tmp_path / "study", n_rows=2) as s:
        values = [1.0, NAN]
        refused("masked", s.add_quantity, "x", "1", values, reasons=np.ma.array(reasons, mask=[False, True]))
        s.add_quantity("x", "1", values, reasons=np.ma.array(reasons))
    with gamut.open(tmp_path / "study") as s:
        assert s.reasons("x").tolist() == ["", "not applicable"]


@pytest.mark.parametrize("rows", [[True, True], [0, 1]])
def test_a_mask_cannot_choose_rows(tmp_path, rows):
    with gamut.create(tmp_path / "study", n_rows=2) as s:
        s.add_quantity("x", "1", [1.0, 2.0])
    with gamut.open(tmp_path / "study") as s:
        refused("masked", s.values, "x", rows=np.ma.array(rows, mask=[False, True]))
        assert s.values("x", rows=np.ma.array(rows)).tolist() == [1.0, 2.0]


def test_rows_are_positions_and_row_ids_are_numbers(tmp_path):
    path = tmp_path / "s.gamut"
    with new(path, "gamut/2", varies="points") as study:
        assert study.add_run({"angle": 1.0, "cl": 0.1}, mesh=solved(1.0), row_id=2) == 2
        assert study.add_run({"angle": 2.0, "cl": 0.2}, mesh=solved(2.0, moved=1.0), row_id=1) == 1
        refused("1", study.add_run, {"angle": 3.0, "cl": 0.3}, mesh=solved(1.0), row_id=1)
        refused("row_id", study.add_run, {"angle": 3.0, "cl": 0.3}, mesh=solved(1.0))
    with gamut.open(path) as study:
        assert study.row_ids.tolist() == [2, 1]
        assert study.values("angle", rows=1) == 2 and study.values("angle", row_ids=1) == 2
        assert study.values("angle", rows=0) == 1 and study.values("angle", row_ids=[1, 2]).tolist() == [2, 1]
        assert study.mesh(row_id=1).points[:, 2].max() == 2 and study.mesh(row=0).points[:, 2].max() == 0
        refused("77", study.values, "angle", row_ids=77)
        refused("not both", study.values, "angle", rows=0, row_ids=2)
        refused("one of row", study.mesh, row=0, row_id=2)


def test_runs_that_share_a_shape(tmp_path):
    path = tmp_path / "s.gamut"
    with new(path, "gamut/2", varies="points") as study:
        for angle, moved, shape in ((1.0, 0.0, 7), (2.0, 1.0, 9), (3.0, 0.0, 7)):
            study.add_run({"angle": angle, "cl": 0.1}, mesh=solved(angle, moved=moved), shape_id=shape)
        refused("7", study.add_run, {"angle": 4.0, "cl": 0.1}, mesh=solved(4.0, moved=1.0), shape_id=7)
        refused("shape_id", study.add_run, {"angle": 4.0, "cl": 0.1}, mesh=solved(4.0))
    with gamut.open(path) as study:
        assert study.describe("wing").n_shapes == 2
        assert [study.mesh(row=k).shape_id for k in range(3)] == [7, 9, 7]
        assert study.mesh(shape_id=9).points[:, 2].max() == 2 and not study.mesh(shape_id=9).point_data


def test_several_meshes_and_one_of_its_own_in_each_run(tmp_path):
    path = tmp_path / "s.gamut"
    with gamut.create(path, format="gamut/2", results={"p": {"units": "Pa", "mesh": "duct"}, "q": {"units": "Pa", "mesh": "wing", "at": "cell"}},
                      meshes={"wing": "m", "duct": {"units": "mm", "varies": "mesh"}}) as study:
        for k in (2, 4, 3):
            wing, duct = grid(), grid(k)
            wing.cell_data, duct.point_data = {"q": np.full(8, float(k))}, {"p": np.arange(k * k) + 0.5}
            study.add_run(meshes={"wing": wing, "duct": duct})
        refused("mesh", study.add_run, mesh=grid())
    refused("mesh", gamut.create, tmp_path / "x.gamut", format="gamut/2", results={"p": {"units": "Pa", "at": "node"}},
            meshes={"wing": "m", "duct": "m"})
    with gamut.open(path) as study:
        assert [study.mesh("duct", row=k).n_points for k in range(3)] == [4, 16, 9]
        assert study.values("p", rows=2).tolist() == (np.arange(9) + 0.5).tolist()
        assert study.values("p", rows=1, nodes=[15, 0]).tolist() == [15.5, 0.5]
        refused("one row at a time", study.values, "p")
        refused("wing and duct", study.mesh, row=0)
        refused("row", study.mesh, "duct")
        assert study.mesh("wing").n_cells == 8 and "varies" not in study.describe("wing") and study.describe("duct").n_points is None


# --- by column --------------------------------------------------------------------------


def test_columns(tmp_path):
    path = tmp_path / "s.gamut"
    wing, pressure = grid(), np.arange(24.0).reshape(3, 8)
    lift = np.array([1.0, NAN, 3.0])
    with gamut.create(path, format="gamut/2", row_ids=[7, 3, 5], labels={"case": "group"},
                      axes={"frequency": ([1.0, 2.0], "Hz"), "part": ["re", "im"], "mode": 2},
                      constants={"area": (1.5, "m2")}) as study:
        study.add_mesh("wing", wing, units="m")
        study.add_quantity("angle", "degree", [1.0, 2.0, 3.0], role="condition", lower=0.0, upper=5.0)
        study.add_quantity("pressure", "Pa", iter(pressure), mesh="wing", at="cell", role="result", dtype="float64")
        study.add_quantity("t", "K", np.ones((3, 9), np.float32), mesh="wing")
        study.add_quantity("spectrum", "Pa", np.arange(24.0).reshape(3, 2, 2, 2), axes=["frequency", "part", "mode"], role="result")
        study.add_quantity("cl", "1", lift, role="result", reasons=["", "failed", ""])
        study.add_quantity("cl_std", "1", [0.1, 0.2, 0.3], role="result", of="cl", statistic="std", method="m")
        study.add_label("case", ["a", "a", "b"])
        study.add_label("zone", np.arange(8), mesh="wing", at="cell")
        study.add_label("side", ["left"] * 9, mesh="wing", at="node")
        for what, name, values, words in (
                ("x", "x", [1.0, 2.0], {}), ("x", "x", np.ones(4), {}), ("x", "x", np.ones((3, 8)), {"mesh": "wing"}),
                ("wung", "x", np.ones((3, 9)), {"mesh": "wung"}), ("role", "x", np.ones(3), {"role": "res"}),
                ("infinity in row 1", "x", [1.0, np.inf, 3.0], {}), ("angle", "angle", np.ones(3), {}),
                ("x", "x", iter(pressure[:2]), {"mesh": "wing", "at": "cell"}),
                ("x", "x", [1.0, 2.0, 3.0], {"reasons": ["", "failed", ""]})):
            refused(what, study.add_quantity, name, "1", values, **words)
        refused("add_quantity", study.add_run, {})
        study.add_quantity("x", "1", np.ones(3))                 # nothing of the refused ones stayed
    with gamut.open(path) as study, exchange.open_study(path) as older:
        assert study.row_ids.tolist() == [7, 3, 5] and study.values("angle", row_ids=3) == 2
        assert study.describe("angle").bounds == (0, 5) and study.names("other") == ["t", "x"]
        np.testing.assert_array_equal(study.values("pressure"), pressure)
        np.testing.assert_array_equal(study.values("pressure"), older.cell_block("pressure", "wing", older.rows())[0])
        assert study.values("t").dtype == np.float32 and study.describe("spectrum").axes == ["frequency", "part", "mode"]
        np.testing.assert_array_equal(study.values("spectrum", rows=1), np.arange(24.0).reshape(3, 2, 2, 2)[1])
        assert study.reasons("cl").tolist() == ["", "failed", ""] and study.values("part").tolist() == ["re", "im"]
        assert study.values("frequency").tolist() == [1, 2] and study.describe("mode").kind == "index"
        assert study.values("case").tolist() == ["a", "a", "b"] and study.values("side", nodes=0) == "left"


def test_shapes_by_column(tmp_path):
    shapes = [grid(2), grid(4)]
    sizes = ([4, 16], [2, 18], sum(m.cell_connectivity.size for m in shapes))
    with gamut.create(tmp_path / "s.gamut", format="gamut/2", n_rows=3) as study:
        study.add_mesh("jet", iter(shapes), units="m", varies="mesh", shape_of_row=[1, 0, 1], shape_ids=[40, 30], counts=sizes)
        study.add_mesh("wing", [grid(moved=k) for k in range(3)], units="m", varies="points")
        refused("wong", study.add_mesh, "wong", [grid()] * 2, units="m", varies="points")
        study.add_quantity("p", "Pa", [np.arange(m.n_cells) + 0.5 for m in (shapes[1], shapes[0], shapes[1])],
                           mesh="jet", at="cell")
    with gamut.open(tmp_path / "s.gamut") as study:
        assert [study.mesh("jet", row=k).shape_id for k in range(3)] == [30, 40, 30]
        assert [study.mesh("jet", row=k).n_points for k in range(3)] == [16, 4, 16]
        assert study.values("p", rows=1).tolist() == [0.5, 1.5]
        assert [study.mesh("wing", row=k).points[:, 2].max() for k in range(3)] == [0, 2, 4]


def test_points_that_are_a_result(tmp_path):
    positions = np.stack([grid(moved=k).points for k in (1.0, 2.0)])
    for reference in (True, False):
        path = tmp_path / f"{reference}.gamut"
        with gamut.create(path, format="gamut/2", n_rows=2) as study:
            study.add_mesh("wing", grid(), units="m", positions="position", reference=reference)
            vector = {"vector": ["x", "y", "z"], "mesh": "wing", "role": "result"}
            study.add_quantity("position", "m", positions, **vector)
            study.add_quantity("position_std", "m", positions / 100, of="position", statistic="std", **vector)
        with gamut.open(path) as study:
            np.testing.assert_array_equal(study.mesh(row=1).points, positions[1])
            np.testing.assert_array_equal(study.mesh(row=1).point_data["position_std"], positions[1] / 100)
            assert study.describe("wing").positions == "position" and study.describe("wing").has_reference is reference
            assert "positions given by position" in str(study)
            if reference:
                assert study.mesh(reference=True).points[:, 2].max() == 0
            else:
                refused("reference", study.mesh, reference=True)
            refused("row", study.mesh)


# --- reading agrees with the calls of each format -------------------------------------


def test_reading_agrees_with_the_calls_of_gamut2(tmp_path):
    """Every kind of mesh, points in another order than their IDs, cells that
    name points by ID, rows out of order."""
    path = tmp_path / "s.nc"
    with exchange.new_study() as s:
        s.set_rows(ids(7, 3, 5))
        s.add_typed_quantity("a", "degree", np.array([1.0, 2.0, 3.0]))
        s.add_support("probe", "m", ids(9, 4), np.array([[0.0], [1.0]]))
        s.add_moving_support("wing", "m", ids(70, 71), ids(20, 10, 30), np.arange(18.0).reshape(2, 3, 3), ids(1, 0, 1))
        s.set_cells("wing", ids(5), np.array([5], np.uint8), ids(0, 3), ids(10, 20, 30))
        s.add_changing_support("jet", "mm", ids(1, 2, 3), ids(0, 3, 7, 10), ids(0, 1, 2, 0, 1, 2, 3, 0, 1, 2),
                               np.arange(20.0).reshape(10, 2), ids(2, 1, 0))
        s.set_changing_cells("jet", ids(0, 1, 3, 4), ids(0, 0, 1, 0), np.array([5] * 4, np.uint8), ids(0, 3, 6, 9, 12),
                             ids(0, 1, 2, 0, 1, 2, 1, 3, 2, 2, 1, 0))
        s.add_label_axis("part", ["re", "im"])
        s.add_typed_quantity("sp", "Pa", np.arange(12.0).reshape(3, 2, 2), axes=("part",), support="probe")
        s.add_typed_quantity("t", "K", np.arange(9.0, dtype=np.float32).reshape(3, 3), support="wing")
        s.add_typed_quantity("j", "K", np.arange(10.0), support="jet")
        s.add_cell_quantity("jc", "K", np.arange(4.0), "jet")
        s.add_mesh_label("jz", "jet", "cells", ids(1, 0, 1, 1), categories=["w", "i"])
        s.create(path)
    with gamut.open(path) as study, exchange.open_study(path) as older:
        for k, row in enumerate(older.rows()):
            for q in ("a", "sp", "t"):
                np.testing.assert_array_equal(study.values(q, rows=k), older.block(q, ids(row))[0][0])
            np.testing.assert_array_equal(study.values("j", rows=k), older.changing_block("j", "jet", ids(row)).values)
            np.testing.assert_array_equal(study.values("jc", row_ids=row),
                                          older.changing_cell_block("jc", "jet", ids(row)).values)
            shape, instance = study.mesh("jet", row=k), [3, 2, 1][k]
            stored = older.changing_block("j", "jet", ids(row))
            assert shape.shape_id == instance and shape.n_points == stored.values.size
        # Shape 2 has points 0 to 3 and two cells; row 1 is on it.
        jet = study.mesh("jet", row=1)
        np.testing.assert_array_equal(jet.points, np.arange(6.0, 14.0).reshape(4, 2))
        assert jet.cell_connectivity.tolist() == [0, 1, 2, 1, 3, 2] and jet.cell_ids.tolist() == [0, 1]
        assert jet.cell_data["jz"].tolist() == ["w", "i"] and study.values("jz", rows=1, cells=1) == "i"
        wing = study.mesh("wing", row=0)
        assert wing.point_ids.tolist() == [20, 10, 30] and wing.cell_connectivity.tolist() == [1, 0, 2]
        np.testing.assert_array_equal(wing.points, np.arange(9.0, 18.0).reshape(3, 3))
        np.testing.assert_array_equal(study.mesh("wing", shape_id=70).points, np.arange(9.0).reshape(3, 3))
        assert study.mesh("probe").points.tolist() == [[0], [1]] and study.mesh("probe").n_cells == 0
        assert study.names("other") == ["a", "sp", "t", "j", "jc"]
        with gamut.OpenStudy(older) as view:                      # the same calls over an open study
            np.testing.assert_array_equal(view.values("t"), study.values("t"))
        assert older.row_count() == 3                             # which stays open


def test_reading_agrees_with_the_calls_of_gamut1(tmp_path):
    path = tmp_path / "s.gamut"
    with gamut.create(path, writer="t", parameters={"a": {"units": "degree", "lower": 0.0, "upper": 9.0}},
                      arrays={"wall": {"units": "K", "length": 3}}, scalars={"cl": "1"}, labels={"case": "group"},
                      fields={"p": {"units": "Pa", "at": "cell"}, "ux": {"units": "m s-1", "vector": "u", "axis": "x"},
                              "uy": {"units": "m s-1", "vector": "u", "axis": "y"}},
                      mesh="shared", per="run", coordinates={"units": "m", "axes": 2}) as s:
        s.set_mesh(n_nodes=4, cells=([5, 5], [0, 3, 6], [0, 1, 2, 1, 3, 2]))
        for k in range(3):
            s.add_run({"a": float(k), "cl": NAN if k == 1 else 0.1 * k, "case": "ab"[k % 2], "wall": np.arange(3.0) + k},
                      fields={"p": [k, k + 0.5], "ux": np.arange(4.0) + k, "uy": -np.arange(4.0)},
                      points=np.arange(8.0).reshape(4, 2) + k)
    with gamut.open(path) as study:
        assert isinstance(study, gamut.Study)                     # with the calls it had
        np.testing.assert_array_equal(study.values("a"), study.get_parameter("a"))
        np.testing.assert_array_equal(study.values("wall"), study.get_array("wall"))
        np.testing.assert_array_equal(study.values("p", rows=[2, 0]), study.get_field("p")[[2, 0]])
        np.testing.assert_array_equal(study.values("u", rows=1)[:, 1], study.get_field("uy", rows=slice(1, 2))[0])
        np.testing.assert_array_equal(study.mesh(row=2).points, study.get_points(row=2))
        assert study.values("case").tolist() == list(study.get_label("case"))
        assert study.reasons("cl").tolist() == ["", "unspecified", ""]
        assert study.describe("a").bounds == (0, 9) and study.describe("a")["lower"] == "0"
        assert study.describe("wall").length == 3 and study.row_count == study.n_rows == 3


@BOTH
def test_a_question_that_has_no_answer_says_why(tmp_path, fmt):
    path = tmp_path / "s.gamut"
    with new(path, fmt, varies="points", constants={"area": (1.0, "m2")}) as study:
        study.add_run({"angle": 1.0, "cl": 0.1}, mesh=solved(1.0))
    study = gamut.open(path)
    mesh = study.mesh(row=0)
    mesh.point_data["temperature"]
    for what, call, given in (
            ("nope", "values", {"name": "nope"}), ("7", "values", {"name": "cl", "rows": 7}),
            ("-2", "values", {"name": "cl", "rows": -2}), ("cell", "values", {"name": "pressure", "nodes": 0}),
            ("99", "values", {"name": "pressure", "cells": 99}), ("area", "values", {"name": "area", "rows": 0}),
            ("not both", "values", {"name": "pressure", "nodes": 0, "cells": 0}), ("rows", "values", {"name": "cl", "rows": 0.5}),
            ("rows", "values", {"name": "cl", "rows": [True, False]}), ("inputs", "names", ["input"]),
            ("nope", "describe", {"name": "nope"}), ("nope", "mesh", {"name": "nope", "row": 0}),
            ("row", "mesh", {}), ("4", "mesh", {"row": 4}), ("reference", "mesh", {"reference": True})):
        said = refused(what, getattr(study, call), *(given if isinstance(given, list) else ()), **(given if isinstance(given, dict) else {}))
        assert "gamut_" not in said and "support" not in said and "instance" not in said
    with pytest.raises(AttributeError, match="has no foo; it has"):
        study.describe("cl").foo
    study.close()
    refused("closed", study.values, "cl")
    with pytest.raises(gamut.GamutError, match="ask for it before"):
        mesh.cell_data["pressure"]
    assert mesh.point_data["temperature"].size == 9 and "closed" in str(study)


# --- the mesh and PyVista -----------------------------------------------------------------


def test_a_mesh_that_is_not_one_is_refused():
    for points, cells, what in ((np.zeros(3), None, "points"), (np.zeros((3, 4)), None, "points"),
                                (np.zeros((3, 2)), ([5], [0, 3]), "three arrays"),
                                (np.zeros((3, 2)), ([300], [0, 3], [0, 1, 2]), "cell type"),
                                (np.zeros((3, 2)), ([5], [0, 3], [0.5, 1, 2]), "connectivity")):
        refused(what, gamut.Mesh, points, cells)
    refused("point_ids", gamut.Mesh, np.zeros((3, 2)), point_ids=[1, 2])


@BOTH
@pytest.mark.parametrize("cells, what", [(([5], [0, 3], [0, 1, 9]), "9"), (([5], [0, 4], [0, 1, 2]), "offsets"),
                                         (([5], [0, 2], [0, 1]), "cell")])
def test_cells_that_cannot_be_are_refused_when_written(tmp_path, fmt, cells, what):
    with gamut.create(tmp_path / "s.gamut", format=fmt, results={"y": "1"}, meshes={the_mesh(fmt): "m"}, **writer(fmt)) as study:
        refused(what, study.add_run, {"y": 1.0}, mesh=gamut.Mesh(np.zeros((3, 2)), cells))
        study.add_run({"y": 1.0}, mesh=gamut.Mesh(np.zeros((3, 2)), ([5], [0, 3], [0, 1, 2])))


@BOTH
def test_a_pyvista_mesh_goes_in_and_comes_out(tmp_path, fmt):
    pv = pytest.importorskip("pyvista")
    image = pv.ImageData(dimensions=(3, 3, 2))
    image.cell_data["pressure"], image.point_data["temperature"] = np.arange(4.0), np.arange(18.0)
    with new(tmp_path / "s.gamut", fmt) as study:
        study.add_run({"angle": 1.0, "cl": 0.1}, mesh=image)
    with gamut.open(tmp_path / "s.gamut") as study:
        out = study.mesh(row=0).to_pyvista()
    assert isinstance(out, pv.UnstructuredGrid) and set(out.celltypes) == {12}       # its voxels are hexahedra
    assert out.volume == pytest.approx(image.volume)
    np.testing.assert_array_equal(out.points, image.points)
    np.testing.assert_array_equal(out.cell_data["pressure"], np.arange(4.0))
    assert out.point_data["point_ids"].tolist() == list(range(18)) and "pressure Pa" in out.field_data["units"]
    again = gamut.Mesh(out)
    np.testing.assert_array_equal(again.cell_connectivity, gamut.Mesh(image).cell_connectivity)
    cloud = gamut.Mesh(np.zeros((4, 2)), point_data={"a": np.zeros((4, 2)), "b": np.zeros((4, 2, 2))})
    with pytest.warns(UserWarning, match="left out of the PyVista mesh.*: b"):
        flat = cloud.to_pyvista()
    assert isinstance(flat, pv.PolyData) and flat.points.shape == (4, 3) and gamut.Mesh(flat).point_data["a"].shape == (4, 2)


# --- words that a declaration does not know ----------------------------------------------


@pytest.mark.parametrize("group, given", [
    ("parameters", {"a": {"units": "1", "unit": "1"}}), ("scalars", {"y": {"units": "1", "statistics": "std"}}),
    ("labels", {"s": {"role": "group", "category": ["a"]}}), ("arrays", {"w": {"units": "1", "length": 2, "len": 2}}),
    ("fields", {"p": {"units": "Pa", "on": "cell"}}), ("coordinates", {"units": "m", "axes": 2, "dims": 2}),
    ("mesh_labels", {"z": {"at": "cell", "names": ["a"]}}),
])
def test_the_older_create_says_that_an_unknown_word_has_no_effect(tmp_path, group, given):
    asked = {"writer": "t", "parameters": {"b": "1"}, "mesh": "shared", "per": "fixed", "coordinates": {"units": "m", "axes": 2}}
    word = [k for d in (given.values() if group != "coordinates" else [given]) for k in d
            if k in ("unit", "statistics", "category", "len", "on", "dims", "names")][0]
    with pytest.warns(UserWarning, match=f"{word}.*no effect") as told:
        study = gamut.create(tmp_path / "s.gamut", **{**asked, group: given})
    assert told[0].filename == __file__
    study._abandon(remove=True)


def test_exchange_errors_are_gamut_errors_and_name_no_c_function(tmp_path):
    with exchange.new_study() as s:
        s.set_rows(ids(0, 1))
        with pytest.raises(gamut.GamutError) as e:
            s.add_typed_quantity("a b", "degree per", np.ones(2))
    assert isinstance(e.value, exchange.ExchangeError) and "gamut_exchange" not in str(e.value)


# --- what a run or column can hold is known when it is given ---------------------------------


FILL = 9.969209968386869e36                          # what netCDF writes where nothing was


def test_validate_takes_either_format(tmp_path):
    for fmt in ("gamut/1", "gamut/2"):
        path = tmp_path / f"{fmt[-1]}.gamut"
        with new(path, fmt) as study:
            study.add_run({"angle": 1.0, "cl": 0.1}, mesh=solved(1.0))
        assert gamut.validate(path).ok
    h5py = pytest.importorskip("h5py")
    with h5py.File(path, "r+") as f:
        f["cl"][0] = NAN
    report = gamut.validate(path)
    assert not report.ok and [f.path for f in report.findings] == ["quantity/cl"]
    assert exchange.identify(path) == exchange.STUDY


@BOTH
@pytest.mark.parametrize("odd", [
    {"cl": -0.5, "cl_std": -0.1}, {"cl": FILL}, {"count": 2**63 - 1}, {"count": -(2**63) + 2}, {"case": ""}, {"case": "a\nb"},
    {"case": "a" * 70000}, {"angle": float("inf")}, {"cl": float("inf")}, {"p": np.full(9, FILL)}, {"p": np.full(9, -1.0)},
    {"case": "ünï — ok"}, {"cl": 5e-324}, {"cl": "not observed", "cl_std": "failed"}, {"zone": ["a\tb"] * 8}, {"zone": [""] * 8},
    {"points": np.full((9, 3), FILL)}, {"points": np.zeros((9, 3))}, {"count": 0.5}, {"count": 3.0}, {"angle": 7},
])
def test_a_run_is_refused_when_it_is_given_or_is_in_the_file(tmp_path, fmt, odd):
    path = tmp_path / "s.gamut"
    with gamut.create(path, format=fmt, inputs={"angle": {"units": "degree", "role": "design"}, "count": {"units": "1", "dtype": "int64", "role": "design"}}, labels={"case": "group"},
                      results={"cl": "1", "cl_std": {"units": "1", "of": "cl", "statistic": "std"}, "p": {"units": "Pa", "at": "node"}},
                      mesh_labels={"zone": {"at": "cell", "categories": ["skin"]}},
                      meshes={the_mesh(fmt): {"units": "m", "varies": "points"}}, **writer(fmt)) as study:
        run = {"angle": 1.0, "count": 2, "cl": 0.5, "cl_std": 0.1, "case": "a", "p": np.ones(9), **odd}
        mesh = grid()
        mesh.cell_data = {"zone": np.array(run.pop("zone", ["skin"] * 8))}
        mesh.points = run.pop("points", mesh.points)
        try:
            study.add_run(run, mesh=mesh)
            stored = 1
        except gamut.GamutError:
            stored = 0
        mesh = grid()
        mesh.cell_data = {"zone": np.array(["skin"] * 8)}
        if "zone" not in odd or not stored:
            study.add_run({"angle": 1.0, "count": 2, "cl": 0.5, "cl_std": 0.1, "case": "a", "p": np.ones(9)}, mesh=mesh)
    assert gamut.validate(path).ok
    with gamut.open(path) as study:
        assert study.n_rows >= 1
        if stored:
            for name, value in odd.items():
                if name in ("zone", "points"):
                    continue
                got = study.values(name, rows=0)
                assert np.all(np.isnan(got)) if isinstance(value, str) and name != "case" else np.array_equal(got, value)


def test_a_column_is_refused_when_it_is_begun_or_given(tmp_path):
    path = tmp_path / "s.gamut"
    with gamut.create(path, format="gamut/2", n_rows=2) as study:
        study.add_mesh("wing", grid(), units="m")
        study.add_quantity("cl", "1", [1.0, 2.0], role="result")
        study.add_quantity("mach", "1", [0.1, 0.2], role="design")

        def never():
            raise AssertionError("asked for values")
            yield

        # A relation or role that cannot be is refused before any value is asked for.
        for what, words in (("add it first", {"of": "cd", "statistic": "std"}), ("units", {"units": "N", "of": "cl", "statistic": "std"}),
                            ("mesh", {"of": "cl", "statistic": "std", "mesh": "wing"}), ("q", {"of": "cl", "statistic": "quantile"}),
                            ("case", {"role": "time", "run_group": "case"}), ("cd", {"of": "cl", "with_respect_to": "cd"}),
                            ("role", {"role": "design", "of": "cl", "statistic": "std"})):
            refused(what, study.add_quantity, "x", words.pop("units", "1"), never(), dtype="float64", **words)
        refused("negative", study.add_quantity, "x", "1", [0.1, -0.1], of="cl", statistic="std")
        velocity = np.ones((2, 9, 3))
        velocity[1, 4, 2] = np.inf                    # in its last column, once two are written
        words = {"vector": ["x", "y", "z"], "mesh": "wing"}
        refused("in row 1", study.add_quantity, "velocity", "m s-1", velocity, **words)
        refused("velocity", study.add_quantity, "velocity_std", "m s-1", np.ones((2, 9, 3)), of="velocity", statistic="std", **words)
        study.add_quantity("velocity", "m s-1", np.where(np.isinf(velocity), 0, velocity), **words)
        refused("directions", study.add_quantity, "velocity_std", "m s-1", np.ones((2, 9, 2)), of="velocity", statistic="std",
                vector=["x", "y"], mesh="wing")
        study.add_quantity("velocity_std", "m s-1", np.ones((2, 9, 3)), of="velocity", statistic="std", **words)
        study.add_quantity("x", "1", [0.1, 0.2], of="cl", statistic="std")
    with gamut.open(path) as study:
        assert study.names("other") == ["velocity_x", "velocity_y", "velocity_z", "velocity_std_x", "velocity_std_y",
                                        "velocity_std_z", "x"]
        assert study.describe("velocity_std_y").relation.of == "velocity_y" and study.describe("x").relation.of == "cl"


# --- what is changed on the way, and what must not be -------------------------------------


@BOTH
def test_one_rule_for_the_type_of_a_number(tmp_path, fmt):
    """float64, or float32 where every value is given so; whole numbers as int64 where
    dtype says it. What would be rounded is refused."""
    kinds = {"whole": [51, 88], "mixed": [1, 2.5], "narrow": np.float32([0.1, 0.2]), "large": [2**60, 0.5]}
    with gamut.create(tmp_path / "run", format=fmt, results={k: "1" for k in kinds}, source="s", title="t") as study:
        for row in range(2):
            study.add_run({k: v[row] for k, v in kinds.items()})
        refused("whole number", study.add_run, {**{k: v[0] for k, v in kinds.items()}, "whole": 2**53 + 1})
    with gamut.open(tmp_path / "run") as study:
        got = {k: study.values(k) for k in kinds}
        assert study.describe()["source"] == "s"
    if fmt == "gamut/2":
        with gamut.create(tmp_path / "column", format=fmt, n_rows=2) as study:
            for k, v in kinds.items():
                study.add_quantity(k, "1", v)
            study.add_quantity("i", "1", np.array([1, 2]), dtype="int64")
            refused("stored as float32", study.add_quantity, "x", "1", iter([np.float32([1]), np.array([0.1])]))
            refused("beside a fraction", study.add_quantity, "x", "1", [2**53 + 1, 0.5])
            refused("float32 holds", study.add_quantity, "x", "1", [2**24 + 1, 1], dtype="float32")
            study.add_quantity("x", "1", iter([np.float32([1]), np.array([0.1])]), dtype="float32")
        with gamut.open(tmp_path / "column") as study:
            assert all(study.values(k).dtype == v.dtype for k, v in got.items()) and study.values("i").dtype == np.int64
    for k, v in got.items():
        assert v.dtype == (np.float32 if k == "narrow" else np.float64) and np.array_equal(v, kinds[k])


def test_a_float32_result_that_gamut1_cannot_widen(tmp_path):
    with gamut.create(tmp_path / "s", format="gamut/1", results={"y": "1", "z": "1"}) as study:
        study.add_run({"y": np.float32(0.5), "z": NAN})
        study.add_run({"y": NAN, "z": np.float32(0.5)})
        refused("Declare its dtype", study.add_run, {"y": 0.1, "z": 1.0})
    with gamut.open(tmp_path / "s") as study:
        assert study.values("y").dtype == np.float32 and study.values("z").dtype == np.float64
        assert study.describe()["writer"].startswith("Gamut ")


@pytest.mark.parametrize("order", [(7, 9, 7), (1, 2, 2), (0, 0, 1, 1, 0)])
@pytest.mark.parametrize("varies", ["points", "mesh"])
def test_a_shape_given_again(tmp_path, order, varies):
    with gamut.create(tmp_path / "s", format="gamut/2", meshes={"w": {"units": "m", "varies": varies}},
                      mesh_labels={"zone": {"at": "cell"}}) as study:
        def one(shape, zone=0):
            mesh = grid(moved=float(shape))
            mesh.cell_data["zone"] = np.arange(8) + zone
            return mesh
        for shape in order:
            study.add_run(mesh=one(shape), shape_id=shape)
        refused("zone" if varies == "points" else "differs", study.add_run, mesh=one(order[-1], zone=1), shape_id=order[-1])
        refused("differs", study.add_run, mesh=one(order[-1] + 0.5), shape_id=order[-1])
    with gamut.open(tmp_path / "s") as study:
        assert [study.mesh(row=k).shape_id for k in range(len(order))] == list(order)
        assert all(study.mesh(row=k).points[:, 2].max() == 2 * s for k, s in enumerate(order))


@BOTH
def test_a_refused_first_run_leaves_nothing(tmp_path, fmt):
    with new(tmp_path / "s", fmt) as study:
        refused("cl", study.add_run, {"angle": 1.0, "cl": True}, mesh=solved(1.0))
        cloud = gamut.Mesh(grid().points, point_data={"temperature": np.zeros(9)})
        refused("which has none", study.add_run, {"angle": 1.0, "cl": 1.0, "pressure": np.zeros(0)}, mesh=cloud)
        study.add_run({"angle": 1.0, "cl": 1.0}, mesh=solved(1.0, moved=2.0))
    with gamut.open(tmp_path / "s") as study:
        assert study.n_rows == 1 and study.mesh().points[:, 2].max() == 4
    with gamut.create(tmp_path / "t", results={"y": "1"}, labels={"case": "group"}, meshes={"mesh": "m"}) as study:
        with pytest.raises(gamut.GamutError):                      # refused by the file, which has the mesh by then
            study.add_run({"y": 1.0, "case": "caf\udce9"}, mesh=grid())
        study.add_run({"y": 1.0, "case": "cafe"}, mesh=grid(moved=3.0))
    with gamut.open(tmp_path / "t") as study:
        assert study.mesh().points[:, 2].max() == 6


@BOTH
def test_a_result_that_is_not_where_it_was_declared(tmp_path, fmt):
    """It is never called missing: whoever gave a reason then would lose a good result."""
    name = the_mesh(fmt)
    for declared, place in (({"units": "Pa"}, "node"), ({"units": "Pa", "at": "node"}, "cell"), ({"units": "Pa", "at": "cell"}, "node")):
        with gamut.create(tmp_path / f"{declared.get('at')}", format=fmt, results={"p": declared}, meshes={name: "m"}) as study:
            mesh = grid()
            (mesh.point_data if place == "node" else mesh.cell_data)["p"] = np.zeros(9 if place == "node" else 8)
            assert f'Declare it with "at": "{place}"' in refused("p is not where it was declared", study.add_run, mesh=mesh)
            study.add_run({"p": NAN if fmt == "gamut/1" else "failed"}, mesh=grid())


def test_what_is_refused_before_the_runs(tmp_path):
    """And not once the study is closed, when the runs are lost with it."""
    here = {"format": "gamut/2", "results": {"y": "1"}}
    for what, path, more in (("no_folder", tmp_path / "no_folder" / "s", {}),
                             ("in N", tmp_path / "s", {"results": {"y": "1", "s": {"units": "N", "of": "y", "statistic": "std"}}}),
                             ("run_group", tmp_path / "s", {"inputs": {"t": {"units": "s", "role": "time", "run_group": "run"}}}),
                             ("y_x", tmp_path / "s", {"results": {"y": {"units": "1", "at": "node", "vector": ["x"]}, "y_x": "1"},
                                                      "meshes": {"w": "m"}}),
                             ("in the order x, y, z", tmp_path / "s", {"results": {"y": {"units": "1", "at": "node", "vector": ["y", "x"]}},
                                                                       "meshes": {"w": "m"}})):
        refused(what, gamut.create, path, **{**here, **more})
    assert list(tmp_path.iterdir()) == []
    with gamut.create(tmp_path / "s", results={"u": {"units": "1", "at": "node", "vector": ["x", "z"]}}, format="gamut/2",
                      meshes={"w": "m"}) as study:
        refused("direction z", study.add_run, {"u": np.zeros((3, 2))}, mesh=gamut.Mesh(np.zeros((3, 2))))
        refused("w is missing", study.add_run, {"u": "failed"})
        refused("note", study.notes.__setitem__, "run by", 1)
        study.notes["n"] = 1
        study.add_run({"u": np.zeros((3, 2))}, mesh=gamut.Mesh(np.zeros((3, 3))))
    with gamut.open(tmp_path / "s") as study:
        assert study.notes == {"n": 1}


def test_a_study_whose_path_is_taken_goes_to_another(tmp_path, monkeypatch):
    study = gamut.create(tmp_path / "s", format="gamut/2", results={"y": "1"})
    study.add_run({"y": 1.0})
    (tmp_path / "s").write_text("mine")
    refused("s", study.close)
    study.close(tmp_path / "other")
    assert gamut.open(tmp_path / "other").values("y").tolist() == [1] and (tmp_path / "s").read_text() == "mine"
    monkeypatch.chdir(tmp_path)
    for more in ({"n_rows": 1}, {"results": {"y": "1"}}):
        (tmp_path / "away").mkdir(exist_ok=True)
        study = gamut.create(f"here{len(more)}{'n_rows' in more}", format="gamut/2", **more)
        study.add_quantity("y", "1", [1.0]) if "n_rows" in more else study.add_run({"y": 1.0})
        monkeypatch.chdir(tmp_path / "away")
        study.close()
        monkeypatch.chdir(tmp_path)
        assert (tmp_path / f"here{len(more)}{'n_rows' in more}").exists() and not list((tmp_path / "away").iterdir())


def test_an_error_in_the_block_says_what_was_saved(tmp_path, capfd):
    with pytest.raises(gamut.GamutError, match="faild"):
        with gamut.create(tmp_path / "s", format="gamut/2", results={"y": "1"}) as study:
            study.add_run({"y": 1.0})
            study.add_run({"y": 2.0})
            study.add_run({"y": "faild"})
    assert "saved with the 2 runs" in capfd.readouterr().err
    with gamut.open(tmp_path / "s") as saved:
        assert saved.values("y").tolist() == [1., 2.]


def test_empty_things(tmp_path):
    for varies in (None, "points", "mesh"):
        with gamut.create(tmp_path / f"{varies}", format="gamut/2", n_rows=0) as study:
            if varies == "points":
                refused("give at least one", study.add_mesh, "w", [], units="m", varies=varies)
                study.add_mesh("w", [grid()], units="m", varies=varies, shape_of_row=[])
            else:
                study.add_mesh("w", [] if varies else grid(), units="m", varies=varies)
            study.add_quantity("p", "Pa", np.empty((0, 9)) if varies != "mesh" else [], mesh="w")
            for name, values in (("u", np.empty((0, 9, 2))), ("v", iter([]))):
                study.add_quantity(name, "m", values, mesh="w", vector=["x", "y"])
        with gamut.open(tmp_path / f"{varies}") as study:
            assert study.n_rows == 0 and study.names("vectors") == ["u", "v"] and "p" in study.names("other")
            assert varies == "mesh" or study.values("p").shape == (0, 9) and study.values("u").shape == (0, 9, 2)
    for fmt in ("gamut/1", "gamut/2"):
        with gamut.create(tmp_path / fmt[-1], format=fmt, results={"y": "1"}) as study:
            pass
        with gamut.open(tmp_path / fmt[-1]) as study:
            assert study.values("y").shape == (0,) and "rows      0" in str(study)
        study = gamut.create(tmp_path / f"{fmt[-1]}m", format=fmt, results={"y": "1"}, meshes={the_mesh(fmt): "m"})
        refused("no runs", study.close)
        del study


def test_what_numpy_and_python_would_change(tmp_path):
    masked = np.ma.masked_array([1.0, 999.0, 3.0], [0, 1, 0])
    refused("masked", gamut.Mesh, np.zeros((3, 2)), point_data={"p": masked})
    for points in ([["1", "2"]], [[1 + 2j, 0]], [[None, 1.0]], [[2**53 + 1, 0]]):
        with pytest.raises((gamut.GamutError, TypeError)):
            gamut.Mesh(points)
    with gamut.create(tmp_path / "s", format="gamut/2", n_rows=3, axes={"f": ([1, 2], "Hz")}) as study:
        study.add_mesh("w", gamut.Mesh(np.zeros((3, 2))), units="m")
        for what, name, values, words in (("masked", "x", masked, {}), ("reason", "x", [1.0, NAN, 2.0], {"reasons": [None, "failed", None]}),
                                          ("0 to 5", "x", [1.0, 2.0, 3.0], {"reasons": [0, -1, 0]}),
                                          ("in row 2, node 1 .*reason why", "x", iter([np.zeros((2, 3)), (np.ones((1, 3)), [["", "failed", ""]])]),
                                           {"mesh": "w"})):
            with pytest.raises(gamut.GamutError, match=what):
                study.add_quantity(name, "1", values, **words)
        refused("masked", study.add_label, "z", np.ma.masked_array([1, 9, 3], [0, 1, 0]), mesh="w", at="node")
        refused("counts", study.add_mesh, "v", [grid()] * 3, units="m", varies="points", counts=([9] * 3, [8] * 3, 72))
        refused("one mesh for every row", study.add_mesh, "v", grid(), units="m", group="case")
        study.add_quantity("one", "1", iter([(1.0, ""), (NAN, "failed"), 3.0]))
        study.add_quantity("table", "1", [(1.0, 2.0), (3.0, 4.0), (5.0, 6.0)], axes="f")
        study.add_label("side", ["a", "north", "a"], categories="north")
    with gamut.open(tmp_path / "s") as study:
        assert study.reasons("one").tolist() == ["", "failed", ""] and study.values("table")[2].tolist() == [5, 6]
        assert study.describe("side").categories == ["north", "a"]
        refused("no position", study.values, "one", rows=np.array([2**64 - 1], np.uint64))
    for what, given in (("one list", {"row_ids": [[1, 2]]}), ("one list", {"n_rows": 1, "axes": {"f": ([[1.0], [2.0]], "Hz")}}),
                        ("has units", {"n_rows": 1, "axes": {"f": [0.0, 0.5]}})):
        refused(what, gamut.create, tmp_path / "t", format="gamut/2", **given)


# --- a mesh as PyVista users write it, and studies over studies --------------------------------


def test_data_is_put_on_a_mesh_as_in_pyvista(tmp_path):
    mesh = grid()
    mesh.point_data["t"] = np.zeros(9)
    refused("one value per point, 9", mesh.point_data.__setitem__, "u", np.zeros(8))
    with new(tmp_path / "s", "gamut/2") as study:
        study.add_run({"angle": 1.0, "cl": 0.1}, mesh=solved(1.0))
    with gamut.open(tmp_path / "s") as study:
        read = study.mesh(row=0)
        read.cell_data["ratio"] = read.cell_data["pressure"] / 2
        del read.point_data["temperature"]
        assert study.mesh(row=0).cell_data.keys() == {"pressure"} and list(read.cell_data) == ["pressure", "ratio"]
        kept = pickle.loads(pickle.dumps(study.mesh(row=0)))
        for thing in (study, gamut.create(tmp_path / "t", results={"y": "1"})):
            with pytest.raises(TypeError, match="cannot be copied"):
                copy.copy(thing)
            with pytest.raises(TypeError, match="cannot be pickled"):
                pickle.dumps(thing)
    assert kept.point_data["temperature"].size == 9
    kept.points = np.zeros((3000, 2))                      # other points, whose cells and data are for the old
    assert kept.n_points == 3000 and gamut.Mesh(np.zeros((3, 2))).point_ids.tolist() == [0, 1, 2]
    own = gamut.Mesh(np.zeros((3, 2)), point_ids=[4, 5, 6])
    own.points = np.zeros((3000, 2))
    with gamut.create(tmp_path / "u", format="gamut/2", n_rows=0) as study:
        refused("3 point_ids for 3000 points", study.add_mesh, "w", own, units="m")
        longer = gamut.Mesh(np.zeros((3, 2)), ([5], [0, 3], [0, 1, 2]))
        longer.celltypes = np.full(3000, 5)
        refused("cell_offsets", study.add_mesh, "w", longer, units="m")


def test_a_view_of_a_study_of_exchange(tmp_path):
    with exchange.new_study() as built:
        built.set_rows(ids(0, 1))
        view = gamut.OpenStudy(built)
        assert view.row_ids.tolist() == [0, 1]
        built.set_rows(ids(5, 9, 11))
        assert view.row_ids.tolist() == [5, 9, 11]
        built.add_quantity("y", "1", [1, 2, 3])
        assert built.values("y", row_ids=9) == 2 and built.reasons("y").tolist() == [""] * 3 and "rows      3, IDs 5" in str(built)
        built.set_text("file_id", "a")
        built.set_revision(1)
        built.create(tmp_path / "a")
    with pytest.raises(ValueError, match="released"):
        view.values("y")
    # Runs added to a study that was just opened, which says where it comes from.
    with gamut.create(tmp_path / "more", format="gamut/2", row_ids=[12]) as more:
        more.add_quantity("y", "1", [4])
    with gamut.open(tmp_path / "a") as study, gamut.open(tmp_path / "more") as more:
        assert study.create_revision(more, 2, tmp_path / "b")[0] == 1
        first = study.describe().version_id
    with gamut.open(tmp_path / "b") as study:
        first, before = study.describe().version_id, first
    with gamut.create(tmp_path / "late", format="gamut/2", row_ids=[12], computed_from_version_id=first) as late:
        late.add_quantity("z", "1", [7.0], role="result")
    with gamut.open(tmp_path / "b") as study, gamut.open(tmp_path / "late") as late:
        assert study.values("y").tolist() == [1, 2, 3, 4] and study.describe().ancestor_version_ids == [before]
        told = late.describe()
        assert told.computed_from_version_id == first and told.derived_from_version_ids == [] and told.kind == "study"
        assert study.add_results(late, 3, tmp_path / "c", missing="not observed").values == 1
    with gamut.open(tmp_path / "c") as study:
        assert study.values("z", row_ids=12) == 7
    with gamut.create(tmp_path / "corrected", format="gamut/2", results={"y": "1"}, file_id="a", revision=4, parent_revision=3,
                      derived_from_version_ids=[first]) as study:
        study.add_run({"y": 1.0})
    with gamut.open(tmp_path / "corrected") as study:
        told = study.describe()
        assert (told.file_id, told.revision, told.parent_revision, told.derived_from_version_ids) == ("a", 4, 3, [first])
    refused("gamut/2", gamut.create, tmp_path / "x", format="gamut/1", results={"y": "1"}, revision=2)


def test_open_says_why_a_gamut2_file_is_refused(tmp_path):
    h5py = pytest.importorskip("h5py")
    path = tmp_path / "s"
    for edit, what in ((lambda f: f.attrs.__setitem__("history", "x"), "history"),
                       (lambda f: f.attrs.__setitem__("format", "gamut/9"), "gamut/9")):
        path.unlink(missing_ok=True)
        with gamut.create(path, format="gamut/2", results={"y": "1"}) as study:
            study.add_run({"y": 1.0})
        with h5py.File(path, "r+") as f:
            edit(f)
        assert "expects gamut/1" not in refused(what, gamut.open, path)


def test_what_a_vector_is_as_a_whole(tmp_path):
    field = {"at": "node", "vector": ["x", "y"], "units": "m"}
    with gamut.create(tmp_path / "s", format="gamut/2", meshes={"w": "m"},
                      results={"u": {**field, "long_name": "Displacement"},
                               "s": {**field, "of": "u", "statistic": "std", "method": "m"}}) as study:
        study.add_run({"u": np.ones((9, 2)), "s": np.ones((9, 2), np.float32)}, mesh=grid())
    with gamut.open(tmp_path / "s") as study:
        assert study.describe("u").long_name == "Displacement" and study.describe("u").relation is None
        assert study.describe("s").relation.of == "u" and study.describe("s").dtype == "float32"
    # The command line reads a mesh whose points are a quantity too.
    with gamut.create(tmp_path / "p", format="gamut/2", n_rows=1, title="t") as study:
        study.add_mesh("w", grid(), units="m", positions="at")
        study.add_quantity("at", "m", np.ones((1, 9, 3)), mesh="w", vector=["x", "y", "z"])
    for more in ([], ["--json"]):
        assert cli.main(["info", str(tmp_path / "p"), *more]) == 0
    # A name that the format lets a vector share with another thing hides none of its fields. Programs of 3.0
    # wrote the magnitude of velocity so; a study of gamut.create refuses it.
    with exchange.new_study() as built:
        built.set_rows(ids(0))
        built.add_mesh("w", grid(), units="m")
        built.add_quantity("u", "1", np.ones(1))
        for c in "xy":
            built.add_quantity(f"u_{c}", "1", np.ones((1, 9)), mesh="w")
            built.set_component(f"u_{c}", "u", c)
        assert list(built.mesh(row_id=0).point_data) == ["u_x", "u_y"]
        # Its other calls take row IDs as `rows`, so a position is refused.
        refused("give row_ids", built.values, "u", rows=[0])
        refused("give row_id,", built.mesh, row=0)
    with gamut.create(tmp_path / "v", format="gamut/2", n_rows=1) as study:
        study.add_mesh("w", grid(), units="m")
        study.add_quantity("u", "m", np.ones((1, 9, 2)), mesh="w", vector=["x", "y"])
        refused('"u" is a vector of the study', study.add_quantity, "u", "1", np.ones(1))
        refused('"u" is a vector of the study', study.add_label, "u", ["a"])
        refused('"u" is a vector of the study', study.add_mesh, "u", grid(), units="m")


def test_ids_do_not_replace_a_field_in_pyvista():
    pytest.importorskip("pyvista")
    mesh = gamut.Mesh(np.zeros((3, 2)), point_data={"point_ids": [9.0, 9.0, 9.0], "side": ["é", "b", "c"]}, point_ids=[4, 5, 6])
    with pytest.warns(UserWarning) as told:
        out = mesh.to_pyvista()
    assert out.point_data["point_ids"].tolist() == [9, 9, 9] and {str(w.message).split()[0] for w in told} == {"the", "side"}


# --- a refused call leaves the study as it was, and what is accepted can be saved ---------


def quad(shift=0.0, **more):
    return gamut.Mesh(np.array([[0.0, 0], [1, 0], [0, 1], [1, 1]]) + [shift, 0], ([5, 5], [0, 3, 6], [0, 1, 2, 1, 3, 2]), **more)


@pytest.mark.parametrize("on_disk", (False, True))
def test_a_refused_column_leaves_nothing(tmp_path, on_disk):
    """Everything here is refused at another step, and the study is as it was before."""
    n = 40000 if on_disk else 2                   # from 2^20 bytes on, values are in the file at once
    line = gamut.Mesh(np.linspace(0, 1, n)[:, None])
    with gamut.create(tmp_path / "s.gamut", format="gamut/2", n_rows=4, axes={"f": 2}) as s:
        s.add_mesh("wing", line, units="m")
        s.add_quantity("p", "Pa", np.ones((4, n)), mesh="wing", role="result")
        s.add_label("run", ["a", "a", "b", "b"], role="group")
        gap = np.ones((4, n))
        gap[1, 1] = np.nan
        why = np.where(np.isnan(gap), "failed", "")
        for name, values, words in (
                ("mach", np.array([0.3, np.nan, 1, 1]), {"role": "design", "reasons": ["", "failed", "", ""]}),
                ("p", np.ones((4, n)), {"mesh": "wing"}),
                ("t", np.ones(4), {"role": "time", "run_group": "p"}),
                ("p_std", np.ones((4, n)), {"mesh": "wing", "of": "q", "statistic": "std"}),
                ("p_std", np.ones((4, n)), {"mesh": "wing", "of": "p", "statistic": "std", "units": "K"}),
                ("p_std", -np.ones((4, n)), {"mesh": "wing", "of": "p", "statistic": "std"}),
                ("u", np.ones((4, n, 2)), {"mesh": "wing", "vector": ["x", "y"]}),
                ("v", gap[..., None], {"mesh": "wing", "vector": ["x"], "reasons": why[..., None], "role": "design"}),
                ("w", np.ones((4, n, 1)), {"mesh": "wing", "vector": ["x"], "long_name": "a\nb"}),
                ("x", iter([np.ones((2, n)), np.ones((1, n))]), {"mesh": "wing"}),
                ("y", iter([np.ones((2, n)), np.where(np.isnan(gap[1:3]), np.inf, 1.0)]), {"mesh": "wing"})):
            units = words.pop("units", "Pa")
            with pytest.raises(gamut.GamutError):
                s.add_quantity(name, units, values, **words)
        for words in ({"varies": "points", "mesh": [line, quad()]}, {"varies": "mesh", "mesh": [line]},
                      {"mesh": line, "long_name": "x" * 5000}, {"mesh": line, "varies": "points", "group": "p"}):
            with pytest.raises((gamut.GamutError, TypeError)):
                s.add_mesh("tail", words.pop("mesh"), units="m", **words)
        for values, words in ((["a"], {}), (["a", "b", "c", "\x01"], {}), (["a"] * 4, {"role": "what"}),
                              (["a"] * 4, {"description": "x" * 5000}), (["a"] * n, {"mesh": "tail", "at": "node"})):
            with pytest.raises(gamut.GamutError):
                s.add_label("zone", values, **words)
        for key, value in (("mesh size", 4), ("a/b", 1), ("ok", float("nan")), ("big", "x" * (1 << 23))):
            with pytest.raises(gamut.GamutError):
                s.notes[key] = value
        s.add_quantity("u", "Pa", 2 * np.ones((4, n, 1)), mesh="wing", vector=["x"])       # the names are free
        s.add_quantity("p_std", "Pa", iter([np.ones((2, n)), np.ones((2, n))]), mesh="wing", of="p", statistic="std")
    with gamut.open(tmp_path / "s.gamut", check="all") as s:
        assert [s.names(k) for k in ("inputs", "results", "other", "labels", "meshes", "mesh_labels", "vectors")] == \
            [[], ["p"], ["u_x", "p_std"], ["run"], ["wing"], [], ["u"]]
        assert s.notes == {} and np.all(s.values("u") == 2)
    import h5py
    with h5py.File(tmp_path / "s.gamut") as f:
        assert not {"mach", "v_x", "w_x", "x", "y", "gamut_reason_v_x", "gamut_points_tail"} & set(f)


BAD = {
    "a mesh without points": lambda: ({"cl": 1.0, "s": "a"}, gamut.Mesh(np.empty((0, 2)), cell_data={"z": []}, point_data={"p": []})),
    "no mesh": lambda: ({"cl": 1.0, "s": "a"}, None),
    "a value too many": lambda: ({"cl": 1.0, "s": "a", "q": 2.0}, "own"),
    "a value too few": lambda: ({"s": "a"}, "own"),
    "a category that is no text": lambda: ({"cl": 1.0, "s": "a\x01"}, "own"),
    "a list for a number": lambda: ({"cl": [1.0, 2.0], "s": "a"}, "own"),
    "text for a number": lambda: ({"cl": "good", "s": "a"}, "own"),
    "no array at all": lambda: ({"cl": object(), "s": "a"}, "own"),
    "another zone": lambda: ({"cl": 1.0, "s": "a"}, quad(point_data={"p": np.ones(4)}, cell_data={"z": ["wall", "sky"]})),
    "a field in the cells": lambda: ({"cl": 1.0, "s": "a"}, quad(cell_data={"p": np.ones(2), "z": ["wall", "wall"]})),
}


@pytest.mark.parametrize("format", ("gamut/1", "gamut/2"))
@pytest.mark.parametrize("varies", (None, "points", "mesh"))
def test_a_refused_run_leaves_nothing(tmp_path, format, varies):
    def own(k):
        moved = 0.0 if varies is None else k
        return quad(moved, point_data={"p": k * np.ones(4)}, cell_data={"z": ["wall", "inlet"]})

    kinds = {"cl": "1", "p": {"units": "Pa", "at": "node"}}
    with gamut.create(tmp_path / "s.gamut", format=format, results=kinds, labels={"s": "status"},
                      meshes={"mesh": {"units": "m", "varies": varies}},
                      mesh_labels={"z": {"at": "cell", "categories": ["wall", "inlet"]}}) as s:
        for k in range(3):
            for what, make in BAD.items():
                values, mesh = make()
                if what == "no mesh" and varies is None and k > 0:
                    continue                      # it is needed once
                if what == "a category that is no text" and format == "gamut/1":
                    continue                      # there a category is any text
                if what == "a mesh without points" and format == "gamut/1" and varies == "mesh":
                    continue
                with pytest.raises((gamut.GamutError, TypeError)):
                    s.add_run(values, mesh=own(7.0) if isinstance(mesh, str) else mesh)
            assert s.add_run({"cl": float(k), "s": "ab"[k % 2]}, mesh=own(float(k))) == k
    with gamut.open(tmp_path / "s.gamut") as s:
        assert s.values("cl").tolist() == [0, 1, 2] and s.values("s").tolist() == ["a", "b", "a"]
        assert s.describe("s").categories == ["a", "b"]
        for k in range(3):
            m = s.mesh(row=k)
            assert m.points[0, 0] == (0 if varies is None else k) and np.all(m.point_data["p"] == k)
            assert m.cell_data["z"].tolist() == ["wall", "inlet"]


def test_a_run_that_is_accepted_can_be_saved(tmp_path):
    """What the file would refuse is refused with the run that brings it."""
    refused("direction z", gamut.create(tmp_path / "v.gamut", format="gamut/2", meshes={"w": "m"},
                                        results={"u": {"units": "1", "at": "node", "vector": ["x", "z"]}}).add_run,
            {"u": np.ones((4, 2))}, mesh=quad())


def test_the_units_of_a_mesh_are_those_declared(tmp_path):
    with gamut.create(tmp_path / "mm.gamut", format="gamut/2", results={"cl": "1"}, meshes={"w": "mm"}) as s:
        s.add_run({"cl": 1.0}, mesh=quad())
    with gamut.open(tmp_path / "mm.gamut") as s:
        wing = s.mesh("w")
    for format in ("gamut/1", "gamut/2"):
        with gamut.create(tmp_path / f"m{format[-1]}.gamut", format=format, results={"cl": "1"}, meshes={"mesh": "m"}) as s:
            refused("its points are in mm, and it is declared in m", s.add_run, {"cl": 1.0}, mesh=wing)
            metres = wing.copy()
            metres.points, metres.units = wing.points / 1000, "m"
            s.add_run({"cl": 1.0}, mesh=metres)
    with gamut.create(tmp_path / "column.gamut", format="gamut/2", n_rows=1) as s:
        refused("in mm", s.add_mesh, "w", wing, units="m")
        refused("in mm", s.add_mesh, "w", [wing], units="m", varies="mesh")
        s.add_mesh("w", metres, units="m")
    assert wing.points[1, 0] == 1 and metres.points[1, 0] == 0.001


def test_a_vector_in_parts_and_on_a_mesh_of_each_row(tmp_path):
    meshes = [quad(), gamut.Mesh([[0.0, 0], [1, 0], [0, 1]], ([5], [0, 3], [0, 1, 2]))]
    speeds = [np.arange(8.0).reshape(4, 2), 10 + np.arange(6.0).reshape(3, 2)]
    with gamut.create(tmp_path / "s.gamut", format="gamut/2", n_rows=2) as s:
        s.add_mesh("w", meshes, units="m", varies="mesh")
        s.add_mesh("f", quad(), units="m")
        refused("4 x 2", s.add_quantity, "u", "m s-1", speeds[::-1], mesh="w", vector=["x", "y"])
        why = np.full((3, 2), "", dtype=object)
        speeds[1][2, 1], why[2, 1] = np.nan, "failed"
        s.add_quantity("u", "m s-1", iter([speeds[0], (speeds[1], why)]), mesh="w", vector=["x", "y"], role="result")
        s.add_quantity("v", "m s-1", (speeds[0][None] + k for k in range(2)), mesh="f", vector=["x", "y"])
    with gamut.open(tmp_path / "s.gamut", check="all") as s:
        assert s.names("vectors") == ["u", "v"]
        for k in range(2):
            np.testing.assert_array_equal(s.values("u", rows=k), speeds[k])
            np.testing.assert_array_equal(s.values("v", rows=k), speeds[0] + k)
        assert s.reasons("u", rows=1).tolist() == [["", ""], ["", ""], ["", "failed"]]


@pytest.mark.parametrize("varies", (None, "points", "mesh"))
def test_runs_are_added_to_a_file_with_the_same_call(tmp_path, varies):
    def run(k):
        moved = 0.0 if varies is None else k
        return {"a": k, "n": int(k), "cl": np.nan if k == 3 else k, "s": f"s{k:.0f}"}, quad(
            moved, point_data={"p": np.float32(k) * np.ones(4, np.float32), "u": k * np.ones((4, 2))},
            cell_data={"z": ["wall", "inlet"]})

    path = tmp_path / "s.gamut"
    declared = {"inputs": {"a": {"units": "1", "role": "design"}, "n": {"units": "1", "dtype": "int64", "role": "design"}},
                "results": {"cl": "1", "p": {"units": "Pa", "at": "node"}, "u": {"units": "m s-1", "at": "node", "vector": ["x", "y"]}},
                "labels": {"s": "status"}, "meshes": {"mesh": {"units": "m", "varies": varies}},
                "mesh_labels": {"z": {"at": "cell", "categories": ["wall", "inlet"]}}}
    with gamut.create(path, format="gamut/1", **declared) as s:
        for k in (0.0, 1.0):
            s.add_run(run(k)[0], mesh=run(k)[1])
    with gamut.open(path, "a") as s:
        values, mesh = run(2.0)
        assert s.add_run(values, mesh=mesh) == 2
        refused("run 3: cl is missing", s.add_run, {k: v for k, v in values.items() if k != "cl"}, mesh=mesh)
        refused("16777217 is none that float32 holds", s.add_run, values, mesh=quad(
            0 if varies is None else 2.0, point_data={"p": np.full(4, 2**24 + 1), "u": np.ones((4, 2))}, cell_data={"z": ["wall", "inlet"]}))
        if varies is None:
            refused("moved", s.add_run, values, mesh=quad(1.0, point_data=mesh.point_data, cell_data=mesh.cell_data))
            values, mesh = run(3.0)
            assert s.add_run({**values, "p": mesh.point_data["p"], "u": mesh.point_data["u"]}) == 3    # the mesh is there
        else:
            assert s.add_run(run(3.0)[0], mesh=run(3.0)[1]) == 3
        refused("not both", s.add_run, values, mesh=mesh, fields={"p": np.ones(4)})
    with gamut.create(tmp_path / "whole.gamut", format="gamut/1", **declared) as s:
        for k in range(4):
            s.add_run(run(float(k))[0], mesh=run(float(k))[1])
    with gamut.open(path) as a, gamut.open(tmp_path / "whole.gamut") as b:
        assert str(a).replace("s.gamut", "whole.gamut") == str(b)
        for name in ("a", "n", "cl", "s", *([] if varies == "mesh" else ["p", "u"])):
            np.testing.assert_array_equal(a.values(name), b.values(name))
        for k in range(4):
            x, y = a.mesh(row=k), b.mesh(row=k)
            np.testing.assert_array_equal(x.points, y.points)
            np.testing.assert_array_equal(x.point_data["u"], y.point_data["u"])
    assert gamut.validate(path).ok


def test_the_earlier_and_the_present_call_add_runs_to_one_file(tmp_path):
    path = tmp_path / "s.gamut"
    with gamut.create(path, writer="t", scalars={"cl": "1"}, labels={"s": "status"}, fields={"p": "Pa"}, mesh="shared",
                      per="fixed", coordinates={"units": "m", "axes": 2}) as s:
        refused("declared by its parts", s.add_run, {"cl": 1.0, "s": "a"}, mesh=quad())
        s.set_mesh(quad().points, ([5, 5], [0, 3, 6], [0, 1, 2, 1, 3, 2]))
        s.add_run({"cl": 1.0, "s": "a"}, fields={"p": np.ones(4)})
    with gamut.open(path, "a") as s:
        s.add_run({"cl": 2.0, "s": "b"}, mesh=quad(point_data={"p": 2 * np.ones(4)}))
        s.add_run({"cl": 3.0, "s": "c"}, fields={"p": 3 * np.ones(4)})
        s.add_run({"cl": "unspecified", "s": "b", "p": 4 * np.ones(4)})
    with gamut.open(path) as s:
        assert s.values("s").tolist() == ["a", "b", "c", "b"] and s.values("p", nodes=0).tolist() == [1, 2, 3, 4]
        assert s.reasons("cl").tolist() == ["", "", "", "unspecified"]


def test_runs_stay_when_the_program_is_killed(tmp_path):
    path = tmp_path / "s.gamut"
    done = subprocess.run([sys.executable, "-c", f"""
import gamut, numpy as np, os, time
s = gamut.create({str(path)!r}, format="gamut/1", results={{"cl": "1", "p": {{"units": "Pa", "at": "node"}}}}, meshes={{"mesh": "m"}})
for k in range(3):
    s.add_run({{"cl": float(k)}}, mesh=gamut.Mesh([[0.0, 0], [1, 0]], point_data={{"p": [k, k]}}))
    time.sleep(0.3)
os._exit(9)"""], env=os.environ, timeout=60)
    assert done.returncode == 9
    with gamut.open(path) as s:
        assert s.values("cl").tolist() == [0, 1, 2] and s.values("p").tolist() == [[0, 0], [1, 1], [2, 2]]
    assert gamut.validate(path).ok
    with gamut.open(path, "a") as s:
        assert s.add_run({"cl": 3.0, "p": np.ones(2)}) == 3


def test_float32_and_float64_points_in_gamut_1(tmp_path):
    narrow = quad()
    narrow.points = narrow.points.astype(np.float32)
    for dtype, first, ok in ((None, narrow, False), (None, quad(), True), ("float64", narrow, True), ("float32", narrow, True)):
        path = tmp_path / f"{dtype}{ok}.gamut"
        with gamut.create(path, format="gamut/1", results={"cl": "1"}, meshes={"mesh": {"units": "m", "varies": "points", "dtype": dtype}}) as s:
            s.add_run({"cl": 1.0}, mesh=first)
            other = quad(0.1)
            if ok:
                s.add_run({"cl": 1.0}, mesh=other)
                s.add_run({"cl": 1.0}, mesh=narrow)
            else:
                refused("Declare the dtype of the mesh", s.add_run, {"cl": 1.0}, mesh=other)
        if ok:
            with gamut.open(path) as s:
                want = other.points.astype(np.float32) if dtype == "float32" else other.points
                np.testing.assert_array_equal(s.mesh(row=1).points, want)
    refused("float64", gamut.create, tmp_path / "x.gamut", format="gamut/2", meshes={"w": {"units": "m", "dtype": "float32"}})


def test_a_mesh_can_be_copied_and_sent_to_another_process(tmp_path):
    with gamut.create(tmp_path / "s.gamut", results={"p": {"units": "Pa", "at": "node"}}, meshes={"mesh": "m"}) as s:
        s.add_run(mesh=quad(point_data={"p": np.arange(4.0)}))
    with gamut.open(tmp_path / "s.gamut") as s:
        m = s.mesh(row=0)
        for other in (m.copy(), pickle.loads(pickle.dumps(m))):
            other.point_data["p"] = np.zeros(4)
            other.points = other.points + 1
            assert other.units == "m" and other.n_cells == 2 and np.all(other.points[0] == 1)
        assert m.point_data["p"].tolist() == [0, 1, 2, 3] and np.all(m.points[0] == 0)


def test_pyvista_and_back_is_the_same_mesh(tmp_path):
    pytest.importorskip("pyvista")
    cloud = gamut.Mesh(np.eye(3), point_data={"T": np.arange(3.0)})
    ours = quad(point_data={"T": np.arange(4.0)}, point_ids=[9, 4, 7, 1], cell_ids=[3, 8])
    for m in (cloud, ours, quad()):
        with warnings.catch_warnings():
            warnings.simplefilter("error")
            back = gamut.Mesh(m.to_pyvista())
        assert back.celltypes.tolist() == m.celltypes.tolist() and back.point_ids.tolist() == m.point_ids.tolist()
        assert back.cell_ids.tolist() == m.cell_ids.tolist() and list(back.point_data) == list(m.point_data)


def test_what_a_mistake_is_told(tmp_path):
    def study(**kw):
        return gamut.create(tmp_path / f"{next(counter)}.gamut", format="gamut/2", **kw)

    counter = iter(range(100))
    one = {"inputs": {"a": {"units": "1", "role": "design"}}}
    refused("values gives each by its name", study(**one).add_run, [1.0, 2.0])
    refused("mesh=", study(**one, meshes={"w": "m"}).add_run, {"a": 1.0}, meshes=quad())
    refused("differ in length", study(results={"r": {"units": "m", "axes": ["f"]}}, axes={"f": 2}).add_run, {"r": [1.0, [2.0]]})
    refused("category as text", study(labels={"s": "status"}).add_run, {"s": None})
    refused("with the arrays on that mesh", study(meshes={"w": "m"}, mesh_labels={"z": {"at": "cell"}}).add_run,
            {"z": ["in"]}, mesh=quad())
    refused("role of the label", study, labels={"s": ["ok", "bad"]})
    refused("units", study, axes={"f": ("Hz", [1.0, 2.0])})
    refused("three parts", study(n_rows=1).add_mesh, "w", iter([quad()]), units="m", varies="mesh", counts=([4], [2]))
    refused("by its key", study, **one, notes="hello")
    refused("gamut.open", gamut.OpenStudy, "a.gamut")
    older = gamut.create(tmp_path / "old.gamut", format="gamut/1", results={"T": "K"})
    refused("filled", older.add_run, {"T": np.ma.array(1.0, mask=True)})
    older.close()
    refused(str(tmp_path / "wing" / "support"), gamut.create, tmp_path / "wing" / "support" / "s.gamut", format="gamut/2", **one)
    with study(**one) as s:
        s.add_run({"a": 1.0})
    dst = tmp_path / "x.gamut"
    for rows in ([0], slice(0, 1)):
        said = refused("is gamut/2, and this call is for gamut/1", gamut.extract, s.path, dst, rows)
        assert "cannot write selected rows" in said and "gamut get" in said and "--rows" in said
        assert "create_revision" not in said and "repack" not in said and not dst.exists()
    refused("gamut repack", gamut.write_copy, s.path, dst)
    assert not dst.exists()
    refused("is gamut/1. All files must be gamut/2", gamut.append, s.path, older.path)
    with gamut.open(s.path, "a") as writer:
        refused("already", writer.add_run, {"a": 2.0}, row_id=0)


def test_printing_a_study_says_which_revision_it_is(tmp_path):
    def rows(first, **kw):
        with gamut.create(tmp_path / f"{first}.gamut", format="gamut/2", inputs={"a": {"units": "1", "role": "design"}}, **kw) as s:
            s.add_run({"a": 1.0}, row_id=first)
        return gamut.open(tmp_path / f"{first}.gamut")

    with rows(0, file_id="cone") as a, rows(1) as b:
        assert "identity  cone revision 1" in str(a) and "identity" not in str(b)
        exchange.open_study(a.path).create_revision(b, 2, tmp_path / "two.gamut")
    with gamut.open(tmp_path / "two.gamut") as s:
        assert "identity  cone revision 2, parent revision 1, grew from 1 earlier version" in str(s)


# --- studies that grow by files ------------------------------------------------------------


def one_run(path, row, status="converged", drag=np.float32(1), area=2, **more):
    with gamut.create(path, format="gamut/2", inputs={"a": {"units": "1", "role": "design"}}, results={"drag": "N", **more.pop("results", {})},
                      labels={"status": "status"}, constants={"area": (area, "m2")}, **more) as s:
        s.add_run({"a": 1.0, "drag": drag, "status": status}, row_id=row)
    return gamut.open(path)


def test_runs_of_the_plainest_files_join(tmp_path):
    """The first run failed, or a constant is given as a whole number: no one chose another type
    or order of categories, so none is refused."""
    whole = exchange.open_study(one_run(tmp_path / "0.gamut", 0).path)
    for k, (status, drag, area) in enumerate((("failed", "failed", 2.0), ("stalled", np.float32(3), 2), ("converged", "failed", 2),
                                              ("failed", np.float32(4), 2.0)), 1):
        with one_run(tmp_path / f"{k}.gamut", k, status, drag, area) as new:
            whole.create_revision(new, k + 1, tmp_path / f"whole{k}.gamut")
        whole = exchange.open_study(tmp_path / f"whole{k}.gamut")
    with gamut.open(tmp_path / "whole4.gamut", check="all") as s:
        assert s.values("status").tolist() == ["converged", "failed", "stalled", "converged", "failed"]
        assert s.describe("status").categories == ["converged", "failed", "stalled"] and s.describe("drag").dtype == "float32"
        np.testing.assert_array_equal(s.values("drag"), np.array([1, NAN, 3, NAN, 4], np.float32))
        assert s.reasons("drag").tolist() == ["", "failed", "", "failed", ""] and s.describe("area").dtype == "float64"
    # The other way: the study is the one without a value.
    empty = exchange.open_study(tmp_path / "1.gamut")
    empty.create_revision(one_run(tmp_path / "f.gamut", 9), 2, tmp_path / "g.gamut")
    with gamut.open(tmp_path / "g.gamut") as s:
        assert s.describe("drag").dtype == "float32" and s.values("status").tolist() == ["failed", "converged"]
    # Two types that both hold values stay refused, since one would be converted.
    with pytest.raises(gamut.GamutError, match="float32 values in the base and float64"):
        whole.create_revision(one_run(tmp_path / "h.gamut", 10, drag=0.1), 9, tmp_path / "i.gamut")


def test_zones_of_new_meshes_join_by_name(tmp_path):
    def study(row, zones):
        with gamut.create(tmp_path / f"{row}.gamut", format="gamut/2", row_ids=[row]) as s:
            s.add_mesh("w", [quad()], units="m", varies="mesh", shape_ids=[row])
            s.add_label("zone", zones, mesh="w", at="cell")
            s.add_quantity("p", "Pa", iter([np.ones(4)]), mesh="w")
        return gamut.open(tmp_path / f"{row}.gamut")

    exchange.open_study(study(0, ["wall", "inlet"]).path).create_revision(study(1, ["outlet", "wall"]), 2, tmp_path / "s.gamut")
    with gamut.open(tmp_path / "s.gamut", check="all") as s:
        assert s.describe("zone").categories == ["wall", "inlet", "outlet"]
        assert [s.values("zone", rows=k).tolist() for k in (0, 1)] == [["wall", "inlet"], ["outlet", "wall"]]


def test_late_results_join_by_name(tmp_path):
    whole = one_run(tmp_path / "a.gamut", 0)
    with gamut.create(tmp_path / "late.gamut", format="gamut/2", results={"drag": "N", "lift": "N"}, labels={"status": "status"},
                      computed_from_version_id=whole.describe().version_id) as s:
        s.add_run({"drag": "failed", "lift": 5.0, "status": "failed"}, row_id=0)
    study = exchange.open_study(whole.path)
    study.add_results(gamut.open(tmp_path / "late.gamut"), 2, tmp_path / "b.gamut", status={0: "converged"})
    with gamut.open(tmp_path / "b.gamut") as s:
        assert s.values("lift").tolist() == [5] and s.values("status").tolist() == ["converged"]


def test_a_question_says_what_a_model_leaves_out(tmp_path):
    s = exchange.new_study()
    s.add_quantity("mach", "1", np.empty(0), role="condition", lower=0.0, upper=1.0)
    s.add_quantity("cl", "1", np.empty(0), role="result")
    s.add_constant("area", "m2", np.array(2.0))
    s.add_label("material", [], role="condition", categories=["steel", "copper"])
    s.create_contract("m", 1, [exchange.Operation("o", "t", ["mach", "material"], {"cl": "cl"}, {})], tmp_path / "m.gamut")
    model = exchange.open_contract(tmp_path / "m.gamut")

    def ask(name, role="condition", constants=None, results=None, strict=False):
        with gamut.create(tmp_path / f"{name}.gamut", format="gamut/2", labels={"material": "condition"}, constants=constants,
                          inputs={"mach": {"units": "1", "role": role}} if role != "result" else None,
                          results={**({"mach": "1"} if role == "result" else {}), **(results or {})}) as q:
            q.add_run({"mach": 0.5, "material": "copper", **{k: 0.1 for k in results or {}}})
        return model.prepare_request(gamut.open(tmp_path / f"{name}.gamut"), ids(0), name + "-answer", 1, strict=strict)

    area = {"area": (2, "m2")}
    whole = ask("whole", constants=area, strict=True)
    assert whole.remarks() == [] and whole.inputs().values("material").tolist() == ["copper"]
    assert whole.inputs().row_label("material")[1] == ["steel", "copper"]
    std = {"mach_std": {"units": "1", "of": "mach", "statistic": "std"}}
    assert 'constants "area"' in ask("no_area").remarks()[0]
    refused('constants "area"', ask, "no_area2", strict=True)
    # Its relationship to mach matters even when the model computes a
    # different quantity under this name.
    for column in ("mach_std", "cl"):
        values = {column: std["mach_std"]}
        assert "how certain" in ask(column, constants=area, results=values, role="result").remarks()[0]
        refused("how certain", ask, column + "2", constants=area, results=values, role="result", strict=True)
    # What one model computed another can take, so this is told and not refused.
    assert "are results" in ask("chain", role="result", constants=area, strict=True).remarks()[0]
    regime = exchange.new_study()
    regime.set_rows(ids(0))
    regime.set_text("file_id", "found"), regime.set_revision(1)
    regime.add_quantity("mach", "1", np.ones(1), role="condition"), regime.add_constant("area", "m2", np.array(2.0))
    regime.add_label("material", ["steel"], role="result")
    assert model.prepare_request(regime, ids(0), "r", 1).remarks()[0].endswith('takes as inputs: "material"')


def test_what_only_one_side_describes(tmp_path, capfd):
    def study(name, row, words=None, **more):
        with gamut.create(tmp_path / f"{name}.gamut", format="gamut/2", results={"cp": {"units": "1", "description": words}}, **more) as s:
            s.add_run({"cp": 1.0}, row_id=row)
        return gamut.open(tmp_path / f"{name}.gamut")

    plain, told = study("plain", 0), study("told", 0, "Gauge.")
    with pytest.raises(gamut.GamutError, match='only the batch says in words what "cp" is'):
        exchange.open_study(plain.path).create_revision(study("new", 1, "Gauge."), 2, tmp_path / "a.gamut")
    late = study("late", 0, computed_from_version_id=told.describe().version_id)
    capfd.readouterr()
    exchange.open_study(told.path).add_results(late, 2, tmp_path / "b.gamut")
    assert 'only the base says in words what "cp" is; this now covers the results too' in capfd.readouterr().err


def test_what_one_file_alone_says_is_told(tmp_path, capfd):
    """Long names, descriptions and the free note, of all that two files share, in one remark for each side."""
    def study(name, row, cl, words=None, note=None):
        with exchange.new_study() as s:
            s.set_rows(np.array([row]))
            s.add_quantity("a", "1", np.ones(1), role="condition")
            for k, v in (("cp", 1.0), ("cl", cl)):
                s.add_typed_quantity(k, "1", np.array([np.nan if v is None else v]), reasons=np.array([2], np.uint8) if v is None else None)
            if words:
                s.set_description("a", words), s.set_long_name("cp", f"{words} cp"), s.set_long_name("cl", f"{words} cl")
            if note:
                s.set_text("note", note)
            s.create(tmp_path / name)
        capfd.readouterr()
        return exchange.open_study(tmp_path / name)

    def told():
        return [line for line in capfd.readouterr().err.splitlines() if "only the" in line or "does not have" in line]

    names = 'says in words what "a", "cp" and "cl" are; this now covers'
    full, plain = study("full", 0, None, "Gauge", "All pressures are gauge."), study("plain", 0, None)
    full.create_revision(study("new", 1, 2.0), 2, tmp_path / "a")
    first, second = told()
    assert 'does not have the note "All pressures are gauge.", so the study\'s now covers what it adds too' in first and "notes=" not in first
    assert f"only the base {names} the rows of the batch too" in second
    late = {"assume_same_study": True}
    full.add_results(study("late", 0, 2.0), 2, tmp_path / "b", **late)
    first, second = told()
    assert "the note" in first and f"only the base {names} the results too" in second
    plain.add_results(study("late2", 0, 2.0, "Gauge"), 2, tmp_path / "c", **late)
    assert [f"only the results file {names} what the base holds too" in line for line in told()] == [True]
    with gamut.open(tmp_path / "c") as s:
        assert s.describe("cl").long_name == "Gauge cl"
    for other, match in ((study("late3", 0, 2.0, "Absolute"), "another"), (study("late4", 0, 2.0, note="Absolute."), "note of their own")):
        with pytest.raises(gamut.GamutError, match=match):
            full.add_results(other, 2, tmp_path / "d", **late)


def test_a_result_of_the_query_under_the_name_of_the_models(tmp_path):
    """It does not enter the answer, so it is told and never refused."""
    s = exchange.new_study()
    s.add_quantity("a", "1", np.empty(0)), s.declare_input("a", "condition", (0.0, 5.0)), s.add_quantity("cl", "1", np.empty(0))
    s.set_text("note", "All pressures\nare gauge.")
    s.create_contract("bare", 1, [exchange.Operation("o", "t", ["a"], {"cl": "cl"}, {})], tmp_path / "bare")
    s.set_description("cl", "Positive up.")
    s.create_contract("m", 1, [exchange.Operation("o", "t", ["a"], {"cl": "cl"}, {})], tmp_path / "m")
    m = exchange.open_contract(tmp_path / "m")

    def remarks(name, model=m, **cl):
        with gamut.create(tmp_path / name, format="gamut/2", inputs={"a": {"units": "1", "role": "condition"}}, results={"cl": cl}) as q:
            q.add_run({"a": 1.0, "cl": 2.0})
        return model.prepare_request(exchange.open_study(tmp_path / name), np.array([0]), "r", 1, strict=True).remarks()

    note = 'the model has the note "All pressures are gauge."; the prediction does not have it'
    bare = exchange.open_contract(tmp_path / "bare")
    assert remarks("same", units="1", description="Positive up.") == remarks("neither", bare, units="1") == [note]
    assert remarks("plain", units="1") == ['only the model gives "cl" the description "Positive up."', note]
    assert remarks("shown", bare, units="1", description="Positive down.") == [
        'only the query gives "cl" the description "Positive down."', note]
    for name, cl, how in (("units", {"units": "N", "description": "Positive up."}, 'units "N" in the query and "1" in the model'),
                          ("words", {"units": "1", "description": "Positive down."}, 'with the description "Positive down." and not "Positive up."')):
        assert remarks(name, **cl) == [f'the query and the model describe their results differently: "cl" ({how})', note]


def test_query_and_model_units_follow_their_own_component_names(tmp_path):
    for n, name, units in [(0, "predicted", "N"), (1, "measured", "mN")]:
        with exchange.new_study() as s:
            s.set_rows(np.arange(n))
            s.add_frame("body", "z up")
            s.add_quantity("flow", "L s-1", np.ones(n), role="condition", lower=0., upper=5.)
            s.add_quantity(name, units, np.ones(n), role="result")
            s.set_frame_component(name, "force", "body", "z")
            if n == 0:
                op = exchange.Operation("fit", "example/curve", ["flow"], {name: "force"})
                s.create_contract("curve", 1, [op], tmp_path / "model")
            else:
                s.set_text("file_id", "bench")
                s.set_revision(1)
                s.create(tmp_path / "query")
    with exchange.open_contract(tmp_path / "model") as model, exchange.open_study(tmp_path / "query") as study:
        with model.prepare_request(study, np.array([0]), "answer", 1, strict=True) as request:
            remark, = request.remarks()
            assert '"measured" in the query and "predicted" in the model' in remark
            assert 'units "mN" in the query and "N" in the model' in remark


def test_a_measurement_and_a_fit_can_report_different_uncertainties(tmp_path):
    """The same statistic and units do not imply the same method."""
    def declare(s, rows, method):
        s.set_rows(np.arange(rows, dtype=np.int64))
        s.add_quantity("flow", "L s-1", np.ones(rows), role="condition", lower=0., upper=5.)
        s.add_quantity("drop", "kPa", np.ones(rows), role="result")
        s.add_quantity("spread", "kPa", np.ones(rows), role="result",
                       of="drop", statistic="std", method=method)

    with exchange.new_study() as layout:
        declare(layout, 0, "Coefficient covariance")
        operation = exchange.Operation("fit", "example/curve", ["flow"], {"drop": "mean", "spread": "sigma"})
        layout.create_contract("curve", 1, [operation], tmp_path / "model")
    with exchange.new_study() as query:
        declare(query, 1, "Instrument calibration")
        query.set_text("file_id", "measurements")
        query.set_revision(1)
        query.create(tmp_path / "query")
    with exchange.open_contract(tmp_path / "model") as model, exchange.open_study(tmp_path / "query") as study:
        with model.prepare_request(study, np.array([0]), "answer", 1, strict=True) as request:
            remark, = request.remarks()
            assert '"spread"' in remark and "standard deviation" in remark
            assert '"Instrument calibration" in the query' in remark
            assert '"Coefficient covariance" in the model' in remark


def test_a_join_identifies_the_conflicting_methods(tmp_path):
    paths = [tmp_path / name for name in ("lab", "other")]
    for i, (path, method) in enumerate(zip(paths, ["Repeatability", "Instrument calibration"])):
        with exchange.new_study() as s:
            s.set_rows(np.array([i]))
            s.add_quantity("p", "Pa", [1.])
            s.add_quantity("spread", "Pa", [.1], of="p", statistic="std", method=method)
            s.create(path)
    with pytest.raises(gamut.GamutError) as error:
        gamut.append(*paths)
    assert '"Repeatability" in the base' in str(error.value)
    assert '"Instrument calibration" in the batch' in str(error.value)


@pytest.mark.parametrize("declaration, original", [("method", "from the batch mean"),
                                                    ("frame", "from the batch mean"),
                                                    ("frame", "gamut_same")])
def test_late_results_preserve_the_producers_words_in_a_refusal(tmp_path, declaration, original):
    with exchange.new_study() as base, exchange.new_study() as late:
        for s, words in ((base, original), (late, "from the results mean")):
            s.set_rows(np.array([1]))
            s.add_quantity("p", "Pa", [1.])
            if declaration == "method":
                s.add_quantity("spread", "Pa", [.1], of="p", statistic="std", method=words)
            else:
                s.add_frame("reference", words)
        base.set_text("file_id", "lab")
        base.set_revision(1)
        with pytest.raises(gamut.GamutError) as error:
            base.add_results(late, 2, tmp_path / "combined", assume_same_study=True)
        assert error.value.rule == "R3"
        assert f'"{original}" in the base' in str(error.value)
        assert '"from the results mean" in the results' in str(error.value)
        assert not (tmp_path / "combined").exists()


def test_an_input_of_the_query_that_the_model_computes(tmp_path):
    """The answers are not for the query's value of it."""
    s = exchange.new_study()
    s.add_quantity("a", "1", np.empty(0)), s.declare_input("a", "condition", (0.0, 5.0))
    s.add_quantity("q", "Pa", np.empty(0)), s.add_quantity("cl", "1", np.empty(0))
    s.create_contract("m", 1, [exchange.Operation("o", "t", ["a"], {"q": "q", "cl": "cl"}, {})], tmp_path / "m")
    m, one, rows = exchange.open_contract(tmp_path / "m"), {"units": "1", "role": "condition"}, np.array([0])

    def query(name, run, **declared):
        with gamut.create(tmp_path / name, format="gamut/2", **{"inputs": {"a": one}, **declared}) as q:
            q.add_run({"a": 1.0, **run})
        return exchange.open_study(tmp_path / name)

    for q in (query("input", {"q": 9000.0}, inputs={"a": one, "q": {"units": "Pa", "role": "condition"}}),
              query("constant", {}, constants={"q": (9000.0, "Pa")})):
        assert m.prepare_request(q, rows, "r", 1).remarks() == [
            'the query gives as inputs or constants what the model computes itself, so its values are not used: "q"']
        with pytest.raises(gamut.GamutError, match="what the model computes itself") as e:
            m.prepare_request(q, rows, "r", 1, strict=True)
        assert e.value.rule == "P2"
    # A result of the query is there to be compared.
    assert m.prepare_request(query("result", {"q": 9000.0}, results={"q": "Pa"}), rows, "r", 1, strict=True).remarks() == []


def test_a_call_that_is_elsewhere_says_where(tmp_path):
    with gamut.create(tmp_path / "s.gamut", format="gamut/2", results={"p": {"units": "Pa", "at": "node"}}, meshes={"w": "m"}) as s:
        for name, says in (("values", "close it, and gamut.open"), ("add_runs", "add_run"), ("nothing", "no attribute 'nothing'")):
            with pytest.raises(AttributeError, match=says):
                getattr(s, name)
        assert not hasattr(s, "values")
        s.add_run(mesh=quad(point_data={"p": np.zeros(4)}))
    with gamut.open(tmp_path / "s.gamut") as s:
        for name, says in (("add_run", "create_revision"), ("select", "values"), ("row_count", "n_rows"), ("other", "'other'")):
            with pytest.raises(AttributeError, match=says):
                getattr(s, name)
        refused("already", gamut.OpenStudy, s)
        m = s.mesh(row=0)
        with pytest.raises(KeyError, match="it is in point_data"):
            m.cell_data["p"]
        with pytest.raises(KeyError, match="there are p"):
            m.point_data["q"]


def test_a_joined_file_says_where_all_its_runs_come_from(tmp_path):
    def study(name, row, **words):
        with gamut.create(tmp_path / f"{name}.gamut", format="gamut/2", results={"cl": "1"}, **words) as s:
            s.add_run({"cl": float(row)}, row_id=row)
        return gamut.open(tmp_path / f"{name}.gamut")

    a = study("a", 0, source="solver A", license="CC0")
    a.create_revision(study("same", 1, source="solver A"), 2, tmp_path / "1.gamut")       # it says the same or nothing
    with gamut.open(tmp_path / "1.gamut") as s:
        assert (s.describe().source, s.describe().license) == ("solver A", "CC0")
    b = study("b", 2, source="solver B", title="Night two")
    refused('the title of the study is none and that of the file added to it "Night two"', a.create_revision, b, 2, tmp_path / "2.gamut")
    says = refused('"solver A" and that of the file added to it "solver B"', a.create_revision, b, 2, tmp_path / "2.gamut",
                   title="Two nights")
    assert 'source="' in says and not (tmp_path / "2.gamut").exists()
    a.create_revision(b, 2, tmp_path / "2.gamut", title="Two nights", source="solver A for run 0, solver B for 2")
    with gamut.open(tmp_path / "2.gamut") as s:
        d = s.describe()
        assert (d.title, d.source, d.license) == ("Two nights", "solver A for run 0, solver B for 2", "CC0")
    late = study("late", 0, source="solver C", computed_from_version_id=a.describe().version_id)
    refused("solver C", a.add_results, late, 2, tmp_path / "3.gamut")
    a.add_results(late, 2, tmp_path / "3.gamut", source="solver A, checked with C")
    with gamut.open(tmp_path / "3.gamut") as s:
        assert s.describe().source == "solver A, checked with C"


def test_a_gamut_1_study_says_that_it_has_no_revisions(tmp_path, capfd):
    def study(name, source):
        with gamut.create(tmp_path / name, format="gamut/1", results={"cl": "1"}, source=source) as s:
            s.add_run({"cl": 1.0})
        return gamut.open(tmp_path / name)

    a, b = study("a.gamut", "solver A"), study("b.gamut", "solver B")
    for method in (a.create_revision, a.add_results):
        lines = ["stale"]
        refused("is a gamut/1 study, which has no revisions", method, b, 2, tmp_path / "c.gamut", remarks=lines)
        assert not lines
    with exchange.new_study() as s:
        refused("(a gamut/1 study)", s.create_revision, b, 2, tmp_path / "c.gamut")
    assert a.names(kind="results") == a.names("results") == ["cl"]
    a.close(), b.close()
    capfd.readouterr()
    gamut.append(tmp_path / "a.gamut", tmp_path / "b.gamut")
    said = capfd.readouterr().err
    assert 'b.gamut", "solver B", is not in' in said and "these are not in" not in said
    with gamut.create(tmp_path / "silent.gamut", format="gamut/1", results={"cl": "1"}) as s:
        s.add_run({"cl": 1.0})
    gamut.append(tmp_path / "a.gamut", tmp_path / "silent.gamut")
    assert 'silent.gamut" does not say where its runs come from' in capfd.readouterr().err
    for name, more in (("c.gamut", {"title": "T", "notes": {"k": 1, "same": "x"}}), ("d.gamut", {"title": "U", "notes": {"k": 2, "same": "x"}})):
        with gamut.create(tmp_path / name, format="gamut/1", results={"cl": "1"}, **more) as s:
            s.add_run({"cl": 1.0})
    gamut.append(tmp_path / "c.gamut", tmp_path / "d.gamut")
    assert 'which has its own or none: title, note "k". Its notes can be changed' in capfd.readouterr().err


@BOTH
def test_a_category_that_nobody_listed_is_said(tmp_path, fmt):
    with gamut.create(tmp_path / "s.gamut", format=fmt, results={"cl": "1"},
                      labels={"status": {"role": "status", "categories": ["converged", "failed"]}, "shape": {"categories": ["a"]}, "tool": "categorical"}) as s:
        with warnings.catch_warnings():
            warnings.simplefilter("error")
            s.add_run({"cl": 1.0, "status": "converged", "shape": "a", "tool": "x"})
        with pytest.warns(UserWarning, match='"convergd" was not among its categories, "converged" and "failed", and is one now'):
            s.add_run({"cl": 1.0, "status": "convergd", "shape": "a", "tool": "y"})
    with gamut.open(tmp_path / "s.gamut") as s:
        assert s.values("status").tolist() == ["converged", "convergd"]
        with pytest.raises(TypeError, match=r"values\('cl'\)"):
            s["cl"]
        with pytest.raises(AttributeError, match=r"its values are values\('cl'\)"):
            s.cl


def test_a_mesh_that_moved_says_where(tmp_path):
    s = gamut.create(tmp_path / "s.gamut", results={"cl": "1"}, meshes={"mesh": "m"})
    s.add_run({"cl": 1.0}, mesh=quad())
    other = quad()
    other.points[2] += [3e-7, 4e-7]
    assert "point 2 by 5" in refused("moved", s.add_run, {"cl": 1.0}, mesh=other)
    s.close()
    with gamut.open(tmp_path / "s.gamut") as s:
        refused("mesh(row=0)", s.mesh, 0)


def test_values_and_their_reasons_as_a_pair(tmp_path):
    with gamut.create(tmp_path / "s.gamut", format="gamut/2", n_rows=2) as s:
        s.add_quantity("cl", "1", (np.array([1.0, NAN]), ["", "failed"]), role="result")
    with gamut.open(tmp_path / "s.gamut") as s:
        assert s.reasons("cl").tolist() == ["", "failed"]


def test_an_input_or_result_that_the_two_files_declare_differently(tmp_path):
    def study(name, row, **alpha):
        with gamut.create(tmp_path / f"{name}.gamut", format="gamut/2", inputs={"alpha": {"units": "1", **alpha}},
                          results={"cl": "1"}) as s:
            s.add_run({"alpha": 1.0, "cl": float(row)}, row_id=row)
        return gamut.open(tmp_path / f"{name}.gamut")

    a = study("a", 0, role="design")
    says = refused("alpha", a.create_revision, study("b", 1, role="condition"), 2, tmp_path / "2.gamut")
    assert 'has the input role "design" in the base and the input role "condition" in the batch' in says
    says = refused("limits only in the batch", a.create_revision, study("c", 1, role="design", lower=0, upper=2), 2, tmp_path / "2.gamut")


def test_late_results_with_another_status_say_that_the_old_one_stays(tmp_path, capfd):
    def study(name, cl, status, **origin):
        with gamut.create(tmp_path / f"{name}.gamut", format="gamut/2", results={"cl": "1"},
                          labels={"st": {"role": "status", "categories": ["failed", "converged"]}}, **origin) as s:
            s.add_run({"cl": cl, "st": status}, row_id=7)
        return gamut.open(tmp_path / f"{name}.gamut")

    a = study("a", "failed", "failed")
    b = study("b", 0.5, "converged", computed_from_version_id=a.describe().version_id)
    capfd.readouterr()
    a.add_results(b, 2, tmp_path / "2.gamut")
    assert 'row ID 7 is "converged" in the results and "failed" in the base, and stays so' in capfd.readouterr().err
    a.add_results(b, 2, tmp_path / "3.gamut", status={7: "converged"})
    assert "stays so" not in capfd.readouterr().err


def test_a_type_that_changes_as_there_was_no_value_is_said(tmp_path, capfd):
    def study(row, dtype, value):
        with gamut.create(tmp_path / f"{row}.gamut", format="gamut/2", results={"r": {"units": "1", "dtype": dtype}}) as s:
            s.add_run({"r": value}, row_id=row)
        return gamut.open(tmp_path / f"{row}.gamut")

    study(1, "float64", "failed").create_revision(study(2, "float32", 0.5), 2, tmp_path / "r.gamut")
    assert "stores it as float64; the new file stores it as float32" in capfd.readouterr().err


def test_what_would_be_changed_is_refused(tmp_path):
    big = 2**53 + 1
    refused("float64", gamut.create, tmp_path / "a", format="gamut/2", axes={"k": ([1, big], "1")}, results={"cl": "1"})
    refused("upper", gamut.create, tmp_path / "a", format="gamut/2",
            inputs={"n": {"units": "1", "dtype": "int64", "lower": 0, "upper": big, "role": "design"}})
    for fmt in ("gamut/1", "gamut/2"):
        def notes():
            with gamut.create(tmp_path / "n", format=fmt, notes={"converged": True}, results={"cl": "1"}) as s:
                s.add_run({"cl": 1.0})
        refused("a note is text or a number", notes)
    s = gamut.create(tmp_path / "s", format="gamut/2", n_rows=6)
    refused("one list", s.add_label, "case", np.array([["a", "b", "c"], ["d", "e", "f"]]))
    refused("one list", s.add_label, "case", [True, 2, 3, 4, 5, 6])
    s = gamut.create(tmp_path / "c", inputs={"a": {"units": "1", "role": "design"}}, constants={"area": (2.0, "m2")})
    refused("area is a constant of the study", s.add_run, {"a": 1.0, "area": 2.0})


def test_add_mesh_names_the_arrays_that_it_leaves_out(tmp_path):
    s = gamut.create(tmp_path / "s", format="gamut/2", n_rows=1)
    with pytest.warns(UserWarning, match="not the arrays on it, which are p"):
        s.add_mesh("mesh", quad(point_data={"p": np.ones(4)}), units="m")


def test_a_study_that_is_released_while_a_quantity_is_added():
    s = exchange.new_study()
    s.set_rows(ids(0, 1, 2))

    def parts():
        yield np.zeros(1)
        s.release()
        yield np.zeros(2)

    with pytest.raises(ValueError, match="released"):
        s.add_quantity("f", "1", parts(), role="result")


def test_a_gamut_1_file_that_is_removed_or_has_many_categories(tmp_path):
    p = tmp_path / "a.gamut"
    s = gamut.create(p, format="gamut/1", inputs={"a": {"units": "1", "role": "design"}})
    s.add_run({"a": 1.0})
    if sys.platform != "win32":
        os.remove(p)
        refused("no longer there", s.add_run, {"a": 2.0})
        with pytest.raises(gamut.GamutError, match="no longer there"):
            s.close()
    # The points of a mesh that the file rounds are those of the same mesh again.
    m = gamut.Mesh(np.array([[0.0, 0.1], [0.2, 0.3]]))
    with gamut.create(tmp_path / "m", format="gamut/1", inputs={"a": {"units": "1", "role": "design"}}, meshes={"mesh": {"units": "m", "dtype": "float32"}}) as s:
        s.add_run({"a": 1}, mesh=m)
    with gamut.open(tmp_path / "m", "a") as s:
        s.add_run({"a": 2}, mesh=m)


@pytest.mark.skipif(sys.platform == "win32", reason="limits a process's file size")
def test_a_write_that_fails_leaves_the_runs_before(tmp_path):
    p = tmp_path / "full.gamut"
    script = f"""
import resource, signal, numpy as np, gamut
signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
s = gamut.create({str(p)!r}, format="gamut/1", results={{"p": {{"units": "1", "axes": ["k"]}}}}, axes={{"k": 20000}})
s.add_run({{"p": np.random.rand(20000)}})
resource.setrlimit(resource.RLIMIT_FSIZE, (300_000, 300_000))
for _ in range(9): s.add_run({{"p": np.random.rand(20000)}})
"""
    script = script.replace(', "axes": ["k"]', ', "at": "node"').replace(', axes={"k": 20000}', ', meshes={"mesh": "m"}').replace(
        's.add_run({"p"', 's.add_run(mesh=gamut.Mesh(np.arange(60000.0).reshape(-1, 3)), values={"p"', 1)
    done = subprocess.run([sys.executable, "-c", script], capture_output=True, text=True, env=dict(os.environ))
    assert "keeps the runs that were added before" in done.stderr, done.stderr
    with gamut.open(p) as s:
        n = s.n_rows
        assert 1 <= n < 9 and s.values("p").shape == (n, 20000)
        assert not [f for f in gamut.validate(p).findings if f.rule != "W12"]
    with gamut.open(p, "a") as s:
        s.add_run({"p": np.ones(20000)})
    with gamut.open(p) as s:
        assert s.n_rows == n + 1
    assert not gamut.validate(p).findings


def test_what_printing_leaves_out_is_named(tmp_path):
    with gamut.create(tmp_path / "s.gamut", format="gamut/2", notes={"tunnel": "A"},
                      inputs={"alpha": {"units": "degree", "role": "condition", "description": "geometric"}},
                      labels={"model": {"role": "condition"}, "kind": {"role": "result"}},
                      results={"cl": {"units": "1", "description": "wind axes"}, "cd": "1"}) as s:
        s.add_run({"alpha": 1.0, "model": "sa", "kind": "steady", "cl": "failed", "cd": 1.0})
    with gamut.open(tmp_path / "s.gamut") as s:
        assert str(s).splitlines()[-1].split(maxsplit=1) == ["also", "2 descriptions, missing values in cl"]
        assert s.names("inputs") == ["alpha", "model"] and s.names("labels") == ["model", "kind"]
        assert str(s).count("model ") == 1


def test_shapes_have_the_ids_of_their_runs(tmp_path):
    def study(name, rows):
        with gamut.create(tmp_path / f"{name}.gamut", format="gamut/2", meshes={"mesh": {"units": "m", "varies": "points"}}) as s:
            for k in rows:
                s.add_run(mesh=quad(k), row_id=k)
        return gamut.open(tmp_path / f"{name}.gamut")

    a = study("a", (1, 2))
    a.create_revision(study("b", (7, 9)), 2, tmp_path / "c.gamut")
    with gamut.open(tmp_path / "c.gamut") as s:
        assert [s.mesh(row=k).shape_id for k in range(4)] == [1, 2, 7, 9]
        assert (s.mesh(row=3).points == quad(9).points).all()


def test_adding_with_a_mesh_or_without_one_has_the_same_rules(tmp_path, capfd):
    p = tmp_path / "s.gamut"
    with gamut.create(p, format="gamut/1", results={"cl": {"units": "1", "dtype": "float32"}, "cd": "1", "e": {"units": "1", "of": "cd", "statistic": "std"}},
                      labels={"ok": {"categories": ["True", "False"]}}, meshes={"mesh": "m"}) as s:
        s.add_run({"cl": 1.0, "cd": 1.0, "e": 0.0, "ok": "True"}, mesh=quad())
    given = {"cd": 1.0, "e": 0.0, "ok": False}
    with gamut.open(p, "a") as s:
        for more in ({}, {"mesh": quad()}):
            refused("16777217 is none that float32 holds", s.add_run, {**given, "cl": 2**24 + 1}, **more)
            with warnings.catch_warnings():
                warnings.simplefilter("ignore")
                s.add_run({**given, "cl": 0.1}, **more)       # rounded, and said
        assert "cl is float32 in the file, so its float64 values are rounded" in capfd.readouterr().err
        s.add_run({"cl": 1.0, "e": -1.0, "ok": True})
        s.add_run({"cl": 1.0, "e": -1.0, "ok": True})
        said = capfd.readouterr().err
        assert said.count("cd was not given") == said.count("given a negative value") == 1
    with gamut.open(p) as s:
        assert s.values("cl")[1] == s.values("cl")[2] == np.float32(0.1)
        assert s.values("ok").tolist() == ["True", "False", "False", "True", "True"] and s.categories("ok") == ["True", "False"]


def test_runs_added_to_a_file_with_a_mesh_and_no_runs(tmp_path):
    p = tmp_path / "e.gamut"
    with gamut.create(p, writer="t", scalars={"cl": "1"}, mesh="shared", per="fixed", coordinates={"units": "m", "axes": 2}) as s:
        s.set_mesh(quad().points, ([5, 5], [0, 3, 6], [0, 1, 2, 1, 3, 2]))
    with gamut.open(p, "a") as s:
        refused("moved", s.add_run, {"cl": 1.0}, mesh=quad(7))
        s.add_run({"cl": 1.0}, mesh=quad())
    p = tmp_path / "f.gamut"
    with gamut.create(p, writer="t", scalars={"cl": "1"}, mesh="shared", per="run", coordinates={"units": "m", "axes": 2}) as s:
        s.set_mesh(cells=([5, 5], [0, 3, 6], [0, 1, 2, 1, 3, 2]), n_nodes=4)
    with gamut.open(p, "a") as s:
        refused("other points or cells", s.add_run, {"cl": 1.0}, mesh=gamut.Mesh(quad().points, ([5], [0, 3], [0, 1, 2])))
        s.add_run({"cl": 1.0}, mesh=quad(7))
    with gamut.open(p) as s:
        assert (s.mesh(row=0).points == quad(7).points).all()


def test_a_generator_that_moves_one_mesh(tmp_path):
    def shapes():
        m = quad(point_data={"p": np.ones(4)})
        for x in (0.0, 1.0, 2.0):
            m.points = quad(x).points
            yield m

    for varies in ("mesh", "points"):
        with gamut.create(tmp_path / varies, format="gamut/2", n_rows=3) as s, pytest.warns(UserWarning, match="which are p"):
            s.add_mesh("w", shapes(), units="m", varies=varies)
        with gamut.open(tmp_path / varies) as s:
            assert [s.mesh(row=k).points[0, 0] for k in range(3)] == [0, 1, 2]


def test_two_meshes_of_which_one_has_its_labels_once(tmp_path):
    zones = {"z": ["wall", "wall"]}
    with gamut.create(tmp_path / "s", format="gamut/2", meshes={"a": {"units": "m", "varies": "mesh"}, "b": {"units": "m", "varies": "points"}},
                      mesh_labels={"z": {"mesh": "b", "at": "cell", "categories": ["wall"]}}) as s:
        s.add_run(meshes={"a": quad(), "b": quad(cell_data=zones)}, shape_id={"a": 7, "b": 0})
        s.add_run(meshes={"a": quad(1), "b": quad(1)}, shape_id={"a": 8, "b": 1})
        s.add_run(meshes={"a": quad(), "b": quad(2)}, shape_id={"a": 7, "b": 2})         # a shape again beside another mesh
    with gamut.open(tmp_path / "s") as s:
        assert [s.mesh("a", row=k).points[0, 0] for k in range(3)] == [0, 1, 0] and s.values("z").tolist() == ["wall", "wall"]


def test_closing_in_the_middle_of_a_run_writes_those_before(tmp_path):
    s = gamut.create(tmp_path / "s", format="gamut/2", results={"cl": "1", "cd": "1"})
    s.add_run({"cl": 1.0, "cd": 1.0})

    class Closes(dict):                          # as a handler of SIGTERM would, between two calls of the core
        def items(self):
            yield "cl", 2.0
            s.close()
            yield "cd", 2.0

    with pytest.raises(gamut.GamutError, match="is closed"):
        s.add_run(Closes(cl=2.0, cd=2.0))
    with gamut.open(tmp_path / "s") as r:
        assert r.values("cl").tolist() == [1.0]


def test_a_note_that_is_refused_is_refused_alone(tmp_path):
    s = gamut.create(tmp_path / "s", results={"cl": "1"})
    refused("mesh/size", s.notes.__setitem__, "mesh/size", 1)
    s.add_run({"cl": 1.0})
    s.close()
    with gamut.open(tmp_path / "s") as r:
        assert r.notes == {} and r.n_rows == 1


def test_the_units_of_an_array_on_a_mesh_of_a_study(tmp_path):
    def study(name, units, mesh):
        with gamut.create(tmp_path / name, format="gamut/2", results={"p": {"units": units, "at": "node"}}, meshes={"w": "m"}) as s:
            s.add_run(mesh=mesh)
        with gamut.open(tmp_path / name) as s:
            m = s.mesh(row=0)
            m.point_data["p"]
            return m

    m = study("a", "kPa", quad(point_data={"p": np.ones(4)}))
    refused("p is in kPa on the mesh, and is declared in Pa", study, "b", "Pa", m)
    m.point_data["p"] = 1000 * m.point_data["p"]
    assert study("c", "Pa", m).point_data["p"].tolist() == [1000.0] * 4


def test_adding_to_a_study_while_a_mesh_is_begun():
    from gamut import _lib, _new
    s = exchange.new_study()
    s.set_rows(ids(0))
    adder = _new.Added(s)
    with pytest.raises(ZeroDivisionError):
        def shapes():
            s.add_constant("area", "m2", np.array(2.0))
            yield quad()
            1 / 0
        adder.add_mesh("w", shapes(), units="m", varies="points", shape_of_row=[0], shape_ids=[0, 1])
    assert s.names(exchange.QUANTITIES) == ["area"]


def test_what_the_earlier_form_took_goes_on(tmp_path):
    for k, compression in enumerate((None, "6", 10)):
        with pytest.warns(UserWarning, match="compression"):
            gamut.create(tmp_path / str(k), writer="t", scalars={"cl": "1"}, compression=compression).close()
    gamut.create(tmp_path / "l", writer="t", arrays={"t": {"units": "K", "length": "2"}}).close()
    with pytest.warns(UserWarning, match="threads"):
        gamut.open(tmp_path / "l", "a", threads=4).close()


def test_a_vector_whose_fields_have_names_of_their_own(tmp_path):
    p = tmp_path / "s.gamut"
    with gamut.create(p, writer="t", fields={c: {"units": "m s-1", "at": "node", "vector": "velocity", "axis": c[1]} for c in ("ux", "uy")},
                      mesh="shared", per="fixed", coordinates={"units": "m", "axes": 2}) as s:
        s.set_mesh(quad().points, ([5, 5], [0, 3, 6], [0, 1, 2, 1, 3, 2]))
        s.add_run({}, fields={"ux": np.ones(4), "uy": np.zeros(4)})
    with gamut.open(p, "a") as s:
        s.add_run({"velocity": np.c_[np.full(4, 2.0), np.full(4, 3.0)]})
        s.add_run({}, mesh=quad(point_data={"velocity": np.c_[np.full(4, 4.0), np.full(4, 5.0)]}))
        s.add_run({"ux": np.full(4, 6.0), "uy": np.full(4, 7.0)})
        s.add_run({}, mesh=quad(point_data={"ux": np.full(4, 8.0), "uy": np.full(4, 9.0)}))
        refused("ux, which is given twice", s.add_run, {"ux": np.ones(4), "velocity": np.ones((4, 2))})
        refused("a last axis of 2", s.add_run, {"velocity": np.ones((4, 3))})
        other = tmp_path / "other.gamut"
        with gamut.create(other, meshes={"mesh": "m"}, results={"velocity": {"units": "ft s-1", "at": "node", "vector": ["x", "y"]}}) as o:
            o.add_run({"velocity": np.ones((4, 2))}, mesh=quad())
        with gamut.open(other) as o:
            refused("velocity is in ft s-1 on the mesh, and is declared in m s-1", s.add_run, {}, mesh=o.mesh(row=0))
    with gamut.open(p) as s:
        assert s.values("velocity")[1:, 0].tolist() == [[2, 3], [4, 5], [6, 7], [8, 9]] and s.values("uy", rows=1)[0] == 3.0


def test_a_study_that_ends_without_being_closed_keeps_its_runs(tmp_path):
    p = tmp_path / "s.gamut"
    s = gamut.create(p, format="gamut/1", results={"cl": "1"})
    s.add_run({"cl": 1.0})
    s._free()                                    # as where an interrupt stops close
    with gamut.open(p) as r:
        assert r.values("cl").tolist() == [1.0]
    q = tmp_path / "t.gamut"
    gamut.create(q, format="gamut/1", results={"cl": "1"})._free()
    assert not q.exists()


def test_a_warning_that_is_an_error_says_that_the_run_is_there(tmp_path):
    s = gamut.create(tmp_path / "s", results={"cl": "1"}, meshes={"mesh": "m"})
    with warnings.catch_warnings():
        warnings.simplefilter("error")
        with pytest.raises(UserWarning) as told:
            s.add_run({"cl": 1.0}, mesh=quad(point_data={"p": np.ones(4)}))
    assert "already added" in told.value.__notes__[0]
    s.close()
    with gamut.open(tmp_path / "s") as r:
        assert r.n_rows == 1


def test_long_texts_of_a_joined_file(tmp_path):
    def study(name, row):
        with gamut.create(tmp_path / name, format="gamut/2", results={"cl": "1"}, references=name * 200) as s:
            s.add_run({"cl": 1.0}, row_id=row)
        return gamut.open(tmp_path / name)

    study("a", 0).create_revision(study("b", 1), 2, tmp_path / "c", references="r" * 5000)
    with gamut.open(tmp_path / "c") as s:
        assert s.describe().references == "r" * 5000
    refused("references is longer than", study("d", 0).create_revision, study("e", 1), 2, tmp_path / "f", references="r" * 70000)


def test_a_note_that_is_true_in_a_program_of_3_0(tmp_path):
    with gamut.create(tmp_path / "s", writer="t", scalars={"cl": "1"}) as s:
        with pytest.warns(UserWarning, match="converged is stored as 1"):
            s.notes["converged"] = True
    with gamut.open(tmp_path / "s") as s:
        assert s.notes == {"converged": 1}


@pytest.mark.skipif(sys.platform == "win32", reason="no open file moves there")
def test_a_file_that_is_moved_while_it_is_written(tmp_path, capfd):
    (tmp_path / "d").mkdir()
    s = gamut.create(tmp_path / "d" / "s.gamut", format="gamut/1", results={"cl": "1"})
    s.add_run({"cl": 1.0})
    os.rename(tmp_path / "d", tmp_path / "e")
    capfd.readouterr()
    s.add_run({"cl": 2.0}), s.add_run({"cl": 3.0})
    s.close()
    assert capfd.readouterr().err.count("was moved or renamed") == 1
    with gamut.open(tmp_path / "e" / "s.gamut") as r:
        assert r.values("cl").tolist() == [1, 2, 3]
    assert not gamut.validate(tmp_path / "e" / "s.gamut").findings


def test_a_path_that_was_taken_says_how_to_save_the_runs(tmp_path):
    s = gamut.create(tmp_path / "s", format="gamut/2", results={"cl": "1"})
    s.add_run({"cl": 1.0})
    (tmp_path / "s").write_text("another")
    refused("close the study with another path", s.close)
    s.close(tmp_path / "t")
    s.close()
    with gamut.open(tmp_path / "t") as r:
        assert r.n_rows == 1


def test_a_handler_that_closes_and_exits_ends_the_program(tmp_path):
    script = f"""
import gamut, signal, sys, os
s = gamut.create({str(tmp_path / "s")!r}, results={{"cl": "1"}})
class Exits(dict):
    def items(self):
        s.close()
        sys.exit(3)
for run in ({{"cl": 1.0}}, Exits(cl=2.0), {{"cl": 3.0}}):
    try: s.add_run(run)
    except gamut.GamutError: pass
"""
    done = subprocess.run([sys.executable, "-c", script], capture_output=True, text=True, env=dict(os.environ))
    assert done.returncode == 3, done.stderr
    with gamut.open(tmp_path / "s") as r:
        assert r.values("cl").tolist() == [1.0]


def test_two_parts_with_reasons_in_a_tuple(tmp_path):
    with gamut.create(tmp_path / "s", format="gamut/2", n_rows=2) as s:
        s.add_quantity("cl", "1", ((np.array([1.0]), np.array([""])), (np.array([NAN]), np.array(["failed"]))), role="result")
    with gamut.open(tmp_path / "s") as r:
        assert r.reasons("cl").tolist() == ["", "failed"]


def test_a_column_that_another_has_begun_is_left_alone(tmp_path):
    with gamut.create(tmp_path / "s", format="gamut/2", n_rows=2) as s:
        def parts():
            yield np.array([1.0])
            refused("was begun", s.add_quantity, "b", "1", np.ones(2))
            yield np.array([2.0])
        s.add_quantity("a", "1", parts())
    with gamut.open(tmp_path / "s") as r:
        assert r.values("a").tolist() == [1.0, 2.0]


@pytest.mark.parametrize("compression", [True, 0, 9])
def test_small_runs_leave_a_file_as_small_as_a_table(tmp_path, compression):
    n, rows = 200, 700
    v = np.random.default_rng(0).random(n)
    declared = dict(results={f"q{i}": {"units": "1", "at": "node"} for i in range(3)} | {"cl": "1"}, meshes={"mesh": "m"}, compression=compression)
    with gamut.create(tmp_path / "s", **declared) as s:
        for k in range(rows):
            s.add_run({"cl": k + 0.5, **{f"q{i}": v + k * i for i in range(3)}}, mesh=gamut.Mesh(np.ones((n, 3))) if k == 0 else None)
    with gamut.open(tmp_path / "s") as r:
        assert (r.values("q2") == v + 2.0 * np.arange(rows)[:, None]).all() and (r.values("cl") == np.arange(rows) + 0.5).all()
        with gamut.create(tmp_path / "t", writer="t", scalars={"cl": "1"}, fields={f"q{i}": {"units": "1", "at": "node"} for i in range(3)},
                          mesh="shared", per="fixed", coordinates={"units": "m", "axes": 3}, compression=compression) as t:
            t.set_mesh(np.ones((n, 3)))
            t.add_runs({"cl": r.values("cl")}, fields={f"q{i}": r.values(f"q{i}") for i in range(3)})
    assert (tmp_path / "s").stat().st_size < 1.2 * (tmp_path / "t").stat().st_size + 100_000


def test_a_second_word_for_false_is_said(tmp_path, capfd):
    p = tmp_path / "s.gamut"
    with gamut.create(p, format="gamut/1", results={"cl": "1"}, labels={"ok": {"categories": ["True", "False"]}}) as s:
        s.add_run({"cl": 1.0, "ok": "False"})
    capfd.readouterr()
    with gamut.open(p, "a") as s:
        for _ in range(2):
            s.add_run({"cl": 1.0, "ok": "false"})       # as another language writes its false
    assert capfd.readouterr().err.count('ok has the category "False" and got "false" beside it') == 1


def test_the_inputs_of_a_model_come_in_its_order(tmp_path, capsys):
    class Beam:
        type = "t.beam"

        def save(self):
            return {"a": np.ones(2)}

    p = str(tmp_path / "beam.gamut")
    bounds = {"lower": 0, "upper": 9}
    with gamut.create_model(p, writer="t", parameters={n: {"units": "m", **bounds} for n in ("chord", "load", "span", "area")},
                            arrays={"heat": {"units": "K", "length": 2, "role": "condition", **bounds}},
                            scalars={"y": {"units": "mm", "model": "m", "output": "y"}}) as m:
        m.add_model("m", Beam(), ["span", "heat", "load", "chord"])
    order = ["span", "heat", "load", "chord", "area"]            # and then one that it does not read
    with gamut.open(p) as m:
        assert m.names("inputs") == order
        listed = [word for line in str(m).splitlines() for word in line.split() if word in order]
        assert listed == order
    assert cli.main(["info", p]) == 0
    assert [w for line in capsys.readouterr().out.splitlines() if "one per row" in line or "2 per row" in line
            for w in line.split() if w in order] == order
    assert cli.main(["info", "--json", p]) == 0
    doc = json.loads(capsys.readouterr().out)
    assert [e["name"] for e in doc["parameters"]] == ["span", "load", "chord", "area"]


def test_models_that_read_their_inputs_in_different_orders(tmp_path, capsys):
    class Beam:
        type = "t.beam"

        def save(self):
            return {"a": np.ones(2)}

    def info(name, *orders):
        p = str(tmp_path / name)
        with gamut.create_model(p, writer="t", parameters={n: {"units": "m", "lower": 0, "upper": 9} for n in "abc"},
                                scalars={f"y{k}": {"units": "m", "model": f"m{k}", "output": "y"} for k in range(len(orders))}) as m:
            for k, order in enumerate(orders):
                m.add_model(f"m{k}", Beam(), list(order))
        with gamut.open(p) as m:
            assert m.names("inputs")[:len(orders[0])] == list(orders[0])
            printed = str(m)
        assert cli.main(["info", p]) == 0
        assert ("different orders" in capsys.readouterr().out) == ("different orders" in printed)
        return printed

    assert "different orders: m0 reads c, a, b; m1 reads b, c" in info("s", "cab", "bc")
    assert "different orders" not in info("t", "cab", "ab") + info("u", "ca", "cb")


def test_new_runs_without_a_source_do_not_stand_under_that_of_the_study(tmp_path, capfd):
    def study(name, row, **texts):
        with gamut.create(tmp_path / name, format="gamut/2", results={"cl": {"units": "1", "description": "wind axes"}}, **texts) as s:
            s.add_run({"cl": float(row)}, row_id=row)
        return gamut.open(tmp_path / name)

    a, b = study("a", 0, source="Measured in our lab", title="1 test"), study("b", 1)
    refused('numbers come from "Measured in our lab"', a.create_revision, b, 2, tmp_path / "c")
    assert not (tmp_path / "c").exists()
    capfd.readouterr()
    a.create_revision(b, 2, tmp_path / "c", source="Measured in our lab")
    assert 'does not have the title, so the study\'s now covers what it adds too' in capfd.readouterr().err
    study("d", 0).create_revision(study("e", 1), 2, tmp_path / "f")         # neither says one
    late = study("late", 0, computed_from_version_id=a.describe().version_id)
    refused("numbers come from", a.add_results, late, 2, tmp_path / "g")


def test_a_field_that_a_mesh_brought_from_another_run_is_said(tmp_path):
    def study(name, fmt="gamut/2"):
        return gamut.create(tmp_path / name, format=fmt, results={"T": {"units": "K", "at": "node"}, "v": {"units": "m", "at": "node", "vector": ["x", "y"]}},
                            meshes={"mesh": {"units": "m", "varies": "points"}})

    def run(k):
        return {"T": np.arange(4.0) + k, "v": np.ones((4, 2)) * k}

    for fmt in ("gamut/1", "gamut/2"):
        with study("a" + fmt[-1], fmt) as s:
            s.add_run(run(1), mesh=quad(1))
        with gamut.open(tmp_path / ("a" + fmt[-1])) as old, study("b" + fmt[-1], fmt) as s, warnings.catch_warnings(record=True) as said:
            warnings.simplefilter("always")
            m = old.mesh(row=0)
            m.point_data["T"], m.point_data["v"] = run(2)["T"], run(2)["v"]       # its own
            s.add_run({}, mesh=m)
            s.add_run({}, mesh=quad(3, point_data=run(1)))                         # not from a study, whatever it holds
            assert not said
            m = old.mesh(row=0)
            m.point_data["v"] = run(3)["v"]
            for _ in range(2):
                s.add_run({}, mesh=m)                                              # T was forgotten
            assert len(said) == 1 and "T was not given by itself, and its values on the mesh are those of row 0 of" in str(said[0].message)


@BOTH
def test_a_reason_given_to_a_label_is_said_once(tmp_path, fmt):
    with gamut.create(tmp_path / "s", format=fmt, results={"cl": "1"},
                      labels={"flap": {}, "st": {"role": "status", "categories": ["ok"]}, "known": {"categories": ["withheld"]}}) as s:
        with pytest.warns(UserWarning) as said:
            for _ in range(2):
                s.add_run({"cl": 1.0, "flap": "not observed", "st": "ok", "known": "withheld"})
    assert len(said) == 1 and 'flap got "not observed" as a category of its own' in str(said[0].message)
    with gamut.open(tmp_path / "s") as s:
        assert s.values("flap").tolist() == ["not observed"] * 2


def test_a_reason_given_to_a_column_of_labels_is_said(tmp_path, capfd):
    with gamut.create(tmp_path / "s", format="gamut/2", n_rows=3) as s:
        s.add_label("flap", ["plain", "unspecified", "unspecified"])
    assert capfd.readouterr().err.count('flap got "unspecified"') == 1


def test_a_new_member_joins_a_family(tmp_path):
    def family(name, members, of_rows, ids):
        with gamut.create(tmp_path / name, format="gamut/2", row_ids=ids) as s:
            s.add_label("member", of_rows, role="group", categories=list(members))
            for varies in ("points", "mesh"):
                s.add_mesh("w" + varies, [quad(x) for x in members.values()], units="m", varies=varies, group="member")
            s.add_quantity("p", "Pa", np.array([[float(i)] * 4 for i in ids]), mesh="wpoints", role="result")
        return gamut.open(tmp_path / name)

    a = family("a", {"slim": 0, "base": 1}, ["slim", "base", "slim"], [1, 2, 3])
    for k, members in enumerate(({"fat": 5}, {"base": 1, "fat": 5, "slim": 0})):
        a.create_revision(family(f"b{k}", members, ["fat"], [9]), 2, tmp_path / f"c{k}")
        with gamut.open(tmp_path / f"c{k}") as s:
            assert s.categories("member") == ["slim", "base", "fat"] if hasattr(s, "categories") else True
            for w in ("wpoints", "wmesh"):
                assert [s.mesh(w, row=r).points[0, 0] for r in range(4)] == [0, 1, 0, 5]
                assert [s.mesh(w, row=r).shape_id for r in range(4)] == [0, 1, 0, 2]
        assert not gamut.validate(tmp_path / f"c{k}").findings
    refused('the shape of "slim" of "member"', a.create_revision, family("d", {"slim": 9}, ["slim"], [9]), 2, tmp_path / "e")


def test_late_results_that_nothing_checks_are_said(tmp_path, capfd):
    def study(name, rows, alpha, **more):
        with gamut.create(tmp_path / name, format="gamut/2", row_ids=rows, **more) as s:
            if alpha is not None:
                s.add_quantity("alpha", "1", np.array(alpha), role="condition")
            s.add_quantity("cl" if more else "cd", "1", np.arange(3.0), role="result")
        return gamut.open(tmp_path / name)

    a = study("a", [1, 2, 3], [1.0, 2.0, 2.0])
    origin = {"computed_from_version_id": a.describe().version_id}

    def said(k, *args):
        capfd.readouterr()
        a.add_results(study(f"b{k}", *args, **origin), 2, tmp_path / f"c{k}")
        return capfd.readouterr().err

    assert "nothing was compared: only the row IDs of the results, 3, 2, 1, say" in said(1, [3, 2, 1], None)
    assert "some rows of the results have the same inputs" in said(2, [1, 2, 3], [1.0, 2.0, 2.0])
    b = study("d", [1, 2, 3], [1.0, 2.0, 3.0])
    origin = {"computed_from_version_id": b.describe().version_id}
    capfd.readouterr()
    b.add_results(study("e", [3, 2, 1], [3.0, 2.0, 1.0], **origin), 2, tmp_path / "f")
    assert "only the row IDs" not in capfd.readouterr().err


def test_one_late_row_can_match_other_runs_in_the_base(tmp_path, capfd):
    with gamut.create(tmp_path / "runs", format="gamut/2", row_ids=[71, 42, 63]) as s:
        s.add_quantity("angle", "degree", np.array([1., 2., 3.]), role="condition")
        s.add_quantity("q", "Pa", np.array([510., 520., 520.]), role="condition")
    with gamut.open(tmp_path / "runs") as base:
        for row, q, angle in [(42, 520., None), (71, 510., None), (63, 520., 3.)]:
            path = tmp_path / f"late{row}"
            with gamut.create(path, format="gamut/2", row_ids=[row],
                              computed_from_version_id=base.describe().version_id) as s:
                s.add_quantity("q", "Pa", np.array([q]), role="condition")
                if angle is not None:
                    s.add_quantity("angle", "degree", np.array([angle]), role="condition")
                s.add_quantity("cl", "1", np.array([.3]), role="result")
            with gamut.open(path) as late:
                capfd.readouterr()
                base.add_results(late, 2, tmp_path / f"joined{row}", missing="not observed")
                said = capfd.readouterr().err
                if row == 42:
                    assert "row ID 42" in said and "63" in said and "angle" in said
                else:
                    assert "cannot distinguish row ID" not in said


def test_late_row_uses_the_same_input_bits_for_warnings_and_refusals(tmp_path, capfd):
    with gamut.create(tmp_path / "runs", format="gamut/2", row_ids=[42, 63]) as s:
        s.add_quantity("q", "Pa", np.array([-0., 0.]), role="condition")
    with gamut.open(tmp_path / "runs") as base:
        for row in (42, 63):
            with gamut.create(tmp_path / str(row), format="gamut/2", row_ids=[row],
                              computed_from_version_id=base.describe().version_id) as s:
                s.add_quantity("q", "Pa", np.array([-0.]), role="condition")
                s.add_quantity("cl", "1", np.array([.3]), role="result")
            with gamut.open(tmp_path / str(row)) as late:
                path = tmp_path / f"joined{row}"
                if row == 42:
                    capfd.readouterr()
                    base.add_results(late, 2, path, missing="not observed")
                    assert "cannot distinguish row ID" not in capfd.readouterr().err
                else:
                    with pytest.raises(gamut.GamutError) as error:
                        base.add_results(late, 2, path, missing="not observed")
                    assert error.value.rule == "R3" and not path.exists()


def test_a_repeated_field_is_not_a_scalar_cross_check(tmp_path, capfd):
    def study(name, rows, **origin):
        with gamut.create(tmp_path / name, format="gamut/2", row_ids=rows, **origin) as s:
            s.add_mesh("wall", quad(), units="m")
            s.add_quantity("q", "Pa", np.array([[float(r)] * 4 for r in rows]), mesh="wall", role="condition")
            if origin:
                s.add_quantity("cl", "1", np.array([.3]), role="result")
        return gamut.open(tmp_path / name)

    with study("runs", [42, 63]) as base, study("late", [42], computed_from_version_id=base.describe().version_id) as late:
        capfd.readouterr()
        base.add_results(late, 2, tmp_path / "joined", missing="not observed")
        said = capfd.readouterr().err
        assert "no scalar inputs or row labels" in said and "cannot distinguish row ID" not in said


def test_what_nobody_described_is_named_when_files_are_joined(tmp_path, capfd):
    def study(name, row, **force):
        with gamut.create(tmp_path / name, format="gamut/2", inputs={"a": {"units": "1", "role": "design"}}, results={"fz": {"units": "N", **force}}) as s:
            s.add_run({"a": 1.0, "fz": 1.0}, row_id=row)
        return gamut.open(tmp_path / name)

    capfd.readouterr()
    study("a", 0).create_revision(study("b", 1), 2, tmp_path / "c")
    assert 'neither file describes "fz", so signs, axes' in capfd.readouterr().err
    study("d", 0, description="z up").create_revision(study("e", 1), 2, tmp_path / "f")
    assert "neither file" not in capfd.readouterr().err


def test_an_input_that_a_run_does_not_have_names_the_way(tmp_path):
    with gamut.create(tmp_path / "s", format="gamut/2", inputs={"hole": {"units": "mm", "role": "design"}}, results={"cl": "1"}) as s:
        s.add_run({"hole": 1.0, "cl": 1.0})
        for run in ({"cl": 1.0}, {"cl": 1.0, "hole": "not observed"}):
            refused("add_quantity without a role, with the reason where it is missing", s.add_run, run)


def test_printing_shows_the_source(tmp_path, capsys):
    for fmt in ("gamut/1", "gamut/2"):
        p = tmp_path / fmt[-1]
        with gamut.create(p, format=fmt, results={"cl": "1"}, source="made-up data") as s:
            s.add_run({"cl": 1.0})
        with gamut.open(p) as s:
            assert "  source    made-up data" in str(s).splitlines()
        assert cli.main(["info", str(p)]) == 0 and capsys.readouterr().out.count("made-up data") == 1


# --- notes of a study that grows --------------------------------------------------------


def test_a_note_with_the_runs_that_are_added(tmp_path, capfd):
    def night(name, first, notes=None, **more):
        with gamut.create(tmp_path / name, format="gamut/2", inputs={"a": {"units": "1", "role": "design"}}, results={"y": "1"},
                          notes=notes, **more) as s:
            for k in (first, first + 1):
                s.add_run({"a": float(k), "y": 2.0 * k}, row_id=k)
        return gamut.open(tmp_path / name)

    base = night("a", 0, {"solver": "v1", "setup": "runs 0 and 1 with a coarse mesh", "tolerance": 0.5})
    more = night("b", 2)
    # Without notes the study's stay; with them one is added and one is brought up to date.
    capfd.readouterr()
    base.create_revision(more, 2, tmp_path / "two", notes={"setup": "runs 2 and 3 with a fine mesh, the others coarse", "checked_by": "L"})
    said = capfd.readouterr().err
    assert 'the note "setup" was "runs 0 and 1 with a coarse mesh" and is now "runs 2 and 3 with a fine mesh, the others coarse"' in said
    assert "checked_by" not in said
    two = gamut.open(tmp_path / "two")
    assert two.notes == {"solver": "v1", "setup": "runs 2 and 3 with a fine mesh, the others coarse", "tolerance": 0.5, "checked_by": "L"}
    # The same script writes the same notes every night, which is no contradiction.
    same = night("c", 4, {"solver": "v1", "tolerance": 0.5})
    base.create_revision(same, 2, tmp_path / "three")
    assert gamut.open(tmp_path / "three").notes == base.notes
    # What the added file alone says would be lost, so it is asked for.
    for k, (notes, words) in enumerate((({"solver": "v2"}, 'of the file that is added says "v2", and that of the study "v1"'),
                                        ({"mesher": "m"}, 'says "m", and the study has none'), ({"tolerance": 0.25}, "says 0.25, and that of the study 0.5"),
                                        ({"tolerance": "0.5"}, 'says "0.5", and that of the study 0.5'))):
        other = night(f"d{k}", 6, notes)
        assert refused(words, base.create_revision, other, 2, tmp_path / "no")
        base.create_revision(other, 2, tmp_path / f"e{k}", notes={next(iter(notes)): "both, see the log"})
        assert gamut.open(tmp_path / f"e{k}").notes[next(iter(notes))] == "both, see the log"
    assert not (tmp_path / "no").exists()
    with pytest.raises(TypeError, match="notes gives each by its key"):
        base.create_revision(more, 2, tmp_path / "no", notes="later runs")


def test_a_note_with_late_results(tmp_path):
    with gamut.create(tmp_path / "a", format="gamut/2", n_rows=2, notes={"loads": "to come"}) as s:
        s.add_quantity("a", "1", [1.0, 2.0], role="design")
    a = gamut.open(tmp_path / "a")
    with gamut.create(tmp_path / "late", format="gamut/2", n_rows=2, computed_from_version_id=a.describe().version_id,
                      notes={"loads": "solver C"}) as s:
        s.add_quantity("a", "1", [1.0, 2.0], role="design")
        s.add_quantity("y", "N", [3.0, 4.0], role="result")
    late = gamut.open(tmp_path / "late")
    refused('says "solver C", and that of the study "to come"', a.add_results, late, 2, tmp_path / "no")
    a.add_results(late, 2, tmp_path / "two", notes={"loads": "solver C"})
    assert gamut.open(tmp_path / "two").notes == {"loads": "solver C"}


def test_a_note_while_runs_are_added_in_place(tmp_path):
    with gamut.create(tmp_path / "s", inputs={"a": {"units": "1", "role": "design"}}, results={"y": "1"}, notes={"setup": "coarse"}) as s:
        s.add_run({"a": 1.0, "y": 1.0})
    with gamut.open(tmp_path / "s", "a") as s:
        s.add_run({"a": 2.0, "y": 1.0})
        s.notes["setup"] = "run 1 fine, the others coarse"
        s.notes["by"] = "L"
        s.add_run({"a": 3.0, "y": 1.0})
    assert gamut.open(tmp_path / "s").notes == {"setup": "run 1 fine, the others coarse", "by": "L"}


@BOTH
def test_printing_shows_the_notes(tmp_path, fmt):
    long = "é" * 99 + "x and more"
    notes = {"mesher": "v2\nwith care", "steps": 12, "tolerance": 0.5, "long": long}
    with gamut.create(tmp_path / "s", format=fmt, results={"y": "1"}, notes=notes) as s:
        s.add_run({"y": 1.0})
    text = str(gamut.open(tmp_path / "s"))
    for line in ("  notes     long: " + long[:100] + "... (109 characters)", "            mesher: v2 with care", "            steps: 12", "            tolerance: 0.5"):
        assert line in text.splitlines(), text
    with gamut.create(tmp_path / "many", format=fmt, results={"y": "1"}, notes={f"n{k:02d}": k for k in range(20)}) as s:
        s.add_run({"y": 1.0})
    text = str(gamut.open(tmp_path / "many")).splitlines()
    assert "            n09: 9" in text and "            and 10 more" in text and not any("n10" in line for line in text)


def test_printing_shows_the_labels_of_an_axis(tmp_path):
    axes = {"part": ["x aft", "y starboard", "z up"], "mode": [f"m{k}" for k in range(9)], "k": 2, "f": ([1.0, 2.0], "Hz")}
    with gamut.create(tmp_path / "s", format="gamut/2", axes=axes, results={"force": {"units": "N", "axes": ["part"]}}) as s:
        s.add_run({"force": [1.0, 2.0, 3.0]})
    text = str(gamut.open(tmp_path / "s"))
    text += "\n"
    assert "3 positions: x aft, y starboard and z up\n" in text and "9 positions: m0, m1, m2, m3, m4 and 4 more\n" in text
    assert "2 positions\n" in text and "Hz  2 positions\n" in text
