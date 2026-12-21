"""The glue refuses arrays it cannot carry faithfully, before any call: a
masked array would cross as its raw numbers, its mask dropped, and an array
of the right size but another shape, order or dtype would be read as
something else. On a changing support the values are packed [samples,
axes...], never [rows, sites]. What the arrays mean is left to the library,
which refuses values and reason codes that disagree, bad units, unknown row
IDs and inconsistent catalogs.

    python3 glue_test.py LIBRARY

Checks raise SystemExit, so they also run under python -O.
"""

from __future__ import annotations

import sys
import tempfile
from pathlib import Path

import numpy as np

from exchange_ctypes import (AXES, PRESENT, QUANTITIES, SUPPORTS, WITHHELD, ExchangeError,
                             Library, Operation, Study)


def check(ok: bool, what: str) -> None:
    if not ok:
        raise SystemExit(f"glue_test: check failed: {what}")
    print(f"  ok: {what}")


def refusal(action) -> Exception | None:
    """The exception action raises, or None when it succeeds."""
    try:
        action()
    except (TypeError, ValueError, ExchangeError) as e:
        return e
    return None


def scalar_and_node(lib: Library) -> None:
    with lib.new_study() as study:
        study.set_rows(np.array([1, 2], dtype=np.int64))
        masked = np.ma.array([200.0, -950.0], mask=[0, 1])
        e = refusal(lambda: study.add_quantity("gauge_pressure", "Pa", masked))
        check(isinstance(e, TypeError) and "plain numpy.ndarray" in str(e)
              and "MaskedArray" in str(e), "a masked array is refused, naming its type")
        check(study.names(QUANTITIES) == [], "nothing was added")
        study.add_quantity("gauge_pressure", "Pa", np.array([200.0, -950.0]))
        check(study.names(QUANTITIES) == ["gauge_pressure"], "a plain array is accepted")

        study.add_support("probe", "m", np.array([4, 9, 6], dtype=np.int64),
                          np.array([[0.0, 0.0], [1.0, 0.0], [0.0, 1.0]]))
        field = np.array([[1.0, 2.0, 3.0], [4.0, 5.0, 6.0]])
        e = refusal(lambda: study.add_quantity("u", "m", np.ascontiguousarray(field.T),
                                               "probe"))
        check(isinstance(e, ValueError), "a node quantity of the wrong shape is refused")
        study.add_quantity("u", "m", field, "probe")
        units, support, values = study.quantity("u")
        check(units == "m" and support == "probe" and np.array_equal(values, field),
              "a node quantity reads back as [row, site]")
        ids, offsets = np.array([4], dtype=np.int64), np.array([0, 3], dtype=np.int64)
        types = np.array([5], dtype=np.uint8)
        nodes = np.array([6, 4, 9], dtype=np.int64)
        e = refusal(lambda: study.set_cells("probe", ids, types.astype(np.int8), offsets, nodes))
        check(isinstance(e, TypeError), "cell types must be unsigned bytes")
        e = refusal(lambda: study.set_cells("probe", ids, types, offsets, nodes.astype(float)))
        check(isinstance(e, TypeError), "node IDs must arrive as integers")
        study.add_support("other", "m", np.array([7], dtype=np.int64), np.zeros((1, 2)))
        wrong = np.array([6, 4, 7], dtype=np.int64)
        e = refusal(lambda: study.set_cells("probe", ids, types, offsets, wrong))
        check(isinstance(e, ExchangeError) and e.rule == "X14" and study.cells("probe") is None,
              "a reference to a site of another support fails in the core and adds no cells")
        study.set_cells("probe", ids, types, offsets, nodes)
        check(np.array_equal(study.cells("probe").node_ids, nodes), "corner order preserved")


def axes_study(lib: Library) -> Study:
    """Rows 5 and 6, a coordinate axis f in producer order, a label axis c."""
    study = lib.new_study()
    try:
        study.set_rows(np.array([5, 6], dtype=np.int64))
        study.add_label_axis("c", ["x", "y"])
        study.add_coordinate_axis("f", "Hz", np.array([3.0, 1.0, 2.0]))
    except BaseException:
        study.release()
        raise
    return study


