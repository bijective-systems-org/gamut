"""Edges: a refused call must change nothing, an error must not hide
another, conversions happen only when asked, selections are read strictly,
and hostile sizes are capped before allocation."""

from __future__ import annotations

import ctypes
import operator
import os
import random
import time
from fractions import Fraction

import h5py
import numpy as np
import pytest

import gamut
from gamut import _lib
from _model_types import Affine, legacy_nearest


def grid(nx, ny):
    xs, ys = np.meshgrid(np.arange(nx, dtype=float), np.arange(ny, dtype=float))
    pts = np.stack([xs.ravel(), ys.ravel()], axis=1)
    conn = []
    for j in range(ny - 1):
        for i in range(nx - 1):
            a = j * nx + i
            conn += [a, a + 1, a + nx + 1, a + nx]
    n = (nx - 1) * (ny - 1)
    return pts, (np.full(n, 9, np.uint8), np.arange(0, 4 * n + 1, 4), np.array(conn))


# --- a refused call adds nothing --------------------------------------------------------


def test_refused_first_run_fixes_no_precision(tmp_path):
    p = str(tmp_path / "t.gamut")
    with gamut.create(p, writer="t", labels={"status": "status"}, scalars={"s": "1"}) as s:
        with pytest.raises(gamut.GamutError) as e:
            s.add_run({"s": np.float32(1.0)})        # the label is missing
        assert e.value.rule == "E2"
        s.add_run({"s": 2.123456789, "status": "ok"})
    with gamut.open(p) as f:
        assert f.describe("s")["dtype"] == "float64"
        assert f.get_scalar("s")[0] == 2.123456789


def test_a_mesh_without_per_is_refused_by_the_core(tmp_path):
    p = tmp_path / "m.gamut"
    with pytest.raises(gamut.GamutError, match="needs per") as e:
        gamut.create(str(p), writer="t", mesh="shared")
    assert e.value.rule == "E6"
    assert not p.exists()


@pytest.mark.parametrize("offsets", [[0], [0, 4, 9]])
def test_cell_offsets_need_one_more_than_cells(tmp_path, offsets):
    pts, _ = grid(2, 2)
    with gamut.create(str(tmp_path / "m.gamut"), writer="t", mesh="shared", per="fixed",
                       coordinates={"units": "m", "axes": 2}) as s:
        with pytest.raises(gamut.GamutError, match="one more entry") as e:
            s.set_mesh(pts, ([9], offsets, [0, 1, 3, 2]))
        assert e.value.rule == "E5"
        s.set_mesh(pts, ([9], [0, 4], [0, 1, 3, 2]))


def test_run_before_set_mesh_leaves_the_file_writable(tmp_path):
    p = str(tmp_path / "m.gamut")
    pts, cells = grid(3, 2)
    with gamut.create(p, writer="t", mesh="shared", per="fixed",
                       coordinates={"units": "m", "axes": 2},
                       labels={"case": "group"}, parameters={"x": "m"},
                       fields={"q": {"units": "1", "at": "node"}}) as s:
        with pytest.raises(gamut.GamutError, match="set_mesh"):
            s.add_run({"x": 1.0, "case": "a"}, fields={"q": np.zeros(6)})
        s.set_mesh(pts, cells)
        s.add_run({"x": 1.0, "case": "a"}, fields={"q": np.zeros(6)})
    with gamut.open(p) as f:
        assert f.row_count == 1
    assert not gamut.validate(p).findings


def test_refused_set_mesh_can_be_retried(tmp_path):
    p = str(tmp_path / "m.gamut")
    pts, cells = grid(3, 2)
    with gamut.create(p, writer="t", mesh="shared", per="fixed",
                       coordinates={"units": "m", "axes": 2}, parameters={"x": "m"},
                       mesh_labels={"zone": {"at": "cell", "categories": ["a", "b"]}}) as s:
        with pytest.raises(gamut.GamutError) as e:
            s.set_mesh(pts, cells, labels={"zone": [0, 7]})
        assert e.value.rule == "E9" and e.value.path == "cell_labels/zone"
        s.set_mesh(pts, cells, labels={"zone": [0, 1]})
        s.add_run({"x": 1.0})
    assert not gamut.validate(p).findings


# --- a declaration error surfaces as itself ---------------------------------------------


@pytest.mark.parametrize("fields, scalars, rule", [
    ({"q": {"units": "m//s", "at": "node"}}, {}, "E7"),
    ({"p": {"units": "Pa", "at": "node"}}, {"p": "Pa"}, "E8"),
])
def test_mesh_file_declaration_error_is_its_own(tmp_path, fields, scalars, rule):
    p = str(tmp_path / "bad.gamut")
    with pytest.raises(gamut.GamutError) as e:
        gamut.create(p, writer="t", mesh="shared", per="fixed",
                      coordinates={"units": "m", "axes": 2}, fields=fields, scalars=scalars)
    assert e.value.rule == rule
    assert not os.path.exists(p)          # the half-declared file is removed


# --- parallel reads -------------------------------------------------------------------


def test_parallel_integer_reads_equal_serial(tmp_path):
    p = str(tmp_path / "par.gamut")
    v = np.array([1e300, -1e300, np.nan, 3.7, -2.5, 1e9] * 12_000)
    with gamut.create(p, writer="t", mesh="shared", per="fixed",
                       coordinates={"units": "m", "axes": 1}, parameters={"k": "1"},
                       fields={"b": {"units": "1", "at": "node"}}) as s:
        s.set_mesh(np.zeros((v.size, 1)))
        s.add_runs({"k": [0.0, 1.0]}, fields={"b": np.stack([v, -v])})
    rows, sites = _lib.Selection(None, "rows"), _lib.Selection(None, "sites")
    with gamut.open(p) as serial, gamut.open(p, threads=4) as par:
        for dtype in (np.int32, np.int8, np.uint8, np.int64, np.float32):
            a = _lib.read(serial._handle(), "b", rows, sites, np.dtype(dtype))
            c = _lib.read(par._handle(), "b", rows, sites, np.dtype(dtype))
            assert a.tobytes() == c.tobytes(), dtype


# --- support id from the stored precision ----------------------------------------------


def test_float32_point_cloud_hashes_stored_points(tmp_path):
    p = str(tmp_path / "cloud.gamut")
    taps = np.array([[0.1], [0.2], [0.3000001]])        # float64, not float32-exact
    with gamut.create(p, writer="t", mesh="shared", per="fixed",
                       coordinates={"units": "m", "axes": 1, "precision": "float32"},
                       parameters={"a": "degree"}, fields={"cp": {"units": "1", "at": "node"}}) as s:
        s.set_mesh(taps)
        s.add_run({"a": 0.0}, fields={"cp": np.zeros(3)})
    assert not gamut.validate(p).findings           # E11 if the id came from float64


# --- changing meshes without cells ------------------------------------------------------


def test_changing_mesh_without_cells_writes_no_cell_objects(tmp_path):
    p = str(tmp_path / "clouds.gamut")
    with gamut.create(p, writer="t", mesh="changing", per="run",
                       coordinates={"units": "m", "axes": 2}, parameters={"r": "m"},
                       fields={"q": {"units": "1", "at": "node"}}) as s:
        s.add_run({"r": 1.0}, fields={"q": np.arange(3.0)}, points=np.zeros((3, 2)))
        s.add_run({"r": 2.0}, fields={"q": np.arange(5.0)}, points=np.ones((5, 2)))
        pts, cells = grid(2, 2)
        with pytest.raises(gamut.GamutError, match="first geometry had none"):
            s.add_run({"r": 3.0}, fields={"q": np.arange(4.0)}, points=pts, cells=cells)
    assert not gamut.validate(p).findings
    with h5py.File(p, "r") as h:
        cell_things = [k for k in h["mesh"] if "cell" in k or k == "index"]
        assert cell_things == []
    with gamut.open(p) as f:
        assert f.get_points(row=1).shape == (5, 2)
        types, offsets, conn = f.get_cells(row=1)
        assert types.size == offsets.size == conn.size == 0
        np.testing.assert_array_equal(f.get_field("q", rows=1), np.arange(5.0))


def test_changing_mesh_without_cells_refuses_cell_fields(tmp_path):
    p = str(tmp_path / "clouds.gamut")
    with gamut.create(p, writer="t", mesh="changing", per="run",
                       coordinates={"units": "m", "axes": 2}, parameters={"r": "m"},
                       fields={"q": {"units": "1", "at": "cell"}}) as s:
        with pytest.raises(gamut.GamutError, match="without cells has no cell fields"):
            s.add_run({"r": 1.0}, points=np.zeros((3, 2)))


# --- conversions only when asked --------------------------------------------------------


def test_as_given_float32_refuses_later_float64(tmp_path):
    p = str(tmp_path / "t.gamut")
    with gamut.create(p, writer="t", parameters={"x": "m"}, scalars={"s": "1"}) as s:
        s.add_run({"x": 1.0, "s": np.float32(1.0)})
        with pytest.raises(gamut.GamutError) as e:
            s.add_run({"x": 2.0, "s": 1.0000001})
        assert e.value.rule == "E4"
        s.add_run({"x": 2.0, "s": np.float32(1.5)})
    with gamut.open(p) as f:
        assert f.row_count == 2


@pytest.mark.parametrize("bits", [2**32 + 10, -2**32 + 3, 4.5, True, [10],
                                  np.ma.array(2, mask=True), np.timedelta64(2, "ns")])
def test_round_bits_must_reach_the_core_unchanged(tmp_path, bits):
    path = tmp_path / "b.gamut"
    with pytest.raises(gamut.GamutError, match="round_bits"):
        gamut.create(str(path), writer="t", scalars={"p": "Pa"}, round_bits={"p": bits})
    assert not path.exists()


