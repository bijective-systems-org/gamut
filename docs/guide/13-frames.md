# 13. Frames

A force of 2800 N along z is lift when z points up and downforce when z points
down. The file has to say which. A **frame** gives a name to a set of axes, and a
force, a coefficient or a mesh names the frame that it is given in.

This needs [`gamut/2`](../concepts/formats.md) and Gamut 3.1, also to read the file. Everything here is optional, and a study
that names no frame is written as before.

## One force

/// tab | Python

```python
with gamut.create("one_force.gamut", format="gamut/2",
                  frames={"body": "x aft, y to starboard, z up, origin at the nose"},
                  inputs={"alpha": {"units": "degree", "role": "condition"}},
                  results={"force": {"units": "N", "vector": ["x", "y", "z"], "frame": "body"}}) as study:
    study.add_run({"alpha": 4.0, "force": [40.0, 0.0, 2800.0]})

with gamut.open("one_force.gamut") as study:
    print(study)
    print(study.values("force"), study.describe("force").frame)
```

```text
Study 'one_force.gamut' (gamut/2)
  rows      1, ID 0
  inputs    alpha  degree  one per row, condition
  results   force  N       one per row, along x, y, z of body
  frames    body  x aft, y to starboard, z up, origin at the nose
[[  40.    0. 2800.]] body
```

///

/// tab | MATLAB

```matlab
study = gamut.create('one_force.gamut', format="gamut/2", ...
    frames=struct('body', 'x aft, y to starboard, z up, origin at the nose'), ...
    inputs=struct('alpha', struct('units', 'degree', 'role', 'condition')), ...
    results=struct('force', struct('units', 'N', 'vector', ["x" "y" "z"], 'frame', 'body')));
study.addRun(struct('alpha', 4, 'force', [40 0 2800]));
study.close();

study = gamut.open('one_force.gamut');
disp(study)
fprintf('%g %g %g in %s\n', study.values('force', rows=1), study.describe('force').frame);
study.close();
```

```text
Study 'one_force.gamut' (gamut/2)
  rows      1, ID 0
  inputs    alpha  degree  one per row, condition
  results   force  N       one per row, along x, y, z of body
  frames    body  x aft, y to starboard, z up, origin at the nose
40 0 2800 in body
```

///

/// tab | Julia

```julia
GamutFile.create("one_force.gamut"; format="gamut/2",
                 frames=(body="x aft, y to starboard, z up, origin at the nose",),
                 inputs=(alpha=(units="degree", role="condition"),),
                 results=(force=(units="N", vector=("x", "y", "z"), frame="body"),)) do study
    GamutFile.add_run!(study, (alpha=4.0, force=[40.0, 0.0, 2800.0]))
end

GamutFile.open("one_force.gamut") do study
    println(study)
    force = GamutFile.values(study, "force"; rows=1)
    @printf("%g %g %g in %s\n", force..., GamutFile.describe(study, "force").frame)
end
```

```text
Study 'one_force.gamut' (gamut/2)
  rows      1, ID 0
  inputs    alpha  degree  one per row, condition
  results   force  N       one per row, along x, y, z of body
  frames    body  x aft, y to starboard, z up, origin at the nose
40 0 2800 in body
```

///

/// tab | C++

```cpp
auto one = gamut::create_study("one_force.gamut", "gamut/2");
one.frame("body", "x aft, y to starboard, z up, origin at the nose");
one.input("alpha", {{"units", "degree"}, {"role", "condition"}});
one.result("force", {{"units", "N"}, {"vector", {"x", "y", "z"}}, {"frame", "body"}});
one.add_run({{"alpha", 4.0}, {"force", std::vector<double>{40.0, 0.0, 2800.0}}});
one.close();

const auto study = gamut::open_study("one_force.gamut");
std::cout << study << "\n";
const auto force = study.values("force");
std::printf("%g %g %g in %s\n", force(0, 0), force(0, 1), force(0, 2), study.describe("force").frame.c_str());
```

```text
Study 'one_force.gamut' (gamut/2)
  rows      1, ID 0
  inputs    alpha  degree  one per row, condition
  results   force  N       one per row, along x, y, z of body
  frames    body  x aft, y to starboard, z up, origin at the nose
40 0 2800 in body
```

///

/// tab | Rust

```rust
let mut one = study::create("one_force.gamut")?;
one.frame("body", "x aft, y to starboard, z up, origin at the nose")?;
one.input("alpha", &[("units", "degree".into()), ("role", "condition".into())])?;
one.result("force", &[("units", "N".into()), ("vector", ["x", "y", "z"].into()), ("frame", "body".into())])?;
one.add_run(&[("alpha", 4.0.into()), ("force", vec![40.0, 0.0, 2800.0].into())], &[])?;
one.close()?;

let study = study::open("one_force.gamut")?;
println!("{study}");
println!("{:?} in {}", study.values::<f64>("force", row(0))?.values, study.describe("force")?.frame.unwrap_or_default());
```

```text
Study 'one_force.gamut' (gamut/2)
  rows      1, ID 0
  inputs    alpha  degree  one per row, condition
  results   force  N       one per row, along x, y, z of body
  frames    body  x aft, y to starboard, z up, origin at the nose
[40.0, 0.0, 2800.0] in body
```

///

A frame can be a sentence alone. `"vector"` lists the direction of each column. One
force per run needs `"frame"` for it, since a run has no axes of its own.

A single value has `"component"` in place of `"vector"`, as `"component": "z"`. A minus
sign gives the opposite direction: where z points down, lift is along `"-z"`.

## What a coefficient was made with

A lift coefficient is of no use without its reference area. `"reference_values"`
names it. This needs no frame.

/// tab | Python

