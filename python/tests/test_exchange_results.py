"""Results that arrive after their study (formats/gamut2/SPEC.md 6.4), and
revisions of studies opened with check "as_read"."""

import itertools

import numpy as np
import pytest

from gamut import exchange
from gamut.exchange import ExchangeError

I64 = np.int64
NAN = np.nan
ROWS = np.array([10, 3, 7, 5], dtype=I64)
SITES = np.array([4, 9, 2], dtype=I64)
POINTS = np.array([[0.0, 0.0], [1.0, 0.0], [0.0, 2.0]])
MACH = np.array([0.1, 0.2, 0.3, 0.4])
LOCAL = {11: [0, 1], 12: [5, 6, 7]}         # sites of each instance of "mesh"
PLACE = {(11, 0): 0.0, (11, 1): 1.0, (12, 5): 2.0, (12, 6): 3.0, (12, 7): 4.0}
CHOICE = {10: 12, 3: 11, 7: 12, 5: 11}      # row to instance
STATUS = ["converged", "failed", "waiting"]


def ids(*values):
    return np.array(values, dtype=I64)


def pressure(row, site):
    return row + site / 16


def study(rows, *, site_order=(0, 1, 2), local_order=1, mach=MACH, points=POINTS, status=None,
          choice=CHOICE, temp_scale=1.0):
    """The design's rows `rows`, each support listing its sites in an order of
    its own; `local_order` -1 reverses the sites in each instance."""
    s = exchange.new_study()
    s.set_rows(ids(*rows))
    at = {int(r): k for k, r in enumerate(ROWS)}
    s.add_quantity("mach", "1", np.array([mach[at[r]] for r in rows]))
    s.declare_input("mach", "condition", (0.0, 1.0))
    order = list(site_order)
    s.add_support("wall", "m", SITES[order], np.asarray(points)[order])
    s.add_row_label("status", "status", STATUS,
                    np.array([(status or {}).get(r, 0) for r in rows], dtype=np.int32))
    instances = [12, 11] if local_order < 0 else [11, 12]
    offsets, sites, place = [0], [], []
    for k in instances:
        local = LOCAL[k][::local_order]
        sites += local
        place += [[PLACE[k, i]] for i in local]
        offsets.append(len(sites))
    s.add_changing_support("mesh", "m", ids(*instances), ids(*offsets), ids(*sites),
                           np.array(place),
                           ids(*[instances.index(choice[r]) for r in rows]))
    s.local = {k: LOCAL[k][::local_order] for k in instances}
    s.site_ids = SITES[order]
    s.row_ids = list(rows)
    s.choice = choice
    s.temp_scale = temp_scale
    return s


def add_pressure(s, missing=(), code=exchange.FAILED, name="p", dtype=np.float32):
    v = np.array([[pressure(r, i) for i in s.site_ids] for r in s.row_ids], dtype=dtype)
    codes = np.zeros(v.shape, dtype=np.uint8)
    for r, i in missing:
        k = s.row_ids.index(r), list(s.site_ids).index(i)
        v[k], codes[k] = NAN, code
    s.add_typed_quantity(name, "Pa", v, [], "wall", codes if missing else None)


def add_temp(s, missing_rows=()):
    v, codes = [], []
    for r in s.row_ids:
        for i in s.local[s.choice[r]]:
            gone = r in missing_rows
            v.append(NAN if gone else s.temp_scale * (100 * r + i))
            codes.append(exchange.NOT_OBSERVED if gone else 0)
    s.add_typed_quantity("temp", "K", np.array(v), [], "mesh",
                         np.array(codes, dtype=np.uint8) if missing_rows else None)


def published(s, path, revision=1):
    s.set_text("file_id", "design")
    s.set_revision(revision)
    s.create(path)
    return exchange.open_study(path)


