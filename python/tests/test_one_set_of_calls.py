"""The calls that studies of both formats share: gamut.open, gamut.create,
gamut.Mesh. What is written is read back as given, what cannot be stored as
given is refused, and reading agrees with the calls of each format."""

from __future__ import annotations

import copy
import pickle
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
    with pytest.raises(gamut.GamutError) as e:
        call(*args, **kw)
    assert what in str(e.value), str(e.value)
    return str(e.value)


# --- runs, written and read ---------------------------------------------------------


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
                ("given twice", {"angle": 2.0, "cl": 0.2, "pressure": "failed"}, solved(2.0)),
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
    """gamut/1 has each run on the disk; gamut/2 writes nothing before the end."""
    path = tmp_path / "s.gamut"
    with pytest.raises(RuntimeError):
        with new(path, fmt) as study:
            study.add_run({"angle": 1.0, "cl": 0.1}, mesh=solved(1.0))
            raise RuntimeError
    if fmt == "gamut/2":
        assert list(tmp_path.iterdir()) == []
    else:
        with gamut.open(path) as study:
            assert study.values("angle").tolist() == [1]


@BOTH
def test_vectors_and_relations(tmp_path, fmt):
    path, name = tmp_path / "s.gamut", the_mesh(fmt)
    velocity = np.arange(27.0).reshape(9, 3)
    mesh = grid()
    mesh.point_data = {"velocity": velocity}
    field = {"units": "m s-1", "at": "node", "vector": ["x", "y", "z"]}
    with gamut.create(path, format=fmt, inputs={"mach": "1"},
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
    with gamut.create(path, format=fmt, inputs={"count": {"units": "1", "dtype": "int64", **shown}},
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
    ({"results": {"cl": "1"}, "inputs": {"cl": "1"}}, "cl"),
    ({"inputs": {"a": {"units": "1", "role": "result"}}}, "role"),
    ({"inputs": {"a": {"units": "1", "lower": 1.0}}}, "upper"),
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
    refused("wing", gamut.create, path, writer="t", results={"y": "1"}, meshes={"wing": "m"})
    refused("source", gamut.create, path, writer="t", results={"y": "1"}, format="gamut/2")
    refused("format", gamut.create, path, results={"y": "1"}, format="gamut/3")
    refused("gamut/2", gamut.create, path, writer="t", n_rows=3)
    refused("scalars", gamut.create, path, writer="t", results={"y": "1"}, scalars={"x": "1"})
    refused("row_id", new(path, "gamut/1").add_run, {"angle": 1.0, "cl": 1.0}, mesh=solved(1.0), row_id=7)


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
                ("Give reasons", "x", lift, {}), ("angle", "angle", np.ones(3), {}),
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
def test_an_unknown_word_is_refused_in_the_older_create_too(tmp_path, group, given):
    asked = {"writer": "t", "parameters": {"b": "1"}, "mesh": "shared", "per": "fixed", "coordinates": {"units": "m", "axes": 2}}
    word = [k for d in (given.values() if group != "coordinates" else [given]) for k in d
            if k in ("unit", "statistics", "category", "len", "on", "dims", "names")][0]
    refused(word, gamut.create, tmp_path / "s.gamut", **{**asked, group: given})
    assert not (tmp_path / "s.gamut").exists()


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
    with gamut.create(path, format=fmt, inputs={"angle": "degree", "count": {"units": "1", "dtype": "int64"}}, labels={"case": "group"},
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
        velocity[1, 4, 2] = NAN                       # in its last column, once two are written
        words = {"vector": ["x", "y", "z"], "mesh": "wing"}
        refused("in row 1", study.add_quantity, "velocity", "m s-1", velocity, **words)
        refused("velocity", study.add_quantity, "velocity_std", "m s-1", np.ones((2, 9, 3)), of="velocity", statistic="std", **words)
        study.add_quantity("velocity", "m s-1", np.nan_to_num(velocity), **words)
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
    with gamut.create(tmp_path / "s", results={"y": "1", "z": "1"}) as study:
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
    for what, path, more in (("no_folder", tmp_path / "no_folder" / "s", {}), ("no_folder", tmp_path / "no_folder" / "s", {"for_reader": "3.0"}),
                             ("compression", tmp_path / "s", {"for_reader": "3.0", "compression": 5}),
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


def test_an_error_in_the_block_says_what_is_lost(tmp_path):
    with pytest.warns(UserWarning, match="with it the 2 runs added so far"), pytest.raises(gamut.GamutError):
        with gamut.create(tmp_path / "s", format="gamut/2", results={"y": "1"}) as study:
            study.add_run({"y": 1.0})
            study.add_run({"y": 2.0})
            study.add_run({"y": "faild"})


def test_empty_things(tmp_path):
    for varies in (None, "points", "mesh"):
        with gamut.create(tmp_path / f"{varies}", format="gamut/2", n_rows=0) as study:
            if varies == "points":
                refused("give at least one", study.add_mesh, "w", [], units="m", varies=varies)
                study.add_mesh("w", [grid()], units="m", varies=varies, shape_of_row=[])
            else:
                study.add_mesh("w", [] if varies else grid(), units="m", varies=varies)
            study.add_quantity("p", "Pa", np.empty((0, 9)) if varies != "mesh" else [], mesh="w")
        with gamut.open(tmp_path / f"{varies}") as study:
            assert study.n_rows == 0 and study.values("p").size == 0 if varies != "mesh" else study.n_rows == 0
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
                                          ("0 to 4", "x", [1.0, 2.0, 3.0], {"reasons": [0, -1, 0]}),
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
    refused("gamut/2", gamut.create, tmp_path / "x", results={"y": "1"}, revision=2)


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
    # A name that the format lets a vector share with another thing hides none of its fields.
    with exchange.new_study() as built:
        built.set_rows(ids(0))
        built.add_mesh("w", grid(), units="m")
        built.add_quantity("u", "1", np.ones(1))
        for c in "xy":
            built.add_quantity(f"u_{c}", "1", np.ones((1, 9)), mesh="w")
            built.set_component(f"u_{c}", "u", c)
        assert list(built.mesh(row=0).point_data) == ["u_x", "u_y"]


def test_ids_do_not_replace_a_field_in_pyvista():
    pytest.importorskip("pyvista")
    mesh = gamut.Mesh(np.zeros((3, 2)), point_data={"point_ids": [9.0, 9.0, 9.0], "side": ["é", "b", "c"]}, point_ids=[4, 5, 6])
    with pytest.warns(UserWarning) as told:
        out = mesh.to_pyvista()
    assert out.point_data["point_ids"].tolist() == [9, 9, 9] and {str(w.message).split()[0] for w in told} == {"the", "side"}
