# Reading map

For an engineer or agent opening Gamut cold. It points into the documents
that own each subject and repeats none of them.

## What Gamut is

An open file format, HDF5 laid out as valid netCDF-4, for the results of a
parametric simulation study and the models fitted to it; one C++ core that
implements it, with a C interface; Python, MATLAB, Julia, C++ and Rust
layers over that interface; a validator; a command line; VTK conversion.
The format is `gamut/1`. Version 3.0 adds a second format, `gamut/2`, for
exchanging studies, model contracts and predictions, through its own
interface in each language. The CLI uses core identification for
`info` and `validate` on both formats. Its other commands use `gamut/1`.

## Where things are

| Path | Holds |
|---|---|
| `SPEC.md` | the `gamut/1` format: meaning, layout, validation rules (E1-E27, W1-W11), versions |
| `corpus/` | valid, rule-breaking and hostile `gamut/1` files (`generate.py`) and their expected outcomes, checked from every language (`check.py`, `julia/test/check_corpus.jl`, `matlab/tests/check_corpus.m`) |
| `include/gamut/gamut.h` | the C interface; with `formats/gamut2/include/gamut/exchange.h`, the only surface any language uses |
| `include/gamut/gamut.hpp` | the C++ layer, header-only over `gamut.h`; tested by `tests/header_tests.cpp` against the shared library |
| `src/` | the core: writer, reader, validator, selector, copies, units grammar |
| `tests/` | the core's C++ tests; `two_hdf5_linux.sh`, two HDF5 copies in one process |
| `python/gamut/` | the Python layer (ctypes), its `gamut/2` interface (`exchange.py`), the command line (`cli.py`), VTK conversion (`vtk.py`) |
| `matlab/`, `julia/` | the MATLAB and Julia layers and their tests; `matlab/build_mex.m` builds both MATLAB gateways; `matlab/package_toolbox.m` packages the MATLAB toolbox; `julia/src/Exchange.jl` is Julia's `gamut/2` interface |
| `rust/` | the Rust crates: `bijective-gamut-sys` (`gamut-sys/`), the declarations of `gamut.h` and `exchange.h` that `generate.py` writes, and `bijective-gamut` (`gamut/`, `gamut` in code) over it, with its tests, the corpus check and the `gamut/2` receiver example |
| `examples/` | runnable examples; each guide page quotes one, and `docs/first-file.md` quotes the starter programs in five languages; the MATLAB, Julia, C++ and Rust model examples evaluate the files `07_models.py` writes |
| `docs/` | install, the guide, reference, security, comparison, benchmarks; `docs/guide/exchange.md` and `docs/guide/large-studies.md` for `gamut/2` |
| `bench/` | historical benchmark scripts and results, with source versions in the tables; `bench/figures.py` writes the page's tables and figures |
| `tools/` | `build_deps.sh` (static zlib and HDF5), `build_core.sh` (the core as a release carries it), `damaged_files.py` |
| `licenses/` | the licenses of HDF5 and zlib, which packages link in and carry |
| [formats/gamut2/](formats/gamut2/README.md) | `gamut/2`: its [specification](formats/gamut2/SPEC.md), core sources, C and C++ interface (`exchange.h`, `exchange.hpp`), migration tool, MATLAB package `+gamutexchange`, examples and tests |

## Who owns what

| Subject | Authority |
|---|---|
| What a file means, what is valid | `SPEC.md` for `gamut/1`, `formats/gamut2/SPEC.md` for `gamut/2` |
| The expected outcome of a case, in every language | the corpus for `gamut/1`; the core's exchange tests and the receivers' comparison (`formats/gamut2/tests/receivers.py`) for `gamut/2` |
| Behavior | the core; a language layer converts types and positions, nothing more |
| Names and argument order across languages | the [Python](docs/reference/python.md), [MATLAB](docs/reference/matlab.md), [Julia](docs/reference/julia.md), [C and C++](docs/reference/c-and-cpp.md) and [Rust](docs/reference/rust.md) references and each layer's docstrings, which follow the Python names |
| Which rows train a model, how a model computes, file lineage | the producing or consuming tool, never Gamut |

## Boundaries worth knowing before an edit

Every build carries both formats. The default readers and writers still
use `gamut/1`. `gamut/2` is reached only through the
exchange interfaces, which name it explicitly. Neither reader opens the
other's files. `exchange_migrate` moves a `gamut/1` file to `gamut/2`
where the content can be represented. Files of the retired draft,
`gamut-draft/2`, are refused. `gamut/2` grows by versions, and a file that
uses anything newer than 3.0 carries a marker that names the version it needs
(section 1.2 of its specification, which also binds whoever adds a version).
Every 3.x release reads all versions before it. The
examples check that the memory they pass to C represents the caller's
arrays faithfully. The core checks what those arrays mean in a file.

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
  HDF5 plugins. A marked `gamut/2` study can be left in its file; no call
  returns a value before what it depends on was checked
  (`formats/gamut2/src/stored.hpp`). HDF5 itself can hang on a damaged file: the defense is a
  process boundary (`docs/security.md`).
- **HDF5 linked in.** Packages link HDF5 statically and export only the
  `gamut_*` symbols: on Linux a core linked to a shared HDF5 crashes beside a
  second HDF5 in the process (h5py's, MATLAB's).
- **Versions.** The package version (`3.1.0`) is not the format version
  (`gamut/1`, `gamut/2`); a reader refuses another major format version. The core
  library is named for the package's major version (`libgamut3`,
  `gamut3.dll`). MATLAB, C++ and Rust link it by that name; Python and
  Julia, which load a path, refuse a core whose `gamut_version` names
  another major version. The Julia and Rust install instructions name
  the 3.0.2 release tag.
- **Documentation is tested.** Guide and README code blocks are lines of the
  examples and output blocks what they print; benchmark numbers come from
  `bench/results/`.

## Build and test

[CONTRIBUTING.md](CONTRIBUTING.md) lists every check as CI runs it.
