"""The glue refuses arrays it cannot carry faithfully, before any call: a
masked array would cross as its raw numbers, its mask dropped, and an array
of the right size but another shape, order or dtype would be read as
something else. What the arrays mean is left to the library, which refuses
values and reason codes that disagree, bad units and unknown row IDs.

    python3 glue_test.py LIBRARY

Checks raise SystemExit, so they also run under python -O.
"""

from __future__ import annotations

import sys

import numpy as np

from exchange_ctypes import (AXES, PRESENT, QUANTITIES, WITHHELD, ExchangeError, Library,
                             Study)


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


def main() -> None:
    if len(sys.argv) != 2:
        raise SystemExit("usage: python3 glue_test.py LIBRARY")
    lib = Library(sys.argv[1])
    scalar_and_node(lib)
    shapes_and_proxies(lib)
    blocks(lib)
    print("all checks passed")


if __name__ == "__main__":
    main()
