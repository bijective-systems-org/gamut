"""Find the last measurement in the held-out run.

    python3 runs.py LIBRARY [--out NEW_DIR]
"""

from __future__ import annotations

import argparse
from pathlib import Path

import numpy as np

from exchange_ctypes import Library, safe
from quickstart import output_dir


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("library")
    parser.add_argument("--out", help="new directory in which to keep the study")
    args = parser.parse_args()
    lib = Library(args.library)
    with output_dir(args.out) as folder:
        path = Path(folder) / "runs.nc"
        with lib.new_study() as study:
            study.set_text("marking", "Example study")
            study.set_rows(np.array([21, 8, 17, 31], dtype=np.int64))
            study.add_row_label("run", "group", ["A", "B"], np.array([0, 1, 0, 1], dtype=np.int64))
            study.add_row_label("fold", "split", ["test", "train"], np.array([1, 0, 1, 0], dtype=np.int32))
            study.set_generalisation_group("run")
            study.add_quantity("elapsed", "s", np.array([0.0, 1.5, 1.0, 0.0]))
            study.declare_input("elapsed", "time")
            study.set_run_group("elapsed", "run")
            study.add_typed_quantity("pressure", "Pa", np.array([101., 94., 98., 106.], dtype=np.float32))
            notice = study.create(path)
            if notice:
                print(safe(notice))

        with lib.open_study(path) as study:
            print(safe(study.text("marking")))
            group = study.run_group("elapsed")
            if group is None or group != study.generalisation_group():
                raise ValueError("This example needs a split by whole run.")
            _, names, runs = study.row_label(group)
            role, partitions, fold = study.row_label("fold")
            if role != "split" or study.input("elapsed") != ("time", None):
                raise ValueError("Expected a split and a time input.")

            # The application checks that a run belongs to just one partition.
            for run in np.unique(runs):
                if np.unique(fold[runs == run]).size != 1:
                    raise ValueError("A run crosses partitions.")
            test = np.flatnonzero(fold == partitions.index("test"))
            if np.unique(runs[test]).size != 1:
                raise ValueError("Expected exactly one test run.")
            time_units, _, times = study.quantity("elapsed")
            last = test[np.argmax(times[test])]
            row = study.rows()[last:last + 1]
            units, _, _ = study.describe("pressure")
            values, reasons = study.block("pressure", row)
            if values.dtype != np.float32 or reasons[0] or int(row[0]) != 8 or values[0] != 94:
                raise ValueError("Unexpected test observation.")
            print(f"Run {safe(names[runs[last]])}, row {int(row[0])}, {times[last]:g} {safe(time_units)}")
            print(f"Pressure {values[0]:g} {safe(units)} ({values.dtype})")


if __name__ == "__main__":
    main()
