# 5. Time series

A transient run saves its state many times. Each saved step is a row, with
time as an input, and a group label says which run each row belongs to.
A viewer can use the group to animate one run. For a test on unseen
runs, the training application must keep all steps of each run together
when it divides the data. The label records which steps belong together.

The example is two runs at two speeds, each saved at 101 steps, with a
lift coefficient that oscillates as vortex shedding behind a cylinder
would make it.

## Writing

/// tab | Python

```python
with gamut.create("transient.gamut", source="example transient",
                  labels={"run": "group"},
                  inputs={"t": {"units": "s", "role": "time", "run_group": "run"},
                          "speed": {"units": "m s-1", "role": "condition"}},
                  results={"cl": "1"}) as study:
    for name, speed in (("slow", 20.0), ("fast", 35.0)):
        for t, cl in zip(steps, lift(speed)):
            study.add_run({"run": name, "t": t, "speed": speed, "cl": cl})
```

///

/// tab | MATLAB

```matlab
study = gamut.create('transient.gamut', source="example transient", ...
    labels=struct('run', 'group'), ...
    inputs=struct('t', struct('units', 's', 'role', 'time', 'runGroup', 'run'), ...
                  'speed', struct('units', 'm s-1', 'role', 'condition')), ...
    results=struct('cl', '1'));
runs = {'slow', 20; 'fast', 35};
for k = 1:size(runs, 1)
    [name, speed] = runs{k, :};
    frequency = 0.2 * speed / 10;                                   % shedding, Strouhal 0.2
    cl = 0.8 * sin(2 * pi * frequency * steps) .* (1 - exp(-steps));     % stands for the solver
    for i = 1:numel(steps)
        study.addRun(struct('run', name, 't', steps(i), 'speed', speed, 'cl', cl(i)));
    end
end
study.close();
```

///

/// tab | Julia

```julia
GamutFile.create("transient.gamut"; source="example transient",
                 labels=(run="group",),
                 inputs=(t=(units="s", role="time", run_group="run"),
                         speed=(units="m s-1", role="condition")),
                 results=(cl="1",)) do study
    for (run, speed) in ("slow" => 20.0, "fast" => 35.0)
        for (t, cl) in zip(steps, lift(speed))
            GamutFile.add_run!(study, (; run, t, speed, cl))
        end
    end
end
```

///

/// tab | C++

```cpp
auto transient = gamut::create_study("transient.gamut");
transient.set("source", "example transient");
transient.label("run", {{"role", "group"}});
transient.input("t", {{"units", "s"}, {"role", "time"}, {"run_group", "run"}});
transient.input("speed", {{"units", "m s-1"}, {"role", "condition"}});
transient.result("cl", "1");
for (const auto& [name, speed] : std::vector<std::pair<std::string, double>>{{"slow", 20.0}, {"fast", 35.0}}) {
  const double frequency = 0.2 * speed / 10.0;    // shedding, Strouhal 0.2
  for (int k = 0; k <= 100; ++k) {
    const double t = 0.1 * k;
    const double cl = 0.8 * std::sin(2 * pi * frequency * t) * (1 - std::exp(-t));
    transient.add_run({{"run", name}, {"t", t}, {"speed", speed}, {"cl", cl}});
  }
}
transient.close();
```

///

/// tab | Rust

```rust
let mut transient = study::create("transient.gamut", "gamut/1")?;
transient.set("source", "example transient")?;
transient.label("run", &[("role", "group".into())])?;
transient.input("t", &[("units", "s".into()), ("role", "time".into()), ("run_group", "run".into())])?;
transient.input("speed", &[("units", "m s-1".into()), ("role", "condition".into())])?;
transient.result("cl", "1")?;
for (name, speed) in [("slow", 20.0), ("fast", 35.0)] {
    let frequency = 0.2 * speed / 10.0; // shedding, Strouhal 0.2
    for t in (0..=100).map(|k| 0.1 * k as f64) {
        let cl = 0.8 * (2.0 * PI * frequency * t).sin() * (1.0 - (-t).exp());
        transient.add_run(&[("run", name.into()), ("t", t.into()), ("speed", speed.into()), ("cl", cl.into())], &[])?;
    }
}
transient.close()?;
```

///

- The input `t` has the role `time`, and its `run_group` names the
  label that groups its rows into runs.
- The label `run` is declared by its role alone: its list of names grows as
  new ones appear.

## Reading

/// tab | Python

```python
with gamut.open("transient.gamut") as study:
    run = study.values("run")
    print(f"{study.n_rows} rows, {len(set(run))} runs")
    fast = run == "fast"
    t, cl = study.values("t", rows=fast), study.values("cl", rows=fast)
    peak = np.abs(cl).argmax()
    print(f"fast run: {len(t)} steps, peak |cl| {abs(cl[peak]):.2f} at t = {t[peak]:.1f} s")
```

///

/// tab | MATLAB

```matlab
study = gamut.open('transient.gamut');
run = study.values('run');
fprintf('%d rows, %d runs\n', study.nRows, numel(unique(run)));
fast = run == "fast";
t = study.values('t', rows=fast);
cl = study.values('cl', rows=fast);
[peak, k] = max(abs(cl));
fprintf('fast run: %d steps, peak |cl| %.2f at t = %.1f s\n', numel(t), peak, t(k));
study.close();
```