```python
with gamut.create("coefficient.gamut", format="gamut/2",
                  inputs={"alpha": {"units": "degree", "role": "condition"},
                          "q": {"units": "Pa", "role": "condition"}},
                  constants={"sref": (12.5, "m2")},
                  results={"cl": {"units": "1", "reference_values": {"area": "sref", "dynamic_pressure": "q"}}}) as study:
    study.add_run({"alpha": 4.0, "q": 520.0, "cl": 0.43})

with gamut.open("coefficient.gamut") as study:
    of = study.describe("cl").reference_values
    print(of, study.values(of["area"]), study.values(of["dynamic_pressure"]))
```

```text
{'area': 'sref', 'dynamic_pressure': 'q'} 12.5 [520.]
```

///

/// tab | MATLAB

```matlab
study = gamut.create('coefficient.gamut', format="gamut/2", ...
    inputs=struct('alpha', struct('units', 'degree', 'role', 'condition'), 'q', struct('units', 'Pa', 'role', 'condition')), ...
    constants=struct('sref', {{12.5, 'm2'}}), ...
    results=struct('cl', struct('units', '1', 'referenceValues', struct('area', 'sref', 'dynamic_pressure', 'q'))));
study.addRun(struct('alpha', 4, 'q', 520, 'cl', 0.43));
study.close();

study = gamut.open('coefficient.gamut');
of = study.describe('cl').referenceValues;
fprintf('area: %s, %g\n', of.area, study.values(of.area));
fprintf('dynamic_pressure: %s, %g\n', of.dynamic_pressure, study.values(of.dynamic_pressure, rows=1));
study.close();
```

```text
area: sref, 12.5
dynamic_pressure: q, 520
```

///

/// tab | Julia

```julia
GamutFile.create("coefficient.gamut"; format="gamut/2",
                 inputs=(alpha=(units="degree", role="condition"), q=(units="Pa", role="condition")),
                 constants=(sref=(12.5, "m2"),),
                 results=(cl=(units="1", reference_values=(area="sref", dynamic_pressure="q")),)) do study
    GamutFile.add_run!(study, (alpha=4.0, q=520.0, cl=0.43))
end

GamutFile.open("coefficient.gamut") do study
    of = GamutFile.describe(study, "cl").reference_values
    @printf("area: %s, %g\n", of["area"], GamutFile.values(study, of["area"]))
    @printf("dynamic_pressure: %s, %g\n", of["dynamic_pressure"], GamutFile.values(study, of["dynamic_pressure"]; rows=1))
end
```

```text
area: sref, 12.5
dynamic_pressure: q, 520
```

///

/// tab | C++

```cpp
auto one = gamut::create_study("coefficient.gamut", "gamut/2");
one.input("alpha", {{"units", "degree"}, {"role", "condition"}});
one.input("q", {{"units", "Pa"}, {"role", "condition"}});
one.constant("sref", 12.5, "m2");
one.result("cl", {{"units", "1"}, {"reference_values", {{"area", "sref"}, {"dynamic_pressure", "q"}}}});
one.add_run({{"alpha", 4.0}, {"q", 520.0}, {"cl", 0.43}});
one.close();

const auto study = gamut::open_study("coefficient.gamut");
for (const auto& [word, name] : study.describe("cl").reference_values)
  std::printf("%s: %s, %g\n", word.c_str(), name.c_str(), study.values(name)[0]);
```

```text
area: sref, 12.5
dynamic_pressure: q, 520
```

///

/// tab | Rust

```rust
let mut one = study::create("coefficient.gamut")?;
one.input("alpha", &[("units", "degree".into()), ("role", "condition".into())])?;
one.input("q", &[("units", "Pa".into()), ("role", "condition".into())])?;
one.constant("sref", 12.5, "m2")?;
one.result("cl", &[("units", "1".into()),
                   ("reference_values", [("area", "sref"), ("dynamic_pressure", "q")].into())])?;
one.add_run(&[("alpha", 4.0.into()), ("q", 520.0.into()), ("cl", 0.43.into())], &[])?;
one.close()?;

let study = study::open("coefficient.gamut")?;
for (word, name) in study.describe("cl")?.reference_values {
    println!("{word}: {name}, {}", study.values::<f64>(&name, ..)?.values[0]);
}
```

```text
area: sref, 12.5
dynamic_pressure: q, 520
```

///

Each entry pairs a reference word with the name of a value in the study.
Here `sref` is constant and `q` varies by run. Gamut stores no formula.

Use `area`, `length`, `dynamic_pressure`, `density`, `speed`, `pressure`,
`temperature` or `moment_center`. For a reference of your own, start the
word with `own_`. For example, `{"own_span": "bref"}` names a span stored
as `bref`. Describe what span you used so another engineer can interpret it.

## Axes that turn with the run

Drag is along the flow and lift is across it, so the wind axes turn with the angle
of attack. The frame `wind` is given in the frame `body`, its `"parent"`, by the direction
of each axis. Directions are made from the angle first:

/// tab | Python

```python
def wind_axes(alpha):
    """The directions of drag and lift at an angle of attack in degrees, in body axes with x aft and z up."""
    a = np.radians(alpha)
    return [np.cos(a), 0.0, np.sin(a)], [-np.sin(a), 0.0, np.cos(a)]
```

```python
made_with = {"area": "sref", "dynamic_pressure": "q"}
with gamut.create("wing.gamut", format="gamut/2",
                  frames={"body": "x aft, y to starboard, z up, origin at the nose",
                          "wind": {"parent": "body", "origin": "same",
                                   "axes": {"x": "drag_direction", "z": "lift_direction"}}},
                  inputs={"alpha": {"units": "degree", "role": "condition"},
                          "q": {"units": "Pa", "role": "condition"}},
                  constants={"sref": (12.5, "m2")},
                  results={"force": {"units": "N", "vector": ["x", "y", "z"], "frame": "body"},
                           "cd": {"units": "1", "component": "x", "frame": "wind", "reference_values": made_with},
                           "cl": {"units": "1", "component": "z", "frame": "wind", "reference_values": made_with}}) as study:
    for alpha, force in ((0.0, [120.0, 0.0, 900.0]), (4.0, [40.0, 0.0, 2800.0])):
        drag, lift = wind_axes(alpha)
        study.add_run({"alpha": alpha, "q": 520.0, "force": force,
                       "cd": np.dot(force, drag) / (520.0 * 12.5), "cl": np.dot(force, lift) / (520.0 * 12.5),
                       "drag_direction": drag, "lift_direction": lift})
```

