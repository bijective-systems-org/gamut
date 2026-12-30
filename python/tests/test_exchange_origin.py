"""What a file says of itself for good: the producer's order and words, which
files it was made of, and what a request and added results tell
(formats/gamut2/SPEC.md 2.1.2, 2.1.3, 2.4.1, 2.5.2, 2.5.4, 6.4, 8.1)."""

import json
import shutil

import h5py
import numpy as np
import pytest

from calls import add_position_mesh, for_3_0, is_result, shape, shown
import gamut
from gamut import cli, exchange
from gamut.exchange import ExchangeError, Operation

I64 = np.int64


def ids(*v):
    return np.array(v, I64)


def refused(f, *a, **k):
    with pytest.raises(gamut.GamutError) as e:
        f(*a, **k)
    return e.value.rule


def runs(*rows, said=(), **more):
    """A study with these rows, which says of the quantities `said` that they are results."""
    s = exchange.new_study()
    s.set_rows(ids(*rows))
    s.add_quantity("mach", "1", np.array(rows) / 10)
    s.declare_input("mach", "condition")
    for name, v in {"cl": rows, **more}.items():
        s.add_quantity(name, "1", np.asarray(v, float), **({"role": "result"} if name in said else {}))
    return s


def saved(s, path):
    s.create(path)
    return exchange.open_study(path)


def mixed():
    s = exchange.new_study()
    s.set_rows(ids(1, 2))
    for name in ("mach", "Re", "alpha", "beta"):
        s.add_quantity(name, "1", np.ones(2))
    s.add_constant("area", "m2", np.array(2.0))
    for name in ("wing", "body"):
        s.add_support(name, "m", ids(1), np.array([[0.0]]))
        s.add_mesh_label("zone_" + name, name, "sites", np.array([1], np.int32))
    for name in ("z", "a"):
        s.add_index_axis(name, 2)
        s.add_row_label("label_" + name, "categorical", ["u"], np.zeros(2, np.int32))
    s.add_correspondence("second", "wing", "body", ids(1), ids(1))
    s.add_correspondence("first", "body", "wing", ids(1), ids(1))
    return s


ALL = [exchange.SUPPORTS, exchange.AXES, exchange.QUANTITIES, exchange.CORRESPONDENCES,
       exchange.ROW_LABELS, exchange.MESH_LABELS]


@pytest.mark.parametrize("check", ["as_read", "all"])
def test_everything_is_listed_as_the_producer_added_it(tmp_path, check):
    s = mixed()
    want = [s.names(k) for k in ALL]
    assert want[2] == ["mach", "Re", "alpha", "beta", "area"]
    s.create(tmp_path / "a.gamut")
    a = exchange.open_study(tmp_path / "a.gamut", check=check)
    assert [a.names(k) for k in ALL] == want
    a.create(tmp_path / "b.gamut")
    b = exchange.open_study(tmp_path / "b.gamut")
    assert [b.names(k) for k in ALL] == want and b.text("version_id") == a.text("version_id")
    # Version 3.0 has no place for it.
    for_3_0(s.create, tmp_path / "old.gamut")
    assert exchange.open_study(tmp_path / "old.gamut").names(exchange.QUANTITIES) == sorted(want[2])


def test_another_writers_order(tmp_path):
    mixed().create(tmp_path / "a.gamut")

    def listed(change):
        shutil.copy(tmp_path / "a.gamut", tmp_path / "b.gamut")
        with h5py.File(tmp_path / "b.gamut", "r+") as f:
            change(f)
        return exchange.open_study(tmp_path / "b.gamut").names(exchange.QUANTITIES)

    # A copy states no order that nobody gave, and keeps what is stated.
    def places(path):
        with h5py.File(path) as f:
            return {n: int(d.attrs["gamut_order"]) for n, d in f.items() if "gamut_order" in d.attrs}

    with h5py.File(tmp_path / "a.gamut", "r+") as f:
        f["mach"].attrs.create("gamut_order", np.int64(40))
        del f["alpha"].attrs["gamut_order"]
    want = places(tmp_path / "a.gamut")
    a = exchange.open_study(tmp_path / "a.gamut")
    a.create(tmp_path / "copy.gamut")
    assert places(tmp_path / "copy.gamut") == want
    assert exchange.open_study(tmp_path / "copy.gamut").text("version_id") == a.text("version_id")
    for_3_0(mixed().create, tmp_path / "old.gamut")
    exchange.repack(tmp_path / "old.gamut", tmp_path / "new.gamut")
    assert places(tmp_path / "new.gamut") == {}
    a.release()   # Windows removes no file that is open
    (tmp_path / "a.gamut").unlink()
    mixed().create(tmp_path / "a.gamut")
    # Without a place an object follows those that have one; equal places go by name.
    assert listed(lambda f: f["mach"].attrs.__delitem__("gamut_order")) == ["Re", "alpha", "beta", "area", "mach"]
    assert listed(lambda f: [f[n].attrs.create("gamut_order", 7, dtype="<i8") for n in ("mach", "alpha", "Re")]) == \
        ["beta", "area", "Re", "alpha", "mach"]
    last = np.int64(2**63 - 1)
    assert listed(lambda f: [f["mach"].attrs.create("gamut_order", last), f["alpha"].attrs.__delitem__("gamut_order")]) \
        == ["Re", "beta", "area", "mach", "alpha"]
    for bad, rule in ((np.int64(-1), "X7"), (np.int32(1), "X4"), (1.0, "X4"), (np.bytes_("1"), "X4")):
        with pytest.raises(ExchangeError) as e:
            listed(lambda f: f["mach"].attrs.create("gamut_order", bad))
        assert e.value.rule == rule


def test_descriptions(tmp_path, capfd):
    s = mixed()
    words = "Positive nose up, about the quarter chord.\nGauge, not absolute: 0 Pa is the free stream. é"
    for name in ("mach", "wing", "z", "first", "label_a", "zone_wing", "area"):
        s.set_description(name, words)
    s.set_long_name("mach", "M")
    a = saved(s, tmp_path / "a.gamut")
    assert all(shown(a, n).description == words for n in ("mach", "wing", "z", "first", "label_a", "zone_wing", "area"))
    assert shown(a, "Re").description is None and shown(a, "mach").long_name == "M" and shown(a, "wing").long_name is None
    s.set_description("mach", None)
    assert shown(s, "mach").description is None and shown(s, "mach").long_name == "M"
    s.set_description("mach", "x" * 4096)
    for bad in ("x" * 4097, "a\0b", ""):
        with pytest.raises((ExchangeError, ValueError)):
            s.set_description("mach", bad)
    assert shown(s, "mach").description == "x" * 4096
    with pytest.raises(ExchangeError):
        s.set_description("nothing", "x")
    capfd.readouterr()
    for_3_0(s.create, tmp_path / "old.gamut")
    assert 'the long names and descriptions of "wing", "z", "mach"' in capfd.readouterr().err
    old = exchange.open_study(tmp_path / "old.gamut")
    assert old.text("format_version") == "3.0" and shown(old, "mach").description is None


@pytest.mark.parametrize("late", [False, True])
def test_the_new_revision_takes_a_marking_only_by_choice(tmp_path, late):
    other = "results" if late else "batch"
    with runs(1) as base, (runs(1, said=("drag",), drag=[.3]) if late else runs(2)) as batch:
        batch.set_text("marking", "Test team")
        call = base.add_results if late else base.create_revision
        settings = {"assume_same_study": True} if late else {}
        for wrong in ({}, {"marking_from": "base"}, {"marking_from": "query"}, {"marking": ""},
                      {"marking": "  "}, {"marking": "X", "marking_from": other}):
            with pytest.raises(gamut.GamutError, match="marking"):
                call(batch, 2, tmp_path / "refused", **settings, **wrong)
            assert not (tmp_path / "refused").exists()
        for k, (choice, expected) in enumerate((({"marking_from": other}, "Test team"), ({"marking": "Shared"}, "Shared"))):
            call(batch, 2, tmp_path / str(k), **settings, **choice)
            with exchange.open_study(tmp_path / str(k)) as result:
                assert result.text("marking") == expected
        assert not base.text("marking") and batch.text("marking") == "Test team"
        batch.set_text("marking", "  ")
        with pytest.raises(gamut.GamutError, match="nonblank"):
            call(batch, 2, tmp_path / "blank", marking_from=other, **settings)
        assert not (tmp_path / "blank").exists()


