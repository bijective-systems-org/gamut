# Python

The package is `bijective-gamut` on PyPI, imported as `gamut`
([installing](../install.md)). This page is generated from its
docstrings, which `help()` shows in Python, and every
[example](../guide/README.md) has a Python tab. Positions count from 0,
and a refusal raises `GamutError` naming the rule. `gamut.FORMAT` is the
format the package writes, `gamut/1`, and `gamut.__version__` the
package's own version.

## Files

::: gamut.create

::: gamut.open

::: gamut.create_model

## The study

::: gamut.Study

## Models

::: gamut.evaluate

::: gamut.register_model_type

## Copies

::: gamut.append

::: gamut.extract

::: gamut.write_copy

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
predictions. It comes with a package installed from the 3.0.0 candidate
([installing](../install.md)), and `exchange.FORMAT` names the format,
`gamut/2`. The functions above keep `gamut/1`.

Open a model with `open_contract` and the study to evaluate with
`open_study`. `Contract.prepare_request` checks the rows you ask for
against the contract. Your application reads the request's inputs,
computes the answers in the units the contract declares and passes them
to `Request.publish`, which writes the prediction with both sources.
`Study.create_revision` adds rows as a new revision. Arrays must be plain
`numpy.ndarray` values of the exact element type and shape, and IDs are
int64. A refusal raises `ExchangeError` naming the rule.
[Exchanging studies and models](../guide/exchange.md) walks through a
request.

::: gamut.exchange.identify

::: gamut.exchange.open_study

::: gamut.exchange.open_contract

::: gamut.exchange.new_study

::: gamut.exchange.Study

::: gamut.exchange.Contract

::: gamut.exchange.Request

::: gamut.exchange.Answer

::: gamut.exchange.ExchangeError
