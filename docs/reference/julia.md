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
| `gamut.append`, `extract`, `write_copy`, `validate` | `GamutFile.append!`, `extract`, [`write_copy`](../guide/09-combining-files.md#write-copy), `validate` |
| `gamut.set_marking_notice(show)` | `GamutFile.set_marking_notice(show)`: `true` logs with `@info` |

## Conventions

Declarations are `Dict`s whose values are named tuples, `(units="degree",
role="condition")`, or a units string alone for a result. `select` returns
positions counted from 1, and every read takes them as `rows`; arrays come
back with their axes in logical order, `cp[run, node]`. Cells are a tuple
`(types, offsets, connectivity)` in VTK's convention, as in every
language, so the node numbers inside `connectivity` count from 0, and the
stored codes of a label or mesh label count from 0 too: a zone's code is
its place in `categories` minus one. A `do` block finishes the file when
it ends, and removes it if the block throws and the file cannot be
finished. A refusal throws a `GamutError`, with the rule when one applies.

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

## gamut/2 exchange

`GamutFile.Exchange` reads and writes `gamut/2` studies, model contracts
and predictions, with the package and a core from the same 3.0.0
release ([installing](../install.md)). The functions above keep
`gamut/1`.

| Python | Julia, in `GamutFile.Exchange` |
|---|---|
| `exchange.open_study(path)` | `open_study(path) do study` |
| `exchange.open_contract(path)` | `open_contract(path) do model` |
| `exchange.new_study()` | `new_study() do study` |
| `exchange.identify(path)` | `identify(path)` |
| `model.prepare_request(query, rows, result_id, result_revision)` | `prepare_request(model, query, rows, result_id, result_revision)` |
| `request.publish(rows, answers, path)` | `publish(request, rows, answers, path)` |
| `study.create_revision(batch, revision, path)` | `create_revision(study, batch, revision, path)` |
| `study.block(name, rows)`, `study.attribution()` | `block(study, name, rows)`, `attribution(study)` |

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

- Read a quantity's units with `GamutFile.describe(study, name)["units"]`.
  Values arrive in those units. Convert them in your application if needed.
- Register a loader with `GamutFile.register_model_type(name, loader)`.
  Gamut calls it with the stored numbers when you ask for predictions.
  To inspect just the numbers, use `GamutFile.model_numbers(study, id)`.
- `GamutFile.library_path()` names the core library in use, set by
  `GAMUT_LIBRARY`. The package calls a core only when its version is
  3.x, and says so otherwise.

Next: [C++ and C](c-and-cpp.md).