def test_round_bits_checked_against_the_resolved_precision(tmp_path):
    p = str(tmp_path / "t.gamut")
    with gamut.create(p, writer="t", parameters={"x": "m"},
                       scalars={"s": {"units": "1", "round_bits": 40}}) as s:
        with pytest.raises(gamut.GamutError, match="round_bits"):
            s.add_run({"x": 1.0, "s": np.float32(1.0)})
        s.add_run({"x": 1.0, "s": 1.0})


def test_floats_are_not_taken_as_integers(tmp_path):
    p = str(tmp_path / "t.gamut")
    with gamut.create(p, writer="t", parameters={"n": {"units": "1", "dtype": "int64"}},
                       labels={"status": {"role": "status", "categories": ["a", "b"]}}) as s:
        with pytest.raises(gamut.GamutError) as e:
            s.add_run({"n": 2.0, "status": "a"})
        assert e.value.rule == "E4"
        h = s._handle()
        _lib.call("gamut_batch_begin", h, 1)
        _lib.call("gamut_batch_values", h, b"n", _lib.GAMUT_INT64,
                  np.array([2], np.int64).ctypes.data_as(ctypes.c_void_p), 0, 1)
        _lib.call("gamut_batch_values", h, b"status", _lib.GAMUT_FLOAT64,
                  np.array([1.0]).ctypes.data_as(ctypes.c_void_p), 0, 1)
        with pytest.raises(gamut.GamutError) as e:
            _lib.call("gamut_batch_commit", h, ctypes.byref(ctypes.c_int64()))
        assert e.value.rule == "E4"



def test_a_number_given_as_text_is_named_as_such(tmp_path):
    # A spreadsheet's "4.0" left as text: the refusal says so, rather than
    # that the run has no value or that the name is not a label.
    p = str(tmp_path / "t.gamut")
    with gamut.create(p, writer="t", parameters={"alpha": "degree"}, scalars={"cl": "1"}) as s:
        with pytest.raises(gamut.GamutError, match=r'alpha is a parameter, which takes numbers, '
                                                   r'and was given text \("4.0"\)'):
            s.add_run({"alpha": "4.0", "cl": 0.1})
        with pytest.raises(gamut.GamutError, match=r'cl is a result, which takes numbers'):
            s.add_run({"alpha": 4.0, "cl": "0.15"})
        s.add_run({"alpha": 4.0, "cl": 0.15})
    a = str(tmp_path / "a.gamut")
    with gamut.create(a, writer="t", arrays={"wall": {"units": "K", "length": 1}}) as s:
        with pytest.raises(gamut.GamutError, match=r"wall is an array, which takes numbers"):
            s.add_run({"wall": "4.0"})


