"""A family of geometries that share one mesh topology.

Three cylinders of different radius, meshed with the same topology, so node
k is the same place on every member (a correspondence, which a mapping or
morphing tool builds for real geometry). Each member is run at several
circulations. The points are stored once per member; fields stay one
block of runs x nodes, comparable node by node across the whole family. The
MATLAB, Julia, C++ and Rust examples family are the same program and print
the same lines, but for the last part, which copies the family to a gamut/2
file with one more field.
"""
import numpy as np

import gamut
from _cylinder import pressure, ring

members = {"slim": 0.8, "base": 1.0, "wide": 1.2}

with gamut.create("family.gamut", source="example family",
                  labels={"member": {"role": "group", "categories": list(members)},
                          "split": {"role": "split", "categories": ["train", "test"]}},
                  generalisation_group="member",
                  inputs={"gamma": {"units": "m2 s-1", "role": "condition"}},
                  results={"cp": {"units": "1", "at": "node"}},
                  meshes={"mesh": {"units": "m", "varies": "points", "group": "member"}}) as study:
    for name, radius in members.items():
        points, cells, t, r = ring(radius=radius)
        shape = gamut.Mesh(points, cells)
        for gamma in (0.0, 2.0, 4.0):
            study.add_run({"member": name, "gamma": gamma, "split": "test" if name == "wide" else "train",
                           "cp": pressure(t, r, radius, gamma)}, mesh=shape)

with gamut.open("family.gamut") as study:
    member = study.values("member")
    print(study.n_rows, "runs on", len(set(member)), "members of one topology")
    for name in study.describe("member").categories:
        rows = np.flatnonzero(member == name)
        if not rows.size:
            continue
        first = rows[0]
        print(f"  {name}: first node at x = {study.mesh(row=first).points[0, 0]:.2f} m")
    print("cp at the first node, run by run:", " ".join(f"{v:.2f}" for v in study.values("cp", nodes=0)))
    test = study.values("split") == "test"
    print("held out for testing:", test.sum(), "runs of", ", ".join(sorted(set(member[test]))))

with gamut.open("family.gamut") as old, \
        gamut.create("family_speed.gamut", format="gamut/2", n_rows=old.n_rows,
                     labels={"member": "group", "split": "split"}, generalisation_group="member") as new:
    for name in ("member", "split"):
        new.add_label(name, old.values(name))
    new.add_quantity("gamma", "m2 s-1", old.values("gamma"), role="condition")
    shapes = [old.mesh(row=np.flatnonzero(member == name)[0]) for name in members]
    new.add_mesh("cylinder", shapes, units="m", varies="points", group="member")
    cp = old.values("cp")
    new.add_quantity("cp", "1", cp, mesh="cylinder", role="result")
    new.add_quantity("speed", "m s-1", np.sqrt(np.maximum(1 - cp, 0)), mesh="cylinder", role="result")

with gamut.open("family_speed.gamut") as study:
    print(study)
    print(f"fastest flow on a wide cylinder: {study.values('speed', rows=test).max():.2f} m/s")
