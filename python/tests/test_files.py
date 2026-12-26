"""append, extract and write_copy: each kind of file,
the refusals, ids, tables merged by name, and identity kept on a rewrite."""

from __future__ import annotations

import os

import numpy as np
import pytest

import gamut
from _model_types import Affine, Stored, legacy_nearest


def grid(nx, ny, scale=1.0):
    xs, ys = np.meshgrid(np.arange(nx) * scale, np.arange(ny) * scale)
    pts = np.stack([xs.ravel(), ys.ravel()], axis=1).astype(np.float64)
    conn = []
    for j in range(ny - 1):
        for i in range(nx - 1):
            a = j * nx + i
            conn += [a, a + 1, a + nx + 1, a + nx]
    n = (nx - 1) * (ny - 1)
    return pts, (np.full(n, 9, np.uint8), np.arange(0, 4 * n + 1, 4), np.array(conn))


def table(path, cases, xs):
    with gamut.create(path, writer="t", parameters={"x": "m"},
                       labels={"case": "categorical"}, scalars={"y": "1"}) as s:
        s.add_runs({"x": xs, "case": cases, "y": [2 * v for v in xs]})


def test_append_tables_merges_by_name_and_continues_ids(tmp_path):
    a, b = str(tmp_path / "a.gamut"), str(tmp_path / "b.gamut")
    table(a, ["p", "q"], [1.0, 2.0])
    table(b, ["r", "p", "r"], [3.0, 4.0, 5.0])
    with gamut.open(a, mode="a") as s:
        s.notes["kept"] = "yes"
    assert gamut.append(a, b) == 3
    with gamut.open(a) as f:
        assert f.row_count == 5
        assert f.get_row_ids().tolist() == [0, 1, 2, 3, 4]
        assert f.get_label("case").tolist() == ["p", "q", "r", "p", "r"]
        assert f.get_parameter("x").tolist() == [1.0, 2.0, 3.0, 4.0, 5.0]
        assert f.notes == {"kept": "yes"}
    assert not gamut.validate(a).findings


def test_append_refuses_other_declarations_and_changes_nothing(tmp_path):
    a, b, c = (str(tmp_path / n) for n in ("a.gamut", "b.gamut", "c.gamut"))
    table(a, ["p"], [1.0])
    with gamut.create(b, writer="t", parameters={"x": "cm"}, labels={"case": "categorical"},
                       scalars={"y": "1"}) as s:
        s.add_run({"x": 1.0, "case": "p", "y": 1.0})
    with pytest.raises(gamut.GamutError, match="parameter x") as e:
        gamut.append(a, b)
    assert e.value.path == "x"
    with gamut.create_model(c, writer="t", parameters={"x": {"units": "m", "lower": 0, "upper": 1}},
                             scalars={"y": {"units": "1", "model": "m", "output": "y"}}) as mf:
        mf.add_model("m", legacy_nearest(), ["x"])
    with pytest.raises(gamut.GamutError) as e:
        gamut.append(a, c)
    assert e.value.rule in ("E16", "")
    with pytest.raises(gamut.GamutError, match="one file"):
        gamut.append(a, a)
    with gamut.open(a) as f:
        assert f.row_count == 1
    assert not gamut.validate(a).findings


def test_append_refuses_an_invalid_source(tmp_path):
    import h5py
    a, b = str(tmp_path / "a.gamut"), str(tmp_path / "b.gamut")
    table(a, ["p"], [1.0])
    table(b, ["p"], [2.0])
    with h5py.File(b, "r+") as h:
        h["x"].attrs["units"] = np.bytes_(b"m//s")
    with pytest.raises(gamut.GamutError) as e:
        gamut.append(a, b)
    assert e.value.rule in ("E3", "E7") and "not copied" in str(e.value)


def shared(path, points, fields):
    pts, cells = grid(3, 2)
    with gamut.create(path, writer="t", mesh="shared", per="fixed",
                       coordinates={"units": "m", "axes": 2}, parameters={"m": "1"},
                       fields={"p": {"units": "Pa", "at": "node"}}) as s:
        s.set_mesh(points, cells)
        s.add_runs({"m": np.arange(len(fields), dtype=float)}, fields={"p": fields})


def test_append_shared_mesh_needs_the_same_geometry(tmp_path):
    pts, _ = grid(3, 2)
    a, b, c = (str(tmp_path / n) for n in ("a.gamut", "b.gamut", "c.gamut"))
    shared(a, pts, np.ones((2, 6)))
    shared(b, pts, np.full((3, 6), 2.0))
    shared(c, pts * 2, np.ones((1, 6)))
    assert gamut.append(a, b) == 3
    with pytest.raises(gamut.GamutError, match="coordinates"):
        gamut.append(a, c)
    with gamut.open(a) as f:
        assert f.row_count == 5
        np.testing.assert_array_equal(f.get_field("p")[2:], np.full((3, 6), 2.0))
    assert not gamut.validate(a).findings


def family(path, members, scale):
    pts, cells = grid(2, 2)
    with gamut.create(path, writer="t", mesh="shared", per="group:member",
                       coordinates={"units": "m", "axes": 2},
                       labels={"member": "group"}, parameters={"mach": "1"},
                       fields={"p": {"units": "Pa", "at": "node"}}) as s:
        s.set_mesh(cells=cells, n_nodes=4)
        s.add_runs({"member": members, "mach": np.arange(len(members), dtype=float)},
                   fields={"p": np.ones((len(members), 4))},
                   points=[pts * scale[m] for m in members])


