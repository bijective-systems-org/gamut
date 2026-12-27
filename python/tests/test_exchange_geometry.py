"""Supports supplied by instance (formats/gamut2/SPEC.md 2.8) and read one
instance at a time."""

import numpy as np
import pytest

from gamut import exchange
from gamut.exchange import Cells, ExchangeError

I64 = np.int64


def ids(*values):
    return np.array(values, dtype=I64)


def meshes(n, sites, seed=0):
    """`n` instances of a few times `sites` sites, every third without cells."""
    rng = np.random.default_rng(seed)
    out = []
    for k in range(n):
        size = sites + int(rng.integers(0, sites))
        site_ids = rng.permutation(4 * size)[:size].astype(I64)
        points = rng.random((size, 3))
        cells = None
        if k % 3 != 1:
            count = size // 2
            offsets = np.arange(0, 3 * count + 1, 3, dtype=I64)
            corners = np.stack([rng.permutation(size)[:3] for _ in range(count)]) if size < 50 else \
                np.stack([np.arange(count), np.arange(count) + 1, np.arange(count) + 2], 1)
            cells = Cells(rng.permutation(count).astype(I64), np.full(count, 5, np.uint8), offsets,
                          site_ids[corners.ravel()])
        out.append((site_ids, points, cells))
    return out


EMPTY = Cells(ids(), np.empty(0, np.uint8), ids(0), ids())


def in_parts(s, parts, selectors, **given):
    counts = {"site_counts": ids(*[len(p[0]) for p in parts]),
              "cell_counts": ids(*[0 if p[2] is None else len(p[2].ids) for p in parts]),
              "node_id_count": sum(0 if p[2] is None else len(p[2].node_ids) for p in parts)}
    counts.update(given)
    site_counts = counts.pop("site_counts")
    s.add_changing_support_in_parts("mesh", "m", np.arange(len(parts), dtype=I64) + 7, site_counts,
                                    iter(parts), selectors, **counts)


@pytest.mark.parametrize("sites, on_disk", [(6, False), (6, True), (90_000, True)])
def test_changing_meshes(tmp_path, sites, on_disk):
    parts = meshes(5, sites)
    path = tmp_path / "s.gamut"
    s = exchange.new_study(path) if on_disk else exchange.new_study()
    s.set_rows(ids(10, 11, 12))
    in_parts(s, parts, ids(4, 0, 4))
    n = sum(len(parts[k][0]) for k in (4, 0, 4))
    s.add_typed_quantity("p", "Pa", np.arange(n, dtype=np.float32), [], "mesh")
    s.create(path)
    whole = exchange.new_study()
    whole.set_rows(ids(10, 11, 12))
    held = [(a, b, EMPTY if c is None else c) for a, b, c in parts]
    whole.add_changing_support("mesh", "m", np.arange(5, dtype=I64) + 7,
                               np.cumsum([0] + [len(p[0]) for p in parts]),
                               np.concatenate([p[0] for p in parts]),
                               np.concatenate([p[1] for p in parts]), ids(4, 0, 4))
    bases = np.cumsum([0] + [len(p[2].node_ids) for p in held])
    whole.set_changing_cells("mesh", np.cumsum([0] + [len(p[2].ids) for p in held]),
                             np.concatenate([p[2].ids for p in held]),
                             np.concatenate([p[2].types for p in held]),
                             np.concatenate([[0]] + [p[2].offsets[1:] + b
                                                     for p, b in zip(held, bases)]).astype(I64),
                             np.concatenate([p[2].node_ids for p in held]))
    for check in ("whole", "as_read"):
        read = exchange.open_study(path, check="all" if check == "whole" else check)
        for k, (site_ids, points, cells) in enumerate(held):
            g = read.geometry("mesh", instance=7 + k)
            assert g.instance == 7 + k
            np.testing.assert_array_equal(g.site_ids, site_ids)
            np.testing.assert_array_equal(g.points, points)
            for a, b in zip(g.cells, cells, strict=True):
                np.testing.assert_array_equal(a, b)
        assert read.geometry("mesh", row=11).instance == 7
        for a, b in zip(read.catalog("mesh"), whole.catalog("mesh"), strict=True):
            np.testing.assert_array_equal(a, b)
        for a, b in zip(read.changing_cells("mesh"), whole.changing_cells("mesh"), strict=True):
            np.testing.assert_array_equal(a, b)
        with pytest.raises(ExchangeError, match="X13.*instance ID 99"):
            read.geometry("mesh", instance=99)
        with pytest.raises(ValueError, match="either a row or an instance"):
            read.geometry("mesh")


