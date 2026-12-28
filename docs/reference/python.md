# Python

The package is `bijective-gamut` on PyPI, imported as `gamut`
([installing](../install.md)). This page is generated from its
docstrings, which `help()` shows in Python. The [guide](../guide/README.md)
includes runnable Python examples. Positions count from 0,
and a refusal raises `GamutError`, with the rule when one applies.
`gamut.FORMAT` is the format these functions write, `gamut/1`, and
`gamut.__version__` the version of the core library in use.

## Files

::: gamut.create

::: gamut.open

::: gamut.create_model

## The study

::: gamut.Study

## Models

::: gamut.evaluate

::: gamut.register_model_type

::: gamut._models.ModelFile.add_model

## Copies

::: gamut.append

::: gamut.extract

::: gamut.write_copy

## VTK

The guide [imports and exports a folder](../guide/10-vtk.md). These
functions refuse with `gamut.vtk.Problems`, which is not a `GamutError`
and lists every problem found in `problems`. A file that Gamut itself
refuses still raises `GamutError`.

::: gamut.vtk.import_folder

::: gamut.vtk.export_study

::: gamut.vtk.from_pyvista

::: gamut.vtk.to_pyvista

::: gamut.vtk.Problems

## Checking

::: gamut.validate

::: gamut.Report

::: gamut.Finding

## The marking notice

::: gamut.set_marking_notice

## Errors and the library

::: gamut.GamutError

::: gamut.library_path

## gamut/2 exchange

`gamut.exchange` reads and writes `gamut/2` studies, model contracts and
predictions. The package has it from version 3.0.0 on
([installing](../install.md)), and `exchange.FORMAT` names the format,
`gamut/2`. The functions above keep `gamut/1`.

Open a model with `open_contract` and the study to evaluate with
`open_study`. `Contract.prepare_request` checks the rows you ask for
against the contract. Your application reads the request's inputs,
computes the answers in the units the contract declares and passes them
to `Request.publish`, which writes the prediction with both sources.
`Study.create_revision` adds rows as a new revision, and
`Study.add_results` adds results that arrived later. For a study
[larger than memory](../guide/large-studies.md), build it with
`new_study(path)`. `open_study` leaves the values in the file and checks each
before it returns it. `check="all"` checks and loads everything first. The
calls that write a
file take `for_reader="3.0"` for a receiver with Gamut 3.0, and
`compression` and `shuffle`.

File, model and result IDs are text (`str`). Row, site, cell and instance
IDs are signed 64-bit integers, passed as `int64` arrays. Arrays must be
plain, aligned, C-contiguous `numpy.ndarray` values with the required
native element type and shape. Nothing is converted or reshaped.

| Error | Raised for |
|---|---|
| `TypeError` | an argument of the wrong Python type or element type, such as `int32` row IDs or a masked array |
| `ValueError` | a value or layout that cannot be passed, such as an array in Fortran order, an integer outside `int64` or text holding a NUL, and use of a released object |
| `ExchangeError` | a call the core library refuses, with `rule` (empty when none applies), `path` and `message` |

[`receiver.py`](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/examples/receiver.py)
writes a study and a contract, computes a prediction and reads it back
([run it](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/README.md#use-the-same-contract-from-python)).
The guide [writes and reads a study](../guide/exchange.md#write-two-runs)
and describes
[model contracts and predictions](../guide/exchange.md#exchange-a-model-or-a-prediction).

::: gamut.exchange.identify

::: gamut.exchange.open_study

::: gamut.exchange.open_contract

::: gamut.exchange.new_runs

::: gamut.exchange.Runs

::: gamut.exchange.new_study

::: gamut.exchange.repack

::: gamut.exchange.set_for_reader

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

::: gamut.exchange.Geometry

::: gamut.exchange.Cells

::: gamut.exchange.MovingSupport

::: gamut.exchange.PositionFieldSupport

::: gamut.exchange.ChangingBlock

::: gamut.exchange.ChangingCells

::: gamut.exchange.MeshLabel

::: gamut.exchange.Correspondence
