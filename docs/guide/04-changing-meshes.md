# 4. Changing meshes

Some studies cannot share a mesh: a refinement study, an adaptive solver,
a family whose members were meshed separately. The file then keeps a mesh
for each run (or for each member of a group), and fields as each run's
values on its own mesh.

The example runs the same flow on three meshes of increasing resolution,
with the pressure stored per cell as a finite-volume solver reports it,
at each cell's center. `ring` and `pressure` are the mesher and solver of
the [geometry families](03-geometry-families.md) example.

## Writing

/// tab | Python

```python
with gamut.create("refinement.gamut", source="example refinement",
                  inputs={"cells_round": {"units": "1", "role": "design"}},
                  results={"cp_min": "1", "cp": {"units": "1", "at": "cell"}},
                  meshes={"mesh": {"units": "m", "varies": "mesh"}}) as study:
    for n in (24, 48, 96):
        points, cells, _, _ = ring(n_theta=n, n_r=n // 4)
        centers = points[cells[2].reshape(-1, 4)].mean(axis=1)        # four nodes per quad
        cp = pressure(np.arctan2(centers[:, 1], centers[:, 0]), np.hypot(*centers.T))
        study.add_run({"cells_round": n, "cp_min": cp.min(), "cp": cp}, mesh=gamut.Mesh(points, cells))
```

///

/// tab | MATLAB

```matlab
study = gamut.create('refinement.gamut', source="example refinement", ...
    inputs=struct('cells_round', struct('units', '1', 'role', 'design')), ...
    results=struct('cp_min', '1', 'cp', struct('units', '1', 'at', 'cell')), ...
    meshes=struct('mesh', struct('units', 'm', 'varies', 'mesh')));
for n = [24 48 96]
    [points, cells] = cylinderRing(1, n, n / 4);
    corners = reshape(cells{3}, 4, []);                             % four nodes per quad
    x = mean(reshape(points(corners, 1), 4, []))';
    y = mean(reshape(points(corners, 2), 4, []))';
    cp = cylinderPressure(atan2(y, x), hypot(x, y), 1, 0);
    study.addRun(struct('cells_round', n, 'cp_min', min(cp), 'cp', cp), mesh=gamut.Mesh(points, cells));
end
study.close();
```

///

/// tab | Julia

```julia
GamutFile.create("refinement.gamut"; source="example refinement",
                 inputs=(cells_round=(units="1", role="design"),),
                 results=(cp_min="1", cp=(units="1", at="cell")),
                 meshes=(mesh=(units="m", varies="mesh"),)) do study
    for n in (24, 48, 96)
        points, cells, _, _ = ring(; n_theta=n, n_r=n ÷ 4)
        corners = reshape(cells[3], 4, :)                             # four nodes per quad
        x = vec(sum(points[corners, 1]; dims=1)) ./ 4
        y = vec(sum(points[corners, 2]; dims=1)) ./ 4
        cp = pressure(atan.(y, x), hypot.(x, y))
        GamutFile.add_run!(study, (; cells_round=n, cp_min=minimum(cp), cp); mesh=GamutFile.Mesh(points, cells))
    end
end
```

///

/// tab | C++

```cpp
auto refinement = gamut::create_study("refinement.gamut");
refinement.set("source", "example refinement");
refinement.input("cells_round", {{"units", "1"}, {"role", "design"}});
refinement.result("cp_min", "1");
refinement.result("cp", {{"units", "1"}, {"at", "cell"}});
refinement.mesh("mesh", {{"units", "m"}, {"varies", "mesh"}});
for (const int n : {24, 48, 96}) {
  const gamut::Mesh mesh = ring(n, n / 4).mesh;
  std::vector<double> t, r;                       // each cell's center, in polar coordinates
  for (int64_t c = 0; c < mesh.n_cells(); ++c) {
    double x = 0, y = 0;
    for (int64_t k = 4 * c; k < 4 * c + 4; ++k) {  // four nodes per quad
      x += mesh.points[2 * mesh.cell_connectivity[k]] / 4;
      y += mesh.points[2 * mesh.cell_connectivity[k] + 1] / 4;
    }
    t.push_back(std::atan2(y, x));
    r.push_back(std::hypot(x, y));
  }
  const std::vector<double> cp = pressure(t, r);
  refinement.add_run({{"cells_round", n}, {"cp_min", *std::min_element(cp.begin(), cp.end())}, {"cp", cp}}, mesh);
}
refinement.close();
```

///

/// tab | Rust

