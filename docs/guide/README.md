# Examples

Start with [First file](../first-file.md) to write, read and inspect a
three-run table. Continue with [Run tables](01-run-tables.md), which adds
a second input and run status, and [One mesh](02-one-mesh.md), which stores a
field and plots one run. Then pick the example that fits your study.
[Run the examples](#run-the-examples) covers the complete programs.

| | Example | For a study with | Languages |
|---|---|---|---|
| 1 | [Run tables](01-run-tables.md) | inputs and results per run, and which runs failed; no mesh | Python, MATLAB, Julia, C++, Rust |
| 2 | [One mesh](02-one-mesh.md) | every run on one mesh, with fields at its nodes or cells | Python, MATLAB, Julia, C++, Rust |
| 3 | [Geometry families](03-geometry-families.md) | several shapes meshed with one topology, and a train/test split | Python, MATLAB, Julia, C++, Rust |
| 4 | [Changing meshes](04-changing-meshes.md) | a different mesh per run | Python, MATLAB, Julia, C++, Rust |
| 5 | [Time series](05-time-series.md) | transient runs, a row per saved step | Python, MATLAB, Julia, C++, Rust |
| 6 | [Uncertainty and gradients](06-uncertainty-and-gradients.md) | a spread, quantiles or a derivative beside a result | Python, MATLAB, Julia, C++, Rust |
| 7 | [Models](07-models.md) | a fitted model to share and evaluate on new inputs | Python, MATLAB, Julia, C++, Rust |
| 8 | [Reading parts](08-reading-parts.md) | selected runs, regions and units | Python, MATLAB, Julia, C++, Rust |
| 9 | [Combining files](09-combining-files.md) | runs from several files, or a subset of one | Python, MATLAB, Julia, C++, Rust |
| 10 | [VTK and PyVista](10-vtk.md) | PyVista meshes, or a folder of VTK files, to bring in or write back out | Python, command line |
| 11 | [Several meshes](11-several-meshes.md) | several meshes in one run, forces and their axes, values over frequency, or your own run numbers | Python; the forces in all five |
| 12 | [Missing values](12-missing-values.md) | runs that lack a result or a mesh, and why; what only some runs have | Python, MATLAB, Julia, C++, Rust |
| 13 | [Frames](13-frames.md) | forces and coefficients along named axes, reference areas, or bodies that move | Python, MATLAB, Julia, C++, Rust |
| | [Studies larger than memory](large-studies.md) | data written by column, each field in parts, and read a part at a time | Python |
| | [Models, predictions and revisions](exchange.md) | results that arrive later, and models that take or give fields | Python |
| | [Comparing a model with measurements](compare.md) | an experiment, a fit and an independent comparison | Python |

New studies use `gamut/2`. Examples 7 to 9 choose `gamut/1` for the
earlier model, selection and extraction calls. The VTK folder tools
also use `gamut/1`. For irregular data, such as several meshes in a
run, values over axes or gaps with a reason, start with
[several meshes](11-several-meshes.md) and [missing values](12-missing-values.md).
[Two formats](../concepts/formats.md) says which format to choose.

The calls in every example:

| To do this | Call |
|---|---|
| Write a study | `gamut.create(path, ...)` with `inputs`, `results` and `meshes`, then `study.add_run(values, mesh=...)` |
| Write it [by column](12-missing-values.md#what-only-some-runs-have), for data in arrays or tables (`gamut/2`) | `gamut.create(path, format="gamut/2", n_rows=n)`, then `add_quantity`, `add_label` and `add_mesh` |
| Open a file of either format | `gamut.open(path)` |
| See what it holds | `print(study)`, `study.names("results")`, `study.describe(name)` |
| Read a quantity for all or some runs | `study.values(name, rows=...)` |
| See [why values are missing](12-missing-values.md) | `study.reasons(name)` |
| Get the mesh of one run, with its values | `study.mesh(row=...)` |
| Plot it | `study.mesh(row=...).to_pyvista().plot(scalars=name)` |

A few pages use an earlier call where only that one does the task, and say so.
[Earlier calls](../reference/earlier-calls.md) lists them.

## Run the examples

The code on each page comes from a complete program in the Gamut source.
[Install Gamut](../install.md) for your language first, then get the source
from the tag that matches the installed version. For 3.1.0, extract the
[ZIP archive](https://github.com/bijective-systems-org/gamut/archive/refs/tags/v3.1.0.zip)
or clone the tag.

```bash
git clone --depth 1 --branch v3.1.0 https://github.com/bijective-systems-org/gamut.git gamut-3.1.0
```

Keep the source folder whole. Some programs use helper files beside them,
and the Rust programs build with the crate in `rust/gamut`. The source
links on each page open the `main` branch, which can be newer than your
installed version.

Programs read and write files in the current folder. Start each example in
a new, empty folder outside the source. In a terminal, use absolute paths
and keep the quotes, which allow spaces. `GAMUT_SOURCE` is the folder that
contains `examples`.

On macOS or Linux:

```bash
mkdir run_table
cd run_table
GAMUT_SOURCE="/path/to/gamut-3.1.0"
```

In PowerShell on Windows:

```powershell
mkdir run_table
cd run_table
$GAMUT_SOURCE = "C:\path\to\gamut-3.1.0"
```

The Julia, C++ and Rust commands also use `GAMUT_CORE`, the extracted
`gamut-core-<version>-<platform>` folder from the
[same release](https://github.com/bijective-systems-org/gamut/releases).
It contains `include` and `lib`. Run the commands for your language in the
same terminal.

/// tab | Python

On every platform, in the environment where Gamut is installed:

```bash
python "$GAMUT_SOURCE/examples/01_run_table.py"
```

///

/// tab | MATLAB

Make the empty folder MATLAB's current folder. Add the programs to the path
and call one by name, which leaves the current folder unchanged.

```matlab
addpath('/path/to/gamut-3.1.0/examples/matlab')
run_table
```

///

/// tab | Julia

On Linux. On macOS the library is `libgamut3.dylib`.

```bash
GAMUT_CORE="/path/to/gamut-core"
export GAMUT_LIBRARY="$GAMUT_CORE/lib/libgamut3.so"
julia "$GAMUT_SOURCE/examples/julia/run_table.jl"
```

In PowerShell:

```powershell
$GAMUT_CORE = "C:\path\to\gamut-core"
$env:GAMUT_LIBRARY = "$GAMUT_CORE\bin\gamut3.dll"
julia "$GAMUT_SOURCE/examples/julia/run_table.jl"
```

///

/// tab | C++

On macOS or Linux:

```bash
GAMUT_CORE="/path/to/gamut-core"
c++ -std=c++17 "$GAMUT_SOURCE/examples/cpp/run_table.cpp" \
  -I"$GAMUT_CORE/include" -L"$GAMUT_CORE/lib" -lgamut3 \
  -Wl,-rpath,"$GAMUT_CORE/lib" -o run_table
./run_table
```

On Windows, open the x64 Native Tools Command Prompt for Visual Studio.
Enter `powershell` and check that `cl` reports `for x64`. Use the
[PowerShell setup](#run-the-examples) above in this window.

```powershell
$GAMUT_CORE = "C:\path\to\gamut-core"
$env:PATH = "$GAMUT_CORE\bin;$env:PATH"
cl /std:c++17 /EHsc "$GAMUT_SOURCE/examples/cpp/run_table.cpp" /I "$GAMUT_CORE\include" /link "/LIBPATH:$GAMUT_CORE\lib" gamut3.lib
.\run_table.exe
```

///

/// tab | Rust

The first build downloads a dependency. On macOS or Linux:

```bash
GAMUT_CORE="/path/to/gamut-core"
export GAMUT_LIB_DIR="$GAMUT_CORE/lib"
export LD_LIBRARY_PATH="$GAMUT_LIB_DIR"   # DYLD_LIBRARY_PATH on macOS
cargo run --manifest-path "$GAMUT_SOURCE/rust/gamut/Cargo.toml" --example run_table
```

In PowerShell:

```powershell
$GAMUT_CORE = "C:\path\to\gamut-core"
$env:GAMUT_LIB_DIR = "$GAMUT_CORE\lib"
$env:PATH = "$GAMUT_CORE\bin;$env:PATH"
cargo run --manifest-path "$GAMUT_SOURCE/rust/gamut/Cargo.toml" --example run_table
```

///

For another example, replace `01_run_table.py` in Python or every
`run_table` in the other languages with the name below.

| | Python | MATLAB, Julia, C++, Rust |
|---|---|---|
| 1 | `01_run_table.py` | `run_table` |
| 2 | `02_one_mesh.py` | `one_mesh` |
| 3 | `03_geometry_family.py` | `family` |
| 4 | `04_changing_mesh.py` | `refinement` |
| 5 | `05_time_series.py` | `transient` |
| 6 | `06_uncertainty_gradients.py` | `uncertain` |
| 7 | `07_models.py` | `models`, with [its prerequisites](07-models.md#using-the-same-model-in-another-language) |
| 8 | `08_selecting_parts.py` | `parts` |
| 9 | `09_combining_files.py` | `combining` |
| 10 | `10_vtk.py`, with the [`vtk` extra](10-vtk.md) | |
| 11 | `11_several_meshes.py` | `forces`, its last part |
| 12 | `12_missing_values.py` | `missing` |
| 13 | `13_frames.py` | `frames` |

The [reference](../reference/command-line.md) has the command line and
each language's spelling of the same calls. [How it works](../concepts/README.md)
explains what the files hold and why.