def test_append_family_shares_member_geometry(tmp_path):
    scale = {"a": 1.0, "b": 2.0, "c": 3.0}
    a, b, c = (str(tmp_path / n) for n in ("a.gamut", "b.gamut", "c.gamut"))
    family(a, ["a", "b"], scale)
    family(b, ["b", "c", "c"], scale)
    family(c, ["a"], {"a": 9.0})
    assert gamut.append(a, b) == 3
    with gamut.open(a) as f:
        assert f.get_label("member").tolist() == ["a", "b", "b", "c", "c"]
        pts, _ = grid(2, 2)
        np.testing.assert_array_equal(f.get_points(row=3), pts * 3.0)
        np.testing.assert_array_equal(f.get_points(row=2), pts * 2.0)
    with pytest.raises(gamut.GamutError, match="other geometry") as e:
        gamut.append(a, c)
    assert e.value.path == "member"
    assert not gamut.validate(a).findings


@pytest.mark.parametrize("change, says", [
    (lambda h: h["member"].__setitem__(0, 7), "row 0 (counting from 0) has code 7, outside its table"),
    (lambda h: h["member"].__setitem__(1, -1), "row 1 (counting from 0) has code -1, outside its table"),
    (lambda h: h["member"].attrs.__delitem__("category"), "its category names no table"),
])
def test_append_names_a_destination_label_that_does_not_fit_its_table(tmp_path, change, says):
    h5py = pytest.importorskip("h5py")
    scale = {"a": 1.0, "b": 2.0}
    a, b = str(tmp_path / "a.gamut"), str(tmp_path / "b.gamut")
    family(a, ["a", "b"], scale)
    family(b, ["b"], scale)
    with h5py.File(a, "r+") as h:
        change(h)
    with pytest.raises(gamut.GamutError) as e:
        gamut.append(a, b)
    assert (e.value.rule, e.value.message) == ("E9", f"member: in the destination, {says}")


@pytest.mark.parametrize("code", [2, -1])
def test_a_table_does_not_grow_over_codes_that_name_nothing(tmp_path, code):
    h5py = pytest.importorskip("h5py")
    a, b = str(tmp_path / "a.gamut"), str(tmp_path / "b.gamut")
    table(a, ["p", "q"], [1.0, 2.0])
    table(b, ["r"], [3.0])
    with h5py.File(a, "r+") as h:
        h["case"][1] = code
    before = open(a, "rb").read()

    def by_hand():
        with gamut.open(a, mode="a") as s:
            s.add_run({"x": 3.0, "case": "r", "y": 6.0})

    for grow in (lambda: gamut.append(a, b), by_hand):
        with pytest.raises(gamut.GamutError, match=rf"row 1 .* has code {code}, outside its table") as e:
            grow()
        assert (e.value.rule, e.value.path) == ("E9", "case")
        if grow is not by_hand:
            assert open(a, "rb").read() == before
    with gamut.open(a, mode="a") as s:            # a name the table has takes no code
        s.add_run({"x": 3.0, "case": "p", "y": 6.0})
    with gamut.open(a) as f:
        assert f.get_label_codes("case").tolist() == [0, code, 0] and f.categories("case") == ["p", "q"]


def changing(path, sizes, start=0.0):
    with gamut.create(path, writer="t", mesh="changing", per="run",
                       coordinates={"units": "m", "axes": 2}, parameters={"r": "m"},
                       mesh_labels={"zone": {"at": "cell", "categories": ["in", "out"]}},
                       fields={"p": {"units": "Pa", "at": "node"}}) as s:
        for k, n in enumerate(sizes):
            pts, cells = grid(n, n)
            ncell = len(cells[0])
            s.add_run({"r": start + k}, fields={"p": np.arange(n * n) + 100.0 * k},
                      points=pts, cells=cells, mesh_labels={"zone": np.arange(ncell) % 2})


def test_append_and_extract_changing_mesh(tmp_path):
    a, b, e = (str(tmp_path / n) for n in ("a.gamut", "b.gamut", "e.gamut"))
    changing(a, [3, 2])
    changing(b, [4], start=10.0)
    assert gamut.append(a, b) == 1
    with gamut.open(a) as f:
        assert f.row_count == 3
        np.testing.assert_array_equal(f.get_field("p", rows=2), np.arange(16.0))
        assert f.get_points(row=2).shape == (16, 2)
        assert f.get_mesh_label("zone", row=2).tolist() == [0, 1, 0, 1, 0, 1, 0, 1, 0]
    assert not gamut.validate(a).findings
    gamut.extract(a, e, [0, 2])
    with gamut.open(a) as f, gamut.open(e) as g:
        assert g.row_count == 2 and g.get_row_ids().tolist() == [0, 2]
        for r_src, r_dst in ((0, 0), (2, 1)):
            np.testing.assert_array_equal(f.get_field("p", rows=r_src), g.get_field("p", rows=r_dst))
            for x, y in zip(f.get_cells(row=r_src), g.get_cells(row=r_dst)):
                np.testing.assert_array_equal(x, y)
    assert not gamut.validate(e).findings


