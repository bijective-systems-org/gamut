"""Find the inlet edges of a boundary before the first run."""

from example import expect, folder, gamut

# Four line cells around a rectangle, starting at the bottom edge.
boundary = gamut.Mesh([[0.0, 0.0], [2.0, 0.0], [2.0, 1.0], [0.0, 1.0]],
                      ([3, 3, 3, 3], [0, 2, 4, 6, 8], [0, 1, 1, 2, 2, 3, 3, 0]),
                      point_ids=[11, 21, 31, 41], cell_ids=[18, 12, 23, 70])

with folder() as here:
    path = here / "boundary.nc"
    with gamut.create(path, format="gamut/2", n_rows=0) as study:
        study.add_mesh("boundary", boundary, units="m")
        study.add_label("patch", ["wall", "outlet", "wall", "inlet"], mesh="boundary", at="cell",
                        categories=["wall", "outlet", "inlet"])
        study.add_label("vertex", [301, 405, 403, 302], mesh="boundary", at="node")

    with gamut.open(path) as study:
        mesh, vertex = study.mesh("boundary"), study.values("vertex")
        print(f"{study.n_rows} runs recorded")
        edges = {}
        for k in (study.values("patch") == "inlet").nonzero()[0]:
            ends = vertex[mesh.cell_connectivity[mesh.cell_offsets[k]:mesh.cell_offsets[k + 1]]].tolist()
            edges[int(mesh.cell_ids[k])] = ends
            print(f"Inlet edge {mesh.cell_ids[k]} joins vertices {ends[0]} and {ends[1]}")
        expect(edges == {70: [302, 301]}, "edge 70 is the inlet")