def test_a_revision_names_the_files_it_was_made_of(tmp_path, capfd):
    a = saved(runs(1, 2), tmp_path / "a.gamut")
    b1 = saved(runs(3), tmp_path / "b1.gamut")
    b1.create_revision(runs(4), 2, tmp_path / "b2.gamut")
    b2 = exchange.open_study(tmp_path / "b2.gamut")
    a.create_revision(b2, 2, tmp_path / "m.gamut")
    m = exchange.open_study(tmp_path / "m.gamut")
    assert m.text("ancestor_version_ids") == a.text("version_id") and m.text("ancestor_row_counts") == "2"
    assert m.text("added_version_ids").split("/") == [b2.text("version_id"), b1.text("version_id")]
    # A nested contribution proves no particular row was in that file.
    r = runs(3, cd=[0.5])
    r.set_text("computed_from_version_id", b1.text("version_id"))
    r = saved(r, tmp_path / "r.gamut")
    out = tmp_path / "m3.gamut"
    with pytest.raises(ExchangeError, match="assume_same_study") as refused_join:
        m.add_results(r, 3, out, missing="not observed")
    assert refused_join.value.rule == "R5" and not out.exists()
    capfd.readouterr()
    told = m.add_results(r, 3, out, missing="not observed", assume_same_study=True)
    assert "which rows" in capfd.readouterr().err
    assert (told.values, told.repeated, told.compared) == (1, 1, 1)
    m3 = exchange.open_study(tmp_path / "m3.gamut")
    assert m3.text("added_version_ids").split("/") == [r.text("version_id"), b2.text("version_id"), b1.text("version_id")]
    assert m3.text("ancestor_row_counts") == "4/2"
    # A builder that was saved and goes in as it is counts as its file.
    c = runs(9, cd=[0.1])
    c.create(tmp_path / "c.gamut")
    m3.create_revision(c, 4, tmp_path / "m4.gamut")
    m4 = exchange.open_study(tmp_path / "m4.gamut")
    assert m4.text("added_version_ids").split("/")[0] == exchange.open_study(tmp_path / "c.gamut").text("version_id")
    # One that was never saved has no name to give.
    m4.create_revision(runs(10, cd=[0.1]), 5, tmp_path / "m5.gamut")
    assert exchange.open_study(tmp_path / "m5.gamut").text("added_version_ids") == m4.text("added_version_ids")


def test_added_file_is_not_evidence_of_row_membership(tmp_path):
    a = saved(runs(1), tmp_path / "a")
    b = saved(runs(2), tmp_path / "b")
    a.create_revision(b, 2, tmp_path / "ab")
    base = exchange.open_study(tmp_path / "ab")
    out = tmp_path / "joined"
    for row in (1, 2):
        r = runs(row, cd=[0.7])
        r.set_text("computed_from_version_id", b.text("version_id"))
        with pytest.raises(ExchangeError, match="which rows") as e:
            base.add_results(r, 3, out, missing="not observed")
        assert e.value.rule == "R5" and not out.exists()
    lines = ["stale"]
    added = base.add_results(r, 3, out, missing="not observed", assume_same_study=True, remarks=lines)
    assert added.values == 1
    assert any("which rows" in line for line in lines) and "stale" not in lines
    with gamut.open(out) as study:
        assert np.isnan(study.values("cd", row_ids=1)) and study.values("cd", row_ids=2) == 0.7


def test_results_of_an_ancestor_are_for_the_rows_it_had(tmp_path):
    a = saved(runs(1), tmp_path / "a.gamut")
    a.create_revision(runs(2), 2, tmp_path / "b.gamut")
    b = exchange.open_study(tmp_path / "b.gamut")

    def results(*rows):
        r = runs(*rows, cd=[0.5] * len(rows))
        r.set_text("computed_from_version_id", a.text("version_id"))
        return r

    for confirm in (False, True):
        with pytest.raises(ExchangeError, match="has no row ID 2"):
            b.add_results(results(2), 3, tmp_path / "no.gamut", missing="failed", assume_same_study=confirm)
        assert not (tmp_path / "no.gamut").exists()
    b.add_results(results(1), 3, tmp_path / "c.gamut", missing="failed")


@pytest.mark.parametrize("change, rule", [
    (lambda f: f.attrs.__delitem__("ancestor_row_counts"), "X10"),
    (lambda f: f.attrs.create("ancestor_row_counts", np.bytes_("9")), "X10"),
    (lambda f: f.attrs.create("ancestor_row_counts", np.bytes_("1/1")), "X10"),
    (lambda f: f.attrs.create("ancestor_row_counts", np.bytes_("01")), "X10"),
    (lambda f: f.attrs.create("ancestor_row_counts", np.bytes_("-1")), "X10"),
    (lambda f: f.attrs.create("added_version_ids", np.bytes_("x")), "X10"),
    (lambda f: f.attrs.create("added_version_ids", f.attrs["version_id"]), "X10"),
    (lambda f: f.attrs.create("added_version_ids", f.attrs["ancestor_version_ids"]), "X10"),
])
def test_origin_is_checked(tmp_path, change, rule):
    a = saved(runs(1), tmp_path / "a.gamut")
    a.create_revision(saved(runs(2), tmp_path / "x.gamut"), 2, tmp_path / "b.gamut")
    with h5py.File(tmp_path / "b.gamut", "r+") as f:
        change(f)
    assert refused(exchange.open_study, tmp_path / "b.gamut") == rule


def model(path, describe=None):
    s = exchange.new_study()
    for name, bounds in (("mach", (4.0, 8.0)), ("alpha", (-5.0, 5.0))):
        s.add_quantity(name, "1", np.empty(0))
        s.declare_input(name, "condition", bounds)
    s.add_quantity("cl", "1", np.empty(0))
    if describe:
        s.set_description("alpha", describe)
    s.create_contract("m", 1, [Operation("o", "t", ["mach", "alpha"], {"cl": "cl"}, {})], path)
    return exchange.open_contract(path)


def query(mach, alpha, describe=None):
    q = exchange.new_study()
    q.set_text("file_id", "q")
    q.set_revision(1)
    q.set_rows(ids(*range(len(mach))))
    q.add_quantity("mach", "1", np.array(mach, float))
    q.add_quantity("alpha", "1", np.array(alpha, float))
    if describe:
        q.set_description("alpha", describe)
    return q


def test_a_request_outside_the_bounds_is_told(tmp_path, capsys):
    m = model(tmp_path / "m.gamut")
    inside = query([4, 8, 6], [-5, 0, 5])
    assert m.prepare_request(inside, inside.rows(), "r", 1, strict=True).remarks() == []
    q = query([4, 9, 12], [0, 0, -6])
    told = m.prepare_request(q, q.rows(), "r", 1).remarks()
    shown = capsys.readouterr().err
    assert all(t in shown for t in told) and "the request \"r\" to the model \"m\"" in shown
    assert len(told) == 2 and "mach is outside the model's bounds 4 to 8 in 2 of 3 requested rows, at 12" in told[0]
    assert "alpha" in told[1] and "in 1 of 3" in told[1]
    assert refused(m.prepare_request, q, q.rows(), "r", 1, strict=True) == "P2"
    assert m.prepare_request(q, ids(0), "r", 1, strict=True).remarks() == []


def test_a_query_made_for_something_else(tmp_path):
    m = model(tmp_path / "m.gamut")
    q = query([5, 6], [1, 1])
    q.declare_input("mach", "condition", (3.0, 9.0))   # its own domain
    q.add_quantity("beta", "1", np.array([5.0, 5.0]))
    q.declare_input("beta", "condition")
    q.add_constant("altitude", "m", np.array(30000.0))
    q.add_quantity("cp", "1", np.array([1.0, 1.0]))   # a result, of no concern to the model
    told = m.prepare_request(q, q.rows(), "r", 1).remarks()
    assert told == ['the query has inputs or constants that the model does not know: "beta", "altitude"']
    assert refused(m.prepare_request, q, q.rows(), "r", 1, strict=True) == "P2"


def test_what_a_revision_says_of_itself(tmp_path, capfd):
    def study(rows, bounds=None, description=None, cl="cl"):
        s = runs(*rows)
        s.declare_input("mach", "condition", bounds)
        if description:
            s.set_description(cl, description)
        return s

    a = saved(study((1,), (0.0, 1.0), "Wind axes."), tmp_path / "a.gamut")
    # Between 1 and 3 nobody declared anything.
    assert refused(a.create_revision, study((2,), (3.0, 4.0)), 2, tmp_path / "no.gamut") == "R3"
    assert capfd.readouterr().err == ""
    a.create_revision(study((2,), (0.5, 4.0)), 2, tmp_path / "b.gamut")
    told = capfd.readouterr().err
    assert 'b.gamut" was written' in told and "quantity/mach now has the limits 0 to 4; the base has 0 to 1" in told
    assert "only the base says in words what \"cl\" is; this now covers the rows of the batch too" in told
    a.create_revision(study((2,), (0.0, 1.0), "Wind axes."), 2, tmp_path / "c.gamut")
    assert capfd.readouterr().err == ""
    # Results that describe what the base does not.
    b = saved(study((1,)), tmp_path / "d.gamut")
    r = exchange.new_study()
    r.set_rows(ids(1))
    r.add_quantity("cl", "1", b.block("cl", ids(1))[0])
    r.set_description("cl", "Wind axes.")
    r.add_quantity("cd", "1", np.array([0.1]))
    r.set_text("computed_from_version_id", b.text("version_id"))
    b.add_results(r, 2, tmp_path / "e.gamut")
    assert "only the results file says in words what \"cl\" is; this now covers what the base holds too" in capfd.readouterr().err