```rust
let mut refinement = study::create("refinement.gamut", "gamut/1")?;
refinement.set("source", "example refinement")?;
refinement.input("cells_round", &[("units", "1".into()), ("role", "design".into())])?;
refinement.result("cp_min", "1")?;
refinement.result("cp", &[("units", "1".into()), ("at", "cell".into())])?;
refinement.mesh("mesh", &[("units", "m".into()), ("varies", "mesh".into())])?;
for n in [24, 48, 96] {
    let mesh = ring(n, n / 4, 1.0).mesh;
    let (mut t, mut r) = (Vec::new(), Vec::new()); // each cell's center, in polar coordinates
    for quad in mesh.cell_connectivity.chunks(4) {
        let x = quad.iter().map(|&k| mesh.points[2 * k as usize]).sum::<f64>() / 4.0;
        let y = quad.iter().map(|&k| mesh.points[2 * k as usize + 1]).sum::<f64>() / 4.0;
        t.push(y.atan2(x));
        r.push(x.hypot(y));
    }
    let cp = pressure(&t, &r, 1.0, 0.0);
    let cp_min = cp.iter().copied().fold(f64::INFINITY, f64::min);
    refinement.add_run(&[("cells_round", (n as f64).into()), ("cp_min", cp_min.into()), ("cp", cp.into())],
                       &[("mesh", &mesh)])?;
}
refinement.close()?;
```

///

- `"varies": "mesh"` says that every run brings its own points and cells.
- A field's values for a run match that run's node or cell count.
- For one mesh per member of a group, shared by that member's runs, a
  `gamut/1` file takes the [earlier form](../reference/earlier-calls.md) with
  `mesh="changing", per="group:<label>"`. In `gamut/2`, number the shape with
  `shape_id`.

## Reading

/// tab | Python

```python
with gamut.open("refinement.gamut") as study:
    rounds = study.values("cells_round")
    for row in range(study.n_rows):
        mesh = study.mesh(row=row)
        print(f"{rounds[row]:g} cells round: {mesh.n_points} nodes, {mesh.n_cells} cells, "
              f"lowest cell cp {mesh.cell_data['cp'].min():.3f}")
```

///

/// tab | MATLAB

```matlab
study = gamut.open('refinement.gamut');
rounds = study.values('cells_round');
for row = 1:study.nRows
    mesh = study.mesh(row=row);
    fprintf('%g cells round: %d nodes, %d cells, lowest cell cp %.3f\n', rounds(row), ...
        mesh.nPoints, mesh.nCells, min(mesh.cellData.cp));
end
study.close();
```

///

/// tab | Julia

```julia
GamutFile.open("refinement.gamut") do study
    rounds = GamutFile.values(study, "cells_round")
    for row in 1:study.n_rows
        mesh = GamutFile.mesh(study; row)
        @printf("%g cells round: %d nodes, %d cells, lowest cell cp %.3f\n", rounds[row],
                mesh.n_points, mesh.n_cells, minimum(mesh.cell_data["cp"]))
    end
end
```

///

/// tab | C++

```cpp
const auto study = gamut::open_study("refinement.gamut");
const auto rounds = study.values("cells_round");
for (int64_t row = 0; row < study.n_rows(); ++row) {
  const gamut::Mesh mesh = study.mesh("", gamut::row(row));
  const auto cp = mesh.cell_data.at("cp").as<double>();
  std::printf("%g cells round: %lld nodes, %lld cells, lowest cell cp %.3f\n", rounds[row],
              (long long)mesh.n_points(), (long long)mesh.n_cells(), *std::min_element(cp.begin(), cp.end()));
}
```

///

/// tab | Rust

```rust
let study = study::open("refinement.gamut")?;
for (k, round) in study.values::<f64>("cells_round", ..)?.values.into_iter().enumerate() {
    let mesh = study.mesh("", row(k))?;
    let cp = mesh.cell_data["cp"].clone().read::<f64>()?.values;
    println!("{round} cells round: {} nodes, {} cells, lowest cell cp {:.3}", mesh.n_points(), mesh.n_cells(),
             cp.iter().copied().fold(f64::INFINITY, f64::min));
}
```

///

Each prints:

```text
24 cells round: 144 nodes, 120 cells, lowest cell cp -1.804
48 cells round: 576 nodes, 528 cells, lowest cell cp -2.399
96 cells round: 2304 nodes, 2208 cells, lowest cell cp -2.700
```

The runs differ in their numbers of points, so they do not fit in one array.
Read one run at a time. The lowest cell value approaches the exact
−3 as the cells next to the wall shrink.

## Notes

- Nothing in a changing-mesh file claims that node k of one run relates to
  node k of another, so reads across runs (one node in every run, a block
  of runs × nodes) are refused with a message that says so.
- To compare such runs node by node, map them onto one topology first,
  then write them as a [family](03-geometry-families.md).
- The meshes and fields are stored end to end with offsets, the
  arrangement VTKHDF uses for meshes that change from step to step.

Source: [Python](https://github.com/bijective-systems-org/gamut/blob/main/examples/04_changing_mesh.py),
[MATLAB](https://github.com/bijective-systems-org/gamut/blob/main/examples/matlab/refinement.m),
[Julia](https://github.com/bijective-systems-org/gamut/blob/main/examples/julia/refinement.jl),
[C++](https://github.com/bijective-systems-org/gamut/blob/main/examples/cpp/refinement.cpp),
[Rust](https://github.com/bijective-systems-org/gamut/blob/main/examples/rust/refinement.rs).
[Run the examples](README.md#run-the-examples) with
`examples/04_changing_mesh.py` in Python or `refinement` in the other languages.

Next: [time series](05-time-series.md).
