"""Read independent measurements at the corners and on the faces of a shell."""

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
    rows = np.array([17], dtype=np.int64)

    with output_dir(args.out) as folder:
        path = Path(folder) / "shell.nc"
        with lib.new_study() as study:
            study.set_rows(rows)
            study.add_support("shell", "m", np.array([40, 20, 10, 30], dtype=np.int64),
                              np.array([[0., 0., 0.], [1., 0., 0.], [0., 1., 0.], [0., 0., 1.]]))
            # Four triangles. Each triple lists the site IDs of one face.
            corners = np.array([[20, 10, 30], [40, 30, 10], [40, 20, 30], [40, 10, 20]],
                               dtype=np.int64)
            study.set_cells("shell", np.array([10, 40, 30, 20], dtype=np.int64),
                            np.full(4, 5, dtype=np.uint8), np.arange(0, 13, 3, dtype=np.int64),
                            corners.ravel())
            study.add_quantity("pressure", "Pa", np.array([[31., 9., 42., 18.]]), "shell")
            study.add_cell_quantity("heat_flux", "W/m2",
                                    np.array([[21., 17., 13., 5.]], dtype=np.float32), "shell")
            notice = study.create(path)
            if notice:
                print(safe(notice))

        with lib.open_study(path) as study:
            for name in ("pressure", "heat_flux"):
                units, support, dims = study.describe(name)
                # Both arrays have shape (1, 4). The dimension role selects the ID list.
                if dims[1][0] == "cells":
                    ids = study.cells(support).ids
                    values, reasons = study.cell_block(name, support, rows)
                else:
                    _, ids, _ = study.support(support)
                    values, reasons = study.block(name, rows)
                np.testing.assert_equal(reasons, 0)
                by_id = dict(zip(ids, values[0], strict=True))
                print(f"{name} on {dims[1][0]}, ID 10 measured {by_id[10]} {safe(units)}")
                np.testing.assert_equal(by_id[10], {"pressure": 42., "heat_flux": 21.}[name])


if __name__ == "__main__":
    main()
