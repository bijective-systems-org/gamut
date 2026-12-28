# Several supports in one study

One wind tunnel run can produce pressures on a wing mesh, temperatures
at probes and a spectrum. The run ID ties the observations together.
Each quantity says where its values belong.

| Quantity | Shape | Location |
|---|---|---|
| Angle of attack | run | A scalar per run |
| Pressure | run × face | Cells of the wing mesh |
| Temperature | run × probe | Sites of a point cloud |
| Spectrum | run × frequency | An axis with units, independent of either support |

A **support** names sites and their positions. A point cloud has no cells.
A mesh adds cells that connect sites by ID. Keep probes on a separate
support when they have their own positions. A probe coinciding with a
mesh site can be linked by an explicit correspondence. Equal IDs on
two supports alone imply no link.

Use one row for measurements of the same case. If you compare two
solvers' answers to that case, a row per solver with a common case
label may be easier to select.

## Choose a format

[Install Gamut 3](../install.md) for both formats. The 2.3.2 package
has no `gamut.exchange`.

- Use `gamut.create` and `gamut.open` for `gamut/1`, the default. Choose it
  for run tables and studies with one mesh per run, above all when runs are
  added one at a time. It can select runs by a condition, evaluate a model
  from its file and convert from and to VTK. The
  [command line](../reference/command-line.md) can also build, append
  and extract data from these files.
- Use `gamut.exchange` for `gamut/2`. Choose it for multiple supports,
  named axes, explicit correspondence or models with field inputs, and when
  results arrive after their study. A study can be
  [larger than memory](large-studies.md).

`gamut/2` does not replace `gamut/1`. Adding runs or results to a `gamut/2`
study writes the whole study to a new file, which takes as long as writing it
the first time. Derivatives with respect to node positions need `gamut/1`.

