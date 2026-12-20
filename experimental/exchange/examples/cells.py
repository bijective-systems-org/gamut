"""Read the pressure at each corner of a triangle and a quadrilateral."""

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
        path = Path(folder) / "panel.nc"
        with lib.new_study() as study:
            study.set_rows(np.array([17], dtype=np.int64))
            # Site IDs label the points. The field uses the same storage order.
            study.add_support("panel", "m", np.array([40, 20, 10, 50, 30], dtype=np.int64),
                              np.array([[0., 1.], [1., 0.], [0., 0.], [2., 0.], [1., 1.]]))
            study.add_quantity("pressure", "Pa", np.array([[94., 92., 91., 95., 93.]]), "panel")
            # The triangle and quad traverse their shared edge in opposite directions.
            study.set_cells("panel", np.array([10, 11], dtype=np.int64),
                            np.array([5, 9], dtype=np.uint8), np.array([0, 3, 7], dtype=np.int64),
                            np.array([20, 50, 30, 10, 20, 30, 40], dtype=np.int64))
            notice = study.create(path)
            if notice:
                print(safe(notice))

        with lib.open_study(path) as study:
            unit, support, pressure = study.quantity("pressure")
            _, sites, _ = study.support(support)
            cells = study.cells(support)
            by_id = dict(zip(sites, pressure[0], strict=True))
            corners = {}
            for i, cell in enumerate(cells.ids):
                nodes = cells.node_ids[cells.offsets[i]:cells.offsets[i + 1]]
                values = [float(by_id[node]) for node in nodes]
                print(f"Cell {cell}, nodes {nodes.tolist()} measured {values} {safe(unit)}")
                corners[int(cell)] = values
            np.testing.assert_equal(corners, {10: [92., 95., 93.], 11: [91., 92., 93., 94.]})


if __name__ == "__main__":
    main()
