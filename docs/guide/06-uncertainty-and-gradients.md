# 6. Uncertainty and gradients

A result often comes with more than its value: a spread from an ensemble or
from an unsteady run, an interval, a derivative from an adjoint solver.
Each of these is a result of its own that names the result it describes,
so a reader finds it without relying on naming conventions.

The example stores, for each angle of attack, a lift coefficient with its
standard deviation, its 5% and 95% quantiles, and its derivative with
respect to angle of attack.

## Writing

/// tab | Python

```python
with gamut.create("uncertain.gamut", source="example ensemble",
                  inputs={"alpha": {"units": "degree", "role": "condition"}},
                  results={"cl": "1",
                           "cl_std": {"units": "1", "of": "cl", "statistic": "std"},
                           "cl_p05": {"units": "1", "of": "cl", "statistic": "quantile", "q": 0.05},
                           "cl_p95": {"units": "1", "of": "cl", "statistic": "quantile", "q": 0.95},
                           "dcl_dalpha": {"units": "degree-1", "of": "cl", "with_respect_to": "alpha"}}) as study:
    for alpha in np.linspace(0.0, 8.0, 9):
        cl, spread = 0.11 * alpha, 0.01 + 0.002 * alpha
        study.add_run({"alpha": alpha, "cl": cl, "cl_std": spread, "cl_p05": cl - 1.645 * spread,
                       "cl_p95": cl + 1.645 * spread, "dcl_dalpha": 0.11})
```

///

/// tab | MATLAB

```matlab
study = gamut.create('uncertain.gamut', source="example ensemble", ...
    inputs=struct('alpha', struct('units', 'degree', 'role', 'condition')), ...
    results=struct('cl', '1', ...
        'cl_std', struct('units', '1', 'of', 'cl', 'statistic', 'std'), ...
        'cl_p05', struct('units', '1', 'of', 'cl', 'statistic', 'quantile', 'q', 0.05), ...
        'cl_p95', struct('units', '1', 'of', 'cl', 'statistic', 'quantile', 'q', 0.95), ...
        'dcl_dalpha', struct('units', 'degree-1', 'of', 'cl', 'withRespectTo', 'alpha')));
for alpha = linspace(0, 8, 9)
    cl = 0.11 * alpha;
    spread = 0.01 + 0.002 * alpha;
    study.addRun(struct('alpha', alpha, 'cl', cl, 'cl_std', spread, ...
        'cl_p05', cl - 1.645 * spread, 'cl_p95', cl + 1.645 * spread, 'dcl_dalpha', 0.11));
end
study.close();
```

///

/// tab | Julia

```julia
GamutFile.create("uncertain.gamut"; source="example ensemble",
                 inputs=(alpha=(units="degree", role="condition"),),
                 results=(cl="1",
                          cl_std=(units="1", of="cl", statistic="std"),
                          cl_p05=(units="1", of="cl", statistic="quantile", q=0.05),
                          cl_p95=(units="1", of="cl", statistic="quantile", q=0.95),
                          dcl_dalpha=(units="degree-1", of="cl", with_respect_to="alpha"))) do study
    for alpha in 0.0:8.0
        cl, spread = 0.11 * alpha, 0.01 + 0.002 * alpha
        GamutFile.add_run!(study, (; alpha, cl, cl_std=spread, cl_p05=cl - 1.645 * spread,
                                   cl_p95=cl + 1.645 * spread, dcl_dalpha=0.11))
    end
end
```

///

/// tab | C++

```cpp
auto ensemble = gamut::create_study("uncertain.gamut");
ensemble.set("source", "example ensemble");
ensemble.input("alpha", {{"units", "degree"}, {"role", "condition"}});
ensemble.result("cl", "1");
ensemble.result("cl_std", {{"units", "1"}, {"of", "cl"}, {"statistic", "std"}});
ensemble.result("cl_p05", {{"units", "1"}, {"of", "cl"}, {"statistic", "quantile"}, {"q", 0.05}});
ensemble.result("cl_p95", {{"units", "1"}, {"of", "cl"}, {"statistic", "quantile"}, {"q", 0.95}});
ensemble.result("dcl_dalpha", {{"units", "degree-1"}, {"of", "cl"}, {"with_respect_to", "alpha"}});
for (int alpha = 0; alpha <= 8; ++alpha) {
  const double cl = 0.11 * alpha, spread = 0.01 + 0.002 * alpha;
  ensemble.add_run({{"alpha", alpha}, {"cl", cl}, {"cl_std", spread}, {"cl_p05", cl - 1.645 * spread},
                    {"cl_p95", cl + 1.645 * spread}, {"dcl_dalpha", 0.11}});
}
ensemble.close();
```

