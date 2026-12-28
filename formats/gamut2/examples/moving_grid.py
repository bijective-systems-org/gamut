"""Which cases share the same beam, and what did each measure at the tip?"""

from example import expect, folder, gamut, safe


def beam(*heights):
    """Two line cells. Point 20 is the tip in every shape."""
    return gamut.Mesh([[x, y] for x, y in zip((0.0, 1.0, 2.0), heights)], ([3, 3], [0, 2, 4], [0, 1, 1, 2]),
                      point_ids=[10, 15, 20], cell_ids=[5, 7])


with folder() as here:
    path = here / "beam.nc"
    with gamut.create(path, format="gamut/2", row_ids=[31, 52, 84],
                      labels={"shape": {"role": "group", "categories": ["straight", "bent"]}}) as study:
        study.add_label("shape", ["bent", "straight", "bent"])
        # One shape for each category of the label, in its order.
        study.add_mesh("beam", [beam(0.0, 0.0, 0.0), beam(0.0, 0.1, 0.3)], units="m", varies="points", group="shape")
        study.add_quantity("temperature", "K", [[300.0, 306.0, 312.0], [302.0, 305.0, 308.0], [303.0, 309.0, 315.0]],
                           mesh="beam", role="result")

    with gamut.open(path) as study:
        expect(study.describe("beam").n_shapes == 2, "two shapes are stored for three cases")
        shapes, units = study.values(study.describe("beam").group), study.describe("temperature").units
        read = []
        for row, case in enumerate(study.row_ids):
            mesh = study.mesh("beam", row=row)
            tip, = (mesh.point_ids == 20).nonzero()[0]
            read.append((mesh.points[tip, 1], mesh.point_data["temperature"][tip]))
            print(f"Case {case}, {safe(shapes[row])} beam, tip at y = {read[-1][0]:.1f} {safe(mesh.units)}, "
                  f"{read[-1][1]:g} {safe(units)}")
        expect(read == [(0.3, 312), (0, 308), (0.3, 315)], "each case has its shape and reading")