def test_batches_that_end_around_a_chunk_border_are_stored_as_given(tmp_path):
    c, rng = 512, np.random.default_rng(0)
    sizes = [c - 1, 1, c + 1, c - 1, c, 3 * c, 1, 2 * c + 1, 0, 3 * c - 3, c // 2]
    x = rng.random(sum(sizes))
    p = rng.random((len(x), 3)).astype("f4")
    f = str(tmp_path / "t.gamut")
    with gamut.create(f, writer="t", parameters={"x": "1"}, fields={"p": "Pa"}, mesh="shared", per="fixed",
                      coordinates={"units": "m", "axes": 2}) as s:
        s.set_mesh(points=np.arange(6.).reshape(3, 2))
    at = 0
    for sessions in (sizes[:4], sizes[4:7], sizes[7:]):
        with gamut.open(f, "a") as s:
            for n in sessions:
                assert s.add_runs({"x": x[at:at + n]}, fields={"p": p[at:at + n]}) == list(range(at, at + n))
                at += n
    with gamut.open(f) as s:
        assert s.get_scalar("x").tolist() == x.tolist()
        np.testing.assert_array_equal(s.get_field("p"), p)
    assert gamut.validate(f).ok


def test_one_large_batch_takes_no_longer_than_many_small_ones(tmp_path):
    """What was not yet stored of it was moved in memory for every chunk."""
    x = np.random.default_rng(0).random(3_000_000)

    def seconds(step):
        with gamut.create(str(tmp_path / f"{step}.gamut"), writer="t", parameters={"x": "1"},
                          compression=False) as s:
            began = time.process_time()
            for at in range(0, len(x), step):
                s.add_runs({"x": x[at:at + step]})
            return time.process_time() - began

    assert seconds(len(x)) < 3 * seconds(10_000)


def test_runs_from_a_dataframe(tmp_path):
    # A run table read from a spreadsheet with pandas goes in as it is, and
    # comes back out the same way.
    pd = pytest.importorskip("pandas")
    df = pd.DataFrame({"alpha": [0.0, 2.0, 4.0], "status": ["converged", "converged", "failed"],
                       "cl": [0.0, 0.22, np.nan]})
    p = str(tmp_path / "t.gamut")
    with gamut.create(p, writer="t", parameters={"alpha": "degree"}, scalars={"cl": "1"},
                       labels={"status": {"role": "status", "categories": ["converged", "failed"]}}) as s:
        assert s.add_runs(df) == [0, 1, 2]
        assert s.add_run(df.iloc[1]) == 3
    with gamut.open(p) as s:
        back = pd.DataFrame(s.table())
    assert back["status"].tolist() == ["converged", "converged", "failed", "converged"]
    assert np.array_equal(back["cl"].to_numpy(), [0.0, 0.22, np.nan, 0.22], equal_nan=True)

# --- strings and selections -------------------------------------------------------------


def test_nul_in_a_string_is_refused(tmp_path):
    with pytest.raises(gamut.GamutError, match="NUL"):
        gamut.create(str(tmp_path / "a.gamut"), writer="t", parameters={"x\x00y": "m"})
    with gamut.create(str(tmp_path / "b.gamut"), writer="t", labels={"case": "group"},
                       parameters={"x": "m"}) as s:
        with pytest.raises(gamut.GamutError, match="NUL"):
            s.add_run({"x": 1.0, "case": "bad\x00name"})
        s.add_run({"x": 1.0, "case": "good"})


def test_selections_outside_the_forms_are_refused(tmp_path):
    p = str(tmp_path / "t.gamut")
    with gamut.create(p, writer="t", parameters={"x": "m"}) as s:
        s.add_runs({"x": [1.0, 2.0, 3.0]})
    with gamut.open(p) as f:
        with pytest.raises(gamut.GamutError, match="integers"):
            f.get_parameter("x", rows=[0.9, 1.7])
        with pytest.raises(gamut.GamutError, match="integers"):
            f.get_parameter("x", rows=np.array([True, False, True]))
        assert f.get_parameter("x", rows=[]).size == 0
    c = str(tmp_path / "c.gamut")
    pts, cells = grid(2, 2)
    with gamut.create(c, writer="t", mesh="changing", per="run",
                       coordinates={"units": "m", "axes": 2}, parameters={"r": "m"},
                       fields={"q": {"units": "1", "at": "node"}}) as s:
        s.add_run({"r": 1.0}, fields={"q": np.zeros(4)}, points=pts, cells=cells)
    with gamut.open(c) as f:
        with pytest.raises(gamut.GamutError, match="one row at a time"):
            f.get_field("q", rows=slice(0, 1))
        with pytest.raises(gamut.GamutError, match="one run at a time"):
            f.get_cells()                         # one row, but no row given
        with pytest.raises(gamut.GamutError, match="integer"):
            f.get_cells(row=0.0)
        assert f.get_cells(row=0)[0].tolist() == [9]


def test_one_batch_cannot_give_a_member_two_geometries(tmp_path):
    p = str(tmp_path / "fam.gamut")
    pts, cells = grid(2, 2)
    with gamut.create(p, writer="t", mesh="shared", per="group:member",
                       coordinates={"units": "m", "axes": 2},
                       labels={"member": "group"}, parameters={"mach": "1"}) as s:
        s.set_mesh(cells=cells, n_nodes=4)
        with pytest.raises(gamut.GamutError, match="two different geometries"):
            s.add_runs({"member": ["a", "a"], "mach": [1.0, 2.0]}, points=[pts, pts * 2])
        s.add_runs({"member": ["a", "a"], "mach": [1.0, 2.0]}, points=[pts, pts.copy()])
    with gamut.open(p) as f:
        assert f.row_count == 2


def test_counts_that_overflow_are_refused(tmp_path):
    with gamut.create(str(tmp_path / "t.gamut"), writer="t", parameters={"x": "m"}) as s:
        h = s._handle()
        _lib.call("gamut_batch_begin", h, 1)
        one = np.zeros(1)
        with pytest.raises(gamut.GamutError, match="too large"):
            _lib.call("gamut_batch_values", h, b"x", _lib.GAMUT_FLOAT64,
                      one.ctypes.data_as(ctypes.c_void_p), 0, (1 << 61) + 1)
        s.add_run({"x": 1.0})


def test_scattered_selections_read_by_gathering(tmp_path):
    # Many blocks (more than 64 index runs across the axes) are read as one
    # box and gathered; the result must equal the whole read, indexed.
    p = str(tmp_path / "g.gamut")
    rng = np.random.default_rng(3)
    with gamut.create(p, writer="t", mesh="shared", per="run",
                       coordinates={"units": "m", "axes": 3}, parameters={"k": "1"},
                       fields={"a": {"units": "1", "at": "node"}}) as s:
        s.set_mesh(n_nodes=300)
        s.add_runs({"k": np.arange(70.0)}, fields={"a": rng.normal(size=(70, 300))},
                   points=list(rng.normal(size=(70, 300, 3))))
    rows = np.sort(rng.choice(70, 40, replace=False))
    nodes = np.sort(rng.choice(300, 100, replace=False))
    with gamut.open(p) as f:
        whole = f.get_field("a")
        np.testing.assert_array_equal(f.get_field("a", rows=rows, nodes=nodes),
                                      whole[np.ix_(rows, nodes)])
        pts = np.stack([f.get_points(row=int(r)) for r in range(70)])
        h = f._handle()
        got = _lib.read(h, "coordinates", _lib.Selection(rows, "rows"),
                        _lib.Selection(nodes, "nodes"), np.dtype(np.float64))
        np.testing.assert_array_equal(got, pts[np.ix_(rows, nodes)])


# --- models, close, and caps on every file-sized buffer --------------------------------


class _Bad:
    """A model type whose numbers hold an illegal key below the top level."""
    type = "test_bad"

    def __init__(self, numbers):
        self.numbers = numbers

    @classmethod
    def load(cls, numbers):
        return cls(numbers)

    def save(self):
        return self.numbers

    def call(self, inputs, wanted):
        return {}


def _model_file(path):
    return gamut.create_model(path, writer="t",
                               parameters={"x": {"units": "1", "lower": 0.0, "upper": 1.0}},
                               scalars={"y": {"units": "1", "model": "m", "output": "y"}})


def test_refused_model_adds_nothing(tmp_path):
    p = str(tmp_path / "m.gamut")
    with _model_file(p) as mf:
        with pytest.raises(gamut.GamutError) as e:
            mf.add_model("m", _Bad({"v": 1.0, "w": np.arange(3), "zz": {"bad name": 1}}), ["x"])
        assert e.value.rule == "E8"
        mf.add_model("m", Affine("x", {"y": (2.0, 0.0)}), ["x"])
    assert not gamut.validate(p).findings
    gamut.register_model_type(Affine)
    with gamut.evaluate(p, {"x": [0.1]}) as out:
        assert out.get_scalar("y").tolist() == [2.0]


def test_refused_close_keeps_the_file_open(tmp_path):
    p = str(tmp_path / "m.gamut")
    mf = _model_file(p)
    with pytest.raises(gamut.GamutError) as e:
        mf.close()
    assert e.value.rule == "E16"
    mf.add_model("m", Affine("x", {"y": (2.0, 0.0)}), ["x"])
    mf.close()
    assert not gamut.validate(p).findings


def test_close_refused_inside_with_discards_the_file(tmp_path):
    p = str(tmp_path / "m.gamut")
    pts, cells = grid(2, 2)
    with pytest.raises(ZeroDivisionError):
        with gamut.create(p, writer="t", mesh="shared", per="fixed",
                           coordinates={"units": "m", "axes": 2}, parameters={"x": "m"}):
            1 / 0                    # leaves before set_mesh: the file cannot be finished
    assert not os.path.exists(p)


def test_refused_coordinate_declaration_changes_nothing(tmp_path):
    h = ctypes.c_void_p()
    p = str(tmp_path / "c.gamut")
    _lib.call("gamut_create", p.encode(), b"t", b"shared", b"fixed", ctypes.byref(h))
    try:
        with pytest.raises(gamut.GamutError):
            _lib.call("gamut_declare_coordinates", h, b"m", _lib.GAMUT_INT64, 2, b"", b"")
        _lib.call("gamut_declare_coordinates", h, b"m", _lib.GAMUT_FLOAT64, 2, b"", b"")
        pts = np.zeros((3, 2))
        _lib.call("gamut_geometry_begin", h)
        _lib.call("gamut_geometry_points", h, _lib.GAMUT_FLOAT64, pts.ctypes.data_as(ctypes.c_void_p), 6, 3, 2)
        _lib.call("gamut_set_mesh", h)
    finally:
        _lib.call("gamut_close", h)
    assert not gamut.validate(p).findings


def test_trailing_nul_in_a_name_is_refused(tmp_path):
    with gamut.create(str(tmp_path / "t.gamut"), writer="t", labels={"case": "group"},
                       parameters={"x": "m"}) as s:
        with pytest.raises(gamut.GamutError, match="NUL"):
            s.add_run({"x": 1.0, "case": "a\x00"})
        with pytest.raises(gamut.GamutError, match="NUL"):
            s.add_runs({"x": [1.0], "case": ["b\x00\x00"]})
        s.add_run({"x": 1.0, "case": "a"})


def test_malformed_axes_leave_no_file(tmp_path):
    p = str(tmp_path / "a.gamut")
    with pytest.raises(gamut.GamutError) as e:
        gamut.create(p, writer="t", mesh="shared", per="fixed",
                      coordinates={"units": "m", "axes": "two"})
    assert e.value.rule == "E24" and not os.path.exists(p)


def test_as_given_float32_coordinates_refuse_float64_points(tmp_path):
    p = str(tmp_path / "c.gamut")
    with gamut.create(p, writer="t", mesh="changing", per="run",
                       coordinates={"units": "m", "axes": 2}, parameters={"r": "m"}) as s:
        s.add_run({"r": 1.0}, points=np.zeros((3, 2), np.float32))
        with pytest.raises(gamut.GamutError) as e:
            s.add_run({"r": 2.0}, points=np.full((3, 2), 0.1234567891234))
        assert e.value.rule == "E4"
        s.add_run({"r": 2.0}, points=np.zeros((3, 2), np.float32))
    with gamut.open(p) as f:
        assert f.row_count == 2
    assert not gamut.validate(p).findings      # the refused batch left nothing behind (#93)


def test_cli_zone_on_a_changing_mesh_and_bad_rows(tmp_path, capsys):
    from gamut import cli
    p = str(tmp_path / "z.gamut")
    pts, cells = grid(2, 2)
    with gamut.create(p, writer="t", mesh="changing", per="run",
                       coordinates={"units": "m", "axes": 2}, parameters={"r": "m"},
                       mesh_labels={"zone": {"at": "node", "categories": ["x", "y"]}},
                       fields={"q": {"units": "1", "at": "node"}}) as s:
        s.add_run({"r": 1.0}, fields={"q": np.arange(4.0)}, points=pts, cells=cells,
                  mesh_labels={"zone": [0, 1, 1, 0]})
    out = str(tmp_path / "q.csv")
    assert cli.main(["get", p, "q", "--zone", "zone=y", "--rows", "0", "-o", out, "--json"]) == 0
    capsys.readouterr()
    assert cli.main(["get", p, "q", "--rows", "0,2,", "-o", out, "--json"]) != 0
    assert "--rows takes positions" in capsys.readouterr().out


def test_with_block_discards_a_file_its_close_refuses(tmp_path):
    p = str(tmp_path / "m.gamut")
    with pytest.raises(gamut.GamutError) as e:
        with gamut.create(p, writer="t", mesh="shared", per="fixed",
                           coordinates={"units": "m", "axes": 2}, parameters={"x": "m"}):
            pass                                            # set_mesh never called
    assert e.value.rule == "E2" and not os.path.exists(p)


def test_selection_messages_say_where_positions_start(tmp_path):
    p = str(tmp_path / "t.gamut")
    with gamut.create(p, writer="t", parameters={"x": "m"}) as s:
        s.add_runs({"x": [1.0, 2.0, 3.0]})
    with gamut.open(p) as f:
        with pytest.raises(gamut.GamutError, match="counting from 0"):
            f.get_parameter("x", rows=[5])


def test_a_member_given_its_geometry_again_is_accepted_when_unchanged(tmp_path):
    p = str(tmp_path / "fam.gamut")
    pts, cells = grid(2, 2)
    with gamut.create(p, writer="t", mesh="shared", per="group:member",
                       coordinates={"units": "m", "axes": 2},
                       labels={"member": "group"}, parameters={"mach": "1"}) as s:
        s.set_mesh(cells=cells, n_nodes=4)
        s.add_run({"member": "a", "mach": 1.0}, points=pts)
        s.add_run({"member": "a", "mach": 2.0}, points=pts)          # the same: accepted
        with pytest.raises(gamut.GamutError, match="other geometry"):
            s.add_run({"member": "a", "mach": 3.0}, points=pts * 2)
    with gamut.open(p, mode="a") as s:                               # after a reopen too
        s.add_run({"member": "a", "mach": 4.0}, points=pts)
        with pytest.raises(gamut.GamutError, match="other geometry"):
            s.add_run({"member": "a", "mach": 5.0}, points=pts + 1)
    with gamut.open(p) as f:
        assert f.row_count == 3
    assert not gamut.validate(p).findings


def test_one_row_of_a_column_is_a_number_in_every_kind_of_file(tmp_path):
    p = str(tmp_path / "c.gamut")
    pts, cells = grid(2, 2)
    with gamut.create(p, writer="t", mesh="changing", per="run",
                       coordinates={"units": "m", "axes": 2}, parameters={"r": "m"},
                       scalars={"y": "1"}) as s:
        s.add_run({"r": 1.0, "y": 2.0}, points=pts, cells=cells)
    with gamut.open(p) as f:
        assert np.ndim(f.get_scalar("y", rows=0)) == 0
        assert np.ndim(f.get_parameter("r", rows=0)) == 0
        assert f.get_scalar("y", rows=[0]).shape == (1,)


def test_select_sizes_nothing_from_a_declared_row_count(tmp_path):
    """A file declaring 2**30 rows is refused by the core's scan limit
    before a buffer for them exists."""
    import tracemalloc
    p = str(tmp_path / "huge.gamut")
    with gamut.create(p, writer="tests", parameters={"mach": "1"}) as s:
        s.add_run({"mach": 0.3})
    with h5py.File(p, "r+") as f:
        for name in ("row", "mach"):
            f[name].resize((1 << 30,))
    tracemalloc.start()
    try:
        with gamut.open(p) as s:
            with pytest.raises(gamut.GamutError) as e:
                s.select("mach > 0.5")
        peak = tracemalloc.get_traced_memory()[1]
    finally:
        tracemalloc.stop()
    assert e.value.rule == "E26"
    assert peak < 1 << 20


def test_a_field_given_sites_by_runs_is_refused(tmp_path):
    pts = np.array([[0, 0], [1, 0], [1, 1], [0, 1.], [2, 0], [2, 1]])
    cells = (np.array([9, 9], np.uint8), np.array([0, 4, 8]), np.array([0, 1, 2, 3, 1, 4, 5, 2]))
    runs = np.arange(6.0) + np.array([[0.], [100.], [200.]])        # 3 runs x 6 nodes
    with gamut.create(str(tmp_path / "t.gamut"), writer="t", mesh="shared", per="fixed",
                      coordinates={"units": "m", "axes": 2}, parameters={"x": "m"},
                      fields={"q": {"units": "1", "at": "node"}}) as s:
        s.set_mesh(pts, cells)
        with pytest.raises(gamut.GamutError, match="q: the array's first axis has 6 entries but "
                                                   "the batch has 3 runs"):
            s.add_runs({"x": [1., 2., 3.]}, fields={"q": runs.T})
        s.add_runs({"x": [1., 2., 3.]}, fields={"q": runs})
    with gamut.open(str(tmp_path / "t.gamut")) as f:
        assert f.get_field("q", rows=1).tolist() == runs[1].tolist()


def _labelled(path):
    return gamut.create(path, writer="t", parameters={"x": "m"}, scalars={"y": "1"},
                        labels={"status": {"role": "status", "categories": ["converged", "failed"]}})


def test_a_misspelt_name_is_the_one_refused(tmp_path):
    """The name it stands for, missing for that reason, was."""
    with _labelled(str(tmp_path / "t.gamut")) as s:
        for wrong in ({"xx": 1., "y": 1., "status": "failed"}, {"x": 1., "y": 1., "statsu": "failed"}):
            name = (set(wrong) - {"x", "y", "status"}).pop()
            with pytest.raises(gamut.GamutError) as e:
                s.add_run(wrong)
            assert e.value.rule == "E2" and f"{name} is given but not declared" in str(e.value)


@pytest.mark.parametrize("missing", [None, float("nan"), np.float32("nan")])
def test_a_missing_label_is_refused(tmp_path, missing):
    with _labelled(str(tmp_path / "t.gamut")) as s:
        with pytest.raises(gamut.GamutError) as e:
            s.add_runs({"x": [1., 2.], "y": [1., 2.], "status": ["converged", missing]})
        assert e.value.rule == "E5" and "status: a label is never missing" in str(e.value)
        s.add_runs({"x": [1., 2.], "y": [1., 2.], "status": ["converged", "failed"]})
    with gamut.open(str(tmp_path / "t.gamut")) as f:
        assert f.categories("status") == ["converged", "failed"]


def test_a_category_name_that_is_not_utf8_is_refused_at_open(tmp_path):
    p = str(tmp_path / "t.gamut")
    with _labelled(p) as s:
        s.add_runs({"x": [1.], "y": [1.], "status": ["converged"]})
    with h5py.File(p, "r+") as f:
        f["categories/status"][0] = b"\xff"
    with pytest.raises(gamut.GamutError) as e:
        gamut.open(p)
    assert e.value.rule == "E4" and "/categories/status" in str(e.value)


def test_a_position_past_int64_is_reported_as_given(tmp_path):
    with _labelled(str(tmp_path / "t.gamut")) as s:
        s.add_runs({"x": [1.], "y": [1.], "status": ["converged"]})
    with gamut.open(str(tmp_path / "t.gamut")) as f:
        with pytest.raises(gamut.GamutError, match=f"position {2**63 + 1}, counting from 0"):
            f.get_parameter("x", rows=np.array([2**63 + 1], dtype=np.uint64))


def test_points_of_a_file_without_a_mesh_say_so(tmp_path):
    with _labelled(str(tmp_path / "t.gamut")) as s:
        s.add_runs({"x": [1.], "y": [1.], "status": ["converged"]})
    with gamut.open(str(tmp_path / "t.gamut")) as f:
        with pytest.raises(gamut.GamutError, match="the file has no mesh"):
            f.get_points()


def test_a_refused_threads_value_leaves_the_file_closed(tmp_path):
    p = str(tmp_path / "t.gamut")
    with gamut.create(p, writer="w", parameters={"x": "m"}) as s:
        s.add_run({"x": 1.0})
    with pytest.raises(gamut.GamutError, match="threads"):
        gamut.open(p, threads=0)
    with gamut.open(p, mode="a") as s:
        s.add_run({"x": 2.0})
    with gamut.open(p) as f:
        assert f.row_count == 2


def test_an_open_mode_other_than_r_or_a_is_refused_by_name(tmp_path):
    p = str(tmp_path / "t.gamut")
    with gamut.create(p, writer="w", parameters={"x": "m"}) as s:
        s.add_run({"x": 1.0})
    before = open(p, "rb").read()
    with pytest.raises(gamut.GamutError, match="mode is 'r' or 'a', not 'w'"):
        gamut.open(p, mode="w")
    assert open(p, "rb").read() == before
    with gamut.open(p) as f:
        assert f.row_count == 1


def test_a_member_repeated_with_equal_points_in_another_dtype_is_accepted(tmp_path):
    pts, cells = grid(2, 2)
    with gamut.create(str(tmp_path / "fam.gamut"), writer="t", mesh="shared", per="group:member",
                      coordinates={"units": "m", "axes": 2}, labels={"member": "group"},
                      parameters={"mach": "1"}, precision={"coordinates": "float64"}) as s:
        s.set_mesh(cells=cells, n_nodes=4)
        s.add_runs({"member": ["a", "a"], "mach": [1.0, 2.0]},
                   points=[pts.astype(np.float32), pts.astype(np.float64)])
    with gamut.open(str(tmp_path / "fam.gamut")) as f:
        assert f.row_count == 2


def test_append_refuses_a_name_that_is_a_parameter_in_one_file_and_a_label_in_the_other(tmp_path):
    dst, src = str(tmp_path / "dst.gamut"), str(tmp_path / "src.gamut")
    with gamut.create(dst, writer="w", parameters={"x": "1", "z": "1"}, scalars={"y": "1"}) as s:
        s.add_run({"x": 1.0, "z": 0.0, "y": 2.0})
    with gamut.create(src, writer="w", parameters={"z": "1"},
                      labels={"x": {"categories": ["a"]}}, scalars={"y": "1"}) as s:
        s.add_run({"z": 1.0, "x": "a", "y": 3.0})
    with pytest.raises(gamut.GamutError, match="what x is"):
        gamut.append(dst, src)
    with gamut.open(dst) as f:
        assert f.row_count == 1


def test_selection_parentheses_nest_64_deep_and_no_deeper(tmp_path):
    with gamut.create(str(tmp_path / "a.gamut"), writer="w", parameters={"x": "1"}) as s:
        s.add_run({"x": 1.0})
    with gamut.open(str(tmp_path / "a.gamut")) as f:
        assert list(f.select("(" * 64 + "x == 1" + ")" * 64)) == [0]
        for depth in (65, 20000):
            with pytest.raises(gamut.GamutError, match="nested deeper than 64") as e:
                f.select("(" * depth + "x == 1" + ")" * depth)
            assert e.value.rule == "E26"        # a cap, as docs/security.md lists it


def test_appending_to_a_file_with_an_int64_label_writes_int64_codes(tmp_path):
    import sys
    sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "corpus"))
    try:
        import generate as g
    finally:
        sys.path.pop(0)
    p = str(tmp_path / "int64label.gamut")
    s = g.Study(p)
    s.row(2)
    s.parameter("mach", [0.3, 0.4], "condition", "1")
    s.table("run", ["a", "b"])
    s.column("run", [0, 1], "<i8", {"role": "group", "category": "run"})
    s.scalar("cl", [0.1, 0.2], "1")
    s.finish()
    assert not gamut.validate(p).findings
    with gamut.open(p, mode="a") as st:
        st.add_run({"mach": 0.5, "run": "b", "cl": 0.3})
    assert not gamut.validate(p).findings
    with gamut.open(p) as f:
        assert list(f.get_label("run")) == ["a", "b", "b"]


