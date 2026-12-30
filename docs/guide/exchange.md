# Models, predictions and revisions

A `gamut/2` study can get a new revision with more runs, or with results that
arrive after it. A model can take and give fields, and its predictions name it.
This page shows these, and how to link the points of two meshes. Writing and
reading a study is in [several meshes](11-several-meshes.md), and
[two formats](../concepts/formats.md) says when to choose `gamut/2`.

The examples here write each revision to a new path and keep the original.
To join study files and replace the first one with the new revision, use
[`gamut append`](09-combining-files.md#join-runs-from-parallel-jobs).
To give runs one at a time, [reopen the study](02-one-mesh.md#adding-runs).
For parallel jobs, write one study per job with distinct row IDs and join
the files after all the jobs finish.

## Add results that arrive later

This study has two load cases on a wing of two cells. The second failed.

```python
import numpy as np
import gamut
from gamut import exchange

# Two line cells.
wing = gamut.Mesh([[0.0, 0.0], [1.0, 0.0], [2.0, 0.0]], ([3, 3], [0, 2, 4], [0, 1, 1, 2]))

with gamut.create("loads.gamut", format="gamut/2",
                  inputs={"load": {"units": "N", "role": "condition"}},
                  labels={"status": {"role": "status", "categories": ["converged", "failed"]}},
                  results={"stress": {"units": "MPa", "at": "cell"}},
                  meshes={"wing": "m"}) as study:
    study.add_run({"load": 10.0, "status": "converged", "stress": [3.0, 1.0]}, mesh=wing, row_id=101)
    study.add_run({"load": 20.0, "status": "failed", "stress": "failed"}, row_id=102)
```

Case 102 was repeated. Its result comes as a study of its own, with the same
`row_id`, which names the version of the study that it is for. `add_results`
writes a new revision with the missing values filled in.

```python
with gamut.open("loads.gamut") as study:
    version = study.describe().version_id

with gamut.create("repeated.gamut", format="gamut/2", computed_from_version_id=version,
                  inputs={"load": {"units": "N", "role": "condition"}},
                  results={"stress": {"units": "MPa", "at": "cell"}},
                  meshes={"wing": "m"}) as repeated:
    repeated.add_run({"load": 20.0, "stress": [6.0, 2.0]}, mesh=wing, row_id=102)

with gamut.open("loads.gamut") as study, gamut.open("repeated.gamut") as repeated:
    added = study.add_results(repeated, 2, "loads-2.gamut", status={102: "converged"})
print(added.values, "values added; case 102 is now", added.status[102])
```

```text
2 values added; case 102 is now converged
```

The second argument is the number of the new revision.

- Rows, points and cells are joined by their IDs. A value that is there is
  never replaced.
- If the study has part of a run's field, give the whole field. The part that
  both have must agree, so that two runs are never mixed.
- An unchanged copy has the same `version_id`. For an earlier revision, Gamut
  checks that each row already existed then.
- When jobs were joined, `added_version_ids` lists their files. It cannot
  tell you which job held row 102. Check the IDs in the original job file
  before giving `assume_same_study=True`. You also need this confirmation
  for results that name no version or an unknown one. It cannot override
  a conflicting value or a row known to be absent.
- Repeat the conditions that distinguish the runs. If every run has the
  same pressure, repeating pressure alone cannot catch a swapped row ID.
  Include the angle too if it varies. Gamut refuses a conflicting value
  and reports when the repeated scalar inputs and labels still fit another run.
  `added.compared` counts the inputs and labels compared.
- Without `status`, the run would still say that it failed. Look at the status
  that is returned.
- A value that the study calls [`"not applicable"`](12-missing-values.md#the-reasons)
  is refused, since the run has nothing that could have one.
- Give a value together with what describes it. A standard deviation for a value that the
  study has is refused unless the results repeat that value. This finds a mix-up of runs where the values
  differ.
- A quantity that the study did not have can be added in the same way.
  `missing="not observed"` then says why the other runs have no value. `missing="not applicable"` closes
  those runs to every later value.
- Several late files can be added in any order. One that is refused because it has nothing new, or repeats only
  part of a run, can fit after the others, so try it again at the end.

## Add runs

A study with only the new rows, a batch, becomes the next revision with
`create_revision`. It has the same quantities, labels and meshes as the study,
and its rows have IDs that the study does not have. If the jobs intentionally
saved different results, [fill only the absent result columns](09-combining-files.md#when-jobs-return-different-results)
with `fill_missing_results=True`.

```python
with gamut.create("batch.gamut", format="gamut/2",
                  inputs={"load": {"units": "N", "role": "condition"}},
                  labels={"status": {"role": "status", "categories": ["converged", "failed"]}},
                  results={"stress": {"units": "MPa", "at": "cell"}},
                  meshes={"wing": "m"}) as batch:
    batch.add_run({"load": 30.0, "status": "converged", "stress": [9.0, 3.0]}, mesh=wing, row_id=103)

with gamut.open("loads-2.gamut") as study, gamut.open("batch.gamut") as batch:
    study.create_revision(batch, 3, "loads-3.gamut")

with gamut.open("loads-3.gamut") as study:
    print("revision", study.describe().revision, "has the runs", study.row_ids)
```

```text
revision 3 has the runs [101 102 103]
```

A revision keeps the `file_id` of the study and gets a `version_id` of its own.
Writing one takes as long as writing the whole study. To combine several
batches in one revision at the original path, use
[`gamut append`](09-combining-files.md#join-runs-from-parallel-jobs).

New runs often come from a colleague or another program. Four things then need a look:

- **Row IDs.** A file that was written without `row_id` counts its rows from 0, as the
  study may do too. Ask for a file whose rows have numbers of their own.
- **Where the numbers come from.** The new file has one `source`, `title`,
  `license` and `references` for all its rows. Where the batch says another than the
  study, or has no `source` where the study has one, `create_revision` refuses until you say what
  holds for both, for example `source="solver A for runs 101 and 102, solver B for 103"`. An empty
  `source=""` leaves it out.
- **Notes.** The new file has the notes of the study. `notes={"setup": "fine mesh from run 103"}`
  adds a note, or takes the place of one with the same key. A note of the batch that the
  study does not have, or has with another text, has to be given in this way.
- **Names of runs.** With [time steps](05-time-series.md), `run 1` of both files is one run
  afterwards. A line on standard error names such runs. If they are two, rename one before you join them.

`add_results` takes the same words.

A study that corrects a wrong value is a new study. Create it with the same
`file_id`, a later `revision` with its `parent_revision`, and the version that it
corrects in `derived_from_version_ids`. A study made from another file, such
as runs at three Mach numbers on the shapes of a family, names that file in
`derived_from_version_ids` too.

<span id="exchange-a-model-or-a-prediction"></span>

## Ask a model for a prediction

A model contract says what a model takes and gives, and holds its numbers. It
holds no code. Your program prepares a request for some rows of a study,
computes the answers and publishes them. The prediction is a study that names
the model and the study it was made from.

The calls for models are in `gamut.exchange`. **They name rows by ID.** The `rows` of
`prepare_request` and `publish` are the producer's own row numbers, as an `int64` array,
and `values`, `reasons` and `mesh` of a study opened there take `row_ids` and `row_id`.

This contract takes a load and gives the shape of a wing with three points,
with a standard deviation for the height. `positions="position"` says that
the points of the mesh are the vector `position`, which is a result. The mesh
given is the unloaded wing, to compare with.

```python
unloaded = gamut.Mesh([[0.0, 0.0], [1.0, 0.0], [2.0, 0.0]], ([3, 3], [0, 2, 4], [0, 1, 1, 2]))

with exchange.new_study() as layout:
    layout.add_quantity("load", "N", np.empty(0), role="condition", lower=0.0, upper=100.0)
    layout.add_mesh("wing", unloaded, units="m", positions="position")
    layout.add_quantity("position", "m", np.empty((0, 3, 2)), mesh="wing", vector=["x", "y"], role="result")
    layout.add_quantity("position_y_std", "m", np.empty((0, 3)), mesh="wing", of="position_y", statistic="std",
                        role="result")
    layout.create_contract("wing-shape", 1, [exchange.Operation(
        "bend", "example/bend", ["load"],
        {"position_x": "x", "position_y": "y", "position_y_std": "y_std"},
        {"flexibility": np.array([0.01])})], "shape_model.gamut")
```

A layout has no rows, so its arrays are empty, `(0, 3)` for one value per node
of three. The last line says which output of the calculation gives each
result: `position_x` and `position_y` are the columns of `position`.

A request asks the model for chosen cases, by their IDs.

```python
with gamut.create("cases.gamut", format="gamut/2", inputs={"load": {"units": "N", "role": "condition"}},
                  results={}, file_id="wing-cases", revision=1) as study:
    for load in (10.0, 20.0):
        study.add_run({"load": load})

rows = np.array([1])                                         # IDs, here that of the second case
with exchange.open_contract("shape_model.gamut") as model, exchange.open_study("cases.gamut") as cases:
    flexibility = model.numbers("bend")["flexibility"][0]
    request = model.prepare_request(cases, rows, "wing-shapes", 1)

with request:
    load = request.inputs().values("load")
    x = np.tile(unloaded.points[:, 0], (rows.size, 1))
    y = flexibility * load[:, None] * x                       # your model runs here
    computed = {"position_x": x, "position_y": y, "position_y_std": 0.25 * y}
    request.set_text("source", "Beam solver 2.4")
    request.publish(rows, [exchange.Answer(e.result, e.units, e.dimensions, e.entities, computed[e.result])
                           for e in request.expected()], "shapes.gamut")
```

```python
with gamut.open("shapes.gamut") as shapes:
    print(shapes)
    bent = shapes.mesh(row=0)
    print(bent.points.tolist(), "m")
    print(bent.point_data["position_y_std"].tolist(), "m, one standard deviation")
    print("highest point of the unloaded wing:", shapes.mesh(reference=True).points[:, 1].max(), "m")
```

```text
Prediction 'shapes.gamut' (gamut/2)
  rows      1, ID 1
  inputs    load            N  one per row, condition from 0 to 100
  results   position_x      m  at the nodes of wing, x of position
            position_y      m  at the nodes of wing, y of position
            position_y_std  m  at the nodes of wing, standard deviation of position_y
  meshes    wing            m  same points and cells, positions given by position, 3 points, 2 cells
  model     wing-shape revision 1
  query     wing-cases revision 1
  identity  wing-shapes revision 1
  source    Beam solver 2.4
[[0.0, 0.0], [1.0, 0.2], [2.0, 0.4]] m
[0.0, 0.05, 0.1] m, one standard deviation
highest point of the unloaded wing: 0.0 m
```

While the contract is open, `layout = gamut.OpenStudy(model.layout())`
gives you the same inspection calls as `gamut.open`. Use
`layout.names("inputs")` and `layout.names("results")` to see which
columns the operations take and supply. A field can be an input without
a role or bounds. A categorical input also appears in `names("labels")`.
When `describe` reports a result, the operation itself may be the only
place the file says so.

`request.expected()` lists the results that the model gives, each with its
units, dimensions and IDs. Gamut checks every answer against it. It cannot
tell how the producer trained the model or whether the answers are accurate.
`print` names the model and the study that the prediction was made from, and
`describe().model` and `.query` hold their IDs, revisions and versions.
Inside the `with` block, `shapes.describe().query.get("version_id")` gives
the query’s version ID or `None` if the file does not record one.

Gamut compares what the query says with what the model says, and tells you what does not agree.

- If it states another value of a constant than the model, such as another
  reference area, the request is refused. Pass `use_model_constants=True` if you
  want the answers for the model's value. Even with `strict=True`, Gamut
  honors this choice and reports the difference. Other strict checks still apply.
- If an input lies outside the model's bounds, or a long name or a description differs or only the query
  gives it, the request is made and says so on standard error. `request.remarks()` has the
  same sentences, and `strict=True` refuses such a request.
- If only the model describes an input, that is told, and so is the model's note. `strict=True` does not refuse either.
  Words that belong to a value go in its description, because that travels into the prediction. A note does not.
- If the query gives as an input what the model computes itself, such as another dynamic pressure, that is told, and
  `strict=True` refuses it.
- Check `request.remarks()` for unused categorical labels. For example, a
  model may ignore the flap setting recorded with each run.
- Before comparing a measurement with a prediction, check their directions
  and reference values. Gamut reports a force along negative z beside one
  along positive z, even if the column names differ. If the model computes
  a different moment center from the one used for a measured moment, the
  message comes at publication. A difference that affects only the
  measurement leaves the prediction usable even with `strict=True`.
- If the study calls an input of the model a result, as when one model takes what another
  gives, `request.remarks()` says so. `strict=True` does not refuse that.

The prediction itself does not repeat these remarks. Say in it what a reader
should know before you publish: `request.set_text("source", ...)` names the
program that computed it, and `"note"` takes any text.

What a model takes and gives can name the [frame](13-frames.md) that it is given in, as in a study.

The [duct example](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/examples/README.md#run-the-duct-receiver-in-five-languages)
in `formats/gamut2/examples` does the same with scalars and an axis, in five
languages.

### Shapes that a model computes

A [study](04-changing-meshes.md) can store a different mesh in each run.
In a Gamut 3.1 model contract, each predicted quantity has the same
dimensions in every run. The model can move the points of a wing while
keeping their IDs and the cells that connect them. Predicting new
connectivity or a variable number of spectral peaks requires a later version.

- Give every coordinate, also one that never changes, as absolute positions.
- `mesh(row=...)` returns the shape of a row. `mesh(reference=True)` returns
  the shape that is only there to compare with.
- A standard deviation or quantile describes one coordinate of one point. It
  does not say how the points move together, so two quantile shapes are no band
  that holds the whole surface with that probability.
- A model can also take the shape. Declare the mesh in its contract in the
  same way, with the vector as an input, and list `position_x` and `position_y`
  among the inputs of the operation. A file of predicted shapes is then a query
  for it, for example for a flow model. Do this also when the model does not
  use the positions, if the shape differs between the rows: on a mesh that is
  the same in every row the prediction would say that every row has the same
  shape.
- A field that is known before the shape, such as a thickness on the unloaded
  wing, goes on a mesh of its own that is the same in every row.
- Measured shapes can be stored in the same way in a study
  (`add_mesh(..., positions=...)`). A position can be missing with a reason.
  The row then has no shape, and its other values can still be read.

## Pair the points of two meshes

Equal IDs on two meshes imply no link between their points. A correspondence
states the pairs. Here two pressure taps lie on points of the computed mesh. A study
with a correspondence is built with `exchange.new_study`, whose `add_mesh` and
`add_quantity` are those of a study written
[by column](large-studies.md).

```python
with exchange.new_study() as study:
    study.set_rows(np.array([0]))
    study.add_mesh("wing", gamut.Mesh([[0.0, 0.0], [1.0, 0.0], [0.0, 1.0]], ([5], [0, 3], [0, 1, 2])), units="m")
    study.add_mesh("taps", gamut.Mesh([[1.0, 0.0], [0.0, 1.0]], point_ids=[9, 4]), units="m")
    study.add_quantity("cp", "1", [[0.4, 0.1, -0.2]], mesh="wing", role="result")
    study.add_quantity("cp_measured", "1", [[0.12, -0.18]], mesh="taps", role="result")
    study.add_correspondence("tap_on_wing", "taps", "wing", np.array([9, 4]), np.array([1, 2]))
    study.create("compare.gamut")
with exchange.open_study("compare.gamut") as study:
    pairs = study.correspondence("tap_on_wing")
    taps, wing = study.mesh("taps", row_id=0), study.mesh("wing", row_id=0)
    for tap, node in zip(pairs.from_sites, pairs.to_sites):
        measured = taps.point_data["cp_measured"][taps.point_ids == tap][0]
        computed = wing.point_data["cp"][wing.point_ids == node][0]
        print(f"tap {tap}: measured {measured}, computed {computed}")
```

```text
tap 9: measured 0.12, computed 0.1
tap 4: measured -0.18, computed -0.2
```

The first list has points of the first mesh, `taps`, and the second the
points of `wing` that they are, both by ID. The pairs are the producer's claim.
Both meshes must keep their points in every row, so that an ID always means the
same point.

## Move an existing study

Opening a file leaves its format unchanged. Use
[`exchange_migrate inspect`](../reference/command-line.md#move-an-existing-file)
from the native package to check what a `gamut/2` file could represent.
`lift` writes a separate file with its own ID. Keep both files and the
receipt for `restore`. The earlier `gamut-draft/2` files require a fresh
export from their producer.

If your program uses `gamut.exchange` from 3.0, check how it adds runs.
When a study names a source and the batch omits it, `create_revision`
now requires you to state the source of the revision.
[Moving to the new calls](../reference/earlier-calls.md#from-gamutexchange-of-30)
also explains how to select the same rows in both interfaces.