///

/// tab | MATLAB

```matlab
function [drag, lift] = windAxes(alpha)
% The directions of drag and lift at an angle of attack in degrees, in body axes with x aft and z up.
drag = [cosd(alpha) 0 sind(alpha)];
lift = [-sind(alpha) 0 cosd(alpha)];
end
```

```matlab
madeWith = struct('area', 'sref', 'dynamic_pressure', 'q');
study = gamut.create('wing.gamut', format="gamut/2", ...
    frames=struct('body', 'x aft, y to starboard, z up, origin at the nose', ...
        'wind', struct('parent', 'body', 'origin', 'same', ...
            'axes', struct('x', 'drag_direction', 'z', 'lift_direction'))), ...
    inputs=struct('alpha', struct('units', 'degree', 'role', 'condition'), 'q', struct('units', 'Pa', 'role', 'condition')), ...
    constants=struct('sref', {{12.5, 'm2'}}), ...
    results=struct('force', struct('units', 'N', 'vector', ["x" "y" "z"], 'frame', 'body'), ...
        'cd', struct('units', '1', 'component', 'x', 'frame', 'wind', 'referenceValues', madeWith), ...
        'cl', struct('units', '1', 'component', 'z', 'frame', 'wind', 'referenceValues', madeWith)));
alpha = [0 4];
force = [120 0 900; 40 0 2800];
for k = 1:numel(alpha)
    [drag, lift] = windAxes(alpha(k));
    study.addRun(struct('alpha', alpha(k), 'q', 520, 'force', force(k, :), ...
        'cd', dot(force(k, :), drag) / (520 * 12.5), 'cl', dot(force(k, :), lift) / (520 * 12.5), ...
        'drag_direction', drag, 'lift_direction', lift));
end
study.close();
```

///

/// tab | Julia

```julia
"""The directions of drag and lift at an angle of attack in degrees, in body axes with x aft and z up."""
wind_axes(alpha) = [cosd(alpha), 0.0, sind(alpha)], [-sind(alpha), 0.0, cosd(alpha)]
```

```julia
made_with = (area="sref", dynamic_pressure="q")
GamutFile.create("wing.gamut"; format="gamut/2",
                 frames=(body="x aft, y to starboard, z up, origin at the nose",
                         wind=(parent="body", origin="same", axes=(x="drag_direction", z="lift_direction"))),
                 inputs=(alpha=(units="degree", role="condition"), q=(units="Pa", role="condition")),
                 constants=(sref=(12.5, "m2"),),
                 results=(force=(units="N", vector=("x", "y", "z"), frame="body"),
                          cd=(units="1", component="x", frame="wind", reference_values=made_with),
                          cl=(units="1", component="z", frame="wind", reference_values=made_with))) do study
    for (alpha, force) in (0.0 => [120.0, 0.0, 900.0], 4.0 => [40.0, 0.0, 2800.0])
        drag, lift = wind_axes(alpha)
        GamutFile.add_run!(study, (; alpha, q=520.0, force, cd=dot(force, drag) / (520.0 * 12.5),
                                   cl=dot(force, lift) / (520.0 * 12.5), drag_direction=drag, lift_direction=lift))
    end
end
```

///

/// tab | C++

```cpp
using Vector = std::vector<double>;

static double dot(const Vector& a, const Vector& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
// The direction of drag or lift at an angle of attack in degrees, in body axes with x aft and z up.
static Vector drag_axis(double alpha) {
  const double a = alpha * std::acos(-1.0) / 180.0;
  return {std::cos(a), 0.0, std::sin(a)};
}
static Vector lift_axis(double alpha) {
  const double a = alpha * std::acos(-1.0) / 180.0;
  return {-std::sin(a), 0.0, std::cos(a)};
}
```

```cpp
auto wing = gamut::create_study("wing.gamut", "gamut/2");
wing.frame("body", "x aft, y to starboard, z up, origin at the nose");
wing.frame("wind", {{"parent", "body"}, {"origin", "same"},
                    {"axes", {{"x", "drag_direction"}, {"z", "lift_direction"}}}});
wing.input("alpha", {{"units", "degree"}, {"role", "condition"}});
wing.input("q", {{"units", "Pa"}, {"role", "condition"}});
wing.constant("sref", 12.5, "m2");
const gamut::Entry made_with{{"area", "sref"}, {"dynamic_pressure", "q"}};
wing.result("force", {{"units", "N"}, {"vector", {"x", "y", "z"}}, {"frame", "body"}});
wing.result("cd", {{"units", "1"}, {"component", "x"}, {"frame", "wind"}, {"reference_values", made_with}});
wing.result("cl", {{"units", "1"}, {"component", "z"}, {"frame", "wind"}, {"reference_values", made_with}});
const auto run = [&](double alpha, const Vector& force) {
  const Vector drag = drag_axis(alpha), lift = lift_axis(alpha);
  wing.add_run({{"alpha", alpha}, {"q", 520.0}, {"force", force},
                {"cd", dot(force, drag) / (520.0 * 12.5)}, {"cl", dot(force, lift) / (520.0 * 12.5)},
                {"drag_direction", drag}, {"lift_direction", lift}});
};
run(0.0, {120.0, 0.0, 900.0});
run(4.0, {40.0, 0.0, 2800.0});
wing.close();
```

