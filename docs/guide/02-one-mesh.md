# 2. One mesh

The cylinder mesh is fixed, so the file stores its points and cells once.
Each run has a circulation value `gamma` and its own pressure coefficient
`cp` at every node. The free stream speed is 1 m/s.

```plain
Fixed mesh (576 nodes, 528 cells)
  ├─ gamma = 0.0   →  576 cp values
  ├─ gamma = 0.5   →  576 cp values
  │  …
  └─ gamma = 4.0   →  576 cp values
```

The nine rows of `cp` use the same node order. Read a row for one run's
pressure coefficients, or a column for one node across all runs.
The example writes eight runs and appends the ninth.

## Writing

/// tab | Python

```python
ring = gamut.Mesh(points, cells, point_data={"surface": surface})
with gamut.create("cylinder.gamut", source="example sweep",
                  inputs={"gamma": {"units": "m2 s-1", "role": "condition"}},
                  results={"cp": {"units": "1", "at": "node"}},
                  mesh_labels={"surface": {"at": "node", "categories": ["field", "wall"]}},
                  meshes={"mesh": "m"}) as study:
    for gamma in np.linspace(0.0, 3.5, 8):
        study.add_run({"gamma": gamma, "cp": solve(gamma)}, mesh=ring)
```

///

/// tab | MATLAB

```matlab
ring = gamut.Mesh(points, cells, pointData=struct('surface', surface));
study = gamut.create('cylinder.gamut', source="example sweep", ...
    inputs=struct('gamma', struct('units', 'm2 s-1', 'role', 'condition')), ...
    results=struct('cp', struct('units', '1', 'at', 'node')), ...
    meshLabels=struct('surface', struct('at', 'node', 'categories', ["field" "wall"])), ...
    meshes=struct('mesh', 'm'));
for gamma = linspace(0, 3.5, 8)
    study.addRun(struct('gamma', gamma, 'cp', solve(gamma)), mesh=ring);
end
study.close();
```

///

/// tab | Julia

```julia
cylinder = GamutFile.Mesh(points, cells; point_data=(; surface))
GamutFile.create("cylinder.gamut"; source="example sweep",
                 inputs=(gamma=(units="m2 s-1", role="condition"),),
                 results=(cp=(units="1", at="node"),),
                 mesh_labels=(surface=(at="node", categories=["field", "wall"]),),
                 meshes=(mesh="m",)) do study
    for gamma in range(0.0, 3.5; length=8)
        GamutFile.add_run!(study, (; gamma, cp=solve(gamma)); mesh=cylinder)
    end
end
```

///

/// tab | C++

```cpp
ring.point_data["surface"] = surface;
auto sweep = gamut::create_study("cylinder.gamut");
sweep.set("source", "example sweep");
sweep.input("gamma", {{"units", "m2 s-1"}, {"role", "condition"}});
sweep.result("cp", {{"units", "1"}, {"at", "node"}});
sweep.mesh_label("surface", {{"at", "node"}, {"categories", {"field", "wall"}}});
sweep.mesh("mesh", "m");
for (double gamma = 0.0; gamma < 3.75; gamma += 0.5)
  sweep.add_run({{"gamma", gamma}, {"cp", solve(gamma)}}, ring);
sweep.close();
```

///

/// tab | Rust

```rust
ring.point_data.insert("surface".into(), surface.into());
let mut sweep = study::create("cylinder.gamut")?;
sweep.set("source", "example sweep")?;
sweep.input("gamma", &[("units", "m2 s-1".into()), ("role", "condition".into())])?;
sweep.result("cp", &[("units", "1".into()), ("at", "node".into())])?;
sweep.mesh_label("surface", &[("at", "node".into()), ("categories", ["field", "wall"].into())])?;
sweep.mesh("mesh", "m")?;
for gamma in (0..8).map(|i| 0.5 * i as f64) {
    sweep.add_run(&[("gamma", gamma.into()), ("cp", solve(&t, &r, gamma).into())], &[("mesh", &ring)])?;
}
sweep.close()?;
```

