# 8. Reading parts

The example chooses `gamut/1` to show its selection expressions.
Filtering rows with arrays of values works with both formats.

A study file can be much larger than memory. Reads name what they want:
runs by their values, and nodes or cells by position or by zone.

The example writes pressure around the cylinder of
[one mesh](02-one-mesh.md) at three free stream speeds and three
circulations, then reads the wall pressure of some of the runs and prints
it in kilopascals. Pressure is relative to the free stream, so a negative
value is below the free stream pressure.

## Reading

/// tab | Python

```python
with gamut.open("parts.gamut") as study:
    speed, gamma = study.values("speed"), study.values("gamma")
    rows = (speed >= 20) & (gamma > 1) & (study.values("status") == "converged")
    print("chosen:", rows.sum(), "runs")
    on_wall = study.values("surface") == "wall"
    p_wall = study.values("p", rows=rows, nodes=on_wall) / 1000         # stored in Pa, shown in kPa
    print(f"wall pressure: {p_wall.shape[0]} runs x {p_wall.shape[1]} nodes, lowest {p_wall.min():.3f} kPa")
    print("speeds in km/h:", " ".join(f"{v:.1f}" for v in speed[rows] * 3.6))      # stored in m s-1
```

///

/// tab | MATLAB

```matlab
study = gamut.open('parts.gamut');
speed = study.values('speed');
gamma = study.values('gamma');
rows = speed >= 20 & gamma > 1 & study.values('status') == "converged";
fprintf('chosen: %d runs\n', nnz(rows));
onWall = study.values('surface') == "wall";
pWall = study.values('p', rows=rows, nodes=onWall) / 1000;      % stored in Pa, shown in kPa
fprintf('wall pressure: %d runs x %d nodes, lowest %.3f kPa\n', size(pWall, 1), size(pWall, 2), min(pWall(:)));
fprintf('speeds in km/h:%s\n', sprintf(' %.1f', speed(rows) * 3.6));     % stored in m s-1
study.close();
```

///

/// tab | Julia

```julia
GamutFile.open("parts.gamut") do study
    speed, gamma = GamutFile.values(study, "speed"), GamutFile.values(study, "gamma")
    rows = (speed .>= 20) .& (gamma .> 1) .& (GamutFile.values(study, "status") .== "converged")
    println("chosen: ", sum(rows), " runs")
    on_wall = GamutFile.values(study, "surface") .== "wall"
    p_wall = GamutFile.values(study, "p"; rows, nodes=on_wall) ./ 1000          # stored in Pa, shown in kPa
    @printf("wall pressure: %d runs x %d nodes, lowest %.3f kPa\n", size(p_wall)..., minimum(p_wall))
    println("speeds in km/h: ", join((@sprintf("%.1f", v) for v in speed[rows] .* 3.6), " "))   # stored in m s-1
end
```

///

/// tab | C++

```cpp
const auto study = gamut::open_study("parts.gamut");
const auto speed = study.values("speed"), gamma = study.values("gamma");
const auto status = study.values<std::string>("status");
std::vector<int64_t> rows, on_wall;
for (size_t k = 0; k < speed.size(); ++k)
  if (speed[k] >= 20 && gamma[k] > 1 && status[k] == "converged") rows.push_back(int64_t(k));
std::printf("chosen: %zu runs\n", rows.size());
const auto zone = study.values<std::string>("surface");
for (size_t k = 0; k < zone.size(); ++k)
  if (zone[k] == "wall") on_wall.push_back(int64_t(k));
const auto p_wall = study.values("p", gamut::rows(rows).nodes(on_wall));  // stored in Pa, shown in kPa
std::printf("wall pressure: %lld runs x %lld nodes, lowest %.3f kPa\n", (long long)p_wall.shape[0],
            (long long)p_wall.shape[1], *std::min_element(p_wall.begin(), p_wall.end()) / 1000);
std::printf("speeds in km/h:");
for (const int64_t row : rows) std::printf(" %.1f", speed[size_t(row)] * 3.6);  // stored in m s-1
std::printf("\n");
```

///

/// tab | Rust

