"""Which runs have a 95th percentile above the force limit?

    python3 limits.py LIBRARY [--out NEW_DIR]
"""

import argparse
from pathlib import Path

import numpy as np

from exchange_ctypes import QUANTITIES, Library, safe
from quickstart import output_dir


def write(lib, path):
    with lib.new_study() as study:
        study.set_rows(np.array([17, 8, 31], dtype=np.int64))
        study.add_constant("limit", "N", np.array(120.))
        study.add_quantity("force", "N", np.array([110., 115., 101.]))
        # The two channels came from separate instruments. Only one
        # describes force, even though both are measured in newtons.
        study.add_quantity("load_cell", "N", np.array([105., 113., 99.]))
        study.add_quantity("force_p95", "N", np.array([128., 118., 108.]))
        study.set_relation("force_p95", "load_cell", statistic="quantile", q=0.95)
        study.add_quantity("channel_7", "N", np.array([120., 124., 112.]))
        study.set_relation("channel_7", "force", statistic="quantile", q=0.95,
                           method="sample percentile")
        notice = study.create(path)
        if notice:
            print(safe(notice))


def check_limit(study):
    matches = []
    for name in study.names(QUANTITIES):
        r = study.relation(name)
        if r and r["of"] == "force" and r.get("statistic") == "quantile" and r.get("q") == 0.95:
            matches.append(name)
    if len(matches) != 1:
        raise ValueError(f"Expected one 95th percentile for force, found {len(matches)}.")

    name = matches[0]
    units, _, dimensions = study.describe(name)
    if dimensions != [("row", "row", study.row_count())] or units != study.describe("limit")[0]:
        raise ValueError("This comparison needs one value per row in the units of the limit.")
    limit = study.constant("limit")[()]
    rows = study.rows()
    values, reasons = study.block(name, rows)
    if reasons.any():
        raise ValueError("The percentile is missing for at least one row.")
    above = values > limit
    for row, value in zip(rows[above], values[above]):
        print(f"Row {row}, {safe(name)} = {value:g} {safe(units)} exceeds {limit:g} {safe(units)}")
    return rows[above]


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("library")
    parser.add_argument("--out", help="new directory in which to keep the file")
    args = parser.parse_args()
    lib = Library(args.library)
    with output_dir(args.out) as folder:
        path = Path(folder) / "limits.nc"
        write(lib, path)
        with lib.open_study(path) as study:
            if check_limit(study).tolist() != [8]:
                raise ValueError("Expected only row 8 to exceed the limit.")


if __name__ == "__main__":
    main()