///

/// tab | Rust

```rust
let mut ensemble = study::create("uncertain.gamut", "gamut/1")?;
ensemble.set("source", "example ensemble")?;
ensemble.input("alpha", &[("units", "degree".into()), ("role", "condition".into())])?;
ensemble.result("cl", "1")?;
ensemble.result("cl_std", &[("units", "1".into()), ("of", "cl".into()), ("statistic", "std".into())])?;
for (name, q) in [("cl_p05", 0.05), ("cl_p95", 0.95)] {
    ensemble.result(name, &[("units", "1".into()), ("of", "cl".into()), ("statistic", "quantile".into()),
                            ("q", q.into())])?;
}
ensemble.result("dcl_dalpha", &[("units", "degree-1".into()), ("of", "cl".into()),
                                ("with_respect_to", "alpha".into())])?;
for alpha in (0..=8).map(f64::from) {
    let (cl, spread) = (0.11 * alpha, 0.01 + 0.002 * alpha);
    ensemble.add_run(&[("alpha", alpha.into()), ("cl", cl.into()), ("cl_std", spread.into()),
                       ("cl_p05", (cl - 1.645 * spread).into()), ("cl_p95", (cl + 1.645 * spread).into()),
                       ("dcl_dalpha", 0.11.into())], &[])?;
}
ensemble.close()?;
```

///

- `of` names the result being described.
- `statistic` is `std` (a standard deviation, never negative) or
  `quantile` with `q` between 0 and 1. A symmetric interval is two
  quantiles. Its units are those of the result it describes.
- A derivative names what it is taken with respect to (`with_respect_to`;
  `withRespectTo` in MATLAB): an input, as
  here, or in `gamut/1` node position (`coordinates` with an `axis`), which is an
  adjoint shape sensitivity stored as a node field per axis.
- Anything else, such as an RMS, a time average or a maximum, is an
  ordinary result with a descriptive name.

## Reading

/// tab | Python

```python
with gamut.open("uncertain.gamut") as study:
    quantiles = {}
    for name in study.names("results"):
        relation = study.describe(name).relation
        if relation is None or relation.of != "cl":
            continue
        if relation.statistic == "std":
            print("the std of cl:", name)
        elif relation.statistic == "quantile":
            quantiles[relation.q] = name
        else:
            derivative = name
    print("its 0.05 and 0.95 quantiles:", quantiles[0.05], quantiles[0.95])
    print("its derivative with respect to alpha:", derivative)
    low, high = study.values(quantiles[0.05]), study.values(quantiles[0.95])
    print(f"90% band at 8 degrees: {low[-1]:.3f} to {high[-1]:.3f}")
```

///

/// tab | MATLAB

```matlab
study = gamut.open('uncertain.gamut');
for name = study.names('results')'
    relation = study.describe(name{1}).relation;
    if isempty(relation) || ~strcmp(relation.of, 'cl'), continue; end
    if strcmp(relation.statistic, 'std')
        fprintf('the std of cl: %s\n', name{1});
    elseif relation.q == 0.05
        p05 = name{1};
    elseif relation.q == 0.95
        p95 = name{1};
    else
        derivative = name{1};
    end
end
fprintf('its 0.05 and 0.95 quantiles: %s %s\n', p05, p95);
fprintf('its derivative with respect to alpha: %s\n', derivative);
low = study.values(p05);
high = study.values(p95);
fprintf('90%% band at 8 degrees: %.3f to %.3f\n', low(end), high(end));
study.close();
```

///

/// tab | Julia

