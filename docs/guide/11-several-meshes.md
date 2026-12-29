# 11. Several meshes

One wind tunnel run can give pressures on a wing, temperatures at two probes
and a spectrum. They belong to the same run, and each quantity has a place of
its own.

| Quantity | Values per run | Where |
|---|---|---|
| Angle of attack, lift coefficient | one | the run |
| Pressure | one per cell | the mesh `wing` |
| Temperature | one per point | the mesh `probes`, points without cells |
| Spectrum | one per frequency | the axis `frequency` |

This needs [`gamut/2`](../concepts/formats.md). A `gamut/1` file has one mesh
and no axes.

## Writing

```python
wing = gamut.Mesh([[0.0, 0.0], [1.0, 0.0], [0.0, 1.0]],
                  ([5], [0, 3], [0, 1, 2]), cell_ids=[90])           # one triangle
probes = gamut.Mesh([[0.2, 0.3], [0.3, 0.6]], point_ids=[9, 4])      # points alone

with gamut.create("tunnel.gamut", format="gamut/2",
                  inputs={"angle": {"units": "degree", "role": "condition"}},
                  results={"cl": "1",
                           "pressure": {"units": "Pa", "mesh": "wing", "at": "cell"},
                           "temperature": {"units": "K", "mesh": "probes", "at": "node"},
                           "spectrum": {"units": "Pa", "axes": ["frequency"]}},
                  axes={"frequency": ([10.0, 20.0], "Hz")},
                  meshes={"wing": "m", "probes": "m"},
                  portion_marking="Example data for the design team") as study:
    study.add_run({"angle": 1.0, "cl": 0.44, "pressure": [1200.0],
                   "temperature": [280.0, 281.0], "spectrum": [4.0, 5.0]},
                  meshes={"wing": wing, "probes": probes}, row_id=7)
    study.add_run({"angle": 2.0, "cl": "failed", "pressure": [1300.0],
                   "temperature": [282.0, 283.0], "spectrum": [6.0, 7.0]}, row_id=12)
```

- `meshes` declares each mesh by name, and a result names its own with
  `"mesh"`. A run gives its meshes by the same names. Both are the same in
  every run here, so the second run leaves them out.
- `axes` declares positions other than nodes and cells: values with a unit,
  as here, a list of names such as `["real", "imaginary"]`, or a length
  alone. A result or input names its axes in order.
- `cell_ids` and `point_ids` are your own numbers for the cells and points,
  and `row_id` numbers the run. Each is stored exactly and counts from 0
  unless given. Give `row_id` for every run or for none.
- The second run has no lift coefficient. [The reason](12-missing-values.md),
  `"failed"`, is given in its place and stored.
- `portion_marking` is free text about who may see the file. Opening the file
  shows it on standard error, once per file.
- Nothing is on the disk until the `with` block ends. An error inside it
  leaves no file.

Use one row for measurements of the same case. To compare two solvers'
answers to that case, a row per solver with a common label of the role
`group` is easier to select.

## Reading

```python
with gamut.open("tunnel.gamut") as study:
    print(study)
    print("lift:", study.values("cl"), study.reasons("cl"))
    probes = study.mesh("probes", row_id=12)
    for number, point, kelvin in zip(probes.point_ids, probes.points, probes.point_data["temperature"]):
        print(f"probe {number} at {point} {probes.units}: {kelvin:g} K")
    at_20 = study.values("frequency") == 20.0
    print("spectrum at 20 Hz, run by run:", study.values("spectrum")[:, at_20].ravel(), "Pa")
```

```text
Study 'tunnel.gamut' (gamut/2)
  rows      2, IDs 7, 12
  inputs    angle        degree  one per row, condition
  results   cl           1       one per row
            pressure     Pa      in the cells of wing
            temperature  K       at the nodes of probes
            spectrum     Pa      one per row, over frequency
  axes      frequency    Hz      2 positions
  meshes    wing         m       the same in every row, 3 points, 1 cell
            probes       m       the same in every row, 2 points
  marking   Example data for the design team
  also      missing values in cl
lift: [0.44  nan] ['' 'failed']
probe 9 at [0.2 0.3] m: 282 K
probe 4 at [0.3 0.6] m: 283 K
spectrum at 20 Hz, run by run: [5. 7.] Pa
```

