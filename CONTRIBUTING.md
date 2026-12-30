# Contributing

The [specification](SPEC.md) and the [corpus](corpus) define `gamut/1`.
The [`gamut/2` specification](formats/gamut2/SPEC.md) and its tests
define `gamut/2`. The C++ core implements them once; Python, MATLAB, Julia, Rust and
the C++ header are thin layers over its C interface. A change of behavior starts from the
specification and its tests, never from one language.

## A bug

Describe what happened and what you expected, with the smallest file or
script that shows it, and the output of `gamut --version`. A fix comes
with a test at the layer that owns the problem: the core's tests for the
core, the language's tests for its layer, the corpus for anything every
language must agree on.

## A change to the format

Open an issue first, with:

1. a real study or workflow that the format cannot hold today;
2. the meaning proposed, and what readers that do not know it will do;
3. whether it is an addition within version 1 (SPEC.md section 17: a
   reader that does not know it ignores it and goes on, and the validator
   reports W5) or needs a new
   major version;
4. the corpus cases that pin it.

The specification, the corpus and the core change together. A change to
`gamut/2` names the section of its specification and the core's tests
that pin it. Something that version 3.0 cannot say needs a newer version of the
format, as section 1.2 of its specification describes.

## Building and running the checks

The core needs CMake 3.16 or later, a C++17 compiler and HDF5 1.14 or
later (or `tools/build_deps.sh`, which needs CMake 3.26 or later, and
`-DGAMUT_STATIC_HDF5=ON`, as in [installing](docs/install.md)). From the top of a checkout:

```bash
cmake -S . -B build -DHDF5_ROOT=/path/to/hdf5
cmake --build build -j2
./build/core_unit_tests && ./build/core_writer_reader_tests
(cd build && ./header_tests)
```

The library is named for its major version: `build/libgamut3.so`
(`libgamut3.dylib` on macOS, `gamut3.dll` on Windows). Python and Julia
load only a core whose `gamut_version` has that major version, and
`build_mex` takes only a library of that name.

Every build includes `gamut/2`. To run all of the core's tests, including
the `gamut/2` tests and examples, use
`(cd build && ctest --output-on-failure)`. CMake adds the Python tests
only when it finds Python 3.11 or later with NumPy, and the migration and
netCDF checks only with h5py and netCDF4, so install those before
configuring. See [the `gamut/2` tests](formats/gamut2/README.md#running-the-examples-as-tests)
and [the receivers](formats/gamut2/examples/README.md#run-the-duct-receiver-in-five-languages),
which exchange files across languages.

For a change to the `gamut/2` writer, keep a separate build of the
original 3.0.0 release. Compare values and declarations with that reader.
For example, run this from the newer checkout with `first` set to the
absolute path of the 3.0.0 checkout and `output` to a new directory.

```bash
./build/exchange_receiver "$output"
python "$first/formats/gamut2/tests/receivers.py" \
    "$first/build/libgamut3.so" "$first/build/exchange_receiver" "$output"
```

Use the library name for your platform. The second command uses the
original Python binding, core and expected results. It covers the duct
study, contract and prediction. Include a file exercising the specific
feature you changed in the compatibility check.

Python finds the core in `build/` when run from the checkout:

```bash
pip install numpy pytest h5py xarray netCDF4 pyvista pandas
cd python && python -m pytest -q tests
```

The tests include `gamut.exchange`. They also run every script in
`examples/`, check that each page of
`docs/guide/` quotes its example and shows what it prints, run the
command-line page's sessions, and build the C and C++ examples. Change an example
and its page together.

Julia's tests, which include `GamutFile.Exchange`, and the corpus from
Python and Julia (the Julia check needs the JSON package in its
environment):

```bash
julia --project=julia -e 'include("julia/test/runtests.jl")'
python corpus/generate.py /tmp/corpus
GAMUT_LIBRARY=build/libgamut3.so python corpus/check.py /tmp/corpus
julia --project=<an environment with JSON and GamutFile> julia/test/check_corpus.jl /tmp/corpus
```

Rust's tests, which include `gamut::exchange`, the corpus from Rust, and
the check that `bijective-gamut-sys` matches the C headers, from `rust/`
with the core built in `build/` (`_pages.py rust FOLDER` checks the
examples' output against their pages, as for MATLAB and Julia):

```bash
GAMUT_LIB_DIR=$PWD/../build GAMUT_CORPUS=/tmp/corpus cargo test
GAMUT_LIB_DIR=$PWD/../build cargo run --example run_table
python gamut-sys/generate.py --check
python gamut-sys/test_generate.py
```

In MATLAB, from `matlab/`: `build_mex`, then `run_tests`, then
`corpus='/tmp/corpus'; run('tests/check_corpus.m')`. `build_mex` builds
both gateways, `gamut_mex` and `gamutexchange_mex`, in `matlab/`.
`run_tests` also
evaluates the model `examples/07_models.py` writes when the environment
variable `MODEL_FILES` names the folder that script ran in; the Julia
example `examples/julia/models.jl` runs in such a folder too.
`package_toolbox('Gamut.mltbx')` packages the gateways built there as the
toolbox, and `tests/check_toolbox.m` installs it in a clean session and
runs an example with it. `bash tools/build_core.sh PREFIX DEPS` installs
the core as a release carries it, with its headers, CMake package and
licenses.

MATLAB's `gamut/2` tests run in a new session from the top of the
checkout, after `build_mex`, with
`addpath('matlab', 'formats/gamut2/matlab/tests'); run_tests`.
Given a folder the C++ receiver wrote, `run_tests(FOLDER)` also reads its
files.

`tools/damaged_files.py` measures how readers meet damaged files, and
`bench/` holds the benchmarks (`bench/figures.py` rebuilds the benchmark
page's tables and figures from `bench/results/`).

## Style

Code reads like the code around it: plain names, few comments, each
saying why. Messages say what is wrong and what to do, with the rule
(`E7`) when one applies. Documentation is short and tested where it can
be.

## The documentation site

`docs/` reads on GitHub as it is. `mkdocs build` (with
`pip install "mkdocs-material==9.6.*"`) turns it into a site whose
examples in several languages are tabs: a `/// tab | Python` ... `///`
block per language around a fenced block, which on GitHub reads as a line
of text above the code. Choosing a language in one set of tabs switches
every set. Each block is still quoted from `examples/` and tested.
