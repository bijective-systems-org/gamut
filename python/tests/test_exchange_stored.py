"""Studies opened with check "as_read" (formats/gamut2/SPEC.md 4.1): they give
exactly what the same file gives in memory, and never an unchecked value."""

import h5py
import numpy as np
import pytest

from calls import shown
from gamut import exchange
from gamut.exchange import ExchangeError

I64 = np.int64
NAN = np.nan


def ids(*values):
    return np.array(values, dtype=I64)


def study(seed=0, rows=7, *, row_offset=0):
    """A study with every kind of support, quantity and label."""
    rng = np.random.default_rng(seed)
    s = exchange.new_study()
    s.set_text("file_id", f"study-{seed}")
    s.set_revision(1)
    row_ids = rng.permutation(100)[:rows].astype(I64) + row_offset
    s.set_rows(row_ids)
    s.add_row_label("status", "status", ["converged", "stopped early (limit)", "échoué"],
                    rng.integers(0, 3, rows).astype(np.int32))
    group = np.sort(rng.integers(0, 3, rows)).astype(np.int32)
    s.add_row_label("shape", "group", ["a", "b", "c", "d"], group)
    s.add_quantity("mach", "1", rng.random(rows))
    s.declare_input("mach", "condition", (0.0, 1.0))
    s.add_coordinate_axis("freq", "Hz", np.array([10.0, 20.0, 40.0]))
    s.add_label_axis("component", ["x", "y"])
    s.add_index_axis("mode", 4)
    s.add_quantity_on_axes("profile", "m", rng.random((rows, 3)), ["freq"])
    s.declare_input("profile", "design", (0.0, 1.0))
    s.add_typed_quantity("count", "1", rng.integers(0, 1 << 60, rows).astype(I64))
    s.add_constant("area", "m2", np.array(2.5))

    s.add_support("wall", "m", ids(4, 9, 2, 7), rng.random((4, 3)))
    s.set_cells("wall", ids(5, 1), np.array([5, 5], dtype=np.uint8), ids(0, 3, 6),
                ids(4, 9, 2, 9, 2, 7))
    s.add_support("probes", "mm", ids(1, 0), rng.random((2, 2)))
    s.add_correspondence("on_wall", "wall", "probes", ids(9, 2), ids(0, 1))
    s.add_moving_support("wing", "m", ids(0, 1, 2), ids(3, 1, 8), rng.random((3, 3, 2)),
                         group.astype(I64), group="shape")
    # A catalog of three instances of 2, 5 and 3 sites, the middle one without cells.
    s.add_changing_support("mesh", "m", ids(11, 12, 13), ids(0, 2, 7, 10),
                           ids(0, 1, 0, 1, 2, 3, 4, 7, 8, 9), rng.random((10, 3)),
                           choice := rng.integers(0, 3, rows).astype(I64))
    s.set_changing_cells("mesh", ids(0, 1, 1, 3), ids(0, 0, 1), np.array([3, 5, 3], np.uint8),
                         ids(0, 2, 5, 7), ids(0, 1, 7, 8, 9, 9, 7))
    s.add_mesh_label("region", "wall", "cells", ids(-4, 1 << 60))
    s.add_mesh_label("zone", "mesh", "sites", rng.integers(0, 2, 10).astype(np.int32),
                     ["inlet", "k-omega SST"])
    sites = int(np.array([2, 5, 3])[choice].sum())
    cells = int(np.array([1, 0, 2])[choice].sum())

    def with_gaps(shape, dtype=np.float64):
        v = rng.random(shape).astype(dtype)
        code = np.where(rng.random(shape) < 0.3, rng.integers(1, 5, shape), 0).astype(np.uint8)
        code.flat[0] = 2
        v[code != 0] = NAN
        return v, code

    v, code = with_gaps((rows, 4, 2, 3), np.float32)
    s.add_typed_quantity("spectrum", "Pa", v, ["component", "freq"], "wall", code)
    s.add_typed_quantity("speed", "m/s", rng.random((rows, 3)).astype(np.float32), [], "wing")
    v, code = with_gaps((sites, 4))
    s.add_typed_quantity("modes", "m", v, ["mode"], "mesh", code)
    s.add_typed_quantity("temp", "K", rng.random((sites,)), [], "mesh")
    s.add_typed_quantity("temp_std", "K", rng.random((sites,)), [], "mesh")
    s.set_relation("temp_std", "temp", statistic="std")
    s.add_cell_quantity("flux", "W", rng.random((rows, 2)), "wall")
    s.add_cell_quantity("source", "W", rng.random((cells, 2)), "mesh", ["component"])
    s.set_long_name("spectrum", "Δp / q∞")
    return s, row_ids