///

/// tab | Julia

```julia
GamutFile.open("transient.gamut") do study
    run = GamutFile.values(study, "run")
    println(study.n_rows, " rows, ", length(unique(run)), " runs")
    fast = run .== "fast"
    t, cl = GamutFile.values(study, "t"; rows=fast), GamutFile.values(study, "cl"; rows=fast)
    peak = argmax(abs.(cl))
    @printf("fast run: %d steps, peak |cl| %.2f at t = %.1f s\n", length(t), abs(cl[peak]), t[peak])
end
```

///

/// tab | C++

```cpp
const auto study = gamut::open_study("transient.gamut");
const auto run = study.values<std::string>("run");
std::printf("%lld rows, %zu runs\n", (long long)study.n_rows(), study.describe("run").categories.size());
std::vector<int64_t> fast;
for (size_t row = 0; row < run.size(); ++row)
  if (run[row] == "fast") fast.push_back(int64_t(row));
const auto t = study.values("t", gamut::rows(fast)), cl = study.values("cl", gamut::rows(fast));
size_t peak = 0;
for (size_t k = 1; k < cl.size(); ++k)
  if (std::abs(cl[k]) > std::abs(cl[peak])) peak = k;
std::printf("fast run: %zu steps, peak |cl| %.2f at t = %.1f s\n", t.size(), std::abs(cl[peak]), t[peak]);
```

///

/// tab | Rust

```rust
let study = study::open("transient.gamut")?;
println!("{} rows, {} runs", study.n_rows()?, study.describe("run")?.categories.len());
let run = study.values::<String>("run", ..)?;
let fast: Vec<usize> = (0..run.len()).filter(|&row| run[row] == "fast").collect();
let (t, cl) = (study.values::<f64>("t", rows(&fast))?, study.values::<f64>("cl", rows(&fast))?);
let peak = (0..cl.len()).fold(0, |p, k| if cl[k].abs() > cl[p].abs() { k } else { p });
println!("fast run: {} steps, peak |cl| {:.2} at t = {:.1} s", t.len(), cl[peak].abs(), t[peak]);
```

///

Each prints:

```text
202 rows, 2 runs
fast run: 101 steps, peak |cl| 0.80 at t = 7.5 s
```

On the command line, `gamut info` counts the runs as well as the rows:

```console
$ gamut info transient.gamut
Study 'transient.gamut' (gamut/1)
  rows      202, IDs 0, 1, 2, 3, ...; saved steps of 2 runs
  inputs    speed  m s-1  one per row, condition; values 20 to 35
            t      s      one per row, time, its runs by run; values 0 to 10
  results   cl     1      one per row
  labels    run           one per row, group: 101 slow, 101 fast
  source    example transient
  file      ... kB
```

## A whole history at once

When the steps of a run are at hand as columns, `add_runs` of the
[earlier form](../reference/earlier-calls.md) adds them to a `gamut/1` file in
one call. The form above has no such call. The earlier form names the inputs
`parameters` and the results `scalars`.

```python
with gamut.create("histories.gamut", writer="example transient",
                  labels={"run": "group"},
                  parameters={"t": {"units": "s", "role": "time", "run_group": "run"},
                              "speed": {"units": "m s-1", "role": "condition"}},
                  scalars={"cl": "1"}) as study:
    for name, speed in (("slow", 20.0), ("fast", 35.0)):
        study.add_runs({"run": [name] * len(steps), "t": steps,
                        "speed": np.full(len(steps), speed), "cl": lift(speed)})

with gamut.open("histories.gamut") as study:
    print("added at once:", study.n_rows, "rows")
```

```text
added at once: 202 rows
```

`add_runs` also takes a pandas DataFrame. In `gamut/2`, tell `create` the
number of rows and add each column with `add_quantity`
([an example](03-geometry-families.md#adding-a-field-to-an-existing-family)).
The loop above is short enough for most histories: 10000 calls of `add_run`
with one input and one result took 0.2 s on an Apple silicon laptop.

## Notes

- Runs may differ in length and in their save times, and their rows need
  not be contiguous. Two rows of one run at the same time are reported.
- With a mesh, every step brings its fields like any other row. A history
  sampled at the same times in every run is rows too, not a separate case.
- A single transient run needs no group label.

Source: [Python](https://github.com/bijective-systems-org/gamut/blob/main/examples/05_time_series.py),
[MATLAB](https://github.com/bijective-systems-org/gamut/blob/main/examples/matlab/transient.m),
[Julia](https://github.com/bijective-systems-org/gamut/blob/main/examples/julia/transient.jl),
[C++](https://github.com/bijective-systems-org/gamut/blob/main/examples/cpp/transient.cpp),
[Rust](https://github.com/bijective-systems-org/gamut/blob/main/examples/rust/transient.rs).
[Run the examples](README.md#run-the-examples) with
`examples/05_time_series.py` in Python or `transient` in the other languages.

Next: [uncertainty and gradients](06-uncertainty-and-gradients.md).