def shapes_and_proxies(lib: Library) -> None:
    good = np.arange(12, dtype=np.float64).reshape(2, 3, 2)
    codes = np.zeros((2, 3, 2), dtype=np.uint8)

    class Tagged(np.ndarray):
        pass

    with axes_study(lib) as study:
        check(sorted(study.names(AXES)) == ["c", "f"], "axes enumerated")
        kind, units, coords = study.axis("f")
        check(kind == "coordinates" and units == "Hz"
              and np.array_equal(coords, [3.0, 1.0, 2.0]), "coordinates kept in given order")
        check(study.axis("c") == ("labels", "", ["x", "y"]), "labels kept in given order")

        def add(values, reasons=None, axes=("f", "c")):
            return refusal(lambda: study.add_quantity_on_axes("q", "N", values, axes,
                                                              reasons=reasons))

        cases = [
            ("same size, another shape", add(good.reshape(2, 2, 3).copy()), ValueError),
            ("axes in another order", add(good, axes=("c", "f")), ValueError),
            ("one axis flattened", add(good.reshape(2, 6).copy()), ValueError),
            ("Fortran order", add(np.asfortranarray(good)), ValueError),
            ("a strided view", add(np.empty((2, 3, 4))[:, :, ::2]), ValueError),
            ("swapped byte order", add(good.astype(good.dtype.newbyteorder())), TypeError),
            ("float32 values", add(good.astype(np.float32)), TypeError),
            ("a list", add(good.tolist()), TypeError),
            ("an ndarray subclass", add(good.view(Tagged)), TypeError),
            ("masked values", add(np.ma.array(good, mask=codes != 0), codes), TypeError),
            ("a bool mask as reasons", add(good, codes != 0), TypeError),
            ("int64 reasons", add(good, codes.astype(np.int64)), TypeError),
            ("reasons of another shape", add(good, codes.reshape(2, 2, 3).copy()), ValueError),
            ("fewer reasons than values", add(good, codes[:, :2, :].copy()), ValueError),
            ("axes as one string", add(good, axes="fc"), TypeError),
            ("unordered axes", add(good, axes={"f", "c"}), TypeError),
            ("unordered labels", refusal(lambda: study.add_label_axis("u", {"x", "y"})),
             TypeError),
        ]
        # A one-shot iterator could disappear between encoding and the
        # shape check. A singleton would leave the element count unchanged.
        study.add_label_axis("one", ["x"])
        cases.append(("consumed axis", add(np.zeros(2), axes=iter(["one"])), TypeError))
        for what, e, kind in cases:
            check(type(e) is kind, f"refused by the glue: {what}")
        check(study.names(QUANTITIES) == [], "nothing was added")

        def core(values, reasons, units="N"):
            e = refusal(lambda: study.add_quantity_on_axes("q", units, values, ["f", "c"],
                                                           reasons=reasons))
            return e.rule if isinstance(e, ExchangeError) else repr(e)

        nan_present = good.copy()
        nan_present[1, 0, 1] = np.nan
        withheld = codes.copy()
        withheld[1, 0, 1] = WITHHELD
        unknown = codes.copy()
        unknown[0, 0, 0] = 7
        check(core(nan_present, None) == "X8", "the library refuses NaN without a reason")
        check(core(nan_present, codes) == "X8", "the library refuses NaN with code 0")
        check(core(good, withheld) == "X12", "the library refuses a number with code 3")
        check(core(good, unknown) == "X12", "the library refuses code 7")
        check(core(nan_present, withheld, "m//s") == "X9", "the library refuses bad units")
        check(study.names(QUANTITIES) == [], "nothing was added")

        study.add_quantity_on_axes("q", "N", nan_present, ["f", "c"], reasons=withheld)
        study.add_quantity_on_axes("p", "N", good, ["f", "c"])
        check(study.describe("q") == ("N", None, [("row", "row", 2), ("axis", "f", 3),
                                                  ("axis", "c", 2)]), "shape described")