def test_extract_keeps_ids_and_whole_tables(tmp_path):
    scale = {"a": 1.0, "b": 2.0, "c": 3.0}
    a, e = str(tmp_path / "a.gamut"), str(tmp_path / "e.gamut")
    family(a, ["a", "b", "c", "b"], scale)
    gamut.extract(a, e, slice(2, 4))
    with gamut.open(e) as g:
        assert g.get_row_ids().tolist() == [2, 3]
        assert g.get_label("member").tolist() == ["c", "b"]
        assert g.get_label_codes("member").tolist() == [2, 1]        # codes keep their meaning
        pts, _ = grid(2, 2)
        np.testing.assert_array_equal(g.get_points(row=0), pts * 3.0)
        np.testing.assert_array_equal(g.get_points(row=1), pts * 2.0)
    assert not gamut.validate(e).findings
    with gamut.open(e, mode="a") as s:                               # ids continue past the kept ones
        assert s.add_run({"member": "a", "mach": 9.0}, fields={"p": np.zeros(4)},
                         points=grid(2, 2)[0]) == 4


def test_write_copy_restores_the_layout_and_keeps_identity(tmp_path):
    import h5py
    a, c = str(tmp_path / "a.gamut"), str(tmp_path / "c.gamut")
    with gamut.create(a, writer="solver", parameters={"x": "m"}, scalars={"y": "1"},
                       title="grown") as s:
        s.add_run({"x": 0.0, "y": 0.0})
        s.notes["solver"] = "v2"
        s.set_private("log", b"\x00\x01raw")
    for k in range(1, 120):
        with gamut.open(a, mode="a") as s:
            s.add_run({"x": float(k), "y": 2.0 * k})
    # Another writer's layout: y rewritten in chunks larger than the default.
    with h5py.File(a, "r+") as h:
        data = h["y"][:]
        attrs = {k: h["y"].attrs[k] for k in h["y"].attrs if k != "DIMENSION_LIST"}
        h["y"].dims[0].detach_scale(h["row"])
        del h["y"]
        d = h.create_dataset("y", data=data, maxshape=(None,), chunks=(8192,),
                             compression="gzip", compression_opts=1, shuffle=True)
        for k, v in attrs.items():
            raw = v.encode() if isinstance(v, str) else v
            d.attrs.create(k, np.array(raw, dtype=h5py.string_dtype("utf-8", len(raw)))
                           if isinstance(raw, bytes) else raw)
        d.dims[0].attach_scale(h["row"])
    assert {f.rule for f in gamut.validate(a).findings} == {"W6"}
    gamut.write_copy(a, c)
    with gamut.open(a) as f, gamut.open(c) as g:
        assert f.describe()["file_id"] == g.describe()["file_id"]
        assert f.describe()["created"] == g.describe()["created"]
        assert g.describe()["writer"] == "solver" and g.describe()["title"] == "grown"
        np.testing.assert_array_equal(f.get_scalar("y"), g.get_scalar("y"))
        np.testing.assert_array_equal(f.get_row_ids(), g.get_row_ids())
        assert g.notes == {"solver": "v2"} and g.get_private("log") == b"\x00\x01raw"
    assert not gamut.validate(c).findings             # the default chunks again


def test_extract_and_write_copy_keep_the_portion_marking(tmp_path):
    a, e, c = (str(tmp_path / n) for n in ("a.gamut", "e.gamut", "c.gamut"))
    with gamut.create(a, writer="t", parameters={"x": "m"}, scalars={"y": "1"},
                       portion_marking="Example marking") as s:
        s.add_runs({"x": [1.0, 2.0, 3.0], "y": [1.0, 4.0, 9.0]})
    gamut.extract(a, e, [0, 2])
    gamut.write_copy(a, c)
    for path in (e, c):
        with gamut.open(path) as f:
            assert f.describe()["portion_marking"] == "Example marking"
        assert not gamut.validate(path).findings



def marked(path, marking, x=1.0):
    with gamut.create(path, writer="t", parameters={"x": "m"}, scalars={"y": "1"},
                       portion_marking=marking) as s:
        s.add_runs({"x": [x], "y": [2 * x]})


def test_append_keeps_a_marking_or_states_one(tmp_path):
    """Spec section 11.5: a marked source whose marking is not the
    destination's is refused (E27) and the destination left as it was; an
    unmarked source takes the destination's; `marking` states the result's."""
    a, b, u, a2 = (str(tmp_path / n) for n in ("a.gamut", "b.gamut", "u.gamut", "a2.gamut"))
    marked(a, "PLACEHOLDER-A")
    marked(b, "PLACEHOLDER-B")
    marked(u, None)
    marked(a2, "PLACEHOLDER-A")
    for dst, src, stated, rule in ((u, a, None, "E27"), (a, b, None, "E27"), (a, b, "", "")):
        before = open(dst, "rb").read()
        with pytest.raises(gamut.GamutError) as e:
            gamut.append(dst, src, marking=stated)
        assert e.value.rule == rule and open(dst, "rb").read() == before
    assert "marking" in str(e.value)
    assert gamut.append(a, a2) == 1 and gamut.append(a, u) == 1
    assert gamut.append(a, b, marking="PLACEHOLDER-C") == 1
    with gamut.open(a) as f:
        assert f.describe()["portion_marking"] == "PLACEHOLDER-C" and f.row_count == 4
    assert not gamut.validate(a).findings

