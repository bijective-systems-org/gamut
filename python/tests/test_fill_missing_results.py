"""Combining runs with different declared results is always an explicit choice."""

import h5py
import numpy as np
import pytest

import gamut
from gamut import exchange


def write(path, number, name, value, *, units="N", dtype=None, marking=None):
    declaration = {"units": units}
    if dtype:
        declaration["dtype"] = dtype
    with gamut.create(path, inputs={"speed": {"units": "m/s", "role": "condition"}},
                      results={name: declaration}, portion_marking=marking) as s:
        s.add_run({"speed": float(number), name: value}, row_id=number)


@pytest.mark.parametrize("reverse", [True, False])
def test_fill_only_the_absent_side_and_preserve_precision_and_reasons(tmp_path, capfd, reverse):
    base, batch = tmp_path / "lift.nc", tmp_path / "drag.nc"
    write(base, 17, "lift", 13., dtype=np.float32, marking="First")
    write(batch, 3, "drag", "failed", marking="Second")
    if reverse:
        base, batch = batch, base
    before = base.read_bytes(), batch.read_bytes()
    with pytest.raises(gamut.GamutError) as e:
        gamut.append(base, batch, marking_from="source")
    assert e.value.rule == "R3"
    with pytest.raises(gamut.GamutError) as e:
        gamut.append(base, batch, fill_missing_results=True)
    assert e.value.rule == "R2"
    assert (base.read_bytes(), batch.read_bytes()) == before
    capfd.readouterr()
    assert gamut.append(base, batch, marking_from="source", fill_missing_results=True) == 1
    notice = capfd.readouterr().err
    assert "lift" in notice and "drag" in notice and "unspecified" in notice
    assert "neither file describes" not in notice
    assert batch.read_bytes() == before[1]
    with gamut.open(base) as s:
        step = -1 if reverse else 1
        assert s.row_ids.tolist() == [17, 3][::step]
        assert s.describe().portion_marking == ("First" if reverse else "Second")
        assert s.values("lift").dtype == np.float32
        np.testing.assert_equal(s.values("lift"), [13., np.nan][::step])
        assert s.reasons("lift").tolist() == ["", "unspecified"][::step]
        assert s.reasons("drag").tolist() == ["unspecified", "failed"][::step]
        assert s.values("speed").tolist() == [17., 3.][::step]


@pytest.mark.parametrize("last", [None, 2**63 - 2])
def test_all_inserted_columns_are_named_even_when_places_run_out(tmp_path, capfd, last):
    base, batch = tmp_path / "base", tmp_path / "batch"
    names = ["r7", "r6", "r5", "r4", "r3", "r2", "r1"]
    for row, path in enumerate((base, batch)):
        with gamut.create(path, inputs={"z": {"role": "condition", "units": "1"}},
                          results={name: "N" for name in names} if row else {}) as s:
            s.add_run({"z": 1., **({name: 2. for name in names} if row else {})}, row_id=row)
    with h5py.File(base, "r+") as f:
        if last is None:
            del f["z"].attrs["gamut_order"]
        else:
            f["z"].attrs["gamut_order"] = np.int64(last)
    capfd.readouterr()
    assert gamut.append(base, batch, fill_missing_results=True) == 1
    notice = capfd.readouterr().err
    assert "base" in notice and all(f'"{name}"' in notice for name in names)
    with h5py.File(base) as f:
        expected = [None] * len(names)
        if last is not None:
            expected[0] = last + 1
        assert [f[name].attrs.get("gamut_order") for name in names] == expected


def test_one_revision_for_all_sources_or_no_change(tmp_path):
    paths = [tmp_path / str(k) for k in range(4)]
    for k, name in enumerate(("lift", "drag", "lift", "drag")):
        write(paths[k], k, name, float(k), units="N" if k != 3 else "Pa")
    before = [p.read_bytes() for p in paths]
    with pytest.raises(gamut.GamutError, match="source 3 of 3") as e:
        gamut.append(paths[0], paths[1:], fill_missing_results=True)
    assert e.value.rule == "R3"
    assert [p.read_bytes() for p in paths] == before
    assert gamut.append(paths[0], paths[1:3], fill_missing_results=True) == 2
    with gamut.open(paths[0]) as s:
        assert s.describe().revision == 2
        assert len(s.describe().added_version_ids) == 2
        np.testing.assert_equal(s.values("lift"), [0., np.nan, 2.])
        np.testing.assert_equal(s.values("drag"), [np.nan, 1., np.nan])


