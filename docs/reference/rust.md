# Rust

Rust reads and writes the same files with the same calls, in Rust's
spelling: a `Study` that owns the open file and closes it when dropped,
methods that return a `Result` whose error names the rule when one
applies, slices for values, and positions counted from 0. The `bijective-gamut` crate, `gamut`
in code, is a thin layer over `bijective-gamut-sys`, the declarations of
`gamut.h`, and links the core
library ([installing](../install.md)). An example written in Rust has a
Rust tab, quoted from a program in `examples/rust`; the
[examples](../guide/README.md) say which are. Run one from `rust/` in a
checkout with `cargo run --example run_table`.

## The same calls

| Python | Rust |
|---|---|
| `gamut.create(path, writer=w, mesh="shared", per="fixed", ...)` | `gamut::create(path, w, "shared", "fixed")?`, then `declare_...` calls; `"", ""` for a table of runs |
| `study.add_run(values, fields=...)` | `study.add_run(&[("gamma", 0.5.into())], &[("cp", &cp)])?` |
| `study.add_runs(columns)` | `study.add_runs(&[("alpha", alpha.into()), ...], &[])?` |
| `gamut.open(path)`, `gamut.open(path, mode="a")` | `gamut::open(path)?`, `gamut::open_append(path)?` |
| `study.get_field("p", rows=r, nodes=n)` | `study.get_field("p", r, n)?`: `..` for every one, `2..5`, a `Vec` of positions, or one position |
| `study.get_parameter("alpha")` | `study.get_parameter::<f64>("alpha", ..)?`: `i64` for one declared int64 |
| `study.get_array("wall")` | `study.get_array::<f64>("wall", .., ..)?`: a `gamut::Array`, runs × length |
| `study.row_count`, `study.type` | `study.row_count()?`, `study.type_()?` |
| `study.related("cl")` | `study.related("cl")?`: a `gamut::Related` |
| `gamut.evaluate(path, inputs, path=out)` | `gamut::evaluate(path, &inputs, out, evaluator)?`: the answer and the W4 findings |
| `gamut.append`, `extract`, `write_copy`, `validate` | `gamut::append`, `extract`, [`write_copy`](../guide/09-combining-files.md#write-copy), `validate` |
| `gamut.set_marking_notice(show)` | `gamut::set_marking_notice(Some(Box::new(...)))`, `None` for stderr |

## Conventions

A run's values are pairs of a name and a `gamut::Value`, made with
`.into()` from an `f64`, an `i64`, a label's name or an array's `Vec`; many
runs' are pairs of a name and a `gamut::Column`, from a `Vec`, or for an
array from a `gamut::Array` of runs × length. A parameter is float64
unless declared otherwise: `declare_parameter_with` takes a
`gamut::Parameter` that says `.int64()`, `.bounds(lower, upper)` or, for
time, `.run_group(label)`; `declare_array_with` takes the same for an
array, but for the run group. A result that describes another is declared
with `declare_scalar_of` or `declare_field_of` and `gamut::std_of`,
`quantile_of` or `derivative_of`. Reads come back as a `Vec`, or as a
`gamut::Array` with its `shape` for a field, indexed `cp[[run, node]]`.
Cells are a `gamut::Cells` in VTK's convention, as in every language.

Points are a plain slice, nodes × axes, so the number of nodes is its
length divided by the axes you declared. With 2 axes, leave z out:
`x, y, z` triples would be stored as other points, and nothing reports it
unless a node field shows the wrong length.

Fields and scalars are stored as float64. To store one as float32, declare
it with `gamut_sys::gamut_declare_result(study.handle(), ...)` and
`GAMUT_FLOAT32`, in place of `declare_field` or `declare_scalar`. `add_run`
then takes `f64` values as before and stores float32, four bytes a value.
`gamut_sys` is a crate of its own, `bijective-gamut-sys`. Add it to your
`Cargo.toml` beside `bijective-gamut`, from the same tag:

```toml
bijective-gamut-sys = { git = "https://github.com/bijective-systems-org/gamut", tag = "v3.0.2" }
```

`close` finishes a file and says why when it cannot (a shared mesh never
set); the file stays open to fix and close again. A study dropped without
`close` is finished if it can be, and removed if it cannot.

## Inputs outside a model's range

Pass your evaluator as the fourth argument to `gamut::evaluate`. The
[example](https://github.com/bijective-systems-org/gamut/blob/main/examples/rust/models.rs)
reads the coefficients saved by [the Python example](../guide/07-models.md).
From `rust/` in a checkout, run `python ../examples/07_models.py` to write
`lift_model.gamut`, then `cargo run --example models` with `GAMUT_LIB_DIR`
set to the folder holding the core ([installing](../install.md)).

```rust
fn polynomial(request: &gamut::ModelRequest<'_>) -> gamut::Result<gamut::Answer> {
    if request.model_type != "example.polynomial" || request.kind != "values" || request.output != "cl" {
        return Err(gamut::Error::new("", format!("unsupported request for {}", request.model_type)));
    }
    let c = request.model.model_array::<f64>(request.id, "coefficients")?;
    let alpha = request.input::<f64>("alpha")?;
    if c.shape != [3] || alpha.shape.len() != 1 {
        return Err(gamut::Error::new("", "expected three coefficients and one angle per row"));
    }
    let lift = alpha.values.iter().map(|x| (c.values[0] * x + c.values[1]) * x + c.values[2]);
    Ok(lift.collect::<Vec<f64>>().into())
}
```

The application receives one `ModelRequest` per requested output and
statistic. Inspect the type, output, kind and key before computing.
Read a numeric array with `model_array` using its stored element type.
Use `.into()` to turn a `Vec` or a `gamut::Array` into a `gamut::Answer`.
A vector supplies one value per row. An array has one to three axes,
rows first. Return rows × sites for a field, or rows × nodes × axes
for coordinates and derivatives with respect to them. The core accepts
trailing extents of 1 within the rank limit. Any other shape fails with
E5, even with the right number of values. Returning an error abandons
the study.

Here 12 degrees is outside the model's domain. The answer keeps the input
bounds and the caller gets a W4 warning.

```rust
let (answer, warnings) =
    gamut::evaluate("lift_model.gamut", &[("alpha", vec![5.0, 12.0].into())], "rust_outside.gamut", polynomial)?;
for warning in warnings {
    eprintln!("{warning}");
}
let outside = answer.outside("alpha", ..)?;
```

```text
degrees outside the fitted range: 0 2
```

`outside` gives a number per row in the parameter's units: 0 inside the
bounds or on one, negative below them, positive above.

## gamut/2 exchange

`gamut::exchange` reads and writes `gamut/2` studies, model contracts and
predictions, in the same crate
([installing](../install.md)). The calls above keep `gamut/1`.

| Python | Rust, in `gamut::exchange` |
|---|---|
| `exchange.open_study(path)` | `open(path)?` |
| `exchange.open_contract(path)` | `open_contract(path)?` |
| `exchange.new_study()` | `Study::new()?` |
| `exchange.identify(path)` | `identify(path)?` |
| `model.prepare_request(query, rows, result_id, result_revision)` | `model.prepare_request(&query, &rows, result_id, result_revision)?` |
| `request.publish(rows, answers, path)` | `request.publish(&rows, &answers, path)?` |
| `study.create_revision(batch, revision, path)` | `study.create_revision(&batch, revision, path)?`: the rows added and the notice |
| `study.block(name, rows)`, `study.attribution()` | `study.block::<f64>(name, &rows, &[])?`, `study.attribution()?` |
| `study.add_results(results, revision, path)` | `study.add_results(&results, revision, path, &Adding::default(), &Options::new())?` |
| `exchange.new_study(path)`, `study.add_quantity_in_parts(...)` | `Study::at(path, &Options::new())?`, `study.quantity(name, units).add_in_parts(parts)?` |
| `exchange.open_study(path, check="all")` | `open_with(path, &Options::new().check_all())?` |
| `study.geometry(name, row=7)` | `study.row_geometry(name, 7)?` |
| `study.add_position_field_support(name, units, site_ids, vector, reference=points)` | `study.add_position_field_support(name, &PositionFieldSupport { .. })?` |
| `study.create(path, for_reader="3.0")` | `study.create_with(path, &Options::new().for_reader("3.0"))?` |
| `exchange.repack(source, path)` | `repack(source, path, &[], &Options::new())?` |

Values keep their element type, `f64`, `f32` or `i64`, in C order with
their shape, and row, site and cell IDs are `i64`. File, model and result
IDs are text. A study, contract or
request releases its handle when dropped, and a request outlives the
contract and the query it was prepared from. A refused call returns a
`gamut::Error`, with the rule when one applies. Calls the module does not cover are
reached through `gamut_sys::exchange` with `handle`.
[`receiver.rs`](https://github.com/bijective-systems-org/gamut/blob/main/rust/gamut/examples/receiver.rs)
writes a study and a contract, computes a prediction and reads it back.
Run it from `rust/` with `cargo run --example receiver -- duct-out`, giving
a new folder ([build and run](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/examples/README.md#run-each-receiver)).
The guide describes
[model contracts and predictions](../guide/exchange.md#exchange-a-model-or-a-prediction).

## Notes

- Read a quantity's units with `study.describe(name)?["units"]`.
  Values arrive in those units. Convert them in your application if needed.
- Read stored numeric arrays with `study.model_array` and text with
  `study.model_strings`. In a legacy table, `study.model_strings("fit", "columns")?`
  gives the order of the columns in `x`. The model's `inputs` may list the
  same names in a different order.
- Look a model's numbers up by key. A file keeps no order of its keys, so a
  Python model's `layer10` comes before `layer2`.
- `related` gives one standard deviation, and one result for each
  derivative. If the file has two, it gives the last by name. To find them
  all, look for the result's name under `"of"` in `describe` of each result.
- For `gamut/1`, the crate writes data files. Use the C interface to
  create `gamut/1` model files or access other kinds of model data.
- `study.handle()` gives the open file to the calls of `gamut.h` the
  crate does not cover, notes and private records among them, through `bijective-gamut-sys` (`gamut_sys`).
- The crates carry the version of the core they are made for, and are
  added from the same release tag.
