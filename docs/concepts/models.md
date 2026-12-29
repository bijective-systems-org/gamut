# Models

A model file holds the model's interface and any stored parameters. It has
no runs. In both formats an application supplies the evaluator. To follow
a `gamut/2` model from an experiment to a prediction, start with
[Comparing a model with measurements](../guide/compare.md).

## Model files in gamut/1

In `gamut/1`, a model file declares the inputs, their bounds, labels,
constants and the mesh for any fields. Each result names the model
and the output that computes it.

```console
$ gamut info lift_model.gamut
Model 'lift_model.gamut' (gamut/1)
  rows        none; evaluate computes the results for the inputs given
  inputs      alpha  degree  one per row, condition from 0 to 10
  results     cl     1       one per row
  model       fit: example.polynomial reading alpha
  trained on...
  file        ... kB
```

That is the quadratic fitted in [the models example](../guide/07-models.md),
recording the study it was trained on by that file's id.

## A model is numbers, not code

A model has a type, naming the software that runs it; its inputs; and
its own numbers, stored as plain arrays and values. The format
standardizes the interface, never the internals: the software that
owns a type interprets its numbers, and a file never holds executable code.
Opening a model file from someone else runs nothing.

A type is registered with the library as three operations: **load**, from
the stored numbers to a working model; **call**, from a table of inputs
to the outputs asked for, with their standard deviations, quantiles and
derivatives when asked; and **save**, back to numbers. Python and MATLAB
register classes. Julia registers a loader. Rust takes an evaluator
at the call site. C and C++ programs answer each request themselves
through the [C functions](../reference/c-and-cpp.md).

## Evaluating

Evaluating a model file on a table of inputs gives a data file with a row
per input: the inputs and labels, the constants, the mesh,
and every result filled by its model. It is an ordinary study, read with
the same calls as any other, and it records the model file it came from.

An input outside the range a model was fitted on is evaluated, with a
warning (W4); refusing it is the caller's choice. The answer keeps the
model's bounds on its inputs, so `outside` can say which rows lie
outside them and by how much. The bounds are a box, a range per input
and per value of an array: an input inside every range may still be
unlike anything the model was fitted on, and the bounds do not say so.

## Sharing a model

Send the model file to share its interface and numbers. To let someone
run it, also identify the software that understands the type and the
version you used. To share predictions with someone who lacks that
software, send the evaluated data file.

The [model example](../guide/07-models.md) writes one set of coefficients
in Python and uses them in several languages. Each program supplies the
calculation.

## Model contracts in gamut/2

A `gamut/2` model contract also holds a model's type, inputs and numbers,
never code. Its inputs can be scalars, arrays, categories and fields. A model
can also take or
[compute a shape](../guide/exchange.md#ask-a-model-for-a-prediction).
An application prepares a request for chosen rows of a
study, computes the answers, and the core checks them against the
contract and publishes a prediction. The prediction records the model and
study the application declares it came from. The calls are
in `gamut.exchange` ([models and predictions](../guide/exchange.md)).
