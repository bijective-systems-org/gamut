"""Read the pressure at each corner of a triangle and a quadrilateral."""

from example import expect, folder, gamut, safe

# The cells name their corners by position in `points`. The triangle and the
# quadrilateral traverse their shared edge in opposite directions.
panel = gamut.Mesh([[0.0, 1.0], [1.0, 0.0], [0.0, 0.0], [2.0, 0.0], [1.0, 1.0]],
                   ([5, 9], [0, 3, 7], [1, 3, 4, 2, 1, 4, 0]),
                   point_ids=[40, 20, 10, 50, 30], cell_ids=[10, 11])

with folder() as here:
    path = here / "panel.nc"
    with gamut.create(path, format="gamut/2", meshes={"panel": "m"},
                      results={"pressure": {"units": "Pa", "at": "node"}}) as study:
        study.add_run({"pressure": [94.0, 92.0, 91.0, 95.0, 93.0]}, mesh=panel, row_id=17)

    with gamut.open(path) as study:
        units, mesh = study.describe("pressure").units, study.mesh(row=0)
        corners = {}
        for k, cell in enumerate(mesh.cell_ids.tolist()):
            at = mesh.cell_connectivity[mesh.cell_offsets[k]:mesh.cell_offsets[k + 1]]
            corners[cell] = mesh.point_data["pressure"][at].tolist()
            print(f"Cell {cell}, nodes {mesh.point_ids[at].tolist()} measured {corners[cell]} {safe(units)}")
        expect(corners == {10: [92, 95, 93], 11: [91, 92, 93, 94]}, "the corners have their pressures")
