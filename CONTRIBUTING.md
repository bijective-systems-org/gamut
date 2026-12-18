# Contributing

The [specification](SPEC.md) and the [corpus](corpus) define Gamut. The
C++ core in `src/` implements them once; Python, MATLAB, Julia, Rust and
the C++ header are thin layers over its C interface. A change of behavior starts from the
specification and the corpus, never from one language.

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

The specification, the corpus and the core change together.

## Building and running the checks

The core needs CMake 3.16 or later, a C++17 compiler and HDF5 1.14 or
later (or `tools/build_deps.sh`, which needs CMake 3.26 or later, and
`-DGAMUT_STATIC_HDF5=ON`, as in [installing](docs/install.md)). CI builds
with the HDF5 2.2.0 that `tools/build_deps.sh` builds. From the top of a checkout:

```bash
cmake -S . -B build -DHDF5_ROOT=/path/to/hdf5
cmake --build build -j2
./build/core_unit_tests && ./build/core_writer_reader_tests
(cd build && ./header_tests)
```

CI also runs the three programs built with the address and
undefined-behavior sanitizers, and on Linux checks that only the C
interface leaves the library: the `nm` line prints nothing. (CI first
lowers `vm.mmap_rnd_bits` to 28, since its kernel's default stops ASan.)

```bash
cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug -DGAMUT_SANITIZE=ON -DHDF5_ROOT=/path/to/hdf5
cmake --build build-asan -j2
./build-asan/core_unit_tests && ./build-asan/core_writer_reader_tests
(cd build-asan && ./header_tests)
nm -D --defined-only build/libgamut.so | awk '{print $3}' | grep -v '^gamut_'
```

On Linux, `tests/two_hdf5_linux.sh` builds HDF5 2.2.0 and the core
twice, linked to a shared HDF5 and with HDF5 linked in, and runs the
Python suite and the corpus with another HDF5 in the process (h5py's, or
one preloaded as a host program such as MATLAB holds one); it passes when
the core with HDF5 linked in does. Its first lines list what it needs,
and CI runs it on pushes to `main`:

```bash
WORK=/tmp/two-hdf5 PYTHON=python3 bash tests/two_hdf5_linux.sh
```

Python finds the core in `build/` when run from the checkout:

```bash
pip install numpy pytest h5py pint xarray netCDF4 pyvista pandas
cd python && python -m pytest -q tests
```

The tests also run every script in `examples/`, check that each page of
`docs/guide/` quotes its example and shows what it prints, run the
command-line page's sessions, and build the C example. Change an example
and its page together.

Julia's tests, and the corpus from Python and Julia (the Julia check needs
the JSON package in its environment):

```bash
julia --project=julia -e 'include("julia/test/runtests.jl")'
python corpus/generate.py /tmp/corpus
GAMUT_LIBRARY=build/libgamut.so python corpus/check.py /tmp/corpus
julia --project=<an environment with JSON and GamutFile> julia/test/check_corpus.jl /tmp/corpus
```

Rust's tests, the corpus from Rust, clippy, and the check that
`bijective-gamut-sys` declares what `gamut.h` does, from `rust/` with the
core built in `build/` (`python ../python/tests/_pages.py rust FOLDER`
checks the examples' output against their pages, as for MATLAB and
Julia):

```bash
GAMUT_LIB_DIR=$PWD/../build GAMUT_CORPUS=/tmp/corpus cargo test
GAMUT_LIB_DIR=$PWD/../build cargo clippy --all-targets -- -D warnings
GAMUT_LIB_DIR=$PWD/../build cargo run --example run_table
python gamut-sys/generate.py --check
```

In MATLAB, from `matlab/`: `build_mex`, then `addpath tests; run_tests`, then
`corpus='/tmp/corpus'; run('tests/check_corpus.m')`. `run_tests` also
evaluates the model `examples/07_models.py` writes when the environment
variable `MODEL_FILES` names the folder that script ran in; the Julia
example `examples/julia/nearest.jl` runs in such a folder too.
`package_toolbox('Gamut.mltbx')` packages the gateways built there as the
toolbox, and `tests/check_toolbox.m` installs it in a clean session and
runs an example with it. `bash tools/build_core.sh PREFIX DEPS` installs
the core as a release carries it, with its headers, CMake package and
licenses.

`tools/damaged_files.py` measures how readers meet damaged files, and
`bench/` holds the benchmarks (`bench/figures.py` rebuilds the benchmark
page's tables and figures from `bench/results/`).

## Style

Code reads like the code around it: plain names, few comments, each
saying why. Messages say what is wrong and what to do, with the rule
(`E7`) when one applies. Documentation is short and tested where it can
be.

## The documentation site

`docs/` reads on GitHub as it is. `mkdocs build --strict` (with
`pip install "mkdocs-material==9.6.*" "mkdocstrings-python==2.0.*" "ruff==0.17.*"`,
as `.github/workflows/docs.yml` installs) turns it into a site whose
examples in several languages are tabs: a `/// tab | Python` ... `///`
block per language around a fenced block, which on GitHub reads as a line
of text above the code. Choosing a language in one set of tabs switches
every set. Each block is still quoted from `examples/` and tested.