///

/// tab | Rust

```rust
fn dot(a: [f64; 3], b: [f64; 3]) -> f64 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}
/// The directions of drag and lift at an angle of attack in degrees, in body axes with x aft and z up.
fn wind_axes(alpha: f64) -> ([f64; 3], [f64; 3]) {
    let (sine, cosine) = alpha.to_radians().sin_cos();
    ([cosine, 0.0, sine], [-sine, 0.0, cosine])
}
```

```rust
let mut wing = study::create("wing.gamut")?;
wing.frame("body", "x aft, y to starboard, z up, origin at the nose")?;
wing.frame("wind", &[("parent", "body".into()), ("origin", "same".into()),
                     ("axes", [("x", "drag_direction"), ("z", "lift_direction")].into())])?;
wing.input("alpha", &[("units", "degree".into()), ("role", "condition".into())])?;
wing.input("q", &[("units", "Pa".into()), ("role", "condition".into())])?;
wing.constant("sref", 12.5, "m2")?;
wing.result("force", &[("units", "N".into()), ("vector", ["x", "y", "z"].into()), ("frame", "body".into())])?;
let made_with = Entry::from([("area", "sref"), ("dynamic_pressure", "q")]);
for (name, axis) in [("cd", "x"), ("cl", "z")] {
    wing.result(name, &[("units", "1".into()), ("component", axis.into()), ("frame", "wind".into()),
                        ("reference_values", made_with.clone())])?;
}
for (alpha, force) in [(0.0, [120.0, 0.0, 900.0]), (4.0, [40.0, 0.0, 2800.0])] {
    let (drag, lift) = wind_axes(alpha);
    wing.add_run(&[("alpha", alpha.into()), ("q", 520.0.into()), ("force", force.to_vec().into()),
                   ("cd", (dot(force, drag) / (520.0 * 12.5)).into()), ("cl", (dot(force, lift) / (520.0 * 12.5)).into()),
                   ("drag_direction", drag.to_vec().into()), ("lift_direction", lift.to_vec().into())], &[])?;
}
wing.close()?;
```

///

- `"axes"` names a vector for each axis that you know. `drag_direction` is declared by
  that, and every run then gives it: three numbers, x, y and z in `body`.
- Two complete axes determine the third by a cross product. If one entry of
  the third is missing, calculate the whole direction and label it as calculated.
  Keep the original readings separate.
- `"same"` says that the origin, or an axis, is that of the parent.

A reader can now check the coefficient:

/// tab | Python

```python
with gamut.open("wing.gamut") as study:
    print(study)
    cl, lift = study.describe("cl"), study.values(study.describe("wind").axes["z"])
    area, q = (study.values(cl.reference_values[word]) for word in ("area", "dynamic_pressure"))
    print("stored:    ", study.values("cl").round(4))
    print("from force:", ((study.values("force") * lift).sum(axis=1) / (q * area)).round(4))
```

```text
Study 'wing.gamut' (gamut/2)
  rows       2, IDs 0, 1
  inputs     alpha           degree  one per row, condition
             q               Pa      one per row, condition
  results    force           N       one per row, along x, y, z of body
             cd              1       one per row, along x of wind; made with area sref, dynamic_pressure q
             cl              1       one per row, along z of wind; made with area sref, dynamic_pressure q
  other      drag_direction  1       one per row, the x axis of wind, written in body
             lift_direction  1       one per row, the z axis of wind, written in body
  constants  sref            m2      12.5
  frames     body  x aft, y to starboard, z up, origin at the nose
             wind  in body, same origin, x along drag_direction, z along lift_direction, y is z cross x
stored:     [0.1385 0.4293]
from force: [0.1385 0.4293]
```

///

/// tab | MATLAB

```matlab
study = gamut.open('wing.gamut');
disp(study)
of = study.describe('cl').referenceValues;
lift = study.values(study.describe('wind').axes.z);
fromForce = sum(study.values('force') .* lift, 2) ./ (study.values(of.dynamic_pressure) * study.values(of.area));
fprintf('stored %.4f, from force %.4f\n', [study.values('cl') fromForce].');
study.close();
```

```text
Study 'wing.gamut' (gamut/2)
  rows       2, IDs 0, 1
  inputs     alpha           degree  one per row, condition
             q               Pa      one per row, condition
  results    force           N       one per row, along x, y, z of body
             cd              1       one per row, along x of wind; made with area sref, dynamic_pressure q
             cl              1       one per row, along z of wind; made with area sref, dynamic_pressure q
  other      drag_direction  1       one per row, the x axis of wind, written in body
             lift_direction  1       one per row, the z axis of wind, written in body
  constants  sref            m2      12.5
  frames     body  x aft, y to starboard, z up, origin at the nose
             wind  in body, same origin, x along drag_direction, z along lift_direction, y is z cross x
stored 0.1385, from force 0.1385
stored 0.4293, from force 0.4293
```

///

/// tab | Julia

```julia
GamutFile.open("wing.gamut") do study
    println(study)
    cl, wind = GamutFile.describe(study, "cl"), GamutFile.describe(study, "wind")
    lift = GamutFile.values(study, wind.axes["z"])
    area, q = (GamutFile.values(study, cl.reference_values[word]) for word in ("area", "dynamic_pressure"))
    stored, force = GamutFile.values(study, "cl"), GamutFile.values(study, "force")
    for row in 1:study.n_rows
        @printf("stored %.4f, from force %.4f\n", stored[row], dot(force[row, :], lift[row, :]) / (q[row] * area))
    end
end
```

