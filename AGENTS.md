# Reading map

For an engineer or agent opening Gamut cold. It points into the documents
that own each subject and repeats none of them.

## What Gamut is

An open file format, HDF5 laid out as valid netCDF-4, for the results of a
parametric simulation study and the models fitted to it; one C++ core that
implements it, with a C interface; Python, MATLAB, Julia, C++ and Rust
layers over that interface; a validator; a command line; VTK conversion.
There are two formats, `gamut/1` and `gamut/2`. One set of calls writes and
reads the studies of both, in every language. What only `gamut/2` has, model
contracts, predictions and revisions among it, is in an interface of its own,
`gamut.exchange` in Python. The CLI's `info`, `validate` and file-to-file
`append` take both formats. `get` exports values from either and from
predictions. Its `--where`, `--zone` and smaller study files take `gamut/1`,
as do `build`, JSON append and VTK import and export. `repack` takes `gamut/2`.

## Where things are

| Path | Holds |
|---|---|
| `SPEC.md` | the `gamut/1` format: meaning, layout, validation rules (E1-E27, W1-W12), versions |
| `corpus/` | valid, rule-breaking and hostile `gamut/1` files (`generate.py`) and their expected outcomes, checked from every language (`check.py`, `julia/test/check_corpus.jl`, `matlab/tests/check_corpus.m`) |
| `include/gamut/study.h`, `study.hpp` | the C and C++ interface of the calls that serve both formats; `src/study_read.cpp` and `src/study_write.cpp` implement them |
| `include/gamut/gamut.h` | the C interface of `gamut/1`; with `study.h` and `formats/gamut2/include/gamut/exchange.h`, the only surface any language uses |
| `include/gamut/gamut.hpp` | the C++ layer, header-only over `gamut.h`; tested by `tests/header_tests.cpp` against the shared library |
| `src/` | the core: writer, reader, validator, selector, copies, units grammar |
| `tests/` | the core's C++ tests; `two_hdf5_linux.sh`, two HDF5 copies in one process |
| `python/gamut/` | the Python layer (ctypes): the calls for both formats (`_open.py`, `_new.py`, `_mesh.py`), the earlier calls of `gamut/1` (`_study.py`), what only `gamut/2` has (`exchange.py`), the command line (`cli.py`), VTK conversion (`vtk.py`) |
| `matlab/`, `julia/` | the MATLAB and Julia layers and their tests; `matlab/build_mex.m` builds both MATLAB gateways; `matlab/package_toolbox.m` packages the MATLAB toolbox; `julia/src/Shared.jl` has the calls for both formats, and `julia/src/Exchange.jl` what only `gamut/2` has |
| `rust/` | the Rust crates: `bijective-gamut-sys` (`gamut-sys/`), the declarations of `gamut.h`, `study.h` and `exchange.h` that `generate.py` writes, and `bijective-gamut` (`gamut/`, `gamut` in code) over it, with its tests, the corpus check and the `gamut/2` receiver example |
| `examples/` | runnable examples; each guide page quotes one, and `docs/first-file.md` quotes the starter programs in five languages; the MATLAB, Julia, C++ and Rust model examples evaluate the files `07_models.py` writes |
| `docs/` | install, the guide, reference, security, comparison, benchmarks; `docs/concepts/formats.md` says when to choose which format, and `docs/reference/earlier-calls.md` maps the earlier calls to the present ones |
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

Every build carries both formats. `gamut.open` opens a study of either, and
the new study calls default to `gamut/2` through `gamut_writer_default_format`.
Calls released in 3.0 keep their original format. `exchange_migrate` moves a `gamut/1` file to `gamut/2`
where the content can be represented. Files of the retired draft,
`gamut-draft/2`, are refused. `gamut/2` grows by versions, and a file that
uses anything newer than 3.0 carries a marker that names the version it needs
(section 1.2 of its specification, which also binds whoever adds a version).
Every 3.x release reads all versions before it. The
examples check that the memory they pass to C represents the caller's
arrays faithfully. The core checks what those arrays mean in a file.

- **One implementation.** A rule lives in the core. A language layer that
  checks or computes something the core should is a defect.
- **One set of calls.** A new kind of mesh or value works through the calls
  that are there: create, add_run, add_mesh, add_quantity, add_label, names,
  describe, values, reasons and mesh. A new call needs a question that no
  existing call answers. How something is stored is never a reason for one.
- **IDs and positions.** What ends in `_id` or `_ids` is the producer's own
  number. Everything else is a position. The earlier calls of
  `gamut.exchange`, whose `rows` are IDs, stay as they were released.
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
  another major version. The Rust C binding `bijective-gamut-sys` follows
  the core version. The safe crate `bijective-gamut` has its own version.
  Both come from the same Gamut tag. The Julia and Rust install
  instructions name the 3.1.0 release tag.
- **Documentation is tested.** Guide and README code blocks are lines of the
  examples and output blocks what they print; benchmark numbers come from
  `bench/results/`.

## Build and test

[CONTRIBUTING.md](CONTRIBUTING.md) lists every check as CI runs it.