def test_a_run_start_out_of_range_in_the_file_is_refused(tmp_path):
    p = str(tmp_path / "c.gamut")
    pts, cells = grid(2, 2)
    with gamut.create(p, writer="t", mesh="changing", per="run", coordinates={"units": "m", "axes": 2},
                      parameters={"r": "m"}, fields={"q": {"units": "1", "at": "node"}}) as s:
        s.add_run({"r": 1.0}, fields={"q": np.arange(4.0)}, points=pts, cells=cells)
    with h5py.File(p, "r+") as f:
        f["mesh/row_node_start"][0] = 2**63 - 2
    with gamut.open(p) as f:
        with pytest.raises(gamut.GamutError) as e:
            f.get_field("q", rows=0)
    assert e.value.rule == "E21"


def test_int64_parameters_select_exactly(tmp_path):
    with gamut.create(str(tmp_path / "n.gamut"), writer="t",
                      parameters={"n": {"units": "1", "dtype": "int64"}}) as s:
        s.add_runs({"n": np.array([2**53, 2**53 + 1], dtype=np.int64)})
    with gamut.open(str(tmp_path / "n.gamut")) as f:
        assert list(f.select(f"n == {2**53 + 1}")) == [1]
        assert list(f.select(f"n < {2**53 + 1}")) == [0]
        assert list(f.select("n > 1.5")) == [0, 1]


