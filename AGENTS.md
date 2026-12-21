# Reading map

For an engineer or agent opening Gamut cold. It points into the documents
that own each subject and repeats none of them.

## What Gamut is

An open file format, HDF5 laid out as valid netCDF-4, for the results of a
parametric simulation study and the models fitted to it; one C++ core that
implements it, with a C interface; Python, MATLAB, Julia, C++ and Rust
layers over that interface; a validator; a command line; VTK conversion.

## Where things are

| Path | Holds |
|---|---|
| `SPEC.md` | the format: meaning, layout, validation rules (E1-E27, W1-W11), versions |
| `corpus/` | valid, rule-breaking and hostile files (`generate.py`) and their expected outcomes, checked from every language (`check.py`, `julia/test/check_corpus.jl`, `matlab/tests/check_corpus.m`) |
| `include/gamut/gamut.h` | the C interface, the only surface any language uses |
| `include/gamut/gamut.hpp` | the C++ layer, header-only over `gamut.h`; tested by `tests/header_tests.cpp` against the shared library |
| `src/` | the core: writer, reader, validator, selector, copies, units grammar |
| `tests/` | the core's C++ tests; `two_hdf5_linux.sh`, two HDF5 copies in one process |
| `python/gamut/` | the Python layer (ctypes), the command line (`cli.py`), VTK conversion (`vtk.py`) |
| `matlab/`, `julia/` | the MATLAB and Julia layers and their tests; `matlab/package_toolbox.m` packages the MATLAB toolbox |
| `rust/` | the Rust crates: `bijective-gamut-sys` (`gamut-sys/`), the declarations of `gamut.h` that `generate.py` writes, and `bijective-gamut` (`gamut/`, `gamut` in code) over it, with its tests and the corpus check |
| `examples/` | runnable examples; each guide page quotes one, and `docs/first-file.md` quotes the starter programs in five languages; the MATLAB, Julia, C++ and Rust model examples evaluate the files `07_models.py` writes |
| `docs/` | install, the guide, reference, security, comparison, benchmarks |
| `bench/` | benchmark scripts and results; `bench/figures.py` writes the page's tables and figures |
| `tools/` | `build_deps.sh` (static zlib and HDF5), `build_core.sh` (the core as a release carries it), `damaged_files.py` |
| `licenses/` | the licenses of HDF5 and zlib, which packages link in and carry |
| [experimental/exchange/](experimental/exchange/README.md) | the opt-in coupled-study draft, its own [specification](experimental/exchange/SPEC.md), C interface, examples and tests |

## Who owns what

| Subject | Authority |
|---|---|
| What a file means, what is valid | `SPEC.md` |
| The expected outcome of a case, in every language | the corpus |
| Behavior | the core; a language layer converts types and positions, nothing more |
| Names and argument order across languages | the [Python](docs/reference/python.md), [MATLAB](docs/reference/matlab.md), [Julia](docs/reference/julia.md), [C and C++](docs/reference/c-and-cpp.md) and [Rust](docs/reference/rust.md) references and each layer's docstrings, which follow the Python names |
| Which rows train a model, how a model computes, file lineage | the producing or consuming tool, never Gamut |

## Boundaries worth knowing before an edit

The released format is `gamut/1`. Build the separate draft with
`-DGAMUT_EXPERIMENTAL_EXCHANGE=ON`. Its examples check that the memory
they pass to C represents the caller's arrays faithfully. The core checks
what those arrays mean in a file.

- **One implementation.** A rule lives in the core. A language layer that
  checks or computes something the core should is a defect.
- **Namespaces.** The core's own C++ in `src/` is `gamut_core`; the
  public C++ header owns `gamut`. They meet only through the C interface,
  and the shared library exports only `gamut_*`.
- **Models hold no code.** The file carries the model's type, inputs and
  numbers. Opening it never calls the type's software. The application
  supplies an evaluator for each type it uses. The core validates the
  request and writes the answers.
- **Correspondence is the producer's claim.** A shared mesh says node k is
  the same point in every run; the file cannot check physical meaning.
- **Untrusted files.** Counts are checked against stated limits before
  buffers are sized; links are never followed; the packaged core loads no
  HDF5 plugins. HDF5 itself can hang on a damaged file: the defense is a
  process boundary (`docs/security.md`).
- **HDF5 linked in.** Packages link HDF5 statically and export only the
  `gamut_*` symbols: on Linux a core linked to a shared HDF5 crashes beside a
  second HDF5 in the process (h5py's, MATLAB's).
- **Versions.** The package version (`3.0.0.dev0`) is not the format version
  (`gamut/1`); a reader refuses another major format version. The core
  library is named for the package's major version (`libgamut3`,
  `gamut3.dll`). MATLAB, C++ and Rust link it by that name; Python and
  Julia, which load a path, refuse a core whose `gamut_version` names
  another major version.
- **Documentation is tested.** Guide and README code blocks are lines of the
  examples and output blocks what they print; benchmark numbers come from
  `bench/results/`.

## Build and test

[CONTRIBUTING.md](CONTRIBUTING.md) lists every check as CI runs it.
