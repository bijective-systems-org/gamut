"""Frames in gamut/2: along which axes a force, a coefficient or a mesh is given.

One force in body axes; a lift coefficient that names its reference area; wind axes that
turn with the angle of attack; and a store that falls away from an aircraft. The numbers
stand for those of a solver.
"""
import numpy as np

import gamut

with gamut.create("one_force.gamut", format="gamut/2",
                  frames={"body": "x aft, y to starboard, z up, origin at the nose"},
                  inputs={"alpha": {"units": "degree", "role": "condition"}},
                  results={"force": {"units": "N", "vector": ["x", "y", "z"], "frame": "body"}}) as study:
    study.add_run({"alpha": 4.0, "force": [40.0, 0.0, 2800.0]})

with gamut.open("one_force.gamut") as study:
    print(study)
    print(study.values("force"), study.describe("force").frame)

with gamut.create("coefficient.gamut", format="gamut/2",
                  inputs={"alpha": {"units": "degree", "role": "condition"},
                          "q": {"units": "Pa", "role": "condition"}},
                  constants={"sref": (12.5, "m2")},
                  results={"cl": {"units": "1", "reference_values": {"area": "sref", "dynamic_pressure": "q"}}}) as study:
    study.add_run({"alpha": 4.0, "q": 520.0, "cl": 0.43})

with gamut.open("coefficient.gamut") as study:
    of = study.describe("cl").reference_values
    print(of, study.values(of["area"]), study.values(of["dynamic_pressure"]))


def wind_axes(alpha):
    """The directions of drag and lift at an angle of attack in degrees, in body axes with x aft and z up."""
    a = np.radians(alpha)
    return [np.cos(a), 0.0, np.sin(a)], [-np.sin(a), 0.0, np.cos(a)]


made_with = {"area": "sref", "dynamic_pressure": "q"}
with gamut.create("wing.gamut", format="gamut/2",
                  frames={"body": "x aft, y to starboard, z up, origin at the nose",
                          "wind": {"parent": "body", "origin": "same",
                                   "axes": {"x": "drag_direction", "z": "lift_direction"}}},
                  inputs={"alpha": {"units": "degree", "role": "condition"},
                          "q": {"units": "Pa", "role": "condition"}},
                  constants={"sref": (12.5, "m2")},
                  results={"force": {"units": "N", "vector": ["x", "y", "z"], "frame": "body"},
                           "cd": {"units": "1", "component": "x", "frame": "wind", "reference_values": made_with},
                           "cl": {"units": "1", "component": "z", "frame": "wind", "reference_values": made_with}}) as study:
    for alpha, force in ((0.0, [120.0, 0.0, 900.0]), (4.0, [40.0, 0.0, 2800.0])):
        drag, lift = wind_axes(alpha)
        study.add_run({"alpha": alpha, "q": 520.0, "force": force,
                       "cd": np.dot(force, drag) / (520.0 * 12.5), "cl": np.dot(force, lift) / (520.0 * 12.5),
                       "drag_direction": drag, "lift_direction": lift})

with gamut.open("wing.gamut") as study:
    print(study)
    cl, lift = study.describe("cl"), study.values(study.describe("wind").axes["z"])
    area, q = (study.values(cl.reference_values[word]) for word in ("area", "dynamic_pressure"))
    print("stored:    ", study.values("cl").round(4))
    print("from force:", ((study.values("force") * lift).sum(axis=1) / (q * area)).round(4))

skin = gamut.Mesh([[0.0, 0.0, 0.0], [2.0, 0.0, 0.0], [1.0, 0.2, 0.0]], ([5], [0, 3], [0, 1, 2]))
with gamut.create("store.gamut", format="gamut/2",
                  frames={"aircraft": "x aft, y to starboard, z up, origin at the nose",
                          "store": {"parent": "aircraft", "origin": "store_position",
                                    "axes": {"x": "store_x", "y": "same", "z": "store_z"}}},
                  inputs={"time": {"units": "s", "role": "time"}},
                  meshes={"skin": {"units": "m", "frame": "store"}},
                  results={"store_position": {"units": "m", "vector": ["x", "y", "z"], "frame": "aircraft"},
                           "pressure": {"units": "Pa", "at": "node"}}) as study:
    for time in (0.0, 0.1, 0.2):
        pitch = 0.3 * time                                           # radians, nose up
        study.add_run({"time": time, "store_position": [5.0, 2.0, -1.0 - 4.9 * time**2],
                       "store_x": [np.cos(pitch), 0.0, -np.sin(pitch)], "store_z": [np.sin(pitch), 0.0, np.cos(pitch)],
                       "pressure": [101.0, 99.0, 98.0]}, mesh=skin)

with gamut.open("store.gamut") as study:
    print(study)
    mesh, axes = study.mesh(row=2), study.describe("store").axes
    x, z = study.values(axes["x"])[2], study.values(axes["z"])[2]
    there = study.values("store_position")[2] + mesh.points @ np.array([x, np.cross(z, x), z])
    print(mesh.points[1], "in", mesh.frame, "is", there[1].round(3), "in aircraft")
