"""Values that a run does not have: why, and what each call makes of them
(formats/gamut2/SPEC.md 2.6)."""

from __future__ import annotations

import h5py
import numpy as np
import pytest

import gamut
from gamut import exchange

NAN = float("nan")


def wings(path, **more):
    return gamut.create(path, format="gamut/2", inputs={"alpha": {"units": "degree", "role": "condition"}},
                        results={"cl": "1", "flap_angle": "degree"}, labels={"status": {"role": "status"}}, **more)


def refused(what, call, *args, **kw):
    with pytest.raises((gamut.GamutError, ValueError)) as e:
        call(*args, **kw)
    assert what in str(e.value), str(e.value)
    return e.value


# --- not applicable ---------------------------------------------------------------------


def test_a_value_that_the_run_cannot_have(tmp_path):
    path = tmp_path / "s.gamut"
    with wings(path) as study:
        study.add_run({"alpha": 1.0, "cl": 0.1, "flap_angle": "not applicable", "status": "converged"})
        study.add_run({"alpha": 2.0, "cl": "failed", "flap_angle": 20.0, "status": "stalled"})
    study = gamut.open(path)
    assert study.reasons("flap_angle").tolist() == ["not applicable", ""]
    assert np.isnan(study.values("flap_angle")[0])
    assert exchange.open_study(path).block("flap_angle", np.array([0, 1]))[1].tolist() == [exchange.NOT_APPLICABLE, 0]
    assert exchange.REASON_NAMES[exchange.NOT_APPLICABLE] == "not applicable"
    copy = tmp_path / "copy.gamut"
    exchange.repack(path, copy)
    assert gamut.open(copy).reasons("flap_angle").tolist() == ["not applicable", ""]


def test_by_column_as_a_word_or_a_code(tmp_path):
    for k, why in enumerate((["not applicable", ""], [exchange.NOT_APPLICABLE, 0])):
        with gamut.create(tmp_path / f"{k}.gamut", format="gamut/2", n_rows=2) as study:
            study.add_quantity("flap", "degree", [NAN, 5.0], reasons=why)
        assert gamut.open(tmp_path / f"{k}.gamut").reasons("flap").tolist() == ["not applicable", ""]
    with gamut.create(tmp_path / "n.gamut", format="gamut/2", n_rows=2) as study:
        refused("is 0 to 5", study.add_quantity, "flap", "degree", [NAN, 5.0], reasons=[6, 0])


def test_gamut1_has_no_place_for_it(tmp_path):
    with gamut.create(tmp_path / "s.gamut", format="gamut/1", inputs={"alpha": {"units": "degree", "role": "condition"}}, results={"cl": "1"}) as study:
        refused("gamut/1 has no place for why a value is missing", study.add_run, {"alpha": 1.0, "cl": "not applicable"})
        study.add_run({"alpha": 1.0, "cl": NAN})
    assert gamut.open(tmp_path / "s.gamut").reasons("cl").tolist() == ["unspecified"]


def test_a_file_for_gamut_30_has_the_first_four_alone(tmp_path):
    path = tmp_path / "s.gamut"
    with wings(path) as study:
        study.add_run({"alpha": 1.0, "cl": 0.1, "flap_angle": "not applicable", "status": "converged"})
    assert refused("not applicable", exchange.repack, path, tmp_path / "old.gamut", for_reader="3.0").rule == "X12"
    assert not (tmp_path / "old.gamut").exists()
    # And a file without the marker that has the code all the same is not valid.
    with wings(tmp_path / "f.gamut") as study:
        study.add_run({"alpha": 1.0, "cl": 0.1, "flap_angle": "failed", "status": "converged"})
    old = tmp_path / "older.gamut"
    exchange.repack(tmp_path / "f.gamut", old, for_reader="3.0")
    with h5py.File(old, "r+") as f:
        f["gamut_reason_flap_angle"][0] = 5
    assert refused("not applicable", gamut.open, old).rule == "X12"


def test_late_results_do_not_contradict_it(tmp_path):
    base = tmp_path / "base.gamut"
    with wings(base) as study:
        study.add_run({"alpha": 1.0, "cl": "failed", "flap_angle": "not applicable", "status": "stalled"})
        study.add_run({"alpha": 2.0, "cl": 0.2, "flap_angle": 20.0, "status": "converged"})
    first = gamut.open(base)

    def late(flap):
        with gamut.create(tmp_path / f"{flap}.gamut", format="gamut/2", row_ids=[0],
                          computed_from_version_id=first.describe().version_id) as study:
            study.add_quantity("alpha", "degree", [1.0], role="condition")
            study.add_quantity("cl", "1", [0.1], role="result")
            study.add_quantity("flap_angle", "degree", [NAN if isinstance(flap, str) else flap], role="result",
                               reasons=[flap if isinstance(flap, str) else ""])
        return gamut.open(tmp_path / f"{flap}.gamut")

    e = refused("the base says that it is not applicable there", first.add_results, late(5.0), 2, tmp_path / "no.gamut")
    assert e.rule == "R6"
    first.add_results(late("not applicable"), 2, tmp_path / "yes.gamut")
    out = gamut.open(tmp_path / "yes.gamut")
    assert out.reasons("flap_angle").tolist() == ["not applicable", ""] and out.values("cl").tolist() == [0.1, 0.2]
    # As the reason for the rows that a new quantity does not have.
    with gamut.create(tmp_path / "hinge.gamut", format="gamut/2", row_ids=[1], computed_from_version_id=first.describe().version_id) as study:
        study.add_quantity("alpha", "degree", [2.0], role="condition")
        study.add_quantity("hinge_moment", "N m", [7.0], role="result")
    first.add_results(gamut.open(tmp_path / "hinge.gamut"), 2, tmp_path / "with.gamut", missing="not applicable")
    assert gamut.open(tmp_path / "with.gamut").reasons("hinge_moment").tolist() == ["not applicable", ""]


