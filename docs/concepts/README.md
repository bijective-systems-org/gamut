# How it works

A study is one file with many runs. Each row describes a run at one set of
inputs. A model file describes one or more models and the inputs they
accept. The [specification](../reference/specification.md) defines both.

There are two formats, `gamut/1` and `gamut/2`.
[Two formats](formats.md) says how they differ and which to choose. These
pages describe `gamut/1` and say where `gamut/2`, the default for new
studies, differs.

## The run table

A study is a table with a row per run. Its **inputs** place a run in the
study. Each has units and says its role: `design` for what is built, `time` for a saved
step, and `condition` for everything else that is set for the run, such as a speed, a
mesh size or a seed. An input can
have a fixed number of values per run, such as a wall temperature at 200
stations. **Labels** name rather than measure: a status, a solver, the
member of a family. They are stored as a code per row with a table of names.
**Results** have one value per run or, on a mesh, one per node or cell.
**Constants** hold one value for the whole study, such as a reference area.

```console
$ gamut info polar.gamut
Study 'polar.gamut' (gamut/2, version 3.1)
  rows       18, IDs 0, 1, 2, 3, ...
  inputs     mach            1       one per row, condition
             alpha           degree  one per row, condition
  results    cl              1       one per row
             cd              1       one per row
  labels     status                  one per row, status: converged and failed
  constants  reference_area  m2      12.5
  title      Wing A polar
  source     example sweep
  also       missing values in cl and cd
  identity   ... revision 1
  made       ... with Gamut ...
  marking    none declared
  checked    what the file declares; gamut validate checks every value
```

That is the file of [the first example](../guide/01-run-tables.md). Every
row has an ID, unique in the file and never reused, so a run can be traced
after it is copied to another file. In `gamut/1` the IDs count from 0. In
`gamut/2` they can be your own run numbers. An ID is a name. A position says
where a row stands, counted from 0 in Python. `rows=` takes positions and
`row_ids=` takes IDs.

Units are required on every input, result and constant. A result that a run
does not have, as for the failed run here, is NaN, and `gamut/2` keeps
[the reason](../guide/12-missing-values.md) beside it. Inputs and labels are
never missing.

| Word | Means |
|---|---|
| run | one simulation; a row of the run table (a transient run has a row per saved step) |
| input | what places a run in the study: what is built, a condition that is set for it, a time |
| result | what a run gave: one number, or one per node or cell of a mesh |
| field | a result on a mesh |
| label | a value that names rather than measures: a status, a geometry's name, a solver |
| constant | one number for the whole study, such as a reference area |
| mesh | points, and optionally cells, that fields live on |
| node | a point of a mesh, where a field has a value |
| mesh label | a name or whole number per node or cell that describes the mesh: a zone, a boundary patch |

The `gamut/1` specification and the [earlier calls](../reference/earlier-calls.md)
say *parameter* for an input with one value, *array* for an input with
several, and *scalar* for a result with one value per run.

## Beyond the table

A study with fields adds a mesh. When every run uses the same mesh, the
producer declares that node k is the same point in every run, and a field
is stored as one block of
runs × nodes ([meshes and fields](meshes.md)). A **model file** holds no
runs: it holds models fitted to a study and the inputs and results they
serve, and evaluating it gives an ordinary study ([models](models.md)).
A `gamut/2` study can have several meshes, and quantities over named axes
such as frequency ([several meshes](../guide/11-several-meshes.md)).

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
