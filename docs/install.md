# Installing

Gamut is published by Bijective Systems as
[`bijective-gamut` on PyPI](https://pypi.org/project/bijective-gamut/):
install `bijective-gamut`, then `import gamut`; the command line is `gamut`.
The PyPI project named `gamut` is a different package. Through 2.0.0 the
package was named `gamut-format`; an environment that has it moves as
[moving from gamut-format](#moving-from-gamut-format) says.

Every language uses the same core library, written in C++. The Python
wheels and the MATLAB toolbox carry it with HDF5 linked inside, so it
never meets another HDF5 in the same process: h5py's, MATLAB's or a
solver's. The oldest versions Gamut 2 supports are Python 3.11, NumPy
1.26, MATLAB R2023b and Julia 1.10. Each is tested, and none of them
rises within 2.x.

/// tab | Python

```bash
pip install bijective-gamut                 # Python 3.11 or later
pip install "bijective-gamut[units]"        # with unit conversion on reads and writes (pint)
pip install "bijective-gamut[vtk]"          # with VTK import and export (pyvista, pandas)
```

Wheels are built for macOS (arm64 and x86_64, macOS 11 and later), Linux
(x86_64, glibc 2.28 and later) and Windows (x86_64). One wheel serves
every Python version on its platform. The only required dependency is
NumPy, 1.26 or later, 2.x included. To check the install:

```bash
gamut --version
python -c "import gamut; print(gamut.__version__, gamut.FORMAT)"
```

**xarray and the netCDF tools.** The files are netCDF-4, so xarray and
the netCDF tools read them without this package. xarray needs a netCDF
backend beside it, `pip install xarray h5netcdf h5py`.
`xr.open_dataset("polar.gamut")` gives one `row` per run, with units and
roles as attributes. Labels arrive as integer codes: code c names entry c
of the label's table, which `xr.open_dataset("polar.gamut",
group="categories")` holds.

**From a checkout.** On platforms without a wheel, or to build the core
yourself:

```bash
git clone https://github.com/bijective-systems-org/gamut.git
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

To read a file only, MATLAB needs nothing installed: its own `ncread`
reads every array ([reading without the package](reference/matlab.md#reading-without-the-package)).

**Compiling the gateway.** For an Intel Mac, or a MATLAB before R2023b,
compile the gateway yourself; neither is tested. The package is the
`matlab` folder of a checkout, and its gateway is compiled once against a
core library with HDF5 linked in: a release's
`gamut-core-<version>-<platform>` archive, or the Python wheel's, which
`python -c "import gamut; print(gamut.library_path())"` prints. Then, in
MATLAB, from the checkout:

```matlab
cd matlab
build_mex('/path/printed/above')   % or build_mex alone, for a core in ../build
addpath(pwd)                       % savepath keeps it for later sessions
```

`build_mex` needs a C++ compiler MATLAB accepts (`mex -setup C++`; on
macOS, Xcode). It copies the core beside the gateway, so the `matlab`
folder is all MATLAB needs on its path.

///

/// tab | Julia

Julia 1.10 or later. The package, `GamutFile`, is not yet in Julia's
General registry: add it from this release's tag, so that it matches the
core it calls, and point it at a core library:

```julia
using Pkg
Pkg.add(url="https://github.com/bijective-systems-org/gamut", subdir="julia", rev="v2.3.3")
ENV["GAMUT_LIBRARY"] = "/path/to/libgamut.dylib"   # .so on Linux, gamut.dll on Windows
using GamutFile
GamutFile.version()
```

The core is in each release's `gamut-core-<version>-<platform>` archive
(`lib/`, or `bin/` on Windows), and the Python wheel's serves too:
`gamut.library_path()` prints its path. Set `GAMUT_LIBRARY` in the
environment, or in `ENV` before the first call; `GamutFile.version()` says
which core was loaded. From a checkout, `julia --project=julia` uses the
package in place, and without `GAMUT_LIBRARY` it looks in `build/` at the
top of the checkout.

///

/// tab | C++

Each [release](https://github.com/bijective-systems-org/gamut/releases/latest)
carries the core with HDF5 linked in, as `gamut-core-<version>-<platform>`
for Linux (x86_64), macOS (arm64 and x86_64) and Windows (x86_64).
Unpacked, it holds the library in `lib/` (`bin/` on Windows), the C++
header `include/gamut/gamut.hpp` (C++17), the C header
`include/gamut/gamut.h`, a CMake package in `lib/cmake/gamut`, and the
licenses of HDF5 and zlib. A CMake project finds it when configured with
`-DCMAKE_PREFIX_PATH=/path/to/gamut-core-<version>-<platform>`; the
package accepts any 2.x core:

```cmake
find_package(gamut 2.0 REQUIRED)
target_link_libraries(my_tool PRIVATE gamut::gamut)
```

**Building the core.** The core builds with CMake 3.16 or later, a C++17
compiler and HDF5 1.14 or later:

```bash
cmake -S . -B build -DHDF5_ROOT=/path/to/hdf5
cmake --build build
cmake --install build --prefix /usr/local
```

Installing it puts the same library, headers and CMake package in the
prefix. On Linux, a core linked to a shared HDF5 can bind to another copy
of HDF5 in the same process (h5py's, MATLAB's, a solver's) and crash. If
your program may load one, link HDF5 into the library with
`bash tools/build_deps.sh deps`, then configure with
`-DGAMUT_STATIC_HDF5=ON -DHDF5_ROOT=$PWD/deps -DZLIB_ROOT=$PWD/deps`; the
release's cores and the Python wheels are built that way.

///

/// tab | Rust

Rust 1.70 or later builds the crates. Add the crate from this
repository, at the release that matches the core it links, and point the
build at a core library:

```toml
[dependencies]
bijective-gamut = { git = "https://github.com/bijective-systems-org/gamut", tag = "v2.3.3" }
```

```bash
GAMUT_LIB_DIR=/path/to/gamut-core/lib cargo build
```

The package is `bijective-gamut`; in code it is `gamut`. The core is in
each release's `gamut-core-<version>-<platform>` archive; `GAMUT_LIB_DIR`
is its `lib/` folder. A program finds the library when it
runs through the library path (`LD_LIBRARY_PATH` on Linux,
`DYLD_LIBRARY_PATH` on macOS, `PATH` with the archive's `bin/` on Windows)
or an rpath. In a checkout, `GAMUT_LIB_DIR=$PWD/../build cargo test` in
`rust/` runs the tests against a core built in `build/`; on Linux and
macOS the tests and examples carry an rpath to `GAMUT_LIB_DIR`, so they
need no library path. The tests and examples need a newer stable Rust
than 1.70, since a dependency of theirs does.

///

## Moving from gamut-format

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