```rust
let study = study::open("parts.gamut")?;
let (speed, gamma) = (study.values::<f64>("speed", ..)?, study.values::<f64>("gamma", ..)?);
let status = study.values::<String>("status", ..)?;
let chosen: Vec<usize> =
    (0..speed.len()).filter(|&k| speed[k] >= 20.0 && gamma[k] > 1.0 && status[k] == "converged").collect();
println!("chosen: {} runs", chosen.len());
let zone = study.values::<String>("surface", ..)?;
let on_wall: Vec<usize> = (0..zone.len()).filter(|&k| zone[k] == "wall").collect();
let p_wall = study.values::<f64>("p", rows(&chosen).nodes(&on_wall))?; // stored in Pa, shown in kPa
let lowest = p_wall.values.iter().copied().fold(f64::INFINITY, f64::min) / 1000.0;
println!("wall pressure: {} runs x {} nodes, lowest {lowest:.3} kPa", p_wall.shape[0], p_wall.shape[1]);
// Stored in m s-1.
println!("speeds in km/h:{}", chosen.iter().map(|&k| format!(" {:.1}", speed[k] * 3.6)).collect::<String>());
```

///

Each prints:

```text
chosen: 4 runs
wall pressure: 4 runs x 48 nodes, lowest -3.003 kPa
speeds in km/h: 72.0 72.0 144.0 144.0
```

### Runs

`rows` takes positions, a slice, or true or false for each run. The example
reads the inputs it chooses by, which are small, and combines comparisons with
`&`, `|` and `~`, each comparison in parentheses. This works for both formats.
To choose by the producer's run numbers, give `row_ids`.

For a `gamut/1` file, `select` takes the condition as text and returns the
positions. Use it for a condition that a user types, and for a table of runs
too large to read whole:

```python
same = study.select("speed >= 20 and gamma > 1 and status == converged")
print("chosen by a condition:", same)
```

```text
chosen by a condition: [4 5 7 8]
```

It compares inputs, labels and results of one value per run with `==`, `!=`,
`<`, `<=`, `>`, `>=`, joined by `and`, `or`, `not` and parentheses. A
label compares by name, with quotes when the name has spaces:
`model == "k-omega SST"`. The [reference](../reference/selecting.md) has
the whole grammar.

### Nodes and cells

`nodes` and `cells` take the same choices, in any order. The word is where
the field lives: `cells` on a field at the nodes is refused. A zone comes
from a mesh label. `study.values("surface")` gives the name of the zone of
each node, and comparing it with `wall` gives the nodes of the wall.

### Units

Gamut returns each value in its stored units. This example wrote
`p` in pascals and `speed` in meters per second. The program divides
pressure by 1000 to display kilopascals and multiplies speed by 3.6 to
display kilometers per hour.

For a file from someone else, check the declaration first. In Python,
`study.describe("p").units` gives the pressure unit as written.
If it differs from what your calculation expects, convert it in your
application or stop before using the values.

Give `add_run` the numbers in the units you declared. Only a declaration
pairs a number with its unit, as in `constants={"area": (12.5, "m2")}`.

## Notes

- Opening a `gamut/1` file with four threads (`threads=4` in Python and Julia,
  `'threads', 4` in MATLAB, `gamut::open(path, "r", 4)` in C++,
  `study.set_threads(4)` in Rust)
  decompresses large field reads in four threads, with the same result as
  one.
- Studies can be opened and read from several threads at once. Their calls
  take turns, because HDF5 holds state for the whole process; threads at
  opening are what make one large read faster.
- Opening a file reads its structure and attributes only. Nothing else is
  read until it is asked for.

Source: [Python](https://github.com/bijective-systems-org/gamut/blob/main/examples/08_selecting_parts.py),
[MATLAB](https://github.com/bijective-systems-org/gamut/blob/main/examples/matlab/parts.m),
[Julia](https://github.com/bijective-systems-org/gamut/blob/main/examples/julia/parts.jl),
[C++](https://github.com/bijective-systems-org/gamut/blob/main/examples/cpp/parts.cpp),
[Rust](https://github.com/bijective-systems-org/gamut/blob/main/examples/rust/parts.rs).
[Run the examples](README.md#run-the-examples) with
`examples/08_selecting_parts.py` in Python or `parts` in the other languages.

Next: [combining files](09-combining-files.md).