///

`points`, `cells` and `surface` (`wall` for the nodes on the cylinder,
`field` elsewhere) are built at the top of each example program, and `solve`
stands for the solver, returning `cp` at every node.

- `gamut.Mesh(points, cells)` holds points, the cells that join them and
  arrays on either. Points have one to three coordinates.
- `cells` is three arrays under PyVista's names: `celltypes`, a VTK type per
  cell (9 is a quadrilateral, 5 a triangle, 12 a hexahedron, 3 a line segment
  for a contour such as an airfoil's surface); `cell_offsets`, where each
  cell starts in the third array (one more entry than there are cells,
  starting at 0); and `cell_connectivity`, the points of the cells one after
  the other, as positions from 0. A mesh without cells is a set of points,
  such as pressure taps.
- With PyVista, `mesh=` takes a PyVista mesh in place of a `gamut.Mesh`.
- `meshes` declares the units of the points and how the mesh varies from run
  to run. This one is the same in every run, so its units are enough, and the
  file stores it once. A mesh whose points moved is refused.
  ([Families](03-geometry-families.md) keep the cells and move the points;
  [changing meshes](04-changing-meshes.md) change both.) A `gamut/1` file has
  one mesh, called `mesh`.
- Numbers are stored as float64, or as float32 where all of them are given so. A
  `gamut/1` file takes the type of the first run. A later run of float64 is then refused, and
  is rounded with a warning where the file was opened again to add runs. Declare `"dtype"` where
  a solver may change it. An input of a `gamut/1` file is float64, or
  int64 where `"dtype"` says so.
- `at` says that a result has one value per `node` or per `cell`, and the
  length of every run's values is checked against it.
- `cp` is given among the values of the run. It can also be on the mesh:
  a declared result in `point_data` or `cell_data` is taken from there by its
  name, as after `ring.point_data["cp"] = solve(gamma)`. An array on the mesh that was not declared is left out, with a
  warning.
- Mesh labels describe the mesh: zones, boundary patches, materials.
  This one marks the nodes on the cylinder's wall. Its values come with the
  mesh, and a name that `categories` does not list is refused.

## Labelling nodes and cells

In `gamut/2`, use a mesh label for an identifier or category that stays
with a node or cell. Give overlapping regions a label each. A boundary
curve can share a mesh with a surface. Use line cells for the curve and
give a surface result the reason `not applicable` on those cells.
Describe which side of the surface faces out.

If an identifier changes by run, use a field with units `1`. Describe
what it identifies and where its numbers are unique. Use `int64` when
every node or cell has an identifier. For gaps, a `float64` field can
carry [missing reasons](12-missing-values.md). Use it only if each
identifier converts to a double and back to the original integer exactly.
For example, 9007199254740993 would become 9007199254740992.

Both fields are numeric. Gamut cannot tell an application to exclude them
from an average or a fit. It has no categorical field for a flag such as
laminar or turbulent that changes by run and can be missing.

## Adding runs

Supply every declared result. For a missing result, give NaN or, in
`gamut/2`, the [reason it is missing](12-missing-values.md).

Open the study again to add a ninth run. The mesh is already in the file,
so you can omit it when every run shares it. This works in both formats.
If you assigned your own row IDs in `gamut/2`, give the new run its own ID too.

/// tab | Python

```python
with gamut.open("cylinder.gamut", mode="a") as study:
    study.add_run({"gamma": 4.0, "cp": solve(4.0)})        # the mesh is there
```

///

/// tab | MATLAB

```matlab
study = gamut.open('cylinder.gamut', mode="a");
study.addRun(struct('gamma', 4, 'cp', solve(4)));     % on the mesh that the file has
study.close();
```

///

/// tab | Julia

```julia
GamutFile.open("cylinder.gamut"; mode="a") do study
    GamutFile.add_run!(study, (gamma=4.0, cp=solve(4.0)))
end
```

///

/// tab | C++

```cpp
sweep = gamut::add_to_study("cylinder.gamut");
sweep.add_run({{"gamma", 4.0}, {"cp", solve(4.0)}});
sweep.close();
```

///

/// tab | Rust

```rust
let mut sweep = study::add_to("cylinder.gamut")?;
sweep.add_run(&[("gamma", 4.0.into()), ("cp", solve(&t, &r, 4.0).into())], &[])?;
sweep.close()?;
```

///

## Reading

/// tab | Python

```python
with gamut.open("cylinder.gamut") as study:
    print(f"{study.n_rows} runs, {study.describe('mesh').n_points} nodes")
    on_wall = study.values("surface") == "wall"                # true or false for each node
    lowest = study.values("cp", nodes=on_wall).min(axis=1)     # runs x wall nodes; each run's lowest
    print("lowest cp on the wall, by run:", " ".join(f"{v:.2f}" for v in lowest))
    top = study.values("cp", nodes=12)                         # node 12, the top, in every run
    print("cp at the top of the cylinder, run by run:", " ".join(f"{v:.2f}" for v in top))
```

///

/// tab | MATLAB

```matlab
study = gamut.open('cylinder.gamut');
fprintf('%d runs, %d nodes\n', study.nRows, study.describe('mesh').nPoints);
onWall = study.values('surface') == "wall";                    % true or false for each node
lowest = min(study.values('cp', nodes=onWall), [], 2);         % runs x wall nodes; each run's lowest
fprintf('lowest cp on the wall, by run:%s\n', sprintf(' %.2f', lowest));
top = study.values('cp', nodes=13);                            % node 13, the top, in every run
fprintf('cp at the top of the cylinder, run by run:%s\n', sprintf(' %.2f', top));
study.close();
```

///

/// tab | Julia

```julia
GamutFile.open("cylinder.gamut") do study
    println(study.n_rows, " runs, ", GamutFile.describe(study, "mesh").n_points, " nodes")
    on_wall = GamutFile.values(study, "surface") .== "wall"          # true or false for each node
    lowest = minimum(GamutFile.values(study, "cp"; nodes=on_wall); dims=2)   # runs x wall nodes; each run's lowest
    println("lowest cp on the wall, by run: ", join((@sprintf("%.2f", v) for v in lowest), " "))
    top = GamutFile.values(study, "cp"; nodes=13)                    # node 13, the top, in every run
    println("cp at the top of the cylinder, run by run: ", join((@sprintf("%.2f", v) for v in top), " "))
end
```

///

/// tab | C++

```cpp
const auto study = gamut::open_study("cylinder.gamut");
std::printf("%lld runs, %lld nodes\n",
            (long long)study.n_rows(), (long long)*study.describe("mesh").n_points);
std::vector<int64_t> on_wall;
const auto zone = study.values<std::string>("surface");
for (size_t k = 0; k < zone.size(); ++k)
  if (zone[k] == "wall") on_wall.push_back(int64_t(k));
const auto block = study.values("cp", gamut::nodes(on_wall));   // runs x wall nodes
std::printf("lowest cp on the wall, by run:");
for (int64_t run = 0; run < block.shape[0]; ++run) {
  double lowest = block(run, 0);
  for (int64_t k = 1; k < block.shape[1]; ++k) lowest = std::min(lowest, block(run, k));
  std::printf(" %.2f", lowest);
}
std::printf("\n");
std::printf("cp at the top of the cylinder, run by run:");
for (const double v : study.values("cp", gamut::node(12))) std::printf(" %.2f", v);   // the top, in every run
std::printf("\n");
```

///

/// tab | Rust

```rust
let study = study::open("cylinder.gamut")?;
println!("{} runs, {} nodes", study.n_rows()?,
         study.describe("mesh")?.n_points.unwrap_or(0));
let zone = study.values::<String>("surface", ..)?;
let on_wall: Vec<usize> = (0..zone.len()).filter(|&k| zone[k] == "wall").collect();
let block = study.values::<f64>("cp", nodes(&on_wall))?; // runs x wall nodes
let lowest = block.values.chunks(on_wall.len()).map(|run| run.iter().copied().fold(f64::INFINITY, f64::min));
println!("lowest cp on the wall, by run:{}", lowest.map(|v| format!(" {v:.2}")).collect::<String>());
let top = study.values::<f64>("cp", node(12))?; // node 12, the top, in every run
println!("cp at the top of the cylinder, run by run:{}",
         top.values.iter().map(|v| format!(" {v:.2}")).collect::<String>());
```

///

Each prints:

```text
9 runs, 576 nodes
lowest cp on the wall, by run: -3.00 -3.32 -3.66 -4.01 -4.37 -4.75 -5.14 -5.54 -5.95
cp at the top of the cylinder, run by run: -3.00 -2.69 -2.39 -2.10 -1.83 -1.57 -1.32 -1.08 -0.86
```

For a result on a mesh, `values` gives runs × nodes. `rows` chooses runs and
`nodes` or `cells` a part of the mesh, each as a position, a list, a slice,
or true or false for each. A single one has no dimension in the array, so
`nodes=12` gives one value per run. A read decompresses only the stored
chunks that hold what it asks for. MATLAB and Julia count positions from 1,
so the top of the cylinder is node 13 there and node 12 in the other
languages.

## Plot one run

`mesh(row=...)` gives the mesh of one run with every value on it. In Python,
`to_pyvista()` turns it into a [PyVista](https://docs.pyvista.org) mesh, which
plots itself. PyVista comes with
`python -m pip install "bijective-gamut[vtk]"`. This program plots the fifth
run of the file above:

```python
import gamut

with gamut.open("cylinder.gamut") as study:
    ring = study.mesh(row=4).to_pyvista()

ring.plot(scalars="cp", cpos="xy")
```

![Pressure coefficient around the cylinder in the fifth run. The lowest values are at the bottom, where the circulation adds to the flow.](../assets/cylinder-run.png)

Without PyVista, the mesh has the arrays for any other plotting tool, under
PyVista's names.

| `mesh.` | Holds |
|---|---|
| `points` | nodes × coordinates |
| `celltypes`, `cell_offsets`, `cell_connectivity` | the cells, as above |
| `point_data["cp"]` | one value per node |
| `cell_data` | the arrays with one value per cell, none here |
| `point_ids`, `cell_ids` | the producer's numbers for the points and cells |
| `units`, `name` | the units of the points, and the name of the mesh in the study |

The points and cells are read at once and each array when it is first asked
for, so ask before the study is closed. `mesh()` without a row gives the mesh
alone, where every run has the same.

## Notes

- The first run without circulation gives the textbook minimum of −3 at
  the top and bottom of the cylinder; circulation deepens one side.
- Fields are compressed in chunks of about 256 KB. On a small mesh a
  chunk holds many whole runs; on a mesh of more than about 32000 nodes it
  holds part of one run, so a region of every run reads a small part of
  the file ([benchmarks](../benchmarks.md)).
- In `gamut/2`, the mesh can have a name of its own.
  Closing the study after adding runs replaces the file with a new revision.
  See [how to resume a stopped writer](../concepts/formats.md#a-long-sweep).

Source: [Python](https://github.com/bijective-systems-org/gamut/blob/main/examples/02_one_mesh.py)
(and [the plot](https://github.com/bijective-systems-org/gamut/blob/main/examples/plot_one_run.py)),
[MATLAB](https://github.com/bijective-systems-org/gamut/blob/main/examples/matlab/one_mesh.m),
[Julia](https://github.com/bijective-systems-org/gamut/blob/main/examples/julia/one_mesh.jl),
[C++](https://github.com/bijective-systems-org/gamut/blob/main/examples/cpp/one_mesh.cpp),
[Rust](https://github.com/bijective-systems-org/gamut/blob/main/examples/rust/one_mesh.rs).
[Run the examples](README.md#run-the-examples) with
`examples/02_one_mesh.py` in Python or `one_mesh` in the other languages.

Next: [geometry families](03-geometry-families.md).