def test_int64_parameters_select_exactly_by_any_form_of_number(tmp_path):
    rng = random.Random(9)
    ends = [2**63 - 1, -2**63, 0, 1, -1, 10**18, 10**18 - 56, 10**18 + 8, 2**53 + 1, 17 * 10**17 + 100]
    values = ends + [rng.choice([-1, 1]) * rng.randrange(10 ** rng.randrange(1, 19)) for _ in range(30)]
    texts = ["1e18", "1.7e18", "1e400", "-1e400", "1e-400", "-1e-400", "0.0e99", "-0", "9223372036854775807.5",
             "-9223372036854775808.5", "-9223372036854775809", "9223372036854775808.", ".5", "+3.0E+0",
             "0" * 50 + "7", "9007199254740993.0", "1e99999999999999999999", "0e99999999999999999999"]
    for v in values * 3:
        near, digits = v + rng.choice([0, 0, 1, -1]), rng.randrange(25)
        sign, whole = "-" if near < 0 else rng.choice(["", "+"]), str(abs(near)) + "0" * digits
        point = rng.randrange(len(whole) + 1)
        texts += [f"{near}.{rng.choice(['0', '5', '0000000000001'])}",
                  f"{sign}{whole[:point] or '0'}.{whole[point:]}e{len(whole) - point - digits}", f"{near:.3e}"]
    compare = {"==": operator.eq, "!=": operator.ne, "<": operator.lt, "<=": operator.le, ">": operator.gt,
               ">=": operator.ge}
    with gamut.create(str(tmp_path / "n.gamut"), writer="t",
                      parameters={"n": {"units": "1", "dtype": "int64"}}) as s:
        s.add_runs({"n": np.array(values, dtype=np.int64)})
    with gamut.open(str(tmp_path / "n.gamut")) as f:
        for text in texts:
            exact = Fraction(text.replace("9" * 20, "400"))   # as far past int64, and quicker
            for op, holds in compare.items():
                assert list(f.select(f"n {op} {text}")) == [i for i, v in enumerate(values) if holds(v, exact)], (op, text)


@pytest.mark.parametrize("dtype", ["float32", "float64"])
def test_bitround_keeps_the_largest_value_finite(tmp_path, dtype):
    big = np.finfo(dtype).max
    with gamut.create(str(tmp_path / "b.gamut"), writer="t", parameters={"x": "1"},
                      scalars={"y": {"units": "1"}}, precision={"y": dtype},
                      round_bits={"y": np.int64(10)}) as s:
        s.add_runs({"x": [1.0, 2.0], "y": np.array([big, -big], dtype=dtype)})
    with gamut.open(str(tmp_path / "b.gamut")) as f:
        y = f.get_scalar("y")
    assert np.all(np.isfinite(y)) and y[0] <= big and y[0] > big * 0.99 and y[1] == -y[0]


@pytest.mark.parametrize("bits", [np.int32(2), np.int64(2), np.int64(2**32 + 2), np.int64(-1)])
def test_stored_rounding_applies_only_to_new_rows(tmp_path, bits):
    source = str(tmp_path / "observed.gamut")
    key = "_QuantizeBitRoundNumberOfSignificantBits"
    values = np.array([-0., 1.3125], dtype="float32")
    with gamut.create(source, writer="t", scalars={"p": "Pa"}) as f:
        f.add_runs({"p": values})
    # A declaration from another writer may coexist with more precise samples.
    with h5py.File(source, "r+") as f:
        f["p"].attrs[key] = bits
    with gamut.open(source) as f:
        assert f.describe("p")["round_bits"] == str(bits)

    copy = str(tmp_path / "copy.gamut")
    subset = str(tmp_path / "subset.gamut")
    gamut.write_copy(source, copy)
    gamut.extract(source, subset, [1])
    for path, expected in [(copy, values), (subset, values[1:])]:
        with h5py.File(path) as f:
            p = f["p"]
            assert p.attrs[key] == bits and p.attrs.get_id(key).dtype == bits.dtype
            assert p[:].tobytes() == expected.tobytes()

    if bits == 2:
        with gamut.open(copy, mode="a") as f:
            f.add_runs({"p": values[1:]})
        with gamut.open(copy) as f:
            assert f.get_scalar("p").tobytes() == np.array([-0., 1.3125, 1.25], "f4").tobytes()
        with h5py.File(copy) as f:
            assert f["p"].attrs.get_id(key).dtype == bits.dtype

        # A file append uses the receiving file's setting, in both directions.
        plain = str(tmp_path / "plain.gamut")
        with gamut.create(plain, writer="t", scalars={"p": "Pa"}) as f:
            f.add_runs({"p": values[1:]})
        assert gamut.append(subset, plain) == 1
        with h5py.File(subset) as f:
            assert f["p"][:].tolist() == [1.3125, 1.25]
            assert f["p"].attrs[key] == bits and f["p"].attrs.get_id(key).dtype == bits.dtype
        assert gamut.append(plain, source) == 2
        with h5py.File(plain) as f:
            assert f["p"][:].tobytes() == values[1:].tobytes() + values.tobytes()
            assert key not in f["p"].attrs
    else:
        with pytest.raises(gamut.GamutError, match="_QuantizeBitRoundNumberOfSignificantBits"):
            with gamut.open(copy, mode="a") as f:
                f.add_runs({"p": values[1:]})
        with gamut.open(copy) as f:
            assert f.get_scalar("p").tobytes() == values.tobytes()


def test_model_rounding_applies_to_new_predictions(tmp_path):
    source = str(tmp_path / "model.gamut")
    key = "_QuantizeBitRoundNumberOfSignificantBits"
    with _model_file(source) as model:
        model.add_model("m", Affine("x", {"y": (1.3125, 0.)}), ["x"])
    gamut.register_model_type(Affine)
    with h5py.File(source, "r+") as f:
        f["y"].attrs[key] = np.int32(2)
    with gamut.evaluate(source, {"x": [0.5]}) as out:
        assert out.get_scalar("y").tolist() == [1.25]
        assert out.describe("y")["round_bits"] == "2"
    with h5py.File(source, "r+") as f:
        f["y"].attrs[key] = np.int64(2**32 + 2)
    with pytest.raises(gamut.GamutError, match="_QuantizeBitRoundNumberOfSignificantBits"):
        gamut.evaluate(source, {"x": [0.5]})


def test_a_repeat_with_out_of_range_mesh_labels_is_not_taken_for_the_same(tmp_path):
    pts, cells = grid(2, 2)
    with gamut.create(str(tmp_path / "fam.gamut"), writer="t", mesh="changing", per="group:member",
                      coordinates={"units": "m", "axes": 2}, labels={"member": "group"},
                      parameters={"mach": "1"}, mesh_labels={"zone": {"at": "node"}}) as s:
        with pytest.raises(gamut.GamutError, match="two different geometries"):
            s.add_runs({"member": ["a", "a"], "mach": [1.0, 2.0]}, points=[pts, pts],
                       cells=[cells, cells],
                       mesh_labels=[{"zone": np.array([2**32, 0, 0, 0])}, {"zone": np.zeros(4, int)}])


def _doubled_chain(group, levels):
    """Each group links to the next twice: walked once per path, 2**levels."""
    chain = [group.create_group("g0")]
    for _ in range(1, levels):
        chain.append(chain[-1].create_group("a"))
        chain[-2]["b"] = chain[-1]


def test_a_group_linked_twice_is_walked_once(tmp_path):
    import time
    p, q = str(tmp_path / "fan.gamut"), str(tmp_path / "copy.gamut")
    with gamut.create(p, writer="w", parameters={"x": "1"}) as s:
        s.add_run({"x": 1.0})
    with h5py.File(p, "r+") as f:
        _doubled_chain(f.require_group("private"), 30)      # /private may hold any structure
    t = time.time()
    assert not gamut.validate(p).findings
    with pytest.raises(gamut.GamutError) as refused:
        gamut.write_copy(p, q)
    assert refused.value.path == "private/g0" and not os.path.exists(q)
    assert time.time() - t < 5


def test_model_data_with_a_group_linked_twice_is_refused(tmp_path):
    p = str(tmp_path / "m.gamut")
    with gamut.create_model(p, writer="t", parameters={"x": {"units": "1", "lower": 0, "upper": 1}},
                            scalars={"y": {"units": "1", "model": "fit", "output": "y"}}) as mf:
        mf.add_model("fit", legacy_nearest(), ["x"])
    with h5py.File(p, "r+") as f:
        _doubled_chain(f["models/fit"], 30)
    with gamut.open(p) as f:
        with pytest.raises(gamut.GamutError, match="more than one hard link") as e:
            f.model_numbers("fit")
    assert e.value.rule == "E18"


def test_category_tables_share_one_budget_at_open(tmp_path):
    p = str(tmp_path / "t.gamut")
    with gamut.create(p, writer="w", parameters={"x": "1"}) as s:
        s.add_run({"x": 1.0})
    with h5py.File(p, "r+") as f:
        for i in range(3):     # each at the per-table cap of 2**24 entries; nothing is stored
            f.create_dataset(f"categories/t{i}", shape=(1 << 24,), maxshape=(None,),
                             dtype=h5py.string_dtype("utf-8", 16), chunks=(1 << 14,),
                             compression="gzip")
    with pytest.raises(gamut.GamutError) as e:
        gamut.open(p)
    assert e.value.rule == "E26"


