# Gamut documentation

Gamut stores engineering studies and fitted models in `.gamut` files.
Study data carries its column names, units and roles. A study can also
include meshes and fields. Libraries for Python, MATLAB, Julia, C, C++
and Rust read and write the same format.

<span id="a-study-in-four-languages"></span>
<span id="a-study-in-five-languages"></span>

**[Start here](first-file.md)** to write three runs, read them back and
check what's inside the file.

- [Choose a format](guide/exchange.md) for a coupled study, an array
  without a mesh or a prediction that names its model and query.
- [Examples](guide/README.md) add run status, meshes, time series and
  models to the basic workflow.
- [How it works](concepts/README.md) describes how a file represents a
  study or model.
- [Reference](reference/command-line.md) covers commands, language APIs
  and the [format specification](reference/specification.md).
- [Installing](install.md) covers every language and platform.

For coding agents, [llms.txt](https://raw.githubusercontent.com/bijective-systems-org/gamut/main/llms.txt)
lists API patterns and documentation links.