# --- some values of a run ---------------------------------------------------------------


def taps(path, **more):
    return gamut.create(path, format="gamut/2", inputs={"alpha": {"units": "degree", "role": "condition"}},
                        results={"cl": "1", "cp": {"units": "1", "at": "node"}, "cp_std": {"units": "1", "at": "node", "of": "cp", "statistic": "std"},
                                 "u": {"units": "m s-1", "at": "node", "vector": ["x", "y"]}, "peaks": {"units": "Hz", "axes": ["mode"]}},
                        axes={"mode": 3}, meshes={"wing": {"units": "m"}}, **more)


FULL = {"cl": 0.5, "cp": np.arange(4.0), "cp_std": np.ones(4), "u": np.arange(8.0).reshape(4, 2), "peaks": np.array([1.0, 2.0, 3.0])}


def test_nan_is_a_missing_result_and_is_counted(tmp_path, capfd):
    path = tmp_path / "s.gamut"
    cp, u = np.array([0.0, NAN, 2.0, NAN]), np.arange(8.0).reshape(4, 2)
    u[2, 1] = NAN
    with taps(path) as study:
        study.add_run({"alpha": 0.0, **FULL}, mesh=square(2))
        study.add_run({"alpha": 1.0, **FULL, "cl": NAN, "cp": cp, "cp_std": np.array([1.0, NAN, 1.0, 1.0]), "u": u})
        study.add_run({"alpha": 2.0, **FULL, "cp": NAN})       # one NaN for a whole field, as in gamut/1
        assert "NaN" not in capfd.readouterr().err
    said = capfd.readouterr().err.splitlines()
    assert said == ['gamut: 9 values of cl, cp, cp_std and 1 more are NaN without a reason, first in run 1, and stored as "unspecified". '
                    'To say why, give "failed" or another reason in place of a value, or reasons beside an array']
    study = gamut.open(path)
    x = "unspecified"
    assert study.reasons("cl").tolist() == ["", x, ""]
    assert study.reasons("cp").tolist() == [[""] * 4, ["", x, "", x], [x] * 4]
    assert study.reasons("u", rows=1).tolist() == [["", ""], ["", ""], ["", x], ["", ""]]
    np.testing.assert_array_equal(study.values("cp", rows=1), cp)
    np.testing.assert_array_equal(study.values("u", rows=1), u)
    assert "peaks" not in str(study).split("missing values in")[1]


@pytest.mark.parametrize("dtype", [np.float64, np.float32])
def test_reasons_beside_the_values(tmp_path, capfd, dtype):
    path = tmp_path / "s.gamut"
    cp, u = np.array([0.0, NAN, 2.0, NAN], dtype), np.arange(8.0).reshape(4, 2)
    u[2, 1] = NAN
    with taps(path) as study:
        study.add_run({"alpha": 0.0, **FULL, "cp": cp, "u": u, "peaks": [1.0, NAN, NAN]}, mesh=square(2),
                      reasons={"cp": ["", "failed", "", "withheld"], "u": "not observed", "peaks": [0, 5, 5]})
        # One word for a result that misses nothing in this run says what a missing one would have been.
        study.add_run({"alpha": 1.0, **FULL}, reasons={"cp": "failed"})
        study.add_run({"alpha": 2.0, **FULL, "cl": NAN, "cp": NAN}, reasons={"cp": "failed", "cl": "not applicable"})
        study.add_run({"alpha": 3.0, **{k: v for k, v in FULL.items() if k != "cp"}},
                      mesh=square(2, point_data={"cp": cp}), reasons={"cp": ["", "failed", "", "withheld"]})
    assert "NaN without a reason" not in capfd.readouterr().err
    study = gamut.open(path)
    assert study.reasons("cp").tolist() == [["", "failed", "", "withheld"], [""] * 4, ["failed"] * 4, ["", "failed", "", "withheld"]]
    assert study.reasons("u", rows=0).tolist() == [["", ""], ["", ""], ["", "not observed"], ["", ""]]
    assert study.reasons("peaks", rows=0).tolist() == ["", "not applicable", "not applicable"]
    assert study.reasons("cl").tolist() == ["", "", "not applicable", ""]
    np.testing.assert_array_equal(study.values("cp", rows=0), cp)


