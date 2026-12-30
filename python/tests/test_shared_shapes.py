"""One shape for the runs of one member of a group: `group` in `meshes`, the same
in both formats."""

from __future__ import annotations

import h5py
import numpy as np
import pytest

import gamut

BOTH = pytest.mark.parametrize("fmt", ["gamut/1", "gamut/2"])
VARIES = pytest.mark.parametrize("varies", ["points", "mesh"])


def member(n, rise=0.0, **data):
    """n x n points in quadrilaterals, raised in the middle."""
    x, y = np.meshgrid(np.linspace(0, 1, n), np.linspace(0, 1, n))
    corners = [j * n + i + c for j in range(n - 1) for i in range(n - 1) for c in (0, 1, n + 1, n)]
    count = len(corners) // 4
    return gamut.Mesh(np.stack([x.ravel(), y.ravel(), rise * (x * (1 - x)).ravel()], axis=1),
                      ([9] * count, range(0, 4 * count + 1, 4), corners), **data)


def family(path, fmt, varies, **more):
    return gamut.create(path, format=fmt, inputs={"alpha": {"units": "degree", "role": "condition"}},
                        results={"cl": "1", "cp": {"units": "1", "at": "node"}, "q": {"units": "W", "at": "cell"}},
                        labels={"wing": "group", "status": "status"},
                        mesh_labels={"side": {"at": "cell", "categories": ["upper", "lower"]}},
                        meshes={"mesh": {"units": "m", "varies": varies, "group": "wing"}}, **more)


def shape(name, varies):
    k = "abc".index(name)
    m = member(3 if varies == "points" else 3 + k, rise=float(k))
    m.cell_data["side"] = ["upper"] * m.n_cells
    return m


def run(study, name, alpha, varies, **change):
    m = shape(name, varies)
    k = "abc".index(name)
    return study.add_run({"alpha": alpha, "cl": alpha / 10, "wing": name, "status": "converged",
                          "cp": k + alpha + np.arange(m.n_points, dtype=float), "q": np.full(m.n_cells, alpha), **change}, mesh=m)


@BOTH
@VARIES
def test_each_member_is_stored_once(tmp_path, fmt, varies):
    path = tmp_path / "s.gamut"
    runs = [(w, a) for a in (1.0, 2.0, 3.0) for w in "bac"]
    with family(path, fmt, varies) as study:
        for w, a in runs:
            run(study, w, a, varies)
    study = gamut.open(path)
    assert study.values("wing").tolist() == [w for w, _ in runs]
    for row, (w, a) in enumerate(runs):
        want, got = shape(w, varies), study.mesh(row=row)
        np.testing.assert_array_equal(got.points, want.points)
        np.testing.assert_array_equal(got.cell_connectivity, want.cell_connectivity)
        np.testing.assert_array_equal(got.point_data["cp"], "abc".index(w) + a + np.arange(want.n_points))
        np.testing.assert_array_equal(study.values("q", rows=row), np.full(want.n_cells, a))
        assert study.values("side", rows=row).tolist() == ["upper"] * want.n_cells if varies == "mesh" else True
    with h5py.File(path) as f:
        if fmt == "gamut/1":
            assert f["mesh"].attrs["per"].decode() == "group:wing" and f["mesh/row_instance"][:].tolist() == [0, 1, 2] * 3
        else:
            stored = f["mesh"] if varies == "mesh" else f["gamut_instances_mesh"]
            assert stored[:].tolist() == [0, 1, 2] and f["gamut_selector_mesh"][:].tolist() == [0, 1, 2] * 3
    assert study.describe("mesh").group == "wing"
    assert not gamut.validate(path).findings


@BOTH
@VARIES
def test_another_shape_for_a_member_is_refused(tmp_path, fmt, varies):
    with family(tmp_path / "s.gamut", fmt, varies) as study:
        run(study, "a", 1.0, varies)
        other = shape("a", varies)
        other.points[0, 0] += 1e-9
        values = {"alpha": 2.0, "cl": 1.0, "wing": "a", "status": "x", "cp": np.ones(9), "q": np.ones(4)}
        for refuse, given in (("one shape" if fmt == "gamut/2" else "one geometry", {"mesh": other}),
                              ("give the mesh of its wing with every run", {}),
                              ("the label wing says which shape each run has", {"mesh": shape("a", varies), "shape_id": 0})):
            with pytest.raises(gamut.GamutError, match=refuse):
                study.add_run(values, **given)
        with pytest.raises(gamut.GamutError, match="wing is missing"):
            study.add_run({k: v for k, v in values.items() if k != "wing"}, mesh=shape("a", varies))
        study.add_run(values, mesh=shape("a", varies))
    assert gamut.open(tmp_path / "s.gamut").n_rows == 2


