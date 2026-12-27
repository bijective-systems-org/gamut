# Gamut documentation

Gamut stores the inputs and results of an engineering study together.
A reader can tell which pressure belongs to a mesh cell, which run
failed, or which model a prediction names. Python, MATLAB, Julia, C++,
C and Rust use the same core.

<span id="a-study-in-four-languages"></span>
<span id="a-study-in-five-languages"></span>

## Start with one file

- **[Write a study](first-file.md)** with three runs. Read the results
  back, check their units and add a fourth run to a new file.
- **[Inspect a file](inspect.md)** someone sent you. Identify the study
  or model, check the marking and find out where the values belong.

[Installing](install.md) covers all six languages. The command line comes
with the Python package.

## Build on the basics

For a run table, [record a failed run and select the successful ones](guide/01-run-tables.md).
For a field, [place values on nodes or cells](guide/02-one-mesh.md).
These examples use `gamut/1`, which also supports appending runs,
selecting them by a condition and reading parts of a large field.

For [several supports in one run](guide/exchange.md), use `gamut/2`.
Start with a wing mesh, a set of probes and a frequency axis. Then
[exchange a model or a prediction](guide/exchange.md#exchange-a-model-or-a-prediction).
A study [larger than memory](guide/large-studies.md) is written and read a
part at a time.

Browse [all examples](guide/README.md), [concepts](concepts/README.md),
the [command line](reference/command-line.md) or the
[format specifications](reference/specification.md).

For coding agents, [llms.txt](https://raw.githubusercontent.com/bijective-systems-org/gamut/main/llms.txt)
lists API patterns and documentation links.
