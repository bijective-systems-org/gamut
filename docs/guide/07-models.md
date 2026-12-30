# 7. Models

This example uses the `gamut/1` model interface. For `gamut/2`, start
with [Comparing a model with measurements](compare.md) or
[predict a shape](exchange.md#ask-a-model-for-a-prediction).

A model fitted to a study, such as a response surface, a reduced-order
model or a Gaussian process, is saved as a file of the same format with no
runs in it. The file carries what the model needs to be used correctly:
the units of its inputs and results and the range of each input it was
fitted on, and, when its writer gives `trained_on`, the `file_id` of the
study it came from.

You can open, inspect, validate and copy a model file without the
software that made it. The file stores data. To predict, your program
chooses the code that interprets those numbers. Opening a file never
looks up or runs an evaluator ([files from outside](../security.md)).

Gamut checks the input table and tells your code which outputs to supply.
It checks the returned values and writes an ordinary study. Anyone can
read those predictions without installing your model software.

## The pattern

The example writes its own sweep with run status and fits a quadratic
to the runs that converged. [`Polynomial`](#a-model-type-of-your-own)
is the model type. A model file of `gamut/1` is declared with `create_model`,
in the [earlier form](../reference/earlier-calls.md): its inputs are
`parameters` and its results `scalars` or `fields`. The study before it and
the answers after it are read with the calls of the other pages.
Models of [`gamut/2`](exchange.md#ask-a-model-for-a-prediction) have calls of
their own.

/// tab | Python

```python
with gamut.open("training_sweep.gamut") as study:
    good = study.values("status") == "converged"
    alpha, cl = study.values("alpha", rows=good), study.values("cl", rows=good)
    sweep_id = study.describe().file_id

with gamut.create_model("lift_model.gamut", writer="example fit", trained_on=[sweep_id],
                        parameters={"alpha": {"units": "degree", "role": "condition", "lower": 0.0, "upper": 10.0}},
                        scalars={"cl": {"units": "1", "model": "fit", "output": "cl"}}) as model:
    model.add_model("fit", Polynomial(np.polyfit(alpha, cl, 2)), inputs=["alpha"])

with gamut.evaluate("lift_model.gamut", {"alpha": [2.2, 7.9]}, path="lift_answer.gamut") as answer:
    lift = answer.values("cl")
print("the model's lift at 2.2 and 7.9 degrees:", " ".join(f"{v:.2f}" for v in lift))
print("the answer is a valid study file:", "yes" if gamut.validate("lift_answer.gamut").ok else "no")
```

///

/// tab | MATLAB

```matlab
gamut.registerModelType('Polynomial');

study = gamut.open('training_sweep.gamut');
good = study.values('status') == "converged";
alpha = study.values('alpha', rows=good);
cl = study.values('cl', rows=good);
sweepId = study.describe().fileId;
study.close();

model = gamut.createModel('lift_model.gamut', 'writer', 'example fit', 'trainedOn', {sweepId}, ...
    'parameters', struct('alpha', struct('units', 'degree', 'role', 'condition', 'lower', 0, 'upper', 10)), ...
    'scalars', struct('cl', struct('units', '1', 'model', 'fit', 'output', 'cl')));
model.addModel('fit', Polynomial(polyfit(alpha, cl, 2)), {'alpha'});
model.close();

answer = gamut.evaluate('lift_model.gamut', struct('alpha', [2.2; 7.9]), 'path', 'lift_answer.gamut');
lift = answer.values('cl');
answer.close();
fprintf('the model''s lift at 2.2 and 7.9 degrees: %s\n', strjoin(compose('%.2f', lift), ' '));
found = gamut.validate('lift_answer.gamut');
valid = isempty(found) || ~any(startsWith({found.rule}, 'E'));
answers = {'no', 'yes'};
fprintf('the answer is a valid study file: %s\n', answers{valid + 1});
```

///

Each prints:

```text
the model's lift at 2.2 and 7.9 degrees: 0.24 0.87
the answer is a valid study file: yes
```

- `create_model` (`createModel` in MATLAB) declares the file as `create`
  does. Its parameters need
  `lower` and `upper`: the domain. An input outside it is evaluated, with
  a warning (W4), and the answer marks it
  ([below](#inputs-outside-the-fitted-range)); refusing it is the caller's
  choice.
- Each result names the model that computes it, `fit`, and that model's
  output, `cl`. `trained_on` records the `file_id` of each study the model
  was fitted on.
- `add_model` (`addModel`) stores the numbers the model's `save` returns,
  and the inputs it reads. `gamut info`, `print` and `names("inputs")` list them in that order,
  which matters where a tool takes them as one array. In a file with several models it is the order of the
  first, and `gamut info` and `print` show each model's own where they differ.
- `evaluate` takes the inputs, a value per row, and returns the answer, a
  data file open to read. Without `path` it is a temporary file, removed
  when closed; with one, it stays. It records the model file it came from
  in `evaluated_from`, and carries the model file's `portion_marking` when
  its author set one (free text with `create_model`; `extract` and
  `write_copy` keep it).
- `evaluate` holds the whole answer in memory, several times over. For a
  large answer, evaluate the inputs in parts, each with a `path`, and join
  the files with [`append`](09-combining-files.md).

Whoever receives the file sees what the model takes and gives, with none
of the model's software installed:

```console
$ gamut info lift_model.gamut
Model 'lift_model.gamut' (gamut/1)
  rows        none; evaluate computes the results for the inputs given
  inputs      alpha  degree  one per row, condition from 0 to 10
  results     cl     1       one per row
  model       fit: example.polynomial reading alpha
  trained on...
  file        ... kB
```

## Inputs outside the fitted range

The quadratic was fitted on angles from 0 to 10 degrees. Asked about 5
and 12 degrees, `evaluate` answers both and warns that 12 lies outside
that range (W4). A warning can be filtered and lost, so the answer keeps
the model's bounds on its parameters, and `outside` reads from them, row
by row, which inputs lie outside and how far:

/// tab | Python

```python
with gamut.evaluate("lift_model.gamut", {"alpha": [5.0, 12.0]}) as answer:
    lift, outside = answer.values("cl"), answer.outside("alpha")
print("the model's lift at 5 and 12 degrees:", " ".join(f"{v:.2f}" for v in lift))
print("degrees outside the fitted range:", " ".join(f"{v:g}" for v in outside))
```

///

/// tab | MATLAB

```matlab
answer = gamut.evaluate('lift_model.gamut', struct('alpha', [5; 12]));
lift = answer.values('cl');
outside = answer.outside('alpha');
answer.close();
fprintf('the model''s lift at 5 and 12 degrees: %s\n', strjoin(compose('%.2f', lift), ' '));
fprintf('degrees outside the fitted range: %s\n', strjoin(compose('%g', outside), ' '));
```

///

Each prints:

```text
the model's lift at 5 and 12 degrees: 0.55 1.32
degrees outside the fitted range: 0 2
```

`outside(name)` gives a number per row, in the parameter's units: 0
inside the bounds or on one, the distance below the lower bound as a
negative number, above the upper as a positive one. For a model of
several inputs, ask it of each of `answer.names("inputs")`. It reads
any `gamut/1` study whose inputs have bounds, which `gamut validate` checks
the same way (W4), and refuses an input with none rather than call it
inside.

## A model type of your own

A model type is a class with a `type` name and three methods: `load`
builds the model from its stored numbers, `save` turns it back into
numbers, and `call` answers. Here is one type, `example.polynomial`, in
Python and in MATLAB; both store the same numbers, the coefficients.
Julia writes model files as well
([an example](../reference/julia.md#writing-a-model-file)).

/// tab | Python

```python
@gamut.register_model_type
class Polynomial:
    """Highest power first. A profile contributes its mean temperature."""
    type = "example.polynomial"

    def __init__(self, coefficients):
        self.coefficients = np.asarray(coefficients, dtype=float)

    @classmethod
    def load(cls, numbers):
        return cls(numbers["coefficients"])

    def save(self):
        return {"coefficients": self.coefficients}

    def call(self, inputs, wanted):
        (x,) = inputs.values()
        if x.ndim == 2:
            x = x.mean(axis=1)
        return {output: {"values": np.polyval(self.coefficients, x)} for output, *_ in wanted}
```

///

/// tab | MATLAB

```matlab
classdef Polynomial
    %POLYNOMIAL A polynomial in one input, highest power first, as polyfit
    %   gives it: the MATLAB class of the model type example.polynomial,
    %   whose Python class is in examples/07_models.py.

    properties (Constant)
        Type = 'example.polynomial'
    end

    properties
        Coefficients
    end

    methods
        function m = Polynomial(coefficients)
            m.Coefficients = coefficients;
        end

        function numbers = save(m)
            numbers = struct('coefficients', m.Coefficients(:));
        end

        function out = call(m, inputs, wanted)
            names = fieldnames(inputs);
            x = mean(inputs.(names{1}), 2);
            out = struct();
            for k = 1:numel(wanted)
                out.(wanted{k}{1}).values = polyval(m.Coefficients, x);
            end
        end
    end

    methods (Static)
        function m = load(numbers)
            m = Polynomial(numbers.coefficients);
        end
    end
end
```

///

Python registers the class with `@gamut.register_model_type`, and MATLAB
by name, `gamut.registerModelType('Polynomial')`, before the first
`evaluate`. A file written in one language is evaluated in the other
with no trace of the first: [`evaluate_model.m`](https://github.com/bijective-systems-org/gamut/blob/main/examples/matlab/evaluate_model.m)
evaluates the file the Python program writes, and prints the same line.

A model file stores a vector without an orientation. MATLAB's `load`
gets every vector as a column, also one that `save` gave as a row, such
as `mu = mean(X)`. Give it its shape again in `load`
(`mu = numbers.mu(:).'`): `(X - mu)./sd` with columns gives other
numbers. `addModel` warns of a row vector; save `mu(:)` to say that
`load` handles it.

`call` receives each input the model reads, an array with a value per row
(rows × length for an [array](#an-input-of-many-values)), and the list of
what is wanted. A label comes as its codes, int64, counted from 0 in the
order of its categories in the model file: with the categories `clean` and
`flap`, compare with 1, never with `"flap"`. Each item names an output and what is
wanted of it: its values, its spread, a quantile or a derivative. A model
file asks for a spread or a derivative by declaring it as a result, as a
data file does ([uncertainty](06-uncertainty-and-gradients.md)). An output
has one spread: two `std` results that name the same output both get the
numbers returned for it, so give each spread an output of its own.

| Wanted | Python returns | MATLAB returns |
|---|---|---|
| `(output, "values")` | `out[output]["values"]` | `out.(output).values` |
| `(output, "std")` | `out[output]["std"]` | `out.(output).std` |
| `(output, "quantile", q)` | `out[output]["quantiles"][q]` | `out.(output).quantiles(q)`, a `containers.Map` keyed by q |
| `(output, "derivative", name)` | `out[output]["derivatives"][name]` | `out.(output).derivatives.(name)` |

In MATLAB each item is a cell array, `{output, 'values'}`. Return a
column for a scalar, one value per row. For zero rows, use `zeros(0,1)`.
The empty matrix `[]` has zero columns and fails with E5. A field has
rows × nodes (or cells).

For a scalar's derivative with respect to `coordinates`, return one
array of shape **rows × nodes × axes**, even if the file asks for only
one component. Gamut writes each node field from its declared axis.
For example, a two-dimensional mesh needs x and y in that order on the
last axis, even when the y field is declared first.

Python, Julia and MATLAB pass the array dimensions to the core. A
reply of shape `(2, 3, 2)` for three rows, two nodes and two axes
fails with E5, even though it contains all twelve values. Trailing
dimensions of length one can be implicit. Swapping two dimensions of
equal length leaves the same shape, so test the order with distinct
values for each row, site and component.

The type's name is what the file records and what a reader looks up, so
name it after your project: `mylab.polynomial`.

## Using the same model in another language

[Run](README.md#run-the-examples) `examples/07_models.py` with Python first.
It writes `lift_model.gamut`. Run the Julia, Rust and C++ `models`
programs, or MATLAB's `evaluate_model`, in that same folder. Each reads the
same coefficients and supplies its own implementation of `example.polynomial`.

/// tab | Julia

```julia
answer = GamutFile.evaluate("lift_model.gamut", Dict("alpha" => [2.2, 7.9]))
lift = GamutFile.values(answer, "cl")
close(answer)
```

///

/// tab | Rust

```rust
let (answer, _) =
    gamut::evaluate("lift_model.gamut", &[("alpha", vec![2.2, 7.9].into())], "rust_answer.gamut", polynomial)?;
let lift = OpenStudy::of_file(&answer)?.values::<f64>("cl", ..)?.values;
println!("the model's lift at 2.2 and 7.9 degrees:{}",
         lift.iter().map(|v| format!(" {v:.2}")).collect::<String>());
```

///

/// tab | C++

```cpp
double c[3];
if (gamut_tree_array(tree, "coefficients", c, sizeof c, &err) != 0) throw gamut::Error(err);
auto lift = [&](double alpha) { return (c[0] * alpha + c[1]) * alpha + c[2]; };
std::printf("the model's lift at 2.2 and 7.9 degrees: %.2f %.2f\n", lift(2.2), lift(7.9));
```

///

The complete programs print the same lift values.

```text
the model's lift at 2.2 and 7.9 degrees: 0.24 0.87
```

The [C++ example](../reference/c-and-cpp.md#a-model-file) checks the
type and coefficient shape before evaluating the quadratic. The [Julia](../reference/julia.md)
and [Rust](../reference/rust.md) examples also write predictions through
the core and check how far an input falls outside the model's range.

## An input of many values

A wall temperature profile at four stations is one array, in kelvin.
Two profiles give an input table with two rows and four columns. The
example's polynomial uses the mean temperature of each profile. Gamut
passes all four values through and checks each against the bounds.

/// tab | Python

```python
with gamut.create_model("heating_model.gamut", writer="example fit",
                        arrays={"wall_t": {"units": "K", "length": 4, "role": "condition",
                                           "lower": 300.0, "upper": 620.0}},
                        scalars={"q": {"units": "kW m-2", "model": "fit", "output": "q"}}) as model:
    model.add_model("fit", Polynomial([-0.03, 52]), inputs=["wall_t"])

profiles = [[320.0, 350.0, 390.0, 430.0], [480.0, 530.0, 600.0, 640.0]]
with gamut.evaluate("heating_model.gamut", {"wall_t": profiles}) as answer:
    q, outside = answer.values("q"), answer.outside("wall_t")
print("heat flux for two walls:", " ".join(f"{v:g}" for v in q), "kW m-2")
print("kelvin outside the fitted range, second wall:", " ".join(f"{v:g}" for v in outside[1]))
```

///

/// tab | MATLAB

```matlab
model = gamut.createModel('heating_model.gamut', 'writer', 'example fit', ...
    'arrays', struct('wall_t', struct('units', 'K', 'length', 4, 'role', 'condition', ...
                                      'lower', 300, 'upper', 620)), ...
    'scalars', struct('q', struct('units', 'kW m-2', 'model', 'fit', 'output', 'q')));
model.addModel('fit', Polynomial([-0.03 52]), {'wall_t'});
model.close();

profiles = [320 350 390 430; 480 530 600 640];
answer = gamut.evaluate('heating_model.gamut', struct('wall_t', profiles));
q = answer.values('q');
outside = answer.outside('wall_t');
answer.close();
fprintf('heat flux for two walls: %s kW m-2\n', strjoin(compose('%g', q), ' '));
fprintf('kelvin outside the fitted range, second wall: %s\n', strjoin(compose('%g', outside(2, :)), ' '));
```

///

Each prints

```text
heat flux for two walls: 40.825 35.125 kW m-2
kelvin outside the fitted range, second wall: 0 0 0 20
```

The last station is 640 K, 20 K above the upper bound. A profile can be
inside every bound and still be unlike any profile used for fitting.

```console
$ gamut info heating_model.gamut
Model 'heating_model.gamut' (gamut/1)
  rows      none; evaluate computes the results for the inputs given
  inputs    wall_t  K       4 per row, condition from 300 to 620
  results   q       kW m-2  one per row
  model     fit: example.polynomial reading wall_t
  file      ... kB
```

## Existing nearest-run files

A `gamut/1` file with type `nearest` keeps its original meaning and
layout. You can read its tables with `model_numbers` and open earlier
predictions as ordinary studies. For new predictions, register your own
implementation of `nearest` using the [stored layout and distance
convention](../reference/specification.md#75-legacy-model-type-nearest).
The former `Nearest` classes and automatic evaluation have been removed.

## Notes

- A model kept as a `gamut/1` file, as on this page, has no [frames](13-frames.md). A
  [`gamut/2` model](exchange.md#ask-a-model-for-a-prediction) has them.
- `save` may return nested dictionaries of numbers, text, booleans,
  `None`, lists of numbers, of booleans or of text, and NumPy arrays of booleans,
  int32, int64 or float64 (in MATLAB, a struct of the same). Anything
  else is refused when the file is written, not when it is read.
- The keys of a dictionary (in MATLAB, the fields of a struct) come back
  in alphabetical order, capital letters first, so `layer10` comes before
  `layer2`. In `load`, look each number up by its name, or save the list
  of names in their order beside them.
- A file whose model type is not registered still opens, reads and
  copies; only evaluating it needs the type's software, and the refusal
  names the type.
- `study.model_numbers("fit")` gives a model's numbers back as its `load`
  receives them, registered or not, for software that rebuilds the model
  itself.
- A model may read the mesh's coordinates as an input, to predict on new
  geometries, or compute them, as a model of the geometry itself. Give
  `evaluate` its `coordinates` only for a model that reads `coordinates`:
  any other model still computes for the mesh it was fitted on.

Source: [Python](https://github.com/bijective-systems-org/gamut/blob/main/examples/07_models.py),
[MATLAB](https://github.com/bijective-systems-org/gamut/blob/main/examples/matlab/models.m),
[Julia](https://github.com/bijective-systems-org/gamut/blob/main/examples/julia/models.jl),
[C++](https://github.com/bijective-systems-org/gamut/blob/main/examples/cpp/models.cpp),
[Rust](https://github.com/bijective-systems-org/gamut/blob/main/examples/rust/models.rs).
[Run the examples](README.md#run-the-examples) with
`examples/07_models.py` in Python or `models` in the other languages.
The Julia, C++ and Rust programs need the
[Python model file](#using-the-same-model-in-another-language).
MATLAB's `models` writes its own, so run it in a separate empty folder.
Both MATLAB programs need
[`Polynomial.m`](https://github.com/bijective-systems-org/gamut/blob/main/examples/matlab/Polynomial.m)
on the path, which adding `examples/matlab` provides.

Next: [reading parts](08-reading-parts.md).
