# 1. Run tables

In [First file](../first-file.md), every run had a result. This page shows
how to record a run that failed and select the runs that converged.

## One failed run

Suppose the next run, at 8 degrees, fails and gives no lift coefficient.
Keep its row, so the file still shows which angle failed.

| `alpha` (degrees) | `status` | `cl` (dimensionless) |
|---:|---|---:|
| 4 | converged | 0.44 |
| 6 | converged | 0.66 |
| **8** | **failed** | **NaN** |

`status` is a *label*, a column that stores a category name for each run.
Here `converged` means that the solver, the program that computes the
results, settled on a solution. `failed` means that it did not.

NaN, short for “not a number”, marks the missing result. A zero would be
misleading because 0 is a possible lift coefficient. Select the two rows
with `status == converged` to read just the successful runs.

## Practice with a larger study

The practice program writes a new file, `polar.gamut`, with 18 runs. It
combines three Mach numbers (`mach`, the air speed divided by the speed of
sound) with six angles of attack. Each run has a lift coefficient (`cl`)
and a drag coefficient (`cd`). Simple formulas stand in for a solver, and
the program marks the run at Mach 0.8 and 8 degrees as failed.

Set up your language as in [First file](../first-file.md). Each link below
opens the complete program on GitHub, where you can download that one
file. Run it in a directory without a `polar.gamut` file.

/// tab | Python

