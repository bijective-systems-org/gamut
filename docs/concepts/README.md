# How it works

A `gamut/1` data file records one study. Each row describes a run at
one set of inputs. A model file describes one or more models and the
inputs they accept. The [specification](../reference/specification.md)
defines both kinds of file.

These pages describe `gamut/1`, the default format. Gamut 3 also reads and writes `gamut/2`, through separate
interfaces, to exchange studies, model contracts and predictions between
applications. A `gamut/2` file holds a study or a model contract, and a
prediction is a study.
[Exchanging studies](../guide/exchange.md) describes the format.

## The run table

A study is a table with a row per run. A run is located by its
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
  file        ... kB
```

That is the file of [the first example](../guide/01-run-tables.md). Every
row gets an id when it is written, unique in the file and never reused,
so a run can be traced after it is copied to another file. Units are
required on every parameter, array, result and constant. A result a run does not have, as for the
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

A study with fields adds a mesh. When every run uses the same mesh, the
producer declares that node k is the same point in every run, and a field
is stored as one block of
runs × nodes ([meshes and fields](meshes.md)). A **model file** holds no
runs: it holds models fitted to a study and the inputs and results they
serve, and evaluating it gives an ordinary study ([models](models.md)).

## Why it is shaped this way

**One file per study.** The runs, their inputs, their results, the mesh
and what each number means travel together, so a study can be sent,
archived or cited as one thing.

**Declared, not guessed.** A file is created with every name declared up
front, with its units and its role, and nothing is inferred later from
the values. Names are unique in a file, so every call takes a bare name.

**A field on a shared mesh is one array.** Runs that share a mesh store
it once, and each field as runs × nodes, so one run, one region of every
run, or one node across thousands of runs is a single read, and a model
trains on the array as it is.

**Other tools read it.** The file is HDF5 laid out as netCDF-4, so h5py,
xarray, the netCDF tools and MATLAB's `ncread` read it without this
package ([the file underneath](the-file.md)).

**Models are data.** A model file stores a model's numbers, never code.
You can inspect them in any language. To make predictions, your
application supplies the software for the model's type.

**Checked when written.** Every rule is numbered. A writer refuses input
that would break one, naming the rule. `gamut validate` reports the
findings for a `gamut/1` file together, and the first refusal for a
`gamut/2` file ([rules and validation](validation.md)).