```text
Study 'wing.gamut' (gamut/2)
  rows       2, IDs 0, 1
  inputs     alpha           degree  one per row, condition
             q               Pa      one per row, condition
  results    force           N       one per row, along x, y, z of body
             cd              1       one per row, along x of wind; made with area sref, dynamic_pressure q
             cl              1       one per row, along z of wind; made with area sref, dynamic_pressure q
  other      drag_direction  1       one per row, the x axis of wind, written in body
             lift_direction  1       one per row, the z axis of wind, written in body
  constants  sref            m2      12.5
  frames     body  x aft, y to starboard, z up, origin at the nose
             wind  in body, same origin, x along drag_direction, z along lift_direction, y is z cross x
stored 0.1385, from force 0.1385
stored 0.4293, from force 0.4293
```

///

/// tab | C++

```cpp
const auto study = gamut::open_study("wing.gamut");
std::cout << study << "\n";
const auto made = study.describe("cl").reference_values;
const auto stored = study.values("cl"), force = study.values("force");
const auto lift = study.values(study.describe("wind").frame_axes.at("z"));
const auto area = study.values(made.at("area")), q = study.values(made.at("dynamic_pressure"));
for (size_t row = 0; row < stored.size(); ++row) {
  double along = 0.0;
  for (size_t k = 0; k < 3; ++k) along += force(row, k) * lift(row, k);
  std::printf("stored %.4f, from force %.4f\n", stored[row], along / (q[row] * area[0]));
}
```

```text
Study 'wing.gamut' (gamut/2)
  rows       2, IDs 0, 1
  inputs     alpha           degree  one per row, condition
             q               Pa      one per row, condition
  results    force           N       one per row, along x, y, z of body
             cd              1       one per row, along x of wind; made with area sref, dynamic_pressure q
             cl              1       one per row, along z of wind; made with area sref, dynamic_pressure q
  other      drag_direction  1       one per row, the x axis of wind, written in body
             lift_direction  1       one per row, the z axis of wind, written in body
  constants  sref            m2      12.5
  frames     body  x aft, y to starboard, z up, origin at the nose
             wind  in body, same origin, x along drag_direction, z along lift_direction, y is z cross x
stored 0.1385, from force 0.1385
stored 0.4293, from force 0.4293
```

///

/// tab | Rust

```rust
let study = study::open("wing.gamut")?;
println!("{study}");
let made = study.describe("cl")?.reference_values;
let (stored, force) = (study.values::<f64>("cl", ..)?, study.values::<f64>("force", ..)?);
let lift = study.values::<f64>(&study.describe("wind")?.frame_axes["z"], ..)?;
let (area, q) = (study.values::<f64>(&made["area"], ..)?, study.values::<f64>(&made["dynamic_pressure"], ..)?);
for k in 0..study.n_rows()? {
    let along: f64 = (0..3).map(|axis| force[[k, axis]] * lift[[k, axis]]).sum();
    println!("stored {:.4}, from force {:.4}", stored[k], along / (q[k] * area.values[0]));
}
```

```text
Study 'wing.gamut' (gamut/2)
  rows       2, IDs 0, 1
  inputs     alpha           degree  one per row, condition
             q               Pa      one per row, condition
  results    force           N       one per row, along x, y, z of body
             cd              1       one per row, along x of wind; made with area sref, dynamic_pressure q
             cl              1       one per row, along z of wind; made with area sref, dynamic_pressure q
  other      drag_direction  1       one per row, the x axis of wind, written in body
             lift_direction  1       one per row, the z axis of wind, written in body
  constants  sref            m2      12.5
  frames     body  x aft, y to starboard, z up, origin at the nose
             wind  in body, same origin, x along drag_direction, z along lift_direction, y is z cross x
stored 0.1385, from force 0.1385
stored 0.4293, from force 0.4293
```

///

## A store that falls away

A body that moves without deforming needs one mesh, given in a frame of its own. Only the
origin and the axes of that frame change from run to run.

/// tab | Python

```python
skin = gamut.Mesh([[0.0, 0.0, 0.0], [2.0, 0.0, 0.0], [1.0, 0.2, 0.0]], ([5], [0, 3], [0, 1, 2]))
with gamut.create("store.gamut", format="gamut/2",
                  frames={"aircraft": "x aft, y to starboard, z up, origin at the nose",
                          "store": {"parent": "aircraft", "origin": "store_position",
                                    "axes": {"x": "store_x", "y": "same", "z": "store_z"}}},
                  inputs={"time": {"units": "s", "role": "time"}},
                  meshes={"skin": {"units": "m", "frame": "store"}},
                  results={"store_position": {"units": "m", "vector": ["x", "y", "z"], "frame": "aircraft"},
                           "pressure": {"units": "Pa", "at": "node"}}) as study:
    for time in (0.0, 0.1, 0.2):
        pitch = 0.3 * time                                           # radians, nose up
        study.add_run({"time": time, "store_position": [5.0, 2.0, -1.0 - 4.9 * time**2],
                       "store_x": [np.cos(pitch), 0.0, -np.sin(pitch)], "store_z": [np.sin(pitch), 0.0, np.cos(pitch)],
                       "pressure": [101.0, 99.0, 98.0]}, mesh=skin)
```

```python
with gamut.open("store.gamut") as study:
    print(study)
    mesh, axes = study.mesh(row=2), study.describe("store").axes
    x, z = study.values(axes["x"])[2], study.values(axes["z"])[2]
    there = study.values("store_position")[2] + mesh.points @ np.array([x, np.cross(z, x), z])
    print(mesh.points[1], "in", mesh.frame, "is", there[1].round(3), "in aircraft")
```

```text
Study 'store.gamut' (gamut/2)
  rows      3, IDs 0, 1, 2
  inputs    time            s   one per row, time
  results   store_position  m   one per row, the origin of store, written in aircraft
            pressure        Pa  at the nodes of skin
  other     store_x         1   one per row, the x axis of store, written in aircraft
            store_z         1   one per row, the z axis of store, written in aircraft
  meshes    skin            m   the same in every row, 3 points, 1 cell, its points in x, y, z of store
  frames    aircraft  x aft, y to starboard, z up, origin at the nose
            store     in aircraft, origin store_position, x along store_x, same y, z along store_z
[2. 0. 0.] in store is [ 6.996  2.    -1.316] in aircraft
```

