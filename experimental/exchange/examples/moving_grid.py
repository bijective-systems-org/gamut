"""Which cases share the same grid, and what did each measure at the tip?"""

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
        path = Path(folder) / "beam.nc"
        with lib.new_study() as study:
            study.set_rows(np.array([31, 52, 84], dtype=np.int64))
            study.add_row_label("shape", "group", ["straight", "bent"],
                                np.array([1, 0, 1], dtype=np.int32))

            # The bent beam comes first in the catalog. Both shapes use
            # site 20 at the tip and the same two line cells.
            study.add_moving_support(
                "beam", "m", instance_ids=np.array([1, 0], dtype=np.int64),
                site_ids=np.array([10, 15, 20], dtype=np.int64),
                points=np.array([[[0., 0.], [1., .1], [2., .3]],
                                 [[0., 0.], [1., 0.], [2., 0.]]]),
                selectors=np.array([0, 1, 0], dtype=np.int64), group="shape")
            study.set_cells("beam", np.array([5, 7], dtype=np.int64),
                            np.array([3, 3], dtype=np.uint8),
                            np.array([0, 2, 4], dtype=np.int64),
                            np.array([10, 15, 15, 20], dtype=np.int64))
            study.add_quantity("temperature", "K", np.array([[300., 306., 312.],
                                                             [302., 305., 308.],
                                                             [303., 309., 315.]]), "beam")
            notice = study.create(path)
            if notice:
                print(safe(notice))

        with lib.open_study(path) as study:
            grid = study.moving_support("beam")
            _, shapes, codes = study.row_label(grid.group)
            units, support, values = study.quantity("temperature")
            tip, = np.flatnonzero(grid.site_ids == 20)
            np.testing.assert_equal(support, "beam")
            np.testing.assert_equal(grid.instance_ids[grid.selectors], codes)
            np.testing.assert_equal(grid.points[grid.selectors, tip, 1], [.3, 0., .3])
            np.testing.assert_equal(values[:, tip], [312., 308., 315.])
            for r, row in enumerate(study.rows()):
                k = grid.selectors[r]
                y = grid.points[k, tip, 1]
                print(f"Case {row}, {shapes[codes[r]]} beam, tip at y = {y:.1f} {grid.units}, "
                      f"{values[r, tip]:g} {units}")


if __name__ == "__main__":
    main()