@pytest.fixture
def base(tmp_path):
    """Pressure is missing in all of row 3 and at one site of row 7, and the
    temperature in rows 5 and 3."""
    s = study(ROWS, status={3: 1, 5: 2})
    add_pressure(s, [(3, 4), (3, 9), (3, 2), (7, 2)])
    add_temp(s, [3, 5])
    return published(s, tmp_path / "base.gamut")


def results(base, rows, tmp_path=None, **given):
    s = study(rows, **{"site_order": (2, 0, 1), "local_order": -1, **given})
    if base is not None:
        s.set_text("computed_from_version_id", base.text("version_id"))
    return s


@pytest.mark.parametrize("check", ["as_read", "whole"])
def test_fills_in_what_is_missing(tmp_path, base, check):
    r = results(base, [5, 3])
    add_pressure(r)
    add_temp(r)
    r.create(tmp_path / "r.gamut")
    if check == "as_read":
        base = exchange.open_study(tmp_path / "base.gamut", check="as_read")
        r = exchange.open_study(tmp_path / "r.gamut", check="as_read")
    out = base.add_results(r, 2, tmp_path / "2.gamut", status={3: "converged"})
    # Row 5 had its pressure already and is given it again.
    assert (out.values, out.repeated) == (3 + 4, 3)
    assert out.status == {5: "waiting", 3: "converged"}
    new = exchange.open_study(tmp_path / "2.gamut")
    assert new.revision() == (2, 1) and new.text("file_id") == "design"
    assert new.text("ancestor_version_ids") == base.text("version_id")
    assert new.text("version_id") not in ("", base.text("version_id"))
    np.testing.assert_array_equal(new.rows(), ROWS)
    v, codes = new.block("p", ROWS)[:2]
    np.testing.assert_array_equal(new.support("wall")[1], SITES)
    want = np.array([[pressure(r, i) for i in SITES] for r in ROWS], dtype=np.float32)
    assert codes[2, 2] == exchange.FAILED and np.count_nonzero(codes) == 1
    np.testing.assert_array_equal(np.where(codes == 0, v, want), want)
    v, codes = new.changing_block("temp", "mesh", ROWS)[:2]
    assert codes is None or not np.any(codes)
    np.testing.assert_array_equal(
        v.ravel(), [100 * r + i for r in ROWS for i in LOCAL[CHOICE[int(r)]]])
    np.testing.assert_array_equal(new.row_label("status")[2], [0, 0, 0, 2])


def test_adds_quantities(tmp_path, base):
    r = results(base, [7, 10])
    add_pressure(r, name="q", dtype=np.float64, missing=[(7, 9)])
    r.add_label_axis("component", ["x", "y"])
    r.add_quantity_on_axes("force", "N", np.array([[7.0, 7.5], [10.0, 10.5]]), ["component"])
    with pytest.raises(ExchangeError, match="R5.*reason"):
        base.add_results(r, 2, tmp_path / "2.gamut")
    out = base.add_results(r, 2, tmp_path / "2.gamut", missing="not observed")
    assert (out.values, out.repeated) == (5 + 4, 0)
    new = exchange.open_study(tmp_path / "2.gamut")
    v, codes = new.block("q", ROWS)[:2]
    np.testing.assert_array_equal(codes, [[0, 0, 0], [1, 1, 1], [0, 2, 0], [1, 1, 1]])
    np.testing.assert_array_equal(v[0], [pressure(10, i) for i in SITES])
    assert v[2, 0] == pressure(7, 4) and v[2, 2] == pressure(7, 2) and np.isnan(v[1]).all()
    v, codes = new.block("force", ROWS)[:2]
    np.testing.assert_array_equal(v[[0, 2]], [[10.0, 10.5], [7.0, 7.5]])
    np.testing.assert_array_equal(codes, [[0, 0], [1, 1], [0, 0], [1, 1]])
    # What the study had is as it was.
    np.testing.assert_array_equal(new.block("p", ROWS)[1], base.block("p", ROWS)[1])


