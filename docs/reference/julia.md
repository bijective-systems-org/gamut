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

These read and write studies of both formats. With `inputs` or `results`,
`GamutFile.create` writes `gamut/2` by default. Use `format="gamut/1"`
for an older reader.

| Python | Julia |
|---|---|
| `with gamut.create(path, inputs=..., results=..., meshes=...) as study:` | `GamutFile.create(path; inputs=..., results=..., meshes=...) do study` |
| `study.add_run(values, mesh=m)` | `GamutFile.add_run!(study, values; mesh=m)` |
| `study.add_run(values, reasons={"cp": "failed"})`, for `gamut/2` | `GamutFile.add_run!(study, values; reasons=(cp="failed",))` |
| `study.add_run(values, mesh="failed")`, for `gamut/2` | `GamutFile.add_run!(study, values; mesh="failed")` |
| `frames={"wind": {"parent": "body", "origin": "same", "axes": {"x": "drag_direction"}}}`, for `gamut/2` | `frames=(wind=(parent="body", origin="same", axes=(x="drag_direction",)),)` |
| `"origin": ([6.0, 0.0, 0.5], "m")`, `"reference_values": {"area": "sref"}` | `origin=([6.0, 0.0, 0.5], "m")`, `reference_values=(area="sref",)` |
| `with gamut.open(path, "a") as study:` | `GamutFile.open(path; mode="a") do study`, then the same `add_run!` |
| `study.add_mesh`, `add_quantity`, `add_label`, for a study written by column | `GamutFile.add_mesh!`, `add_quantity!`, `add_label!` |
| `study.add_frame("wind", parent="body", ...)`, for a study written by column | `GamutFile.add_frame!(study, "wind"; parent="body", ...)` |
| `gamut.Mesh(points, cells, point_data=...)` | `GamutFile.Mesh(points, cells; point_data=...)` |
| `with gamut.open(path) as study:` | `GamutFile.open(path) do study` |
| `gamut.open(path, check="all", memory=n)`, for `gamut/2` | `GamutFile.open(path; check="all", memory=n)` |
| `print(study)` | `println(study)` |
| `study.names("results")`, `study.describe("cl").units` | `GamutFile.names(study, "results")`, `GamutFile.describe(study, "cl").units` |
| `study.describe("wind").axes["x"]`, `study.describe("cl").reference_values["area"]` | `GamutFile.describe(study, "wind").axes["x"]`, `GamutFile.describe(study, "cl").reference_values["area"]` |
| `study.values("p", rows=r, nodes=n)` | `GamutFile.values(study, "p"; rows=r, nodes=n)` |
| `study.reasons("cl")` | `GamutFile.reasons(study, "cl")` |
| `study.mesh(row=0)` | `GamutFile.mesh(study; row=1)`: positions count from 1 |
| `mesh.frame`, `mesh.coordinates` | the same |
| `study.n_rows`, `study.row_ids`, `study.notes` | the same |
| `gamut.validate(path)` | `GamutFile.validate(path)`, the findings |

These are for `gamut/1`.

