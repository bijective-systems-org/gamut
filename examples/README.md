# Gamut examples

Start with [First file](https://bijective-systems-org.github.io/gamut/first-file.html).
Each starter program writes `first.gamut` and reads back three lift coefficients.

| Language | Program |
|---|---|
| Python | [00_readme.py](00_readme.py) |
| MATLAB | [sweep.m](matlab/sweep.m) |
| Julia | [sweep.jl](julia/sweep.jl) |
| C++ | [sweep.cpp](cpp/sweep.cpp) |
| Rust | [sweep.rs](rust/sweep.rs) |

Run each program in a fresh working directory. The
[example guide](https://bijective-systems-org.github.io/gamut/guide/index.html)
covers run status, meshes, time series and models.

## The guide's examples

Each page of the guide quotes its programs and shows what they print.
The Python program is in this folder; the same program in MATLAB, Julia,
C++ and Rust is in `matlab/`, `julia/`, `cpp/` and `rust/`, under the
name in the last column.

| | Page | Python | MATLAB, Julia, C++ and Rust |
|---|---|---|---|
| 1 | [Run tables](https://bijective-systems-org.github.io/gamut/guide/01-run-tables.html) | [01_run_table.py](01_run_table.py) | `run_table` |
| 2 | [One mesh](https://bijective-systems-org.github.io/gamut/guide/02-one-mesh.html) | [02_one_mesh.py](02_one_mesh.py) | `one_mesh`; in C, [c/one_mesh.c](c/one_mesh.c) |
| 3 | [Geometry families](https://bijective-systems-org.github.io/gamut/guide/03-geometry-families.html) | [03_geometry_family.py](03_geometry_family.py) | `family` |
| 4 | [Changing meshes](https://bijective-systems-org.github.io/gamut/guide/04-changing-meshes.html) | [04_changing_mesh.py](04_changing_mesh.py) | `refinement` |
| 5 | [Time series](https://bijective-systems-org.github.io/gamut/guide/05-time-series.html) | [05_time_series.py](05_time_series.py) | `transient` |
| 6 | [Uncertainty and gradients](https://bijective-systems-org.github.io/gamut/guide/06-uncertainty-and-gradients.html) | [06_uncertainty_gradients.py](06_uncertainty_gradients.py) | `uncertain` |
| 7 | [Models](https://bijective-systems-org.github.io/gamut/guide/07-models.html) | [07_models.py](07_models.py) | `models` in MATLAB; `nearest` in Julia, C++ and Rust, run in the folder where `07_models.py` ran |
| 8 | [Reading parts](https://bijective-systems-org.github.io/gamut/guide/08-reading-parts.html) | [08_selecting_parts.py](08_selecting_parts.py) | `parts` |
| 9 | [Combining files](https://bijective-systems-org.github.io/gamut/guide/09-combining-files.html) | [09_combining_files.py](09_combining_files.py) | `combining` |
| 10 | [VTK](https://bijective-systems-org.github.io/gamut/guide/10-vtk.html) | [10_vtk.py](10_vtk.py) | none: Python and the command line |

[`_cylinder.py`](_cylinder.py) and its counterparts
(`matlab/cylinderRing.m` and `cylinderPressure.m`, `julia/_cylinder.jl`,
`cpp/cylinder.hpp`, `rust/cylinder.rs`) hold the ring of cells around a
cylinder, and the pressure on it, that several programs share.
[`cli/`](cli) holds the JSON documents and CSV files that the
[command line](https://bijective-systems-org.github.io/gamut/reference/command-line.html)
page builds and appends studies from.