def test_results_of_an_earlier_version_and_of_none(tmp_path, base):
    first = results(base, [3])
    add_pressure(first)
    base.add_results(first, 2, tmp_path / "2.gamut")
    second = exchange.open_study(tmp_path / "2.gamut")
    late = results(base, [5])
    add_temp(late)
    second.add_results(late, 3, tmp_path / "3.gamut")
    third = exchange.open_study(tmp_path / "3.gamut")
    assert third.text("ancestor_version_ids").split("/") == [second.text("version_id"),
                                                          base.text("version_id")]
    # The first study did not grow from the second.
    newer = results(second, [5])
    add_temp(newer)
    with pytest.raises(ExchangeError, match="R5"):
        base.add_results(newer, 9, tmp_path / "9.gamut")
    assert base.add_results(newer, 9, tmp_path / "8.gamut", assume_same_study=True).values > 0
    unnamed = results(None, [5])
    add_temp(unnamed)
    with pytest.raises(ExchangeError, match="R5.*state that they belong"):
        base.add_results(unnamed, 9, tmp_path / "9.gamut")
    base.add_results(unnamed, 9, tmp_path / "9.gamut", assume_same_study=True)



@pytest.mark.parametrize("belong", [False, True])
@pytest.mark.parametrize("rule, words, rows, given", [
    ("R3", "mach", [5, 3], {"mach": np.array([0.1, 0.25, 0.3, 0.4])}),
    ("R3", "site ID 9 is at another point in the results", [5, 3],
     {"points": POINTS + [[0, 0], [1e-9, 0], [0, 0]]}),
    ("R3", "row ID 5 has instance ID 11 in the base and 12", [5, 3],
     {"choice": {**CHOICE, 5: 12}}),
    ("R6", "row ID 10 has", [10, 3], {"temp_scale": 1 + 2**-52}),
])
def test_refuses_what_does_not_agree(tmp_path, base, belong, rule, words, rows, given):
    r = results(base, rows, **given)
    add_temp(r)
    with pytest.raises(ExchangeError, match=words) as refused:
        base.add_results(r, 2, tmp_path / "2.gamut", assume_same_study=belong)
    assert refused.value.rule == rule
    assert not (tmp_path / "2.gamut").exists()


def test_refusals(tmp_path, base):
    path = tmp_path / "2.gamut"

    def refused(rule, words, change, **options):
        r = results(base, options.pop("rows", [5, 3]))
        change(r)
        with pytest.raises(ExchangeError, match=words) as e:
            base.add_results(r, options.pop("revision", 2), path, **options)
        assert e.value.rule == rule, e.value
        assert not path.exists()

    refused("R5", "no result", lambda r: None)
    refused("R1", "not later", add_temp, revision=1)
    refused("R5", "is an input", lambda r: (
        r.add_quantity("alpha", "deg", np.array([1.0, 2.0])),
        r.declare_input("alpha", "condition", (0.0, 9.0))))
    refused("R5", "int64", lambda r: r.add_typed_quantity("n", "1", ids(1, 2)), missing="failed")
    refused("R2", "note", lambda r: (add_temp(r), r.set_text("note", "rerun")))
    refused("R5", "no category", add_temp, status={3: "done"})
    refused("R5", "row ID 10", add_temp, status={10: "converged"})
    refused("R5", "every row", lambda r: (
        r.add_moving_support("wing", "m", ids(1), ids(0), np.zeros((1, 1, 1)), ids(0, 0)),
        add_temp(r)))
    refused("R3", "temp", lambda r: r.add_typed_quantity("temp", "K", np.zeros(2)))
    refused("X3", "already names", lambda r: r.add_label_axis("p", ["x"]))