def test_strict_checks_the_last_source_and_keeps_per_call_remarks(tmp_path):
    a, b, c = [tmp_path / str(i) for i in range(3)]
    for i, path in enumerate((a, b, c)):
        desc = {"description": "Positive upwards"} if i < 2 else {}
        with gamut.create(path, results={"lift": {"units": "N", **desc}}) as s:
            s.add_run({"lift": float(i)}, row_id=i)
    before = [p.read_bytes() for p in (a, b, c)]
    lines = ["stale"]
    sources = [b, c]
    with pytest.raises(ValueError, match="separate lists"):
        gamut.append(a, sources, remarks=sources)
    assert sources == [b, c]
    with pytest.raises(gamut.GamutError, match="source 2 of 2") as e:
        gamut.append(a, [b, c], strict=True, remarks=lines)
    assert e.value.rule == "R7" and lines == []
    assert f'base "{a}" with earlier batches, batch "{c}"' in e.value.message
    assert [p.read_bytes() for p in (a, b, c)] == before
    assert gamut.append(a, b, strict=True, remarks=lines) == 1
    assert not lines
    assert gamut.append(a, c, remarks=lines) == 1
    assert len(lines) == 1 and "lift" in lines[0] and str(c) in lines[0]
    with pytest.raises(gamut.GamutError, match="row ID") as e:
        gamut.append(a, c, strict=True, remarks=lines)
    assert e.value.rule == "R4" and lines == []


def test_legacy_append_refuses_join_options_and_preserves_files(tmp_path):
    a, b = tmp_path / "a", tmp_path / "b"
    for i, path in enumerate((a, b)):
        with gamut.create(path, format="gamut/1", results={"lift": "N"}) as s:
            s.add_run({"lift": float(i)})
    before = a.read_bytes(), b.read_bytes()
    for choice in ({"remarks": []}, {"strict": True}):
        with pytest.raises(gamut.GamutError, match="gamut/2"):
            gamut.append(a, b, **choice)
    for choice in ({"strict": "no"}, {"remarks": "yes"}):
        with pytest.raises(TypeError):
            gamut.append(a, b, **choice)
    assert (a.read_bytes(), b.read_bytes()) == before


def test_a_contradiction_in_a_later_source_precedes_an_assumption(tmp_path):
    a, b, c = [tmp_path / str(i) for i in range(3)]
    for path, row in ((a, 1), (b, 2), (c, 1)):
        write(path, row, "lift", 20.)
    before = a.read_bytes()
    with pytest.raises(gamut.GamutError, match="source 2 of 2") as e:
        gamut.append(a, [b, c], strict=True)
    assert e.value.rule == "R4" and a.read_bytes() == before


def test_failure_while_copying_remarks_does_not_invite_a_retry(tmp_path, monkeypatch, capsys):
    a, b = tmp_path / "base", tmp_path / "batch"
    write(a, 1, "lift", 1.)
    write(b, 2, "lift", 2.)

    def unavailable(*args):
        raise MemoryError

    lines = ["stale"]
    with monkeypatch.context() as m:
        m.setitem(exchange._library._fn, "gamut_strings_get", unavailable)
        assert gamut.append(a, b, remarks=lines) == 1
    assert not lines and "join succeeded" in capsys.readouterr().err
    with gamut.open(a) as s:
        assert s.row_ids.tolist() == [1, 2]


@pytest.mark.parametrize("kind", ["input", "unassigned", "integer", "constant"])
@pytest.mark.parametrize("reverse", [False, True])
def test_fill_is_for_explicit_floating_results_only(tmp_path, kind, reverse):
    with exchange.new_study() as a, exchange.new_study() as b:
        a.set_rows(np.array([7], np.int64))
        b.set_rows(np.array([9], np.int64))
        for s in (a, b):
            s.add_quantity("common", "1", np.array([3.]))
        if kind == "constant":
            b.add_constant("other", "1", np.array(7.))
        elif kind == "integer":
            b.add_quantity("other", "1", np.array([7], np.int64), role="result", dtype="int64")
            assert b.dtype("other") == np.int64
        else:
            b.add_quantity("other", "1", np.array([7.]))
            if kind == "input":
                b.declare_input("other", "design")
        base, batch = (b, a) if reverse else (a, b)
        with pytest.raises(gamut.GamutError, match="other") as e:
            base.create_revision(batch, 2, tmp_path / "out", fill_missing_results=True)
        assert e.value.rule == "R3"
        assert not (tmp_path / "out").exists()


def test_a_vector_cannot_be_pieced_together_from_different_runs(tmp_path):
    with exchange.new_study() as base, exchange.new_study() as batch:
        for k, study, axis in ((3, base, "x"), (7, batch, "y")):
            study.set_rows(np.array([k], np.int64))
            study.add_support("probe", "m", np.array([23], np.int64), np.zeros((1, 2)))
            study.add_quantity(axis, "m/s", np.array([[3.]]), mesh="probe", at="node", role="result")
            study.set_component(axis, "velocity", axis)
        with pytest.raises(gamut.GamutError, match="velocity") as e:
            base.create_revision(batch, 2, tmp_path / "out", fill_missing_results=True)
        assert e.value.rule == "R3" and not (tmp_path / "out").exists()


