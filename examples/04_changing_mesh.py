"""Runs on different meshes: a refinement study.

The same flow on three meshes of increasing resolution, with the pressure
stored per cell as a finite-volume solver reports it. Each run keeps its
own mesh; reads take one run at a time. The lowest cell value approaches
the exact -3 as the cells next to the wall shrink. The MATLAB, Julia, C++
and Rust examples refinement are the same program and print the same lines.
"""
import numpy as np

import gamut
from _cylinder import pressure, ring

with gamut.create("refinement.gamut", source="example refinement",
                  inputs={"cells_round": {"units": "1", "role": "condition"}},
                  results={"cp_min": "1", "cp": {"units": "1", "at": "cell"}},
                  meshes={"mesh": {"units": "m", "varies": "mesh"}}) as study:
    for n in (24, 48, 96):
        points, cells, _, _ = ring(n_theta=n, n_r=n // 4)
        centers = points[cells[2].reshape(-1, 4)].mean(axis=1)        # four nodes per quad
        cp = pressure(np.arctan2(centers[:, 1], centers[:, 0]), np.hypot(*centers.T))
        study.add_run({"cells_round": n, "cp_min": cp.min(), "cp": cp}, mesh=gamut.Mesh(points, cells))

with gamut.open("refinement.gamut") as study:
    rounds = study.values("cells_round")
    for row in range(study.n_rows):
        mesh = study.mesh(row=row)
        print(f"{rounds[row]:g} cells round: {mesh.n_points} nodes, {mesh.n_cells} cells, "
              f"lowest cell cp {mesh.cell_data['cp'].min():.3f}")