@BOTH
def test_what_a_group_needs(tmp_path, fmt):
    for refuse, labels, mesh in (("not declared as a label of the role", {"wing": "categorical"}, {"varies": "points", "group": "wing"}),
                                 ("not declared as a label of the role", {}, {"varies": "points", "group": "wing"}),
                                 ("one mesh for every row until varies says what differs", {"wing": "group"}, {"group": "wing"})):
        with pytest.raises(gamut.GamutError, match=refuse):
            gamut.create(tmp_path / "s.gamut", format=fmt, inputs={"a": {"units": "1", "role": "condition"}}, labels=labels, meshes={"mesh": {"units": "m", **mesh}})
        assert not (tmp_path / "s.gamut").exists()


@VARIES
def test_runs_are_added_to_a_family_in_place(tmp_path, varies):
    path = tmp_path / "s.gamut"
    with family(path, "gamut/1", varies) as study:
        run(study, "a", 1.0, varies)
        run(study, "b", 1.0, varies)
    with gamut.open(path, "a") as study:
        assert run(study, "b", 2.0, varies) == 2
        assert run(study, "c", 2.0, varies) == 3          # a new member brings its shape
        other = shape("a", varies)
        other.points[0, 0] += 1.0
        with pytest.raises(gamut.GamutError, match="already has other geometry"):
            study.add_run({"alpha": 2.0, "cl": 1.0, "wing": "a", "status": "x", "cp": np.ones(9), "q": np.ones(4)}, mesh=other)
        assert run(study, "a", 3.0, varies) == 4
    study = gamut.open(path)
    with h5py.File(path) as f:
        assert f["mesh/row_instance"][:].tolist() == [0, 1, 1, 2, 0]
    for row, w in enumerate("abbca"):
        np.testing.assert_array_equal(study.mesh(row=row).points, shape(w, varies).points)
    assert not gamut.validate(path).findings


@VARIES
def test_a_family_grows_by_joining(tmp_path, varies):
    for name, runs in (("x", "ab"), ("y", "ca")):
        with family(tmp_path / name, "gamut/2", varies) as study:
            for k, w in enumerate(runs):
                m = shape(w, varies)
                study.add_run({"alpha": 1.0, "cl": 1.0, "wing": w, "status": "x", "cp": np.arange(m.n_points) + 1.0, "q": np.ones(m.n_cells)},
                              mesh=m, row_id=k + (0 if name == "x" else 10))
    gamut.open(tmp_path / "x").create_revision(gamut.open(tmp_path / "y"), 2, tmp_path / "z")
    study = gamut.open(tmp_path / "z")
    assert study.values("wing").tolist() == ["a", "b", "c", "a"] and study.describe("mesh").n_shapes == 3
    for row, w in enumerate("abca"):
        np.testing.assert_array_equal(study.mesh(row=row).points, shape(w, varies).points)


def test_a_member_whose_mesher_failed(tmp_path):
    path = tmp_path / "s.gamut"
    with family(path, "gamut/2", "mesh") as study:
        for alpha in (1.0, 2.0):
            run(study, "b", alpha, "mesh")
            study.add_run({"alpha": alpha, "cl": "failed", "wing": "a", "status": "no mesh"}, mesh="failed")
        with pytest.raises(gamut.GamutError, match='that of wing "a" has points in this run, and is "failed" in an earlier one'):
            run(study, "a", 3.0, "mesh")
    study = gamut.open(path)
    assert study.reasons("mesh").tolist() == ["", "failed", "", "failed"] and study.describe("mesh").n_shapes == 2


@BOTH
def test_it_saves_what_it_should(tmp_path, fmt):
    rng, size = np.random.default_rng(1), {}
    points = [rng.random((4000, 3)) for _ in range(3)]
    for group in (None, "wing"):
        path = tmp_path / f"{group}.gamut"
        with gamut.create(path, format=fmt, inputs={"alpha": {"units": "degree", "role": "condition"}}, results={"cl": "1"}, labels={"wing": "group"},
                          meshes={"mesh": {"units": "m", "varies": "points", "group": group}}) as study:
            for k in range(30):
                study.add_run({"alpha": float(k), "cl": 1.0, "wing": str(k % 3)}, mesh=gamut.Mesh(points[k % 3]))
        size[group] = path.stat().st_size
    assert size["wing"] < size[None] / 7
