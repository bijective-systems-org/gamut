"""The glue refuses arrays it cannot carry faithfully: a masked array would
cross as its raw numbers, its mask dropped, so it is refused before any
call, and a plain array of the same numbers is accepted.

    python3 glue_test.py LIBRARY

Checks raise SystemExit, so they also run under python -O.
"""

from __future__ import annotations

import sys

import numpy as np

from exchange_ctypes import QUANTITIES, Library


def check(ok: bool, what: str) -> None:
    if not ok:
        raise SystemExit(f"glue_test: check failed: {what}")
    print(f"  ok: {what}")


def main() -> None:
    if len(sys.argv) != 2:
        raise SystemExit("usage: python3 glue_test.py LIBRARY")
    lib = Library(sys.argv[1])
    with lib.new_study() as study:
        study.set_rows(np.array([1, 2], dtype=np.int64))
        masked = np.ma.array([200.0, -950.0], mask=[0, 1])
        try:
            study.add_quantity("gauge_pressure", "Pa", masked)
        except TypeError as e:
            refused = "plain numpy.ndarray" in str(e) and "MaskedArray" in str(e)
        else:
            refused = False
        check(refused, "a masked array is refused, naming its type")
        check(study.names(QUANTITIES) == [], "nothing was added")
        study.add_quantity("gauge_pressure", "Pa", np.array([200.0, -950.0]))
        check(study.names(QUANTITIES) == ["gauge_pressure"], "a plain array is accepted")
    print("all checks passed")


if __name__ == "__main__":
    main()