def _widen_to_int64(f, path):
    """Rewrites an int32 dataset as int64, as another writer may store codes."""
    old = f[path]
    data = old[...].astype("<i8")
    attrs = {k: (v, old.attrs.get_id(k).dtype) for k, v in old.attrs.items()
             if k != "DIMENSION_LIST"}
    scales = [d[0] for d in old.dims]
    chunks = (max(1, old.chunks[0] // 2),) + old.chunks[1:]       # the same bytes a chunk
    kw = dict(chunks=chunks, maxshape=old.maxshape, compression=old.compression,
              compression_opts=old.compression_opts, shuffle=old.shuffle)
    for i, sc in enumerate(scales):
        old.dims[i].detach_scale(sc)
    del f[path]
    new = f.create_dataset(path, data=data, **kw)
    for k, (v, dtype) in attrs.items():
        new.attrs.create(k, v, dtype=dtype)
    for i, sc in enumerate(scales):
        new.dims[i].attach_scale(sc)


def _changing(path, labels=False):
    pts, cells = grid(2, 2)
    with gamut.create(path, writer="t", mesh="changing", per="group:member",
                      coordinates={"units": "m", "axes": 2}, labels={"member": "group"},
                      parameters={"r": "m"},
                      mesh_labels={"zone": {"at": "cell"}} if labels else None) as s:
        s.add_run({"member": "a", "r": 1.0}, points=pts, cells=cells,
                  mesh_labels={"zone": np.array([1])} if labels else None)
    return pts, cells


def test_a_row_naming_an_instance_past_int64_is_reported(tmp_path):
    p = str(tmp_path / "c.gamut")
    _changing(p)
    with h5py.File(p, "r+") as f:
        f["mesh/row_instance"][0] = 2**63 - 1
    messages = [x.message for x in gamut.validate(p).findings if x.rule == "E21"]
    assert any(f"names instance {2**63 - 1}, which does not exist" in m for m in messages), messages


def test_cell_offsets_out_of_order_are_reported_before_their_differences(tmp_path):
    p = str(tmp_path / "s.gamut")
    pts, _ = grid(3, 2)
    cells = (np.array([9, 9], np.uint8), np.array([0, 4, 8]), np.array([0, 1, 4, 3, 1, 2, 5, 4]))
    with gamut.create(p, writer="t", mesh="shared", per="fixed", coordinates={"units": "m", "axes": 2},
                      parameters={"x": "1"}) as s:
        s.set_mesh(pts, cells)
        s.add_run({"x": 1.0})
    with h5py.File(p, "r+") as f:
        f["mesh/cell_offsets"][...] = np.array([0, 2**63 - 1, 8], dtype="<i8")
    messages = [x.message for x in gamut.validate(p).findings if x.rule == "E10"]
    assert any("offsets decrease or run past" in m for m in messages), messages


def test_negative_changing_mesh_offsets_are_refused_on_reading(tmp_path):
    p = str(tmp_path / "c.gamut")
    _changing(p)
    with h5py.File(p, "r+") as f:
        f["mesh/cell_offsets"][0] = -2**63
    with gamut.open(p) as f:
        with pytest.raises(gamut.GamutError, match="cell_offsets is negative") as e:
            f._get("cells/offsets", [0], dtype=np.int64)
    assert e.value.rule == "E10"


def test_int64_literals_beyond_the_range_compare_exactly(tmp_path):
    with gamut.create(str(tmp_path / "n.gamut"), writer="t",
                      parameters={"n": {"units": "1", "dtype": "int64"}}) as s:
        s.add_runs({"n": np.array([2**63 - 1, -2**63], dtype=np.int64)})
    with gamut.open(str(tmp_path / "n.gamut")) as f:
        assert list(f.select(f"n == {2**63}")) == [] and list(f.select(f"n < {2**63}")) == [0, 1]
        assert list(f.select(f"n == {-2**63 - 1}")) == [] and list(f.select(f"n > {-2**63 - 1}")) == [0, 1]
        assert list(f.select(f"n == {2**63 - 1}")) == [0]


def test_appending_geometry_to_int64_mesh_labels_takes_wide_codes(tmp_path):
    p = str(tmp_path / "c.gamut")
    pts, cells = _changing(p, labels=True)
    with h5py.File(p, "r+") as f:
        _widen_to_int64(f, "mesh/cell_labels/zone")
    assert not gamut.validate(p).findings
    with gamut.open(p, mode="a") as s:
        s.add_run({"member": "b", "r": 2.0}, points=pts, cells=cells,
                  mesh_labels={"zone": np.array([2**40])})
    assert not gamut.validate(p).findings
    with gamut.open(p) as f:
        assert f.get_mesh_label("zone", row=1).tolist() == [2**40]


def test_extract_keeps_stored_label_widths(tmp_path):
    src = str(tmp_path / "members.gamut")
    _changing(src, labels=True)
    with h5py.File(src, "r+") as f:
        _widen_to_int64(f, "member")
        _widen_to_int64(f, "mesh/cell_labels/zone")
    for code in (7, 2**53 + 1):
        with h5py.File(src, "r+") as f:
            f["mesh/cell_labels/zone"][0] = code
        assert gamut.validate(src).ok
        dst = str(tmp_path / f"subset-{code}.gamut")
        gamut.extract(src, dst, [0])
        assert gamut.validate(dst).ok
        with h5py.File(dst) as f:
            assert f["member"].dtype == f["mesh/cell_labels/zone"].dtype == np.dtype("<i8")
        with gamut.open(dst) as study:
            assert list(study.get_label("member")) == ["a"]
            assert study.get_mesh_label("zone", row=0).tolist() == [code]


def test_prediction_preserves_label_widths(tmp_path):
    gamut.register_model_type(Affine)
    src = str(tmp_path / "model.gamut")
    dst = str(tmp_path / "answer.gamut")
    with gamut.create_model(src, writer="t", mesh="shared", per="fixed",
                            coordinates={"axes": 1, "units": "m"}, labels={"on": bool},
                            parameters={"x": {"units": "1", "lower": 0., "upper": 1.}},
                            scalars={"y": {"units": "1", "model": "m", "output": "y"}}) as model:
        model.set_mesh(np.array([[1.], [2.]]))
        model.add_model("m", Affine("x", {"y": (0., 1.)}), ["x"])
    ids = [2**53 + 1, -2]
    with h5py.File(src, "r+") as f:
        _widen_to_int64(f, "on")
        labels = f.require_group("mesh/node_labels")
        zone = labels.create_dataset("zone", data=ids, dtype="<i8", track_order=True)
        zone.dims[0].attach_scale(f["mesh/node"])
    assert gamut.validate(src).ok
    with gamut.evaluate(src, {"x": [0.5], "on": ["true"]}, path=dst) as answer:
        assert answer.get_scalar("y").tolist() == [0.5]
        assert list(answer.get_label("on")) == ["true"]
        assert answer.get_mesh_label("zone").tolist() == ids
    assert gamut.validate(dst).ok
    with h5py.File(dst) as f:
        assert f["on"].dtype == f["mesh/node_labels/zone"].dtype == np.dtype("<i8")


def test_rejected_instance_sizes_are_not_summed(tmp_path):
    # Differences of a rejected instance_nodes would overflow (UBSan sees it).
    p = str(tmp_path / "c.gamut")
    _changing(p)
    with h5py.File(p, "r+") as f:
        f["mesh/instance_nodes"][0] = -2**63
    messages = [x.message for x in gamut.validate(p).findings if x.rule == "E21"]
    assert any("instance_nodes must start at 0" in m for m in messages), messages


def test_a_private_group_linked_into_the_public_tree_is_checked_there(tmp_path):
    p = str(tmp_path / "z.gamut")
    with gamut.create(p, writer="w", parameters={"x": "1"}) as s:
        s.add_run({"x": 1.0})
    with h5py.File(p, "r+") as f:
        f.require_group("private")["bad"] = h5py.SoftLink("/nowhere")   # allowed in /private
        f["z"] = f["private"]                                            # the same group, public
    findings = gamut.validate(p).findings
    assert any(x.rule == "E22" and x.path == "/z/bad" for x in findings), findings


def test_a_member_repeated_with_the_same_values_in_another_shape_is_refused(tmp_path):
    pts, cells = grid(2, 2)
    with gamut.create(str(tmp_path / "fam.gamut"), writer="t", mesh="shared", per="group:member",
                      coordinates={"units": "m", "axes": 2}, labels={"member": "group"},
                      parameters={"mach": "1"}) as s:
        s.set_mesh(cells=cells, n_nodes=4)
        flat = np.arange(8.0)
        with pytest.raises(gamut.GamutError):
            s.add_runs({"member": ["a", "a"], "mach": [1.0, 2.0]},
                       points=[flat.reshape(4, 2), flat.reshape(2, 4)])


def test_int64_inputs_and_unsigned_values_convert_exactly_or_are_refused(tmp_path):
    p = str(tmp_path / "m.gamut")
    with gamut.create_model(p, writer="t",
                            parameters={"n": {"units": "1", "dtype": "int64", "lower": 0, "upper": 10}},
                            scalars={"y": {"units": "1", "model": "fit", "output": "y"}}) as mf:
        mf.add_model("fit", Affine("n", {"y": (0.0, 0.5)}), ["n"])
    gamut.register_model_type(Affine)
    with gamut.evaluate(p, {"n": [2.0, 8.0]}) as out:      # whole numbers given as floats
        assert out.get_parameter("n").tolist() == [2, 8]
        assert out.get_scalar("y").tolist() == [1.0, 4.0]
    with pytest.raises(gamut.GamutError, match="whole numbers") as e:
        gamut.evaluate(p, {"n": [2.5]})
    assert e.value.rule == "E4"
    with gamut.create(str(tmp_path / "u.gamut"), writer="t", parameters={"x": "1"}) as s:
        with pytest.raises(gamut.GamutError, match="above int64"):
            s.add_runs({"x": np.array([2**63 + 1], dtype=np.uint64)})


def test_model_data_scales_are_checked_as_every_scale(tmp_path):
    p = str(tmp_path / "m.gamut")
    with gamut.create_model(p, writer="t", parameters={"x": {"units": "1", "lower": 0, "upper": 1}},
                            scalars={"y": {"units": "1", "model": "fit", "output": "y"}}) as mf:
        mf.add_model("fit", legacy_nearest(), ["x"])
    with h5py.File(p, "r+") as f:
        g = f["models/fit"]
        d = g.create_dataset("extra", data=np.arange(3.0))
        sc = g.create_dataset("gamut_extra_d0", shape=(2,), dtype=">f4", track_order=True)
        sc.make_scale("This is a netCDF dimension but not a netCDF variable.         2")
        d.dims[0].attach_scale(sc)
    messages = [x.message for x in gamut.validate(p).findings if x.rule == "E19"]
    assert any("entries and its scale gamut_extra_d0" in m for m in messages), messages


@pytest.mark.parametrize("given, ok", [
    (np.array([2**53 + 1], dtype=object), [2**53 + 1]),
    (np.array([-2.0**63]), [-2**63]),
    (np.array([2**63], dtype=">u8"), None),
    (np.array([__import__("decimal").Decimal("9007199254740992.5")], dtype=object), None),
    (np.array([True]), None),
    (np.array([np.nan]), None),
    (np.array([np.inf]), None),
    (np.array([2.0**63], dtype=np.float32), None),
    (np.array([3.0], dtype=np.float16), [3]),
    (np.array(["1e3"], dtype=object), None),
    (np.array(["3"]), None),
    (np.array([], dtype=np.float64), []),
    (np.array(["2020-01-01"], dtype="M8[ns]"), None),
    (np.array([5], dtype="m8[ns]"), None),
])
def test_int64_conversion_is_exact_in_every_dtype(given, ok):
    if ok is None:
        with pytest.raises(gamut.GamutError) as e:
            _lib.int64_exactly(given, "n")
        assert e.value.rule == "E4"
    else:
        assert _lib.int64_exactly(given, "n").tolist() == ok


def test_nodes_and_cells_together_are_refused(tmp_path):
    p = str(tmp_path / "m.gamut")
    pts, cells = grid(3, 2)
    with gamut.create(p, writer="t", mesh="shared", per="fixed", coordinates={"units": "m", "axes": 2},
                      parameters={"x": "1"}, fields={"q": {"units": "1", "at": "node"}}) as s:
        s.set_mesh(pts, cells)
        s.add_run({"x": 1.0}, fields={"q": np.zeros(6)})
    with gamut.open(p) as f:
        with pytest.raises(gamut.GamutError, match="nodes or cells, not both"):
            f.get_field("q", nodes=[0], cells=[0])


def test_sites_are_chosen_by_where_the_field_lives(tmp_path):
    p = str(tmp_path / "m.gamut")
    pts, cells = grid(3, 2)
    with gamut.create(p, writer="t", mesh="shared", per="fixed", coordinates={"units": "m", "axes": 2},
                      parameters={"x": "1"}, fields={"q": {"units": "1", "at": "node"},
                                                     "c": {"units": "1", "at": "cell"}}) as s:
        s.set_mesh(pts, cells)
        s.add_run({"x": 1.0}, fields={"q": np.arange(6.0), "c": np.array([7.0, 8.0])})
    with gamut.open(p) as f:
        assert f.get_field("q", nodes=[1]).tolist() == [[1.0]]
        assert f.get_field("c", cells=[1]).tolist() == [[8.0]]
        with pytest.raises(gamut.GamutError, match="q is a node field: choose its sites with nodes, not cells"):
            f.get_field("q", cells=[0])
        with pytest.raises(gamut.GamutError, match="c is a cell field: choose its sites with cells, not nodes"):
            f.get_field("c", nodes=[0])
        # A run-table column is left to the core, which says it has no sites.
        with pytest.raises(gamut.GamutError, match="no sites"):
            f.get_field("x", nodes=[0])


def test_an_integer_past_2_53_is_refused_where_float64_would_round_it(tmp_path):
    p = str(tmp_path / "t.gamut")
    with gamut.create(p, writer="t", parameters={"x": {"units": "1", "dtype": "float64"}},
                      scalars={"y": "1"}) as s:
        s.add_runs({"x": np.array([2**53, -2**53], dtype=np.int64), "y": [1, 2]})
        for name, value in (("x", 2**53 + 1), ("y", 2**63 - 1), ("y", -2**63 + 1)):
            with pytest.raises(gamut.GamutError, match="not exact as a float64") as e:
                s.add_run({"x": 0, "y": 0, name: value})
            assert e.value.rule == "E4"
    with gamut.open(p) as f:
        assert f.get_parameter("x").tolist() == [2.0**53, -2.0**53]
        assert f.row_count == 2


def test_a_parameter_is_float64_whatever_values_come_first(tmp_path):
    # The README's sweep passes range() integers; a later 2.5 must still fit.
    p = str(tmp_path / "sweep.gamut")
    with gamut.create(p, writer="t", parameters={"alpha": {"units": "degree"},
                                                 "seed": {"units": "1", "dtype": "int64"}}) as s:
        for alpha in range(0, 11, 2):
            s.add_run({"alpha": alpha, "seed": alpha})
    with gamut.open(p, mode="a") as s:
        s.add_run({"alpha": 2.5, "seed": 3})
        with pytest.raises(gamut.GamutError, match="cannot be stored as int64") as e:
            s.add_run({"alpha": 1.0, "seed": 2.5})
        assert e.value.rule == "E4"
    with gamut.open(p) as f:
        assert f.describe("alpha")["dtype"] == "float64"
        assert f.describe("seed")["dtype"] == "int64"
        assert f.get_parameter("alpha").tolist() == [0.0, 2.0, 4.0, 6.0, 8.0, 10.0, 2.5]
        assert f.get_parameter("seed").dtype == np.int64


def test_a_missing_file_and_a_miscounted_column_say_so(tmp_path):
    with pytest.raises(gamut.GamutError, match="there is no file"):
        gamut.open(str(tmp_path / "nope.gamut"))
    with pytest.raises(gamut.GamutError, match="there is no file"):
        gamut.open(str(tmp_path / "nope.gamut"), mode="a")
    text = tmp_path / "notes.txt"
    text.write_text("not HDF5")
    with pytest.raises(gamut.GamutError, match="as an HDF5 file"):
        gamut.open(str(text))
    with gamut.create(str(tmp_path / "t.gamut"), writer="t", parameters={"x": "1"},
                      scalars={"y": "1"}) as s:
        with pytest.raises(gamut.GamutError, match="x: 2 values given for 1 run; give one per run"):
            s.add_run({"x": [1.0, 2.0]})
        with pytest.raises(gamut.GamutError, match="the same number of runs; given x 2, y 1"):
            s.add_runs({"x": [1.0, 2.0], "y": [1.0]})
        with pytest.raises(gamut.GamutError, match="y: 3 values given for 1 run"):
            s.add_run({"x": 1.0, "y": [1.0, 2.0, 3.0]})


def test_a_study_prints_what_it_is(tmp_path):
    p = str(tmp_path / "t.gamut")
    s = gamut.create(p, writer="t", parameters={"x": "1"})
    assert repr(s) == f"<gamut.Study {p!r}, open to add runs>"
    s.add_runs({"x": [1.0, 2.0]})
    s.close()
    assert repr(s) == f"<gamut.Study {p!r}, closed>"
    with gamut.open(p) as f:
        assert repr(f) == f"<gamut.Study {p!r} (data, table, 2 rows)>"


def test_integers_past_2_53_are_refused_on_every_path_to_a_float64(tmp_path):
    big = 2**53 + 1
    model = str(tmp_path / "model.gamut")
    with gamut.create_model(model, writer="t", parameters={"x": {"units": "1", "lower": 0, "upper": 1}},
                            scalars={"y": {"units": "1", "model": "fit", "output": "y"}}) as m:
        m.add_model("fit", legacy_nearest(), ["x"])     # inputs are refused before any type is looked up
    for given in ([big], np.array([big]), np.array([big], dtype=object),
                  np.array([np.int64(big)], dtype=object)):
        with pytest.raises(gamut.GamutError, match="not exact as a float64") as e:
            gamut.evaluate(model, {"x": given})
        assert e.value.rule == "E4"
    with pytest.raises(gamut.GamutError, match="coordinates: 9007199254740993 is not exact"):
        gamut.evaluate(model, {"x": [0.5]}, coordinates=np.array([[[big, 0]]]))
    p = str(tmp_path / "t.gamut")
    with gamut.create(p, writer="t", parameters={"x": {"units": "m"}, "n": {"units": "1", "dtype": "int64"}}) as s:
        for given in (big, np.int64(big), np.array(big)):
            with pytest.raises(gamut.GamutError, match="not exact as a float64") as e:
                s.add_run({"x": given, "n": 1})
            assert e.value.rule == "E4"
        s.add_run({"x": 2, "n": big})                          # an int64 parameter holds it exactly
        s.add_run({"x": np.int64(3), "n": np.int64(2**63 - 1)})
    with gamut.open(p) as f:
        assert f.get_parameter("x").tolist() == [2.0, 3.0]
        n = f.get_parameter("n")
        assert n.dtype == np.int64 and n.tolist() == [big, 2**63 - 1]


def test_add_run_refuses_unit_pairs_before_writing(tmp_path):
    p = str(tmp_path / "t.gamut")
    with gamut.create(p, writer="t", parameters={"x": "m"},
                      labels={"kind": {"categories": ["a", "b"]}}, scalars={"y": "1"}) as s:
        s.add_run({"x": 2, "kind": "b", "y": 1.0})
    with gamut.open(p, mode="a") as s:
        row = {"x": 1.0, "kind": "a", "y": 1.0}
        for name, pair in (("x", (2, "km")), ("x", (2**53 + 1, "m")), ("y", (1.0, "1"))):
            with pytest.raises(gamut.GamutError, match="pass the value alone") as e:
                s.add_run({**row, name: pair})
            assert e.value.rule == "" and e.value.path == name
        # A column of two labels still supplies two runs.
        s.add_runs({"x": (3.0, 4.0), "kind": ("a", "b"), "y": (0.5, 0.25)})
    with gamut.open(p) as f:
        assert f.get_parameter("x").tolist() == [2.0, 3.0, 4.0]
        assert f.get_label("kind").tolist() == ["b", "a", "b"]


def test_integer_constants_and_notes_stay_exact_or_are_refused(tmp_path):
    p = str(tmp_path / "c.gamut")
    with gamut.create(p, writer="t", parameters={"x": "1"},
                      constants={"c": (np.array(2**53 + 1), "1")}) as s:   # a 0-d array
        s.add_run({"x": 1.0})
        s.notes["n"] = np.uint64(2**63 - 1)
        for value in (2**64, np.uint64(2**64 - 1), -2**63 - 1):
            with pytest.raises(gamut.GamutError, match="outside int64's range"):
                s.notes["m"] = value
    with gamut.open(p) as f:
        assert f.get_constant("c") == 2**53 + 1
        assert f.notes["n"] == 2**63 - 1
    for value in (2**64, np.uint64(2**64 - 1)):
        with pytest.raises(gamut.GamutError, match="outside int64's range"):
            gamut.create(str(tmp_path / "d.gamut"), writer="t", parameters={"x": "1"},
                         constants={"c": (value, "1")})


def test_a_constant_given_with_the_runs_is_said_to_be_one(tmp_path):
    p = str(tmp_path / "c.gamut")
    with gamut.create(p, writer="t", parameters={"x": "1"}, constants={"area": (1.5, "m2")}) as s:
        with pytest.raises(gamut.GamutError, match="area is a constant of the study"):
            s.add_run({"x": 1.0, "area": 1.5})
        s.add_run({"x": 1.0})
    with gamut.open(p) as f:
        assert f.row_count == 1 and f.get_constant("area") == 1.5


def test_a_constant_of_a_number_type_gamut_does_not_read_leaves_the_rest_readable(tmp_path):
    h5py = pytest.importorskip("h5py")
    p, p2 = str(tmp_path / "c.gamut"), str(tmp_path / "d.gamut")
    for path in (p, p2):
        with gamut.create(path, writer="t", parameters={"x": "1"}, constants={"c": (1.5, "1"), "d": (2.5, "1")}) as s:
            s.add_run({"x": 1.0})
    odd = h5py.h5t.IEEE_F64LE.copy()     # as long double is on many machines, no standard type
    odd.set_ebias(1000)
    with h5py.File(p, "r+") as f:
        kept = {name: (f["c"].attrs[name], f["c"].attrs.get_id(name).dtype) for name in f["c"].attrs}
        del f["c"]
        h5py.h5d.create(f.id, b"c", odd, h5py.h5s.create(h5py.h5s.SCALAR))
        for name, (value, dtype) in kept.items():
            f["c"].attrs.create(name, value, dtype=dtype)
    with gamut.open(p) as f:
        assert f.get_parameter("x").tolist() == [1.0] and f.get_constant("d") == 2.5
        with pytest.raises(gamut.GamutError) as e:
            f.get_constant("c")
        assert e.value.rule == "E4"
    q = str(tmp_path / "q.gamut")
    for use in (lambda: gamut.extract(p, q, [0]), lambda: gamut.write_copy(p, q), lambda: gamut.append(p, p2)):
        with pytest.raises(gamut.GamutError) as e:       # never a copy that holds another value
            use()
        assert e.value.rule == "E4"
    assert not os.path.exists(q)


def test_the_c_interface_checks_every_length_it_is_given(tmp_path):
    p = str(tmp_path / "c.gamut")
    pts, cells = grid(3, 2)
    h = ctypes.c_void_p()
    _lib.call("gamut_create", _lib.b(p), b"t", b"shared", b"fixed", ctypes.byref(h))
    try:
        _lib.call("gamut_declare_coordinates", h, b"m", _lib.GAMUT_FLOAT64, 2, b"", b"")
        _lib.call("gamut_declare_result", h, b"q", b"node", b"1", _lib.GAMUT_FLOAT64, b"", b"", 0, 0.0,
                  b"", b"", b"", b"", -1, b"", b"")
        _lib.call("gamut_geometry_begin", h)
        buf = pts.ctypes.data_as(ctypes.c_void_p)
        for count in (pts.size - 1, pts.size + 2):        # a count that is not nodes x axes
            with pytest.raises(gamut.GamutError, match="coordinates given for 6 nodes of 2 axes") as e:
                _lib.call("gamut_geometry_points", h, _lib.GAMUT_FLOAT64, buf, count, 6, 2)
            assert e.value.rule == "E5"
        _lib.call("gamut_geometry_points", h, _lib.GAMUT_FLOAT64, buf, pts.size, 6, 2)
        _lib.call("gamut_set_mesh", h)
    finally:
        _lib.call("gamut_close", h)
    with gamut.open(p) as f:
        rank, shape = ctypes.c_int(), (ctypes.c_int64 * 4)()
        everything = _lib.Selection(None, "rows")
        with pytest.raises(gamut.GamutError, match="has 2 axes and room was given for 1"):
            _lib.call("gamut_shape", f._handle(), b"coordinates", everything.pointer(),
                      _lib.Selection(None, "sites").pointer(), ctypes.byref(rank), shape, 1)
        assert rank.value == 2                              # the rank needed is still given

    t = ctypes.c_void_p()
    _lib.call("gamut_tree_new", ctypes.byref(t))
    try:
        data = np.arange(6.0)
        dims = (ctypes.c_int64 * 2)(2, 3)
        with pytest.raises(gamut.GamutError, match="5 values given for a shape of 6"):
            _lib.call("gamut_tree_set_array", t, b"a", _lib.GAMUT_FLOAT64,
                      data.ctypes.data_as(ctypes.c_void_p), 5, 2, dims)
        _lib.call("gamut_tree_set_array", t, b"a", _lib.GAMUT_FLOAT64,
                  data.ctypes.data_as(ctypes.c_void_p), 6, 2, dims)
        dtype, rank, out = ctypes.c_int(), ctypes.c_int(), (ctypes.c_int64 * 8)()
        with pytest.raises(gamut.GamutError, match="has 2 axes and room was given for 1"):
            _lib.call("gamut_tree_array_info", t, b"a", ctypes.byref(dtype), ctypes.byref(rank), out, 1)
        assert rank.value == 2
        _lib.call("gamut_tree_array_info", t, b"a", ctypes.byref(dtype), ctypes.byref(rank), out, 8)
        assert (rank.value, out[0], out[1]) == (2, 2, 3)
    finally:
        _lib._lib.gamut_tree_free(t)


def test_cell_arrays_are_counted_by_their_elements_and_rank_is_always_given(tmp_path):
    pts = np.array([[0.0, 0.0], [1.0, 0.0], [0.0, 1.0]])
    with gamut.create(str(tmp_path / "m.gamut"), writer="t", mesh="shared", per="fixed",
                      coordinates={"units": "m", "axes": 2}) as s:
        # Two rows of no offsets are no offsets, not two.
        with pytest.raises(gamut.GamutError, match=r"one more entry than there are cells \(2\), not 0") as e:
            s.set_mesh(pts, ([5], np.empty((2, 0), dtype=np.int64), [0, 1, 2]))
        assert e.value.rule == "E5"
        s.set_mesh(pts, ([5], [0, 3], [0, 1, 2]))
    t = ctypes.c_void_p()
    _lib.call("gamut_tree_new", ctypes.byref(t))
    try:
        data, dims = np.zeros(6), (ctypes.c_int64 * 2)(2, 3)
        _lib.call("gamut_tree_set_array", t, b"a", _lib.GAMUT_FLOAT64,
                  data.ctypes.data_as(ctypes.c_void_p), 6, 2, dims)
        dtype, rank = ctypes.c_int(), ctypes.c_int(-123)
        with pytest.raises(gamut.GamutError, match="room was given for 0"):
            _lib.call("gamut_tree_array_info", t, b"a", ctypes.byref(dtype), ctypes.byref(rank), None, 0)
        assert rank.value == 2                              # asked with no room, the rank is still given
    finally:
        _lib._lib.gamut_tree_free(t)



def test_related_lists_a_vector_s_parts_not_their_statistics(tmp_path):
    # As Julia does: a std field that shares its source's vector is the std, not a part.
    p = str(tmp_path / "v.gamut")
    with gamut.create(p, writer="t", mesh="shared", per="fixed", coordinates={"units": "m", "axes": 3},
                      parameters={"x": "1"},
                      fields={"u_x": {"units": "m s-1", "at": "node", "vector": "u", "axis": "x"},
                              "u_y": {"units": "m s-1", "at": "node", "vector": "u", "axis": "y"},
                              "s_x": {"units": "m s-1", "at": "node", "of": "u_x", "statistic": "std",
                                      "vector": "u", "axis": "z"}}) as s:
        s.set_mesh(np.zeros((2, 3)))
        s.add_runs({"x": [1.0]}, fields={k: np.ones((1, 2)) for k in ("u_x", "u_y", "s_x")})
    with gamut.open(p) as f:
        r = f.related("u_x")
    assert r["std"] == "s_x" and sorted(r["vector"]) == ["u_x", "u_y"]


def test_related_keys_derivatives_by_what_they_are_taken_with_respect_to(tmp_path):
    # Two derivatives of one result are two entries, and a statistic this
    # version does not know describes nothing (spec section 17), in the core
    # every language asks.
    p = str(tmp_path / "d.gamut")
    with gamut.create(p, writer="t", parameters={"alpha": "degree", "beta": "degree"},
                      scalars={"cl": "1", "cl_k": {"units": "1", "of": "cl", "statistic": "std"},
                               "dcl_dalpha": {"units": "degree-1", "of": "cl", "with_respect_to": "alpha"},
                               "dcl_dbeta": {"units": "degree-1", "of": "cl", "with_respect_to": "beta"}}) as s:
        s.add_runs({"alpha": [0.0], "beta": [1.0], "cl": [0.1], "cl_k": [0.01], "dcl_dalpha": [0.11],
                    "dcl_dbeta": [0.02]})
    with h5py.File(p, "a") as h:
        h["cl_k"].attrs["statistic"] = "kurtosis"
    with gamut.open(p) as f:
        assert f.related("cl") == {"std": None, "quantiles": {},
                                   "derivatives": {"alpha": "dcl_dalpha", "beta": "dcl_dbeta"}, "vector": []}
        assert f.related("alpha") == {"std": None, "quantiles": {}, "derivatives": {}, "vector": []}
        with pytest.raises(gamut.GamutError):
            f.related("nothing")

