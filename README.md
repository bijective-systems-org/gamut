<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="https://raw.githubusercontent.com/bijective-systems-org/gamut/main/docs/assets/logo-dark.svg">
    <source media="(prefers-color-scheme: light)" srcset="https://raw.githubusercontent.com/bijective-systems-org/gamut/main/docs/assets/logo.svg">
    <img src="https://raw.githubusercontent.com/bijective-systems-org/gamut/main/docs/assets/logo-any.svg" alt="Gamut" width="240">
  </picture>
</p>

# Gamut: a file format for parametric studies and models, with definitions intact

By [Bijective Systems](https://github.com/bijective-systems-org), with
libraries for Python, MATLAB, Julia, C++, C and Rust.

**[Start here](https://bijective-systems-org.github.io/gamut/first-file.html)** ·
[Documentation](https://bijective-systems-org.github.io/gamut/) ·
[Specification](https://bijective-systems-org.github.io/gamut/reference/specification.html) ·
[PyPI: bijective-gamut](https://pypi.org/project/bijective-gamut/) ·
[Releases](https://github.com/bijective-systems-org/gamut/releases)

<p align="center">
  <a href="https://github.com/bijective-systems-org/gamut/actions/workflows/ci.yml"><img src="https://github.com/bijective-systems-org/gamut/actions/workflows/ci.yml/badge.svg?branch=main" alt="CI"></a>
</p>

---

Gamut is an open file format for sharing simulation results, experimental
data and models. A study identifies each run, gives quantities their units
and can name the coordinate frame or mesh they use. The next engineer can
read these definitions directly from the file.

Libraries for Python, MATLAB, Julia, C++, C and Rust use one core to read
and write the format, so each reads what another wrote, value for value.

A model file declares the inputs, outputs and units. Anyone can inspect
these and any stored parameters. Making a prediction requires an
evaluator for the declared model type. Gamut checks the inputs and
answers against the interface and writes the prediction as a new study.
[Compare a prediction with a measurement](https://bijective-systems-org.github.io/gamut/guide/compare.html)
or [use one fit across five languages](https://github.com/bijective-systems-org/gamut/blob/main/docs/guide/07-models.md).

<p align="center">
  <picture>
    <source media="(max-width: 640px) and (prefers-color-scheme: dark)" srcset="https://raw.githubusercontent.com/bijective-systems-org/gamut/main/docs/assets/languages-small-dark.svg">
    <source media="(max-width: 640px)" srcset="https://raw.githubusercontent.com/bijective-systems-org/gamut/main/docs/assets/languages-small.svg">
    <source media="(prefers-color-scheme: dark)" srcset="https://raw.githubusercontent.com/bijective-systems-org/gamut/main/docs/assets/languages-dark.svg">
    <img src="https://raw.githubusercontent.com/bijective-systems-org/gamut/main/docs/assets/languages.svg" alt="Python (with the command line), MATLAB, Julia, C++, C and Rust each read and write a .gamut file through the C interface of the one C++ core; Fortran is planned." width="760">
  </picture>
</p>

## Inspect a file

With the Python package installed, run `gamut info FILE` to see what a
file declares and `gamut validate FILE` to check it. Both commands read
either format. They leave the file unchanged and run no model.
[Read the report](https://bijective-systems-org.github.io/gamut/inspect.html)
or [write your first study](#first-file).

## First file

The examples here use **Gamut 3.1 or later**. Install the Python package
with `python -m pip install bijective-gamut`. For an earlier version, use
the examples from the [matching release](https://github.com/bijective-systems-org/gamut/releases).

This example writes one input and one result for each of three runs,
prints what the file holds and reads the result back.

```python
import gamut

with gamut.create("first.gamut", source="example sweep",
                  inputs={"alpha": {"units": "degree", "role": "condition"}},
                  results={"cl": "1"}) as study:
    for alpha, cl in ((0.0, 0.0), (2.0, 0.22), (4.0, 0.44)):
        study.add_run({"alpha": alpha, "cl": cl})

with gamut.open("first.gamut") as study:
    print(study)
    lift = study.values("cl")

print("cl:", " ".join(f"{value:.2f}" for value in lift))
```

```text
Study 'first.gamut' (gamut/2)
  rows      3, IDs 0, 1, 2
  inputs    alpha  degree  one per row, condition
  results   cl     1       one per row
  source    example sweep
cl: 0.00 0.22 0.44
```

[First file](https://bijective-systems-org.github.io/gamut/first-file.html)
shows how to inspect and validate the file and runs the same example in
MATLAB, Julia, C++ and Rust.

## A field on a mesh

A run can bring a mesh with values at its nodes or in its cells, as arrays or
as a PyVista mesh. Here `points` and `cells` are arrays, and `solve` stands for
the solver. One mesh is declared for all runs, and stored once:

```python
ring = gamut.Mesh(points, cells, point_data={"surface": surface})
with gamut.create("cylinder.gamut", source="example sweep",
                  inputs={"gamma": {"units": "m2 s-1", "role": "condition"}},
                  results={"cp": {"units": "1", "at": "node"}},
                  mesh_labels={"surface": {"at": "node", "categories": ["field", "wall"]}},
                  meshes={"mesh": "m"}) as study:
    for gamma in np.linspace(0.0, 3.5, 8):
        study.add_run({"gamma": gamma, "cp": solve(gamma)}, mesh=ring)
```

With PyVista installed, this plots the fifth run:

```python
import gamut

with gamut.open("cylinder.gamut") as study:
    ring = study.mesh(row=4).to_pyvista()

ring.plot(scalars="cp", cpos="xy")
```

[One mesh](https://bijective-systems-org.github.io/gamut/guide/02-one-mesh.html)
has the whole program and the plot.

New studies use `gamut/2`. A run can have several meshes, values over
frequency and a reason for each missing value. You can still open
`gamut/1` files. For an older reader, choose
[`format="gamut/1"`](https://bijective-systems-org.github.io/gamut/concepts/formats.html).

For a full study, see the
[capsule aeroheating dataset](https://huggingface.co/datasets/bijective/capsule-aeroheating).

## Performance

These are historical measurements of `gamut/1` files, made in October 2026
from source commits that report Gamut 1.1.0. They do not measure Gamut 3.0.

<p align="center">
  <a href="https://raw.githubusercontent.com/bijective-systems-org/gamut/main/docs/assets/bench-study.svg"><img src="https://raw.githubusercontent.com/bijective-systems-org/gamut/main/docs/assets/bench-study.svg" alt="File size and read times of Exodus II, CGNS and PhysicsNeMo-Mesh relative to Gamut 1.1.0, for a triangulated capsule geometry family and an XFOIL airfoil sweep. Every format uses the same mesh within each dataset." width="760"></a>
</p>

The single-field read retrieves the pressure coefficient at every node
for one run. It excludes the coordinates and cells.

On the triangulated capsule family, Gamut and compressed Exodus II occupy
about the same space. Gamut is smaller than PhysicsNeMo-Mesh and reads that
one field faster. PhysicsNeMo-Mesh writes faster, and it reads one node
across every run faster than Gamut on one thread. On the smaller airfoil
sweep, PhysicsNeMo-Mesh is faster in every read shown and Gamut is smaller.
PhysicsNeMo-Mesh cannot hold the capsule's quadrilaterals, so every format
here uses the capsule converted to triangles.
The [benchmarks](https://bijective-systems-org.github.io/gamut/benchmarks.html) give the full timings, settings
and machine, the original quadrilateral results, and the workloads where
another approach is faster.

## Install

| Language | Install |
|---|---|
| Python 3.11 or later | `pip install bijective-gamut` |
| MATLAB R2023b or later | open `Gamut.mltbx` from the [latest release](https://github.com/bijective-systems-org/gamut/releases/latest) |
| Julia 1.10 or later | `Pkg.add(url="https://github.com/bijective-systems-org/gamut", subdir="julia", rev="v3.0.2")`, with `GAMUT_LIBRARY` set to the 3.0.2 library file |
| C++ and C | Extract the `gamut-core-3.0.2` archive for your platform from the [release](https://github.com/bijective-systems-org/gamut/releases/tag/v3.0.2), or build and install with CMake. Link `gamut::gamut`. For the study headers `gamut/study.hpp` (C++17) or `gamut/study.h` (C), use a core from 3.1 or later and `find_package(gamut 3.1 REQUIRED)` |
| Rust 1.70 or later | `bijective-gamut = { git = "https://github.com/bijective-systems-org/gamut", tag = "v3.0.2" }`, with `GAMUT_LIB_DIR` set to the 3.0.2 archive's `lib/` directory |

In Python, install `bijective-gamut`, then `import gamut`; the PyPI project
named `gamut` is a different package. [Installing](https://bijective-systems-org.github.io/gamut/install.html) has
the details for each language, and [llms.txt](https://raw.githubusercontent.com/bijective-systems-org/gamut/main/llms.txt) gives coding
agents a plain-text overview.

## Moving to Gamut 3

The [migration notes](https://github.com/bijective-systems-org/gamut/blob/main/CHANGELOG.md) cover changes to the model interface
and the removal of unit conversion. Gamut 3.1 reads files written by 3.0.
Before updating a program, check [what changed for existing programs](https://github.com/bijective-systems-org/gamut/blob/main/CHANGELOG.md#what-changed-for-existing-programs).
See [Earlier calls](https://bijective-systems-org.github.io/gamut/reference/earlier-calls.html)
to match each call to its counterpart in the new study interface.

For an existing file, the native
[`exchange_migrate` tool](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/README.md) reports what
can be represented before writing a separate file. Keep the original.

## License

[Apache 2.0](https://github.com/bijective-systems-org/gamut/blob/main/LICENSE). Made by [Bijective Systems](https://github.com/bijective-systems-org).
In published work, cite the project DOI [10.5281/zenodo.24541481](https://doi.org/10.5281/zenodo.24541481)
and name the software and file format versions you used
([CITATION.cff](https://github.com/bijective-systems-org/gamut/blob/main/CITATION.cff)).

Gamut is developed in collaboration with AI coding agents (Claude Code and Codex).
