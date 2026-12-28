"""gamut: one file for a parametric simulation study and the models fitted to it.

A study is a table of runs. Each run has inputs, labels (such as whether it
converged) and results, one number or a value at every node or cell of a mesh,
all with units. The whole pattern:

    import math

    import gamut

    with gamut.create("sweep.gamut", source="my sweep",
                      inputs={"alpha": {"units": "degree", "role": "condition"}},
                      labels={"status": {"role": "status", "categories": ["converged", "failed"]}},
                      results={"cl": "1", "pressure": {"units": "Pa", "at": "cell"}},
                      meshes={"mesh": "m"}) as study:
        wing = gamut.Mesh([[0.0, 0.0], [1.0, 0.0], [1.0, 1.0], [0.0, 1.0]],   # points
                          ([5, 5], [0, 3, 6], [0, 1, 2, 0, 2, 3]))            # two triangles
        study.add_run({"alpha": 0.0, "status": "converged", "cl": 0.01, "pressure": [10.0, 12.0]}, mesh=wing)
        study.add_run({"alpha": 2.0, "status": "converged", "cl": 0.23, "pressure": [11.0, 15.0]}, mesh=wing)
        study.add_run({"alpha": 4.0, "status": "failed", "cl": math.nan, "pressure": [math.nan] * 2})

    with gamut.open("sweep.gamut") as study:
        print(study)                                          # what it holds, with units
        alpha, cl = study.values("alpha"), study.values("cl")
        good = study.values("status") == "converged"          # true or false for each run
        print(alpha[good], cl[good])
        print(study.values("pressure", rows=good).shape)      # runs x cells
        mesh = study.mesh(row=1)                              # the mesh of the second run
        print(mesh.points.shape, mesh.cell_data["pressure"])  # mesh.to_pyvista() with PyVista

    print(gamut.validate("sweep.gamut").ok)

A run brings its mesh as a gamut.Mesh or a PyVista mesh, with the fields on it.
Families of shapes, time series, uncertainty and fitted models build on the same
calls; the documentation has an example of each, in Python, MATLAB, Julia, C++ and
Rust: https://bijective-systems-org.github.io/gamut/

These calls serve both formats, gamut/1 (FORMAT), the default, and gamut/2, for
several meshes, axes and reasons why a value is missing. gamut.exchange has what
only gamut/2 has: models that take and give fields, predictions and revisions.

Every call goes to the shared core (a C library); this package is its
Python face, with NumPy as its one dependency.
"""

from ._lib import GamutError, format_string as _format, path as _path, version as _version
from ._mesh import Mesh
from ._new import NewStudy
from ._open import OpenStudy
from ._study import Study, create, open
from ._validate import Finding, Report, validate
from ._models import create_model, evaluate, register_model_type
from ._files import append, extract, write_copy
from ._notice import set_marking_notice
# Bound at import, as the rest of the core is: a core that lacks it is refused here.
from . import exchange

__version__ = _version()
FORMAT = _format()


def library_path() -> str:
    """The core library this package loaded. MATLAB and Julia can use the
    same file (it carries its own HDF5 in a wheel)."""
    return _path


__all__ = ["FORMAT", "Finding", "GamutError", "Mesh", "NewStudy", "OpenStudy", "Report", "Study", "append", "create",
           "create_model", "evaluate", "extract", "library_path", "open", "register_model_type",
           "set_marking_notice", "validate", "write_copy"]