def test_reasons_that_do_not_fit_the_values(tmp_path):
    with taps(tmp_path / "s.gamut") as study:
        cp = np.array([0.0, NAN, 2.0, 3.0])
        run = {"alpha": 0.0, **FULL, "cp": cp}
        for words, change, reasons in (
                ("holds NaN at node 1, and its reasons have none there", {}, {"cp": ["", "", "failed", ""]}),
                ("and a reason why it is missing. A missing value is NaN", {}, {"cp": ["failed", "failed", "", ""]}),
                ("its reasons are an array of 3 numbers and its values an array of 4 numbers", {}, {"cp": ["", "failed", ""]}),
                ("its reasons are an array of 2 x 4 and its values an array of 4 x 2", {}, {"u": np.full((2, 4), "")}),
                ("lost", {}, {"cp": "lost"}), ("lost", {}, {"cp": ["", "lost", "", ""]}),
                ("alpha is an input", {}, {"alpha": "failed"}), ("cq has reasons and is no declared result", {}, {"cq": "failed"}),
                ("alpha holds NaN, and an input is a number", {"alpha": NAN}, {}), ("cp holds infinity at node 2", {"cp": [0, 1, np.inf, 2]}, {"cp": "failed"}),
                ('cl is given as "failed" and has reasons too', {"cl": "failed"}, {"cl": "withheld"})):
            refused(words, study.add_run, {**run, **change}, mesh=square(2), reasons=reasons)
        with pytest.raises(TypeError, match="reasons gives those of each result by its name"):
            study.add_run(run, mesh=square(2), reasons="failed")
        study.add_run(run, mesh=square(2), reasons={"cp": "failed"})
    with gamut.create(tmp_path / "one.gamut", format="gamut/1", inputs={"alpha": {"units": "degree", "role": "condition"}}, results={"cl": "1"}) as study:
        refused("gamut/1 has no place for why a value is missing", study.add_run, {"alpha": 1.0, "cl": NAN}, reasons={"cl": "failed"})
        study.add_run({"alpha": 1.0, "cl": NAN})


def test_a_whole_number_is_never_missing(tmp_path):
    with gamut.create(tmp_path / "s.gamut", format="gamut/2", results={"n": {"units": "1", "dtype": "int64"}}) as study:
        refused("n is int64", study.add_run, {"n": NAN})
        refused("n is int64", study.add_run, {"n": "failed"})
        study.add_run({"n": 3})


def test_a_column_takes_them_in_the_same_way(tmp_path, capfd):
    path = tmp_path / "s.gamut"
    cp = np.array([[0.0, NAN], [1.0, 2.0], [NAN, NAN]])
    with gamut.create(path, format="gamut/2", n_rows=3, axes={"k": 2}) as study:
        study.add_quantity("a", "1", cp, axes=["k"], role="result")
        study.add_quantity("b", "1", cp, axes=["k"], role="result", reasons="failed")
        study.add_quantity("c", "1", iter(cp), axes=["k"], role="result", reasons="failed")
        study.add_quantity("d", "1", iter([(cp[:2], "withheld"), (cp[2:], [["failed", "not observed"]])]), axes=["k"])
        assert not capfd.readouterr().err
        refused("e holds NaN in row 0", study.add_quantity, "e", "1", [NAN, 1.0, 2.0], role="design")
        refused("Without a role it can be", study.add_quantity, "e", "1", [NAN, 1.0, 2.0], role="design", reasons=["failed", "", ""])
        refused("its reasons have none there", study.add_quantity, "e", "1", [NAN, 1.0, 2.0], role="result", reasons=["", "", ""])
        refused("lost", study.add_quantity, "e", "1", [NAN, 1.0, 2.0], reasons="lost")
        study.add_quantity("e", "1", [NAN, 1.0, 2.0], reasons="not applicable")
    assert "3 values of a are NaN without a reason, and stored" in capfd.readouterr().err
    study = gamut.open(path)
    x, f = "unspecified", "failed"
    assert study.reasons("a").tolist() == [["", x], ["", ""], [x, x]]
    assert study.reasons("b").tolist() == study.reasons("c").tolist() == [["", f], ["", ""], [f, f]]
    assert study.reasons("d").tolist() == [["", "withheld"], ["", ""], [f, "not observed"]]
    assert study.names("other") == ["d", "e"]


# --- a run without a mesh -------------------------------------------------------------------


def square(n, **data):
    """n x n points and their triangles."""
    x, y = np.meshgrid(np.arange(n, dtype=float), np.arange(n, dtype=float))
    corners = [j * n + i + c for j in range(n - 1) for i in range(n - 1) for c in (0, 1, n, 1, n + 1, n)]
    count = len(corners) // 3
    return gamut.Mesh(np.stack([x.ravel(), y.ravel(), 0 * x.ravel()], axis=1),
                      ([5] * count, range(0, 3 * count + 1, 3), corners), **data)


def designs(path, *, cells=True, **more):
    results = {"mass": "kg", "stress": {"units": "Pa", "mesh": "part", "at": "node"}}
    if cells:
        results["strain"] = {"units": "1", "mesh": "part", "at": "cell"}
    return gamut.create(path, format="gamut/2", inputs={"width": {"units": "m", "role": "design"}}, results=results,
                        meshes={"part": {"units": "m", "varies": "mesh"}},
                        labels={"status": {"role": "status"}},
                        mesh_labels={"patch": {"mesh": "part", "at": "node", "categories": ["wall", "hole"]}},
                        **more)


def solved(n):
    m = square(n)
    m.point_data["stress"] = n + np.arange(n * n, dtype=float)
    m.point_data["patch"] = ["wall"] * (n * n - 1) + ["hole"]
    m.cell_data["strain"] = 0.5 * np.arange(m.n_cells, dtype=float)
    return m


