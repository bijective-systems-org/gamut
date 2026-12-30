"""Select runs by condition and nodes by zone.

This example writes pressure relative to the free stream in Pa and speed
in m s⁻¹. It converts the selected values to kPa and km/h for display.
"""
import numpy as np

import gamut
from _cylinder import pressure, ring

points, cells, t, r = ring()
cylinder = gamut.Mesh(points, cells, point_data={"surface": np.where(r == r.min(), "wall", "field")})
with gamut.create("parts.gamut", format="gamut/1", source="example parts",
                  inputs={"gamma": {"units": "m2 s-1", "role": "condition"},
                          "speed": {"units": "m s-1", "role": "condition"}},
                  labels={"status": {"role": "status", "categories": ["converged", "failed"]}},
                  results={"p": {"units": "Pa", "at": "node"}},
                  mesh_labels={"surface": {"at": "node", "categories": ["field", "wall"]}},
                  meshes={"mesh": "m"}) as study:
    for speed in (10.0, 20.0, 40.0):
        for gamma in (0.0, 2.0, 4.0):
            q = 0.5 * 1.225 * speed**2                      # dynamic pressure, air at sea level
            cp = pressure(t, r, gamma=gamma / speed)        # the helper has free stream speed 1
            study.add_run({"gamma": gamma, "speed": speed, "status": "converged",
                           "p": q * cp}, mesh=cylinder)     # relative to the free stream

with gamut.open("parts.gamut") as study:
    speed, gamma = study.values("speed"), study.values("gamma")
    rows = (speed >= 20) & (gamma > 1) & (study.values("status") == "converged")
    print("chosen:", rows.sum(), "runs")
    on_wall = study.values("surface") == "wall"
    p_wall = study.values("p", rows=rows, nodes=on_wall) / 1000         # stored in Pa, shown in kPa
    print(f"wall pressure: {p_wall.shape[0]} runs x {p_wall.shape[1]} nodes, lowest {p_wall.min():.3f} kPa")
    print("speeds in km/h:", " ".join(f"{v:.1f}" for v in speed[rows] * 3.6))      # stored in m s-1

    same = study.select("speed >= 20 and gamma > 1 and status == converged")
    print("chosen by a condition:", same)
