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
misleading because 0 is a possible lift coefficient. Choose the two rows
whose status is `converged` to read just the successful runs.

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
with gamut.create("polar.gamut", source="example sweep",
                  inputs={"mach": {"units": "1", "role": "condition"},
                          "alpha": {"units": "degree", "role": "condition"}},
                  labels={"status": {"role": "status", "categories": ["converged", "failed"]}},
                  results={"cl": "1", "cd": "1"},
                  constants={"reference_area": (12.5, "m2")},
                  title="Wing A polar") as study:
```

///

/// tab | MATLAB

```matlab
study = gamut.create('polar.gamut', source="example sweep", ...
    inputs=struct('mach', struct('units', '1', 'role', 'condition'), ...
                  'alpha', struct('units', 'degree', 'role', 'condition')), ...
    labels=struct('status', struct('role', 'status', 'categories', ["converged" "failed"])), ...
    results=struct('cl', '1', 'cd', '1'), ...
    constants=struct('reference_area', {{12.5, 'm2'}}), ...
    title="Wing A polar");
```

///

/// tab | Julia

```julia
GamutFile.create("polar.gamut"; source="example sweep",
                 inputs=(mach=(units="1", role="condition"),
                         alpha=(units="degree", role="condition")),
                 labels=(status=(role="status", categories=["converged", "failed"]),),
                 results=(cl="1", cd="1"),
                 constants=(reference_area=(12.5, "m2"),),
                 title="Wing A polar") do study