Gamut 3.0 refuses the `gamut/2` files that Gamut 3.1 writes, and names the
version they need. For a receiver who still has 3.0, pass
`for_reader="3.0"` to the call that writes the file. Such a file is
uncompressed, lists its objects by name, does not say which quantities are
results or whether a category was set or found, and has no version ids, display
names or descriptions. The call reports what it left out. Send the descriptions
with it in another way. The file has the
[limits of version 3.0](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/SPEC.md#5-limits),
2 GiB of values among them.

## Write a first study

Declare the inputs and results of a run, add the runs, and write the
file. Run this in an empty directory with the Python package from Gamut 3.
[Julia](../reference/julia.md#gamut2-exchange) and
[MATLAB](../reference/matlab.md#gamut2-exchange) have the same calls.

```python
from gamut import exchange

runs = exchange.new_runs(
    inputs={"angle": "degree"},
    results={"cl": "1",
             "pressure": {"units": "Pa", "support": "wing", "at": "cell"}},
    supports={"wing": {"units": "m",
                       "points": [[0.0, 0.0], [1.0, 0.0], [0.0, 1.0]],
                       "cells": ([5], [0, 3], [0, 1, 2])}})  # one triangle

runs.add_run({"angle": 1.0, "cl": 0.11, "pressure": [101200.0]})
runs.add_run({"angle": 2.0, "cl": "failed", "pressure": [101300.0]})
runs.create("sweep.gamut")
```

Each run gives every input and result by name, in the declared units. A
number that a run does not have is replaced by the reason, here `"failed"`.
A forgotten one is an error. Rows, points and cells are numbered from 0. The
runs are kept in memory until `create`, so nothing is on the disk before it.

This covers inputs and results that are one number per run or one per point or
cell of a mesh that is the same in every run. `runs.study()` returns
the same runs as a study to which you can add the rest. The next section builds
a study step by step, with its own IDs, a second support and a named axis.

## Write two runs

Run this example in an empty directory with the Python package from
Gamut 3. Row IDs, site IDs and cell IDs are integers. Keep them as
integers even when exchanging them with another tool.

```python
import numpy as np
from gamut import exchange

rows = np.array([7, 2**53 + 1], dtype=np.int64)
with exchange.new_study() as study:
    study.set_text("file_id", "tunnel")
    study.set_revision(1)
    study.set_text("marking", "Example data for the design team")
    study.set_rows(rows)
    study.add_typed_quantity("angle", "degree", np.array([1., 2.]))
    study.declare_input("angle", "condition")

    # Cell type 5 is a triangle. Connectivity lists site IDs in order.
    study.add_support("wing", "m", np.array([10, 20, 30], dtype=np.int64),
                      np.array([[0., 0.], [1., 0.], [0., 1.]]))
    study.set_cells("wing", np.array([90], dtype=np.int64),
                    np.array([5], dtype=np.uint8), np.array([0, 3], dtype=np.int64),
                    np.array([10, 20, 30], dtype=np.int64))
    study.add_cell_quantity("pressure", "Pa", np.array([[101200.], [101300.]]), "wing")

    study.add_support("probes", "m", np.array([9, 4], dtype=np.int64),
                      np.array([[0.2, 0.3], [0.3, 0.6]]))
    study.add_typed_quantity("temperature", "K", np.array([[280., 281.], [282., 283.]]),
                             support="probes")

    study.add_coordinate_axis("frequency", "Hz", np.array([10., 20.]))
    study.add_typed_quantity("spectrum", "Pa", np.array([[4., 5.], [6., 7.]]),
                             axes=("frequency",))
    for name in ("pressure", "temperature", "spectrum"):
        study.declare_result(name)
    notice = study.create("tunnel.nc")
    if notice:
        print(exchange.safe(notice))
```

The second run has one pressure, two temperatures and two spectrum values.

![The second run pairs pressure with cell 90, temperatures with sites 9 and 4, and spectrum values with 10 and 20 Hz.](../assets/one-run.svg#only-light)
![The second run pairs pressure with cell 90, temperatures with sites 9 and 4, and spectrum values with 10 and 20 Hz.](../assets/one-run-dark.svg#only-dark)

The temperature and spectrum both have shape `(2, 2)`. Use the declarations
to tell them apart. An application can convert temperatures after reading
their units. It also decides how to handle the producer's marking.

### Say what the numbers mean

A name and a unit leave open what two engineers can take to be opposite. Say
it where the number is, in a description of the quantity or the support.

```python
study.declare_input("angle", "condition", (-5.0, 15.0))
study.set_description("wing", "Body axes: x aft, y up, origin at the nose")
study.set_description("pressure", "Gauge pressure, mean over the cell")
```

These lines too go before `study.create`. `gamut info` and
`study.description(name)` show the text. Descriptions are for people. Gamut
only compares them, when a model is asked and when files are put together.

- **Inputs and results.** `declare_input` says that a quantity is a condition
  or a design variable, also when it was measured, such as the Mach number of a
  wind tunnel. `declare_result` says that it is an outcome. `new_runs` says both
  for you. Where neither is said, a receiver cannot tell a forgotten angle of
  attack from a lift coefficient. The bounds say where the study is meant to be used. A later revision
  can widen them, and Gamut reports that. A row label for a category has the role `design` or `condition`
  where it was set, such as the turbulence model, and `result` where it was
  found, such as a flow regime. Say it in every file of runs: a revision says only what
  both of its files say, and Gamut reports what it leaves out.
- **Uncertainty.** `set_relation(name, of, statistic="std")` says that one
  quantity is the standard deviation of another, also of an input. Give one
  standard deviation, not an expanded uncertainty with `k = 2`, and say in `method` or a
  description what it was taken over. A band without a stated probability is
  no quantile. Store its ends as two results and describe them.
- **Origin.** A study made from another file, such as runs at three Mach numbers
  on the shapes of a family, names it with
  `study.set_text("derived_from_version_ids", family.text("version_id"))`. A
  study that corrects a wrong value is a new study too. Give it the same
  `file_id`, a later revision with its parent, and name the version that it
  corrects in the same way. Results that were computed from the wrong version can
  still be added with `assume_same_study=True`, if you know that they hold.
- **Status.** Give the rows of a run that can be used the status `converged`.
  Gamut does not filter rows by it, but people and programs then read files alike.
- **Histories.** Store a transient as one row per time step, with `time` as an
  input and a row label of role `group` for the run.
- **Complex numbers.** Store the real and the imaginary part on a label axis
  with those two labels, and say in the description which sign the phase has.

### Store a missing value

Keep the row of a run that failed. A missing value is NaN with a reason
code: 1 means not observed, 2 failed, 3 withheld and 4 missing for an
unspecified reason. Give `reasons` a `uint8` array with the shape of the
values and 0 where a value is present. This line, placed before
`study.create` above, records a lift coefficient that the second run
does not have because it failed.

```python
study.add_typed_quantity("cl", "1", np.array([0.44, np.nan]),
                         reasons=np.array([0, 2], dtype=np.uint8))
```

A NaN without a reason is refused (X8), and so is a number with one (X12).
Leave `reasons` out when no value is missing. Integers and inputs are
never missing. The [`gamut/2` page](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/README.md#fixed-axes-and-missing-values)
shows how a reader uses the codes.

## Read one run by ID

Run this block in the folder with `tunnel.nc`. It reads the row IDs
from the file and asks for the second ID. Keep the IDs as integers.
`study.describe` returns the units, support and dimensions. Each
dimension gives its role, name and length. For the three quantities
below, the first dimension selects runs. The second tells us how
to pair each value with its location.

- Pressure lives on mesh cells. Read it with `study.cell_block` and
  get the cell IDs from `study.cells`.
- Temperature lives at probe sites. Read it with `study.block` and
  get the site IDs from `study.support`.
- The spectrum has its own frequency axis. Read it with `study.block`
  and get the frequencies and their units from `study.axis`.

Values follow the declared order. A reason code of zero means the
value is present.

```python
from gamut import exchange

with exchange.open_study("tunnel.nc") as study:
    selected = study.rows()[1:2]
    for name in ("pressure", "temperature", "spectrum"):
        unit, support, dims = study.describe(name)
        role, dimension, length = dims[1]
        if role == "cells":
            positions = study.cells(support).ids
            values, reasons = study.cell_block(name, support, selected)
        else:
            values, reasons = study.block(name, selected)
            if role == "sites":
                _, positions, points = study.support(support)
            else:
                assert role == "axis" and support is None
                _, axis_unit, positions = study.axis(dimension)
                print(dimension, axis_unit)
        assert not reasons.any()
        print(name, list(zip(positions.tolist(), values[0].tolist())), unit)
```

```text
pressure [(90, 101300.0)] Pa
temperature [(9, 282.0), (4, 283.0)] K
frequency Hz
spectrum [(10.0, 6.0), (20.0, 7.0)] Pa
```

For a file you received, [inspect it first](../inspect.md).
In Python, `exchange.identify(path)` selects a reader
from the root declarations. Open it with that reader to check the
contents. The filename alone cannot tell you the format.

## Exchange a model or a prediction

A model contract lists each operation's inputs and results. A field
can be an input even though it has no row parameter role. The
supports of a contract are fixed, or their positions are fields, as the next
section describes. A study can also describe moving points or a changing set of
sites.

The [duct example](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/examples/README.md#run-the-duct-receiver-in-five-languages)
in `formats/gamut2/examples` shows how to inspect a contract, request
two rows in a chosen order and
publish the application's answers. Gamut checks shapes, units and IDs.
The prediction names the declared model and query revisions. It cannot
tell you how the producer trained the model or whether the answers are
accurate.

What a query says is never passed over in silence.

- If it states another value of a constant than the model, such as another
  reference area, the request is refused. Pass `use_model_constants=True` if you want
  the answers for the model's value.
- If an input lies outside the model's bounds, or a description differs, the
  request is made and says so on standard error. `request.remarks()` has the same
  sentences, and `strict=True` refuses such a request.

The prediction itself does not repeat these remarks. Say in it what a reader
should know, before you publish: `request.set_text("source", "Panel solver 2.4")`
names the program that computed it, and `"note"` takes any text.

## Predict a shape and its uncertainty

A model can compute where the points of a mesh are, such as a wing under load.
Declare a support whose positions are fields. Each coordinate is then a field
like any other, so it can have a standard deviation or quantiles.

This contract takes a load and gives the shape of a wing with three points. The
reference shape is the unloaded wing.

```python
import numpy as np
from gamut import exchange

sites = np.array([0, 1, 2], dtype=np.int64)
unloaded = np.array([[0.0, 0.0], [1.0, 0.0], [2.0, 0.0]])

with exchange.new_study() as layout:
    layout.add_typed_quantity("load", "N", np.empty(0))
    layout.declare_input("load", "condition", (0.0, 100.0))
    layout.add_position_field_support("wing", "m", sites, "position",
                                      reference=unloaded)
    for name, axis in (("x", "x"), ("height", "y")):
        layout.add_typed_quantity(name, "m", np.empty((0, 3)), support="wing")
        layout.set_component(name, "position", axis)
    layout.add_typed_quantity("height_std", "m", np.empty((0, 3)), support="wing")
    layout.set_relation("height_std", "height", statistic="std")
    layout.create_contract("wing-shape", 1, [exchange.Operation(
        "bend", "example/bend", ["load"],
        {"x": "x", "height": "mean", "height_std": "std"}, {})], "shape_model.gamut")

with exchange.new_study() as cases:
    cases.set_rows(np.array([1, 2], dtype=np.int64))
    cases.add_typed_quantity("load", "N", np.array([10.0, 20.0]))
    cases.declare_input("load", "condition")
    cases.create("loads.gamut")

rows = np.array([2], dtype=np.int64)
with (exchange.open_contract("shape_model.gamut") as model,
      exchange.open_study("loads.gamut") as cases,
      model.prepare_request(cases, rows, "wing-shapes", 1) as request):
    load = request.inputs().block("load", rows)[0]
    height = 0.01 * load[:, None] * unloaded[:, 0]        # your model runs here
    values = {"x": np.tile(unloaded[:, 0], (1, 1)), "height": height, "height_std": 0.25 * height}
    request.publish(rows, [
        exchange.Answer(name, "m", [("row", "row", 1), ("sites", "wing", 3)], sites, v)
        for name, v in values.items()], "shapes.gamut")

with exchange.open_study("shapes.gamut") as shapes:
    print(shapes.geometry("wing", row=2).points.tolist())
    print(shapes.block("height_std", rows)[0].tolist())
```

```text
[[0.0, 0.0], [1.0, 0.2], [2.0, 0.4]]
[[0.0, 0.05, 0.1]]
```

- Give every coordinate, also one that never changes, as absolute positions.
- `geometry(name, row=...)` returns the shape of a row. The reference shape is
  only there to compare with. `position_field_support` returns it.
- A standard deviation or quantile describes one coordinate of one point. It
  does not say how the points move together, so two quantile shapes are no band
  that holds the whole surface with that probability.
- A model can also take the shape. Declare the same kind of support in its
  contract and list the position fields as inputs. A file of predicted shapes
  is then a query for it, for example for a flow model. Do this also when the
  model does not use the positions, if the shape differs between the rows: on a
  fixed support the prediction would say that every row has the same shape.
- A field that is known before the shape, such as a thickness on the unloaded
  wing, goes on a fixed support of its own.
- Measured shapes can be stored in the same way in a study. A position can be
  missing with a reason. The row then has no shape, and its other values can
  still be read.

For geometries that are given exactly and shared by several runs, use a
[moving support](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/README.md#moving-supports).

## Move an existing study

Opening a file leaves its format unchanged. Use
[`exchange_migrate inspect`](../reference/command-line.md#gamut2-files)
from the native package to check what a new file could represent.
`lift` writes a separate file with its own ID. Keep both files and the
receipt for `restore`. The earlier `gamut-draft/2` files require a fresh
export from their producer.