def test_a_run_whose_mesher_failed(tmp_path):
    path = tmp_path / "s.gamut"
    # The first run is one of them: nothing is known of the mesh yet.
    with designs(path) as study:
        study.add_run({"width": 1.0, "mass": "failed", "status": "no mesh"}, mesh="failed")
        study.add_run({"width": 2.0, "mass": 5.0, "status": "converged"}, mesh=solved(3))
        study.add_run({"width": 3.0, "mass": 6.0, "status": "no mesh"}, meshes={"part": "not observed"})
        study.add_run({"width": 4.0, "mass": 7.0, "status": "converged"}, mesh=solved(2))
    for check in ("as_read", "all"):
        study = gamut.open(path, check=check)
        assert study.reasons("part").tolist() == ["failed", "", "not observed", ""]
        assert study.reasons("part", rows=[3, 2, 2]).tolist() == ["", "not observed", "not observed"]
        assert study.reasons("part", rows=2) == "not observed"
        assert study.values("stress", rows=0).shape == (0,) and study.reasons("strain", rows=2).shape == (0,)
        assert study.values("stress", rows=3).tolist() == [2, 3, 4, 5] and study.values("strain", rows=1).shape == (8,)
        assert study.values("patch", rows=3).tolist() == ["wall", "wall", "wall", "hole"]
    study = gamut.open(path)
    assert study.mesh(row=1).n_points == 9
    refused('row 0 has no part, for the reason "failed"', study.mesh, row=0)
    refused("points and cells and no values", study.values, "part")
    assert "rows without part" in str(study)


def test_the_reason_is_what_the_file_says(tmp_path):
    path = tmp_path / "s.gamut"
    with designs(path) as study:
        given = {"width": 1.0, "mass": "failed", "status": "no mesh"}
        refused("not \"meshing failed\"", study.add_run, given, mesh="meshing failed")
        refused("stress is given, and the run has no part", study.add_run, {**given, "stress": np.ones(4)}, mesh="failed")
        refused('stress is "withheld", and the part that it is on is "failed"', study.add_run, {**given, "stress": "withheld"}, mesh="failed")
        study.add_run({**given, "stress": "failed"}, mesh="failed")
        refused("part is missing", study.add_run, given)      # a mesh that is forgotten is no failed one
        refused("has no points", study.add_run, given, mesh=gamut.Mesh(np.zeros((0, 3))))
    assert gamut.open(path).reasons("part").tolist() == ["failed"]
    # Nothing says how many coordinates its points would have had.
    assert gamut.open(path).describe("part").dimensions == 3


def test_where_every_run_has_the_points(tmp_path):
    for varies, words in ((None, "the same in every run"), ("points", 'Declare varies as "mesh"')):
        with gamut.create(tmp_path / f"{varies}.gamut", format="gamut/2", inputs={"a": {"units": "1", "role": "design"}},
                          results={"p": {"units": "Pa", "at": "node"}}, meshes={"part": {"units": "m", "varies": varies}}) as study:
            refused(words, study.add_run, {"a": 1.0}, mesh="failed")
            study.add_run({"a": 1.0, "p": np.ones(4)}, mesh=square(2))
    with gamut.create(tmp_path / "one.gamut", format="gamut/1", inputs={"a": {"units": "1", "role": "design"}}, results={"p": {"units": "Pa", "at": "node"}},
                      meshes={"mesh": {"units": "m", "varies": "mesh"}}) as study:
        refused("gamut/1 has no place for a run without a mesh", study.add_run, {"a": 1.0}, mesh="failed")
        study.add_run({"a": 1.0, "p": np.ones(4)}, mesh=square(2))


def test_a_shape_is_missing_before_and_after_the_first_that_is_there(tmp_path):
    with gamut.create(tmp_path / "s", format="gamut/2", results={"y": "1"}, meshes={"part": {"units": "m", "varies": "mesh"}}) as study:
        for k, m in enumerate(("failed", gamut.Mesh(np.eye(2)), "failed")):      # of two coordinates
            study.add_run({"y": 1.0}, mesh=m, shape_id=k % 2)
    study = gamut.open(tmp_path / "s")
    assert study.reasons("part").tolist() == ["failed", "", "failed"] and study.describe("part").n_shapes == 2


