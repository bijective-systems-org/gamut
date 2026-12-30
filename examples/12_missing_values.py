"""What some runs do not have, and why, in gamut/2: three brackets.

The first is welded and has no bolt. The solver gave no stress in one cell
of the second, and the mesher failed on the third. The MATLAB, Julia, C++
and Rust examples missing are the same program and print the same lines.
"""
import numpy as np

import gamut


def strip(n):
    """Stands for the mesher: n square cells in a row."""
    points = [[10.0 * x, 10.0 * y] for y in (0, 1) for x in range(n + 1)]
    corners = [k + step for k in range(n) for step in (0, 1, n + 2, n + 1)]
    return gamut.Mesh(points, ([9] * n, range(0, 4 * n + 1, 4), corners))


with gamut.create("brackets.gamut", format="gamut/2",
                  inputs={"width": {"units": "mm", "role": "design"}},
                  results={"mass": "kg", "bolt_force": "N", "stress": {"units": "MPa", "at": "cell"}},
                  meshes={"bracket": {"units": "mm", "varies": "mesh"}}) as study:
    study.add_run({"width": 20.0, "mass": 0.11, "bolt_force": "not applicable", "stress": [80.0, 95.0]},
                  mesh=strip(2))
    study.add_run({"width": 30.0, "mass": 0.16, "bolt_force": 410.0, "stress": [61.0, np.nan, 70.0]},
                  mesh=strip(3), reasons={"stress": "failed"})
    study.add_run({"width": 40.0, "mass": 0.21, "bolt_force": "failed"}, mesh="failed")

with gamut.open("brackets.gamut") as study:
    print(study)
    width, force = study.values("width"), study.values("bolt_force")
    no_force, no_mesh = study.reasons("bolt_force"), study.reasons("bracket")     # "" where there is one
    for row in range(study.n_rows):
        bolt = no_force[row] or f"{force[row]:g} N"
        if no_mesh[row]:
            stress = f"no mesh, {no_mesh[row]}"
        else:
            stress = f"highest stress {np.nanmax(study.values('stress', rows=row)):g} MPa"
        print(f"{width[row]:g} mm: bolt force {bolt}; {stress}")

with gamut.create("plates.gamut", format="gamut/2", n_rows=3) as study:
    study.add_quantity("width", "mm", [20.0, 30.0, 40.0], role="design")
    study.add_quantity("hole", "mm", [np.nan, 6.0, 8.0], reasons="not applicable")    # no role
    study.add_quantity("mass", "kg", [0.12, 0.17, 0.23], role="result")

with gamut.open("plates.gamut") as study:
    print("inputs:", *study.names("inputs"))
    print("neither input nor result:", *study.names("other"))
    print("hole:", ", ".join(why or f"{d:g} mm" for d, why in zip(study.values("hole"), study.reasons("hole"))))
