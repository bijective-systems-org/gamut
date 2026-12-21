"""Which cell borders the outlet, and what pressure did each case report there?"""

import argparse
from pathlib import Path

import numpy as np

from exchange_ctypes import Library, safe
from quickstart import output_dir


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library")
    parser.add_argument("--out", help="a new directory to keep the study in")
    args = parser.parse_args()
    lib = Library(args.library)

    with output_dir(args.out) as folder:
        path = Path(folder) / "pipe.nc"
        with lib.new_study() as study:
            study.set_rows(np.array([31, 52, 84], dtype=np.int64))
            study.add_row_label("grid", "group", ["coarse", "fine"],
                                np.array([1, 0, 1], dtype=np.int32))
            # Node 2 is at the outlet on the coarse grid and halfway down
            # the pipe on the fine grid. Each line cell names local nodes.
            study.add_changing_support(
                "pipe", "m", instance_ids=np.array([0, 1], dtype=np.int64),
                geometry=np.array([0, 2, 5], dtype=np.int64),
                site_ids=np.array([1, 2, 1, 2, 3], dtype=np.int64),
                points=np.array([[0.], [2.], [0.], [1.], [2.]]),
                selectors=np.array([1, 0, 1], dtype=np.int64), group="grid")
            study.set_changing_cells(
                "pipe", instance_offsets=np.array([0, 1, 3], dtype=np.int64),
                ids=np.array([4, 4, 9], dtype=np.int64), types=np.array([3, 3, 3], dtype=np.uint8),
                offsets=np.array([0, 2, 4, 6], dtype=np.int64),
                node_ids=np.array([1, 2, 1, 2, 2, 3], dtype=np.int64))
            study.add_mesh_label("end", "pipe", "cells", np.array([1, 0, 1], dtype=np.int32),
                                 categories=["upstream", "outlet"])
            # Two readings for the fine grid, one for coarse, then two more for fine.
            study.add_cell_quantity("pressure", "kPa", np.array([108., 103., 101., 114., 106.]),
                                    "pipe")
            notice = study.create(path)
            if notice:
                print(safe(notice))

        with lib.open_study(path) as study:
            rows = np.array([84, 52, 31], dtype=np.int64)
            field = study.changing_cell_block("pressure", "pipe", rows)
            cells = study.changing_cells("pipe")
            _, ids, _, _, _ = study.catalog("pipe")
            _, names, _ = study.row_label(study.support_group("pipe"))
            end = study.mesh_label("end")
            outlet = end.categories.index("outlet")
            np.testing.assert_equal(field.row_offsets, [0, 2, 3, 5])
            np.testing.assert_equal(field.reasons, np.zeros(5, dtype=np.uint8))
            readings = []
            for r, row in enumerate(rows):
                instance = field.instance_ids[r]
                k, = np.flatnonzero(ids == instance)
                first, last = cells.instance_offsets[k:k + 2]
                local, = np.flatnonzero(end.codes[first:last] == outlet)
                cell = cells.ids[first + local]
                value = field.values[field.row_offsets[r] + local]
                readings.append(value)
                print(f"Case {row}, {names[instance]} grid, cell {cell}, {value:g} kPa")
            np.testing.assert_equal(readings, [106., 101., 103.])


if __name__ == "__main__":
    main()