```julia
GamutFile.open("uncertain.gamut") do study
    quantiles, derivative = Dict{Float64,String}(), ""
    for name in GamutFile.names(study, "results")
        relation = GamutFile.describe(study, name).relation
        (relation === nothing || relation.of != "cl") && continue
        if relation.statistic == "std"
            println("the std of cl: ", name)
        elseif relation.statistic == "quantile"
            quantiles[relation.q] = name
        else
            derivative = name
        end
    end
    println("its 0.05 and 0.95 quantiles: ", quantiles[0.05], " ", quantiles[0.95])
    println("its derivative with respect to alpha: ", derivative)
    low, high = GamutFile.values(study, quantiles[0.05]), GamutFile.values(study, quantiles[0.95])
    @printf("90%% band at 8 degrees: %.3f to %.3f\n", low[end], high[end])
end
```

///

/// tab | C++

```cpp
const auto study = gamut::open_study("uncertain.gamut");
std::map<double, std::string> quantiles;
std::string deviation, derivative;
for (const std::string& name : study.names("results")) {
  const auto relation = study.describe(name).relation;
  if (!relation || relation->of != "cl") continue;
  if (relation->statistic == "std") deviation = name;
  else if (relation->statistic == "quantile") quantiles[*relation->q] = name;
  else derivative = name;
}
const std::string p05 = quantiles.at(0.05), p95 = quantiles.at(0.95);
std::printf("the std of cl: %s\n", deviation.c_str());
std::printf("its 0.05 and 0.95 quantiles: %s %s\n", p05.c_str(), p95.c_str());
std::printf("its derivative with respect to alpha: %s\n", derivative.c_str());
const int64_t last = study.n_rows() - 1;
std::printf("90%% band at 8 degrees: %.3f to %.3f\n", study.values(p05, gamut::row(last))[0],
            study.values(p95, gamut::row(last))[0]);
```

///

/// tab | Rust

```rust
let study = study::open("uncertain.gamut")?;
let (mut p05, mut p95, mut derivative) = (String::new(), String::new(), String::new());
for name in study.names("results")? {
    let Some(relation) = study.describe(&name)?.relation.filter(|r| r.of == "cl") else { continue };
    match (relation.statistic.as_deref(), relation.q) {
        (Some("std"), _) => println!("the std of cl: {name}"),
        (Some("quantile"), Some(0.05)) => p05 = name,
        (Some("quantile"), Some(0.95)) => p95 = name,
        _ => derivative = name,
    }
}
println!("its 0.05 and 0.95 quantiles: {p05} {p95}");
println!("its derivative with respect to alpha: {derivative}");
let last = row(study.n_rows()? - 1);
let (low, high) = (study.values::<f64>(&p05, last.clone())?, study.values::<f64>(&p95, last)?);
println!("90% band at 8 degrees: {:.3} to {:.3}", low[0], high[0]);
```

///

Each prints:

```text
the std of cl: cl_std
its 0.05 and 0.95 quantiles: cl_p05 cl_p95
its derivative with respect to alpha: dcl_dalpha
90% band at 8 degrees: 0.837 to 0.923
```

`describe(name).relation` says what a result describes and how, in every
language, so a plotting script draws error bars and a training script
collects gradients without knowing the names the producer chose. It is
nothing for a result of its own, such as `cl`. For a `gamut/1` file,
`study.related("cl")` gives the names in one call.

## Notes

- Fields take the same declarations: a field can have a `std` field, and a
  scalar can have a derivative field with respect to node position.
- A [model file](07-models.md) serves the same relations: a model that
  predicts a spread declares a `std` result exactly as data does.
- A result can have two results of the same kind, such as the `std` of a
  model and that of repeated runs. Give each a `method`, a line on how it was
  obtained. `relation.method` tells them apart.
- A gradient over many inputs is one derivative per input.

Source: [Python](https://github.com/bijective-systems-org/gamut/blob/main/examples/06_uncertainty_gradients.py),
[MATLAB](https://github.com/bijective-systems-org/gamut/blob/main/examples/matlab/uncertain.m),
[Julia](https://github.com/bijective-systems-org/gamut/blob/main/examples/julia/uncertain.jl),
[C++](https://github.com/bijective-systems-org/gamut/blob/main/examples/cpp/uncertain.cpp),
[Rust](https://github.com/bijective-systems-org/gamut/blob/main/examples/rust/uncertain.rs).
[Run the examples](README.md#run-the-examples) with
`examples/06_uncertainty_gradients.py` in Python or `uncertain` in the other languages.

Next: [models](07-models.md).