def test_write_copy_of_a_model_file_evaluates_the_same(tmp_path):
    m, c = str(tmp_path / "m.gamut"), str(tmp_path / "c.gamut")
    with gamut.create_model(m, writer="t", parameters={"x": {"units": "1", "lower": 0, "upper": 1}},
                             scalars={"y": {"units": "1", "model": "fit", "output": "y"}}) as mf:
        mf.add_model("fit", Affine("x", {"y": (1.0, 5.0)}), ["x"])
    gamut.write_copy(m, c)
    gamut.register_model_type(Affine)
    with gamut.evaluate(m, {"x": [0.2, 0.8]}) as a, gamut.evaluate(c, {"x": [0.2, 0.8]}) as b:
        assert a.get_scalar("y").tolist() == b.get_scalar("y").tolist() == [2.0, 5.0]
    assert not gamut.validate(c).findings


def whole_source(path):
    """A valid one-row file holding, beside the study, what write_copy
    carries: an array's scale, a table, private records and each kind of note."""
    with gamut.create(path, writer="t", parameters={"x": "m"}, scalars={"y": "1"},
                       labels={"case": "categorical"},
                       arrays={"wall": {"units": "K", "length": 2}}) as s:
        s.add_runs({"x": [1.5], "case": ["a"], "wall": [[300.0, 310.0]], "y": [3.0]})
        s.notes["solver"] = "v2"
        s.notes["empty"] = ""
        s.notes["iterations"] = 4000
        s.notes["residual"] = 1.5e-6
        s.set_private("log", b"\x00\x01raw")
        s.set_private("blank", b"")


def _text(value):
    """A string attribute as spec section 9.2 encodes it."""
    import h5py
    raw = value.encode()
    return np.array(raw, dtype=h5py.string_dtype("utf-8", max(1, len(raw))))


@pytest.mark.parametrize("reference", [np.int64(1), np.array([b"a", b"b"])])
def test_unreadable_parent_is_not_an_ordinary_append_target(tmp_path, reference):
    import h5py
    dst, src = tmp_path / "dst.gamut", tmp_path / "src.gamut"
    for path in (dst, src):
        whole_source(str(path))
    with h5py.File(dst, "r+") as h:
        h.attrs.create("evaluated_from", reference)
    before = dst.read_bytes()
    with pytest.raises(gamut.GamutError, match="evaluated_from"):
        gamut.open(str(dst), mode="a")
    with pytest.raises(gamut.GamutError, match="evaluated_from"):
        gamut.append(str(dst), str(src), marking="replacement")
    assert dst.read_bytes() == before
    with h5py.File(dst, "r+") as h:
        del h.attrs["evaluated_from"]
        h.attrs.create("evaluated_from", _text(""))
    assert gamut.append(str(dst), str(src)) == 1


@pytest.mark.parametrize("marking", [np.int64(1), np.array([b"a", b"b"])])
def test_append_refuses_a_malformed_destination_marking(tmp_path, marking):
    import h5py
    dst, src = tmp_path / "dst.gamut", tmp_path / "src.gamut"
    for path in (dst, src):
        whole_source(str(path))
    with h5py.File(dst, "r+") as h:
        h.attrs.create("portion_marking", marking)
    before = dst.read_bytes()
    for stated in (None, "replacement"):
        with pytest.raises(gamut.GamutError, match="E3: portion_marking"):
            gamut.append(str(dst), str(src), marking=stated)
    assert dst.read_bytes() == before
    with h5py.File(dst, "r+") as h:
        del h.attrs["portion_marking"]
        h.attrs.create("portion_marking", _text("Example marking"))
    assert gamut.append(str(dst), str(src)) == 1
    with gamut.open(str(dst)) as f:
        assert f.describe()["portion_marking"] == "Example marking" and f.row_count == 2


def _unused_table(h):
    import h5py
    scale = h.create_dataset("category_extra", shape=(1,), maxshape=(None,), dtype=">f4",
                             chunks=(1,), track_order=True)
    scale.make_scale("This is a netCDF dimension but not a netCDF variable.%10d" % 1)
    t = h.create_dataset("categories/extra", data=np.array([b"a"], dtype=h5py.string_dtype("utf-8", 1)),
                         maxshape=(None,), chunks=(1,))
    t.dims[0].attach_scale(scale)


def _filled_scale(h):
    """The array's scale again without values, now with a fill value."""
    h["wall"].dims[1].detach_scale(h["gamut_wall_d1"])
    del h["gamut_wall_d1"]
    scale = h.create_dataset("gamut_wall_d1", shape=(2,), dtype=">f4", fillvalue=-1, track_order=True)
    scale.make_scale("This is a netCDF dimension but not a netCDF variable.%10d" % 2)
    h["wall"].dims[1].attach_scale(scale)