///

/// tab | MATLAB

```matlab
skin = gamut.Mesh([0 0 0; 2 0 0; 1 0.2 0], {5, [1 4], [1 2 3]});
study = gamut.create('store.gamut', format="gamut/2", ...
    frames=struct('aircraft', 'x aft, y to starboard, z up, origin at the nose', ...
        'store', struct('parent', 'aircraft', 'origin', 'store_position', ...
            'axes', struct('x', 'store_x', 'y', 'same', 'z', 'store_z'))), ...
    inputs=struct('time', struct('units', 's', 'role', 'time')), ...
    meshes=struct('skin', struct('units', 'm', 'frame', 'store')), ...
    results=struct('store_position', struct('units', 'm', 'vector', ["x" "y" "z"], 'frame', 'aircraft'), ...
        'pressure', struct('units', 'Pa', 'at', 'node')));
for time = [0 0.1 0.2]
    pitch = 0.3 * time;                                      % radians, nose up
    study.addRun(struct('time', time, 'store_position', [5 2 -1 - 4.9 * time^2], ...
        'store_x', [cos(pitch) 0 -sin(pitch)], 'store_z', [sin(pitch) 0 cos(pitch)], ...
        'pressure', [101 99 98]), mesh=skin);
end
study.close();
```

```matlab
study = gamut.open('store.gamut');
disp(study)
mesh = study.mesh(row=3);
store = study.describe('store');
origin = study.values(store.origin, rows=3);
x = study.values(store.axes.x, rows=3);
z = study.values(store.axes.z, rows=3);
point = mesh.points(2, :).';
there = origin + [x cross(z, x) z] * point;
fprintf('%g %g %g in %s is %.3f %.3f %.3f in %s\n', point, mesh.frame, there, store.parent);
study.close();
```

```text
Study 'store.gamut' (gamut/2)
  rows      3, IDs 0, 1, 2
  inputs    time            s   one per row, time
  results   store_position  m   one per row, the origin of store, written in aircraft
            pressure        Pa  at the nodes of skin
  other     store_x         1   one per row, the x axis of store, written in aircraft
            store_z         1   one per row, the z axis of store, written in aircraft
  meshes    skin            m   the same in every row, 3 points, 1 cell, its points in x, y, z of store
  frames    aircraft  x aft, y to starboard, z up, origin at the nose
            store     in aircraft, origin store_position, x along store_x, same y, z along store_z
2 0 0 in store is 6.996 2.000 -1.316 in aircraft
```

///

/// tab | Julia

```julia
skin = GamutFile.Mesh([0.0 0.0 0.0; 2.0 0.0 0.0; 1.0 0.2 0.0], ([5], [1, 4], [1, 2, 3]))
GamutFile.create("store.gamut"; format="gamut/2",
                 frames=(aircraft="x aft, y to starboard, z up, origin at the nose",
                         store=(parent="aircraft", origin="store_position", axes=(x="store_x", y="same", z="store_z"))),
                 inputs=(time=(units="s", role="time"),),
                 meshes=(skin=(units="m", frame="store"),),
                 results=(store_position=(units="m", vector=("x", "y", "z"), frame="aircraft"),
                          pressure=(units="Pa", at="node"))) do study
    for time in (0.0, 0.1, 0.2)
        pitch = 0.3 * time                                           # radians, nose up
        GamutFile.add_run!(study, (; time, store_position=[5.0, 2.0, -1.0 - 4.9 * time^2],
                                   store_x=[cos(pitch), 0.0, -sin(pitch)], store_z=[sin(pitch), 0.0, cos(pitch)],
                                   pressure=[101.0, 99.0, 98.0]); mesh=skin)
    end
end
```

```julia
GamutFile.open("store.gamut") do study
    println(study)
    mesh, store = GamutFile.mesh(study; row=3), GamutFile.describe(study, "store")
    origin, x, z = (GamutFile.values(study, name; rows=3) for name in (store.origin, store.axes["x"], store.axes["z"]))
    point = mesh.points[2, :]
    there = origin + [x cross(z, x) z] * point
    @printf("%g %g %g in %s is %.3f %.3f %.3f in %s\n", point..., mesh.frame, there..., store.parent)
end
```

```text
Study 'store.gamut' (gamut/2)
  rows      3, IDs 0, 1, 2
  inputs    time            s   one per row, time
  results   store_position  m   one per row, the origin of store, written in aircraft
            pressure        Pa  at the nodes of skin
  other     store_x         1   one per row, the x axis of store, written in aircraft
            store_z         1   one per row, the z axis of store, written in aircraft
  meshes    skin            m   the same in every row, 3 points, 1 cell, its points in x, y, z of store
  frames    aircraft  x aft, y to starboard, z up, origin at the nose
            store     in aircraft, origin store_position, x along store_x, same y, z along store_z
2 0 0 in store is 6.996 2.000 -1.316 in aircraft
```

///

/// tab | C++

