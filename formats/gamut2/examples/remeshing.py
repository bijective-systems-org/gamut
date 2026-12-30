"""Which cell borders the outlet, and what pressure did each case report there?"""

from example import expect, folder, gamut, safe


def pipe(ends, cells, **data):
    """A pipe of 2 m in line cells between `ends`."""
    n = len(cells)
    lines = [end for k in range(n) for end in (k, k + 1)]
    return gamut.Mesh([[x] for x in ends], ([3] * n, range(0, 2 * n + 1, 2), lines),
                      point_ids=range(1, n + 2), cell_ids=cells, cell_data=data)


with folder() as here:
    path = here / "pipe.nc"
    with gamut.create(path, format="gamut/2", meshes={"pipe": {"units": "m", "varies": "mesh"}},
                      labels={"grid": "group"}, results={"pressure": {"units": "kPa", "at": "cell"}},
                      mesh_labels={"end": {"at": "cell", "categories": ["upstream", "outlet"]}}) as study:
        # Point 2 is at the outlet on the coarse grid and halfway down the pipe on the fine one.
        for case, grid, pressure in ((31, "fine", [108.0, 103.0]), (52, "coarse", [101.0]), (84, "fine", [114.0, 106.0])):
            mesh = pipe([0.0, 1.0, 2.0], [4, 9], end=["upstream", "outlet"]) if grid == "fine" else \
                pipe([0.0, 2.0], [4], end=["outlet"])
            study.add_run({"grid": grid, "pressure": pressure}, mesh=mesh, row_id=case,
                          shape_id=0 if grid == "coarse" else 1)

    with gamut.open(path) as study:
        expect(study.describe("pipe").n_shapes == 2, "two grids are stored for three cases")
        readings = []
        for case in (84, 52, 31):
            mesh = study.mesh("pipe", row_id=case)
            at, = (mesh.cell_data["end"] == "outlet").nonzero()[0]
            readings.append(mesh.cell_data["pressure"][at])
            print(f"Case {case}, {safe(study.values('grid', row_ids=case))} grid, cell {mesh.cell_ids[at]}, "
                  f"{readings[-1]:g} {safe(study.describe('pressure').units)}")
        expect(readings == [106, 101, 103], "each case has its reading at the outlet")
