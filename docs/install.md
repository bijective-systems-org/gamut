# Installing

Gamut is published by Bijective Systems as
[`bijective-gamut` on PyPI](https://pypi.org/project/bijective-gamut/):
install `bijective-gamut`, then `import gamut`; the command line is `gamut`.
The PyPI project named `gamut` is a different package.

Through 2.0.0 the package was named `gamut-format`. Both names install the
same `gamut` module, so an environment that has `gamut-format` moves by
removing it first:

```bash
pip uninstall gamut-format
pip install bijective-gamut
```

Installed beside `gamut-format`, or by upgrading it, `bijective-gamut`
loses its files when `gamut-format` is removed;
`pip install --force-reinstall --no-deps bijective-gamut` puts them back.

Every language uses the same core library, written in C++. The Python
wheels and the MATLAB toolbox carry it with HDF5 linked inside, so it
never meets another HDF5 in the same process: h5py's, MATLAB's or a
solver's. The minimum versions for Gamut 3 are Python 3.11, NumPy
1.26, MATLAB R2023b and Julia 1.10.

**Gamut 3.1.0.** Use each language binding with a core from the same
release. The core library is
named for its major version (`libgamut3.so`, `libgamut3.dylib`,
`gamut3.dll`), so software built for Gamut 2 does not find it by name.
If Python or Julia finds a core of another major version, the error
names the file to replace.

`GAMUT_LIBRARY` overrides the core that the Python package carries, also
after an upgrade. If it is set, point it at the 3.1.0 library or unset
it. `import gamut` warns when the core it loads is older than the package.

Gamut 3.1 writes `gamut/2` by default with the new study calls and
reads both formats. The earlier calls keep their original defaults.
In 3.0 model evaluation
changed in every language, and Python no longer converts units. The
[changelog](reference/changelog.md) lists each breaking change and
how to update your code.

The same calls read and write studies of `gamut/1` and
[`gamut/2`](concepts/formats.md) in every language. Those that this
documentation teaches, such as `inputs=`, `results=` and `study.values` in
Python, are new in Gamut 3.1. A script that stops at one of them with 3.0 needs
the newer package, or the [earlier calls](reference/earlier-calls.md).
Models and predictions of `gamut/2` have an interface of their own, which each
tab below names ([models, predictions and revisions](guide/exchange.md)).
With the Python package, [inspect and validate](inspect.md) either format
from the command line. [`gamut append`](guide/09-combining-files.md#join-runs-from-parallel-jobs)
joins studies of the same format. [`gamut get`](reference/command-line.md#taking-data-out)
exports values from either format. `gamut build` creates a `gamut/1` study.

/// tab | Python

```bash
pip install bijective-gamut                 # Python 3.11 or later
pip install "bijective-gamut[vtk]"          # with VTK import and export (pyvista, pandas)
```

Wheels are built for macOS (arm64 and x86_64, macOS 11 and later), Linux
(x86_64, glibc 2.28 and later) and Windows (x86_64). One wheel serves
every Python version on its platform. The only required dependency is
NumPy, 1.26 or later, 2.x included. To check the install:

```bash
gamut --version
python -c "import gamut; print(gamut.__version__)"
```

**xarray and the netCDF tools.** The files are netCDF-4, so xarray and
the netCDF tools read them without this package. xarray needs a netCDF
backend beside it, `pip install xarray h5netcdf h5py`.
For the [run table](guide/01-run-tables.md),
`xr.open_dataset("polar.gamut", engine="h5netcdf")` gives one `row` per
run, with units and roles as attributes. The `status` column holds integer
codes. Its `gamut_labels` attribute reads `converged/failed`, so 0 means
`converged` and 1 means `failed`. Other studies can store the names in a
separate table. Use `study.values("status")` with `gamut.open` to read
the names in either format.

Use xarray and the netCDF tools to read. A file that xarray or netCDF4 has saved again may no longer be a valid
Gamut file, for they store text and missing values their own way, and
`gamut validate` lists what it breaks. To keep a changed study, write the
arrays with `gamut.create`.

**From a checkout.** On platforms without a wheel, or to build the core
yourself, from the 3.1.0 release:

```bash
git clone --branch v3.1.0 https://github.com/bijective-systems-org/gamut.git
cd gamut
pip install .
```

This builds the core, so it needs a C++17 compiler and HDF5 1.14 or later
(pip fetches CMake if yours is older than 3.20). HDF5 can come from conda,
Homebrew or your system's packages; point CMake at it with
`CMAKE_ARGS="-DHDF5_ROOT=/path/to/hdf5"`. To build the core with its own
HDF5 linked in, as the wheels are (building HDF5 needs CMake 3.26 or
later):

```bash
bash tools/build_deps.sh deps                     # zlib and HDF5, static, in ./deps
CMAKE_ARGS="-DGAMUT_STATIC_HDF5=ON -DHDF5_ROOT=$PWD/deps -DZLIB_ROOT=$PWD/deps" pip install .
```

**Both formats in a fresh environment.** Start outside the checkout.
Unset `GAMUT_LIBRARY` before testing. It overrides the bundled core
even in a new environment.

```bash
python -m venv gamut-3.1.0
source gamut-3.1.0/bin/activate    # gamut-3.1.0\Scripts\activate on Windows
python -m pip install bijective-gamut==3.1.0
python -I -c "import importlib.metadata as m, gamut; from gamut import exchange; print(m.version('bijective-gamut'), gamut.__version__, gamut.FORMAT, exchange.FORMAT)"
```

Expect `3.1.0 3.1.0 gamut/1 gamut/2`. The first two values identify the
Python package and its core. The last two identify the two formats the
library supports ([Python reference](reference/python.md)).

///

/// tab | MATLAB

Download
[`Gamut.mltbx`](https://github.com/bijective-systems-org/gamut/releases/latest/download/Gamut.mltbx)
from the latest release and open it in MATLAB, or install it with

```matlab
matlab.addons.install('Gamut.mltbx')
```

It needs MATLAB R2023b or later on Linux, Windows or an Apple silicon Mac,
and no compiler: it carries the library, with its own HDF5 linked in apart
from MATLAB's. `matlab.addons.uninstall('Gamut')` removes it.

Keep just one Gamut installation on the MATLAB path. If classes from an
older toolbox still appear, check `which gamut.evaluate -all` and
`which gamut.Nearest -all`. MATLAB can resolve members of the same
package from different folders.

To read a file only, MATLAB needs nothing installed: its own `ncread`
reads every array ([reading without the package](reference/matlab.md#reading-without-the-package)).

**Compiling the gateway.** On an Intel Mac, compile the gateway yourself.
MATLAB R2023b is the earliest version that is tested. The package is the `matlab` folder of a checkout,
and its gateway is compiled once against a core library of the same
version with HDF5 linked in: a release's `gamut-core-<version>-<platform>`
archive, or the Python wheel's, which
`python -c "import gamut; print(gamut.library_path())"` prints.
`build_mex` takes only a core named for Gamut 3 (`libgamut3.so`,
`libgamut3.dylib`, `gamut3.dll`). Then, in MATLAB, from the checkout:

```matlab
cd matlab
build_mex('/path/printed/above')   % or build_mex alone, for a core in ../build
addpath(pwd)                       % savepath keeps it for later sessions
```

`build_mex` needs a C++ compiler MATLAB accepts (`mex -setup C++`; on
macOS, Xcode). It copies the core beside the compiled gateways.

**Both formats.** `build_mex` builds two gateways in `matlab`, one for
`gamut` and one for the `gamutexchange` package, which has the models,
predictions and revisions of `gamut/2`. The toolbox includes both packages. When building from
source, add the second package to your MATLAB path as well.

```matlab
addpath(fullfile(pwd, '..', 'formats', 'gamut2', 'matlab'))
```

`gamutexchange.openStudy`, `gamutexchange.openContract` and
`gamutexchange.newStudy` are the entry points
([MATLAB reference](reference/matlab.md#gamut2-exchange)).

///

/// tab | Julia

Julia 1.10 or later. Add the package, `GamutFile`, from the release
tag and use the 3.1.0 core with it.

```julia
using Pkg
Pkg.add(url="https://github.com/bijective-systems-org/gamut", subdir="julia", rev="v3.1.0")
ENV["GAMUT_LIBRARY"] = "/path/to/libgamut3.dylib"   # libgamut3.so on Linux, gamut3.dll on Windows
using GamutFile
GamutFile.version()
```

The core is in each release's `gamut-core-<version>-<platform>` archive
(`lib/`, or `bin/` on Windows), and the Python wheel's serves too:
`gamut.library_path()` prints its path. Set `GAMUT_LIBRARY` in the
environment, or in `ENV` before the first call; `GamutFile.version()` says
which core was loaded. Use a core from the same build as the binding.
From a checkout, `julia --project=julia` uses the
package in place, and without `GAMUT_LIBRARY` it looks in `build/` at the
top of the checkout, for `libgamut3` or `gamut3.dll`.

**Both formats.** `GamutFile.create` and `GamutFile.open` take both formats, and
`GamutFile.Exchange` has the models, predictions and revisions of `gamut/2`
([Julia reference](reference/julia.md)). Gamut 3
removes `Nearest`. To evaluate a model, register its implementation
with `GamutFile.register_model_type`
([changelog](reference/changelog.md)).

///

/// tab | C++

**Prebuilt core.** Download the `gamut-core-3.1.0` archive for your
platform from [the release](https://github.com/bijective-systems-org/gamut/releases/tag/v3.1.0)
and extract it. Use the folder containing `include` and `lib` as
`PREFIX` in [First file](first-file.md). On Windows this folder also
contains `bin` with the DLL. You need a C++17 compiler to build the example.

**From source.** If you build the core yourself, use CMake 3.16 or later,
a C++17 compiler and HDF5 1.14 or later. Start outside the checkout.

```bash
git clone --depth 1 --branch v3.1.0 https://github.com/bijective-systems-org/gamut.git
cd gamut
cmake -S . -B build -DHDF5_ROOT=/path/to/hdf5 -DCMAKE_INSTALL_LIBDIR=lib
cmake --build build --config Release
cmake --install build --config Release --prefix /path/to/gamut-core
```

Installing it puts the library, the C++ header `include/gamut/gamut.hpp`
(C++17), the C header `include/gamut/gamut.h` and a CMake package in the
prefix. Use headers and a core from the same build. The 3.1.0 library
is named `gamut3` (`libgamut3.so`, `libgamut3.dylib`,
`gamut3.dll`). The CMake version check accepts only 3.x, so a project
that asks for Gamut 2 does not find it. The 2.3.2 core is named
`gamut` and answers `find_package(gamut 2.0)`.

```cmake
find_package(gamut 3.0 REQUIRED)
target_link_libraries(my_tool PRIVATE gamut::gamut)
```

On Linux, a core linked to a shared HDF5 can bind to another copy of HDF5
in the same process (h5py's, MATLAB's, a solver's) and crash. If your
program may load one, link HDF5 into the library with
`bash tools/build_deps.sh deps`, then configure with
`-DGAMUT_STATIC_HDF5=ON -DHDF5_ROOT=$PWD/deps -DZLIB_ROOT=$PWD/deps`; the
Python wheels are built that way.

**Both formats.** The study interface requires Gamut 3.1 or later. Use
`find_package(gamut 3.1 REQUIRED)` for a program that includes
`gamut/study.hpp` (C++17) or `gamut/study.h` (C).
`gamut/exchange.hpp` and `gamut/exchange.h` have the models,
predictions and revisions of `gamut/2`. The build also installs
`bin/exchange_migrate`, which checks and converts `gamut/1` files. Link to the
same `gamut::gamut` ([C++ and C reference](reference/c-and-cpp.md)).

///

/// tab | Rust

Rust 1.70 or later. The Gamut 3.1.0 tag includes `bijective-gamut` 4.0.0
and `bijective-gamut-sys` 3.1.0. Link to the 3.1.0 core.
If you used Gamut 3.0, check
[which matches need a fallback](reference/rust.md#upgrading-from-gamut-30).

```toml
[dependencies]
bijective-gamut = { git = "https://github.com/bijective-systems-org/gamut", tag = "v3.1.0" }
# Only for the C calls the first does not cover, `gamut_sys` in code:
bijective-gamut-sys = { git = "https://github.com/bijective-systems-org/gamut", tag = "v3.1.0" }
```

```bash
GAMUT_LIB_DIR=/path/to/gamut-core/lib cargo build
```

The package is `bijective-gamut`; in code it is `gamut`. The core is in
each release's `gamut-core-<version>-<platform>` archive; `GAMUT_LIB_DIR`
is its `lib/` folder. A program finds the library when it
runs through the library path (`LD_LIBRARY_PATH` on Linux,
`DYLD_LIBRARY_PATH` on macOS, `PATH` with the archive's `bin/` on Windows)
or an rpath. On Linux and macOS, the crate's tests and examples embed
the directory set by `GAMUT_LIB_DIR`. On Windows keep the directory
containing `gamut3.dll` on `PATH` when running them.

**Both formats.** The crates link `gamut3` (`libgamut3.so`,
`libgamut3.dylib`, `gamut3.dll`). `gamut::study` reads
and writes both formats, and `gamut::exchange` has the models, predictions and
revisions of `gamut/2` ([Rust reference](reference/rust.md)).
`gamut::evaluate` takes the evaluator as a fourth argument
([changelog](reference/changelog.md)).

///