```cpp
gamut::Mesh skin;
skin.points = {0.0, 0.0, 0.0, 2.0, 0.0, 0.0, 1.0, 0.2, 0.0};
skin.celltypes = {5};
skin.cell_offsets = {0, 3};
skin.cell_connectivity = {0, 1, 2};
auto falling = gamut::create_study("store.gamut", "gamut/2");
falling.frame("aircraft", "x aft, y to starboard, z up, origin at the nose");
falling.frame("store", {{"parent", "aircraft"}, {"origin", "store_position"},
                        {"axes", {{"x", "store_x"}, {"y", "same"}, {"z", "store_z"}}}});
falling.input("time", {{"units", "s"}, {"role", "time"}});
falling.mesh("skin", {{"units", "m"}, {"frame", "store"}});
falling.result("store_position", {{"units", "m"}, {"vector", {"x", "y", "z"}}, {"frame", "aircraft"}});
falling.result("pressure", {{"units", "Pa"}, {"at", "node"}});
for (const double time : {0.0, 0.1, 0.2}) {
  const double pitch = 0.3 * time;                                   // radians, nose up
  falling.add_run({{"time", time}, {"store_position", std::vector<double>{5.0, 2.0, -1.0 - 4.9 * time * time}},
                   {"store_x", std::vector<double>{std::cos(pitch), 0.0, -std::sin(pitch)}},
                   {"store_z", std::vector<double>{std::sin(pitch), 0.0, std::cos(pitch)}},
                   {"pressure", std::vector<double>{101.0, 99.0, 98.0}}}, skin);
}
falling.close();
```

```cpp
const auto study = gamut::open_study("store.gamut");
std::cout << study << "\n";
const auto mesh = study.mesh("skin", gamut::row(2));
const auto frame = study.describe("store");
const auto origin = study.values(frame.origin, gamut::row(2));
const auto x = study.values(frame.frame_axes.at("x"), gamut::row(2));
const auto z = study.values(frame.frame_axes.at("z"), gamut::row(2));
const std::vector<double> y{z[1] * x[2] - z[2] * x[1], z[2] * x[0] - z[0] * x[2], z[0] * x[1] - z[1] * x[0]};
const double* p = &mesh.points[3];                                   // the second point
std::vector<double> there(3);
for (size_t k = 0; k < 3; ++k) there[k] = origin[k] + p[0] * x[k] + p[1] * y[k] + p[2] * z[k];
std::printf("%g %g %g in %s is %.3f %.3f %.3f in %s\n", p[0], p[1], p[2], mesh.frame.c_str(),
            there[0], there[1], there[2], frame.parent.c_str());
```

```text
Study 'store.gamut' (gamut/2)
  rows      3, IDs 0, 1, 2
  inputs    time            s   one per row, time
  results   store_position  m   one per row, the origin of store, written in aircraft
            pressure        Pa  at the nodes of skin
  other     store_x         1   one per row, the x axis of store, written in aircraft
            store_z         1   one per row, the z axis of store, written in aircraft
  meshes    skin            m   the same in every row, 3 points, 1 cell, its points in x, y, z of store
  frames    aircraft  x aft, y to starboard, z up, origin at the nose
            store     in aircraft, origin store_position, x along store_x, same y, z along store_z
2 0 0 in store is 6.996 2.000 -1.316 in aircraft
```

///

/// tab | Rust

```rust
let skin = Mesh {
    points: vec![0.0, 0.0, 0.0, 2.0, 0.0, 0.0, 1.0, 0.2, 0.0],
    celltypes: vec![5],
    cell_offsets: vec![0, 3],
    cell_connectivity: vec![0, 1, 2],
    ..Default::default()
};
let mut falling = study::create("store.gamut")?;
falling.frame("aircraft", "x aft, y to starboard, z up, origin at the nose")?;
falling.frame("store", &[("parent", "aircraft".into()), ("origin", "store_position".into()),
                         ("axes", [("x", "store_x"), ("y", "same"), ("z", "store_z")].into())])?;
falling.input("time", &[("units", "s".into()), ("role", "time".into())])?;
falling.mesh("skin", &[("units", "m".into()), ("frame", "store".into())])?;
falling.result("store_position", &[("units", "m".into()), ("vector", ["x", "y", "z"].into()), ("frame", "aircraft".into())])?;
falling.result("pressure", &[("units", "Pa".into()), ("at", "node".into())])?;
for time in [0.0, 0.1, 0.2] {
    let (sine, cosine) = f64::sin_cos(0.3 * time); // the pitch in radians, nose up
    falling.add_run(&[("time", time.into()), ("store_position", vec![5.0, 2.0, -1.0 - 4.9 * time * time].into()),
                      ("store_x", vec![cosine, 0.0, -sine].into()), ("store_z", vec![sine, 0.0, cosine].into()),
                      ("pressure", vec![101.0, 99.0, 98.0].into())], &[("skin", &skin)])?;
}
falling.close()?;
```

```rust
let study = study::open("store.gamut")?;
println!("{study}");
let (mesh, axes) = (study.mesh("skin", row(2))?, study.describe("store")?.frame_axes);
let of_run = |name: &str| study.values::<f64>(name, row(2)).map(|a| a.values);
let (origin, x, z) = (of_run("store_position")?, of_run(&axes["x"])?, of_run(&axes["z"])?);
let y = [z[1] * x[2] - z[2] * x[1], z[2] * x[0] - z[0] * x[2], z[0] * x[1] - z[1] * x[0]];
let p = &mesh.points[3..6]; // the second point
let there: Vec<f64> = (0..3).map(|k| origin[k] + p[0] * x[k] + p[1] * y[k] + p[2] * z[k]).collect();
println!("{p:?} in {} is {there:.3?} in aircraft", mesh.frame);
```

```text
Study 'store.gamut' (gamut/2)
  rows      3, IDs 0, 1, 2
  inputs    time            s   one per row, time
  results   store_position  m   one per row, the origin of store, written in aircraft
            pressure        Pa  at the nodes of skin
  other     store_x         1   one per row, the x axis of store, written in aircraft
            store_z         1   one per row, the z axis of store, written in aircraft
  meshes    skin            m   the same in every row, 3 points, 1 cell, its points in x, y, z of store
  frames    aircraft  x aft, y to starboard, z up, origin at the nose
            store     in aircraft, origin store_position, x along store_x, same y, z along store_z
[2.0, 0.0, 0.0] in store is [6.996, 2.000, -1.316] in aircraft
```