def test_a_study_names_what_it_was_made_from(tmp_path, capfd):
    family = saved(runs(1), tmp_path / "family.gamut").text("version_id")
    other = saved(runs(1), tmp_path / "other.gamut").text("version_id")

    def sweep(row, *of):
        s = runs(row)
        s.set_text("derived_from_version_ids", "/".join(of))
        return s

    a = saved(sweep(1, family), tmp_path / "a.gamut")
    assert a.text("derived_from_version_ids") == family
    a.create_revision(sweep(2, other, family), 2, tmp_path / "b.gamut")
    b = exchange.open_study(tmp_path / "b.gamut")
    assert b.text("derived_from_version_ids") == f"{family}/{other}"
    b.create(tmp_path / "copy.gamut")
    assert exchange.open_study(tmp_path / "copy.gamut").text("derived_from_version_ids") == f"{family}/{other}"
    for_3_0(a.create, tmp_path / "old.gamut")
    assert "the version ids of the files it was made from" in capfd.readouterr().err
    assert exchange.open_study(tmp_path / "old.gamut").text("derived_from_version_ids") is None
    assert refused(sweep(1).set_text, "derived_from_version_ids", "family 3") == "X10"
    # A results file is for one study's rows; a model names what it was trained on.
    assert refused(sweep(1, family).set_text, "computed_from_version_id", family) == "X10"
    s = exchange.new_study()
    s.add_quantity("mach", "1", np.empty(0))
    s.declare_input("mach", "condition", (0.0, 1.0))
    s.add_quantity("cl", "1", np.empty(0))
    ops = [Operation("o", "t", ["mach"], {"cl": "cl"}, {})]
    s.set_text("derived_from_version_ids", family)
    assert refused(s.create_contract, "m", 1, ops, tmp_path / "no.gamut") == "X2"
    # A layout that was read from a revision leaves its past behind.
    norows = exchange.new_study()
    norows.add_quantity("mach", "1", np.empty(0))
    norows.declare_input("mach", "condition", (0.0, 1.0))
    norows.add_quantity("cl", "1", np.empty(0))
    norows.create(tmp_path / "n.gamut")
    with h5py.File(tmp_path / "n.gamut", "r+") as f:
        f.attrs["revision"], f.attrs["parent_revision"] = np.int64(2), np.int64(1)
        for name, value in (("ancestor_version_ids", other), ("ancestor_row_counts", "0"),
                            ("added_version_ids", family), ("derived_from_version_ids", family)):
            f.attrs.create(name, value, dtype=h5py.string_dtype("utf-8", len(value)))
    exchange.open_study(tmp_path / "n.gamut").create_contract("m", 1, ops, tmp_path / "m.gamut")
    exchange.open_contract(tmp_path / "m.gamut").layout().validate()


def test_all_that_a_model_can_keep(tmp_path):
    kept = {"none": None, "yes": True, "no": False, "n": -3, "x": 0.1, "nan": float("nan"), "text": "a\nb", "empty": "",
            "words": ["mean", "std"], "nothing": [], "deep": {"flag": np.array([True, False]), "in": {"w": np.eye(2)},
                                                             "void": {}}, "raw": np.arange(3, dtype=np.uint8),
            "nine": np.zeros((1,) * 9)}
    s = exchange.new_study()
    s.add_quantity("mach", "1", np.empty(0))
    s.declare_input("mach", "condition", (0.0, 1.0))
    s.add_quantity("cl", "1", np.empty(0))
    s.create_contract("m", 1, [Operation("o", "t", ["mach"], {"cl": "cl"}, kept)], tmp_path / "m.gamut")
    back = exchange.open_contract(tmp_path / "m.gamut").numbers("o")

    def same(a, b):
        if isinstance(a, dict):
            return type(b) is dict and a.keys() == b.keys() and all(same(a[k], b[k]) for k in a)
        if isinstance(a, np.ndarray):
            return a.dtype == b.dtype and np.array_equal(a, b)
        return type(a) is type(b) and (a == b or a != a)

    assert same(kept, back)
    for bad in ((1, 2), [1], ["a", 1], np.float32(1), np.ones(2, np.float32), {1: 2}, 2**63):
        with pytest.raises((TypeError, ValueError, OverflowError)):
            s.create_contract("m", 1, [Operation("o", "t", ["mach"], {"cl": "cl"}, {"k": bad})], tmp_path / "no.gamut")


def test_half_a_field_from_another_run(tmp_path):
    def wall(p):
        s = exchange.new_study()
        s.add_support("wall", "m", np.arange(4), np.arange(4.0)[:, None])
        s.set_rows(ids(1))
        p = np.array([p], float)
        s.add_typed_quantity("p", "Pa", p, support="wall",
                             reasons=np.where(np.isnan(p), exchange.FAILED, 0).astype(np.uint8))
        return s

    nan = np.nan
    a = saved(wall([1, 2, 3, nan]), tmp_path / "a.gamut")

    def result(*p):
        r = wall(p)
        r.set_text("computed_from_version_id", a.text("version_id"))
        return r

    assert refused(a.add_results, result(nan, nan, nan, 9), 2, tmp_path / "no.gamut") == "R5"
    assert refused(a.add_results, result(1, 2, nan, 9), 2, tmp_path / "no.gamut") == "R5"
    assert refused(a.add_results, result(1, 2, 3.5, 9), 2, tmp_path / "no.gamut") == "R6"
    assert a.add_results(result(1, 2, 3, 9), 2, tmp_path / "b.gamut").values == 1


def test_a_velocity_from_two_runs(tmp_path):
    nan = np.nan

    def flow(**fields):
        s = exchange.new_study()
        s.add_support("wall", "m", np.arange(2), np.eye(2))
        s.set_rows(ids(1, 2))
        for name, v in fields.items():
            v = np.array(v, float)
            s.add_typed_quantity(name, "m/s", v, support="wall",
                                 reasons=np.where(np.isnan(v), exchange.FAILED, 0).astype(np.uint8))
            s.set_component(name, "velocity", {"u": "x", "v": "y"}[name])
        return s

    a = saved(flow(u=[[1, 2], [3, 4]], v=[[5, 6], [nan, nan]]), tmp_path / "a.gamut")
    b = saved(flow(u=[[1, 2], [nan, nan]], v=[[5, 6], [nan, nan]]), tmp_path / "b.gamut")

    def result(base, **fields):
        r = flow(**fields)
        r.set_text("computed_from_version_id", base.text("version_id"))
        return r

    v = [[5, 6], [7, 8]]
    assert refused(a.add_results, result(a, v=v), 2, tmp_path / "no.gamut") == "R5"
    assert refused(a.add_results, result(a, v=v, u=[[1, 2], [3, nan]]), 2, tmp_path / "no.gamut") == "R5"
    assert refused(a.add_results, result(a, v=v, u=[[1, 2], [3, 9]]), 2, tmp_path / "no.gamut") == "R6"
    assert a.add_results(result(a, v=v, u=[[1, 2], [3, 4]]), 2, tmp_path / "c.gamut").values == 2
    # Nothing of the row is there yet.
    assert b.add_results(result(b, v=v), 2, tmp_path / "d.gamut").values == 2
    # A component that comes for the first time joins those that are there.
    c = saved(flow(u=[[1, 2], [3, 4]]), tmp_path / "e.gamut")
    assert refused(c.add_results, result(c, v=v), 2, tmp_path / "no.gamut") == "R5"
    assert c.add_results(result(c, v=v, u=[[1, 2], [3, 4]]), 2, tmp_path / "f.gamut").values == 4


def test_components_that_belong_to_no_common_vector(tmp_path):
    def study(support, axis, rows, reasons, sites=1):
        s = exchange.new_study()
        for name, n in (("one", 1), ("two", 2)):
            s.add_support(name, "m", np.arange(n), np.zeros((n, 2)))
        s.set_rows(ids(*rows))
        s.add_typed_quantity(axis, "m/s", np.where(reasons, np.nan, np.ones((len(rows), sites))), support=support,
                             reasons=np.array(reasons, np.uint8))
        s.set_component(axis, "velocity", axis)
        return s

    a = saved(study("one", "x", (1,), [[2]]), tmp_path / "a.gamut")
    r = study("two", "y", (1,), [[0, 0]], 2)
    assert refused(a.add_results, r, 2, tmp_path / "no.gamut", assume_same_study=True) == "X3"


def test_an_order_that_has_no_place_left(tmp_path):
    a = saved(runs(1), tmp_path / "a.gamut")
    a.release()
    with h5py.File(tmp_path / "a.gamut", "r+") as f:
        f["cl"].attrs["gamut_order"] = np.int64(2**63 - 2)
    a = exchange.open_study(tmp_path / "a.gamut")
    r = exchange.new_study()
    r.set_rows(ids(1))
    for name in ("p", "q", "a"):
        r.add_quantity(name, "1", np.ones(1))
    r.set_text("computed_from_version_id", a.text("version_id"))
    a.add_results(r, 2, tmp_path / "b.gamut")
    with h5py.File(tmp_path / "b.gamut") as f:
        assert [f[n].attrs.get("gamut_order") for n in ("p", "q", "a")] == [2**63 - 1, None, None]


