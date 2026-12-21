# First file

If someone sent you a file, start with [Inspect a file](inspect.md).
To make a `gamut/1` study, choose your language below.

## Write and read three runs

This small wing study has three runs, one per row. The input is the
angle of attack (`alpha`), the angle between the wing and the oncoming
air. The result is the lift coefficient (`cl`), a measure of lift that
has no unit.

| `alpha` (degrees) | `cl` (dimensionless) |
|---:|---:|
| 0 | 0.00 |
| 2 | 0.22 |
| 4 | 0.44 |

Declare the column names and units when you create the file. The input
has role `condition` because it describes how the wing was tested.
A *scalar* stores one result per run. Use `1` for a dimensionless value.

Each program below is complete, so you can copy it without downloading
the repository. Run it in a directory without a `first.gamut` file. It
writes the two columns, closes the file, then reopens it and reads all
of `cl`.

/// tab | Python

In an activated Python 3.11 or later virtual environment, install Gamut.

```bash
python -m pip install bijective-gamut
```

Save the code below as `sweep.py` and run `python sweep.py`.

[Source](https://github.com/bijective-systems-org/gamut/blob/main/examples/00_readme.py)

```python
import gamut

# Values at the same position belong to the same run.
alpha = [0.0, 2.0, 4.0]
cl = [0.0, 0.22, 0.44]

with gamut.create(
    "first.gamut",
    writer="example sweep",
    parameters={"alpha": {"units": "degree", "role": "condition"}},
    scalars={"cl": "1"},
) as study:
    study.add_runs({"alpha": alpha, "cl": cl})

with gamut.open("first.gamut") as study:
    lift = study.get_scalar("cl")

print("cl:", " ".join(f"{value:.2f}" for value in lift))
```

///

/// tab | MATLAB

[Install for MATLAB](install.md). Save the code below as `sweep.m` in
MATLAB's current folder, then enter `sweep` in the Command Window.

[Source](https://github.com/bijective-systems-org/gamut/blob/main/examples/matlab/sweep.m)

```matlab
% Values at the same position belong to the same run.
alpha = [0; 2; 4];
cl = [0; 0.22; 0.44];

study = gamut.create('first.gamut', 'writer', 'example sweep', ...
    'parameters', struct('alpha', struct('units', 'degree', 'role', 'condition')), ...
    'scalars', struct('cl', '1'));
study.addRuns(struct('alpha', alpha, 'cl', cl));
study.close();

study = gamut.open('first.gamut');
lift = study.getScalar('cl');
study.close();

fprintf('cl: %s\n', strjoin(compose('%.2f', lift), ' '));
```

///

/// tab | Julia

[Install for Julia](install.md). Save the code below as `sweep.jl`. Set
`GAMUT_LIBRARY` to the path of the Gamut core library from the install
steps, then run the program. These commands are for Linux and macOS.

```bash
export GAMUT_LIBRARY=/path/to/libgamut3.so    # libgamut3.dylib on macOS
julia sweep.jl
```

In PowerShell on Windows, use the DLL from the extracted core archive.

```powershell
$env:GAMUT_LIBRARY = "C:\path\to\gamut-core\bin\gamut3.dll"
julia sweep.jl
```

[Source](https://github.com/bijective-systems-org/gamut/blob/main/examples/julia/sweep.jl)

```julia
using GamutFile
using Printf

# Values at the same position belong to the same run.
alpha = [0.0, 2.0, 4.0]
cl = [0.0, 0.22, 0.44]

GamutFile.create("first.gamut"; writer="example sweep",
                 parameters=Dict("alpha" => (units="degree", role="condition")),
                 scalars=Dict("cl" => "1")) do study
    GamutFile.add_runs!(study, Dict("alpha" => alpha, "cl" => cl))
end

lift = GamutFile.open("first.gamut") do study
    GamutFile.get_scalar(study, "cl")
end

println("cl: ", join([@sprintf("%.2f", value) for value in lift], " "))
```

///

/// tab | C++

[Install for C++](install.md), or unpack the `gamut-core` archive for
your platform from a [release](https://github.com/bijective-systems-org/gamut/releases).
Save the code below as `sweep.cpp`. Set `PREFIX` to the folder that holds
Gamut's `include` and `lib` folders. These commands are for Linux and
macOS.

```bash
PREFIX=/path/to/gamut-core
c++ -std=c++17 sweep.cpp -I"$PREFIX/include" -L"$PREFIX/lib" -lgamut3 -Wl,-rpath,"$PREFIX/lib" -o sweep
./sweep
```

On Windows, open the [x64 Native Tools Command Prompt for Visual Studio](https://learn.microsoft.com/en-us/cpp/build/building-on-the-command-line).
Enter `powershell`, then `cl` to check the banner says `for x64`.
Change to the folder with `sweep.cpp`.

```powershell
$PREFIX = "C:\path\to\gamut-core"
$env:PATH = "$PREFIX\bin;$env:PATH"
cl /std:c++17 /EHsc sweep.cpp /I "$PREFIX\include" /link "/LIBPATH:$PREFIX\lib" gamut3.lib
.\sweep.exe
```

[Source](https://github.com/bijective-systems-org/gamut/blob/main/examples/cpp/sweep.cpp)

```cpp
#include <cstdio>
#include <vector>

#include <gamut/gamut.hpp>

int main() {
  // Values at the same position belong to the same run.
  const std::vector<double> alpha = {0, 2, 4};
  const std::vector<double> cl = {0, 0.22, 0.44};

  auto study = gamut::create("first.gamut", "example sweep");
  study.declare_parameter("alpha", "condition", "degree");
  study.declare_scalar("cl", "1");
  study.add_runs({{"alpha", alpha}, {"cl", cl}});
  study.close();

  study = gamut::open("first.gamut");
  const auto lift = study.get_scalar("cl");

  std::printf("cl:");
  for (const double value : lift) std::printf(" %.2f", value);
  std::printf("\n");
}
```

///

/// tab | Rust

Create a project with `cargo new sweep`. Add the `bijective-gamut`
dependency to its `Cargo.toml` as shown in
[Install for Rust](install.md), and replace `src/main.rs` with the code
below. From the `sweep` folder, set the path to the Gamut core library
and run the program. These commands are for Linux and macOS.

```bash
export GAMUT_LIB_DIR=/path/to/gamut-core/lib
export LD_LIBRARY_PATH="$GAMUT_LIB_DIR"    # DYLD_LIBRARY_PATH on macOS
cargo run
```

In PowerShell on Windows, use the same project.

```powershell
$PREFIX = "C:\path\to\gamut-core"
$env:GAMUT_LIB_DIR = "$PREFIX\lib"
$env:PATH = "$PREFIX\bin;$env:PATH"
cargo run
```

[Source](https://github.com/bijective-systems-org/gamut/blob/main/examples/rust/sweep.rs)

```rust
fn main() -> Result<(), gamut::Error> {
    // Values at the same position belong to the same run.
    let alpha = vec![0.0, 2.0, 4.0];
    let cl = vec![0.0, 0.22, 0.44];

    let mut study = gamut::create("first.gamut", "example sweep", "", "")?;
    study.declare_parameter("alpha", "condition", "degree")?;
    study.declare_scalar("cl", "1")?;
    study.add_runs(&[("alpha", alpha.into()), ("cl", cl.into())], &[])?;
    study.close()?;

    let study = gamut::open("first.gamut")?;
    let lift = study.get_scalar("cl", gamut::Selection::All)?;

    print!("cl:");
    for value in lift {
        print!(" {value:.2}");
    }
    println!();
    Ok(())
}
```

///

The program prints one lift coefficient per run, in order.

```text
cl: 0.00 0.22 0.44
```

## Inspect and validate

The `gamut` command comes with the Python package
(`python -m pip install bijective-gamut`) and reads files written from
any of these languages. Run these commands in the folder with `first.gamut`.

```console
$ gamut info first.gamut
first.gamut: table, 3 runs
  parameters  alpha [degree] 0 to 4
  results     cl [1]
  file        ... kB
$ gamut validate first.gamut
no errors, no warnings
```

Use a name from the `results` line, such as `cl`, in the scalar read above.
`validate` checks the file against the format rules. It cannot tell
whether 0.44 is the right lift coefficient.

## Add a fourth run

Change the program to write a second file with one more run, at 6 degrees
with a lift coefficient of 0.66.

1. Add `6.0` to the end of the `alpha` list and `0.66` to the end of the
   `cl` list, with the separator the list already uses. Both are now
   fourth, so they belong to the same run.
2. Change `first.gamut` to `four-runs.gamut` in both places. Creating a
   file at a path that already exists is refused, so the first file stays
   as it was.
3. Add the line for your language directly below the line that opens the
   file for reading. It reads the fourth value of `alpha` and its unit,
   both by name.

/// tab | Python

Indent this line to match the `lift` line below it.

`print(f"{study.get_parameter('alpha')[3]:g} {study.describe('alpha')['units']}")`

Positions start at 0. The fourth value is at position 3.

///

/// tab | MATLAB

`angles = study.getParameter('alpha'); fprintf('%g %s\n', angles(4), study.describe('alpha').units);`

Positions count from 1, so the fourth value is at position 4.

///

/// tab | Julia

`@printf("%g %s\n", GamutFile.get_parameter(study, "alpha")[4], GamutFile.describe(study, "alpha")["units"])`

Positions count from 1, so the fourth value is at position 4.

///

/// tab | C++

`std::printf("%g %s\n", study.get_parameter<double>("alpha")[3], study.describe("alpha")["units"].c_str());`

Positions start at 0. The fourth value is at position 3.

///

/// tab | Rust

`println!("{} {}", study.get_parameter::<f64>("alpha", gamut::Selection::All)?[3], study.describe("alpha")?["units"]);`

Positions start at 0. The fourth value is at position 3.

///

Run the program again. It prints `6 degree`, then
`cl: 0.00 0.22 0.44 0.66`. Use a new filename each time you repeat the exercise.

Now check the new file. `gamut info four-runs.gamut` reports 4 runs and
`alpha [degree] 0 to 6`. `gamut validate four-runs.gamut` reports
`no errors, no warnings`.

[Next: record a run that failed](guide/01-run-tables.md)