`rows` and `row` are positions, counted from 0. `row_ids` and `row_id` are the
numbers that the producer gave: here run 12 is at position 1. `mesh` takes the
name of the mesh where a study has several. It has one array for each field
that lives on it, and `point_ids` in the order of the points.

## Say where the axes point

A force along x, y and z leaves open where x points. Put it on an axis whose
labels say so, such as `x aft`, `y starboard` and `z up`.

Wind axes turn with the angle of attack. Give each run a matrix with one row for
each wind axis and one column for each body axis. The labels of both say which way the
matrix goes.

/// tab | Python

```python
with gamut.create("forces.gamut", format="gamut/2",
                  inputs={"alpha": {"units": "degree", "role": "condition",
                                    "description": "Angle of attack, positive nose up"}},
                  axes={"body": ["x aft", "y starboard", "z up"],
                        "wind": ["x downstream", "y starboard", "z along lift"]},
                  results={"force": {"units": "N", "axes": ["body"]},
                           "wind_axes": {"units": "1", "axes": ["wind", "body"],
                                         "description": "Each wind axis in body axes; "
                                                        "wind_axes times force is in wind axes"}}) as study:
    for alpha, force in ((0.0, [12.0, 0.0, 300.0]), (8.0, [-30.0, 0.0, 820.0])):
        c, s = np.cos(np.radians(alpha)), np.sin(np.radians(alpha))
        study.add_run({"alpha": alpha, "force": force, "wind_axes": [[c, 0, s], [0, 1, 0], [-s, 0, c]]})

with gamut.open("forces.gamut") as study:
    print(study)
    for alpha, force, turn in zip(study.values("alpha"), study.values("force"), study.values("wind_axes")):
        drag, _, lift = turn @ force
        print(f"{alpha:g} degree: drag {drag:.1f} N, lift {lift:.1f} N")
```

///

/// tab | MATLAB

```matlab
study = gamut.create('forces.gamut', format="gamut/2", ...
    inputs=struct('alpha', struct('units', 'degree', 'role', 'condition', 'description', 'Angle of attack, positive nose up')), ...
    axes=struct('body', ["x aft" "y starboard" "z up"], 'wind', ["x downstream" "y starboard" "z along lift"]), ...
    results=struct('force', struct('units', 'N', 'axes', "body"), ...
                   'wind_axes', struct('units', '1', 'axes', ["wind" "body"], ...
                       'description', 'Each wind axis in body axes; wind_axes times force is in wind axes')));
alpha = [0 8];
force = [12 0 300; -30 0 820];
for k = 1:numel(alpha)
    c = cosd(alpha(k));
    s = sind(alpha(k));
    study.addRun(struct('alpha', alpha(k), 'force', force(k, :), 'wind_axes', [c 0 s; 0 1 0; -s 0 c]));
end
study.close();

study = gamut.open('forces.gamut');
disp(study)
alpha = study.values('alpha');
for row = 1:study.nRows
    force = study.values('force', rows=row);
    wind = study.values('wind_axes', rows=row) * force(:);
    fprintf('%g degree: drag %.1f N, lift %.1f N\n', alpha(row), wind(1), wind(3));
end
study.close();
```

///

/// tab | Julia