def test_an_integer_that_no_double_holds_is_outside(tmp_path):
    big = 2**53
    s = exchange.new_study()
    s.add_typed_quantity("n", "1", np.empty(0, np.int64))
    s.declare_input("n", "design", (0.0, float(big)))
    s.add_quantity("cl", "1", np.empty(0))
    s.create_contract("m", 1, [Operation("o", "t", ["n"], {"cl": "cl"}, {})], tmp_path / "m.gamut")
    m = exchange.open_contract(tmp_path / "m.gamut")
    for k, (value, inside) in enumerate(((big, True), (big + 1, False), (0, True), (-1, False), (2**63 - 1, False), (-2**63, False))):
        q = exchange.new_study()
        q.set_rows(ids(1))
        q.add_typed_quantity("n", "1", np.array([value], np.int64))
        q.create(tmp_path / f"in{k}.gamut")
        told = m.prepare_request(exchange.open_study(tmp_path / f"in{k}.gamut"), ids(1), "r", 1).remarks()
        assert (told == []) == inside and (inside or f"at {value} at the farthest" in told[0])


    top, low = 2.0**63, -2.0**63
    for k, (bounds, given, worst) in enumerate((
            ((0.0, 2.0**55), (2**55 + 1, 2**55 + 3), 2**55 + 3), ((-1.0, 0.0), (2**54, 2**54 + 1), 2**54 + 1),
            ((-1.0, 0.0), (-2**54 - 1, -2**54), -2**54 - 1), ((0.0, 1.5), (-1, 4), "-1 and 4"),
            ((0.0, 0.0), (-2**54 - 1, 2**54), f"{-2**54 - 1} and {2**54}"),
            ((top, top + 2048), (2**63 - 1, 2**63 - 2), 2**63 - 2), ((low - 4096, low - 2048), (-2**63, -5), -5))):
        s.declare_input("n", "design", bounds)
        s.create_contract("m", 1, [Operation("o", "t", ["n"], {"cl": "cl"}, {})], tmp_path / f"m{k}.gamut")
        q = exchange.new_study()
        q.set_rows(ids(1, 2))
        q.add_typed_quantity("n", "1", np.array(given, np.int64))
        q.create(tmp_path / f"q{k}.gamut")
        m = exchange.open_contract(tmp_path / f"m{k}.gamut")
        told = m.prepare_request(exchange.open_study(tmp_path / f"q{k}.gamut"), ids(1, 2), "r", 1).remarks()
        assert f"in 2 of 2 requested rows, at {worst} at the farthest" in told[0]


def test_model_data_from_netcdf(tmp_path):
    s = exchange.new_study()
    s.add_quantity("mach", "1", np.empty(0))
    s.declare_input("mach", "condition", (0.0, 1.0))
    s.add_quantity("cl", "1", np.empty(0))
    s.create_contract("m", 1, [Operation("o", "t", ["mach"], {"cl": "cl"}, {"w": np.arange(4.0)})], tmp_path / "w.gamut")
    fill = 9.969209968386869e36
    with h5py.File(tmp_path / "w.gamut", "r+") as f:
        g = f["gamut_operators/o/data"]
        scales = {k: v for k, v in g["w"].attrs.items()}
        axis = next(n for n in g if n != "w")
        del g["w"]
        del g[axis]
        d = g.create_dataset("w", data=np.arange(4.0), maxshape=(None,), fillvalue=fill)
        d.attrs["_FillValue"] = np.array([fill])
        z = g.create_dataset(axis, (4,), maxshape=(None,), dtype=">f4")
        z.make_scale("This is a netCDF dimension but not a netCDF variable.         4")
        d.dims[0].attach_scale(z)
        assert scales
    exchange.repack(tmp_path / "w.gamut", tmp_path / "r.gamut", complete=["gamut_operators/o/data/w"])
    assert exchange.open_contract(tmp_path / "r.gamut").numbers("o")["w"].tolist() == [0, 1, 2, 3]


def test_a_damaged_mesh_gives_no_part_of_itself(tmp_path):
    s = exchange.new_study()
    s.set_rows(ids(1))
    s.add_changing_support("mesh", "m", ids(1), np.array([0, 4]), np.arange(4),
                           np.array([[0, 0], [1, 0], [1, 1], [0, 1.0]]), np.array([0]))
    s.set_changing_cells("mesh", np.array([0, 1]), np.array([0]), np.array([7], np.uint8), np.array([0, 4]), np.arange(4))
    s.add_mesh_label("corner", "mesh", "sites", np.arange(4))
    s.create(tmp_path / "good.gamut", compression=0)

    def damaged(name, at, value):
        shutil.copy(tmp_path / "good.gamut", tmp_path / "bad.gamut")
        with h5py.File(tmp_path / "bad.gamut", "r+") as f:
            f[name][at] = value
        return exchange.open_study(tmp_path / "bad.gamut")

    s = damaged("gamut_cell_offsets_mesh", 0, 1)
    assert refused(shape, s, "mesh", instance=1) == "X14"
    s.release()
    s = damaged("gamut_ids_mesh", 1, 0)
    assert refused(s.mesh_label, "corner") == "X7"


def test_another_origin_is_another_version(tmp_path):
    first, second = (saved(runs(1), tmp_path / f"{n}.gamut").text("version_id") for n in "ab")
    s = runs(1)
    ids_ = []
    for k, of in enumerate((first, first, second)):
        s.set_text("derived_from_version_ids", of)
        s.create(tmp_path / f"{k}.gamut")
        ids_.append(exchange.open_study(tmp_path / f"{k}.gamut").text("version_id"))
    assert ids_[0] == ids_[1] != ids_[2]


def test_a_batch_that_has_versions_for_an_older_reader(tmp_path):
    for k, (old, new) in enumerate(((True, False), (False, True))):
        a, b = tmp_path / f"a{k}.gamut", tmp_path / f"b{k}.gamut"
        for path, row, older in ((a, 1, old), (b, 2, new)):
            for_3_0(runs(row).create, path) if older else runs(row).create(path)
        for_3_0(exchange.open_study(a).create_revision, exchange.open_study(b), 2, tmp_path / f"c{k}.gamut")
        c = exchange.open_study(tmp_path / f"c{k}.gamut")
        assert c.text("format_version") == "3.0" and c.rows().tolist() == [1, 2]


def test_the_layout_of_a_model_is_another_file(tmp_path):
    study = exchange.new_study()
    study.add_quantity("mach", "1", np.empty(0))
    study.declare_input("mach", "condition", (0.0, 1.0))
    study.add_quantity("cl", "1", np.empty(0))
    study.set_text("trained_on_version_ids", saved(runs(1), tmp_path / "t.gamut").text("version_id"))
    study.create_contract("m", 1, [Operation("o", "t", ["mach"], {"cl": "cl"}, {})], tmp_path / "m.gamut")
    m = exchange.open_contract(tmp_path / "m.gamut")
    m.layout().create(tmp_path / "s.gamut")
    s = exchange.open_study(tmp_path / "s.gamut")
    assert s.text("version_id") not in (None, m.layout().text("version_id")) and s.text("file_id") != "m"
    batch = exchange.new_study()
    batch.set_rows(ids(1))
    batch.add_quantity("mach", "1", np.array([0.5]))
    batch.declare_input("mach", "condition", (0.0, 1.0))
    batch.add_quantity("cl", "1", np.array([0.5]))
    m.layout().create_revision(batch, 2, tmp_path / "grown.gamut")
    grown = exchange.open_study(tmp_path / "grown.gamut")
    assert grown.text("ancestor_version_ids") is None and grown.text("trained_on_version_ids") is None
    # A model grows from no rows.
    m.copy(tmp_path / "copy.gamut")
    for name, value in (("added_version_ids", s.text("version_id")), ("ancestor_row_counts", "0")):
        shutil.copy(tmp_path / "copy.gamut", tmp_path / "bad.gamut")
        with h5py.File(tmp_path / "bad.gamut", "r+") as f:
            f.attrs["parent_revision"] = np.int64(1)
            f.attrs["revision"] = np.int64(2)
            f.attrs.create(name, value, dtype=h5py.string_dtype("utf-8", len(value)))
        assert refused(exchange.open_contract, tmp_path / "bad.gamut") == "X2"
    assert exchange.open_contract(tmp_path / "copy.gamut").layout().text("version_id") == m.layout().text("version_id")


def test_a_producer_can_say_what_is_a_result(tmp_path, capfd):
    assert not is_result(runs(1), "cl")
    s = runs(1, 2, u=[1, 1], said=("cl", "u"))
    s.set_relation("u", "cl", statistic="std")
    a = saved(s, tmp_path / "a.gamut")
    assert [is_result(a, n) for n in ("mach", "cl", "u")] == [False, True, True] and a.input("cl") is None
    with h5py.File(tmp_path / "a.gamut") as f:
        assert f["cl"].attrs["gamut_role"] == b"result"
    # A statement takes the place of the other.
    s = runs(1, said=("cl",))
    s.declare_input("cl", "condition")
    assert s.input("cl") and not is_result(s, "cl")
    assert refused(s.declare_input, "cl", "result") == "X2"
    # No version 3.0 file can say it, so a copy for one leaves it out.
    exchange.repack(tmp_path / "a.gamut", tmp_path / "old.gamut", for_reader="3.0")
    old = exchange.open_study(tmp_path / "old.gamut")
    assert old.text("format_version") == "3.0" and not is_result(old, "cl")
    # Files that say it and files that do not go together, and the revision says it.
    capfd.readouterr()

    def batch(row, said):
        b = runs(row, u=[1], said=("cl", "u") if said else ())
        b.set_relation("u", "cl", statistic="std")
        return b

    a.create_revision(batch(3, True), 2, tmp_path / "b.gamut")
    said = capfd.readouterr().err
    assert "says that these are results" not in said and 'neither file describes "cl", so signs, axes' in said
    a.create_revision(batch(3, False), 2, tmp_path / "c.gamut")
    assert 'only the base says that these are results, and the revision says so of all rows: "cl", "u"' in capfd.readouterr().err
    assert is_result(exchange.open_study(tmp_path / "c.gamut"), "cl")
    old.create_revision(batch(3, True), 2, tmp_path / "d.gamut")
    assert 'only the batch says that these are results, and the revision says so of all rows: "cl", "u"' in capfd.readouterr().err
    assert is_result(exchange.open_study(tmp_path / "d.gamut"), "cl")
    wrong = exchange.new_study()
    wrong.set_rows(ids(3))
    for name in ("mach", "cl", "u"):
        wrong.add_quantity(name, "1", np.ones(1), role="result")
    wrong.set_relation("u", "cl", statistic="std")
    assert refused(a.create_revision, wrong, 2, tmp_path / "no.gamut") == "R3"