def blocks(lib: Library) -> None:
    good = np.arange(12, dtype=np.float64).reshape(2, 3, 2)
    good[1, 0, 1] = np.nan
    codes = np.zeros((2, 3, 2), dtype=np.uint8)
    codes[1, 0, 1] = WITHHELD
    with axes_study(lib) as study:
        study.add_quantity_on_axes("q", "N", good, ["f", "c"], reasons=codes)
        values, reasons = study.block("q", np.array([6, 5], dtype=np.int64),
                                      {"c": (1, 1), "f": (0, 1)})
        check(values.shape == (2, 1, 1) and values.dtype == np.float64
              and reasons.dtype == np.uint8 and reasons.shape == (2, 1, 1),
              "a singleton block keeps rank and order")
        check(np.isnan(values[0, 0, 0]) and reasons[0, 0, 0] == WITHHELD
              and values[1, 0, 0] == good[0, 0, 1] and reasons[1, 0, 0] == PRESENT,
              "rows in the requested order, with their reasons")
        values, reasons = study.block("q", np.array([], dtype=np.int64))
        check(values.shape == (0, 3, 2) and reasons.shape == (0, 3, 2),
              "no rows keeps the other extents")

        rows = np.array([5], dtype=np.int64)
        cases = [
            ("an unknown row ID", lambda: study.block("q", np.array([7], dtype=np.int64)),
             ExchangeError),
            ("a repeated row ID", lambda: study.block("q", np.array([5, 5], dtype=np.int64)),
             ExchangeError),
            ("a span past the axis", lambda: study.block("q", rows, {"f": (2, 2)}),
             ExchangeError),
            ("unordered span", lambda: study.block("q", rows, {"f": {0, 1}}), TypeError),
            ("span as bytes", lambda: study.block("q", rows, {"f": bytes([0, 1])}), TypeError),
            ("a span of the rows", lambda: study.block("q", rows, {"row": (0, 1)}),
             ExchangeError),
            ("a span of no dimension", lambda: study.block("q", rows, {"g": (0, 1)}),
             ExchangeError),
            ("row IDs as a list", lambda: study.block("q", [5]), TypeError),
            ("row IDs as float64", lambda: study.block("q", np.array([5.0])), TypeError),
            ("row IDs as int32", lambda: study.block("q", rows.astype(np.int32)), TypeError),
        ]
        for what, action, kind in cases:
            check(type(refusal(action)) is kind, f"block refused: {what}")