def test_unknown_row_and_other_identity(tmp_path, base):
    r = exchange.new_study()
    r.set_text("computed_from_version_id", base.text("version_id"))
    r.set_rows(ids(4))
    r.add_quantity("lift", "N", np.array([1.0]))
    with pytest.raises(ExchangeError, match="R5.*4"):
        base.add_results(r, 2, tmp_path / "2.gamut", missing="failed")
    r = results(None, [5])
    add_temp(r)
    r.set_text("file_id", "design")
    r.set_revision(1)
    base.add_results(r, 2, tmp_path / "2.gamut", assume_same_study=True)
    two = exchange.open_study(tmp_path / "2.gamut")
    assert (two.text("file_id"), two.revision()) == (base.text("file_id"), (2, 1))


def test_any_order_of_arrival_gives_the_same_values(tmp_path, base):
    """Two sets of results for different places, in either order."""
    def pressures(b):
        r = results(b, [3, 7])
        add_pressure(r)
        return r

    def temps(b):
        r = results(b, [5, 3])
        add_temp(r)
        return r

    seen = []
    for k, order in enumerate(itertools.permutations([pressures, temps])):
        s = base
        for revision, make in enumerate(order, 2):
            path = tmp_path / f"{k}-{revision}.gamut"
            s.add_results(make(base), revision, path)
            s = exchange.open_study(path)
        seen.append([s.block("p", ROWS)[0].tobytes(),
                     s.changing_block("temp", "mesh", ROWS)[0].tobytes()])
        assert not np.any(s.block("p", ROWS)[1])
    assert seen[0] == seen[1]


@pytest.mark.parametrize("check", ["as_read", "whole"])
def test_revision_adds_categories(tmp_path, base, check):
    batch = exchange.new_study()
    s = study([5], site_order=(1, 2, 0), local_order=-1)
    add_pressure(s)
    add_temp(s)
    s.create(tmp_path / "all.gamut")
    # The same rows cannot come twice.
    with pytest.raises(ExchangeError, match="R4"):
        base.create_revision(s, 2, tmp_path / "2.gamut")
    del batch
    new = exchange.new_study()
    new.set_rows(ids(42))
    new.add_quantity("mach", "1", np.array([0.9]))
    new.declare_input("mach", "condition", (0.0, 1.0))
    order = [1, 2, 0]
    new.add_support("wall", "m", SITES[order], POINTS[order])
    new.add_row_label("status", "status", [*STATUS, "stopped, limit"], np.array([3], np.int32))
    new.add_changing_support("mesh", "m", ids(12, 11, 20), ids(0, 3, 5, 6), ids(7, 6, 5, 1, 0, 0),
                             np.array([[4.0], [3.0], [2.0], [1.0], [0.0], [9.0]]), ids(0))
    new.add_typed_quantity("p", "Pa", np.array([[9.0, 2.0, 4.0]], np.float32), [], "wall")
    new.add_typed_quantity("temp", "K", np.array([7.0, 6.0, 5.0]), [], "mesh")
    new.create(tmp_path / "batch.gamut")
    if check == "as_read":
        base = exchange.open_study(tmp_path / "base.gamut", check="as_read")
        new = exchange.open_study(tmp_path / "batch.gamut", check="as_read")
    base.create_revision(new, 2, tmp_path / "2.gamut")
    out = exchange.open_study(tmp_path / "2.gamut")
    role, categories, codes = out.row_label("status")
    assert categories == [*STATUS, "stopped, limit"]
    np.testing.assert_array_equal(codes, [0, 1, 0, 2, 3])
    np.testing.assert_array_equal(out.block("p", ids(42))[0], [[4.0, 9.0, 2.0]])
    np.testing.assert_array_equal(out.changing_block("temp", "mesh", ids(42))[0].ravel(),
                                  [5.0, 6.0, 7.0])
    np.testing.assert_array_equal(out.block("p", ROWS)[1], base.block("p", ROWS)[1])
    assert out.catalog("mesh")[1].tolist() == [11, 12, 20]
    assert out.text("ancestor_version_ids") == base.text("version_id")