# Each changes whole_source into a valid file write_copy cannot copy whole:
# the change, the path the refusal names, and its rule (W5 where validation
# reports the object).
UNCARRIED = {
    "nested private dataset": (
        lambda h: h.create_dataset("private/series/probe", data=np.arange(3.0)), "private/series", ""),
    "attribute on a private record": (
        lambda h: h["private/log"].attrs.create("encoding", np.int64(1)), "private/log", ""),
    "attribute on /private": (lambda h: h["private"].attrs.create("owner", np.int64(1)), "private", ""),
    "vector note": (lambda h: h["notes"].attrs.create("pair", np.array([1, 2], "<i8")), "notes/pair", "W5"),
    "int32 note": (lambda h: h["notes"].attrs.create("count", np.int32(3)), "notes/count", ""),
    "variable-length note": (lambda h: h["notes"].attrs.__setitem__("comment", "hi"), "notes/comment", ""),
    "dataset in /notes": (lambda h: h.create_dataset("notes/table", data=np.arange(2.0)), "notes/table", ""),
    "VTKHDF view": (lambda h: h.create_group("VTKHDF/Steps"), "VTKHDF", ""),
    "table no label uses": (_unused_table, "categories/extra", ""),
    "values on an array's scale": (
        lambda h: h["gamut_wall_d1"].__setitem__(slice(None), [400.0, 500.0]), "gamut_wall_d1", ""),
    "attribute on a scale": (
        lambda h: h["gamut_wall_d1"].attrs.create("units", np.bytes_(b"nm")), "gamut_wall_d1", ""),
    "fill value on an array's scale": (_filled_scale, "gamut_wall_d1", ""),
    "two names for a private record": (
        lambda h: h.__setitem__("private/alias", h["private/log"]), "private/alias", ""),
    "attribute on /categories": (
        lambda h: h["categories"].attrs.create("description", np.bytes_(b"codes")), "categories", ""),
    "two names for a parameter": (lambda h: h.__setitem__("x2", h["x"]), "x", ""),
    "coordinates other than a writer's": (
        lambda h: h["y"].attrs.create("coordinates", _text("x")), "y", ""),
    "unknown root group": (lambda h: h.create_group("calibration"), "calibration", "W5"),
    "unknown attribute": (lambda h: h["x"].attrs.create("colour", np.int64(1)), "x", "W5"),
    "unknown root attribute": (lambda h: h.attrs.create("campaign", np.int64(1)), "", "W5"),
}


@pytest.mark.parametrize("change, path, rule", UNCARRIED.values(), ids=list(UNCARRIED))
def test_write_copy_refuses_a_file_it_cannot_copy_whole(tmp_path, change, path, rule):
    import h5py
    a, c = str(tmp_path / "a.gamut"), str(tmp_path / "c.gamut")
    whole_source(a)
    with h5py.File(a, "r+") as h:
        change(h)
    assert not [f for f in gamut.validate(a).findings if f.severity == "error"]
    before = open(a, "rb").read()
    with pytest.raises(gamut.GamutError, match="write_copy keeps the file's identity") as e:
        gamut.write_copy(a, c)
    assert (e.value.rule, e.value.path) == (rule, path)
    assert not os.path.exists(c)
    assert open(a, "rb").read() == before
    with gamut.open(a) as f:                                # read as before
        assert f.get_scalar("y").tolist() == [3.0] and f.get_private("log") == b"\x00\x01raw"


def test_write_copy_names_the_first_object_it_would_leave_out(tmp_path):
    import h5py
    a, c = str(tmp_path / "a.gamut"), str(tmp_path / "c.gamut")
    whole_source(a)
    with h5py.File(a, "r+") as h:
        h.create_group("private/zeta")
        h.create_dataset("private/series/probe", data=np.arange(3.0))
    with pytest.raises(gamut.GamutError) as e:
        gamut.write_copy(a, c)
    assert e.value.path == "private/series" and "zeta" not in str(e.value)
    assert not os.path.exists(c)


def test_write_copy_keeps_what_it_carries_beside_other_warnings(tmp_path):
    import h5py
    a, c = str(tmp_path / "a.gamut"), str(tmp_path / "c.gamut")
    whole_source(a)
    with h5py.File(a, "r+") as h:
        h["y"][0] = np.nan                                  # W3, nothing a copy leaves out
        h["notes"].attrs["added"] = np.int64(7)             # notes another tool wrote, as §9.2 encodes them
        h["notes"].attrs["ratio"] = 0.25
        h["notes"].attrs.create("tool", np.array(b"h5", dtype=h5py.string_dtype("utf-8", 2)))
    assert {f.rule for f in gamut.validate(a).findings} == {"W3"}
    gamut.write_copy(a, c)
    with gamut.open(a) as f, gamut.open(c) as g:
        assert g.describe()["file_id"] == f.describe()["file_id"]
        assert g.notes == f.notes == {"solver": "v2", "empty": "", "iterations": 4000,
                                      "residual": 1.5e-6, "added": 7, "ratio": 0.25, "tool": "h5"}
        assert {n: g.get_private(n) for n in g.private_names()} == {"log": b"\x00\x01raw", "blank": b""}
        assert g.get_parameter("x").tolist() == [1.5] and g.get_label("case").tolist() == ["a"]
        assert g.get_array("wall").tolist() == [[300.0, 310.0]]
        assert np.isnan(g.get_scalar("y")).tolist() == [True]
    assert {f.rule for f in gamut.validate(c).findings} == {"W3"}


