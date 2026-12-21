"""Find the inlet edges of a boundary before the first run."""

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
        path = Path(folder) / "boundary.nc"
        with lib.new_study() as study:
            study.set_rows(np.empty(0, dtype=np.int64))
            study.add_support("boundary", "m", np.array([11, 21, 31, 41], dtype=np.int64),
                              np.array([[0., 0.], [2., 0.], [2., 1.], [0., 1.]]))
            # Four line cells around a rectangle, starting at the bottom edge.
            study.set_cells("boundary", np.array([18, 12, 23, 70], dtype=np.int64),
                            np.full(4, 3, dtype=np.uint8), np.arange(0, 9, 2, dtype=np.int64),
                            np.array([11, 21, 21, 31, 31, 41, 41, 11], dtype=np.int64))
            study.add_mesh_label("patch", "boundary", "cells",
                                 np.array([0, 1, 0, 2], dtype=np.int32), ["wall", "outlet", "inlet"])
            study.add_mesh_label("vertex", "boundary", "sites",
                                 np.array([301, 405, 403, 302], dtype=np.int64))
            notice = study.create(path)
            if notice:
                print(safe(notice))

        with lib.open_study(path) as study:
            patch = study.mesh_label("patch")
            vertex = study.mesh_label("vertex")
            np.testing.assert_equal(patch.dimension, "cells")
            np.testing.assert_equal(vertex.dimension, "sites")
            np.testing.assert_equal(vertex.support, patch.support)
            np.testing.assert_equal(vertex.categories, None)
            cells = study.cells(patch.support)
            _, sites, _ = study.support(vertex.support)
            vertices = dict(zip(sites, vertex.codes, strict=True))
            inlet = patch.categories.index("inlet")
            edges = {}
            for i in np.flatnonzero(patch.codes == inlet):
                corners = cells.node_ids[cells.offsets[i]:cells.offsets[i + 1]]
                edges[int(cells.ids[i])] = [int(vertices[node]) for node in corners]
            print(f"{study.row_count()} runs recorded")
            for edge, ends in edges.items():
                print(f"Inlet edge {edge} joins vertices {ends[0]} and {ends[1]}")
            np.testing.assert_equal(study.row_count(), 0)
            np.testing.assert_equal(edges, {70: [302, 301]})


if __name__ == "__main__":
    main()
