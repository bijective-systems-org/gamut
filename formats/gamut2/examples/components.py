"""Find the y component of velocity in two studies: one has the whole vector,
the other one component of it."""

import numpy as np

from example import expect, folder, gamut, safe

outlet = gamut.Mesh([[0.0, 0.0], [1.0, 0.0]], point_ids=[31, 21])
u, v = [4.0, 5.0], [-1.0, 3.0]

with folder() as here:
    for source, axes, columns in (("probe", ["y"], [v]), ("solver", ["x", "y"], [u, v])):
        path = here / f"{source}.nc"
        with gamut.create(path, format="gamut/2", meshes={"outlet": "m"},
                          results={"velocity": {"units": "m/s", "at": "node", "vector": axes}}) as study:
            study.add_run({"velocity": np.column_stack(columns)}, mesh=outlet, row_id=17)

        with gamut.open(path) as study:
            fields = {study.describe(name).component: name for name in study.describe("velocity").components}
            values = study.values(fields["y"], rows=0)
            print(f"{source}: {safe(fields['y'])} = {values.tolist()} {safe(study.describe(fields['y']).units)}")
            if "x" in fields:
                speed = np.linalg.norm(study.values("velocity", rows=0), axis=1)
                print("speed:", speed.round(2).tolist())
            else:
                print(f"The {source} did not report the x component.")
            expect(values.tolist() == v, "the y component is as written")