def test_a_declared_result_and_the_next_model(tmp_path):
    def layout(stated):
        s = exchange.new_study()
        s.add_quantity("load", "1", np.empty(0))
        s.add_quantity("lift", "1", np.empty(0), **({"role": "result"} if stated else {}))
        s.declare_input("load", "condition", (0.0, 9.0))
        return s

    ops = [Operation("o", "t", ["load"], {"lift": "lift"}, {})]
    layout(True).create_contract("m", 1, ops, tmp_path / "m.gamut")
    m = exchange.open_contract(tmp_path / "m.gamut")
    assert is_result(m.layout(), "lift")
    q = exchange.new_study()
    q.set_rows(ids(1))
    q.add_quantity("load", "1", np.ones(1), role="result")   # what another model computed
    q = saved(q, tmp_path / "q.gamut")
    request = m.prepare_request(q, ids(1), "r", 1, strict=True)
    request.publish(ids(1), [exchange.Answer("lift", "1", [("row", "row", 1)], None, np.ones(1))], tmp_path / "p.gamut")
    p = exchange.open_study(tmp_path / "p.gamut")
    assert is_result(p, "lift") and p.input("load")[0] == "condition"
    swapped = [Operation("o", "t", ["lift"], {"load": "load"}, {})]
    assert refused(layout(True).create_contract, "m", 1, swapped, tmp_path / "no.gamut") == "M6"


@pytest.mark.parametrize("attribute, value, rule", (
    ("gamut_lower", 0.0, "X2"), ("gamut_run_group", "case", "X2"), ("gamut_role", "outcome", "X2")))
def test_a_declared_result_has_no_bounds(tmp_path, attribute, value, rule):
    s = runs(1, said=("cl",))
    s.create(tmp_path / "a.gamut")
    with h5py.File(tmp_path / "a.gamut", "r+") as f:
        if isinstance(value, str):
            f["cl"].attrs.create(attribute, value, dtype=h5py.string_dtype("utf-8", len(value)))
        else:
            f["cl"].attrs["gamut_lower"] = f["cl"].attrs["gamut_upper"] = value
    assert refused(exchange.open_study, tmp_path / "a.gamut") == rule


def test_a_category_that_was_set_or_found(tmp_path, capfd):
    def study(row, role, code=0):
        s = runs(row)
        s.add_row_label("turbulence", role, ["sa", "sst"], np.array([code], np.int32))
        return s

    def role(name):
        return exchange.open_study(tmp_path / f"{name}.gamut").row_label("turbulence")[0]

    a = saved(study(1, "condition"), tmp_path / "a.gamut")
    assert role("a") == "condition"
    for k, (given, told) in enumerate((("condition", False), ("categorical", True))):
        a.create_revision(study(2, given), 2, tmp_path / f"b{k}.gamut")
        assert role(f"b{k}") == "condition" and ('the revision has "condition"' in capfd.readouterr().err) == told
    for other in ("design", "result", "group"):
        assert refused(a.create_revision, study(2, other), 2, tmp_path / "no.gamut") == "R3"
    # Version 3.0 has only "categorical".
    exchange.repack(tmp_path / "a.gamut", tmp_path / "old.gamut", for_reader="3.0")
    assert role("old") == "categorical"
    exchange.open_study(tmp_path / "old.gamut").create_revision(study(2, "condition"), 2, tmp_path / "c.gamut")
    assert role("c") == "condition" and 'and "condition" in the batch' in capfd.readouterr().err
    # What was found in one file and set in another contradict each other.
    b = exchange.open_study(tmp_path / "old.gamut")
    b.create_revision(study(2, "result"), 2, tmp_path / "found.gamut")
    assert role("found") == "result"
    assert refused(exchange.open_study(tmp_path / "found.gamut").create_revision, study(3, "condition"), 3,
                   tmp_path / "both.gamut") == "R3"
    capfd.readouterr()

    def contract(role):
        s = exchange.new_study()
        s.add_row_label("turbulence", role, ["sa", "sst"], np.empty(0, np.int32))
        s.add_quantity("cl", "1", np.empty(0))
        s.create_contract("m", 1, [Operation("o", "t", ["turbulence"], {"cl": "cl"}, {})], tmp_path / f"m-{role}.gamut")
        return exchange.open_contract(tmp_path / f"m-{role}.gamut")

    with contract("categorical") as model:
        view = gamut.OpenStudy(model.layout())
        assert view.names("inputs") == view.names("labels") == ["turbulence"]
        assert view.describe("turbulence").role == "categorical"
        assert "categorical, model input" in str(view)
    (tmp_path / "m-categorical.gamut").unlink()
    assert gamut.OpenStudy(study(1, "categorical")).names("inputs") == ["mach"]

    for wanted, given, fits in (("categorical", "design", True), ("categorical", "result", True), ("design", "categorical", True),
                                ("condition", "result", True), ("condition", "condition", True), ("condition", "design", False),
                                ("categorical", "group", False)):
        with contract(wanted) as m:
            q = study(1, given, 1)
            q.create(tmp_path / f"{wanted}-{given}.gamut")
            q = exchange.open_study(tmp_path / f"{wanted}-{given}.gamut")
            if fits:
                assert m.prepare_request(q, ids(1), "r", 1).inputs().row_label("turbulence")[0] == wanted
            else:
                assert refused(m.prepare_request, q, ids(1), "r", 1) == "P2"
        (tmp_path / f"m-{wanted}.gamut").unlink()
    assert refused(contract, "result") == "M6"


def test_a_prediction_in_words(tmp_path, capfd):
    m = model(tmp_path / "m.gamut")
    q = saved(query([5, 6], [1, 1]), tmp_path / "q.gamut")
    request = m.prepare_request(q, q.rows(), "r", 1)
    request.set_text("source", "Panel solver 2.4")
    request.set_text("note", "first try")
    request.set_text("note", None)
    request.set_notes({"use_model_constants": "yes", "iterations": 12})
    for key in ("file_id", "marking", "computed_from_version_id"):
        with pytest.raises(ExchangeError, match="a prediction has the texts"):
            request.set_text(key, "x")

    def publish(name):
        request.publish(q.rows(), [exchange.Answer("cl", "1", [("row", "row", 2)], None, np.ones(2))], tmp_path / name)
        return exchange.open_study(tmp_path / name)

    p = publish("p.gamut")
    p.validate()
    assert p.text("source") == "Panel solver 2.4" and p.text("note") is None
    assert p.notes() == {"use_model_constants": "yes", "iterations": 12}
    # The operations say what is a result.
    assert is_result(p, "cl") and not is_result(p, "mach") and is_result(m.layout(), "cl")
    p.create(tmp_path / "copy.gamut")
    assert exchange.open_study(tmp_path / "copy.gamut").notes() == p.notes()
    capfd.readouterr()
    exchange.repack(tmp_path / "copy.gamut", tmp_path / "old copy.gamut", for_reader="3.0")
    assert "the prediction's title, source, license, references and notes" in capfd.readouterr().err
    old = exchange.open_study(tmp_path / "old copy.gamut")
    assert old.text("source") is None and old.notes() == {}


