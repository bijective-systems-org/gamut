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

Gamut is an open file format for the runs of a parametric simulation
study (many runs of one setup over a design of parameters), steady or
transient, and for the models fitted to them. Each file says what every
quantity in it is (its name, units, role and where it lives), so a person
or a coding agent reads that from the file rather than from filenames and
separate notes. The writer refuses a call that would make the file
invalid, so a mistake surfaces while the file is written, not when someone
else opens it.

## What a file holds

| A file holds | Stored as |
|---|---|
| [Runs of a parametric study](https://bijective-systems-org.github.io/gamut/guide/01-run-tables.html) | a row per run: inputs, as parameters (design variables, operating conditions) and arrays (such as an imposed wall temperature profile), and results, all with units; labels such as the run's status |
| [Time series](https://bijective-systems-org.github.io/gamut/guide/05-time-series.html) | a row per saved step, with time as a parameter and a group label naming each row's run; runs may differ in length |
| [Fields](https://bijective-systems-org.github.io/gamut/guide/02-one-mesh.html) | a value per node or per cell in every run, on one of the meshes below; a vector is one field per component, declared as one vector |
| [Uncertainty and gradients](https://bijective-systems-org.github.io/gamut/guide/06-uncertainty-and-gradients.html) | a standard deviation, quantiles, or a derivative with respect to a parameter or to node position, each a result that names the result it describes |
| [Published splits](https://bijective-systems-org.github.io/gamut/guide/03-geometry-families.html) | a label marking training and test runs, and the group a fair test holds out whole, such as each shape of a family |
| [Fitted models](https://bijective-systems-org.github.io/gamut/guide/07-models.html) | a model file: the inputs with the bounds the model was fitted on, the outputs, and the model's numbers as plain data, never code; evaluating it gives a study |

Time, uncertainty and gradients combine with a run table or any of the
meshes: each saved step of a transient run brings its fields like any
other row, and a field can carry its own standard deviation, quantiles or
derivatives.

## Meshes

| The runs have | Declared as | Fields compare across runs |
|---|---|---|
| [no mesh](https://bijective-systems-org.github.io/gamut/guide/01-run-tables.html) | a table | no fields |
| [one mesh](https://bijective-systems-org.github.io/gamut/guide/02-one-mesh.html) | shared mesh, `per = fixed` | node by node |
| [a family of shapes meshed node for node: one topology, a geometry per member](https://bijective-systems-org.github.io/gamut/guide/03-geometry-families.html) | shared mesh, `per = group:<label>` | node by node |
| [one topology that deforms with every run](https://bijective-systems-org.github.io/gamut/guide/03-geometry-families.html#notes) | shared mesh, `per = run` | node by node |
| [points without cells, such as pressure taps](https://bijective-systems-org.github.io/gamut/concepts/meshes.html) | a point cloud: a shared mesh without cells | point by point |
| [a different mesh per run, or per member of a family, such as a refinement study](https://bijective-systems-org.github.io/gamut/guide/04-changing-meshes.html) | changing mesh, `per = run` or `group:<label>` | no: one run at a time |

A shared mesh says node k is the same point in every run. It stores its
cells once and its coordinates as often as they change, and each field as
one block of runs × nodes (or runs × cells), so one node, one region or a
whole field across every run is a single read. Cells use VTK's cell types
and node order, and mesh labels mark zones and boundary patches.

## What a file declares

Every parameter, array, label and result is declared before the first
run, every quantity with its units. A call that would make the file
invalid is refused, in every language, naming the rule when one applies
(`E7` for units that do not parse). What a file then states, and what
holds it there:

| The file states | Declared and checked by |
|---|---|
| the units of every parameter, array, result and constant, and of the coordinates | required; units that are missing or do not parse are refused (E7) |
| which inputs are design variables, which are operating conditions, and which parameter is time | a role on every parameter and array; Python, MATLAB and Julia write `design` when no role is given |
| where each field lives, at the nodes or at the cells | declared, never guessed from a field's length; a field of another length is refused (E5) |
| how values relate: the spread, a quantile or a derivative of a result, the components of a vector, the rows of one transient run | declared, not inferred from names; a relation that names no result, or a spread in other units than its result, is refused (E12), as is a vector whose parts differ in location or units (E13), or a run group that names no group label (E15) |
| which runs failed, and which results are missing | a `status` label; rows not `converged` are reported (W2), and missing results by row and name (W3) |
| which runs the producer publishes for training and for testing, and the group a fair test holds out whole | a `split` label and the generalization group; a split that puts rows of one member of that group, or of one run, on both sides is reported (W1) |
| whether fields compare node by node | the mesh; a changing mesh makes no such claim, and reads across its runs are refused |
| the range a model was fitted on | bounds, required on every parameter and array of a model file (E16); an input outside them is evaluated with a warning (W4), and `outside` gives each row's distance outside them |
| who wrote the file, when, and from what | `writer`, `created` and a `file_id` in every file; a model file can name the files it was trained on, and an evaluated file names its model file |

`gamut validate` checks a file from anywhere against the
[numbered rules](https://bijective-systems-org.github.io/gamut/reference/specification.html#16-validation)
and reports every rule it finds broken, not only the first, with the
warnings a valid file can carry. For scripts and coding agents,
`gamut info FILE --json` prints a file's names, units, roles, relations,
mesh and models, and `gamut validate FILE --json` its findings, each as one JSON
document whose shape later 2.x releases only add to;
[llms.txt](https://raw.githubusercontent.com/bijective-systems-org/gamut/main/llms.txt)
gives agents the API patterns and the mistakes that are easy to make.

## First file

Install with `python -m pip install bijective-gamut`. This example
declares one input, with its units and role, and one result, with its
units, then writes three runs and reads the result back.

```python
import gamut

# Values at the same position belong to the same run.
alpha = [0.0, 2.0, 4.0]
cl = [0.0, 0.22, 0.44]

with gamut.create(
    "first.gamut",
    writer="example sweep",
    parameters={"alpha": {"units": "degree", "role": "condition"}},
    scalars={"cl": "1"},
) as study:
    study.add_runs({"alpha": alpha, "cl": cl})

with gamut.open("first.gamut") as study:
    lift = study.get_scalar("cl")

print("cl:", " ".join(f"{value:.2f}" for value in lift))
```

```text
cl: 0.00 0.22 0.44
```

[First file](https://bijective-systems-org.github.io/gamut/first-file.html)
shows how to inspect and validate the file and runs the same example in
MATLAB, Julia, C++ and Rust.

For a full study, see the
[capsule aeroheating dataset](https://huggingface.co/datasets/bijective/capsule-aeroheating).

## Performance

<p align="center">
  <img src="https://raw.githubusercontent.com/bijective-systems-org/gamut/main/docs/assets/bench-study.svg" alt="File size and read times of Exodus II, CGNS and PhysicsNeMo-Mesh relative to Gamut, for a triangulated capsule geometry family and an XFOIL airfoil sweep. Every format uses the same mesh within each dataset." width="760">
</p>

Measured with Gamut 1.1 on an Apple M3 in October 2026. On the capsule
family split into triangles, Gamut and compressed Exodus II occupy about
the same space; Gamut's file is smaller than PhysicsNeMo-Mesh's
memory-mapped files and reads one run faster, while PhysicsNeMo-Mesh
writes faster and, on one thread, reads one node across every run faster. On the smaller airfoil sweep, PhysicsNeMo-Mesh reads faster and
Gamut's file is smaller. This capsule family is a separate study from the
dataset above and is not published. The
[benchmarks](https://bijective-systems-org.github.io/gamut/benchmarks.html)
give the full timings, the original quadrilateral results, the workloads
where another format is faster, and
[what the measurements cover](https://bijective-systems-org.github.io/gamut/benchmarks.html#what-these-measurements-cover).

## Install

Every language is a thin layer over one C++ core and its C interface, so
a file written in one reads the same in every other, value for value. The
file is HDF5 laid out as valid netCDF-4, so h5py, xarray, the netCDF tools
and MATLAB's `ncread` also read it without Gamut.

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="https://raw.githubusercontent.com/bijective-systems-org/gamut/main/docs/assets/languages-dark.svg">
    <img src="https://raw.githubusercontent.com/bijective-systems-org/gamut/main/docs/assets/languages.svg" alt="Python (with the command line), MATLAB, Julia, C++, C and Rust each read and write a .gamut file through the C interface of the one C++ core; Fortran is planned." width="760">
  </picture>
</p>

| Language | Install |
|---|---|
| Python 3.11 or later | `pip install bijective-gamut` |
| MATLAB R2023b or later | open `Gamut.mltbx` from the [latest release](https://github.com/bijective-systems-org/gamut/releases/latest) |
| Julia 1.10 or later | `Pkg.add(url="https://github.com/bijective-systems-org/gamut", subdir="julia", rev="v2.3.3")`, with `GAMUT_LIBRARY` at a release's core |
| C++ and C | a release's `gamut-core-<version>-<platform>` archive, or a CMake build and install; then `find_package(gamut)` and include `gamut/gamut.hpp` (C++17) or `gamut/gamut.h` (C) |
| Rust 1.70 or later | `bijective-gamut = { git = "https://github.com/bijective-systems-org/gamut", tag = "v2.3.3" }`, with `GAMUT_LIB_DIR` at a release's core |

In Python, install `bijective-gamut`, then `import gamut`; the PyPI project
named `gamut` is a different package. [Installing](https://bijective-systems-org.github.io/gamut/install.html)
has the details for each language.

## Limits

- **Correspondence is the producer's claim.** That node k is the same
  point in every run comes from whoever made the mesh: a solver run on one
  mesh, a fixed-topology mesher or a morphing tool. The file stores the
  node count and cells once, with a digest of them (`support_id`) that
  tells whether two files share those nodes and cells, but it cannot check what the nodes
  mean: two producers can number one mesh differently.
- **Validation checks form and consistency, not physical truth.** No rule
  checks that a value is physically right or that a unit suits its
  quantity. A units string must parse by the UDUNITS-2 grammar, but its
  names are not looked up; only Python's unit conversion (through pint)
  looks them up.
- **Gamut does not train models.** A model's declared inputs, bounds and
  outputs read without its software; reading its numbers as a model, and
  evaluating it, need the software that owns its type: registered in
  Python or MATLAB, or run by a C or C++ program that answers the core's
  evaluation requests. Every language evaluates the built-in nearest model.
  Bounds are a range per input: an input inside every range may still be
  unlike anything the model was fitted on.
- **Version 1** has no polyhedral cells (export them decomposed), no
  declared tensors (store the components) and no fields as model inputs.
- **One local file.** Not a solver's output or restart format, with no
  object-store or server access; a study larger than memory is read a part
  at a time.
- **HDF5 itself can crash or hang on a damaged or crafted file.** Open a
  file nobody vouches for in a child process with a time limit
  ([files from outside](https://bijective-systems-org.github.io/gamut/security.html)).

## License

[Apache 2.0](https://github.com/bijective-systems-org/gamut/blob/main/LICENSE). Made by [Bijective Systems](https://github.com/bijective-systems-org).
If you use Gamut in published work, please cite it ([CITATION.cff](https://github.com/bijective-systems-org/gamut/blob/main/CITATION.cff)).
[Contributing](https://github.com/bijective-systems-org/gamut/blob/main/CONTRIBUTING.md)
says how to report a bug or propose a change to the format; report a
vulnerability privately, as the
[security policy](https://github.com/bijective-systems-org/gamut/blob/main/.github/SECURITY.md)
says.

Gamut is developed in collaboration with AI coding agents (Claude Code and Codex).
