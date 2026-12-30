"""Plot the pressure of one run of cylinder.gamut, which 02_one_mesh.py writes.

It needs PyVista: pip install "bijective-gamut[vtk]".
"""
import gamut

with gamut.open("cylinder.gamut") as study:
    ring = study.mesh(row=4).to_pyvista()

ring.plot(scalars="cp", cpos="xy")
