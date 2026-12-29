# First file

If someone sent you a file, start with [Inspect a file](inspect.md).
To make a study, choose your language below. These examples write
`gamut/2`, the default for new studies in Gamut 3.1. If your recipient
uses older software, [check which format it reads](concepts/formats.md).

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

Declare the names and units when you create the file. The input has the
role `condition` because it describes how the wing was tested. Use `1`
for a dimensionless value. `source` says where the numbers come from, such as
the name of your program. Each run then gives a value for every name.

Each program below is complete, so you can copy it without downloading
the repository. Run it in a directory without a `first.gamut` file. It
writes the three runs, closes the file, then reopens it and reads all of
`cl`.

/// tab | Python

In an activated Python 3.11 or later virtual environment, install Gamut.

```bash
python -m pip install bijective-gamut
```

Save the code below as `sweep.py` and run `python sweep.py`.

[Source](https://github.com/bijective-systems-org/gamut/blob/main/examples/00_readme.py)

```python
import gamut

with gamut.create("first.gamut", source="example sweep",
                  inputs={"alpha": {"units": "degree", "role": "condition"}},
                  results={"cl": "1"}) as study:
    for alpha, cl in ((0.0, 0.0), (2.0, 0.22), (4.0, 0.44)):
        study.add_run({"alpha": alpha, "cl": cl})

with gamut.open("first.gamut") as study:
    print(study)
    lift = study.values("cl")

print("cl:", " ".join(f"{value:.2f}" for value in lift))
```

///

/// tab | MATLAB

[Install for MATLAB](install.md). Save the code below as `sweep.m` in
MATLAB's current folder, then enter `sweep` in the Command Window.

[Source](https://github.com/bijective-systems-org/gamut/blob/main/examples/matlab/sweep.m)

```matlab
% Values at the same position belong to the same run.
alpha = [0 2 4];
cl = [0 0.22 0.44];

study = gamut.create('first.gamut', source="example sweep", ...
    inputs=struct('alpha', struct('units', 'degree', 'role', 'condition')), ...
    results=struct('cl', '1'));
for k = 1:numel(alpha)
    study.addRun(struct('alpha', alpha(k), 'cl', cl(k)));
end
study.close();

study = gamut.open('first.gamut');
disp(study)
lift = study.values('cl');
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

GamutFile.create("first.gamut"; source="example sweep",
                 inputs=(alpha=(units="degree", role="condition"),),
                 results=(cl="1",)) do study
    for (alpha, cl) in ((0.0, 0.0), (2.0, 0.22), (4.0, 0.44))
        GamutFile.add_run!(study, (; alpha, cl))
    end
end

lift = GamutFile.open("first.gamut") do study
    println(study)
    GamutFile.values(study, "cl")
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
#include <iostream>
#include <utility>
#include <vector>

#include <gamut/study.hpp>

int main() {
  const std::vector<std::pair<double, double>> runs = {{0, 0}, {2, 0.22}, {4, 0.44}};  // alpha, cl

  auto sweep = gamut::create_study("first.gamut");
  sweep.set("source", "example sweep");
  sweep.input("alpha", {{"units", "degree"}, {"role", "condition"}});
  sweep.result("cl", "1");
  for (const auto& [alpha, cl] : runs) sweep.add_run({{"alpha", alpha}, {"cl", cl}});
  sweep.close();

  const auto study = gamut::open_study("first.gamut");
  std::cout << study << "\n";
  const auto lift = study.values("cl");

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
use gamut::study;

fn main() -> Result<(), gamut::Error> {
    let runs = [(0.0, 0.0), (2.0, 0.22), (4.0, 0.44)]; // alpha, cl

    let mut sweep = study::create("first.gamut")?;
    sweep.set("source", "example sweep")?;
    sweep.input("alpha", &[("units", "degree".into()), ("role", "condition".into())])?;
    sweep.result("cl", "1")?;
    for (alpha, cl) in runs {
        sweep.add_run(&[("alpha", alpha.into()), ("cl", cl.into())], &[])?;
    }
    sweep.close()?;

    let study = study::open("first.gamut")?;
    println!("{study}");
    let lift = study.values::<f64>("cl", ..)?;

    print!("cl:");
    for value in lift.values {
        print!(" {value:.2}");
    }
    println!();
    Ok(())
}
```

///

Each program prints what the file holds, then one lift coefficient per run, in
order.

```text
Study 'first.gamut' (gamut/2)
  rows      3, IDs 0, 1, 2
  inputs    alpha  degree  one per row, condition
  results   cl     1       one per row
  source    example sweep
cl: 0.00 0.22 0.44
```

The values come as an array with one entry per run, ready for a plot or a
fit.

## Inspect and validate

The `gamut` command comes with the Python package
(`python -m pip install bijective-gamut`) and reads files written from
any of these languages. Run these commands in the folder with `first.gamut`.

```console
$ gamut info first.gamut
Study 'first.gamut' (gamut/2, version 3.1)
  rows      3, IDs 0, 1, 2
  inputs    alpha  degree  one per row, condition
  results   cl     1       one per row
  source    example sweep
  identity  ... revision 1
  made      ... with Gamut ...
  marking   none declared
  checked   what the file declares; gamut validate checks every value
$ gamut validate first.gamut
gamut/2: no errors
```

Each line gives a name, its unit and where its values belong. Use the name
to read the values, as the program does with `cl`. `validate` checks the
file against the format rules. It cannot tell whether 0.44 is the right
lift coefficient.

## Add a fourth run

Change the program to write a second file with one more run, at 6 degrees
with a lift coefficient of 0.66.

1. Add the run to the data at the top of the program or, in Python and Julia, to the
   list that the loop goes through, with the separator the list already uses.
2. Change `first.gamut` to `four-runs.gamut` in both places. Creating a
   file at a path that already exists is refused, so the first file stays
   as it was.
3. Add the line for your language directly below the line that opens the
   file for reading. It reads the fourth value of `alpha` and its unit,
   both by name.

/// tab | Python

Indent this line to match the `print(study)` line below it.

`print(f"{study.values('alpha', rows=3):g} {study.describe('alpha').units}")`

Positions start at 0. The fourth value is at position 3.

///

/// tab | MATLAB

`fprintf('%g %s\n', study.values('alpha', rows=4), study.describe('alpha').units);`

Positions count from 1, so the fourth value is at position 4.

///

/// tab | Julia

`@printf("%g %s\n", GamutFile.values(study, "alpha"; rows=4), GamutFile.describe(study, "alpha").units)`

Positions count from 1, so the fourth value is at position 4.

///

/// tab | C++

`std::printf("%g %s\n", study.values("alpha", gamut::row(3))[0], study.describe("alpha").units.c_str());`

Positions start at 0. The fourth value is at position 3.

///

/// tab | Rust

`println!("{} {}", study.values::<f64>("alpha", study::row(3))?[0], study.describe("alpha")?.units.unwrap_or_default());`

Positions start at 0. The fourth value is at position 3.

///

Run the program again. It prints `6 degree`, the study with its 4 rows and
`cl: 0.00 0.22 0.44 0.66`. Use a new filename each time you repeat the exercise.

Now check the new file. `gamut info four-runs.gamut` reports 4 rows and the
values 0 to 6 for `alpha`. `gamut validate four-runs.gamut` reports
`no errors, no warnings`.

## Next

- [Record a run that failed](guide/01-run-tables.md).
- [Store a field on a mesh and plot one run](guide/02-one-mesh.md).