def test_write_copy_of_a_model_file_refuses_what_it_would_leave_out(tmp_path):
    import h5py
    m, c = str(tmp_path / "m.gamut"), str(tmp_path / "c.gamut")
    with gamut.create_model(m, writer="t", parameters={"x": {"units": "1", "lower": 0, "upper": 1}},
                             scalars={"y": {"units": "1", "model": "fit", "output": "y"}}) as mf:
        mf.add_model("fit", Affine("x", {"y": (1.0, 5.0)}), ["x"])
    with h5py.File(m, "r+") as h:
        h.create_group("private/series")
    with pytest.raises(gamut.GamutError) as e:
        gamut.write_copy(m, c)
    assert e.value.path == "private/series" and not os.path.exists(c)


def described_model(path):
    """A model file whose model data holds an array and descriptions, at its
    top level and in a nested dictionary."""
    with gamut.create_model(path, writer="t", parameters={"x": {"units": "1", "lower": 0, "upper": 1}},
                             scalars={"y": {"units": "1", "model": "fit", "output": "y"}}) as mf:
        mf.add_model("fit", Stored("tests.stored", {"description": "a line", "coeffs": np.array([1.0, 2.0]),
                                                   "meta": {"description": "nested"}}), ["x"])


def shared_source(path):
    shared(path, grid(3, 2)[0], np.ones((1, 6)))


def zoned_source(path):
    """A changing mesh without runs: no zone code needs an entry of its table."""
    zoned(path, ["in", "out"], None, rows=0)


def _empty_zone_table(h):
    h["categories/zone"].resize((0,))
    h["category_zone"].resize((0,))


def test_write_copy_keeps_model_data_descriptions(tmp_path):
    m, c = str(tmp_path / "m.gamut"), str(tmp_path / "c.gamut")
    described_model(m)
    gamut.write_copy(m, c)
    with gamut.open(c) as g:
        numbers = g.model_numbers("fit")
    assert numbers["description"] == "a line" and numbers["meta"] == {"description": "nested"}
    assert np.asarray(numbers["coeffs"]).tolist() == [1.0, 2.0]
    assert not gamut.validate(c).findings


def timed_source(path):
    with gamut.create(path, writer="t", parameters={"t": {"units": "s", "role": "time"}},
                       scalars={"p": "Pa", "spread": {"units": "Pa", "of": "p", "statistic": "std"}}) as s:
        s.add_runs({"t": [0.0], "p": [10.0], "spread": [1.0]})


def _fill_record(h, path):
    """Replace one record with a partially written one of the same type."""
    d = h[path]
    scales = list(d.dims[0].values())
    for scale in scales:
        d.dims[0].detach_scale(scale)
    del h[path]
    record = h.create_dataset(path, d.shape, dtype=d.dtype, fillvalue=17, track_order=True)
    record[0] = d[0]
    for scale in scales:
        record.dims[0].attach_scale(scale)


def test_extract_distinguishes_missing_private_from_a_record_at_the_root(tmp_path):
    import h5py
    src, out = tmp_path / "study.gamut", tmp_path / "subset.gamut"
    timed_source(str(src))
    with h5py.File(src, "r+") as h:
        if "private" in h:
            del h["private"]
    gamut.extract(str(src), str(out), [0])
    assert out.is_file()
    with h5py.File(src, "r+") as h:
        h.create_dataset("private", data=np.array([1, 2, 3], dtype=np.uint8))
    with pytest.raises(gamut.GamutError, match="private records require a group") as exc:
        gamut.extract(str(src), str(tmp_path / "missing" / "out.gamut"), [0])
    assert exc.value.path == "private"


def test_extract_refuses_private_fill_before_creating_output(tmp_path):
    import h5py
    src, out = tmp_path / "study.gamut", tmp_path / "subset.gamut"
    whole_source(str(src))
    with h5py.File(src, "r+") as h:
        _fill_record(h, "private/log")
    with pytest.raises(gamut.GamutError, match="custom fill value") as e:
        gamut.extract(str(src), str(out), [0])
    assert e.value.path == "private/log"
    assert not out.exists()


def _nested_collision(h):
    meta = h["models/fit/meta"]
    meta.attrs["option"] = np.int64(17)
    meta.create_group("option")