def changing(lib: Library) -> None:
    """Rows 10, 11, 12; a fixed support probe; a changing support mesh whose
    instances 7 (2 sites) and 3 (3 sites) the rows select as 7, 3, 7, so 7
    samples with row offsets 0, 2, 5, 7; a coordinate axis f of length 2."""
    ids = np.array([7, 3], dtype=np.int64)
    geometry = np.array([0, 2, 5], dtype=np.int64)
    sites = np.array([1, 2, 1, 2, 3], dtype=np.int64)
    points = np.array([[0.0, 0.0], [1.0, 0.0], [0.0, 0.0], [0.5, 0.0], [1.0, 0.0]])
    selectors = np.array([0, 1, 0], dtype=np.int64)
    u = np.arange(14, dtype=np.float64).reshape(7, 2)
    u[3, 1] = np.nan
    codes = np.zeros((7, 2), dtype=np.uint8)
    codes[3, 1] = WITHHELD

    with lib.new_study() as study:
        study.set_rows(np.array([10, 11, 12], dtype=np.int64))
        study.add_support("probe", "m", np.array([4, 9], dtype=np.int64),
                          np.array([[0.0, 1.0], [1.0, 1.0]]))
        study.add_coordinate_axis("f", "Hz", np.array([1.0, 2.0]))

        def add(i=ids, g=geometry, s=sites, p=points, k=selectors):
            return refusal(lambda: study.add_changing_support("mesh", "m", i, g, s, p, k))

        cases = [
            ("transposed points", add(p=np.ascontiguousarray(points.T)), ValueError),
            ("flattened points", add(p=points.ravel()), ValueError),
            ("float32 points", add(p=points.astype(np.float32)), TypeError),
            ("int32 geometry", add(g=geometry.astype(np.int32)), TypeError),
            ("selectors as a list", add(k=[0, 1, 0]), TypeError),
            ("masked selectors", add(k=np.ma.array(selectors, mask=[0, 1, 0])), TypeError),
            ("strided site IDs", add(s=np.repeat(sites, 2)[::2]), ValueError),
            ("instance IDs as a column", add(i=ids.reshape(2, 1).copy()), ValueError),
        ]
        for what, e, kind in cases:
            check(type(e) is kind, f"changing support refused by the glue: {what}")
        e = add(g=np.array([1, 2, 5], dtype=np.int64))
        check(isinstance(e, ExchangeError) and e.rule == "X13",
              "the library refuses geometry not starting at 0")
        e = add(k=selectors[:2].copy())
        check(isinstance(e, ExchangeError) and e.rule == "X13",
              "the library refuses one selector short")
        check(study.names(SUPPORTS) == ["probe"], "nothing was added")

        study.add_changing_support("mesh", "m", ids, geometry, sites, points, selectors)
        check(sorted(study.names(SUPPORTS)) == ["mesh", "probe"],
              "supports enumerated whatever their kind")
        check(study.support_info("mesh") == ("changing", "m", 2, 5, 7)
              and study.support_info("probe") == ("fixed", "m", 0, 2, 0),
              "kind and counts from support_info")
        units, got_ids, got_geometry, got_sites, got_points = study.catalog("mesh")
        check(units == "m" and np.array_equal(got_ids, ids)
              and np.array_equal(got_geometry, geometry) and np.array_equal(got_sites, sites)
              and np.array_equal(got_points, points) and got_points.shape == (5, 2),
              "the catalog reads back in catalog order")
        check(isinstance(refusal(lambda: study.support("mesh")), ExchangeError)
              and isinstance(refusal(lambda: study.catalog("probe")), ExchangeError),
              "a changing support is never read as a fixed one, nor the reverse")

        def put(values, axes=("f",), reasons=None):
            return refusal(lambda: study.add_quantity_on_axes("u", "K", values, axes,
                                                              support="mesh", reasons=reasons))

        padded = np.full((3, 3, 2), np.nan)
        cases = [
            ("rows x sites, padded", put(padded), ValueError),
            ("samples and axis transposed", put(np.ascontiguousarray(u.T)), ValueError),
            ("samples and axis flattened", put(u.ravel()), ValueError),
            ("an extra unit axis", put(u.reshape(7, 1, 2).copy()), ValueError),
            ("Fortran order", put(np.asfortranarray(u)), ValueError),
            ("masked values", put(np.ma.array(u, mask=codes != 0), reasons=codes), TypeError),
            ("int64 reasons", put(u, reasons=codes.astype(np.int64)), TypeError),
            ("transposed reasons", put(u, reasons=np.ascontiguousarray(codes.T)), ValueError),
            ("rows x sites without axes",
             refusal(lambda: study.add_quantity("t", "K", np.zeros((3, 2)), "mesh")),
             ValueError),
            ("a column of samples",
             refusal(lambda: study.add_quantity("t", "K", np.zeros((7, 1)), "mesh")),
             ValueError),
        ]
        for what, e, kind in cases:
            check(type(e) is kind, f"changing quantity refused by the glue: {what}")
        check(study.names(QUANTITIES) == [], "nothing was added")

        study.add_quantity("t", "K", np.arange(7, dtype=np.float64), "mesh")
        study.add_quantity_on_axes("u", "K", u, ["f"], support="mesh", reasons=codes)
        study.add_quantity("v", "K", np.zeros((3, 2)), "probe")
        check(study.describe("u") == ("K", "mesh", [("samples", "mesh", 7), ("axis", "f", 2)])
              and study.describe("t") == ("K", "mesh", [("samples", "mesh", 7)])
              and study.describe("v") == ("K", "probe", [("row", "row", 3),
                                                          ("sites", "probe", 2)]),
              "packed and fixed shapes described")

        wanted = np.array([11, 10], dtype=np.int64)
        chosen, offsets = study.selection("mesh", wanted)
        check(np.array_equal(chosen, [3, 7]) and np.array_equal(offsets, [0, 3, 5]),
              "selection in the requested order, offsets from 0")
        counts = np.arange(7, dtype=np.int64) + 2**53
        study.add_typed_quantity("cycles", "1", counts, support="mesh")
        packed = study.changing_block("cycles", "mesh", wanted)
        check(packed.values.dtype == np.int64 and np.array_equal(packed.values, counts[[2, 3, 4, 0, 1]])
              and np.array_equal(packed.row_offsets, offsets)
              and np.array_equal(packed.instance_ids, chosen), "exact integer samples with their rows")
        block = study.changing_block("u", "mesh", wanted)
        check(np.array_equal(block.instance_ids, chosen)
              and np.array_equal(block.row_offsets, offsets),
              "one block gives the values and the instances they belong to")
        values, reasons = block.values, block.reasons
        check(values.shape == (5, 2) and reasons.shape == (5, 2)
              and np.array_equal(values, np.concatenate([u[2:5], u[0:2]]), equal_nan=True)
              and np.array_equal(reasons, np.concatenate([codes[2:5], codes[0:2]])),
              "a block packs the selected rows' samples in request order")
        block = study.changing_block("u", "mesh", wanted, {"f": (1, 1)})
        check(block.values.shape == (5, 1) and np.array_equal(block.row_offsets, offsets),
              "a span of a fixed axis keeps the samples")
        none = np.array([], dtype=np.int64)
        block = study.changing_block("u", "mesh", none)
        check(block.instance_ids.size == 0 and np.array_equal(block.row_offsets, [0])
              and block.values.shape == (0, 2),
              "no rows: no samples, the axis kept")

        rows = np.array([10], dtype=np.int64)
        cases = [
            ("row IDs as a list", lambda: study.selection("mesh", [10]), TypeError),
            ("row IDs as int32", lambda: study.selection("mesh", rows.astype(np.int32)),
             TypeError),
            ("a repeated row ID",
             lambda: study.selection("mesh", np.array([10, 10], dtype=np.int64)),
             ExchangeError),
            ("a fixed support", lambda: study.selection("probe", rows), ExchangeError),
            ("a dense read of a changing field", lambda: study.block("u", rows), ExchangeError),
            ("the wrong support", lambda: study.changing_block("u", "probe", rows),
             ExchangeError),
            ("a fixed field", lambda: study.changing_block("v", "probe", rows), ExchangeError),
            ("a span of the samples",
             lambda: study.changing_block("u", "mesh", rows, {"mesh": (0, 1)}),
             ExchangeError),
        ]
        for what, action, kind in cases:
            check(type(refusal(action)) is kind, f"selection refused: {what}")