///

The points come back as they were stored, in `store`. The last lines of the program
turn them into the frame of the aircraft: the origin, plus each coordinate times its axis.

## Other cases

- **A fixed frame** takes numbers: `"origin": ([6.0, 0.0, 0.5], "m")` for a hinge, and
  `"x": [1.0, 0.0, 0.0]` for an axis. Each is stored as a constant, such as
  `elevator_origin` for the frame `elevator`.
- **A fixed vector**, such as a moment center, is a constant with a list as its value:
  `{"value": [-0.5, 0.0, 0.0], "units": "m", "vector": ["x", "y", "z"], "frame": "model"}`.
- **A mesh with two coordinates** says which they are: `"frame": "body", "coordinates": ["x", "z"]`.
  `to_pyvista()` then puts them in those columns.
- **Around an axis**, the directions are `"r"` and `"theta"`. The frame says which axis with
  `"cylindrical_axis": "x"`. The columns of a vector are always in the order r, theta, x, y, z.
  A section along x can have coordinates `["r", "x"]`, in that order, or just
  `["r"]` for a line of radii. Neither gives the azimuth or guarantees symmetry.
  `to_pyvista()` shows the section at zero azimuth, so r lies along y in this example.
- **Yaw, pitch and roll** are turned into directions first. With x forward, y to starboard and z down
  in `body`, and north, east and down in its parent, the axes of `body` after yaw ψ, then pitch θ, then roll φ are:

  ```text
  x = [cos ψ cos θ,                         sin ψ cos θ,                         -sin θ]
  y = [cos ψ sin θ sin φ - sin ψ cos φ,     sin ψ sin θ sin φ + cos ψ cos φ,     cos θ sin φ]
  z = [cos ψ sin θ cos φ + sin ψ sin φ,     sin ψ sin θ cos φ - cos ψ sin φ,     cos θ cos φ]
  ```

  Two of the three are enough. With other axes or another order of the angles the formulas differ.
- **Values measured along left-handed axes** go into a right-handed frame with a minus sign for the axis
  that is turned around: `"vector": ["x", "-y", "z"]`. The numbers stay as they were measured.
- **A direction with a minus sign** shows in the name of the column in the file: `force_minus_z` for `"-z"`.
- **Moment coefficients** made with different lengths are three results with a `"component"` each,
  and each names its own `length`.
- **The uncertainty of a force** is a vector too, `{"units": "N", "vector": ["x", "y", "z"], "of": "force",
  "statistic": "std"}`. It is in the frame of the force. A standard deviation is not turned like a
  force, so leave it out when you write a force in another frame.
- **A column at a time**, `study.add_frame` adds a frame. `add_mesh` and `add_quantity` take the
  same words as above.

## What is checked

`add_run` refuses a run whose axes cannot be right:

- An axis has the length 1, within 0.1 percent. Directions rounded to three decimals pass.
- Two axes are perpendicular, within 0.002.
- Three axes are right-handed, as every frame is.

This finds an angle given in place of a direction, and with three axes one that points the
opposite way. With two, neither shows by itself which way it should point, and with one only its length is
checked. A mistake that all axes share, such as a wrong sign of the angle itself, is never found. Nor are these
checked:

- whether the words of a description are true;
- which point a moment is taken about. For a coefficient called `cm`,
  look for `moment_center` in `study.describe("cm").reference_values`.
  A frame origin or a reference area alone leaves that question open.
  Gamut cannot tell whether a component represents a moment, so a
  reminder to check the point never prevents a join.
- what a velocity is relative to. A frame says along which axes it is given. Say the rest
  in the description;
- whether a coefficient equals the force divided by its reference values.

Gamut returns every number in the frame in which it was given. The array of `values("force")` does not
say which frame that is. `describe("force").frame` does.

Files that are joined have to agree about frames, word for word. New runs and late results need the same
frames with the same descriptions, and the same reference values, as the study that they are added to. What one
of the two leaves out is a difference too, since only the person who wrote a file knows where its axes
point. A late value comes with everything of its run that it depends on: its axes and reference values, and for a field on
a mesh the place of that mesh. A late pressure comes with the coefficients that were divided by it.

A [model](exchange.md#ask-a-model-for-a-prediction) can have frames. A query that states other axes, or describes
a frame in other words, is refused. For a shared frame, Gamut reports what only one
file states. It also follows the parents of each shared frame to the root
and reports a root that neither file describes. Both checks
stop a request with `strict=True`. Where axes follow from the inputs, as
wind axes do from the angle of attack, let the model compute them.

If the query also supplies the wind axes, Gamut compares them with the
computed axes when you publish the prediction. It checks the requested
rows, even if the axis components have different column names. With
`strict=True`, a missing direction in a supplied column or a difference
beyond rounding stops publication. Check the row ID in the message.

For a frame origin or a moment center, even a small difference in
position counts. A height of 405 m in the model differs from 400 m in
the query by 5 m. Large eastings and northings on a map cannot make
that difference count as rounding. If an input or a frame the model
uses depends on that point, `strict=True` stops publication. If only
an independent measurement depends on it, Gamut reports the difference
and leaves the comparison to you.

Source: [Python](https://github.com/bijective-systems-org/gamut/blob/main/examples/13_frames.py),
[MATLAB](https://github.com/bijective-systems-org/gamut/blob/main/examples/matlab/frames.m),
[Julia](https://github.com/bijective-systems-org/gamut/blob/main/examples/julia/frames.jl),
[C++](https://github.com/bijective-systems-org/gamut/blob/main/examples/cpp/frames.cpp),
[Rust](https://github.com/bijective-systems-org/gamut/blob/main/examples/rust/frames.rs).
[Run the examples](README.md#run-the-examples) with
`examples/13_frames.py` in Python or `frames` in the other languages.

Next: [studies larger than memory](large-studies.md).
