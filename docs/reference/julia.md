# Julia

Julia reads and writes the same files with the same calls, in Julia's
spelling: functions in the `GamutFile` module taking the study first,
declarations as `Dict`s or named tuples, `do` blocks that close the file,
and positions counted from 1. The package is named `GamutFile`, after
Julia's convention for file-format packages; the format and the other
languages keep `gamut`. It needs the core library
([installing](../install.md)). An example written in Julia has a
Julia tab, quoted from a program in `examples/julia`; the
[examples](../guide/README.md) say which are. Run one from a working
folder with `julia --project=<checkout>/julia <checkout>/examples/julia/run_table.jl`.

## The same calls

| Python | Julia |
|---|---|
| `with gamut.create(path, writer=w, ...) as study:` | `GamutFile.create(path; writer=w, ...) do study` |
| `study.add_run(values, fields=...)` | `GamutFile.add_run!(study, values; fields=...)` |
| `study.get_field("p", rows=r, nodes=n)` | `GamutFile.get_field(study, "p"; rows=r, nodes=n)` |
| `study.select("mach > 0.7")` | `GamutFile.select(study, "mach > 0.7")`, positions from 1 |
| `study.get_array("wall", rows=r)` | `GamutFile.get_array(study, "wall"; rows=r)`: runs × length |
| `study.outside("alpha", rows=r)` | `GamutFile.outside(study, "alpha"; rows=r)` |
| `study.row_count`, `study.type` | `study.row_count`, `study.type` |
| `study.related("cl")` | `GamutFile.related(study, "cl")` |
| `study.model_numbers("fit")` | `GamutFile.model_numbers(study, "fit")` |
| `gamut.create_model(path, writer=w, ...)`, `model.add_model("fit", m, inputs=[...])` | `GamutFile.create_model(path; writer=w, ...) do model`, `GamutFile.add_model!(model, "fit", m, [...])`: [an example](#writing-a-model-file) |
| `gamut.append`, `extract`, `write_copy`, `validate` | `GamutFile.append!`, `extract`, [`write_copy`](../guide/09-combining-files.md#write-copy), `validate` |
| `gamut.set_marking_notice(show)` | `GamutFile.set_marking_notice(show)`: `true` logs with `@info` |

## Conventions

Declarations are `Dict`s whose values are named tuples, `(units="degree",
role="condition")`, or a units string alone for a result. `select` returns
positions counted from 1, and every read takes them as `rows`; arrays come
back with their axes in logical order, `cp[run, node]`. `add_runs!` and
`evaluate` take them so too, each run's values in one row. Values kept on a
grid, runs × nx × ny, are refused, because the order of a grid's values and
that of the points must agree. If nx varies fastest along your points, give
`reshape(p, size(p, 1), :)`. If ny does, give
`reshape(permutedims(p, (1, 3, 2)), size(p, 1), :)`. On a shared mesh
`add_run!` takes one run's nx × ny values as `vec` lists them, nx fastest. Cells are a tuple
`(types, offsets, connectivity)` in VTK's convention, as in every
language, so the node numbers inside `connectivity` count from 0, and the
stored codes of a label or mesh label count from 0 too: a zone's code is
its place in `categories` minus one. A `do` block finishes the file when
it ends, and removes it if the block throws and the file cannot be
finished. A refusal throws a `GamutError`, with the rule when one applies.

The table lists the most used calls. Among the others are `add_runs!`,
`set_mesh!`, `get_points`, `get_cells`, `table`, `names` and
`categories`. Julia's help describes them: type
`?GamutFile.add_runs!` at the prompt, for example.
`get_label_codes(study, name)` returns a label's stored codes, counted
from 0.

## Inputs outside a model's range

`GamutFile.evaluate` evaluates a [model file](../guide/07-models.md) and returns its
answer, a study open to read. An input outside the range the model was
fitted on is evaluated with a warning (W4), and the answer keeps the
model's bounds, so it can say which rows lie outside and how far.
[`models.jl`](https://github.com/bijective-systems-org/gamut/blob/main/examples/julia/models.jl) checks the fitted range at 5 and 12 degrees.
Its loader receives the coefficients written by Python. The example
defines the calculation and registers the type before requesting values.
Run [`07_models.py`](https://github.com/bijective-systems-org/gamut/blob/main/examples/07_models.py)
first to write `lift_model.gamut`, then in the same folder run
`julia --project=<checkout>/julia <checkout>/examples/julia/models.jl`.

```julia
struct Polynomial
    coefficients::Vector{Float64}
end

function GamutFile.call(p::Polynomial, inputs, wanted)
    x = Float64.(inputs["alpha"])
    y = foldl((acc, c) -> acc .* x .+ c, p.coefficients; init=zeros(length(x)))
    return Dict(w[1] => Dict("values" => y) for w in wanted)
end

GamutFile.register_model_type("example.polynomial", numbers -> Polynomial(numbers["coefficients"]))
```

```julia
answer = GamutFile.evaluate("lift_model.gamut", Dict("alpha" => [5.0, 12.0]))
outside = GamutFile.outside(answer, "alpha")
close(answer)
```

The example prints the two values of `outside`.

```text
degrees outside the fitted range: 0 2
```

`outside` gives a number per row in the parameter's units: 0 inside the
bounds or on one, negative below them, positive above.

## Writing a model file

`GamutFile.create_model` writes a [model file](../guide/07-models.md), and
`add_model!` puts a model in it. Two short methods tell Gamut what to
store for your type: `model_type` gives the name the file records, and
`save` the model's numbers, as a `Dict` of numbers, text, `Bool`s, arrays
and `Dict`s. This fits a quadratic with the `Polynomial` above, in the same
program:

```julia
GamutFile.model_type(::Polynomial) = "example.polynomial"
GamutFile.save(p::Polynomial) = Dict("coefficients" => p.coefficients)

alpha = [0.0, 2.0, 4.0, 6.0, 8.0, 10.0]
drag = 0.01 .+ 0.0005 .* alpha .^ 2
fitted = Polynomial([alpha .^ 2 alpha ones(6)] \ drag)     # least squares

GamutFile.create_model("julia_model.gamut"; writer="example fit",
                       parameters=Dict("alpha" => (units="degree", lower=0.0, upper=10.0)),
                       scalars=Dict("cd" => (units="1", model="fit", output="cd"))) do model
    GamutFile.add_model!(model, "fit", fitted, ["alpha"])
end

answer = GamutFile.evaluate("julia_model.gamut", Dict("alpha" => [5.0]))
println("the Julia model's drag at 5 degrees: ", @sprintf("%.4f", GamutFile.get_scalar(answer, "cd")[1]))
close(answer)
```

```text
the Julia model's drag at 5 degrees: 0.0225
```

Give each parameter the range the model was fitted on, `lower` and
`upper`, and each result the model and output that computes it. A file
writes a `Dict`'s keys in alphabetical order (`layer10` before `layer2`).
Look each number up by its name, and store an order that matters as a list
of the names. Python and
MATLAB evaluate the file too, with a class registered for the same type
name.

## gamut/2 exchange

`GamutFile.Exchange` reads and writes `gamut/2` studies, model contracts
and predictions, with the package and a core from the same release
([installing](../install.md)). The functions above keep
`gamut/1`.

| Python | Julia, in `GamutFile.Exchange` |
|---|---|
| `exchange.open_study(path)` | `open_study(path) do study` |
| `exchange.open_contract(path)` | `open_contract(path) do model` |
| `exchange.new_study()` | `new_study() do study` |
| `exchange.new_runs(inputs=..., results=...)`, `runs.add_run(values)`, `runs.create(path)` | `new_runs(; inputs, results)`, `add_run!(runs, values)`, `create(runs, path)` |
| `exchange.identify(path)` | `identify(path)` |
| `model.prepare_request(query, rows, result_id, result_revision)` | `prepare_request(model, query, rows, result_id, result_revision)` |
| `request.publish(rows, answers, path)` | `publish(request, rows, answers, path)` |
| `study.create_revision(batch, revision, path)` | `create_revision(study, batch, revision, path)` |
| `study.block(name, rows)`, `study.attribution()` | `block(study, name, rows)`, `attribution(study)` |
| `study.add_results(results, revision, path)` | `add_results(study, results, revision, path)` |
| `exchange.new_study(path)`, `study.add_quantity_in_parts(...)` | `new_study(path)`, `add_quantity_in_parts!(study, ...)` |
| `exchange.open_study(path, check="all")` | `open_study(path; check="all")` |
| `study.geometry(name, row=7)` | `geometry(study, name; row=7)` |
| `study.add_position_field_support(name, units, site_ids, vector, reference=points)` | `add_position_field_support!(study, name, units, site_ids, vector; reference=points)` |
| `study.create(path, for_reader="3.0")` | `create(study, path; for_reader="3.0")` |
| `exchange.repack(source, path)` | `repack(source, path)` |

Values keep their element type, `Float64`, `Float32` or `Int64`, with
their axes in logical order, `values[row, site, k]`. Row, site and cell
IDs are `Int64`. File, model and result IDs are text. A span selects
positions counted from 1, and selectors
and offsets keep the stored convention, counted from 0. A `do` block
releases what it opened. A refusal throws a `GamutError`, with the rule
when one applies.
[`receiver.jl`](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/examples/receiver.jl)
writes a study and a contract, computes a prediction and reads it back
([build and run](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/examples/README.md#run-each-receiver)).
The guide describes
[model contracts and predictions](../guide/exchange.md#exchange-a-model-or-a-prediction).

## Notes

- `GamutFile.set_note!(study, key, value)` writes a public note, but the
  Julia package does not read notes, and it neither writes nor reads
  private records. `gamut info` lists both, and Python reads them, with
  `study.notes` and `study.get_private(name)`.
- Read a quantity's units with `GamutFile.describe(study, name)["units"]`.
  Values arrive in those units. Convert them in your application if needed.
- Register a loader with `GamutFile.register_model_type(name, loader)`.
  Gamut calls it with the stored numbers when you ask for predictions.
  To inspect just the numbers, use `GamutFile.model_numbers(study, id)`.
- `related` gives one standard deviation, and one result for each quantile
  and derivative. If the file has two, it gives the last and a warning
  names both.
- `GamutFile.library_path()` names the core library in use, set by
  `GAMUT_LIBRARY`. The package calls a core only when its version is
  3.x, and says so otherwise. It warns once when the core is older than
  the package: point `GAMUT_LIBRARY` at the core from the same release.

Next: [C++ and C](c-and-cpp.md).