def test_repack_names_the_version_that_another_program_saved(tmp_path, capfd):
    s = runs(1)
    s.set_text("file_id", "cone")
    s.set_revision(1)
    a = saved(s, tmp_path / "a.gamut")
    a.create_revision(runs(2), 2, tmp_path / "b.gamut")
    was = exchange.open_study(tmp_path / "b.gamut").text("version_id")
    # As h5py saves an array: another storage.
    shutil.copy(tmp_path / "b.gamut", tmp_path / "saved.gamut")
    with h5py.File(tmp_path / "saved.gamut", "r+") as f:
        values, attrs = f["cl"][()], {k: v for k, v in f["cl"].attrs.items() if k != "DIMENSION_LIST"}
        del f["cl"]
        d = f.create_dataset("cl", data=values, chunks=(1,), fillvalue=np.nan)
        for k, v in attrs.items():
            d.attrs.create(k, v, dtype=h5py.string_dtype("utf-8", len(v)) if isinstance(v, (bytes, str)) else None)
        d.dims[0].attach_scale(f["row"])
    capfd.readouterr()
    exchange.repack(tmp_path / "saved.gamut", tmp_path / "c.gamut")
    told = capfd.readouterr().err
    c = exchange.open_study(tmp_path / "c.gamut")
    assert c.text("version_id") != was and c.text("derived_from_version_ids") == was
    assert was in told and "It does not name the versions before that. Results computed from an earlier" in told
    exchange.repack(tmp_path / "saved.gamut", tmp_path / "c30.gamut", for_reader="3.0")
    assert "its version id; the version ids of the files it grew from" in capfd.readouterr().err
    # Late results of the file as it was fit where the caller says so.
    late = exchange.new_study()
    late.set_rows(ids(1))
    late.add_quantity("mach", "1", np.array([0.1]))
    late.declare_input("mach", "condition")
    late.add_quantity("cd", "1", np.ones(1))
    late.set_text("computed_from_version_id", was)
    with pytest.raises(ExchangeError, match="which this base was made from"):
        c.add_results(late, 3, tmp_path / "no.gamut", missing="failed")
    assert c.add_results(late, 3, tmp_path / "d.gamut", missing="failed", assume_same_study=True).compared == 1
    late.set_text("computed_from_version_id", "12345678-1234-4234-9234-123456789abc")
    assert refused(c.add_results, late, 3, tmp_path / "no.gamut", missing="failed") == "R5"
    capfd.readouterr()
    c.add_results(late, 3, tmp_path / "word.gamut", missing="failed", assume_same_study=True)
    assert "which the base does not know; they are added on your word" in capfd.readouterr().err
    exchange.repack(tmp_path / "b.gamut", tmp_path / "same.gamut")
    assert capfd.readouterr().err == "" and exchange.open_study(tmp_path / "same.gamut").text("version_id") == was


def test_a_study_saved_for_3_0_and_for_3_1(tmp_path):
    s = runs(1)
    for_3_0(s.create, tmp_path / "old.gamut")
    s.create(tmp_path / "a.gamut")
    s.create_revision(runs(2), 2, tmp_path / "b.gamut")
    first = exchange.open_study(tmp_path / "a.gamut").text("version_id")
    assert first and exchange.open_study(tmp_path / "b.gamut").text("ancestor_version_ids") == first


def test_the_limits_of_a_dictionary_of_model_data(tmp_path):
    def create(count):
        s = exchange.new_study()
        s.add_quantity("a", "1", np.empty(0))
        s.declare_input("a", "design", (0.0, 1.0))
        s.add_quantity("b", "1", np.empty(0))
        numbers = {"x": {f"k{i}": i for i in range(count)}, "words": []}
        s.create_contract("m", 1, [Operation("o", "t", ["a"], {"b": "b"}, numbers)], tmp_path / f"{count}.gamut")
        return exchange.open_contract(tmp_path / f"{count}.gamut")

    create(65535)
    assert refused(create, 65536) == "X11"
    create(1)
    with h5py.File(tmp_path / "1.gamut", "r+", libver=("v110", "v110")) as f:
        data = f["gamut_operators/o/data"]
        attrs, scale = dict(data["words"].attrs), data["gamut_words_d0"]
        del data["words"]
        plist = h5py.h5p.create(h5py.h5p.DATASET_CREATE)
        plist.set_chunk((1,))
        kind = h5py.h5t.C_S1.copy()
        kind.set_size(2**26 + 1)
        kind.set_strpad(h5py.h5t.STR_NULLPAD)
        kind.set_cset(h5py.h5t.CSET_UTF8)
        h5py.h5d.create(data.id, b"words", kind, h5py.h5s.create_simple((0,), (h5py.h5s.UNLIMITED,)), plist)
        data["words"].dims[0].attach_scale(scale)
    assert refused(exchange.open_contract, tmp_path / "1.gamut") == "X11"


def test_what_a_file_for_an_older_reader_leaves_out(tmp_path, capfd):
    s = runs(1)
    for_3_0(s.create, tmp_path / "none.gamut")
    told = capfd.readouterr().err
    assert "the order of its objects" in told and "results" not in told   # mach comes before cl
    s = runs(1, said=("cl",))
    s.add_row_label("turbulence", "condition", ["sa"], np.array([0], np.int32))
    a = saved(s, tmp_path / "a.gamut")
    again = runs(2, said=("cl",))
    again.add_row_label("turbulence", "condition", ["sa"], np.array([0], np.int32))
    assert capfd.readouterr().err == ""
    want = ('its version id; when and with what it was written; the order of its objects; which quantities are results: "cl"; '
            'which categories were set or found: "turbulence"')
    exchange.repack(tmp_path / "a.gamut", tmp_path / "b.gamut", for_reader="3.0")
    assert want in capfd.readouterr().err
    for_3_0(a.create, tmp_path / "c.gamut")
    assert want in capfd.readouterr().err
    # A study that is still being built has the id it was saved with.
    for_3_0(s.create, tmp_path / "again.gamut")
    assert want in capfd.readouterr().err
    # A file of 3.0 has nothing to lose, and the operations of a model still say what a result is.
    exchange.repack(tmp_path / "b.gamut", tmp_path / "d.gamut", for_reader="3.0")
    assert capfd.readouterr().err == ""
    m = exchange.new_study()
    m.add_quantity("a", "1", np.empty(0))
    m.declare_input("a", "design", (0.0, 1.0))
    m.add_quantity("b", "1", np.empty(0), role="result")
    m.create_contract("m", 1, [Operation("o", "t", ["a"], {"b": "b"}, {})], tmp_path / "m31.gamut")
    exchange.repack(tmp_path / "m31.gamut", tmp_path / "m.gamut", for_reader="3.0")
    assert "which quantities are results" not in capfd.readouterr().err
    f = exchange.new_study()
    f.add_support("s", "m", ids(1), np.zeros((1, 2)))
    f.add_quantity("u", "1", np.empty((0, 1)), mesh="s", role="result")
    f.add_quantity("b", "1", np.empty(0))
    assert refused(f.create_contract, "m", 1, [Operation("o", "t", ["u"], {"b": "b"}, {})], tmp_path / "no.gamut") == "M6"
    # A prediction names its sources, a revision the files it grew from.
    q = exchange.new_study()
    q.set_rows(ids(1))
    q.add_quantity("a", "1", np.ones(1))
    q = saved(q, tmp_path / "q.gamut")
    request = exchange.open_contract(tmp_path / "m31.gamut").prepare_request(q, ids(1), "r", 1)
    for_3_0(request.publish, ids(1), [exchange.Answer("b", "1", [("row", "row", 1)], None, np.ones(1))], tmp_path / "p.gamut")
    assert "the version ids of the model and the query" in capfd.readouterr().err
    for_3_0(a.create_revision, again, 2, tmp_path / "r.gamut")
    assert "the version ids of the files it grew from" in capfd.readouterr().err


def test_a_set_category_that_the_model_does_not_know(tmp_path):
    m = model(tmp_path / "m.gamut")
    for role, told in (("condition", True), ("design", True), ("result", False), ("categorical", False)):
        q = query([5], [1])
        q.add_row_label("turbulence", role, ["sa"], np.array([0], np.int32))
        q = saved(q, tmp_path / f"{role}.gamut")
        if told:
            assert "does not know" in m.prepare_request(q, q.rows(), "r", 1).remarks()[-1]
            assert refused(m.prepare_request, q, q.rows(), "r", 1, strict=True) == "P2"
        else:
            m.prepare_request(q, q.rows(), "r", 1, strict=True)


def test_a_remark_stays_when_the_marking_is_turned_off(tmp_path, capsys):
    import gamut
    s = exchange.new_study()
    s.set_text("marking", "CUI")
    for name, bounds in (("mach", (4.0, 8.0)), ("alpha", (-5.0, 5.0))):
        s.add_quantity(name, "1", np.empty(0))
        s.declare_input(name, "condition", bounds)
    s.add_quantity("cl", "1", np.empty(0))
    s.create_contract("m", 1, [Operation("o", "t", ["mach", "alpha"], {"cl": "cl"}, {})], tmp_path / "m.gamut")
    q = query([9, 6], [1, 1])
    q.set_text("marking", "CUI")
    q.create(tmp_path / "q.gamut")
    gamut.set_marking_notice(False)
    try:
        q = exchange.open_study(tmp_path / "q.gamut")
        m = exchange.open_contract(tmp_path / "m.gamut")
        assert capsys.readouterr().err == ""
        m.prepare_request(q, q.rows(), "r", 1)
        assert "outside the model's bounds" in capsys.readouterr().err
    finally:
        gamut.set_marking_notice(True)