@pytest.mark.parametrize("method", ["repeats", "another"])
def test_do_not_join_two_names_for_the_same_statistic(tmp_path, method):
    with exchange.new_study() as base, exchange.new_study() as batch:
        for row, study, name, how in ((3, base, "sd", "repeats"), (8, batch, "spread", method)):
            study.set_rows(np.array([row], np.int64))
            study.add_quantity("load", "N", np.array([9.]), role="result")
            study.add_quantity(name, "N", np.array([.5]), role="result", of="load", statistic="std", method=how)
        if method == "repeats":
            with pytest.raises(gamut.GamutError, match="method") as e:
                base.create_revision(batch, 2, tmp_path / "out", fill_missing_results=True)
            assert e.value.rule == "R3" and not (tmp_path / "out").exists()
        else:
            base.create_revision(batch, 2, tmp_path / "out", fill_missing_results=True)
            with gamut.open(tmp_path / "out") as s:
                np.testing.assert_equal(s.values("sd"), [.5, np.nan])
                np.testing.assert_equal(s.values("spread"), [np.nan, .5])


@pytest.mark.parametrize("reverse", [True, False])
def test_mesh_fields_use_each_receivers_shape(tmp_path, reverse):
    a, b = tmp_path / "a", tmp_path / "b"
    for path, row, name in ((a, 2, "load"), (b, 5, "pressure")):
        with gamut.create(path, meshes={"skin": {"varies": "mesh", "units": "m"}},
                          results={name: {"units": "Pa", "at": "node"}}) as s:
            s.add_run({name: np.arange(row, dtype=float)}, row_id=row,
                      mesh=gamut.Mesh(np.arange(3 * row, dtype=float).reshape(row, 3)))
    with gamut.open(b if reverse else a) as base, gamut.open(a if reverse else b) as batch:
        count, _ = base.create_revision(batch, 2, tmp_path / "out", fill_missing_results=True)
        assert count == 1
    with gamut.open(tmp_path / "out") as s:
        for row, name, missing in ((2, "load", "pressure"), (5, "pressure", "load")):
            k = s.row_ids.tolist().index(row)
            np.testing.assert_equal(s.values(name, rows=k), np.arange(row))
            assert s.reasons(missing, rows=k).tolist() == ["unspecified"] * row


@pytest.mark.parametrize("reverse", [False, True])
@pytest.mark.parametrize("geometry", ["failed", "both failed", "points", "cells"])
def test_missing_cell_result_does_not_supply_a_mesh(tmp_path, reverse, geometry):
    a, b = tmp_path / "cell", tmp_path / "other"
    triangle = gamut.Mesh([[0, 0, 0], [1, 0, 0], [0, 1, 0]], ([5], [0, 3], [0, 1, 2]))
    mesh = {"failed": "failed", "both failed": "failed", "points": gamut.Mesh([[0, 0, 0], [1, 0, 0], [0, 1, 0]]),
            "cells": triangle}[geometry]
    meshes = {"wing": {"units": "m", "varies": "mesh"}}
    with gamut.create(a, meshes=meshes, results={"stress": {"units": "Pa", "at": "cell"}}) as s:
        if geometry == "both failed":
            s.add_run({}, row_id=5, mesh="not observed")
        else:
            s.add_run({"stress": [19.]}, row_id=5, mesh=triangle)
    with gamut.create(b, meshes=meshes, results={"lift": "N"}) as s:
        s.add_run({"lift": 3.}, row_id=8, mesh=mesh)
    base, batch = (b, a) if reverse else (a, b)
    if geometry == "points":
        before = base.read_bytes()
        with pytest.raises(gamut.GamutError) as e:
            gamut.append(base, batch, fill_missing_results=True)
        assert e.value.rule == "R3" and base.read_bytes() == before
        return
    assert gamut.append(base, batch, fill_missing_results=True) == 1
    with gamut.open(base) as s:
        k = int(not reverse)
        if geometry == "both failed":
            assert s.reasons("wing")[int(reverse)] == "not observed"
            assert s.values("stress", rows=int(reverse)).size == 0
        else:
            np.testing.assert_equal(s.values("stress", rows=int(reverse)), [19.])
        if geometry in ("failed", "both failed"):
            assert s.reasons("wing")[k] == "failed"
            assert s.values("stress", rows=k).size == 0
        else:
            np.testing.assert_equal(s.values("stress", rows=k), [np.nan])
            assert s.reasons("stress", rows=k).tolist() == ["unspecified"]