```julia
GamutFile.create("forces.gamut"; format="gamut/2",
                 inputs=(alpha=(units="degree", role="condition", description="Angle of attack, positive nose up"),),
                 axes=(body=["x aft", "y starboard", "z up"], wind=["x downstream", "y starboard", "z along lift"]),
                 results=(force=(units="N", axes=["body"]),
                          wind_axes=(units="1", axes=["wind", "body"],
                                     description="Each wind axis in body axes; wind_axes times force is in wind axes"))) do study
    for (alpha, force) in (0.0 => [12.0, 0.0, 300.0], 8.0 => [-30.0, 0.0, 820.0])
        s, c = sind(alpha), cosd(alpha)
        GamutFile.add_run!(study, (; alpha, force, wind_axes=[c 0 s; 0 1 0; -s 0 c]))
    end
end

GamutFile.open("forces.gamut") do study
    println(study)
    alpha = GamutFile.values(study, "alpha")
    for row in 1:study.n_rows
        drag, _, lift = GamutFile.values(study, "wind_axes"; rows=row) * GamutFile.values(study, "force"; rows=row)
        @printf("%g degree: drag %.1f N, lift %.1f N\n", alpha[row], drag, lift)
    end
end
```

///

/// tab | C++

```cpp
auto forces = gamut::create_study("forces.gamut", "gamut/2");
forces.input("alpha", {{"units", "degree"}, {"role", "condition"},
                       {"description", "Angle of attack, positive nose up"}});
forces.axis("body", {{"labels", {"x aft", "y starboard", "z up"}}});
forces.axis("wind", {{"labels", {"x downstream", "y starboard", "z along lift"}}});
forces.result("force", {{"units", "N"}, {"axes", {"body"}}});
forces.result("wind_axes", {{"units", "1"}, {"axes", {"wind", "body"}},
                            {"description", "Each wind axis in body axes; wind_axes times force is in wind axes"}});
for (const auto& [alpha, force] : std::vector<std::pair<double, std::vector<double>>>{
         {0.0, {12.0, 0.0, 300.0}}, {8.0, {-30.0, 0.0, 820.0}}}) {
  const double a = alpha * std::acos(-1.0) / 180, c = std::cos(a), s = std::sin(a);
  const gamut::Array<double> turn{{3, 3}, {c, 0, s,  0, 1, 0,  -s, 0, c}};
  forces.add_run({{"alpha", alpha}, {"force", force}, {"wind_axes", turn}});
}
forces.close();

const auto study = gamut::open_study("forces.gamut");
std::cout << study << "\n";
const auto alpha = study.values("alpha");
for (int64_t row = 0; row < study.n_rows(); ++row) {
  const auto force = study.values("force", gamut::row(row)), turn = study.values("wind_axes", gamut::row(row));
  double wind[3] = {0, 0, 0};
  for (int64_t i = 0; i < 3; ++i)
    for (int64_t k = 0; k < 3; ++k) wind[i] += turn(i, k) * force[size_t(k)];
  std::printf("%g degree: drag %.1f N, lift %.1f N\n", alpha[size_t(row)], wind[0], wind[2]);
}
```

///

/// tab | Rust

```rust
let mut forces = study::create("forces.gamut", "gamut/2")?;
forces.input("alpha", &[("units", "degree".into()), ("role", "condition".into()),
                        ("description", "Angle of attack, positive nose up".into())])?;
forces.axis("body", &[("labels", ["x aft", "y starboard", "z up"].into())])?;
forces.axis("wind", &[("labels", ["x downstream", "y starboard", "z along lift"].into())])?;
forces.result("force", &[("units", "N".into()), ("axes", ["body"].into())])?;
forces.result("wind_axes", &[("units", "1".into()), ("axes", ["wind", "body"].into()),
                             ("description", "Each wind axis in body axes; wind_axes times force is in wind axes".into())])?;
for (alpha, force) in [(0.0_f64, [12.0, 0.0, 300.0]), (8.0, [-30.0, 0.0, 820.0])] {
    let (s, c) = alpha.to_radians().sin_cos();
    let turn = Array { shape: vec![3, 3], values: vec![c, 0.0, s, 0.0, 1.0, 0.0, -s, 0.0, c] };
    forces.add_run(&[("alpha", alpha.into()), ("force", force.to_vec().into()), ("wind_axes", turn.into())], &[])?;
}
forces.close()?;

let study = study::open("forces.gamut")?;
println!("{study}");
let alpha = study.values::<f64>("alpha", ..)?;
for k in 0..study.n_rows()? {
    let (force, turn) = (study.values::<f64>("force", row(k))?, study.values::<f64>("wind_axes", row(k))?);
    let wind: Vec<f64> = (0..3).map(|i| (0..3).map(|j| turn[[i, j]] * force[j]).sum()).collect();
    println!("{} degree: drag {:.1} N, lift {:.1} N", alpha[k], wind[0], wind[2]);
}
```