def test_dictionaries_that_grew(tmp_path):
    def solver(rows, words, codes):
        s = runs(*rows)
        s.add_row_label("solver", "categorical", words, np.array(codes, np.int32))
        return s

    a = saved(solver((1,), ["rans"], [0]), tmp_path / "a.gamut")
    a.create_revision(solver((2,), ["rans", "les"], [1]), 2, tmp_path / "b.gamut")
    b = exchange.open_study(tmp_path / "b.gamut")
    # The old template still makes batches, and results of the first version still fit.
    b.create_revision(solver((3,), ["rans"], [0]), 3, tmp_path / "c.gamut")
    c = exchange.open_study(tmp_path / "c.gamut")
    assert c.row_label("solver")[1] == ["rans", "les"] and c.row_label("solver")[2].tolist() == [0, 1, 0]
    r = solver((1,), ["rans"], [0])
    r.add_quantity("cd", "1", np.array([0.1]))
    r.set_text("computed_from_version_id", a.text("version_id"))
    assert c.add_results(r, 4, tmp_path / "d.gamut", missing="failed").compared == 2
    # A batch that has only the second, or a new one first, means them by name.
    b.create_revision(solver((3, 4), ["les", "dns"], [1, 0]), 3, tmp_path / "e.gamut")
    e = exchange.open_study(tmp_path / "e.gamut")
    assert e.values("solver").tolist() == ["rans", "les", "dns", "les"] and e.row_label("solver")[1] == ["rans", "les", "dns"]
    # A model that knows one of them answers for its rows.
    s = exchange.new_study()
    s.add_row_label("solver", "categorical", ["rans"], np.empty(0, np.int32))
    s.add_quantity("cl", "1", np.empty(0))
    s.create_contract("m", 1, [Operation("o", "t", ["solver"], {"cl": "cl"}, {})], tmp_path / "m.gamut")
    m = exchange.open_contract(tmp_path / "m.gamut")
    assert m.prepare_request(c, ids(3, 1), "r", 1).inputs().row_label("solver")[1:][0] == ["rans"]
    with pytest.raises(ExchangeError, match="row ID 2 is \"les\""):
        m.prepare_request(c, ids(2), "r", 1)


def test_a_request_tells_other_descriptions(tmp_path):
    m = model(tmp_path / "m.gamut", "positive nose up")
    silent = model(tmp_path / "silent.gamut", None)
    for of, words, told in ((m, None, 'only the model says in words what "alpha" is; check that the query means the same'), (m, "positive nose up", None),
                            (silent, "positive nose up", 'only the query says in words what "alpha" is'), (silent, None, None),
                            (m, "positive nose down", '"positive nose down" in the query and as "positive nose up" in the model')):
        q = query([5], [1], words)
        remarks = of.prepare_request(q, q.rows(), "r", 1).remarks()
        assert len(remarks) == (told is not None) and all(told in r for r in remarks)
        # A bare query to a described model is the usual way to ask.
        if told and "only the model" not in told:
            assert refused(of.prepare_request, q, q.rows(), "r", 1, strict=True) == "P2"
        else:
            assert of.prepare_request(q, q.rows(), "r", 1, strict=True).remarks() == remarks


@pytest.mark.parametrize("late", [False, True])
@pytest.mark.parametrize("wide_first", [False, True])
def test_a_join_compares_both_input_ranges(tmp_path, late, wide_first):
    def flights(name, row, high, lift):
        s = exchange.new_study()
        s.set_rows(ids(row))
        s.add_quantity("mach", "1", np.array([0.5]))
        s.declare_input("mach", "condition", (0., high))
        s.add_typed_quantity("cl", "1", np.array([lift]), reasons=np.array([exchange.FAILED], np.uint8) if np.isnan(lift) else None)
        s.set_description("cl", "Positive up")
        return saved(s, tmp_path / name)

    a, b = (2., 1.) if wide_first else (1., 2.)
    base = flights("a", 12, a, np.nan)
    batch = flights("b", 12 if late else 18, b, 0.3)
    join = base.add_results if late else base.create_revision
    options = {"assume_same_study": True} if late else {}
    out, lines = tmp_path / "joined", []
    if late and not wide_first:
        assert refused(join, batch, 2, out, **options) == "R3"
        assert not out.exists()
        return
    assert refused(join, batch, 2, out, strict=True, remarks=lines, **options) == "R7"
    assert not out.exists() and not lines
    join(batch, 2, out, remarks=lines, **options)
    if wide_first:
        source = "results" if late else "batch"
        ranges = f"0 to 1 in the {source} and 0 to 2 in the base"
    else:
        ranges = "the base has 0 to 1 and the batch has 0 to 2"
    assert any("mach" in line and ranges in line for line in lines)
    assert exchange.open_study(out).input("mach")[1] == (0., 2.)


def test_a_batch_can_widen_the_bounds(tmp_path):
    def flights(row, mach, bounds):
        s = exchange.new_study()
        s.set_rows(ids(row))
        s.add_quantity("mach", "1", np.array([mach]))
        s.declare_input("mach", "condition", bounds)
        s.add_quantity("cl", "1", np.array([0.5]))
        return s

    a = saved(flights(1, 5.0, (4.0, 8.0)), tmp_path / "a.gamut")
    assert refused(a.create_revision, flights(2, 5.0, None), 2, tmp_path / "no.gamut") == "R3"
    for k, (given, want) in enumerate((((4.5, 7.0), (4.0, 8.0)), ((4.5, 9.0), (4.0, 9.0)))):
        a.create_revision(flights(2, 5.0, given), 2, tmp_path / f"w{k}.gamut")
        assert exchange.open_study(tmp_path / f"w{k}.gamut").input("mach")[1] == want
    a.create_revision(flights(2, 9.0, (4.0, 10.0)), 2, tmp_path / "b.gamut")
    b = exchange.open_study(tmp_path / "b.gamut")
    assert b.input("mach") == ("condition", (4.0, 10.0))
    # Results that were computed for the first version still fit.
    r = flights(1, 5.0, (4.0, 8.0))
    r.add_quantity("cd", "1", np.array([0.1]))
    r.set_text("computed_from_version_id", a.text("version_id"))
    b.add_results(r, 3, tmp_path / "c.gamut", missing="failed")
    assert exchange.open_study(tmp_path / "c.gamut").input("mach") == ("condition", (4.0, 10.0))
    r = flights(1, 5.0, (4.0, 11.0))
    r.set_text("computed_from_version_id", a.text("version_id"))
    assert refused(b.add_results, r, 3, tmp_path / "no.gamut") == "R3"


def test_an_input_can_have_an_uncertainty(tmp_path):
    s = runs(1, 2, mach_std=[0.03, 0.03])
    s.set_relation("mach_std", "mach", statistic="std")
    s.create(tmp_path / "a.gamut")
    assert exchange.open_study(tmp_path / "a.gamut").relation("mach_std") == {"of": "mach", "statistic": "std"}
    assert refused(for_3_0, s.create, tmp_path / "old.gamut") == "X3"
    s = runs(1, 2, a=[1, 1])
    assert refused(s.set_relation, "a", "mach", with_respect_to="mach") == "X3"


def test_two_uncertainties_can_be_told_apart(tmp_path, capfd):
    def study(first, second):
        s = runs(1, 2, u=[1, 1], v=[2, 2])
        s.set_relation("u", "cl", **first)
        s.set_relation("v", "cl", **second)
        return s

    std, q = {"statistic": "std"}, {"statistic": "quantile", "q": 0.05}
    for first, second in ((std, std), (q, q), ({**std, "method": "a"}, {**std, "method": "a"})):
        with pytest.raises(ExchangeError, match="its own method"):
            study(first, second)
    # A derivative has no method, so two of them stay possible.
    for k, (first, second) in enumerate(((std, q), (std, {**std, "method": "U95 / 2"}), (q, {**q, "q": 0.95}),
                                         ({"with_respect_to": "mach"},) * 2)):
        study(first, second).create(tmp_path / f"{k}.gamut")
    # Files that have such a pair, as 3.0 allowed, can be read and written again.
    with h5py.File(tmp_path / "1.gamut", "r+") as f:
        del f["v"].attrs["gamut_method"]
    exchange.repack(tmp_path / "1.gamut", tmp_path / "again.gamut")
    capfd.readouterr()
    exchange.open_study(tmp_path / "again.gamut").validate()
    assert "both the standard deviation" in capfd.readouterr().err
    report = gamut.validate(tmp_path / "again.gamut")
    assert report.ok and len(report.warnings) == 1 and "own method" in report.warnings[0].message
    assert cli.main(["validate", str(tmp_path / "again.gamut"), "--json"]) == 0
    doc = json.loads(capfd.readouterr().out)
    assert doc["ok"] and doc["warnings"] == 1 and doc["findings"] == [report.warnings[0].__dict__]


def test_late_statistics_must_be_distinguishable(tmp_path):
    def source(name, method):
        s = runs(4, **{name: [0.1]})
        s.set_relation(name, "cl", statistic="std", **({"method": method} if method else {}))
        return s

    a = saved(source("sigma", None), tmp_path / "a.gamut")
    out = tmp_path / "later.gamut"
    with pytest.raises(gamut.GamutError, match="its own method"):
        a.add_results(source("spread", None), 2, out, assume_same_study=True)
    assert not out.exists()
    a.add_results(source("spread", "replicates"), 2, out, assume_same_study=True)
    assert exchange.open_study(out).relation("spread")["method"] == "replicates"


@pytest.mark.parametrize("role", ["result", "condition"])
def test_late_positions_do_not_count_as_repeated_field_values(tmp_path, capfd, role):
    def one(name, observed, pressure):
        s = exchange.new_study()
        s.set_rows(ids(0))
        s.add_mesh("skin", gamut.Mesh([[0., 0.], [1., 0.]]), units="m", positions="at", reference=False)
        points = np.array([[[0., .1], [1., .7]]]) if observed else np.full((1, 2, 2), np.nan)
        s.add_quantity("at", "m", points, mesh="skin", vector=["x", "y"], role="result",
                       **({} if observed else {"reasons": "not observed"}))
        if pressure:
            s.add_quantity("p", "Pa", np.array([[101., 99.]]), mesh="skin", role=role, description="Static pressure.")
        return saved(s, tmp_path / name)

    a = one("a", False, True)
    for repeat in (False, True):
        b = one(f"b{repeat}", True, repeat)
        capfd.readouterr()
        a.add_results(b, 2, tmp_path / f"out{repeat}", assume_same_study=True)
        assert ('values of "p" at points whose positions' in capfd.readouterr().err) == (not repeat)


