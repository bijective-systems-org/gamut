# One core, every language

Every language reads and writes through the same library: a core written
in C++ that implements the format, writing, reading, selecting rows,
validating and preparing model inputs, behind a C interface,
[`gamut/study.h`](https://github.com/bijective-systems-org/gamut/blob/main/include/gamut/study.h).
Its calls serve studies of both formats. `gamut/gamut.h` and
`gamut/exchange.h`, in the same library, have what only `gamut/1` or only
`gamut/2` has. Each language is a thin layer over these interfaces, C++
included.

![Python (with the command line), MATLAB, Julia, C++, C and Rust each read and write a .gamut file through the C interface of the one C++ core; Fortran is planned.](../assets/languages.svg#only-light)
![Python (with the command line), MATLAB, Julia, C++, C and Rust each read and write a .gamut file through the C interface of the one C++ core; Fortran is planned.](../assets/languages-dark.svg#only-dark)

| Language | Reaches the core through | Installed as |
|---|---|---|
| Python | `ctypes` | the `bijective-gamut` wheel, core included |
| MATLAB | a MEX gateway | the `Gamut.mltbx` toolbox, core included |
| Julia | `ccall` | the `GamutFile` package, pointed at a release's core or the wheel's |
| C++ | [`gamut/study.hpp`](https://github.com/bijective-systems-org/gamut/blob/main/include/gamut/study.hpp) and [`gamut/gamut.hpp`](https://github.com/bijective-systems-org/gamut/blob/main/include/gamut/gamut.hpp), headers over the C interface | the core, from a release's `gamut-core` archive or built with CMake |
| C | the headers themselves | the core, from a release's `gamut-core` archive or built with CMake |
| Rust | the `bijective-gamut` crate over `bijective-gamut-sys`, the declarations of the C interfaces | the crates, linked to a release's core |
| Command line | the Python package | `gamut` and `gamut-vtk`, installed with the wheel |

## What that means

A file written in one language is read the same in every other, value for
value, because one library reads it. A refusal is the same everywhere: the
core decides it, and every language reports the rule it names (`E7` for
units that do not parse), as `GamutError.rule` in Python and Julia, the
error identifier `gamut:E7` in MATLAB, `gamut::Error::rule()` in C++ and
Rust, and the `gamut_error` filled by every C call. A condition passed to `select`
means the same in every language.

The packages carry the core with HDF5 linked inside it, so it never meets
another copy of HDF5 in the same process: h5py's, MATLAB's or a solver's.

## What differs

Each language spells the calls its own way, and counts positions its own
way: from 0 in Python, C++, C and Rust, from 1 in MATLAB and Julia. The codes
stored for a label or mesh label count from 0 in every language, since
they are part of the file. The [reference](../reference/matlab.md) gives
each language's spelling of the same calls.

Some conveniences live in one language. Python takes pandas
tables and PyVista meshes, imports and exports VTK, and provides the `gamut` command line.
Every language reads and writes values in the declared units. The
application handles any conversion and supplies its own
model code. The core prepares the inputs, checks the returned arrays
and writes the results. See [models](../guide/07-models.md).

## Where the calls are

Studies of either format are written and read with the same calls in every
language: create, add runs, print, names, describe, values, reasons and mesh.
What only one format has stays in an interface of its own.

| Language | Both formats | Models, predictions and revisions of `gamut/2` |
|---|---|---|
| Python | `gamut` | `gamut.exchange` |
| MATLAB | `gamut` | `gamutexchange`, included in the toolbox |
| Julia | `GamutFile` | `GamutFile.Exchange` |
| C++ | `gamut/study.hpp` | `gamut/exchange.hpp` |
| C | `gamut/study.h` | `gamut/exchange.h` |
| Rust | `gamut::study` | `gamut::exchange` |

The interfaces for `gamut/2` do not all offer the same calls. On the command
line, `gamut info` and `gamut validate` take files of both formats,
`gamut repack` takes `gamut/2`, and the other `gamut` commands and `gamut-vtk`
take `gamut/1`. The [changelog](../reference/changelog.md) lists what changed
in each version.