///

Each prints:

```text
Study 'forces.gamut' (gamut/2)
  rows      2, IDs 0, 1
  inputs    alpha      degree  one per row, condition
  results   force      N       one per row, over body
            wind_axes  1       one per row, over wind and body
  axes      body               3 positions: x aft, y starboard and z up
            wind               3 positions: x downstream, y starboard and z along lift
  also      2 descriptions
0 degree: drag 12.0 N, lift 300.0 N
8 degree: drag 84.4 N, lift 816.2 N
```

Gamut stores the matrix and does not check that its axes are at right angles.

## Say what the numbers mean

A name and a unit leave open what two engineers can take to be opposite. Say
it where the number is.

```python
with gamut.create("described.gamut", format="gamut/2",
                  inputs={"angle": {"units": "degree", "role": "condition", "lower": -5.0, "upper": 15.0,
                                    "description": "Angle of attack, positive nose up"}},
                  results={"ld": {"units": "1", "long_name": "L/D"},
                           "pressure": {"units": "Pa", "at": "cell",
                                        "description": "Gauge pressure, mean over the cell"}},
                  meshes={"wing": {"units": "m", "description": "Body axes: x aft, y up, origin at the nose"}}) as study:
    study.add_run({"angle": 1.0, "ld": 12.0, "pressure": [1200.0]}, mesh=wing)

with gamut.open("described.gamut") as study:
    print(study.describe("pressure").description)
    print(study.describe("ld").long_name, "for angles", study.describe("angle").bounds)
```

```text
Gauge pressure, mean over the cell
L/D for angles (-5.0, 15.0)
```

- **`description`** is for a sign convention, gauge or absolute pressure, or
  what a mean was taken over. The axes of a force or a mesh have
  [a place of their own](13-frames.md). An input, result, label,
  mesh, axis or constant can have one.
- **`long_name`** is a name for people, for a plot or a table. xarray uses it
  as the label of an axis.
- **`lower` and `upper`** say where the study is meant to be used. A run
  outside them is stored.
- **Uncertainty** is a result of its own that names what it describes
  ([uncertainty and gradients](06-uncertainty-and-gradients.md)). In `gamut/2`
  an input can have one too.
- **A label** has the role `design` or `condition` when its category was set,
  such as the turbulence model, and `result` when it was found, such as the
  flow regime.
- **Complex numbers** go on an axis with the labels `real` and `imaginary`.
  Say in the description which sign the phase has.

Descriptions and long names are in `gamut info`. They need `gamut/2`.

## Notes

- Equal IDs on two meshes imply no link between their points. State which
  points correspond with a
  [correspondence](exchange.md#pair-the-points-of-two-meshes).
- Rows with their own numbers, 7 and 12 here, let you
  [add results that arrive later](exchange.md#add-results-that-arrive-later).
- When the values are at hand in arrays, or only some runs have a quantity, write the
  study [by column](12-missing-values.md#what-only-some-runs-have).

Source: [Python](https://github.com/bijective-systems-org/gamut/blob/main/examples/11_several_meshes.py),
and for the forces [MATLAB](https://github.com/bijective-systems-org/gamut/blob/main/examples/matlab/forces.m),
[Julia](https://github.com/bijective-systems-org/gamut/blob/main/examples/julia/forces.jl),
[C++](https://github.com/bijective-systems-org/gamut/blob/main/examples/cpp/forces.cpp),
[Rust](https://github.com/bijective-systems-org/gamut/blob/main/examples/rust/forces.rs).
[Run the examples](README.md#run-the-examples) with
`examples/11_several_meshes.py` in Python or `forces` in the other languages.

Next: [missing values](12-missing-values.md).