```

///

/// tab | C++

```cpp
auto polar = gamut::create_study("polar.gamut");
polar.set("source", "example sweep");
polar.set("title", "Wing A polar");
polar.input("mach", {{"units", "1"}, {"role", "condition"}});
polar.input("alpha", {{"units", "degree"}, {"role", "condition"}});
polar.label("status", {{"role", "status"}, {"categories", {"converged", "failed"}}});
polar.result("cl", "1");
polar.result("cd", "1");
polar.constant("reference_area", 12.5, "m2");
```

///

/// tab | Rust

```rust
let mut polar = study::create("polar.gamut", "gamut/1")?;
polar.set("source", "example sweep")?;
polar.set("title", "Wing A polar")?;
polar.input("mach", &[("units", "1".into()), ("role", "condition".into())])?;
polar.input("alpha", &[("units", "degree".into()), ("role", "condition".into())])?;
polar.label("status", &[("role", "status".into()), ("categories", ["converged", "failed"].into())])?;
polar.result("cl", "1")?;
polar.result("cd", "1")?;
polar.constant("reference_area", 12.5, "m2")?;
```

///

Every input says its role. Both inputs here are a `condition` because they describe how
the wing was tested. `condition` is for everything that is set for a run, also a mesh size or a
seed. The other roles are `design`, for what is built, and `time`. A *result* has
one value per run, as in First file. A *constant*, such as the reference
area, is one value for the whole study.

Every input, result and constant needs a unit. Write `1` for a
dimensionless value and `m s-1` for m/s. Gamut checks how a unit is
written but has no list of unit names, so a typo like `dgree` can pass.
[Check the declared units](08-reading-parts.md#units) before using a file
from someone else. `g` means gram, so give an acceleration in `m s-2`. No unit says that a
pressure is a gauge pressure, so say that in a
[description](11-several-meshes.md#say-what-the-numbers-mean) or a note. A word that a declaration does not know, such as `unit`
in place of `units`, is refused.

The program then adds one run at a time, giving each value by name. The
failed run keeps its `mach` and `alpha`, has the status `failed`, and has
NaN for both results.

/// tab | Python

```python
for mach in (0.6, 0.7, 0.8):
    for alpha in range(-2, 9, 2):
        cl = 0.11 * alpha / np.sqrt(1 - mach**2)        # stand-in for a solver
        cd = 0.008 + 0.04 * cl**2
        if mach == 0.8 and alpha == 8:
            study.add_run({"mach": mach, "alpha": alpha, "status": "failed", "cl": np.nan, "cd": np.nan})
        else:
            study.add_run({"mach": mach, "alpha": alpha, "status": "converged", "cl": cl, "cd": cd})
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
    for mach in (0.6, 0.7, 0.8), alpha in -2:2:8
        cl = 0.11 * alpha / sqrt(1 - mach^2)          # stand-in for a solver
        cd = 0.008 + 0.04 * cl^2
        if mach == 0.8 && alpha == 8
            GamutFile.add_run!(study, (; mach, alpha, status="failed", cl=NaN, cd=NaN))
        else
            GamutFile.add_run!(study, (; mach, alpha, status="converged", cl, cd))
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
    if (mach == 0.8 && alpha == 8)
      polar.add_run({{"mach", mach}, {"alpha", alpha}, {"status", "failed"}, {"cl", NAN}, {"cd", NAN}});
    else
      polar.add_run({{"mach", mach}, {"alpha", alpha}, {"status", "converged"}, {"cl", cl}, {"cd", cd}});
  }
}
polar.close();
```

///

/// tab | Rust

```rust
for mach in [0.6_f64, 0.7, 0.8] {
    for alpha in (-2..=8).step_by(2).map(f64::from) {
        let cl = 0.11 * alpha / (1.0 - mach * mach).sqrt(); // stand-in for a solver
        let cd = 0.008 + 0.04 * cl * cl;
        let (status, cl, cd) =
            if mach == 0.8 && alpha == 8.0 { ("failed", f64::NAN, f64::NAN) } else { ("converged", cl, cd) };
        polar.add_run(&[("mach", mach.into()), ("alpha", alpha.into()), ("status", status.into()),
                        ("cl", cl.into()), ("cd", cd.into())], &[])?;
    }
}
polar.close()?;
```

///

Every run gives all its inputs, labels and results. A name that is left out
is refused, so a forgotten value cannot pass for a missing one.

A `gamut/1` file stores that a result is missing and not why, so the label
says it. A `gamut/2` file keeps [the reason](12-missing-values.md) with each
value.

A label takes its category as text. Check the spelling of a status, because
a new name such as `convereged` is added as another category. A warning says so
where the label lists its categories, as here.

The status word can fit the work, such as `accepted` for a test point. In
`gamut/1`, though, `converged` is the one word that marks a run as usable:
`gamut validate` warns of every other, and a tool that trains on the file may leave
those runs out.

Closing the file finishes it. Python closes it at the end of the `with`
block and Julia at the end of the `do` block. MATLAB, C++ and Rust call
`close`.

## Reading selected runs {#reading}

To find out which run failed, read the status of every run and compare it
with `failed`. In Python the comparison gives true or false for each run,
which chooses the same row of every column.

| Mach | Angle of attack (degrees) | Status | Is it `failed`? |
|---:|---:|---|---|
| 0.8 | 4 | converged | |
| 0.8 | 6 | converged | |
| **0.8** | **8** | **failed** | **Yes** |

Shown are the last three rows of the study.

/// tab | Python

```python
with gamut.open("polar.gamut") as study:
    print(f"{study.n_rows} runs; {study.describe().title}")
    mach, alpha = study.values("mach"), study.values("alpha")
    cl = study.values("cl", rows=mach == 0.7)
    print("lift at Mach 0.7:", " ".join(f"{v:.3f}" for v in cl))
    failed = study.values("status") == "failed"
    print(f"failed: Mach {mach[failed][0]:.1f}, alpha {alpha[failed][0]:g} degree")
    area = study.values("reference_area")
    print(f"reference area: {area:g} {study.describe('reference_area').units}")
```

///

/// tab | MATLAB

```matlab
study = gamut.open('polar.gamut');
fprintf('%d runs; %s\n', study.nRows, study.describe().title);
mach = study.values('mach');
alpha = study.values('alpha');
cl = study.values('cl', rows=mach == 0.7);
fprintf('lift at Mach 0.7: %s\n', strjoin(compose('%.3f', cl), ' '));
failed = study.values('status') == "failed";
fprintf('failed: Mach %.1f, alpha %g degree\n', mach(failed), alpha(failed));
fprintf('reference area: %g %s\n', study.values('reference_area'), study.describe('reference_area').units);
study.close();
```

///

/// tab | Julia

```julia
GamutFile.open("polar.gamut") do study
    println(study.n_rows, " runs; ", GamutFile.describe(study).title)
    mach, alpha = GamutFile.values(study, "mach"), GamutFile.values(study, "alpha")
    cl = GamutFile.values(study, "cl"; rows=mach .== 0.7)
    println("lift at Mach 0.7: ", join((@sprintf("%.3f", v) for v in cl), " "))
    failed = GamutFile.values(study, "status") .== "failed"
    @printf("failed: Mach %.1f, alpha %g degree\n", mach[failed][1], alpha[failed][1])
    area = GamutFile.values(study, "reference_area")
    @printf("reference area: %g %s\n", area, GamutFile.describe(study, "reference_area").units)
