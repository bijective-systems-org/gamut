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

/// tab | Python

```python
with gamut.create("family.gamut", source="example family",
                  labels={"member": {"role": "group", "categories": list(members)},
                          "split": {"role": "split", "categories": ["train", "test"]}},
                  generalisation_group="member",
                  inputs={"gamma": {"units": "m2 s-1", "role": "condition"}},
                  results={"cp": {"units": "1", "at": "node"}},
                  meshes={"mesh": {"units": "m", "varies": "points", "group": "member"}}) as study:
    for name, radius in members.items():
        points, cells, t, r = ring(radius=radius)
        shape = gamut.Mesh(points, cells)
        for gamma in (0.0, 2.0, 4.0):
            study.add_run({"member": name, "gamma": gamma, "split": "test" if name == "wide" else "train",
                           "cp": pressure(t, r, radius, gamma)}, mesh=shape)
```

///

/// tab | MATLAB

```matlab
study = gamut.create('family.gamut', source="example family", ...
    labels=struct('member', struct('role', 'group', 'categories', {names}), ...
                  'split', struct('role', 'split', 'categories', ["train" "test"])), ...
    generalisationGroup="member", ...
    inputs=struct('gamma', struct('units', 'm2 s-1', 'role', 'condition')), ...
    results=struct('cp', struct('units', '1', 'at', 'node')), ...
    meshes=struct('mesh', struct('units', 'm', 'varies', 'points', 'group', 'member')));
for k = 1:numel(names)
    [points, cells, t, r] = cylinderRing(radii(k));
    shape = gamut.Mesh(points, cells);
    split = 'train';
    if strcmp(names{k}, 'wide'), split = 'test'; end
    for gamma = [0 2 4]
        study.addRun(struct('member', names{k}, 'gamma', gamma, 'split', split, ...
            'cp', cylinderPressure(t, r, radii(k), gamma)), mesh=shape);
    end
end
study.close();
```

///

/// tab | Julia

```julia
GamutFile.create("family.gamut"; source="example family",
                 labels=(member=(role="group", categories=first.(members)),
                         split=(role="split", categories=["train", "test"])),
                 generalisation_group="member",
                 inputs=(gamma=(units="m2 s-1", role="condition"),),
                 results=(cp=(units="1", at="node"),),
                 meshes=(mesh=(units="m", varies="points", group="member"),)) do study
    for (name, radius) in members
        points, cells, t, r = ring(; radius)
        shape = GamutFile.Mesh(points, cells)
        for gamma in (0.0, 2.0, 4.0)
            GamutFile.add_run!(study, (; member=name, gamma, split=name == "wide" ? "test" : "train",
                                         cp=pressure(t, r; radius, gamma)); mesh=shape)
        end
    end
end
```

///

/// tab | C++

```cpp
auto family = gamut::create_study("family.gamut");
family.set("source", "example family");
family.set("generalisation_group", "member");
family.label("member", {{"role", "group"}, {"categories", {"slim", "base", "wide"}}});
family.label("split", {{"role", "split"}, {"categories", {"train", "test"}}});
family.input("gamma", {{"units", "m2 s-1"}, {"role", "condition"}});
family.result("cp", {{"units", "1"}, {"at", "node"}});
family.mesh("mesh", {{"units", "m"}, {"varies", "points"}, {"group", "member"}});
for (const auto& [name, radius] : members) {
  const Ring shape = ring(48, 12, radius);
  for (const double gamma : {0.0, 2.0, 4.0})
    family.add_run({{"member", name}, {"gamma", gamma}, {"split", name == "wide" ? "test" : "train"},
                    {"cp", pressure(shape.t, shape.r, radius, gamma)}}, shape.mesh);
}
family.close();
```

///

/// tab | Rust

```rust
let mut family = study::create("family.gamut")?;
family.set("source", "example family")?;
family.set("generalisation_group", "member")?;
family.label("member", &[("role", "group".into()), ("categories", ["slim", "base", "wide"].into())])?;
family.label("split", &[("role", "split".into()), ("categories", ["train", "test"].into())])?;
family.input("gamma", &[("units", "m2 s-1".into()), ("role", "condition".into())])?;
family.result("cp", &[("units", "1".into()), ("at", "node".into())])?;
family.mesh("mesh", &[("units", "m".into()), ("varies", "points".into()), ("group", "member".into())])?;
for (name, radius) in members {
    let shape = ring(48, 12, radius);
    let split = if name == "wide" { "test" } else { "train" };
    for gamma in [0.0, 2.0, 4.0] {
        family.add_run(&[("member", name.into()), ("gamma", gamma.into()), ("split", split.into()),
                         ("cp", pressure(&shape.t, &shape.r, radius, gamma).into())], &[("mesh", &shape.mesh)])?;
    }
}
family.close()?;
```

///

