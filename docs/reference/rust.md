# Rust

Rust reads and writes the same files with the same calls, in Rust's
spelling: a `Study` that owns the open file and closes it when dropped,
methods that return a `Result` whose error names the rule when one
applies, slices for values, and positions counted from 0. The `bijective-gamut` crate, `gamut`
in code, is a thin layer over `bijective-gamut-sys`, the declarations of the C
headers, and links the core
library ([installing](../install.md)). An example written in Rust has a
Rust tab, quoted from a program in `examples/rust`; the
[examples](../guide/README.md) say which are. Run one from `rust/` in a
checkout with `cargo run --example run_table`.

## The same calls

The module `gamut::study` reads and writes studies of both formats.
`study::create(path)?` writes `gamut/2`. Use
`study::create_with_format(path, "gamut/1")?` for an older reader.

| Python | Rust, in `gamut::study` |
|---|---|
| `gamut.create(path, inputs=..., results=..., meshes=...)` | `study::create(path)?`, then `study.input(name, entries)?`, `result`, `mesh`, `label`, `mesh_label`, `axis`, and `study.start()?` to check them together |
| `constants={"area": (12.5, "m2")}` | `study.constant("area", 12.5, "m2")?` |
| `notes={"solver": "OpenFOAM"}` | `study.note("solver", "OpenFOAM")?` |
| `source="my sweep"`, `title="Polar"` | `study.set("source", "my sweep")?`, `study.set("title", "Polar")?` |
| `meshes={"mesh": {"units": "m", "varies": "points", "group": "wing"}}`, one shape for the runs of each wing | `study.label("wing", &[("role", "group".into())])?`, `study.mesh("mesh", &[("units", "m".into()), ("varies", "points".into()), ("group", "wing".into())])?` |
| `frames={"body": "x aft, z up"}` | `study.frame("body", "x aft, z up")?` |
| `frames={"wind": {"parent": "body", "origin": "same", "axes": {"x": "drag_direction", "z": "lift_direction"}}}` | `study.frame("wind", &[("parent", "body".into()), ("origin", "same".into()), ("axes", [("x", "drag_direction"), ("z", "lift_direction")].into())])?` |
| `"origin": ([6.0, 0.0, 0.5], "m")`, and `"axes": {"x": [1.0, 0.0, 0.0]}` | `("origin", ([6.0, 0.0, 0.5], "m").into())`, `("axes", [("x", [1.0, 0.0, 0.0])].into())` |
| `"axes": {"x": "same", "z": [0.0, 0.0, 1.0]}`, a name beside numbers | `("axes", [("x", Entry::from("same")), ("z", [0.0, 0.0, 1.0].into())].into())` |
| `"reference_values": {"area": "sref"}` | `("reference_values", [("area", "sref")].into())` |
| `constants={"center": {"value": [-0.5, 0.0, 0.0], "units": "m", "vector": ["x", "y", "z"], "frame": "body"}}` | `study.constant("center", [-0.5, 0.0, 0.0], &[("units", "m".into()), ("vector", ["x", "y", "z"].into()), ("frame", "body".into())])?` |
| `study.add_run(values, mesh=m)` | `study.add_run(&[("gamma", 0.5.into()), ("cp", cp.into())], &[("", &m)])?` |
| `study.add_run(values, row_id=7)` | `study.add_run_as(&values, &meshes, &RunIds { row_id: Some(7), ..Default::default() }, &[])?` |
| `study.add_run(values, mesh=m, reasons={"cp": "failed"})` | `study.add_run_as(&values, &[("", &m)], &RunIds::default(), &[("cp", "failed".into())])?` |
| `study.add_run(values, mesh="failed")`, `meshes={"wing": "failed"}` | `study.add_run(&values, &[("", &"failed".into())])?`, `&[("wing", &"failed".into())]` |
| `create(..., n_rows=n)`, then `add_mesh`, `add_quantity`, `add_label` | `study.n_rows(n)?` or `study.set_row_ids(&ids)?`, then `add_mesh`, `add_meshes`, `add_quantity`, `add_label`. `add_quantity_from` takes parts |
| `study.add_frame("wind", parent="body", ...)` | `study.add_frame("wind", &[("parent", "body".into()), ...])?` |
| `gamut.open(path, "a")`, then `add_run` | `add_to(path)?`, then `study.add_run` |
| `gamut.open(path)`, either format | `open(path)?` |
| `gamut.open(path, check="all")`, for `gamut/2` | `open_with(path, &Options::new().check_all())?` |
| `print(study)` | `println!("{study}")` |
| `study.names("results")`, `study.describe("cl").units` | `study.names("results")?`, `study.describe("cl")?.units`, an `Option` |
| `study.describe("wind").axes["z"]` | `study.describe("wind")?.frame_axes["z"]` |
| `study.describe("cl").reference_values["area"]` | `study.describe("cl")?.reference_values["area"]` |
| `study.describe().title`, `study.notes` | `study.describe("")?.title`, `study.notes()?` |
| `study.values("cl")` | `study.values::<f64>("cl", ..)?`: a `gamut::Array` with its `shape` |
| `study.values("p", rows=1, nodes=[0, 4])` | `study.values::<f64>("p", row(1).nodes(&[0, 4]))?` |
| `study.values("status")` | `study.values::<String>("status", ..)?` |
| `study.reasons("cl")` | `study.reasons("cl", ..)?`: a `Reason` for each value, whose `word()` is the text |
| `study.reasons("wing")`, one reason per row for a changing mesh | `study.reasons("wing", ..)?` |
| `study.reasons("position")`, one per coordinate for [positions stored as fields](../guide/03-geometry-families.md#when-a-design-has-no-mesh) in the vector `position` | `study.reasons("position", ..)?` |
| `study.mesh("wing", row=1)` | `study.mesh("wing", row(1))?`, or `""` for the one mesh of a study |
| `gamut.Mesh(points, cells)` | `Mesh { points, dimensions, celltypes, cell_offsets, cell_connectivity, ..Default::default() }` |
| `mesh.frame`, `mesh.coordinates` | the same; a vector on a mesh from a study has its own, `mesh.point_data["v"].frame` and `.directions` |

`entries` are the words of a Python declaration, as
`&[("units", "Pa".into()), ("at", "cell".into())]`, or the units alone where
nothing else is said, as `"Pa"`. An input says its role, `"design"`, `"condition"` or
`"time"`. `start` ends the declarations, so that a wrong one is refused before the
first simulation. Without it the first `add_run` does so. `values::<f64>` reads any
number that `f64` holds exactly. Another type is read as it is stored, `i64` or
`f32`. `study.data(name, at)` gives the values in their stored type. A run's
values are numbers, a `Vec`, a `gamut::Array`, or a text for a category or the
reason of a missing result. `study.remarks()` lists what a call remarked on, such
as arrays that were left out, which stderr shows too.

A missing value is NaN. In `gamut/2` a run gives the reason, such as
`"failed".into()`, in place of a whole result. For an array that misses some values,
`add_run_as` takes last one word for all that are NaN, or a `Reason` for each value,
`Reason::Present` where there is one. `add_quantity` takes the same after the values,
or `&[]`. A NaN without a reason is stored as `"unspecified"`, and a notice on stderr
says how many there are.

Numbers are stored as float64, or as float32 or int64 where the declaration says
`("dtype", "float32".into())` or `("dtype", "int64".into())`, and a result also as
float32 where its values are all given as `f32`. A constant has the type of the value
given. The points of a `Mesh` are `f64`. The same `dtype` on a `gamut/1` mesh
stores them as float32.

`close` finishes the file. Dropping the writer saves completed runs.
A study written by column needs an explicit `close`.
`study::add_to(path)?` opens either format and recovers completed runs from
a stopped `gamut/2` writer. Check `study.row_ids()?` before adding more.
When the path of a
`gamut/2` study was taken meanwhile, `study.move_to(path)?` names another before
`close`.

These are for `gamut/1`, at the root of the crate.

| Python | Rust |
|---|---|
| `gamut.open(path, "a")`, `study.add_run(values, fields=...)` | `gamut::open_append(path)?`, `study.add_run(&[("gamma", 0.5.into())], &[("cp", &cp)])?` |
| `study.select("mach > 0.7")` | `gamut::open(path)?.select("mach > 0.7")?` |
| `study.add_runs(columns)` | `study.add_runs(&[("alpha", alpha.into()), ...], &[])?` |
| `study.outside("alpha")` | `study.outside("alpha", ..)?` |
| `study.related("cl")` | `study.related("cl")?`: a `gamut::Related` |
| `gamut.evaluate(path, inputs, path=out)` | `gamut::evaluate(path, &inputs, out, evaluator)?`: the answer and the W4 findings |
| `gamut.append`, `extract`, `write_copy`, `validate` | `gamut::append`, `extract`, [`write_copy`](../guide/09-combining-files.md#write-copy), `validate` |
| `gamut.set_marking_notice(show)` | `gamut::set_marking_notice(Some(Box::new(...)))`, `None` for stderr |

## Conventions of the gamut/1 calls

`gamut::create(path, writer, mesh, per)` and `gamut::open` are the
[earlier calls](earlier-calls.md) of `gamut/1`. `gamut::study::OpenStudy::of_file`
gives an open `gamut/1` study the calls above.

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

These calls store fields and scalars as float64. For float32, four bytes a
value, declare one with `gamut_sys::gamut_declare_result(study.handle(), ...)` and
`GAMUT_FLOAT32`, in place of `declare_field` or `declare_scalar`. `add_run`
takes `f64` values either way.
`gamut_sys` is a crate of its own, `bijective-gamut-sys`. Add it to your
`Cargo.toml` beside `bijective-gamut`, from the same tag:

```toml
bijective-gamut-sys = { git = "https://github.com/bijective-systems-org/gamut", tag = "v3.1.0" }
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

`gamut::exchange` has what only `gamut/2` needs: model contracts,
predictions, revisions, late results and correspondences, in the same crate
([installing](../install.md)). Its rows are IDs, not positions. To write and
read a study, use `gamut::study`.

| Python | Rust, in `gamut::exchange` |
|---|---|
| `exchange.open_study(path)` | `open(path)?` |
| `exchange.open_contract(path)` | `open_contract(path)?` |
| `exchange.new_study()` | `Study::new()?` |
| `exchange.identify(path)` | `identify(path)?` |
| `model.prepare_request(query, rows, result_id, result_revision)` | `model.prepare_request(&query, &rows, result_id, result_revision)?` |
| `request.publish(rows, answers, path)` | `request.publish(&rows, &answers, path)?` |
| `study.create_revision(batch, revision, path)` | `study.create_revision(&batch, revision, path)?`: the rows added and the notice |
| `create_revision(..., notes={"solver": "v2"})`, also in `add_results` | `study.create_revision_with(&batch, revision, path, &Options::new().notes(&notes))?`, with `notes` a `BTreeMap<String, Note>` |
| `study.block(name, rows)`, `study.attribution()` | `study.block::<f64>(name, &rows, &[])?`, `study.attribution()?` |
| `study.add_results(results, revision, path)` | `study.add_results(&results, revision, path, &Adding::default(), &Options::new())?` |
| `exchange.open_study(path, check="all")` | `open_with(path, &Options::new().check_all())?` |
| `study.add_mesh(...)`, `study.add_quantity(...)` with the words of `create` | `gamut::study::NewStudy::of(&mut study)?`, then its `add_mesh` and `add_quantity` |
| `study.add_frame(name, parent=..., axes=...)`, `study.frame(name)` | `study.add_frame(name, &Frame { parent, x_axis, ..Default::default() })?`, `study.frame(name)?` |
| `study.set_support_frame`, `set_frame_component`, `set_reference_values`, and `support_frame`, `frame_component`, `reference_values` | the same, with a `SupportFrame`, a `FrameComponent` and a `BTreeMap<String, String>`; `None` takes the first two back |
| `study.values(name)`, `reasons` and `mesh`, by position | `gamut::study::OpenStudy::of(&study)?` |
| `study.create(path, compression=9)` | `study.create_with(path, &Options::new().compression(9))?` |
| `exchange.repack(source, path)` | `repack(source, path, &[], &Options::new())?` |
| `exchange.repack(source, path, for_reader="3.0")` | `repack(source, path, &[], &Options::new().for_reader("3.0"))?` |

To keep the remarks of a join, use `exchange::append_files_with_remarks`,
`study.create_revision_with_remarks` or `study.add_results_with_remarks`.
Each returns the usual result paired with a `Vec<String>`.
[`Options::new().strict()`](../guide/09-combining-files.md#check-the-join)
refuses unresolved comparisons before writing.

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
[model contracts and predictions](../guide/exchange.md#ask-a-model-for-a-prediction).

## Upgrading from Gamut 3.0

Gamut 3.1.0 includes `bijective-gamut` 4.0.0. The Rust API has its own
version because some programs need changes to compile. The C binding
`bijective-gamut-sys` and the core share version 3.1.0.

Use the same Gamut tag for both crates. If `Cargo.toml` also specifies
a version requirement, use `version = "4"` for `bijective-gamut` and
`version = "3.1"` for `bijective-gamut-sys`. `gamut::version()` reports
the version of the loaded core.

Three enums in `gamut::exchange` now allow new variants. A `match` on
any of them needs a fallback arm (`_`) even if it names every current case.

| Enum | New variant | Meaning |
|---|---|---|
| `Reason` | `NotApplicable` | There was nothing to measure. |
| `Collection` | `Frames` | The study's coordinate frames. |
| `SupportKind` | `PositionFields` | Fields give the positions of the points. |

Use `reason.word()` to display a reason. If a calculation depends on the
reason, return an error for cases it cannot interpret. For example, a
welded joint has no bolt load (`NotApplicable`). A solver can fail to
compute the load on a bolt that is present (`Failed`).

## Notes

- Read a quantity's units with `study.describe(name)?`: its field `units` in
  `gamut::study`, its entry `["units"]` at the root of the crate.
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
- The crate writes no `gamut/1` model files. Use the C interface to
  create one or access other kinds of model data.
- `study.handle()` gives the open file to the calls of `gamut.h` the
  crate does not cover, notes and private records among them, through `bijective-gamut-sys` (`gamut_sys`).