# Accepted sources whose extra declarations the writer cannot represent.
UNWRITTEN = {
    "empty model description": (
        described_model, lambda h: h["models/fit"].attrs.create("repr", _text("")), "models/fit"),
    "empty time group": (timed_source, lambda h: h["t"].attrs.create("run_group", _text("")), "t"),
    "empty statistic method": (
        timed_source, lambda h: h["spread"].attrs.create("method", _text("")), "spread"),
    "array hides a scalar": (
        described_model, lambda h: h["models/fit"].attrs.create("coeffs", np.int64(17)),
        "models/fit/coeffs"),
    "group hides a scalar": (
        described_model, lambda h: h["models/fit"].attrs.create("meta", np.int64(17)),
        "models/fit/meta"),
    "nested key repeated": (described_model, _nested_collision, "models/fit/meta/option"),
    "private record with fill": (
        whole_source, lambda h: _fill_record(h, "private/log"), "private/log"),
    "boolean outside 0 and 1": (
        described_model, lambda h: h["models/fit"].attrs.create("flag", np.int8(2)),
        "models/fit/flag"),
    "empty group reference": (
        whole_source, lambda h: h.attrs.create("generalisation_group", _text("")), ""),
    "attribute on /models": (
        described_model, lambda h: h["models"].attrs.create("description", np.bytes_(b"fits")), "models"),
    "attribute on a model-data array": (
        described_model, lambda h: h["models/fit/coeffs"].attrs.create("description", np.bytes_(b"slope")),
        "models/fit/coeffs"),
    "attribute on /mesh/node_fields": (
        shared_source, lambda h: h["mesh/node_fields"].attrs.create("description", np.bytes_(b"fields")),
        "mesh/node_fields"),
    "coordinates on a field": (
        shared_source, lambda h: h["mesh/node_fields/p"].attrs.create("coordinates", _text("m")),
        "node_fields/p"),
    "two names for a field": (
        shared_source, lambda h: h["mesh/node_fields"].__setitem__("q", h["mesh/node_fields/p"]),
        "mesh/node_fields/p"),
    "evaluated_from in a model file": (
        described_model, lambda h: h.attrs.create("evaluated_from", _text("0f3a")), ""),
    "empty evaluated_from in a model file": (
        described_model, lambda h: h.attrs.create("evaluated_from", _text("")), ""),
    "model-data boolean that is not a scalar": (
        described_model, lambda h: h["models/fit"].attrs.create("flag", np.array([1], np.int8)),
        "models/fit"),
    "mesh label naming another table": (
        zoned_source, lambda h: (_unused_table(h),
                                 h["mesh/cell_labels/zone"].attrs.create("category", _text("extra"))),
        "cell_labels/zone"),
    "mesh label with an empty category": (
        zoned_source, lambda h: h["mesh/cell_labels/zone"].attrs.create("category", _text("")),
        "cell_labels/zone"),
    "mesh label with an empty table": (zoned_source, _empty_zone_table, "cell_labels/zone"),
}


@pytest.mark.parametrize("source, change, path", UNWRITTEN.values(), ids=list(UNWRITTEN))
def test_write_copy_refuses_attributes_it_does_not_write(tmp_path, source, change, path):
    import h5py
    a, c = str(tmp_path / "a.gamut"), str(tmp_path / "c.gamut")
    source(a)
    gamut.write_copy(a, c)                                  # copied before the change
    os.remove(c)
    with h5py.File(a, "r+") as h:
        change(h)
    assert not [f for f in gamut.validate(a).findings if f.severity == "error"]
    with pytest.raises(gamut.GamutError, match="write_copy keeps the file's identity") as e:
        gamut.write_copy(a, c)
    assert (e.value.rule, e.value.path) == ("", path)
    assert not os.path.exists(c)


@pytest.mark.parametrize("make, link", [(whole_source, "evaluated_from"), (described_model, "trained_on")])
def test_write_copy_distinguishes_empty_attributes_from_absent_ones(tmp_path, make, link):
    import h5py
    a, c = str(tmp_path / "a.gamut"), str(tmp_path / "c.gamut")
    make(a)
    with h5py.File(a, "r+") as h:
        h.attrs.create("title", _text(""))
        h.attrs.create(link, _text(""))
    gamut.write_copy(a, c)
    with h5py.File(c) as h:
        assert h.attrs["title"] == h.attrs[link] == b""
        assert "license" not in h.attrs


def test_write_copy_refuses_labels_on_each_others_tables(tmp_path):
    """A copy names each label's table after its label, so it would point
    these labels back at the tables of their own names."""
    import h5py
    a, c = str(tmp_path / "a.gamut"), str(tmp_path / "c.gamut")
    with gamut.create(a, writer="t", parameters={"x": "m"}, scalars={"y": "1"},
                       labels={"left": "categorical", "rear": "categorical"}) as s:
        s.add_runs({"x": [1.0], "left": ["open"], "rear": ["shut"], "y": [2.0]})
    with h5py.File(a, "r+") as h:
        h["left"].attrs.create("category", _text("rear"))
        h["rear"].attrs.create("category", _text("left"))
    with gamut.open(a) as f:
        assert f.get_label("left").tolist() == ["shut"]
    assert not [f for f in gamut.validate(a).findings if f.severity == "error"]
    with pytest.raises(gamut.GamutError, match="write_copy keeps the file's identity") as e:
        gamut.write_copy(a, c)
    assert (e.value.rule, e.value.path) == ("", "left") and '"rear"' in str(e.value)
    assert not os.path.exists(c)


def test_write_copy_gives_scalars_the_coordinates_a_writer_gives(tmp_path):
    import h5py
    a, c = str(tmp_path / "a.gamut"), str(tmp_path / "c.gamut")
    whole_source(a)
    with h5py.File(a, "r+") as h:
        del h["y"].attrs["coordinates"]                     # optional (spec section 10.1)
    gamut.write_copy(a, c)
    with h5py.File(c, "r") as h:
        assert h["y"].attrs["coordinates"] == b"case x"
    assert not gamut.validate(c).findings


