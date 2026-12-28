# 3. Geometry families

A design study often runs several shapes at several conditions.
Before sharing a topology, check that node *k* represents the same
feature on every shape. The producer declares this correspondence.
Matching connectivity alone cannot establish it. With that mapping,
you can compare fields node by node. The file stores each member's
points once and keeps each field as one block of runs × nodes.

The example is three cylinders of different radius, each run at three
circulations at a free stream speed of 1 m/s. `ring` and `pressure` stand for the mesher and the solver:
they build the ring of quadrilaterals around a cylinder and the pressure
coefficient of the flow past it, and are beside each program in
`examples/`.

## Writing

To store one shape per member of a group, a `gamut/1` file is declared in the
[earlier form](../reference/earlier-calls.md) of `create`, which names the
inputs `parameters` and the results on the mesh `fields`. In the form of the
other pages, `"varies": "points"` stores the points of every run, also where
several runs have the same shape. A `gamut/2` file stores a shape once in
[either way](#adding-a-field-to-an-existing-family).

/// tab | Python

```python
with gamut.create("family.gamut", writer="example family", mesh="shared", per="group:member",
                  coordinates={"units": "m", "axes": 2},
                  labels={"member": {"role": "group", "categories": list(members)},
                          "split": {"role": "split", "categories": ["train", "test"]}},
                  generalisation_group="member",
                  parameters={"gamma": {"units": "m2 s-1", "role": "condition"}},
                  fields={"cp": {"units": "1", "at": "node"}}) as study:
    study.set_mesh(cells=cells, n_nodes=len(ring()[0]))
    for name, radius in members.items():
        points, _, t, r = ring(radius=radius)
        for gamma in (0.0, 2.0, 4.0):
            study.add_run({"member": name, "gamma": gamma,
                           "split": "test" if name == "wide" else "train"},
                          fields={"cp": pressure(t, r, radius, gamma)}, points=points)
```

///

/// tab | MATLAB

```matlab
study = gamut.create('family.gamut', 'writer', 'example family', 'mesh', 'shared', 'per', 'group:member', ...
    'coordinates', struct('units', 'm', 'axes', 2), ...
    'labels', struct('member', struct('role', 'group', 'categories', {names}), ...
                     'split', struct('role', 'split', 'categories', {{'train', 'test'}})), ...
    'generalisationGroup', 'member', ...
    'parameters', struct('gamma', struct('units', 'm2 s-1', 'role', 'condition')), ...
    'fields', struct('cp', struct('units', '1', 'at', 'node')));
cells = {cells{1}, cells{2} - 1, cells{3} - 1};     % setMesh counts from 0, as VTK does
study.setMesh([], cells, struct(), size(base, 1));
for k = 1:numel(names)
    [points, ~, t, r] = cylinderRing(radii(k));
    for gamma = [0 2 4]
        split = 'train';
        if strcmp(names{k}, 'wide'), split = 'test'; end
        study.addRun(struct('member', names{k}, 'gamma', gamma, 'split', split), ...
            'fields', struct('cp', cylinderPressure(t, r, radii(k), gamma)), 'points', points);
    end
end
study.close();
```

///

/// tab | Julia

```julia
GamutFile.create("family.gamut"; writer="example family", mesh="shared", per="group:member",
                 coordinates=(units="m", axes=2),
                 labels=(member=(role="group", categories=first.(members)),
                         split=(role="split", categories=["train", "test"])),
                 generalisation_group="member",
                 parameters=(gamma=(units="m2 s-1", role="condition"),),
                 fields=(cp=(units="1", at="node"),)) do study
    # set_mesh! counts the points of cells from 0, as the file does.
    GamutFile.set_mesh!(study; cells=(types, offsets .- 1, corners .- 1), n_nodes=size(base, 1))
    for (name, radius) in members
        points, _, t, r = ring(; radius)
        for gamma in (0.0, 2.0, 4.0)
            GamutFile.add_run!(study, (; member=name, gamma, split=name == "wide" ? "test" : "train");
                               fields=(cp=pressure(t, r; radius, gamma),), points)
        end
    end
end
```

///

/// tab | C++

```cpp
auto family = gamut::create("family.gamut", "example family", "shared", "group:member");
family.declare_coordinates("m", 2);
family.declare_label("member", "group", {"slim", "base", "wide"});
family.declare_label("split", "split", {"train", "test"});
family.set_generalisation_group("member");
family.declare_parameter("gamma", "condition", "m2 s-1");
family.declare_field("cp", "node", "1");
family.set_mesh(base.n_points(), {base.celltypes, base.cell_offsets, base.cell_connectivity});
for (const auto& [name, radius] : members) {
  const Ring member = ring(48, 12, radius);
  for (const double gamma : {0.0, 2.0, 4.0}) {
    family.add_run({{"member", name}, {"gamma", gamma}, {"split", name == "wide" ? "test" : "train"}},
                   {{"cp", pressure(member.t, member.r, radius, gamma)}},
                   gamut::Geometry{member.mesh.points, std::nullopt, {}});
  }
}
family.close();
```

///

/// tab | Rust

```rust
let mut family = gamut::create("family.gamut", "example family", "shared", "group:member")?;
family.declare_coordinates("m", 2)?;
family.declare_label("member", "group", &["slim", "base", "wide"])?;
family.declare_label("split", "split", &["train", "test"])?;
family.set_generalisation_group("member")?;
family.declare_parameter("gamma", "condition", "m2 s-1")?;
family.declare_field("cp", "node", "1")?;
family.set_mesh_nodes(base.points.len() / 2, &cells, &[])?;
for (name, radius) in members {
    let member = ring(48, 12, radius);
    for gamma in [0.0, 2.0, 4.0] {
        let split = if name == "wide" { "test" } else { "train" };
        family.add_run_with_geometry(&[("member", name.into()), ("gamma", gamma.into()), ("split", split.into())],
                                     &[("cp", &pressure(&member.t, &member.r, radius, gamma))],
                                     &gamut::Geometry { points: &member.mesh.points, ..Default::default() })?;
    }
}
family.close()?;
```

///

- The mesh is `per` `group:member`: the geometry changes from one member
  of the `member` label to the next, and is the same for every run of a
  member. The label's role is `group`: rows that belong together.
- `set_mesh` gives the cells and the node count once; the
  points come with the runs.
- Each run of a member may pass its points; the first sets the member's
  geometry, and a later one must be the same (a different geometry for
  the same member is refused).
- A label with the role `split` publishes which runs are for training and
  which for testing, so everyone who uses the file tests the same way.
  Here the wide cylinder is held out whole.
- The generalization group, `member`, records that a fair test of a model
  trained on this study holds out whole members. A published split that
  puts runs of one member on both sides is reported (W1).

## Reading

/// tab | Python

```python
with gamut.open("family.gamut") as study:
    member = study.values("member")
    print(study.n_rows, "runs on", len(set(member)), "members of one topology")
    for name in study.describe("member").categories:
        first = np.flatnonzero(member == name)[0]
        print(f"  {name}: first node at x = {study.mesh(row=first).points[0, 0]:.2f} m")
    print("cp at the first node, run by run:", " ".join(f"{v:.2f}" for v in study.values("cp", nodes=0)))
    test = study.values("split") == "test"
    print("held out for testing:", test.sum(), "runs of", ", ".join(sorted(set(member[test]))))
```

///

/// tab | MATLAB

```matlab
study = gamut.open('family.gamut');
member = study.values('member');
fprintf('%d runs on %d members of one topology\n', study.nRows, numel(unique(member)));
for name = study.describe('member').categories'
    first = find(member == name{1}, 1);
    fprintf('  %s: first node at x = %.2f m\n', name{1}, study.mesh(row=first).points(1, 1));
end
fprintf('cp at the first node, run by run:%s\n', sprintf(' %.2f', study.values('cp', nodes=1)));
test = study.values('split') == "test";
fprintf('held out for testing: %d runs of %s\n', nnz(test), strjoin(unique(member(test)), ', '));
study.close();
```

///

/// tab | Julia

```julia
GamutFile.open("family.gamut") do study
    member = GamutFile.values(study, "member")
    println(study.n_rows, " runs on ", length(unique(member)), " members of one topology")
    for name in GamutFile.describe(study, "member").categories
        row = findfirst(==(name), member)
        @printf("  %s: first node at x = %.2f m\n", name, GamutFile.mesh(study; row).points[1, 1])
    end
    cp = GamutFile.values(study, "cp"; nodes=1)
    println("cp at the first node, run by run: ", join((@sprintf("%.2f", v) for v in cp), " "))
    test = GamutFile.values(study, "split") .== "test"
    println("held out for testing: ", sum(test), " runs of ", join(unique(member[test]), ", "))
end
```

///

/// tab | C++

```cpp
const auto study = gamut::open_study("family.gamut");
const std::vector<std::string> member = study.values<std::string>("member").values;
std::printf("%zu runs on %zu members of one topology\n", member.size(),
            std::set<std::string>(member.begin(), member.end()).size());
for (const std::string& name : study.describe("member").categories) {
  const int64_t first = std::find(member.begin(), member.end(), name) - member.begin();
  std::printf("  %s: first node at x = %.2f m\n", name.c_str(), study.mesh("", gamut::row(first)).points[0]);
}
std::printf("cp at the first node, run by run:");
for (const double v : study.values("cp", gamut::node(0))) std::printf(" %.2f", v);
std::printf("\n");
const auto split = study.values<std::string>("split");
std::set<std::string> held;
for (size_t row = 0; row < split.size(); ++row)
  if (split[row] == "test") held.insert(member[row]);
std::printf("held out for testing: %td runs of", std::count(split.begin(), split.end(), "test"));
for (const std::string& name : held) std::printf(" %s", name.c_str());
std::printf("\n");
```

///

/// tab | Rust

```rust
let study = study::open("family.gamut")?;
let member = study.values::<String>("member", ..)?.values;
println!("{} runs on {} members of one topology", member.len(), BTreeSet::from_iter(&member).len());
for name in study.describe("member")?.categories {
    if let Some(first) = member.iter().position(|m| *m == name) {
        println!("  {name}: first node at x = {:.2} m", study.mesh("", row(first))?.points[0]);
    }
}
let first_node = study.values::<f64>("cp", node(0))?;
println!("cp at the first node, run by run:{}",
         first_node.values.iter().map(|v| format!(" {v:.2}")).collect::<String>());
let split = study.values::<String>("split", ..)?;
let test: Vec<&str> = (0..split.len()).filter(|&row| split[row] == "test").map(|row| member[row].as_str()).collect();
let held: BTreeSet<&str> = test.iter().copied().collect();
println!("held out for testing: {} runs of {}", test.len(), Vec::from_iter(held).join(", "));
```

///

Each prints:

```text
9 runs on 3 members of one topology
  slim: first node at x = 0.80 m
  base: first node at x = 1.00 m
  wide: first node at x = 1.20 m
cp at the first node, run by run: 1.00 0.84 0.37 1.00 0.90 0.59 1.00 0.93 0.72
held out for testing: 3 runs of wide
```

`mesh(row=...)` gives the shape that a run used, whichever way it is stored.
The first node sits on each cylinder's wall
where the flow stops when there is no circulation, so its pressure
coefficient is 1 there on every member, and falls by less on the larger
cylinders as circulation grows.

## Adding a field to an existing family

A file opened to append takes more runs, and its declarations stay as they
are. To add a field, read the family and write a new file that has the old
fields and the new one. Here the new field is the flow speed, computed
from the pressure coefficient. In your study, it is what your solver gives
for each run on the same nodes.

The values are at hand for all runs, so the new file is written a column at a
time, which `gamut/2` can do. `create` is told the number of rows, and each
input, label, mesh and result is then added with its values.

```python
with gamut.open("family.gamut") as old, \
        gamut.create("family_speed.gamut", format="gamut/2", n_rows=old.n_rows,
                     labels={"member": "group", "split": "split"}, generalisation_group="member") as new:
    for name in ("member", "split"):
        new.add_label(name, old.values(name))
    new.add_quantity("gamma", "m2 s-1", old.values("gamma"), role="condition")
    shapes = [old.mesh(row=np.flatnonzero(member == name)[0]) for name in members]
    new.add_mesh("cylinder", shapes, units="m", varies="points", group="member")
    cp = old.values("cp")
    new.add_quantity("cp", "1", cp, mesh="cylinder", role="result")
    new.add_quantity("speed", "m s-1", np.sqrt(np.maximum(1 - cp, 0)), mesh="cylinder", role="result")

with gamut.open("family_speed.gamut") as study:
    print(study)
    print(f"fastest flow on a wide cylinder: {study.values('speed', rows=test).max():.2f} m/s")
```

It prints:

```text
Study 'family_speed.gamut' (gamut/2)
  rows      9, IDs 0, 1, 2, 3, ...
  inputs    gamma     m2 s-1  one per row, condition
  results   cp        1       at the nodes of cylinder
            speed     m s-1   at the nodes of cylinder
  labels    member            one per row, group: slim, base and wide
            split             one per row, split: train and test
  meshes    cylinder  m       same points and cells, other positions per row, 576 points, 528 cells, 3 shapes
fastest flow on a wide cylinder: 2.53 m/s
```

`group="member"` says that the mesh has one shape for each category of
`member`, in their order. The new file is a study of its own. Declare again
what else the old one has, such as constants, mesh labels, a license or a
portion marking. For fields larger than memory, give `add_quantity` a
generator with one run at a time ([large studies](large-studies.md)).

When runs that share a shape are added one at a time to a `gamut/2` file,
number the shape: `add_run(..., mesh=mesh, shape_id=2)`. The shape is stored
once, and another mesh under the same number is refused.

## Notes

- A mesh that deforms with every run, such as an aeroelastic or optimization
  history, needs no group: declare `meshes={"mesh": {"units": "m", "varies":
  "points"}}` and give each run its mesh, in either format.
- Coordinates are always absolute positions, never displacements.
- When the members are meshed separately, with different node counts or
  connectivity, the study is a [changing mesh](04-changing-meshes.md)
  instead, and fields no longer compare node by node.

Source: [Python](https://github.com/bijective-systems-org/gamut/blob/main/examples/03_geometry_family.py),
[MATLAB](https://github.com/bijective-systems-org/gamut/blob/main/examples/matlab/family.m),
[Julia](https://github.com/bijective-systems-org/gamut/blob/main/examples/julia/family.jl),
[C++](https://github.com/bijective-systems-org/gamut/blob/main/examples/cpp/family.cpp),
[Rust](https://github.com/bijective-systems-org/gamut/blob/main/examples/rust/family.rs).
[Run the examples](README.md#run-the-examples) with
`examples/03_geometry_family.py` in Python or `family` in the other languages.

Next: [changing meshes](04-changing-meshes.md).