def same(a, b):
    if isinstance(a, np.ndarray):
        assert a.dtype == b.dtype and a.shape == b.shape
        assert a.tobytes() == b.tobytes()
    elif isinstance(a, (list, tuple)):
        assert len(a) == len(b)
        for x, y in zip(a, b):
            same(x, y)
    else:
        assert a == b


FIELDS = {"spectrum": ("wall", False), "speed": ("wing", False), "flux": ("wall", True),
          "profile": (None, False), "mach": (None, False), "count": (None, False)}
PACKED = {"modes": False, "temp": False, "temp_std": False, "source": True}


def block(s, name, rows, spans=None):
    if name in PACKED:
        read = s.changing_cell_block if PACKED[name] else s.changing_block
        return read(name, "mesh", rows, spans)
    if FIELDS[name][1]:
        return s.cell_block(name, "wall", rows, spans)
    return s.block(name, rows, spans)


def everything(s):
    yield s.rows()
    for name in s.names(exchange.ROW_LABELS):
        yield s.row_label(name)
    for name in s.names(exchange.MESH_LABELS):
        yield tuple(s.mesh_label(name))
    for name in s.names(exchange.AXES):
        yield s.axis(name)
    yield s.support("wall")
    yield tuple(s.cells("wall"))
    yield s.support("probes")
    yield tuple(s.moving_support("wing"))
    yield s.catalog("mesh")
    yield tuple(s.changing_cells("mesh"))
    yield tuple(s.correspondence("on_wall"))
    yield s.constant("area")
    yield shown(s, "spectrum").long_name


@pytest.fixture(params=["3.1", "3.0"])
def pair(request, tmp_path):
    """One file, opened in memory and as read."""
    if request.param == "3.0":
        pytest.skip("holds what only 3.1 can")
    s, row_ids = study(3)
    path = tmp_path / "s.gamut"
    s.create(path)
    return exchange.open_study(path, check="all"), exchange.open_study(path), row_ids


@pytest.mark.parametrize("seed", range(6))
def test_as_read_gives_what_memory_gives(tmp_path, seed):
    s, row_ids = study(seed, rows=1 + seed * 3)
    path = tmp_path / "s.gamut"
    s.create(path)
    whole = exchange.open_study(path, check="all")
    read = exchange.open_study(path)
    assert whole.checked and not read.checked
    rng = np.random.default_rng(seed)
    names = [*FIELDS, *PACKED]
    for _ in range(60):
        name = names[rng.integers(len(names))]
        rows = rng.permutation(row_ids)[: rng.integers(0, len(row_ids) + 1)]
        spans = {}
        for role, dim, n in whole.describe(name)[2]:
            if role == "axis" or (role in ("sites", "cells") and name in FIELDS):
                if rng.random() < 0.5:
                    start = int(rng.integers(0, n + 1))
                    spans[dim] = (start, int(rng.integers(0, n - start + 1)))
        same(tuple(block(whole, name, rows, spans)), tuple(block(read, name, rows, spans)))
    for a, b in zip(everything(whole), everything(read), strict=True):
        same(a, b)
    assert not read.checked
    read.validate()
    assert read.checked
    for name in names:
        same(tuple(block(whole, name, row_ids)), tuple(block(read, name, row_ids)))
    # Written again from the open file, it is the same study.
    read.create(tmp_path / "copy.gamut")
    copy = exchange.open_study(tmp_path / "copy.gamut")
    for a, b in zip(everything(whole), everything(copy), strict=True):
        same(a, b)
    assert copy.text("version_id") == whole.text("version_id")
