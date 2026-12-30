# Earlier calls

Before 3.1, each format had calls of its own. Those calls remain available
through 3.x. Even if you keep them, check
[what changed for existing programs](https://github.com/bijective-systems-org/gamut/blob/main/CHANGELOG.md#what-changed-for-existing-programs).

The [guide](../guide/README.md) uses the study calls that serve both formats.
The tables below show how to move existing code to them and what only the
earlier calls can do. They use Python names.

## From gamut.exchange of 3.0

**Check every use of `rows` first.** In `gamut.exchange`, `rows` are the
producer's row IDs. In the new calls, `rows` and `row` are positions counted
from 0, and the IDs go in `row_ids` and `row_id`. An ID given as a position
can return another run without an error.

```python
import numpy as np
import gamut
from gamut import exchange

with gamut.create("sweep.gamut", format="gamut/2", row_ids=[1, 2, 3]) as study:
    study.add_quantity("angle", "degree", [10.0, 20.0, 30.0], role="condition")

with exchange.open_study("sweep.gamut") as study:
    print("3.0, the row with the ID 1:", study.block("angle", np.array([1]))[0])

with gamut.open("sweep.gamut") as study:
    print("row_ids=[1], the same row: ", study.values("angle", row_ids=[1]))
    print("rows=[1], the second row:  ", study.values("angle", rows=[1]))
```

```text
3.0, the row with the ID 1: [10.]
row_ids=[1], the same row:  [10.]
rows=[1], the second row:   [20.]
```

`exchange.open_study` still returns the object that it did, whose rows go by their IDs
in every call. In 3.1 it also has `values`, `reasons` and `mesh`, with `row_ids` and
`row_id`. They refuse `rows` and `row` there.

The second thing to check is the order of `except` clauses. `ExchangeError` is
now a kind of `GamutError`, so `except GamutError` placed before
`except ExchangeError` takes both.

### Reading

| `gamut.exchange` of 3.0 | Now |
|---|---|
| `exchange.open_study(path)` | `gamut.open(path)`, for either format |
| `study.rows()`, `study.row_count()` | `study.row_ids`, `study.n_rows` |
| `study.names(exchange.QUANTITIES)` | `study.names("inputs")`, `names("results")`, `names("constants")` and `names("other")`, whose producer said neither input nor result |
| `study.names(exchange.SUPPORTS)`, `ROW_LABELS`, `MESH_LABELS`, `AXES` | `study.names("meshes")`, `"labels"`, `"mesh_labels"`, `"axes"` |
| `units, support, dims = study.describe(name)` | `study.describe(name)`, with `.units`, `.mesh`, `.at` and `.axes` |
| `study.input(name)` | `study.describe(name).role` and `.bounds` |
| `study.relation(name)`, `component(name)`, `run_group(name)`, `dtype(name)` | `study.describe(name)`, with `.relation`, `.vector` and `.component`, `.run_group`, `.dtype` |
| `values, reasons = study.block(name, rows)` | `study.values(name, row_ids=rows)` and `study.reasons(name, row_ids=rows)` |
| `study.cell_block(name, support, rows)`, `changing_block`, `changing_cell_block` | the same two calls; where each row has a mesh of its own, one row at a time |
| `study.block(name, rows, {"wing": (20, 5)})` | `study.values(name, row_ids=rows, nodes=slice(20, 25))` |
| a reason code, such as `exchange.FAILED` | its word, such as `"failed"`, and `""` where a value is there |
| `study.constant(name)`, `axis(name)`, `row_label(name)`, `mesh_label(name)` | `study.values(name)`; categories are text, and `describe(name).categories` lists them |
| `study.support(name)`, `cells(name)` | `study.mesh(name)`, with `.points`, `.point_ids` and the cells |
| `study.moving_support(name)`, `catalog(name)`, `selection(name, rows)`, `changing_cells(name)` | `study.mesh(name, row_id=...)`, or `shape_id=` for a stored shape |
| `cells.node_ids`, the points of the cells by ID | `mesh.cell_connectivity`, by position; `mesh.point_ids[mesh.cell_connectivity]` gives the IDs |
| `study.text("title")`, `study.revision()`, `study.attribution()` | `study.describe().title`, `.revision` and `.parent_revision`, and of a prediction `.model` and `.query` |
| `study.notes()` | `study.notes`, without parentheses |

A choice of positions on an axis, such as one frequency, is made in the array
that `values` returns.

### Writing

| `gamut.exchange` of 3.0 | Now |
|---|---|
| `exchange.new_study()`, `study.set_rows(ids)`, `study.create(path)` | `with gamut.create(path, format="gamut/2", row_ids=ids) as study:`, or `add_run` for one run at a time |
| `add_support` and `set_cells` | `study.add_mesh(name, gamut.Mesh(points, cells), units=...)` |
| `add_moving_support` | `add_mesh(..., varies="points")`, with a list of meshes |
| `add_changing_support` and `set_changing_cells` | `add_mesh(..., varies="mesh")` |
| instance IDs, selectors, `group` | `shape_ids`, `shape_of_row`, `group` |
| `add_typed_quantity`, `add_cell_quantity`, `add_quantity_on_axes` | `study.add_quantity(name, units, values, mesh=..., at=..., axes=...)` |
| `declare_input`, `set_relation`, `set_component`, `set_run_group` | the words `role`, `lower`, `upper`, `of`, `statistic`, `vector` and `run_group` of `add_quantity` |
| `reasons=` with codes | `reasons=` with words or codes |
| `add_row_label`, `add_mesh_label`, with codes | `study.add_label(name, values)`, with the categories as text |
| `add_coordinate_axis`, `add_label_axis`, `add_index_axis`, `add_constant` | `axes=` and `constants=` of `gamut.create` |
| `set_text("marking", ...)`, `set_text("title", ...)`, `set_text("file_id", ...)`, `set_revision` | `portion_marking=`, `title=`, `file_id=`, `revision=` and `parent_revision=` of `gamut.create` |
| `study.create_revision(batch, revision, path)` | the same call on a study from `gamut.open`; with `source="..."` where the study has a `source` and the batch has none |

### What stays in gamut.exchange

Models (`open_contract`, `create_contract`), requests and predictions,
`add_correspondence`, `repack`, and `set_round_bits` for a study being built.
In 3.1 a study of `gamut.exchange` also takes `add_mesh` and `add_quantity`
with the new words. [Models, predictions and revisions](../guide/exchange.md) shows them.

## The earlier calls of gamut/1

`gamut.create` has an earlier form that declares a `gamut/1` file by its parts,
and returns a [`gamut.Study`](python.md#the-study). A call uses one form or the
other. `gamut.open` returns the same `gamut.Study` for a `gamut/1` file, with the
earlier calls and the new ones.

| Earlier | Now |
|---|---|
| `create(parameters=..., arrays=...)` | `inputs=...`, each with its `role`, which the earlier form takes as `"design"` where none is given; an array is an input with a `length` |
| `create(scalars=..., fields=...)` | `results=...`; a field says `"at": "node"` or `"cell"` |
| `create(writer="my sweep")`, required | `source="my sweep"`, optional |
| `create(mesh="shared", per="fixed", coordinates={"units": "m"})` | `meshes={"mesh": "m"}` |
| `mesh="shared", per="run"` | `meshes={"mesh": {"units": "m", "varies": "points"}}` |
| `mesh="changing", per="run"` | `meshes={"mesh": {"units": "m", "varies": "mesh"}}` |
| `per="group:member"`, with either mesh | the same, with `"group": "member"` |
| `"precision": "float32"` of a result | `"dtype": "float32"` |
| `"vector": "velocity", "axis": "x"` on each component | `"vector": ["x", "y", "z"]` on one result `velocity` |
| `study.set_mesh(points, cells, labels=...)` | `add_run(..., mesh=gamut.Mesh(points, cells, point_data=...))` |
| `add_run(values, fields=..., points=..., cells=...)` | `add_run(values, mesh=...)`, with the fields among the values or on the mesh |
| `study.row_count`, `get_row_ids()` | `study.n_rows`, `study.row_ids` |
| `get_parameter`, `get_array`, `get_scalar`, `get_field`, `get_constant` | `study.values(name, rows=..., nodes=...)` |
| `get_label`, `get_mesh_label` | `study.values(name)`, which gives the categories of both as text |
| `categories(name)` | `study.describe(name).categories` |
| `get_points(row=...)`, `get_cells(row=...)` | `study.mesh(row=...)` |
| `related(name)` | `study.describe(other).relation` of each result |

`get_label_codes` and `get_mesh_label` give the stored codes. `rows` of the
earlier calls are positions too, in increasing order.

### The words of the earlier form {#the-earlier-form}

`create(path, writer="my sweep", ...)` takes these. Its `add_run` takes `fields`,
`points` and `cells` beside the values, and `set_mesh` gives a shared mesh.

| Word | Declares |
|---|---|
| `parameters` | Inputs with one value, as `{"alpha": {"units": "degree", "role": "condition"}}`, or by their units alone. The role is `"design"` unless given, `"condition"` or `"time"`. `lower` and `upper`, both or neither. Stored as float64, or as int64 with `"dtype": "int64"`. A time names in `"run_group"` the group label that says which run a row belongs to |
| `arrays` | Inputs with a fixed number of values per run, as `{"wall_temperature": {"units": "K", "length": 200}}`, with the same words but for `"time"`. The bounds hold for every value. Many runs are given as runs × length |
| `scalars` | Results with one number per run, as `{"cl": "1"}`. One that describes another result names it in `"of"`, with `"statistic"` `"std"`, or `"quantile"` and `"q"`, and a `"method"`; or with `"with_respect_to"` a parameter |
| `fields` | Results with one number per node or cell, as `{"p": {"units": "Pa", "at": "node"}}`; at the nodes unless `"at"` is `"cell"`. The same relations, or the derivative of a scalar with respect to node position: a node field per axis with `"with_respect_to": "coordinates"` and `"axis"`. A vector is a field per component, each with `"vector": "velocity"` and `"axis": "x"` |
| `labels`, `mesh_labels`, `constants` | As in the present form. A mesh label is on the cells unless `"at"` is `"node"` |
| `mesh`, `per` | Left out for a run table. `"shared"`, one mesh for every run, with `per` `"fixed"`, `"run"` or `"group:<label>"`. `"changing"`, a mesh per run, with `per` `"run"` or `"group:<label>"` |
| `coordinates` | With a mesh, `{"units": "m", "axes": 2}`: 1, 2 or 3 axes, 3 unless given, and an optional `"precision"` |
| `precision` | The type of a name: `"float64"` or `"int64"` for an input, `"float32"` or `"float64"` for a result or `"coordinates"`, which are kept as given otherwise |
| `round_bits` | The mantissa bits that a float result keeps, as `{"p": 12}` ([section 11.3](specification.md)) |

A result can also give its own `"precision"` and `"round_bits"`. The texts about the
file, `portion_marking`, `generalisation_group` and `compression` are as in the present
form.

### What only they do {#what-only-the-earlier-calls-do}

These work on `gamut/1` files alone.

| To do this | Call | Shown in |
|---|---|---|
| Add many runs at once, from columns or a DataFrame | `add_runs`, after the earlier form of `create` | [Many runs at once](#many-runs-at-once) |
| Add many runs at once to a file in place | `gamut.open(path, mode="a")`, then `add_runs(columns, fields=...)` | [Combining files](../guide/09-combining-files.md#notes) |
| Round results to fewer bits | `round_bits` in the earlier form of `create` | [its words](#the-earlier-form) |
| Choose runs by a condition written as text | `study.select(condition)` | [Selecting runs](selecting.md) |
| Read all inputs, labels and results of one value per run into one dictionary | `study.table()` | [`Study`](python.md#the-study) |
| Save, evaluate and check a model | `create_model`, `evaluate`, `study.outside(name)` | [Models](../guide/07-models.md) |
| Keep byte records of your own | `set_private`, `get_private` | [`Study`](python.md#the-study) |
| Save selected rows as a study or rewrite a file with its identity | `gamut.extract`, `gamut.write_copy` | [Copies](../guide/09-combining-files.md#copies-and-new-row-ids-in-gamut1) |

[`gamut.append`](../guide/09-combining-files.md) joins studies of either
format. All files in one join must use the same format.

### Many runs at once

The form that declares a file by its parts can take all steps of a transient run in one
call, as columns or as a pandas DataFrame.

```python
with gamut.create("histories.gamut", writer="example transient",
                  labels={"run": "group"},
                  parameters={"t": {"units": "s", "role": "time", "run_group": "run"},
                              "speed": {"units": "m s-1", "role": "condition"}},
                  scalars={"cl": "1"}) as study:
    study.add_runs({"run": ["slow"] * 3, "t": [0.0, 0.1, 0.2], "speed": [20.0] * 3, "cl": [0.0, 0.04, 0.10]})

with gamut.open("histories.gamut") as study:
    print("added at once:", study.n_rows, "rows")
```

```text
added at once: 3 rows
```