@pytest.mark.parametrize("sites, on_disk", [(5, False), (100_000, True)])
def test_moving_points(tmp_path, sites, on_disk):
    rng = np.random.default_rng(1)
    points = rng.random((4, sites, 2))
    path = tmp_path / "s.gamut"
    s = exchange.new_study(path) if on_disk else exchange.new_study()
    s.set_rows(ids(1, 2))
    s.add_moving_support_in_parts("wing", "m", ids(5, 6, 7, 8), np.arange(sites, dtype=I64),
                                  (points[k] for k in range(4)), ids(3, 0), dimensions=2)
    s.set_cells("wing", ids(0), np.array([5], np.uint8), ids(0, 3), ids(0, 1, 2))
    s.create(path)
    read = exchange.open_study(path, check="as_read")
    np.testing.assert_array_equal(read.moving_support("wing").points, points)
    g = read.geometry("wing", row=1)
    assert g.instance == 8
    np.testing.assert_array_equal(g.points, points[3])
    np.testing.assert_array_equal(g.cells.node_ids, [0, 1, 2])


def test_fixed_geometry():
    s = exchange.new_study()
    s.add_support("wall", "m", ids(3, 1), np.array([[0.0], [1.0]]))
    g = s.geometry("wall")
    assert g.instance is None and g.cells is None
    np.testing.assert_array_equal(g.site_ids, [3, 1])
    with pytest.raises(ValueError, match="fixed"):
        s.geometry("wall", instance=0)


@pytest.mark.parametrize("on_disk", [False, True])
def test_refusals_leave_the_study_as_it_was(tmp_path, on_disk):
    path = tmp_path / "s.gamut"
    s = exchange.new_study(path) if on_disk else exchange.new_study()
    s.set_rows(ids(10))
    # Large enough to go to the disk at once.
    parts = meshes(3, 90_000 if on_disk else 9)

    def refused(rule, words, change=lambda p: p, **given):
        with pytest.raises((ExchangeError, ValueError), match=words) as e:
            in_parts(s, change(list(parts)), ids(0), **given)
        assert getattr(e.value, "rule", None) == rule, e.value
        assert s.names(exchange.SUPPORTS) == []

    counts = [len(p[0]) for p in parts]
    refused("X13", "site IDs and has", site_counts=ids(counts[0] + 1, counts[1], counts[2]))
    refused("X14", "more than the", node_id_count=4)
    refused("X14", "node IDs and declare", node_id_count=10**6)
    twice = parts[2][0].copy()
    twice[1] = twice[0]
    refused("X7", "twice|more than once|again|repeat", lambda p: [*p[:2], (twice, *p[2][1:])])
    far = parts[2][1].copy()
    far[-1, -1] = np.nan
    refused("X8", "", lambda p: [*p[:2], (p[2][0], far, p[2][2])])
    with pytest.raises(RuntimeError, match="stopped"):
        def broken():
            yield parts[0]
            raise RuntimeError("stopped")
        s.add_changing_support_in_parts("mesh", "m", ids(1, 2), ids(*counts[:2]), broken(), ids(0),
                                        cell_counts=ids(len(parts[0][2].ids), 0),
                                        node_id_count=len(parts[0][2].node_ids))
    with pytest.raises(ExchangeError, match="1 of its 2 instances.*next is instance ID 2"):
        s.add_changing_support_in_parts("mesh", "m", ids(1, 2), ids(*counts[:2]), iter(parts[:1]),
                                        ids(0), cell_counts=ids(len(parts[0][2].ids), 0),
                                        node_id_count=len(parts[0][2].node_ids))
    in_parts(s, parts, ids(2))
    s.create(path)
    np.testing.assert_array_equal(exchange.open_study(path).geometry("mesh", row=10).points,
                                  parts[2][1])