def positions(lib: Library) -> None:
    with lib.new_study() as study:
        study.set_rows(np.array([4, 8], dtype=np.int64))
        study.add_index_axis("slot", 1)
        study.add_index_axis("position", 257)
        study.add_index_axis("empty", 0)
        for name, size in (("slot", 1), ("position", 257), ("empty", 0)):
            kind, units, values = study.axis(name)
            check(kind == "index" and units == "" and np.array_equal(values, np.arange(size)),
                  "an index has positions only")
        data = np.array([[2**53], [2**53 + 1]], dtype=np.int64)
        study.add_typed_quantity("count", "1", data, axes=("slot",))
        study.declare_input("count", "design", (-0.0, 2.0**54))
        for role, bounds in [("time", None), ("", None), ("design", (3.0, 1.0)),
                             ("condition", (0.0, np.nan)), (None, (0.0, 1.0))]:
            failed = refusal(lambda: study.declare_input("count", role, bounds))
            check(isinstance(failed, ExchangeError), "invalid input declaration")
            check(study.input("count") == ("design", (-0.0, 2.0**54)),
                  "refused declaration leaves the input intact")
        study.declare_input("count", None)
        check(study.input("count") is None, "explicitly cleared role and bounds")
        values, _ = study.block("count", np.array([8, 4], dtype=np.int64))
        check(values.dtype == np.int64 and np.array_equal(values, data[::-1]),
              "a length-one array keeps its independent axis")


