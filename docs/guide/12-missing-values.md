# 12. Missing values

A solver diverges, a gauge comes off, a mesh fails, and some designs have no
bolt at all. A `gamut/2` file keeps the reason with each value that is
missing, so nobody has to guess later. A `gamut/1` file stores only that a
result is missing. There, give NaN and
[say the reason in a label](01-run-tables.md#one-failed-run).

## The five reasons {#the-reasons}

| Reason | Use it when | Example |
|---|---|---|
| `"failed"` | the value was tried and did not come out, or came out wrong | the solver diverged; a stress that you discard because the mesh has a sharp corner there |
| `"not observed"` | nobody computed or measured it | the probe was switched off in this run |
| `"withheld"` | there is a good value, and you do not give it | the supplier does not release it |
| `"not applicable"` | the run has nothing that could have a value | the force in a bolt of a design without bolts; the stress in an element that has been deleted |
| `"unspecified"` | it is missing and you do not know why | an empty cell in an old table |

These are the only words. Another one, such as `"diverged"`, is refused.
Results that [arrive later](exchange.md#add-results-that-arrive-later) can fill
the gaps of every reason but `"not applicable"`, where they are refused. Where they have no value
either, the reason that says more is kept, so `"failed"` takes the place of `"not observed"`. To take
back a reason or a value, write a [corrected study](exchange.md#add-runs).

A value that you do not trust can also stay, with a [label](01-run-tables.md#one-failed-run) that says so.

## Writing

The example has three brackets. The first is welded and has no bolt. The solver
gave no stress in one cell of the second. The mesher failed on the third.

/// tab | Python

```python
with gamut.create("brackets.gamut", format="gamut/2",
                  inputs={"width": {"units": "mm", "role": "design"}},
                  results={"mass": "kg", "bolt_force": "N", "stress": {"units": "MPa", "at": "cell"}},
                  meshes={"bracket": {"units": "mm", "varies": "mesh"}}) as study:
    study.add_run({"width": 20.0, "mass": 0.11, "bolt_force": "not applicable", "stress": [80.0, 95.0]},
                  mesh=strip(2))
    study.add_run({"width": 30.0, "mass": 0.16, "bolt_force": 410.0, "stress": [61.0, np.nan, 70.0]},
                  mesh=strip(3), reasons={"stress": "failed"})
    study.add_run({"width": 40.0, "mass": 0.21, "bolt_force": "failed"}, mesh="failed")
```

///

/// tab | MATLAB

```matlab
study = gamut.create('brackets.gamut', format="gamut/2", ...
    inputs=struct('width', struct('units', 'mm', 'role', 'design')), ...
    results=struct('mass', 'kg', 'bolt_force', 'N', 'stress', struct('units', 'MPa', 'at', 'cell')), ...
    meshes=struct('bracket', struct('units', 'mm', 'varies', 'mesh')));
study.addRun(struct('width', 20, 'mass', 0.11, 'bolt_force', "not applicable", 'stress', [80 95]), mesh=strip(2));
study.addRun(struct('width', 30, 'mass', 0.16, 'bolt_force', 410, 'stress', [61 NaN 70]), ...
    mesh=strip(3), reasons=struct('stress', "failed"));
study.addRun(struct('width', 40, 'mass', 0.21, 'bolt_force', "failed"), mesh="failed");
study.close();
```

///

/// tab | Julia

```julia
GamutFile.create("brackets.gamut"; format="gamut/2",
                 inputs=(width=(units="mm", role="design"),),
                 results=(mass="kg", bolt_force="N", stress=(units="MPa", at="cell")),
                 meshes=(bracket=(units="mm", varies="mesh"),)) do study
    GamutFile.add_run!(study, (width=20.0, mass=0.11, bolt_force="not applicable", stress=[80.0, 95.0]);
                       mesh=strip_of(2))
    GamutFile.add_run!(study, (width=30.0, mass=0.16, bolt_force=410.0, stress=[61.0, NaN, 70.0]);
                       mesh=strip_of(3), reasons=(stress="failed",))
    GamutFile.add_run!(study, (width=40.0, mass=0.21, bolt_force="failed"); mesh="failed")
end
```

///

/// tab | C++

```cpp
auto brackets = gamut::create_study("brackets.gamut", "gamut/2");
brackets.input("width", {{"units", "mm"}, {"role", "design"}});
brackets.result("mass", "kg");
brackets.result("bolt_force", "N");
brackets.result("stress", {{"units", "MPa"}, {"at", "cell"}});
brackets.mesh("bracket", {{"units", "mm"}, {"varies", "mesh"}});
brackets.add_run({{"width", 20.0}, {"mass", 0.11}, {"bolt_force", "not applicable"},
                  {"stress", std::vector<double>{80.0, 95.0}}}, strip(2));
brackets.add_run({{"width", 30.0}, {"mass", 0.16}, {"bolt_force", 410.0},
                  {"stress", std::vector<double>{61.0, NAN, 70.0}}}, strip(3), {}, {{"stress", "failed"}});
brackets.add_run({{"width", 40.0}, {"mass", 0.21}, {"bolt_force", "failed"}}, "failed");
brackets.close();
```

///

/// tab | Rust

```rust
let mut brackets = study::create("brackets.gamut")?;
brackets.input("width", &[("units", "mm".into()), ("role", "design".into())])?;
brackets.result("mass", "kg")?;
brackets.result("bolt_force", "N")?;
brackets.result("stress", &[("units", "MPa".into()), ("at", "cell".into())])?;
brackets.mesh("bracket", &[("units", "mm".into()), ("varies", "mesh".into())])?;
brackets.add_run(&[("width", 20.0.into()), ("mass", 0.11.into()), ("bolt_force", "not applicable".into()),
                   ("stress", vec![80.0, 95.0].into())], &[("bracket", &strip(2))])?;
brackets.add_run_as(&[("width", 30.0.into()), ("mass", 0.16.into()), ("bolt_force", 410.0.into()),
                      ("stress", vec![61.0, f64::NAN, 70.0].into())], &[("bracket", &strip(3))],
                    &RunIds::default(), &[("stress", "failed".into())])?;
brackets.add_run(&[("width", 40.0.into()), ("mass", 0.21.into()), ("bolt_force", "failed".into())],
                 &[("bracket", &"failed".into())])?;
brackets.close()?;
```

///

- **A whole result** has the reason in place of its value.
- **Some values of a result** are NaN, and `reasons` says why. Give one word for
  all that are NaN, or an array in the shape of the values with a reason where
  one is missing and `""` elsewhere. A single number with a reason beside it is
  refused, since it cannot be both.
- **A run without a mesh** has the reason in place of the mesh, and the results on
  that mesh are left out. This is for a mesh declared with `"varies": "mesh"`. A
  run that says nothing about its mesh is refused. This version of Gamut cannot add the mesh
  later, so give the repeated run as a new one, and say in a label or a note which one it repeats.
- **A number that stands for a missing value**, such as the 0 of a solver that stopped, is stored as
  that number. Make it NaN first.
- **A NaN without a reason** is stored as `"unspecified"`. Closing the study
  says for each such result how many there are, on standard error, in MATLAB
  as a warning and in Julia as a log message.
- **A whole number** (`int64`) and **an input** are never missing.
  [What only some runs have](#what-only-some-runs-have) is written by column.

## Reading

/// tab | Python

```python
with gamut.open("brackets.gamut") as study:
    print(study)
    width, force = study.values("width"), study.values("bolt_force")
    no_force, no_mesh = study.reasons("bolt_force"), study.reasons("bracket")     # "" where there is one
    for row in range(study.n_rows):
        bolt = no_force[row] or f"{force[row]:g} N"
        if no_mesh[row]:
            stress = f"no mesh, {no_mesh[row]}"
        else:
            stress = f"highest stress {np.nanmax(study.values('stress', rows=row)):g} MPa"
        print(f"{width[row]:g} mm: bolt force {bolt}; {stress}")
```

///

/// tab | MATLAB

```matlab
study = gamut.open('brackets.gamut');
disp(study)
width = study.values('width');
force = compose('%g N', study.values('bolt_force'));
noForce = study.reasons('bolt_force');                  % "" where there is one
noMesh = study.reasons('bracket');
force(noForce ~= "") = cellstr(noForce(noForce ~= ""));
for row = 1:study.nRows
    if noMesh(row) == ""
        stress = sprintf('highest stress %g MPa', max(study.values('stress', rows=row)));     % passes over NaN
    else
        stress = sprintf('no mesh, %s', noMesh(row));
    end
    fprintf('%g mm: bolt force %s; %s\n', width(row), force{row}, stress);
end
study.close();
```

///

/// tab | Julia

```julia
GamutFile.open("brackets.gamut") do study
    println(study)
    width, force = GamutFile.values(study, "width"), GamutFile.values(study, "bolt_force")
    no_force, no_mesh = GamutFile.reasons(study, "bolt_force"), GamutFile.reasons(study, "bracket")   # "" where there is one
    for row in 1:study.n_rows
        bolt = isempty(no_force[row]) ? @sprintf("%g N", force[row]) : no_force[row]
        stress = if isempty(no_mesh[row])
            @sprintf("highest stress %g MPa", maximum(filter(!isnan, GamutFile.values(study, "stress"; rows=row))))
        else
            "no mesh, " * no_mesh[row]
        end
        @printf("%g mm: bolt force %s; %s\n", width[row], bolt, stress)
    end
end
```

///

/// tab | C++

```cpp
const auto study = gamut::open_study("brackets.gamut");
std::cout << study << "\n";
const auto width = study.values("width"), force = study.values("bolt_force");
const auto no_force = study.reasons("bolt_force"), no_mesh = study.reasons("bracket");   // codes, 0 where there is one
for (int64_t row = 0; row < study.n_rows(); ++row) {
  std::printf("%g mm: bolt force ", width[row]);
  if (no_force[row] != 0) std::printf("%s; ", gamut::reason_word(no_force[row]));
  else std::printf("%g N; ", force[row]);
  if (no_mesh[row] != 0) {
    std::printf("no mesh, %s\n", gamut::reason_word(no_mesh[row]));
    continue;
  }
  double highest = 0;
  for (const double s : study.values("stress", gamut::row(row))) highest = std::fmax(highest, s);   // passes over NaN
  std::printf("highest stress %g MPa\n", highest);
}
```

///

/// tab | Rust

```rust
let study = study::open("brackets.gamut")?;
println!("{study}");
let (width, force) = (study.values::<f64>("width", ..)?, study.values::<f64>("bolt_force", ..)?);
let (no_force, no_mesh) = (study.reasons("bolt_force", ..)?, study.reasons("bracket", ..)?); // "" where there is one
for k in 0..study.n_rows()? {
    let bolt = match no_force[k].word() {
        "" => format!("{} N", force[k]),
        why => why.to_string(),
    };
    let stress = match no_mesh[k].word() {
        // f64::max passes over NaN.
        "" => format!("highest stress {} MPa", study.values::<f64>("stress", row(k))?.values.into_iter().fold(0.0, f64::max)),
        why => format!("no mesh, {why}"),
    };
    println!("{} mm: bolt force {bolt}; {stress}", width[k]);
}
```

///

Each prints:

```text
Study 'brackets.gamut' (gamut/2)
  rows      3, IDs 0, 1, 2
  inputs    width       mm   one per row, design
  results   mass        kg   one per row
            bolt_force  N    one per row
            stress      MPa  in the cells of bracket
  meshes    bracket     mm   a mesh per row
  also      rows without bracket, missing values in bolt_force and stress
20 mm: bolt force not applicable; highest stress 95 MPa
30 mm: bolt force 410 N; highest stress 70 MPa
40 mm: bolt force failed; no mesh, failed
```

`reasons` has the shape of `values`, with `""` where a value is there.
For a changing mesh, give its name for one reason per run. `mesh`
refuses a run that has no mesh. For [positions stored as fields](03-geometry-families.md#when-a-design-has-no-mesh),
give the name of the position vector for one reason per coordinate.
In Python, use `study.reasons(study.describe("wing").positions)` if the
mesh is called `wing`. C++ gives codes, whose words `gamut::reason_word` returns.

## What only some runs have

Every run has a value for every input, since a model fitted to the study
can need any of them. A hole diameter is no such input when only some of the designs
have a hole. Write the study by column and add the diameter without a role:

/// tab | Python

```python
with gamut.create("plates.gamut", format="gamut/2", n_rows=3) as study:
    study.add_quantity("width", "mm", [20.0, 30.0, 40.0], role="design")
    study.add_quantity("hole", "mm", [np.nan, 6.0, 8.0], reasons="not applicable")    # no role
    study.add_quantity("mass", "kg", [0.12, 0.17, 0.23], role="result")
```

///

/// tab | MATLAB

```matlab
study = gamut.create('plates.gamut', format="gamut/2", nRows=3);
study.addQuantity('width', 'mm', [20 30 40], role='design');
study.addQuantity('hole', 'mm', [NaN 6 8], reasons="not applicable");     % no role
study.addQuantity('mass', 'kg', [0.12 0.17 0.23], role='result');
study.close();
```

///

/// tab | Julia

```julia
GamutFile.create("plates.gamut"; format="gamut/2", n_rows=3) do study
    GamutFile.add_quantity!(study, "width", "mm", [20.0, 30.0, 40.0]; role="design")
    GamutFile.add_quantity!(study, "hole", "mm", [NaN, 6.0, 8.0]; reasons="not applicable")    # no role
    GamutFile.add_quantity!(study, "mass", "kg", [0.12, 0.17, 0.23]; role="result")
end
```

///

/// tab | C++

```cpp
auto plates = gamut::create_study("plates.gamut", "gamut/2");
plates.n_rows(3);
plates.add_quantity("width", {{"units", "mm"}, {"role", "design"}}, std::vector<double>{20.0, 30.0, 40.0});
plates.add_quantity("hole", "mm", std::vector<double>{NAN, 6.0, 8.0}, "not applicable");   // no role
plates.add_quantity("mass", {{"units", "kg"}, {"role", "result"}}, std::vector<double>{0.12, 0.17, 0.23});
plates.close();
```

///

/// tab | Rust

```rust
let mut plates = study::create("plates.gamut")?;
plates.n_rows(3)?;
plates.add_quantity("width", &[("units", "mm".into()), ("role", "design".into())], &vec![20.0, 30.0, 40.0].into(), &[])?;
plates.add_quantity("hole", "mm", &vec![f64::NAN, 6.0, 8.0].into(), "not applicable")?; // no role
plates.add_quantity("mass", &[("units", "kg".into()), ("role", "result".into())], &vec![0.12, 0.17, 0.23].into(), &[])?;
plates.close()?;
```

///

```text
inputs: width
neither input nor result: hole
hole: not applicable, 6 mm, 8 mm
```

`create` is told the number of rows, or your own numbers for them in `row_ids`,
and each quantity, label and mesh is then added with its values for all rows.
This suits irregular data that is at hand in arrays or tables. It is also the
way to write [studies larger than memory](large-studies.md). Where a row has no
mesh, its values on that mesh are an empty array, or in Python the reason itself, such as `"failed"`.

An input is not by that alone something that a model is fitted on. In a wind tunnel study both the
measured and the set Mach number have the role `condition`. Their descriptions say which is which, and
a fit names the inputs that it takes.

Source: [Python](https://github.com/bijective-systems-org/gamut/blob/main/examples/12_missing_values.py),
[MATLAB](https://github.com/bijective-systems-org/gamut/blob/main/examples/matlab/missing.m),
[Julia](https://github.com/bijective-systems-org/gamut/blob/main/examples/julia/missing.jl),
[C++](https://github.com/bijective-systems-org/gamut/blob/main/examples/cpp/missing.cpp),
[Rust](https://github.com/bijective-systems-org/gamut/blob/main/examples/rust/missing.rs).
[Run the examples](README.md#run-the-examples) with
`examples/12_missing_values.py` in Python or `missing` in the other languages.

Next: [frames](13-frames.md).