| Python | Julia |
|---|---|
| `study.select("mach > 0.7")` | `GamutFile.select(study, "mach > 0.7")`, positions from 1 |
| `study.outside("alpha", rows=r)` | `GamutFile.outside(study, "alpha"; rows=r)` |
| `study.related("cl")` | `GamutFile.related(study, "cl")` |
| `study.model_numbers("fit")` | `GamutFile.model_numbers(study, "fit")` |
| `gamut.create_model(path, writer=w, ...)`, `model.add_model("fit", m, inputs=[...])` | `GamutFile.create_model(path; writer=w, ...) do model`, `GamutFile.add_model!(model, "fit", m, [...])`: [an example](#writing-a-model-file) |
| `gamut.append`, `extract`, `write_copy` | `GamutFile.append!`, `extract`, [`write_copy`](../guide/09-combining-files.md#write-copy) |
| `gamut.set_marking_notice(show)` | `GamutFile.set_marking_notice(show)`: `true` logs with `@info` |

The [earlier calls](earlier-calls.md) of `gamut/1`, such as `get_field` and
`add_runs!`, have the names of the Python ones.

## Conventions

A declaration is its words, `(units="degree", role="condition")`, or for a result, a
mesh or a label its units or role alone. An input says its role, `"design"`, `"condition"` or
`"time"`. In `meshes`, `(units="m", varies="points", group="case")` stores one shape for each
category of the label `case`, and every run brings its mesh. Give declarations by name as a named tuple or a `Dict`. A
named tuple of one name ends in a comma, `results=(cl="1",)`. It keeps the order
of its names, while those of a `Dict` are stored alphabetically. Names and
categories can be symbols, and a name given twice, as `:cl` and `"cl"`, is
refused.

Rows, nodes and cells are positions from 1. `rows`, `nodes` and `cells` each take
one, a vector, a range, or true or false for each, so
`rows=GamutFile.values(study, "status") .== "converged"` chooses the converged
runs. IDs, `row_ids` and `row_id`, are the producer's numbers and are not
shifted. Arrays go in and come back with their axes in logical order,
`cp[run, node]`. Any array type is taken in the order it is indexed, a view or a
transpose too. The file has the same values in C order.

A number is stored as given or refused. `Float32` and `Float16` are stored as
float32 where all values are given so, and other numbers as float64. Whole
numbers are int64 where the declaration has `dtype=Int64`. `1//2` and `big"0.25"`
are exact and are stored. `1//3`, `big"0.1"` and `pi` are refused. If the nearest
value is meant, give `Float64(1//3)`. A `missing` value is refused too: give `NaN`,
and in `gamut/2` why in `reasons`, an array of words in the size of the values or one
word for all that are NaN. A NaN without a reason is stored as `"unspecified"`, and the
log says how many there are.

A `GamutFile.Mesh` counts from 1 as well: `cell_connectivity` indexes `points`
directly, and `cell_offsets` starts at 1. Two triangles are
`([5, 5], [1, 4, 7], [1, 2, 3, 2, 4, 3])`. The mesh of a run is read whole, with
every array on it. `mesh(study; row=1, data=false)` reads the points and cells
alone. A mesh from a study has the `units` of its points, and a study whose mesh
is declared in other units or in another [frame](../guide/13-frames.md) refuses it. `copy(mesh)` gives one to change. There is
no conversion to PyVista.

A `do` block finishes the file when it ends. Without a block, call `close`.
If the block throws, Gamut tries to save the runs it has. A study written by
column needs a successful `close`. To [resume an interrupted `gamut/2` study](../concepts/formats.md#a-long-sweep),
open it with `mode="a"` and check `study.row_ids` before adding runs.
A refusal throws a `GamutError`, with the rule when one applies.
A refused `add_run!` leaves the study as it was.

Tasks can share a study, and take turns. Closing it waits for the call that is
running, and later calls are refused.

The earlier calls differ in two places. `get_cells` and the cells of
`set_mesh!` count nodes from 0, as the file does, and so do the codes of
`get_label_codes` and `get_mesh_label`. `add_runs!` and `evaluate` take each
run's values in one row. Values kept on a
grid, runs × nx × ny, are refused, because the order of a grid's values and
that of the points must agree. If nx varies fastest along your points, give
`reshape(p, size(p, 1), :)`. If ny does, give
`reshape(permutedims(p, (1, 3, 2)), size(p, 1), :)`.

Julia's help describes every call: type `?GamutFile.create` at the prompt,
for example.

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
                       parameters=Dict("alpha" => (units="degree", role="condition", lower=0.0, upper=10.0)),
                       scalars=Dict("cd" => (units="1", model="fit", output="cd"))) do model
    GamutFile.add_model!(model, "fit", fitted, ["alpha"])
end

answer = GamutFile.evaluate("julia_model.gamut", Dict("alpha" => [5.0]))
println("the Julia model's drag at 5 degrees: ", @sprintf("%.4f", GamutFile.values(answer, "cd")[1]))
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

`GamutFile.Exchange` has what only `gamut/2` needs: model contracts,
predictions, revisions, late results and correspondences. Its rows are
IDs, not positions. It comes with the package and a core from the same release
([installing](../install.md)). To write and read a study, use the functions
above.

| Python | Julia, in `GamutFile.Exchange` |
|---|---|
| `exchange.open_study(path)` | `open_study(path) do study` |
| `exchange.open_contract(path)` | `open_contract(path) do model` |
| `exchange.new_study()` | `new_study() do study` |
| `exchange.identify(path)` | `identify(path)` |
| `model.prepare_request(query, rows, result_id, result_revision)` | `prepare_request(model, query, rows, result_id, result_revision)` |
| `request.publish(rows, answers, path)` | `publish(request, rows, answers, path)` |
| `study.create_revision(batch, revision, path, notes={"setup": "..."})` | `create_revision(study, batch, revision, path; notes=(setup="...",))` |
| `study.block(name, rows)`, `study.attribution()` | `block(study, name, rows)`, `attribution(study)` |
| `study.add_results(results, revision, path)` | `add_results(study, results, revision, path)` |
| `exchange.open_study(path, check="all")` | `open_study(path; check="all")` |
| `study.add_mesh(...)`, `study.add_quantity(...)` with the words of `create` | `GamutFile.add_mesh!(study, ...)`, `GamutFile.add_quantity!(study, ...)` |
| `study.add_frame(name, parent=..., axes=...)` | `GamutFile.add_frame!(study, name; parent=..., axes=...)`, or by names alone `add_frame!(study, name; parent=..., x_axis=...)` |
| `study.frame(name)`, `support_frame`, `frame_component`, `reference_values` | `frame(study, name)`, whose axes are `x_axis`, `y_axis` and `z_axis`; `support_frame`, `frame_component`, `reference_values` |
| `study.set_support_frame(...)`, `set_frame_component`, `set_reference_values` | `set_support_frame!(study, ...)`, `set_frame_component!`, `set_reference_values!` |
| `study.values(name, row_ids=ids)`, `reasons` and `mesh`, by row ID | `GamutFile.values(study, name; row_ids=ids)`, `reasons` and `mesh`, also `names` and `describe` |
| `study.create(path)` | `create(study, path)` |
| `exchange.repack(source, path, for_reader="3.0")` | `repack(source, path; for_reader="3.0")` |

For `gamut/2`, pass a `Vector{String}` as `remarks` to `GamutFile.append!`,
`create_revision` or `add_results` to collect that join's comparisons and
choices. [`strict=true`](../guide/09-combining-files.md#check-the-join)
refuses unresolved comparisons before writing.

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
[model contracts and predictions](../guide/exchange.md#ask-a-model-for-a-prediction).

## Notes

- `GamutFile.set_note!(study, key, value)` writes a public note and
  `study.notes` reads them. The package neither writes nor reads the private
  records of `gamut/1`. `gamut info` lists them, and Python reads them with
  `study.get_private(name)`.
- Read a quantity's units with `GamutFile.describe(study, name).units`.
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