end
```

///

/// tab | C++

```cpp
const auto study = gamut::open_study("polar.gamut");
std::printf("%lld runs; %s\n", (long long)study.n_rows(), study.describe().title.c_str());
const auto mach = study.values("mach"), alpha = study.values("alpha");
std::vector<int64_t> at_07;                                    // the rows at Mach 0.7
for (size_t row = 0; row < mach.size(); ++row)
  if (mach[row] == 0.7) at_07.push_back(int64_t(row));
std::printf("lift at Mach 0.7:");
for (const double v : study.values("cl", gamut::rows(at_07))) std::printf(" %.3f", v);
std::printf("\n");
const auto status = study.values<std::string>("status");
for (size_t row = 0; row < status.size(); ++row)
  if (status[row] == "failed") std::printf("failed: Mach %.1f, alpha %g degree\n", mach[row], alpha[row]);
std::printf("reference area: %g %s\n", study.values("reference_area")[0],
            study.describe("reference_area").units.c_str());
```

///

/// tab | Rust

```rust
let study = study::open("polar.gamut")?;
println!("{} runs; {}", study.n_rows()?, study.describe("")?.title.unwrap_or_default());
let mach = study.values::<f64>("mach", ..)?;
let at_07: Vec<usize> = (0..mach.len()).filter(|&row| mach[row] == 0.7).collect();
let cl = study.values::<f64>("cl", rows(&at_07))?;
println!("lift at Mach 0.7:{}", cl.values.iter().map(|v| format!(" {v:.3}")).collect::<String>());
let status = study.values::<String>("status", ..)?;
let alpha = study.values::<f64>("alpha", ..)?;
for row in (0..status.len()).filter(|&row| status[row] == "failed") {
    println!("failed: Mach {:.1}, alpha {} degree", mach[row], alpha[row]);
}
println!("reference area: {} {}", study.values::<f64>("reference_area", ..)?[0],
         study.describe("reference_area")?.units.unwrap_or_default());
```

///

`values` gives one value per run for an input, a result or a label, and the
one number of a constant. Its argument `rows` chooses runs: a position
counted from 0, a list of positions, a slice, or true or false for each run.
Here `mach == 0.7` chooses the six runs in the second line of output.
`describe` says what a name is, such as the unit of the reference area.

### Try another choice of runs

1. In the reading part of the program, change `mach == 0.7` to
   `mach == 0.8`. Change the printed text to `lift at Mach 0.8` as well.
2. Run the program in a fresh directory or change both occurrences of
   `polar.gamut` to a new filename. The last of the six lift coefficients is
   now NaN, from the failed run.
3. Leave the failed run out too. In Python, choose the rows with
   `(mach == 0.8) & (study.values("status") == "converged")`. Use
   a fresh output path and run the program once more. It now prints five lift
   coefficients.

For `gamut/1` files, [`select`](../reference/selecting.md) takes such a
condition as text, `"mach == 0.8 and status == converged"`.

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
  and Julia, `'mode', 'a'` in MATLAB, `gamut::add_to_study(path)` in C++,
  `study::add_to(path)` in Rust. [Combining files](09-combining-files.md#notes)
  explains what happens if appending is interrupted.
- Row IDs belong to the file. Extracting runs keeps their IDs.
  Appending them to a different file assigns new IDs there.
- `add_run` adds one run. Runs that are at hand as a table are added in a loop over
  its rows. For a pandas DataFrame that is
  `for run in table.to_dict("records"): study.add_run(run)`.
- For several meshes in a run, forces, spectra, descriptions or the reason why a value
  is missing, choose the other format, `gamut/2`
  ([two formats](../concepts/formats.md)).
- Each column adds storage of its own, and above about 2500 columns the
  file grows faster than their number: 10000 results of 20 runs take 175 MB.
  Store thousands of inputs per run as one input with a `length`, and thousands of results
  as a field on a mesh.

Next: [one mesh](02-one-mesh.md).