def test_command_line_append_and_smaller_study(tmp_path, capsys):
    import json
    from gamut import cli
    a, b, s = (str(tmp_path / n) for n in ("a.gamut", "b.gamut", "s.gamut"))
    table(a, ["p", "q"], [1.0, 2.0])
    table(b, ["r"], [3.0])
    assert cli.main(["append", a, b, "--json"]) == 0
    assert json.loads(capsys.readouterr().out)["rows"] == 1
    assert cli.main(["get", a, "--where", "x > 1.5", "-o", s, "--json"]) == 0
    assert json.loads(capsys.readouterr().out) == {"wrote": s, "rows": 2}
    with gamut.open(s) as f:
        assert f.get_row_ids().tolist() == [1, 2] and f.get_label("case").tolist() == ["q", "r"]
    assert cli.main(["get", a, "x", "-o", str(tmp_path / "t.gamut"), "--json"]) != 0


def zoned(path, categories, codes, rows=1):
    pts, cells = grid(3, 2)
    with gamut.create(path, writer="t", mesh="changing", per="run",
                       coordinates={"units": "m", "axes": 2}, parameters={"r": "m"},
                       mesh_labels={"zone": {"at": "cell", "categories": categories}}) as s:
        for k in range(rows):
            s.add_run({"r": float(k)}, points=pts, cells=cells,
                      mesh_labels={"zone": codes(k)})


def test_append_maps_mesh_labels_by_name(tmp_path):
    a, b = str(tmp_path / "a.gamut"), str(tmp_path / "b.gamut")
    zoned(a, ["in", "out"], lambda k: [0, 1])
    zoned(b, ["out", "in"], lambda k: [0, 0])               # both cells "out"
    gamut.append(a, b)
    with gamut.open(a) as f:
        assert f.get_mesh_label("zone", row=1).tolist() == [1, 1]   # "out" in a's table
    assert not gamut.validate(a).findings


def test_append_refuses_a_mesh_label_name_the_destination_lacks(tmp_path):
    from h5py import File
    a, b = str(tmp_path / "a.gamut"), str(tmp_path / "b.gamut")
    zoned(a, ["in", "out"], lambda k: [0, 1], rows=2)
    zoned(b, ["in", "out", "wall"], lambda k: [2, 2] if k >= 70 else [0, 1], rows=100)
    with File(a, "r") as h:
        before = h["mesh/coordinates"].shape
    with pytest.raises(gamut.GamutError, match="wall"):
        gamut.append(a, b)
    with gamut.open(a) as f:
        assert f.row_count == 2                             # nothing of the source
    with File(a, "r") as h:
        assert h["mesh/coordinates"].shape == before


def test_shared_mesh_labels_compare_by_name(tmp_path):
    pts, cells = grid(3, 2)

    def make(path, categories, codes):
        with gamut.create(path, writer="t", mesh="shared", per="fixed",
                           coordinates={"units": "m", "axes": 2}, parameters={"x": "1"},
                           mesh_labels={"zone": {"at": "cell", "categories": categories}}) as s:
            s.set_mesh(pts, cells, labels={"zone": codes})
            s.add_run({"x": 1.0})
    a, same, other = (str(tmp_path / n) for n in ("a.gamut", "s.gamut", "o.gamut"))
    make(a, ["in", "out"], [0, 1])
    make(same, ["out", "in"], [1, 0])                       # the same names
    make(other, ["out", "in"], [0, 1])                      # the opposite names
    assert gamut.append(a, same) == 1
    with pytest.raises(gamut.GamutError, match="mesh label"):
        gamut.append(a, other)


def test_validate_reports_a_missing_parameter(tmp_path):
    import h5py
    p = str(tmp_path / "t.gamut")
    table(p, ["p", "q", "r"], [1.0, 2.0, 3.0])
    with h5py.File(p, "r+") as h:
        h["x"][1] = np.nan
    assert "E5" in {f.rule for f in gamut.validate(p).findings}
    with pytest.raises(gamut.GamutError):
        gamut.append(str(tmp_path / "t.gamut"), p)


def test_nan_constants_are_equal_for_append(tmp_path):
    a, b = str(tmp_path / "a.gamut"), str(tmp_path / "b.gamut")
    for p in (a, b):
        with gamut.create(p, writer="t", parameters={"x": "m"},
                           constants={"c": (float("nan"), "1")}) as s:
            s.add_run({"x": 1.0})
    assert gamut.append(a, b) == 1


def test_cells_mismatch_is_refused_before_writing(tmp_path):
    a, b = str(tmp_path / "a.gamut"), str(tmp_path / "b.gamut")
    with gamut.create(a, writer="t", mesh="changing", per="run",
                       coordinates={"units": "m", "axes": 2}, parameters={"r": "m"}):
        pass                                                # closed with no rows and no cells
    pts, cells = grid(3, 2)
    c = str(tmp_path / "c.gamut")
    gamut.write_copy(a, c)
    with gamut.open(a, "a") as s:
        s.add_run({"r": 0.0}, points=pts)                   # settled: without cells
    with gamut.create(b, writer="t", mesh="changing", per="run",
                       coordinates={"units": "m", "axes": 2}, parameters={"r": "m"}) as s:
        s.add_run({"r": 1.0}, points=pts, cells=cells)
    with pytest.raises(gamut.GamutError, match="cells"):
        gamut.append(a, b)
    assert gamut.append(c, b) == 1                          # the empty file takes either
