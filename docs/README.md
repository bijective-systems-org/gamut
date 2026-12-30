# Gamut documentation

Gamut is an open file format for sharing simulation results, experimental
data and models. The files carry the units, labels and relationships
another engineer needs to interpret the values. Python, MATLAB, Julia,
C++, C and Rust use the same core.

<span id="a-study-in-four-languages"></span>
<span id="a-study-in-five-languages"></span>

## Start with one file

- **[Write a study](first-file.md)** with three runs. Read the results
  back, check their units and add a fourth run to a new file.
- **[Inspect a file](inspect.md)** someone sent you. Identify the study
  or model, check the marking and find out where the values belong.

[Installing](install.md) covers all six languages. The command line comes
with the Python package.

[How it works](concepts/README.md) follows a beam test from the engineer
who measured the deflection to the modeler and on to a third engineer
who compares predictions with the measurements.

## Build on the basics

- For a run table, [record a failed run and choose the successful ones](guide/01-run-tables.md).
- For a field, [store values on a mesh and plot one run](guide/02-one-mesh.md).
- For several meshes in one run, or values over frequency,
  [declare each by name](guide/11-several-meshes.md).
- For runs that lack a result or a mesh, [say why](guide/12-missing-values.md).
- For a study [larger than memory](guide/large-studies.md), write and read it
  a part at a time.
- For a fitted model, [compare predictions with measurements](guide/compare.md).

A study is stored in one of two formats, and the same calls serve both.
[Two formats](concepts/formats.md) says which to choose.

Browse [all examples](guide/README.md), [concepts](concepts/README.md),
the [command line](reference/command-line.md) or the
[format specifications](reference/specification.md).

For coding agents, [llms.txt](https://raw.githubusercontent.com/bijective-systems-org/gamut/main/llms.txt)
lists API patterns and documentation links.