- `"varies": "points"` says that the points move from run to run while the cells
  stay the same, so node *k* is one place on every shape.
- `"group": "member"` says that the runs of one member have one shape. The file
  stores it once. `member` is a label of the role `group`: rows that belong
  together.
- Give the mesh with every run. A mesh that differs from the one its member already
  has is refused. A new shape needs a member name of its own.
- A label with the role `split` marks the runs intended for training and
  testing. Here all runs of the wide cylinder are marked for testing.
- The generalization group, `member`, says to keep each cylinder's runs
  together. In `gamut/2`, check that no member appears on both sides of
  the split before fitting. The application selects the runs to fit.
  [Comparing a model with measurements](compare.md) shows how to record
  which runs the fit used.

Without `group`, the file stores the points of every run, also where several
runs have the same shape.

## Reading

A group can list members that have no runs. `gamut info family.gamut`
and the study summary list them under `without rows`. The examples look
up the first run of each member that has one.

/// tab | Python

```python
with gamut.open("family.gamut") as study:
    member = study.values("member")
    print(study.n_rows, "runs on", len(set(member)), "members of one topology")
    for name in study.describe("member").categories:
        rows = np.flatnonzero(member == name)
        if not rows.size:
            continue
        first = rows[0]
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
    if isempty(first), continue, end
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
        isnothing(row) && continue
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
  const auto found = std::find(member.begin(), member.end(), name);
  if (found == member.end()) continue;
  const int64_t first = found - member.begin();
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

`mesh(row=...)` gives the shape of a run. The first node sits on each cylinder's wall
where the flow stops when there is no circulation, so its pressure
coefficient is 1 there on every member, and falls by less on the larger
cylinders as circulation grows.

## When a design has no mesh

Choose how to store the geometry before splitting the jobs. If the
recipient needs to know which designs failed, keep each attempt as a row
with its inputs and a status such as `mesh failed`. The last two choices
below allow this.

| What the designs share | How to store it |
|---|---|
| The same nodes and cells, with one known shape per member | Use `varies="points"` and `group="member"` as above. Every member used by a row needs coordinates. |
| The same nodes and cells, with some positions missing | Store the positions as fields. Each row has its own coordinates. |
| No common topology | Use `varies="mesh"` and give [a reason in place of a missing mesh](12-missing-values.md#writing). Node IDs belong to each shape separately. |

For the first case, you can list all planned designs in the categories of
`member` and supply rows only for designs with a mesh. A category without
a row preserves the name alone. It tells the recipient neither the inputs
nor why there is no run. The same list in every [parallel job](09-combining-files.md#parallel-jobs-in-gamut2)
lets the recipient check the family after joining.

For the second case, write by column. Give
`study.add_mesh("wing", design, units="m", positions="position")`
a nominal mesh with the shared node and cell IDs. Supply
[`position` as a vector field](exchange.md#shapes-that-a-model-computes)
of absolute coordinates. For the failed row, give every coordinate NaN
with reason `"failed"`. Give each missing floating-point result its own
reason. Keep any independent measurements.

The nominal mesh is a reference for comparison. It never supplies a
missing shape. The Python writer needs a mesh with finite points even
when you omit the reference from the file with `reference=False`.
If several rows must have the same shape, check their positions by
member and node ID in the exporting program. Grouping rows alone
leaves their position fields free to differ.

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

This example copies a complete family. The column writer takes one shape
per category in dictionary order. For a family with unused categories, use
the run writer above to preserve the full list without supplying extra shapes. The new file is a study of its own. Declare again
what else the old one has, such as constants, mesh labels, a license or a
portion marking. For fields larger than memory, give `add_quantity` a
generator with one run at a time ([large studies](large-studies.md)).

## Notes

- A mesh that deforms with every run, such as an aeroelastic or optimization
  history, needs no group.
- Where runs share a shape and no label says which, number the shape in a `gamut/2`
  file: `add_run(..., mesh=shape, shape_id=2)`.
- Coordinates are always absolute positions, never displacements.
- When the members are meshed separately, with different node counts or
  connectivity, declare `"varies": "mesh"` with the same `group`. Fields then no
  longer compare node by node ([changing meshes](04-changing-meshes.md)).

Source: [Python](https://github.com/bijective-systems-org/gamut/blob/main/examples/03_geometry_family.py),
[MATLAB](https://github.com/bijective-systems-org/gamut/blob/main/examples/matlab/family.m),
[Julia](https://github.com/bijective-systems-org/gamut/blob/main/examples/julia/family.jl),
[C++](https://github.com/bijective-systems-org/gamut/blob/main/examples/cpp/family.cpp),
[Rust](https://github.com/bijective-systems-org/gamut/blob/main/examples/rust/family.rs).
[Run the examples](README.md#run-the-examples) with
`examples/03_geometry_family.py` in Python or `family` in the other languages.

Next: [changing meshes](04-changing-meshes.md).
