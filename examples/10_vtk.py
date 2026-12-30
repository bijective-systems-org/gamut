"""VTK files in and out (needs the `vtk` extra: pip install "bijective-gamut[vtk]").

Run in an empty directory. The example creates runs/, from_pyvista.gamut,
from_vtk.gamut, view/ and back/. It adds each run to a gamut/2 study and
saves one mesh from the study with PyVista. The folder commands work with
gamut/1 only. `gamut-vtk import` makes one study of a folder of VTK
runs, and `gamut-vtk export` writes one VTK file per run. The same calls are
available from Python. The first import writes two small tables to fill in:
the inputs of each run, and the units of each array.
"""
import os

import numpy as np
import pyvista as pv

import gamut
from gamut import vtk
from _cylinder import pressure, ring

points, cells, t, r = ring()
folder = "runs"
os.mkdir(folder)
os.mkdir("back")
gammas = (0.0, 2.0, 4.0)
for k, gamma in enumerate(gammas):                          # stands for the solver's output
    types, offsets, connectivity = cells
    legacy = np.insert(connectivity, offsets[:-1], np.diff(offsets))
    grid = pv.UnstructuredGrid(legacy, types, np.column_stack([points, np.zeros(len(points))]))
    grid.point_data["cp"] = pressure(t, r, gamma=gamma)
    grid.save(f"{folder}/run_{k:03d}.vtu")

with gamut.create("from_pyvista.gamut", source="example import",
                  inputs={"gamma": {"units": "m2 s-1", "role": "condition"}},
                  results={"cp": {"units": "1", "at": "node"}},
                  meshes={"mesh": "m"}) as study:
    for k, gamma in enumerate(gammas):
        study.add_run({"gamma": gamma}, mesh=pv.read(f"{folder}/run_{k:03d}.vtu"))

os.mkdir("view")
with gamut.open("from_pyvista.gamut") as study:
    grid = study.mesh(row=1).to_pyvista()
grid.save("view/run_001.vtu")
print(type(grid).__name__, "with", grid.n_cells, "cells and the arrays", ", ".join(grid.point_data.keys()))

first = vtk.import_folder(folder, "from_vtk.gamut")         # writes two tables, then stops
print("to fill in:", ", ".join(os.path.basename(t) for t in first["templates"]))
with open(f"{folder}/parameters.csv", "w") as table:
    table.write("file,gamma\nunits,m2 s-1\nrole,condition\n" + "".join(f"run_{k:03d}.vtu,{g}\n" for k, g in enumerate(gammas)))
with open(f"{folder}/fields.csv", "w") as table:
    table.write("name,units\ncoordinates,m\ncp,1\n")
report = vtk.import_folder(folder, "from_vtk.gamut")
print(report["rows"], "runs imported, geometry", report["geometry"])
print("written back:", vtk.export_study("from_vtk.gamut", "back")["files"])