def moving(lib: Library) -> None:
    # The number of instances differs from the number of sites. A reshaped
    # array can still contain the right total number of coordinates.
    with lib.new_study() as study:
        study.set_rows(np.array([9, 11], dtype=np.int64))
        study.add_row_label("member", "group", ["A", "B", "C"], np.array([2, 2], dtype=np.int32))
        ids = np.array([2, 0], dtype=np.int64)
        sites = np.array([3, 7, 8], dtype=np.int64)
        xyz = np.arange(12, dtype=np.float64).reshape(2, 3, 2)
        rows = np.array([0, 0], dtype=np.int64)

        def add(catalog=ids, points=xyz, selectors=rows, group="member"):
            return refusal(lambda: study.add_moving_support(
                "grid", "m", catalog, sites, points, selectors, group))

        check(isinstance(add(points=xyz.reshape(3, 2, 2)), ValueError), "point axes matter")
        check(isinstance(add(points=np.ma.array(xyz)), TypeError), "a mask cannot be dropped")
        for e, rule in ((add(selectors=np.array([0, 1], dtype=np.int64)), "X13"),
                        (add(selectors=np.array([-1, 0], dtype=np.int64)), "X13"),
                        (add(catalog=np.array([2, 3], dtype=np.int64)), "X13"),
                        (add(catalog=np.array([2, 2], dtype=np.int64)), "X7"),
                        (add(group="absent"), "X3")):
            check(isinstance(e, ExchangeError) and e.rule == rule, f"catalog refused by {rule}")
        check(study.names(SUPPORTS) == [] and add() is None, "no failed edit added a support")
        check(study.support_info("grid") == ("moving", "m", 2, 3, 0), "dense moving support")
        for reader in (study.support, study.catalog):
            check(isinstance(refusal(lambda: reader("grid")), ExchangeError),
                  "the wrong geometry reader fails")
        data = study.moving_support("grid")
        check(data.group == "member" and np.array_equal(data.points, xyz)
              and np.array_equal(data.instance_ids[data.selectors], [2, 2]),
              "an unused instance and an unused category both survive")


def moving_revision(lib: Library) -> None:
    # Two positions, then one shared and one new instance in a second
    # catalog. The batch reverses both site order and cell order.
    def fill(study, batch, change=False, group="member"):
        def ids(values):
            return np.array(values, dtype=np.int64)

        study.set_rows(ids([9, 7] if batch else [1, 4]))
        study.add_row_label("member", "group", ["A", "B", "C"], ids([2, 1] if batch else [0, 1]))
        if not batch:
            study.set_text("file_id", "beams")
            study.set_revision(1)
        points = np.array([[[6.], [5.], [4.]], [[3.], [2.], [float(change)]]] if batch else
                          [[[-0.], [2.], [3.]], [[0.], [1.], [2.]]])
        study.add_moving_support("line", "m", ids([2, 1] if batch else [1, 0]),
                                 ids([7, 5, 4] if batch else [4, 5, 7]), points,
                                 ids([0, 1] if batch else [1, 0]), group)
        study.set_cells("line", ids([20, 10] if batch else [10, 20]), np.array([3, 3], np.uint8),
                        ids([0, 2, 4]), ids([5, 7, 4, 5] if batch else [4, 5, 5, 7]))
        study.add_mesh_label("section", "line", "cells", ids([3, 1] if batch else [1, 3]))
        study.add_cell_quantity("load", "N", ids([[4, 3], [6, 5]] if batch else [[1, 2], [2, 3]]),
                                "line")
        study.add_label_axis("side", ["upper", "lower"])
        values = np.arange(12, dtype=np.float32).reshape(2, 3, 2)
        codes = np.zeros_like(values, dtype=np.uint8)
        values[0, 2, 1], codes[0, 2, 1] = np.nan, WITHHELD
        study.add_typed_quantity("p", "Pa", values, ("side",), "line", codes)

    with tempfile.TemporaryDirectory() as folder, lib.new_study() as base:
        fill(base, False)
        path = Path(folder) / "next.nc"
        for change, group in ((True, "member"), (False, None)):
            with lib.new_study() as batch:
                fill(batch, True, change, group)
                e = refusal(lambda: base.create_revision(batch, 2, path))
                check(isinstance(e, ExchangeError) and e.rule == "R3" and not path.exists(),
                      "a different position or group link cannot revise the base")
        with lib.new_study() as batch:
            fill(batch, True)
            check(base.create_revision(batch, 2, path)[0] == 2, "two rows appended")
        with lib.open_study(path) as back:
            grid = back.moving_support("line")
            np.testing.assert_equal(grid.instance_ids, [1, 0, 2])
            np.testing.assert_equal(grid.selectors, [1, 0, 2, 0])
            np.testing.assert_equal(grid.points[:, :, 0], [[0., 2., 3.], [0., 1., 2.], [4., 5., 6.]])
            check(np.signbit(grid.points[0, 0, 0]), "the shared position retains the base sign")
            rows = np.array([7, 9, 1], dtype=np.int64)
            loads, _ = back.cell_block("load", "line", rows)
            np.testing.assert_equal(loads, [[5, 6], [3, 4], [1, 2]])
            values, reasons = back.block("p", rows, {"line": (0, 1)})
            np.testing.assert_equal(values[:, 0], [[10., 11.], [4., np.nan], [0., 1.]])
            np.testing.assert_equal(reasons[:, 0], [[0, 0], [0, WITHHELD], [0, 0]])


