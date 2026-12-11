# How it works

A Gamut file holds one parametric study, the runs of a simulation over
its inputs, or the models fitted to such a study. It says what every
number in it is: its name, its units, its role and where it lives, so a
person or a program can tell each number's units, role and place from
the file alone. These pages explain what a file holds
and how it is stored; the
[specification](../reference/specification.md)
defines it exactly, rule by rule.

## The run table

Every file is a table with a row per run. A run is located by its
**parameters**, numbers with units and a role: `design` for the shape of
the thing, `condition` for how it is operated, `time` for a saved step.
An input with a fixed number of values per run, such as a wall
temperature at 200 stations, is an **array**: one unit and one role for
all its values. **Labels** name rather than measure: a status, a solver, the member of a
family; they are stored as a code per row with a table of names.
**Scalars** are results with one value per run, and **constants** hold
one value for the whole study, such as a reference area.

```console
$ gamut info polar.gamut
polar.gamut: table, 18 runs
  parameters  alpha [degree] -2 to 8, mach [1] 0.6 to 0.8
  labels      status (status): 17 converged, 1 failed
  results     cd [1], cl [1]
  constants   reference_area = 12.5 m2
  file        ... KB
```

That is the file of [the first example](../guide/01-run-tables.md). Every
row gets an id when it is written, unique in the file and never reused;
runs extracted to another file keep their ids, so a run can be traced
back to the study it came from. Units are
required on every number. A result a run does not have, as for the
failed run here, is NaN; parameters, arrays and labels are never missing.

| Word | Means |
|---|---|
| run | one simulation; a row of the run table (a transient run has a row per saved step) |
| parameter | an input that places a run in the study: a design variable, an operating condition, a time |
| array | an input with a fixed number of values per run, such as a profile, with no mesh |
| label | a value that names rather than measures: a status, a geometry's name, a solver |
| scalar | a result with one number per run, such as a lift coefficient |
| constant | one number for the whole study, such as a reference area |
| mesh | nodes, and optionally cells, that fields live on |
| field | a result with one number per node, or per cell, in every run |
| mesh label | an integer per node or cell that describes the mesh: a zone, a boundary patch |

## Beyond the table

A study with fields adds a mesh. When every run uses the same mesh, node
k is the same point in every run, and a field is stored as one block of
runs × nodes ([meshes and fields](meshes.md)). A **model file** holds no
runs: it holds models fitted to a study and the inputs and results they
serve, and evaluating it gives an ordinary study ([models](models.md)).
The kinds of study, and how a file holds each:

| A study with | A file holds it as | Example |
|---|---|---|
| inputs and results per run, no mesh | the run table | [run tables](../guide/01-run-tables.md) |
| transient runs | a row per saved step, a `time` parameter and a group label naming each row's run | [time series](../guide/05-time-series.md) |
| fields on one mesh | a shared mesh, `per = fixed` | [one mesh](../guide/02-one-mesh.md) |
| a family of shapes meshed with one topology | a shared mesh, `per = group:<label>`: one geometry per member | [geometry families](../guide/03-geometry-families.md) |
| one topology that deforms with every run | a shared mesh, `per = run` | [geometry families](../guide/03-geometry-families.md#notes) |
| a different mesh per run, or per member of a family | a changing mesh, which claims no correspondence between them | [changing meshes](../guide/04-changing-meshes.md) |
| a spread, quantiles or derivatives of a result | results that name the result they describe | [uncertainty and gradients](../guide/06-uncertainty-and-gradients.md) |
| a fitted model | a model file | [models](../guide/07-models.md) |

Time, uncertainty and derivatives combine with the run table or any
mesh.

## Why it is shaped this way

**One file per study.** The runs, their inputs, their results, the mesh
and what each number means travel together, so a study can be sent,
archived or cited as one thing.

**Declared, not guessed.** A file is created with every name declared up
front, with its units and its role, and nothing is inferred later from
the values. Names are unique in a file, so every call takes a bare name.

**Read by programs as well as people.** Every number carries its units
and where it lives, every input its role, and a standard deviation,
quantile or derivative names the result it describes; a run's status and
a published split are labels with the roles `status` and `split`. A
script or a coding agent reads what a number is from the file rather
than from file names and separate notes: `gamut info --json` gives it
the declarations, and `gamut validate --json` the findings, each with
its rule. A name carries no definition: what `cp` means is the
producer's word.

**A field on a shared mesh is one array.** Runs that share a mesh store
it once, and each field as runs × nodes, so one run, one region of every
run, or one node across thousands of runs is a single read, and a model
trains on the array as it is.

**Other tools read it.** The file is HDF5 laid out as netCDF-4, so h5py,
xarray, the netCDF tools and MATLAB's `ncread` read it without this
package ([the file underneath](the-file.md)).

**Models are data.** A model file stores a model's numbers, never code.
The software that owns a model's type runs it; the built-in nearest-run
model runs in every language.

**Checked when written.** Every rule is numbered. A writer refuses input
that would break an error rule, naming the rule (`E7` for units that do
not parse), so a person or a coding agent writing a file meets the error
at the call that made it. What a warning describes, such as a failed
run, is written as given, and `gamut validate` reports every finding at
once ([rules and validation](validation.md)).
