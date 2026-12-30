# Python

The package is `bijective-gamut` on PyPI, imported as `gamut`
([installing](../install.md)). This page is generated from its
docstrings, which `help()` shows in Python. The [guide](../guide/README.md)
includes runnable Python examples. Positions count from 0,
and a refusal raises `GamutError`, with the rule when one applies.
`gamut.create` with `inputs` or `results` writes `gamut/2` by default.
`gamut.FORMAT` still identifies the earlier format, `gamut/1`. Use
`study.format` for an open study and `gamut.__version__` for the version
of the core library in use.

The calls in short:

| To do this | Call |
|---|---|
| Write a study, run by run | `with gamut.create(path, inputs=..., results=..., meshes=...) as study:`, `study.add_run(values, mesh=...)` |
| Write it a column at a time (`gamut/2`) | `gamut.create(path, format="gamut/2", n_rows=n)`, `study.add_mesh`, `add_quantity`, `add_label` |
| Open a study of either format | `gamut.open(path)` |
| Add runs to either format | `with gamut.open(path, "a") as study:`, then `study.add_run(...)` |
| [Resume an interrupted `gamut/2` study](../concepts/formats.md#a-long-sweep) | Open it with `"a"` and check `study.row_ids` before adding runs |
| See what it holds | `print(study)`, `study.names(kind)`, `study.describe(name)` |
| Read values, and why some are missing | `study.values(name, rows=..., nodes=...)`, `study.reasons(name)` |
| Read the mesh of a run | `study.mesh(row=...)` |
| Check a file | `gamut.validate(path)` |

`rows` and `row` are positions, `row_ids` and `row_id` the producer's numbers.

## Files

::: gamut.create

::: gamut.open

## Writing

::: gamut.NewStudy

## Reading

::: gamut.OpenStudy

## Meshes

::: gamut.Mesh

## Checking

::: gamut.validate

::: gamut.Report

::: gamut.Finding

## Models of gamut/1

::: gamut.create_model

::: gamut._models.ModelFile.add_model

::: gamut.evaluate

::: gamut.register_model_type

## Joining studies of the same format

::: gamut.append

## Copies of gamut/1 files

::: gamut.extract

::: gamut.write_copy

## The study {#the-study}

`gamut.open` returns this class for a `gamut/1` file, and so does the earlier
form of `gamut.create`. It has the calls of `OpenStudy`. The others are the
[earlier calls](earlier-calls.md) of `gamut/1`, which remain available through 3.x.

::: gamut.Study

## VTK

A PyVista mesh goes into a study with `add_run(..., mesh=...)` and comes back
with `to_pyvista()` of its mesh. The guide shows both, and
[imports and exports a folder](../guide/10-vtk.md). These
functions refuse with `gamut.vtk.Problems`, which is not a `GamutError`
and lists every problem found in `problems`. A file that Gamut itself
refuses still raises `GamutError`.

::: gamut.vtk.import_folder

::: gamut.vtk.export_study

::: gamut.vtk.from_pyvista

::: gamut.vtk.to_pyvista

::: gamut.vtk.Problems

## The marking notice

::: gamut.set_marking_notice

## Errors and the library

::: gamut.GamutError

::: gamut.library_path

## gamut/2 exchange

`gamut.exchange` has what only `gamut/2` needs: model contracts, requests,
predictions, revisions, late results and correspondences
([the guide](../guide/exchange.md)). `exchange.FORMAT` names the format.
Its study also keeps the calls of 3.0. To write and read a study, use the
calls above, and to move code to them see
[earlier calls](earlier-calls.md#from-gamutexchange-of-30).

**`rows` in these calls, such as `block` and `prepare_request`, are row IDs.** A study
of `gamut.exchange` also has `values`, `reasons` and `mesh`. There they take
`row_ids` and `row_id` and refuse positions, `rows` and `row`.

Open a model with `open_contract` and the study to evaluate with
`open_study`. `Contract.prepare_request` checks the rows you ask for
against the contract. Your application reads the request's inputs,
computes the answers in the units the contract declares and passes them
to `Request.publish`, which writes the prediction with both sources.
`create_revision` adds rows as a new revision, and `add_results` adds results that
arrived later. A `gamut/2` study from `gamut.open` has both. The calls that write a
file take `compression`. For a receiver with Gamut 3.0, `repack` the finished file with
`for_reader="3.0"`.

For a `gamut/2` join, `gamut.append`, `create_revision` and `add_results`
accept `remarks=lines` with a list to receive the comparisons and choices.
[`strict=True`](../guide/09-combining-files.md#check-the-join) stops a join
that needs your judgment. The return values stay the same. The second
value from `create_revision` concerns cleanup after publication.

File, model and result IDs are text (`str`). Row, site, cell and instance
IDs are signed 64-bit integers, passed as `int64` arrays. Except in
`add_mesh` and `add_quantity` with the words of `gamut.create`, arrays must be
plain, aligned, C-contiguous `numpy.ndarray` values with the required
native element type and shape. Nothing is converted or reshaped.

| Error | Raised for |
|---|---|
| `TypeError` | an argument of the wrong Python type or element type, such as `int32` row IDs or a masked array |
| `ValueError` | a value or layout that cannot be passed, such as an array in Fortran order, an integer outside `int64` or text holding a NUL, and use of a released object |
| `ExchangeError`, a kind of `GamutError` | a call the core library refuses, with `rule` (empty when none applies), `path` and `message` |

[`receiver.py`](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/examples/receiver.py)
writes a study and a contract, computes a prediction and reads it back
([run it](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/README.md#use-the-same-contract-from-python)).
The guide has [a model and its prediction](../guide/exchange.md#ask-a-model-for-a-prediction).

::: gamut.exchange.identify

::: gamut.exchange.open_study

::: gamut.exchange.open_contract

::: gamut.exchange.new_study

::: gamut.exchange.repack

::: gamut.exchange.Study

::: gamut.exchange.Contract

::: gamut.exchange.Request

::: gamut.exchange.Answer

::: gamut.exchange.ExchangeError

::: gamut.exchange.safe

::: gamut.exchange.Operation

::: gamut.exchange.Attribution

::: gamut.exchange.Expected

::: gamut.exchange.Added

::: gamut.exchange.Cells

::: gamut.exchange.MovingSupport

::: gamut.exchange.ChangingBlock

::: gamut.exchange.ChangingCells

::: gamut.exchange.MeshLabel

::: gamut.exchange.Correspondence