def test_a_category_can_be_a_result(tmp_path):
    s = runs(1, 2)
    s.add_row_label("regime", "result", ["attached", "buffet"], np.array([0, 1], np.int32))
    for_3_0(s.create, tmp_path / "old.gamut")
    assert exchange.open_study(tmp_path / "old.gamut").row_label("regime")[0] == "categorical"
    a = saved(s, tmp_path / "a.gamut")
    assert a.row_label("regime")[0] == "result"
    # One found after the runs arrives like any other result.
    base = saved(runs(1, 2), tmp_path / "b.gamut")

    def late(rows, role):
        r = exchange.new_study()
        r.set_rows(ids(*rows))
        r.set_text("computed_from_version_id", base.text("version_id"))
        r.add_row_label("regime", role, ["attached", "buffet"], np.array([1, 0][:len(rows)], np.int32))
        return r

    told = base.add_results(late((2, 1), "result"), 2, tmp_path / "c.gamut")
    assert told.compared == 0   # nothing but the row IDs says so
    assert exchange.open_study(tmp_path / "c.gamut").row_label("regime")[2].tolist() == [0, 1]
    assert refused(base.add_results, late((2, 1), "categorical"), 2, tmp_path / "no.gamut") == "R3"
    assert refused(base.add_results, late((2,), "result"), 2, tmp_path / "no.gamut") == "R5"


def test_a_shape_is_completed_whole_or_not(tmp_path):
    sites, nan = ids(1, 2), np.nan

    def shaped(x, y, base=None):
        s = exchange.new_study()
        s.set_rows(ids(1))
        add_position_mesh(s, "wing", "m", sites, "position", dimensions=2)
        for axis, v in (("x", x), ("y", y)):
            v = np.array([v], float)
            s.add_typed_quantity(axis, "m", v, support="wing",
                                 reasons=np.isnan(v).astype(np.uint8) * 2 if np.isnan(v).any() else None)
            s.set_component(axis, "position", axis)
        if base:
            s.set_text("computed_from_version_id", base.text("version_id"))
        return s

    a = saved(shaped([0, 1], [nan, nan]), tmp_path / "a.gamut")
    # Another run's heights, without the positions that would show it.
    assert refused(a.add_results, shaped([nan, nan], [5, 6], a), 2, tmp_path / "no.gamut") == "R5"
    assert refused(a.add_results, shaped([0, 1], [5, nan], a), 2, tmp_path / "no.gamut") == "R5"
    assert refused(a.add_results, shaped([0, 2], [5, 6], a), 2, tmp_path / "no.gamut") == "R6"
    a.add_results(shaped([0, 1], [5, 6], a), 2, tmp_path / "b.gamut")
    assert shape(exchange.open_study(tmp_path / "b.gamut"), "wing", row=1).points.tolist() == [[0, 5], [1, 6]]


@pytest.mark.parametrize("name", ["mach", "who"])
def test_damage_in_one_input_or_label_stops_that_one(tmp_path, name):
    s = runs(1, 2)
    s.add_row_label("who", "categorical", ["a", "b"], np.array([0, 1], np.int32))
    s.create(tmp_path / "a.gamut")
    with h5py.File(tmp_path / "a.gamut") as f:
        chunk = f[name].id.get_chunk_info(0)
    data = bytearray((tmp_path / "a.gamut").read_bytes())
    data[chunk.byte_offset + 4] ^= 0xFF
    (tmp_path / "b.gamut").write_bytes(data)
    with exchange.open_study(tmp_path / "b.gamut") as b:
        assert b.block("cl", b.rows())[0].tolist() == [1.0, 2.0]
        read = (lambda: b.block("mach", b.rows())) if name == "mach" else (lambda: b.row_label("who"))
        assert refused(read) == "V3"
        assert refused(b.validate) == "V3"


def test_another_writers_copy_keeps_its_version(tmp_path):
    runs(1).create(tmp_path / "a.gamut")
    with h5py.File(tmp_path / "a.gamut", "r+") as f:
        del f.attrs["file_id"], f.attrs["revision"]
        version = f.attrs["version_id"].decode()
    exchange.repack(tmp_path / "a.gamut", tmp_path / "b.gamut")
    b = exchange.open_study(tmp_path / "b.gamut")
    assert (b.text("version_id"), b.text("file_id"), b.revision()) == (version, None, (None, None))


def test_a_prediction_names_versions_that_can_be(tmp_path):
    m, q = model(tmp_path / "m.gamut"), saved(query([5], [1]), tmp_path / "q.gamut")
    request = m.prepare_request(q, q.rows(), "r", 1)
    e, = request.expected()
    request.publish(q.rows(), [exchange.Answer(e.result, e.units, e.dimensions, e.entities, np.array([0.5]))],
                    tmp_path / "p.gamut")
    for key, value in (("gamut_model_version_id", b"model"), ("gamut_query_version_id", None)):
        shutil.copy(tmp_path / "p.gamut", tmp_path / "x.gamut")
        with h5py.File(tmp_path / "x.gamut", "r+") as f:
            f.attrs.create(key, np.bytes_(value or f.attrs["version_id"]))
        assert refused(exchange.open_study, tmp_path / "x.gamut") == "X10"


def test_a_second_week_of_runs(tmp_path):
    def week(name, first, *angles):
        with gamut.create(tmp_path / name, format="gamut/2", inputs={"angle": {"units": "degree", "role": "design"}}, results={"cl": "1"}) as r:
            return [r.add_run({"angle": a, "cl": a / 10}, row_id=first + k) for k, a in enumerate(angles)]

    assert week("a.gamut", 0, 1, 2) == [0, 1] and week("more.gamut", 2, 3) == [2]
    with exchange.open_study(tmp_path / "a.gamut") as a, gamut.open(tmp_path / "more.gamut") as batch:
        a.create_revision(batch, 2, tmp_path / "b.gamut")
    assert exchange.open_study(tmp_path / "b.gamut").rows().tolist() == [0, 1, 2]


def test_complex_values_and_text_get_a_way_out():
    s = runs(1)
    with pytest.raises(TypeError, match="real and the imaginary part"):
        s.add_typed_quantity("h", "1", np.array([1 + 2j]))
    with pytest.raises(TypeError, match="categories of a label"):
        s.add_typed_quantity("h", "1", np.array(["a"]))


def test_chunks_leave_no_waste(tmp_path):
    s = exchange.new_study()
    s.set_rows(np.arange(10))
    s.add_index_axis("k", 200_000)
    s.add_typed_quantity("p", "Pa", np.zeros((10, 200_000), np.float32), ("k",))
    s.create(tmp_path / "a.gamut", compression=0)
    assert (tmp_path / "a.gamut").stat().st_size < 1.02 * (10 * 200_000 * 4 + 200_000 * 8)   # the values and the axis


def test_a_receiver_with_3_0_gets_late_results_and_described_quantities(tmp_path, capfd):
    a = saved(runs(1, 2), tmp_path / "a.gamut")
    late = runs(1)
    late.set_text("computed_from_version_id", a.text("version_id"))
    capfd.readouterr()
    for_3_0(late.create, tmp_path / "late.gamut")
    assert "the version id of the study its results were computed from" in capfd.readouterr().err
    assert late.text("computed_from_version_id") == a.text("version_id")
    old = exchange.open_study(tmp_path / "late.gamut")
    assert old.text("computed_from_version_id") is None and old.rows().tolist() == [1]

    with gamut.create(tmp_path / "p31.gamut", format="gamut/2",
                      results={"p": {"units": "Pa", "description": "gauge", "long_name": "Pressure"}}) as s:
        s.add_run({"p": 5.0})
    exchange.repack(tmp_path / "p31.gamut", tmp_path / "p.gamut", for_reader="3.0")
    assert 'the long names and descriptions of "p"' in capfd.readouterr().err
    old = exchange.open_study(tmp_path / "p.gamut")
    assert old.text("format_version") == "3.0" and shown(old, "p").description is None


def test_an_index_axis_is_checked_before_its_positions_are_given(tmp_path):
    s = exchange.new_study()
    s.set_rows(np.array([1], np.int64))
    s.add_index_axis("mode", 2)
    s.add_typed_quantity("f", "Hz", np.array([[5.0, 6.0]]), axes=("mode",))
    s.add_typed_quantity("p", "Pa", np.array([5.0]))
    s.create(tmp_path / "a.gamut")
    with h5py.File(tmp_path / "a.gamut", "r+", libver=("v110", "v110")) as f:
        f["mode"][...] = [0, 0]
    a = exchange.open_study(tmp_path / "a.gamut")
    assert a.names(exchange.AXES) == ["mode"] and a.block("p", a.rows())[0].tolist() == [5.0]
    for _ in range(2):
        with pytest.raises(ExchangeError) as e:
            a.axis("mode")
        assert e.value.rule == "X7"