def test_shapes_that_several_runs_share_can_be_missing_too(tmp_path):
    path = tmp_path / "s.gamut"
    with designs(path) as study:
        for k in range(4):
            study.add_run({"width": 1.0 + k // 2, "mass": 1.0, "status": "x"}, mesh="failed" if k < 2 else solved(3), shape_id=k // 2)
        refused('the shape 0 has points in this run, and is "failed" in an earlier one', study.add_run,
                {"width": 1.0, "mass": 1.0, "status": "x"}, mesh=solved(3), shape_id=0)
        refused('is "withheld" in this run', study.add_run, {"width": 1.0, "mass": 1.0, "status": "x"}, mesh="withheld", shape_id=0)
    study = gamut.open(path)
    assert study.reasons("part").tolist() == ["failed", "failed", "", ""] and study.describe("part").n_shapes == 2


@pytest.mark.parametrize("stream", [False, True])
def test_by_column(tmp_path, stream):
    path = tmp_path / "s.gamut"
    meshes = ["failed", square(3), "withheld", square(2)]
    counts = ([0, 9, 0, 4], [0, 8, 0, 2], 30) if stream else None
    with gamut.create(path, format="gamut/2", n_rows=4) as study:
        study.add_mesh("part", (m for m in meshes) if stream else meshes, units="m", varies="mesh", counts=counts)
        study.add_quantity("stress", "Pa", [np.zeros((1, 0)), np.ones((1, 9)), np.zeros((1, 0)), np.ones((1, 4))], mesh="part", role="result")
    study = gamut.open(path)
    assert study.reasons("part").tolist() == ["failed", "", "withheld", ""] and study.mesh(row=3).n_cells == 2
    with gamut.create(tmp_path / "t.gamut", format="gamut/2", n_rows=2) as study:
        with pytest.raises(TypeError, match="one mesh for every row"):
            study.add_mesh("part", "failed", units="m")
        refused("have the same points", study.add_mesh, "part", ["failed", square(2)], units="m", varies="points")
        refused("was counted with some", study.add_mesh, "part", iter(["failed", square(2)]), units="m", varies="mesh",
                counts=([1, 4], [0, 2], 6))
        study.add_mesh("part", ["failed", "failed"], units="m", varies="mesh")
    assert gamut.open(tmp_path / "t.gamut").reasons("part").tolist() == ["failed", "failed"]


def test_runs_that_are_added_later(tmp_path):
    def study(name, first, meshes):
        with designs(tmp_path / name) as s:
            for k, m in enumerate(meshes):
                s.add_run({"width": first + k, "mass": 1.0, "status": "x"}, mesh=m, row_id=first + k)
        return gamut.open(tmp_path / name)

    whole, some, none = study("a", 0, [solved(3), solved(2)]), study("b", 2, [solved(2), "failed"]), study("c", 4, ["withheld"])
    # In any order, and also where one of them has no mesh at all.
    for k, order in enumerate(([whole, some, none], [none, whole, some], [some, none, whole])):
        first, *rest = order
        for i, more in enumerate(rest):
            path = tmp_path / f"{k}{i}.gamut"
            first.create_revision(more, 2 + i, path)
            first = gamut.open(path)
        why = dict(zip(first.row_ids.tolist(), first.reasons("part").tolist()))
        assert why == {0: "", 1: "", 2: "", 3: "failed", 4: "withheld"}
        assert first.values("stress", row_ids=1).tolist() == [2, 3, 4, 5] and first.mesh(row_id=2).n_cells == 2
    # The same shape cannot have points in one file and none in the other.
    a = tmp_path / "x"
    with designs(a) as s:
        s.add_run({"width": 1.0, "mass": 1.0, "status": "x"}, mesh="failed", row_id=9, shape_id=0)
    whole = gamut.open(tmp_path / "a")
    e = refused("has sites in the base and none (failed) in the batch", whole.create_revision, gamut.open(a), 2, tmp_path / "no")
    assert e.rule == "R3"


def test_late_results_beside_it(tmp_path):
    base = tmp_path / "base"
    with designs(base) as s:
        s.add_run({"width": 1.0, "mass": "not observed", "status": "x"}, mesh=solved(3))
        s.add_run({"width": 2.0, "mass": "not observed", "status": "x"}, mesh="failed")
    base = gamut.open(base)
    with gamut.create(tmp_path / "late", format="gamut/2", row_ids=[1, 0], computed_from_version_id=base.describe().version_id) as s:
        s.add_quantity("width", "m", [2.0, 1.0], role="design")
        s.add_quantity("mass", "kg", [4.0, 3.0], role="result")
    base.add_results(gamut.open(tmp_path / "late"), 2, tmp_path / "two")
    out = gamut.open(tmp_path / "two")
    assert out.values("mass").tolist() == [3.0, 4.0] and out.reasons("part").tolist() == ["", "failed"]


def test_what_a_damaged_file_could_say(tmp_path):
    path = tmp_path / "s.gamut"
    with designs(path, cells=False) as s:
        s.add_run({"width": 1.0, "mass": 1.0, "status": "x"}, mesh="failed")
        s.add_run({"width": 2.0, "mass": 1.0, "status": "x", "stress": np.ones(4)}, mesh=square(2, point_data={"patch": ["wall"] * 4}))
    with h5py.File(path) as f:
        assert f["gamut_reason_part"][:].tolist() == [2, 0] and f["gamut_geometry_part"][:].tolist() == [0, 0, 4]
    for k, (codes, rule) in enumerate((([0, 0], "X12"), ([2, 2], "X12"), ([6, 0], "X12"), (None, "X13"))):
        bad = tmp_path / f"{k}.gamut"
        bad.write_bytes(path.read_bytes())
        with h5py.File(bad, "r+") as f:
            if codes is None:
                del f["gamut_reason_part"]
            else:
                f["gamut_reason_part"][...] = codes
        for call in (lambda: exchange.open_study(bad, check="all"), lambda: gamut.open(bad).reasons("part"),
                     lambda: gamut.open(bad).values("stress", rows=1)):
            assert refused("", call).rule == rule


def test_no_cell_is_read_of_a_mesh_that_is_not_there(tmp_path):
    path = tmp_path / "s.gamut"
    with designs(path) as s:
        s.add_run({"width": 1.0, "mass": 1.0, "status": "x"}, mesh="failed")
        s.add_run({"width": 2.0, "mass": 1.0, "status": "x", "stress": np.ones(4), "strain": np.ones(2)},
                  mesh=square(2, point_data={"patch": ["wall"] * 4}))
    with h5py.File(path, "r+") as f:
        shapes, rows = f["gamut_cell_geometry_part"], f["gamut_cell_starts_part"]
        assert shapes[:].tolist() == rows[:].tolist() == [0, 0, 2]
        shapes[1] = rows[1] = 1                       # one cell of the second is the first's
    for call in (lambda: exchange.open_study(path, check="all"), lambda: gamut.open(path).values("strain", rows=0),
                 lambda: gamut.open(path).values("strain", rows=1)):
        assert refused("instance ID 0 has cells and no sites", call).rule == "X14"


def test_a_file_for_gamut_30_has_a_mesh_in_every_run(tmp_path):
    path = tmp_path / "s.gamut"
    with designs(path) as s:
        s.add_run({"width": 1.0, "mass": 1.0, "status": "x"}, mesh="failed")
    refused("instances without sites", exchange.repack, path, tmp_path / "old", for_reader="3.0")
    exchange.repack(path, tmp_path / "copy")
    assert gamut.open(tmp_path / "copy").reasons("part").tolist() == ["failed"]


REASONS = ("unspecified", "not observed", "failed", "withheld", "not applicable")      # by what they say
CL = {"units": "1", "description": "lift, positive up"}


def runs(path, rows, results=None, **words):
    """A study with one design per row: `rows` is a run and the words of add_run by row ID."""
    path.unlink(missing_ok=True)
    with gamut.create(path, format="gamut/2", inputs={"a": {"units": "1", "role": "design"}}, results=results or {"cl": CL}, **words) as s:
        for row, (values, more) in rows.items():
            s.add_run({"a": float(row), **values}, row_id=row, **more)
    return gamut.open(path)


@pytest.mark.parametrize("here", (1.0, *REASONS))
@pytest.mark.parametrize("there", (1.0, *REASONS))
def test_the_order_of_two_files_does_not_decide_what_is_missing(tmp_path, capfd, here, there):
    base, late = runs(tmp_path / "a", {0: ({"cl": here}, {})}), runs(tmp_path / "b", {0: ({"cl": there}, {})})
    out = tmp_path / "c"
    if {here, there} in ({1.0, "not applicable"}, {"withheld", "not applicable"}):
        with pytest.raises(gamut.GamutError, match="not applicable there") as e:
            base.add_results(late, 2, out, assume_same_study=True)
        assert e.value.rule == "R6" and not out.exists()
        return
    if here == there != 1.0 or (there != 1.0 and (here == 1.0 or REASONS.index(there) < REASONS.index(here))):
        with pytest.raises(gamut.GamutError, match="hold no result") as e:    # nothing that the study does not say
            base.add_results(late, 2, out, assume_same_study=True)
        assert (f'"cl" in row ID 0 stays "{here}", where the results say "{there}"' in str(e.value)) == (here not in (there, 1.0) and there != "unspecified")
        return
    capfd.readouterr()
    base.add_results(late, 2, out, assume_same_study=True)
    said = capfd.readouterr().err
    with gamut.open(out) as s:
        if there == 1.0:
            assert s.values("cl")[0] == 1.0 and s.reasons("cl")[0] == "" and "stay" not in said
            assert ("1 value that the base withholds is given now: \"cl\" in row ID 0" in said) == (here == "withheld")
        else:
            assert np.isnan(s.values("cl")[0]) and s.reasons("cl")[0] == there
            assert f'"cl" in row ID 0, which was "{here}" and is now "{there}"' in said


def test_a_value_that_the_results_could_not_repeat_stays(tmp_path, capfd):
    base = runs(tmp_path / "a", {0: ({"cl": 1.0}, {}), 1: ({"cl": "not observed"}, {})})
    late = runs(tmp_path / "b", {0: ({"cl": "failed"}, {}), 1: ({"cl": 2.0}, {})})
    base.add_results(late, 2, tmp_path / "c", assume_same_study=True)
    assert 'the base has a value that the results have not, and keeps it: "cl" in row ID 0 ("failed")' in capfd.readouterr().err
    with gamut.open(tmp_path / "c") as s:
        assert s.values("cl").tolist() == [1.0, 2.0]


def test_a_spread_comes_with_the_value_that_it_describes(tmp_path):
    spread = {"cl": CL, "cl_std": {"units": "1", "of": "cl", "statistic": "std"}}
    base = runs(tmp_path / "a", {0: ({"cl": 1.0}, {}), 1: ({"cl": "failed"}, {})})
    alone = runs(tmp_path / "b", {0: ({"cl": "failed", "cl_std": 0.1}, {})}, spread)
    with pytest.raises(gamut.GamutError, match="quantity/cl_std: the results give it in row ID 0 and leave out values of quantity/cl") as e:
        base.add_results(alone, 2, tmp_path / "c", assume_same_study=True, missing="not observed")
    assert e.value.rule == "R5"
    both = runs(tmp_path / "d", {0: ({"cl": 1.0, "cl_std": 0.1}, {}), 1: ({"cl": 2.0, "cl_std": 0.2}, {})}, spread)
    base.add_results(both, 2, tmp_path / "e", assume_same_study=True)
    with gamut.open(tmp_path / "e") as s:
        assert s.values("cl").tolist() == [1.0, 2.0] and s.values("cl_std").tolist() == [0.1, 0.2]
    # And the other way: the study has the spread of a value that it lacks.
    odd = runs(tmp_path / "f", {0: ({"cl": "withheld", "cl_std": 0.1}, {})}, spread)
    with pytest.raises(gamut.GamutError, match="leave out values of quantity/cl_std"):
        odd.add_results(runs(tmp_path / "g", {0: ({"cl": 1.0}, {})}), 2, tmp_path / "h", assume_same_study=True)


def test_two_that_describe_one_value(tmp_path):
    y = {"y": CL}
    s, q = {"units": "1", "of": "y", "statistic": "std"}, {"units": "1", "of": "y", "statistic": "quantile", "q": 0.95}
    base = runs(tmp_path / "a", {0: ({"y": 1.0}, {}), 1: ({"y": "failed"}, {})}, y)
    first = runs(tmp_path / "b", {0: ({"y": 1.0, "s": 0.1}, {})}, {**y, "s": s})
    second = runs(tmp_path / "c", {0: ({"y": 1.0, "q": 1.2}, {})}, {**y, "q": q})
    for k, (one, two) in enumerate(((first, second), (second, first))):
        base.add_results(one, 2, tmp_path / f"d{k}", assume_same_study=True, missing="not observed")
        with gamut.open(tmp_path / f"d{k}") as s1:
            s1.add_results(two, 3, tmp_path / f"e{k}", assume_same_study=True, missing="not observed")
        with gamut.open(tmp_path / f"e{k}") as s2:
            assert (s2.values("s")[0], s2.values("q")[0], s2.values("y")[0]) == (0.1, 1.2, 1.0)
    # Without the value nothing shows that they are of one run.
    odd = runs(tmp_path / "f", {0: ({"y": "failed", "s": 0.1}, {})}, {**y, "s": s})
    with pytest.raises(gamut.GamutError, match="Both describe quantity/y, which is not in both files wherever the base has s"):
        odd.add_results(runs(tmp_path / "g", {0: ({"y": "failed", "q": 1.2}, {})}, {**y, "q": q}), 2, tmp_path / "h", assume_same_study=True)


def test_a_spread_of_one_component_or_beside_a_value_that_is_missing(tmp_path):
    with_mesh = {"meshes": {"line": "m"}}
    line = gamut.Mesh([[0.0, 0, 0], [1.0, 0, 0]])
    at = {"units": "1", "at": "node", "description": "d"}

    def fields(name, results, run):
        with gamut.create(tmp_path / name, format="gamut/2", inputs={"a": {"units": "1", "role": "design"}}, results=results, **with_mesh) as s:
            s.add_run({"a": 1.0, **run}, mesh=line)
        return gamut.open(tmp_path / name)

    # The value is there at one place of two, and each file describes both.
    u, s, q = at, {**at, "of": "u", "statistic": "std"}, {**at, "of": "u", "statistic": "quantile", "q": 0.9}
    half = np.array([0.0, NAN])
    base = fields("a", {"u": u, "s": s}, {"u": half, "s": np.ones(2)})
    late = fields("b", {"u": u, "q": q}, {"u": half, "q": np.ones(2)})
    with pytest.raises(gamut.GamutError, match="wherever the base has s"):
        base.add_results(late, 2, tmp_path / "c", assume_same_study=True)
    base = fields("d", {"u": u, "s": s}, {"u": half, "s": np.array([1.0, NAN])})
    base.add_results(late, 2, tmp_path / "e", assume_same_study=True)
    # What describes u along x comes with that alone.
    with exchange.new_study() as study:
        study.set_rows(np.array([0]))
        study.add_support("line", "m", np.arange(2), np.array([[0.0, 0], [1, 0]]))
        for n in ("u_x", "u_y"):
            study.add_typed_quantity(n, "1", np.ones((1, 2)), (), "line")
            study.set_component(n, "u", n[-1])
        study.create(tmp_path / "f")
    with exchange.new_study() as study:
        study.set_rows(np.array([0]))
        study.add_support("line", "m", np.arange(2), np.array([[0.0, 0], [1, 0]]))
        study.add_typed_quantity("u_x", "1", np.ones((1, 2)), (), "line")
        study.set_component("u_x", "u", "x")
        study.add_typed_quantity("u_x_std", "1", np.ones((1, 2)), (), "line")
        study.set_relation("u_x_std", "u_x", statistic="std")
        study.create(tmp_path / "g")
    assert exchange.open_study(tmp_path / "f").add_results(exchange.open_study(tmp_path / "g"), 2, tmp_path / "h", assume_same_study=True).values == 2


def test_a_spread_of_one_component_needs_none_of_another(tmp_path):
    """Unless the two are components of one vector of their own."""
    def file(name, own, **values):
        with exchange.new_study() as study:
            study.set_rows(np.array([0]))
            study.add_support("line", "m", np.arange(2), np.array([[0.0, 0], [1, 0]]))
            for n, v in values.items():
                study.add_typed_quantity(n, "1", np.full((1, 2), NAN if v is None else v), (), "line", reasons=np.full((1, 2), 3, np.uint8) if v is None else None)
                if len(n) == 3:
                    study.set_component(n, "u", n[2])
            for n in values:
                if len(n) > 3:
                    study.set_relation(n, n[:3], statistic="std")
                    if own:
                        study.set_component(n, "u_std", n[2])
            study.create(tmp_path / name)
        return exchange.open_study(tmp_path / name)

    for own in (False, True):
        base = file(f"a{own}", own, u_x=None, u_y=1.0, u_y_std=0.1)
        late = file(f"b{own}", own, u_x=None, u_x_std=0.2)
        if own:
            with pytest.raises(gamut.GamutError, match="The two are components of one vector"):
                base.add_results(late, 2, tmp_path / "c", assume_same_study=True)
        else:
            assert base.add_results(late, 2, tmp_path / "d", assume_same_study=True).values == 2


def test_the_reason_for_missing_rows_is_for_new_quantities_alone(tmp_path, capfd):
    """What the caller says of the rows that a new quantity lacks says nothing of the gaps of those that the study has."""
    base = runs(tmp_path / "a", {k: ({"cl": v}, {}) for k, v in enumerate((1.0, "failed", "not observed", "not applicable", "withheld"))})
    late = runs(tmp_path / "b", {0: ({"cl": 1.0, "cd": 0.1}, {})}, {"cl": CL, "cd": CL})
    for k, why in enumerate(REASONS):
        capfd.readouterr()
        base.add_results(late, 2, tmp_path / f"c{k}", assume_same_study=True, missing=why)
        assert "was not used" not in capfd.readouterr().err
        with gamut.open(tmp_path / f"c{k}") as s:
            assert s.reasons("cl").tolist() == base.reasons("cl").tolist() and s.reasons("cd").tolist() == ["", *[why] * 4]
    # Where nothing is new it has no use, and that is said.
    only = runs(tmp_path / "d", {1: ({"cl": 2.0}, {})})
    for k, why in enumerate(REASONS):
        base.add_results(only, 2, tmp_path / f"e{k}", assume_same_study=True, missing=why)
        assert f'the reason "{why}" for missing rows was not used' in capfd.readouterr().err
        with gamut.open(tmp_path / f"e{k}") as s:
            assert s.reasons("cl").tolist() == ["", "", "not observed", "not applicable", "withheld"]


def test_a_study_whose_meshes_all_failed_joins_one_without_cells(tmp_path):
    points = gamut.Mesh(np.eye(3))
    for k, whole in enumerate((True, False)):
        with gamut.create(tmp_path / f"a{k}", format="gamut/2", row_ids=[0]) as s:
            s.add_mesh("part", ["failed"], units="m", varies="mesh")
        with gamut.create(tmp_path / f"b{k}", format="gamut/2", row_ids=[1]) as s:
            s.add_mesh("part", [points], units="m", varies="mesh")
        one, two = gamut.open(tmp_path / f"a{k}"), gamut.open(tmp_path / f"b{k}")
        (one if whole else two).create_revision(two if whole else one, 2, tmp_path / f"c{k}")
        with gamut.open(tmp_path / f"c{k}") as s:
            assert sorted(s.reasons("part")) == ["", "failed"] and s.mesh(row=1 if whole else 0).n_points == 3
        assert gamut.validate(tmp_path / f"c{k}").ok


def test_what_two_files_share_by_name_or_number_alone_is_said(tmp_path, capfd):
    def history(name, first):
        with gamut.create(tmp_path / name, format="gamut/2", inputs={"t": {"units": "s", "role": "time", "run_group": "run"}},
                          labels={"run": "group"}, results={"cl": CL}) as s:
            for k in range(3):
                s.add_run({"t": float(k), "run": "run 1", "cl": 1.0}, row_id=first + k)
        return gamut.open(tmp_path / name)

    history("a", 0).create_revision(history("b", 3), 2, tmp_path / "c")
    assert 'both files have rows of "run 1" in label/run, which are one run now' in capfd.readouterr().err
    wing = {"meshes": {"wing": {"units": "m", "varies": "mesh"}}}
    one = runs(tmp_path / "d", {0: ({"cl": 1.0}, {"mesh": "failed", "shape_id": 7})}, notes={"grid": "coarse"}, title="T", **wing)
    two = runs(tmp_path / "e", {1: ({"cl": 1.0}, {"mesh": "failed", "shape_id": 7})}, **wing)
    capfd.readouterr()
    one.create_revision(two, 2, tmp_path / "f")
    said = capfd.readouterr().err
    assert "row IDs 0 and 1 now have the one shape 7 of support/wing. It has no points in either file" in said and "number the shapes of the batch anew" in said
    assert 'does not have the title and the note "grid", so the study\'s now cover what it adds too' in said
    plain = {"cl": {"units": "1"}}
    base, late = runs(tmp_path / "g", {0: ({"cl": "failed"}, {})}, plain), runs(tmp_path / "h", {0: ({"cl": 1.0}, {})}, plain)
    base.add_results(late, 2, tmp_path / "i", assume_same_study=True)
    assert 'neither file describes "cl", so signs, axes' in capfd.readouterr().err


def test_a_reason_that_no_value_took_is_said(tmp_path, capfd):
    field = {"cl": {**CL, "axes": ["k"]}}

    def study(name, *values):
        runs(tmp_path / name, {k: ({"cl": v}, {"reasons": {"cl": "failed"}}) for k, v in enumerate(values)}, field, axes={"k": 2}).close()
        return capfd.readouterr().err

    said = 'the reason "failed" is given for cl, and none of its values is NaN'
    assert study("a", [0.0, 1.0], [0.0, 1.0]).count(said) == 1 and said not in study("b", [0.0, 1.0], [NAN, 1.0])
    with pytest.raises(gamut.GamutError, match='cl is given a value and the reason "failed" for having none. Give NaN'):
        runs(tmp_path / "one", {0: ({"cl": 87.3}, {"reasons": {"cl": "failed"}})})
    runs(tmp_path / "none", {0: ({"cl": NAN}, {"reasons": {"cl": "failed"}})}).close()
    for name, values in (("c", np.zeros(2)), ("d", np.array([0.0, NAN]))):
        with gamut.create(tmp_path / name, format="gamut/2", n_rows=2) as s:
            s.add_quantity("cl", "1", values, role="result", reasons="failed")
        assert (said in capfd.readouterr().err) == (name == "c")
