# 10. VTK and PyVista

Use [PyVista](https://docs.pyvista.org) to read or save a mesh from either
format. The folder commands `gamut-vtk import` and `gamut-vtk export` work
with `gamut/1` only. Install both tools with
`python -m pip install "bijective-gamut[vtk]"`.

## From PyVista and back

PyVista reads the files that a solver wrote. Give each mesh to `add_run`.
A declared result is taken from the arrays on the mesh by its name.

```python
with gamut.create("from_pyvista.gamut", source="example import",
                  inputs={"gamma": {"units": "m2 s-1", "role": "condition"}},
                  results={"cp": {"units": "1", "at": "node"}},
                  meshes={"mesh": "m"}) as study:
    for k, gamma in enumerate(gammas):
        study.add_run({"gamma": gamma}, mesh=pv.read(f"{folder}/run_{k:03d}.vtu"))
```

To save the second run of this `gamut/2` study, choose row 1. If a run
has several meshes, name one, as in `study.mesh("wing", row=1)`.
Use `.vtu` for an unstructured grid and `.vtp` for `PolyData`, such as a
point cloud.

`to_pyvista()` copies points, cells and the arrays PyVista can display.
If an array has more than one axis per point or cell, such as a vector at
each frequency, the method warns and leaves it out. Read the full array
from the Gamut mesh’s `point_data` or `cell_data`.

```python
os.mkdir("view")
with gamut.open("from_pyvista.gamut") as study:
    grid = study.mesh(row=1).to_pyvista()
grid.save("view/run_001.vtu")
print(type(grid).__name__, "with", grid.n_cells, "cells and the arrays", ", ".join(grid.point_data.keys()))
```

```text
UnstructuredGrid with 528 cells and the arrays cp, point_ids
```

The saved grid holds one mesh and its arrays. Keep the study for the
other meshes, run inputs, relationships and distribution marking.

- A result with one value per run, such as a drag coefficient, is given
  with the inputs of the run.
- An array that was not declared is left out, and a warning names it the
  first time. Solver files often carry arrays that a study does not need.
- A mesh imported from PyVista has three coordinates. For a study with one
  or two coordinates, `to_pyvista()` fills unused columns with zeros for display.
- `to_pyvista()` adds `point_ids`, `cell_ids` and, as text in
  `field_data["units"]`, the units. A filter that makes new points, such as a
  slice, gives them IDs that mean nothing. Read IDs from the study.
- A point cloud becomes a `PolyData`. PyVista gives each point a vertex cell
  for display. The study still has no cells on that mesh.
- A vector without a frame is one array with a column per direction.
  In the mesh frame, `to_pyvista()` draws an arrow along the mesh coordinates,
  reversing signs for directions such as `-z`. Framed statistics and derivatives
  stay in separate arrays, one per component, as do vectors with other directions
  or frames. A radial section appears at zero azimuth.
- Voxels and pixels are stored as hexahedra and quadrilaterals.
- For a mesh that moves or changes from run to run, declare how it `varies`
  ([one mesh](02-one-mesh.md)).

## A folder of VTK files

`gamut-vtk import` makes a `gamut/1` study of a folder and checks
all the files before it writes.

`gamut-vtk export` reads a `gamut/1` study and writes one `.vtu` file per
run with geometry, fields and mesh labels. Two tables describe the inputs,
run labels and units.
Use a new output folder. Export can replace files with matching names.
On Windows, `_` takes the place of a character that no file name there
can hold, such as the colon in `M0.8:a2`.

Keep the original study. Results of one value per run, inputs with several
values, constants, the names of a mesh label's codes (its zones), relations
between results, bounds, run IDs, prediction attribution and distribution
markings do not travel with the export, which reports the main ones. Integer
inputs come back as float64. Check the marking before sharing the VTK files.

### From the command line

```bash
gamut-vtk import runs/ -o study.gamut      # .vtu, .vtp, legacy .vtk or .pvtu, one per run
gamut-vtk export study.gamut back/         # one .vtu per run, and the two tables
```

A VTK file knows its arrays but not what the run was, nor what units the
arrays are in. The first `import` writes two small tables beside the runs
for you to fill in, and stops:

- `parameters.csv`: one line per run, the file name and then each
  input or label, with a line of units under the header;
- `fields.csv`: the units of each array, and of the coordinates.

Once they are filled in, the same command writes the study. Every problem
it finds is listed at once, with the file it concerns. Both tables are
UTF-8. `--parameters` and `--fields` name tables kept elsewhere.
`parameters.csv` names each file by its path from the folder imported or,
for a file inside that folder, from the table.

### From Python

The same import and export from Python. `folder` holds the three files that
the program above read:

```python
first = vtk.import_folder(folder, "from_vtk.gamut")         # writes two tables, then stops
print("to fill in:", ", ".join(os.path.basename(t) for t in first["templates"]))
with open(f"{folder}/parameters.csv", "w") as table:
    table.write("file,gamma\nunits,m2 s-1\nrole,condition\n" + "".join(f"run_{k:03d}.vtu,{g}\n" for k, g in enumerate(gammas)))
with open(f"{folder}/fields.csv", "w") as table:
    table.write("name,units\ncoordinates,m\ncp,1\n")
report = vtk.import_folder(folder, "from_vtk.gamut")
print(report["rows"], "runs imported, geometry", report["geometry"])
print("written back:", vtk.export_study("from_vtk.gamut", "back")["files"])
```

```text
to fill in: parameters.csv, fields.csv
3 runs imported, geometry fixed
written back: ['run_000.vtu', 'run_001.vtu', 'run_002.vtu']
```

### What the import decides

- A number column of `parameters.csv` is an input with the role
  `design`, a text column a label with the role `categorical`. An optional
  `role` line under the units says otherwise: `design`, `condition` or
  `time` for an input, `group`, `categorical`, `status` or `split` for a
  label.
- The study gets one more label, `file`, with the name of the VTK file
  each run came from.
- An input with the role `time` and one `group` label make a set of
  transient runs ([time series](05-time-series.md)). Without a group label
  the files are the steps of one run, each at a time of its own.
- An array of three components becomes a vector of three fields (`U_x`,
  `U_y`, `U_z`), declared as one vector, and one of two components a
  vector of two. Any other number of components, such as the six or nine
  of a tensor, becomes separate fields `S_0`, `S_1` and so on, in VTK's
  order, which an export does not join again. Export writes zeros for an
  axis the vector has no component along (x and y alone stay two
  components), and calls a vector `U_vector` when another array is called
  `U`.
- A cell array named as a point array gets `_cell` after its name
  (`p_cell`). An export keeps that name.
- Points always have three axes, so a study with one or two comes back
  from its export with three.
- An integer array, one value per node or cell, becomes a mesh label, such
  as a zone or a patch; on one mesh it must be the same in every run.
- VTK's marks of hidden and ghost cells, the array `vtkGhostType`, are
  such a label. The study holds those cells as it does all others, which
  the report says, and an export hides them again.
- An array's name becomes a name in the study, which holds no spaces:
  rename an array such as `Static Pressure` in the VTK files, or skip it.
  The first `import` lists every such array.
- A run that a parallel program wrote in pieces is one run: name its
  `.pvtu` file in `parameters.csv`, as the table written for you does.
  A piece named as a run is refused when the `.pvtu` is beside it or in
  the folder imported.
- Each array, and the coordinates, are stored in the precision of the first
  run of `parameters.csv`. A later run in float64 is refused when that is
  float32: name a run in float64 first.
- A file VTK cannot read whole, such as an incomplete copy or a `.pvtu`
  with a piece missing, is refused.
- Results with one value per run, such as a drag coefficient, and VTK's
  field data are not imported: leave such columns out of
  `parameters.csv`. They cannot be added to the study later. To keep them,
  write the study [from PyVista](#from-pyvista-and-back).
- Runs with the same cells share [one mesh](02-one-mesh.md), its geometry
  stored once if it never moves and once per run if it does.
- Runs with different cells, each meshed on its own, keep a mesh each: a
  [changing mesh](04-changing-meshes.md), read one run at a time. So do
  point clouds that differ in their number of points.
- Files that all hold the same mesh make a one-mesh study, and a folder
  of one run always does. `gamut append` refuses to add such a study to a
  study of changing meshes: import its runs together with others, or add
  them [from PyVista](#from-pyvista-and-back).

## Notes

- `--skip a,b` leaves arrays out; `--round-bits N` keeps N mantissa
  bits of each value, so the file compresses further (the bits kept are
  recorded in the file).
- `--json` prints the report as JSON, for scripts. The exit status is 0
  when done, 1 when refused, and 2 when the tables are waiting to be
  filled in.
- `gamut.vtk.to_pyvista(study, row)` and `gamut.vtk.from_pyvista(mesh)` are
  earlier forms of `study.mesh(row=...).to_pyvista()` and `gamut.Mesh(mesh)`.

Source: [Python](https://github.com/bijective-systems-org/gamut/blob/main/examples/10_vtk.py).
[Run the examples](README.md#run-the-examples) with `examples/10_vtk.py`
after installing the `vtk` extra. It creates `runs/`, `back/` and two studies in the current folder.

Next: [several meshes](11-several-meshes.md).
