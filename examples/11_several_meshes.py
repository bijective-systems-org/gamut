"""Several meshes in every run, in gamut/2: a wind tunnel study.

Each run has pressures in the cells of a wing, temperatures at two probes
and a spectrum over frequency. Runs, probes and cells have the numbers that
the test gave them. The last part stores forces with the direction of each
axis. The MATLAB, Julia, C++ and Rust examples forces are the same as that
part and print the same lines.
"""
import numpy as np

import gamut

wing = gamut.Mesh([[0.0, 0.0], [1.0, 0.0], [0.0, 1.0]],
                  ([5], [0, 3], [0, 1, 2]), cell_ids=[90])           # one triangle
probes = gamut.Mesh([[0.2, 0.3], [0.3, 0.6]], point_ids=[9, 4])      # points alone

with gamut.create("tunnel.gamut", format="gamut/2",
                  inputs={"angle": {"units": "degree", "role": "condition"}},
                  results={"cl": "1",
                           "pressure": {"units": "Pa", "mesh": "wing", "at": "cell"},
                           "temperature": {"units": "K", "mesh": "probes", "at": "node"},
                           "spectrum": {"units": "Pa", "axes": ["frequency"]}},
                  axes={"frequency": ([10.0, 20.0], "Hz")},
                  meshes={"wing": "m", "probes": "m"},
                  portion_marking="Example data for the design team") as study:
    study.add_run({"angle": 1.0, "cl": 0.44, "pressure": [1200.0],
                   "temperature": [280.0, 281.0], "spectrum": [4.0, 5.0]},
                  meshes={"wing": wing, "probes": probes}, row_id=7)
    study.add_run({"angle": 2.0, "cl": "failed", "pressure": [1300.0],
                   "temperature": [282.0, 283.0], "spectrum": [6.0, 7.0]}, row_id=12)

with gamut.open("tunnel.gamut") as study:
    print(study)
    print("lift:", study.values("cl"), study.reasons("cl"))
    probes = study.mesh("probes", row_id=12)
    for number, point, kelvin in zip(probes.point_ids, probes.points, probes.point_data["temperature"]):
        print(f"probe {number} at {point} {probes.units}: {kelvin:g} K")
    at_20 = study.values("frequency") == 20.0
    print("spectrum at 20 Hz, run by run:", study.values("spectrum")[:, at_20].ravel(), "Pa")

with gamut.create("described.gamut", format="gamut/2",
                  inputs={"angle": {"units": "degree", "role": "condition", "lower": -5.0, "upper": 15.0,
                                    "description": "Angle of attack, positive nose up"}},
                  results={"ld": {"units": "1", "long_name": "L/D"},
                           "pressure": {"units": "Pa", "at": "cell",
                                        "description": "Gauge pressure, mean over the cell"}},
                  meshes={"wing": {"units": "m", "description": "Body axes: x aft, y up, origin at the nose"}}) as study:
    study.add_run({"angle": 1.0, "ld": 12.0, "pressure": [1200.0]}, mesh=wing)

with gamut.open("described.gamut") as study:
    print(study.describe("pressure").description)
    print(study.describe("ld").long_name, "for angles", study.describe("angle").bounds)

with gamut.create("forces.gamut", format="gamut/2",
                  inputs={"alpha": {"units": "degree", "role": "condition",
                                    "description": "Angle of attack, positive nose up"}},
                  axes={"body": ["x aft", "y starboard", "z up"],
                        "wind": ["x downstream", "y starboard", "z along lift"]},
                  results={"force": {"units": "N", "axes": ["body"]},
                           "wind_axes": {"units": "1", "axes": ["wind", "body"],
                                         "description": "Each wind axis in body axes; "
                                                        "wind_axes times force is in wind axes"}}) as study:
    for alpha, force in ((0.0, [12.0, 0.0, 300.0]), (8.0, [-30.0, 0.0, 820.0])):
        c, s = np.cos(np.radians(alpha)), np.sin(np.radians(alpha))
        study.add_run({"alpha": alpha, "force": force, "wind_axes": [[c, 0, s], [0, 1, 0], [-s, 0, c]]})

with gamut.open("forces.gamut") as study:
    print(study)
    for alpha, force, turn in zip(study.values("alpha"), study.values("force"), study.values("wind_axes")):
        drag, _, lift = turn @ force
        print(f"{alpha:g} degree: drag {drag:.1f} N, lift {lift:.1f} N")
