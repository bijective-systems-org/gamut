# Gamut documentation

Gamut is an open file format for the runs of a parametric simulation
study (many runs of one setup over a design of parameters), steady or
transient, and for the models fitted to them. Each file says what every
quantity in it is (its name, units, role and where it lives), so a person
or a coding agent reads that from the file. The writer refuses a call that
would make the file invalid, so a mistake surfaces while the file is
written, not when someone else opens it. Python, MATLAB, Julia, C++, C and
Rust read and write it through one core.

<span id="a-study-in-four-languages"></span>
<span id="a-study-in-five-languages"></span>

**[Start here](first-file.md)** to write three runs, read them back and
check what's inside the file.

## What a file holds

| A file holds | Stored as |
|---|---|
| [Runs of a parametric study](guide/01-run-tables.md) | a row per run: inputs, as parameters (design variables, operating conditions) and arrays (such as an imposed wall temperature profile), and results, all with units; labels such as the run's status |
| [Time series](guide/05-time-series.md) | a row per saved step, with time as a parameter and a group label naming each row's run; runs may differ in length |
| [Fields](guide/02-one-mesh.md) | a value per node or per cell in every run, on one of the meshes below; a vector is one field per component, declared as one vector |
| [Uncertainty and gradients](guide/06-uncertainty-and-gradients.md) | a standard deviation, quantiles, or a derivative with respect to a parameter or to node position, each a result that names the result it describes |
| [Published splits](guide/03-geometry-families.md) | a label marking training and test runs, and the group a fair test holds out whole, such as each shape of a family |
| [Fitted models](guide/07-models.md) | a model file: the inputs with the bounds the model was fitted on, the outputs, and the model's numbers as plain data, never code; evaluating it gives a study |

Time, uncertainty and gradients combine with a run table or any of the
meshes: each saved step of a transient run brings its fields like any
other row, and a field can carry its own standard deviation, quantiles or
derivatives.

## Meshes

| The runs have | Declared as | Fields compare across runs |
|---|---|---|
| [no mesh](guide/01-run-tables.md) | a table | no fields |
| [one mesh](guide/02-one-mesh.md) | shared mesh, `per = fixed` | node by node |
| [a family of shapes meshed node for node: one topology, a geometry per member](guide/03-geometry-families.md) | shared mesh, `per = group:<label>` | node by node |
| [one topology that deforms with every run](guide/03-geometry-families.md#notes) | shared mesh, `per = run` | node by node |
| [points without cells, such as pressure taps](concepts/meshes.md) | a point cloud: a shared mesh without cells | point by point |
| [a different mesh per run, or per member of a family, such as a refinement study](guide/04-changing-meshes.md) | changing mesh, `per = run` or `group:<label>` | no: one run at a time |

A shared mesh says node k is the same point in every run. It stores its
cells once and its coordinates as often as they change, and each field as
one block of runs × nodes (or runs × cells), so one node, one region or a
whole field across every run is a single read
([meshes and fields](concepts/meshes.md)).

## What a file declares

Every parameter, array, label and result is declared before the first
run, every quantity with its units. A call that would make the file
invalid is refused, in every language, naming the rule when one applies.
A file then states:

- the units of every parameter, array, result and constant, and of the
  coordinates (E7), and the role of every input: a
  `design` variable, an operating `condition`, a `time`;
- where each field lives, at the nodes or at the cells;
- which runs are fit to use, a published train/test split, and the group
  a fair test holds out whole;
- what a standard deviation, a quantile or a derivative describes (E12);
- the bounds of an input, which in a model file are the model's domain
  (E16);
- whether node k is the same point in every run: a shared mesh says so,
  and a changing mesh makes no such claim.

`gamut validate` reports every rule it finds broken, not only the first,
with the warnings a valid file can carry, such as runs that failed (W2)
or a published split that puts rows of one member of the generalization
group on both sides (W1)
([rules and validation](concepts/validation.md)).

## For coding agents

- [llms.txt](https://raw.githubusercontent.com/bijective-systems-org/gamut/main/llms.txt)
  gives the API patterns, the mistakes that are easy to make, and links
  to the pages of this documentation, as plain text.
- `gamut info FILE --json` gives what a file holds, with roles, units,
  bounds and relations, and `gamut validate FILE --json` every finding of
  validation, each as one JSON document whose shape later 2.x releases only
  add to ([for scripts](reference/command-line.md#for-scripts)).
- `gamut build DOC.json -o FILE` writes a study from a JSON document of
  declarations and a CSV of runs; `gamut build --example` prints a
  complete document ([building a file](reference/command-line.md#building-a-file)).
- In every language a refusal names the rule it enforces when one
  applies, `E7` for units that do not parse; the [specification](reference/specification.md#16-validation)
  numbers every rule.
- In Python, `help(gamut)` opens on the whole pattern of writing and
  reading a study, and `help(gamut.create)` lists every declaration.

## Limits

- Validation checks form and consistency, not physical truth: a wrong
  unit that parses passes, and that node k is the same point in every run
  is the producer's claim, which the file records and cannot check
  ([meshes and fields](concepts/meshes.md#the-shared-mesh)).
- Gamut does not train models, and holds no solver state. Evaluating a
  model of any type but the built-in nearest model needs the software
  that owns that type, registered in Python or MATLAB or run by a C or C++
  program that answers the core's evaluation requests
  ([models](concepts/models.md)).
- HDF5 itself can crash or hang on a damaged or crafted file: open a file
  nobody vouches for in a child process with a time limit
  ([files from outside](security.md)).
- [What it does not do](comparison.md#what-it-does-not-do) lists the rest,
  among them what version 1 leaves out.

## The rest of the documentation

- [Examples](guide/README.md) take one kind of study per page: a
  runnable program in several languages, and what it prints.
- [How it works](concepts/README.md) describes how a file represents a
  study or model, and why.
- [Reference](reference/command-line.md) covers the command line, each
  language's calls and the [format specification](reference/specification.md).
- [Installing](install.md) covers every language and platform.
- [How it compares](comparison.md) sets Gamut beside VTK, CGNS, Exodus II,
  PhysicsNeMo-Mesh, netCDF-CF, Zarr, PLAID and others, and the
  [benchmarks](benchmarks.md) measure size and read time.