def contract(lib: Library) -> None:
    """A layout without rows and one operation. Its numbers cross as typed
    arrays, every byte value data; the binding is the library's to judge."""
    data = np.array([0, 128, 255], dtype=np.uint8)
    with tempfile.TemporaryDirectory() as folder, lib.new_study() as layout:
        layout.add_quantity("speed", "m/s", np.empty(0))
        layout.declare_input("speed", "condition", (1.0, 50.0))
        layout.add_quantity("flux", "W m-2", np.empty(0))
        path = Path(folder) / "model.nc"

        def publish(numbers=None, inputs=("speed",), results=None):
            op = Operation("cooling", "example.duct/1", inputs,
                           {"flux": "flux"} if results is None else results,
                           {"calibration": data} if numbers is None else numbers)
            return refusal(lambda: layout.create_contract("duct-model", 1, [op], path))

        swapped = np.arange(2.0).astype(np.dtype(np.float64).newbyteorder())
        cases = [
            ("float32 numbers", publish({"c": data.astype(np.float32)}), TypeError),
            ("swapped byte order", publish({"c": swapped}), TypeError),
            ("a list of numbers", publish({"c": [0, 128, 255]}), TypeError),
            ("Fortran order", publish({"c": np.asfortranarray(np.eye(2))}), ValueError),
            ("inputs as one string", publish(inputs="speed"), TypeError),
            ("unordered inputs", publish(inputs={"speed"}), TypeError),
            ("results as pairs", publish(results=[("flux", "flux")]), TypeError),
        ]
        for what, e, kind in cases:
            check(type(e) is kind, f"contract refused by the glue: {what}")
        e = publish(results={"speed": "flux"})
        check(isinstance(e, ExchangeError) and not path.exists(),
              "the library refuses an input supplied as a result, publishing nothing")
        check(publish() is None and path.exists(), "bytes 0, 128 and 255 published as data")
        check(layout.attribution() is None, "a study that is not a prediction claims nothing")


def main() -> None:
    if len(sys.argv) != 2:
        raise SystemExit("usage: python3 glue_test.py LIBRARY")
    lib = Library(sys.argv[1])
    scalar_and_node(lib)
    shapes_and_proxies(lib)
    blocks(lib)
    changing(lib)
    moving(lib)
    moving_revision(lib)
    positions(lib)
    contract(lib)
    print("all checks passed")


if __name__ == "__main__":
    main()