Download [`01_run_table.py`](https://github.com/bijective-systems-org/gamut/blob/main/examples/01_run_table.py)
and run it in the environment where Gamut is installed.

```bash
python 01_run_table.py
```

///

/// tab | MATLAB

Download [`run_table.m`](https://github.com/bijective-systems-org/gamut/blob/main/examples/matlab/run_table.m)
to MATLAB's current folder, then enter `run_table` in the Command Window.

///

/// tab | Julia

Download [`run_table.jl`](https://github.com/bijective-systems-org/gamut/blob/main/examples/julia/run_table.jl)
and run it with `GAMUT_LIBRARY` set as in First file.

```bash
julia run_table.jl
```

///

/// tab | C++

Download [`run_table.cpp`](https://github.com/bijective-systems-org/gamut/blob/main/examples/cpp/run_table.cpp).
On Windows, repeat the x64 PowerShell commands in
[First file](../first-file.md) with `run_table.cpp` and `.\run_table.exe`.
On Linux or macOS, keep `PREFIX` set as before.

```bash
c++ -std=c++17 run_table.cpp -I"$PREFIX/include" -L"$PREFIX/lib" -lgamut3 -Wl,-rpath,"$PREFIX/lib" -o run_table
./run_table
```

///

/// tab | Rust

Download [`run_table.rs`](https://github.com/bijective-systems-org/gamut/blob/main/examples/rust/run_table.rs).
Use it to replace `src/main.rs` in the project from First file, then run
it with the same library settings.

```bash
cargo run
```

///

Each program prints:

```text
18 runs; Wing A polar
lift at Mach 0.7: -0.308 0.000 0.308 0.616 0.924 1.232
failed: Mach 0.8, alpha 8 degree
reference area: 12.5 m2
```

The title calls the study a polar, a set of lift and drag coefficients
over a range of angles. The reference area is the wing area that lift and
drag coefficients are based on, and `m2` is how the file writes m². The
next two sections explain the program in parts.

## Writing

The program first declares everything the file will hold. Each input and
result has a name and a unit. The `status` label lists its two category
names.

/// tab | Python

```python
with gamut.create("polar.gamut", writer="example sweep",
                   parameters={"mach": {"units": "1", "role": "condition"},
                               "alpha": {"units": "degree", "role": "condition"}},
                   labels={"status": {"role": "status", "categories": ["converged", "failed"]}},
                   scalars={"cl": "1", "cd": "1"},
                   constants={"reference_area": (12.5, "m2")},
                   title="Wing A polar") as study:
```

///

/// tab | MATLAB

```matlab
study = gamut.create('polar.gamut', 'writer', 'example sweep', ...
    'parameters', struct('mach', struct('units', '1', 'role', 'condition'), ...
                         'alpha', struct('units', 'degree', 'role', 'condition')), ...
    'labels', struct('status', struct('role', 'status', 'categories', {{'converged', 'failed'}})), ...
    'scalars', struct('cl', '1', 'cd', '1'), ...
    'constants', struct('reference_area', {{12.5, 'm2'}}), ...
    'title', 'Wing A polar');
```

///

/// tab | Julia

```julia
GamutFile.create("polar.gamut"; writer="example sweep",
              parameters=Dict("mach" => (units="1", role="condition"),
                              "alpha" => (units="degree", role="condition")),
              labels=Dict("status" => (role="status", categories=["converged", "failed"])),
              scalars=Dict("cl" => "1", "cd" => "1"),
              constants=Dict("reference_area" => (12.5, "m2")),
              title="Wing A polar") do study
```

///

/// tab | C++

```cpp
auto study = gamut::create("polar.gamut", "example sweep");
study.declare_parameter("mach", "condition", "1");
study.declare_parameter("alpha", "condition", "degree");
study.declare_label("status", "status", {"converged", "failed"});
study.declare_scalar("cl", "1");
study.declare_scalar("cd", "1");
study.set_constant("reference_area", 12.5, "m2");
study.set_attribute("title", "Wing A polar");
```

///

/// tab | Rust

```rust
let mut study = gamut::create("polar.gamut", "example sweep", "", "")?;
study.declare_parameter("mach", "condition", "1")?;
study.declare_parameter("alpha", "condition", "degree")?;
study.declare_label("status", "status", &["converged", "failed"])?;
study.declare_scalar("cl", "1")?;
study.declare_scalar("cd", "1")?;
study.set_constant("reference_area", 12.5, "m2")?;
study.set_attribute("title", "Wing A polar")?;
```

///

A *parameter* is an input. Both parameters have the role `condition`
because they describe how the wing was tested. A *scalar* stores one
result per run, as in First file. A *constant*, such as the reference
area, is one value for the whole study.

Every parameter, scalar and constant needs a unit. Write `1` for a
dimensionless value and `m s-1` for m/s. Gamut checks how a unit is
written but has no list of unit names, so a typo like `dgree` can pass.
[Check the declared units](08-reading-parts.md#units) before using a file
from someone else.

The program then adds one run at a time, giving each value by name. The
failed run keeps its `mach` and `alpha`, has the status `failed`, and has
NaN for both results.

/// tab | Python

```python
for mach in (0.6, 0.7, 0.8):
    for alpha in range(-2, 9, 2):
        cl = 0.11 * alpha / np.sqrt(1 - mach**2)        # stand-in for a solver
        cd = 0.008 + 0.04 * cl**2
        failed = mach == 0.8 and alpha == 8
        study.add_run({"mach": mach, "alpha": float(alpha),
                       "status": "failed" if failed else "converged",
                       "cl": np.nan if failed else cl, "cd": np.nan if failed else cd})
```

///

/// tab | MATLAB

```matlab
for mach = [0.6 0.7 0.8]
    for alpha = -2:2:8
        cl = 0.11 * alpha / sqrt(1 - mach^2);           % stand-in for a solver
        cd = 0.008 + 0.04 * cl^2;
        if mach == 0.8 && alpha == 8
            study.addRun(struct('mach', mach, 'alpha', alpha, 'status', 'failed', 'cl', NaN, 'cd', NaN));
        else
            study.addRun(struct('mach', mach, 'alpha', alpha, 'status', 'converged', 'cl', cl, 'cd', cd));
        end
    end
end
study.close();
```

///

/// tab | Julia

```julia
    for mach in (0.6, 0.7, 0.8), alpha in -2.0:2.0:8.0
        cl = 0.11 * alpha / sqrt(1 - mach^2)          # stand-in for a solver
        cd = 0.008 + 0.04 * cl^2
        failed = mach == 0.8 && alpha == 8
        GamutFile.add_run!(study, Dict("mach" => mach, "alpha" => alpha,
                                   "status" => failed ? "failed" : "converged",
                                   "cl" => failed ? NaN : cl, "cd" => failed ? NaN : cd))
    end
end
```

///

/// tab | C++

```cpp
for (const double mach : {0.6, 0.7, 0.8}) {
  for (int alpha = -2; alpha <= 8; alpha += 2) {
    const double cl = 0.11 * alpha / std::sqrt(1 - mach * mach);  // stand-in for a solver
    const double cd = 0.008 + 0.04 * cl * cl;
    const bool failed = mach == 0.8 && alpha == 8;
    study.add_run({{"mach", mach}, {"alpha", double(alpha)},
                   {"status", failed ? "failed" : "converged"},
                   {"cl", failed ? NAN : cl}, {"cd", failed ? NAN : cd}});
  }
}
study.close();
```

///

/// tab | Rust

```rust
for mach in [0.6_f64, 0.7, 0.8] {
    for alpha in (-2..=8).step_by(2).map(f64::from) {
        let cl = 0.11 * alpha / (1.0 - mach * mach).sqrt(); // stand-in for a solver
        let cd = 0.008 + 0.04 * cl * cl;
        let failed = mach == 0.8 && alpha == 8.0;
        study.add_run(&[("mach", mach.into()), ("alpha", alpha.into()),
                        ("status", if failed { "failed" } else { "converged" }.into()),
                        ("cl", if failed { f64::NAN } else { cl }.into()),
                        ("cd", if failed { f64::NAN } else { cd }.into())], &[])?;
    }
}
study.close()?;
```

///

A result left out of a run is also stored as NaN. Every run must have all
its parameters and labels. Check the spelling of a status, because a new
name such as `convereged` is added as another category without an error.

Give a label by its name. An integer given for a label is a code, the
place of the name in the label's list, counted from 0. In this file 0 is
`converged` and 1 is `failed`. A solver's flag that is 1 for a converged
run would be stored the wrong way round, so turn it into names first.

Closing the file finishes it. Python closes it at the end of the `with`
block and Julia at the end of the `do` block. MATLAB, C++ and Rust call
`close`.

## Reading selected runs {#reading}

To find out which run failed, select rows by status. The condition
`status == failed` matches one row. The program uses that selection to
read both `mach` and `alpha`, so the two values come from the same run.

| Mach | Angle of attack (degrees) | Status | Matches `status == failed` |
|---:|---:|---|---|
| 0.8 | 4 | converged | |
| 0.8 | 6 | converged | |
| **0.8** | **8** | **failed** | **Yes** |

Shown are the last three rows of the study.

/// tab | Python

```python
with gamut.open("polar.gamut") as study:
    print(f"{study.row_count} runs; {study.describe()['title']}")
    cl = study.get_scalar("cl", rows=study.select("mach == 0.7"))
    print("lift at Mach 0.7:", " ".join(f"{v:.3f}" for v in cl))
    failed = study.select("status == failed")
    mach, alpha = study.get_parameter("mach", rows=failed), study.get_parameter("alpha", rows=failed)
    print(f"failed: Mach {mach[0]:.1f}, alpha {alpha[0]:g} degree")
    area = study.get_constant("reference_area")
    print(f"reference area: {area:g} {study.describe('reference_area')['units']}")
```

///

/// tab | MATLAB

```matlab
study = gamut.open('polar.gamut');
fprintf('%d runs; %s\n', study.rowCount(), study.describe().title);
cl = study.getScalar('cl', 'rows', study.select('mach == 0.7'));
fprintf('lift at Mach 0.7: %s\n', strjoin(compose('%.3f', cl), ' '));
failed = study.select('status == failed');
mach = study.getParameter('mach', 'rows', failed);
alpha = study.getParameter('alpha', 'rows', failed);
fprintf('failed: Mach %.1f, alpha %g degree\n', mach, alpha);
fprintf('reference area: %g %s\n', study.getConstant('reference_area'), study.describe('reference_area').units);
study.close();
```

///

/// tab | Julia

```julia
GamutFile.open("polar.gamut") do study
    println(study.row_count, " runs; ", GamutFile.describe(study)["title"])
    cl = GamutFile.get_scalar(study, "cl"; rows=GamutFile.select(study, "mach == 0.7"))
    println("lift at Mach 0.7: ", join((@sprintf("%.3f", v) for v in cl), " "))
    failed = GamutFile.select(study, "status == failed")
    mach = GamutFile.get_parameter(study, "mach"; rows=failed)
    alpha = GamutFile.get_parameter(study, "alpha"; rows=failed)
    @printf("failed: Mach %.1f, alpha %g degree\n", mach[1], alpha[1])
    @printf("reference area: %g %s\n", GamutFile.get_constant(study, "reference_area"),
            GamutFile.describe(study, "reference_area")["units"])
end
```

///

/// tab | C++

```cpp
study = gamut::open("polar.gamut");
std::printf("%lld runs; %s\n", (long long)study.row_count(), study.describe()["title"].c_str());
const std::vector<double> cl = study.get_scalar("cl", study.select("mach == 0.7"));
std::printf("lift at Mach 0.7:");
for (const double v : cl) std::printf(" %.3f", v);
std::printf("\n");
const auto failed = study.select("status == failed");
const double mach = study.get_parameter<double>("mach", failed)[0];
const double alpha = study.get_parameter<double>("alpha", failed)[0];
std::printf("failed: Mach %.1f, alpha %g degree\n", mach, alpha);
std::printf("reference area: %g %s\n", study.get_constant<double>("reference_area"),
            study.describe("reference_area")["units"].c_str());
```

///

/// tab | Rust

```rust
let study = gamut::open("polar.gamut")?;
println!("{} runs; {}", study.row_count()?, study.describe("")?["title"]);
let cl = study.get_scalar("cl", study.select("mach == 0.7")?)?;
println!("lift at Mach 0.7:{}", cl.iter().map(|v| format!(" {v:.3}")).collect::<String>());
let failed = study.select("status == failed")?;
let mach: Vec<f64> = study.get_parameter("mach", failed.clone())?;
let alpha: Vec<f64> = study.get_parameter("alpha", failed)?;
println!("failed: Mach {:.1}, alpha {} degree", mach[0], alpha[0]);
println!("reference area: {} {}", study.get_constant::<f64>("reference_area")?,
         study.describe("reference_area")?["units"]);
```

///

The condition `mach == 0.7` works the same way and gives the six lift
coefficients in the second line of output. `describe` looks up the unit
of the reference area by name.

### Try another selection

1. In the reading part of the program, change `mach == 0.7` to
   `mach == 0.8`. Change the printed text to `lift at Mach 0.8` as well.
2. Run the program in a fresh directory or change both occurrences of
   `polar.gamut` to a new filename. The last of the six lift coefficients is
   now NaN, from the failed run.
3. Change the condition to `mach == 0.8 and status == converged`. Use
   a fresh output path and run the program once more. It now prints five lift
   coefficients, without the failed run.

[Selecting runs](../reference/selecting.md) lists the other comparisons.

### Check the file

`gamut validate` reports the failed run and its two missing results as
warnings. The file is still valid. The command comes with the Python
package and counts rows from 0, so row 17 is the 18th run.

```console
$ gamut validate polar.gamut
no errors, 3 warnings
  W2 status: 1 row is not converged (1 failed), the first row 17 (counting from 0); tools that train on the file may leave such rows out or refuse the file
  W3 cd: 1 value is missing or not finite, the first at row 17 (counting from 0)
  W3 cl: 1 value is missing or not finite, the first at row 17 (counting from 0)
```

## Notes

- `create` refuses a path that exists and leaves that file as it was. To
  add runs to an existing study, open it to append: `mode="a"` in Python
  and Julia, `'mode', 'a'` in MATLAB, `gamut::open(path, "a")` in C++,
  `gamut::open_append(path)` in Rust. [Combining files](09-combining-files.md#notes)
  explains what happens if appending is interrupted.
- Row IDs belong to the file. Extracting runs keeps their IDs.
  Appending them to a different file assigns new IDs there.
- `add_run` adds one run and `add_runs` adds many from columns, as in
  First file. MATLAB names them `addRun` and `addRuns`, and Julia names
  them `add_run!` and `add_runs!`.
- Each column adds storage of its own, and above about 2,500 columns the
  file grows faster than their number: 10,000 results of 20 runs take 175 MB.
  Store thousands of inputs per run as one array, and thousands of results
  as a field on a mesh.

Next: [one mesh](02-one-mesh.md).
