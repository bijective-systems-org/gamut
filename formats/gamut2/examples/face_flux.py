"""Read independent measurements at the corners and on the faces of a shell."""

from example import expect, folder, gamut, safe

# Four triangles. Points and faces are numbered separately, and 10 is in both.
shell = gamut.Mesh([[0.0, 0.0, 0.0], [1.0, 0.0, 0.0], [0.0, 1.0, 0.0], [0.0, 0.0, 1.0]],
                   ([5, 5, 5, 5], [0, 3, 6, 9, 12], [1, 2, 3, 0, 3, 2, 0, 1, 3, 0, 2, 1]),
                   point_ids=[40, 20, 10, 30], cell_ids=[10, 40, 30, 20])

with folder() as here:
    path = here / "shell.nc"
    with gamut.create(path, format="gamut/2", meshes={"shell": "m"},
                      results={"pressure": {"units": "Pa", "at": "node"},
                               "heat_flux": {"units": "W/m2", "at": "cell"}}) as study:
        study.add_run({"pressure": [31.0, 9.0, 42.0, 18.0], "heat_flux": [21.0, 17.0, 13.0, 5.0]},
                      mesh=shell, row_id=17)

    with gamut.open(path) as study:
        mesh = study.mesh(row=0)
        found = {}
        for name in study.names("results"):
            # Both arrays have four values. Where they are says which IDs are theirs.
            about = study.describe(name)
            ids = mesh.cell_ids if about.at == "cell" else mesh.point_ids
            found[name], = study.values(name, rows=0)[ids == 10].tolist()
            print(f"{name} at a {about.at}, ID 10 measured {found[name]} {safe(about.units)}")
        expect(found == {"pressure": 42, "heat_flux": 21}, "each ID has its own value")
