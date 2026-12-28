"""Fields on one mesh shared by every run: eight runs written, a ninth
added, then read.

Flow past a cylinder with circulation (potential flow): every run uses the
same mesh, so node k is the same point in every run, and a field reads as
one block of runs x nodes. A region, or one node across every run, reads
without touching the rest. The MATLAB, Julia, C++ and Rust examples of this
name are the same program and print the same lines. plot_one_run.py plots a
run of the file it writes.
"""
import numpy as np

import gamut

# A ring of quadrilaterals around a unit cylinder: 48 points round, 12 out.
n_theta, n_r = 48, 12
theta = np.linspace(0, 2 * np.pi, n_theta, endpoint=False)
radius = np.geomspace(1.0, 6.0, n_r)
t, r = (a.ravel() for a in np.meshgrid(theta, radius))     # around each ring first
points = np.column_stack([r * np.cos(t), r * np.sin(t)])
quads = [[j * n_theta + i, j * n_theta + (i + 1) % n_theta,
          (j + 1) * n_theta + (i + 1) % n_theta, (j + 1) * n_theta + i]
         for j in range(n_r - 1) for i in range(n_theta)]
cells = (np.full(len(quads), 9),                            # VTK type 9, a quadrilateral
         np.arange(0, 4 * len(quads) + 1, 4),               # where each cell starts
         np.array(quads).ravel())                           # the points of the cells
surface = np.where(np.arange(len(t)) < n_theta, "wall", "field")     # the first ring is the wall


def solve(gamma):
    """Stands for the solver: cp at every node for one value of circulation."""
    u_theta = -np.sin(t) * (1 + 1 / r**2) + gamma / (2 * np.pi * r)
    u_r = np.cos(t) * (1 - 1 / r**2)
    return 1 - (u_r**2 + u_theta**2)                         # free stream speed 1


ring = gamut.Mesh(points, cells, point_data={"surface": surface})
with gamut.create("cylinder.gamut", source="example sweep",
                  inputs={"gamma": {"units": "m2 s-1", "role": "design"}},
                  results={"cp": {"units": "1", "at": "node"}},
                  mesh_labels={"surface": {"at": "node", "categories": ["field", "wall"]}},
                  meshes={"mesh": "m"}) as study:
    for gamma in np.linspace(0.0, 3.5, 8):
        study.add_run({"gamma": gamma, "cp": solve(gamma)}, mesh=ring)

with gamut.open("cylinder.gamut", mode="a") as study:
    study.add_run({"gamma": 4.0, "cp": solve(4.0)})        # the mesh is there

with gamut.open("cylinder.gamut") as study:
    print(f"{study.type} mesh, {study.n_rows} runs, {study.describe('mesh').n_points} nodes")
    on_wall = study.values("surface") == "wall"                # true or false for each node
    lowest = study.values("cp", nodes=on_wall).min(axis=1)     # runs x wall nodes; each run's lowest
    print("lowest cp on the wall, by run:", " ".join(f"{v:.2f}" for v in lowest))
    top = study.values("cp", nodes=12)                         # node 12, the top, in every run
    print("cp at the top of the cylinder, run by run:", " ".join(f"{v:.2f}" for v in top))
