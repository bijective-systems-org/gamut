"""Select runs by condition and nodes by zone.

This example writes pressure relative to the free stream in Pa and speed
in m s⁻¹. It converts the selected values to kPa and km/h for display.
"""
import numpy as np

import gamut
from _cylinder import pressure, ring

points, cells, t, r = ring()
surface = (r == r.min()).astype(int)                     # 1 on the wall
with gamut.create("parts.gamut", writer="example parts", mesh="shared", per="fixed",
                   coordinates={"units": "m", "axes": 2},
                   parameters={"gamma": {"units": "m2 s-1", "role": "condition"},
                               "speed": {"units": "m s-1", "role": "condition"}},
                   labels={"status": {"role": "status", "categories": ["converged", "failed"]}},
                   mesh_labels={"surface": {"at": "node", "categories": ["field", "wall"]}},
                   fields={"p": {"units": "Pa", "at": "node"}}) as study:
    study.set_mesh(points, cells, labels={"surface": surface})
    for speed in (10.0, 20.0, 40.0):
        for gamma in (0.0, 2.0, 4.0):
            q = 0.5 * 1.225 * speed**2                      # dynamic pressure, air at sea level
            cp = pressure(t, r, gamma=gamma / speed)        # the helper has free stream speed 1
            study.add_run({"gamma": gamma, "speed": speed, "status": "converged"},
                          fields={"p": q * cp})             # relative to the free stream

with gamut.open("parts.gamut") as study:
    rows = study.select("speed >= 20 and gamma > 1 and status == converged")
    print("chosen:", len(rows), "runs")
    wall = study.categories("surface").index("wall")
    on_wall = np.flatnonzero(study.get_mesh_label("surface") == wall)
    p_wall = study.get_field("p", rows=rows, nodes=on_wall) / 1000      # stored in Pa, shown in kPa
    print(f"wall pressure: {p_wall.shape[0]} runs x {p_wall.shape[1]} nodes, lowest {p_wall.min():.3f} kPa")
    speeds = study.get_parameter("speed", rows=rows) * 3.6               # stored in m s-1, shown in km/h
    print("speeds in km/h:", " ".join(f"{v:.1f}" for v in speeds))
