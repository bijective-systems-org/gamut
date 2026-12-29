# The gamut/2 format

`gamut/2` is the default for new study calls in Gamut 3.1. It supports
studies with several meshes in one run,
values over named axes and reasons for missing values, and for model
contracts and the predictions an application computes from them.
[Two formats](../../docs/concepts/formats.md) says when to choose it over
`gamut/1`.

In Python, use `gamut.create(path, inputs=..., results=...)` to write a
study and `gamut.open(path)` to read one. The exchange interface in each
language covers model contracts, predictions, revisions, late results and
correspondences.

| Language | Studies | Exchange interface |
|---|---|---|
| Python | `gamut` ([reference](../../docs/reference/python.md)) | `from gamut import exchange` ([python/gamut/exchange.py](../../python/gamut/exchange.py)) |
| C | `#include <gamut/study.h>` ([study.h](../../include/gamut/study.h)) | `#include <gamut/exchange.h>` ([exchange.h](include/gamut/exchange.h)) |
| C++ | `#include <gamut/study.hpp>` ([study.hpp](../../include/gamut/study.hpp)) | `#include <gamut/exchange.hpp>`, namespace `gamut::exchange` ([exchange.hpp](include/gamut/exchange.hpp)) |
| Rust | `gamut::study` ([study.rs](../../rust/gamut/src/study.rs)) | `gamut::exchange` ([exchange.rs](../../rust/gamut/src/exchange.rs)) |
| Julia | `GamutFile` ([Shared.jl](../../julia/src/Shared.jl)) | `GamutFile.Exchange` ([Exchange.jl](../../julia/src/Exchange.jl)) |
| MATLAB | `gamut` | the `gamutexchange` package in [matlab/](matlab/) beside this guide |

The exchange interfaces cover different parts of the format. The file linked
for each lists what it offers. In them, rows go by their IDs. In the calls for
studies, `rows` are positions, and `row_ids` the IDs.

The specification and the exchange interfaces say *support* for a mesh, *site*
for a node and *instance* for a stored shape. This page uses those words where
it describes the file or the exchange interface.

Gamut 3.0.0 is the first release that reads `gamut/2`. Every later 3.x release
reads the files of all versions before it, and later major releases do so for
at least two years after the last release that writes a version. An older
release can meet a newer file. It refuses the file and names the version it
needs. `gamut repack` can [make a copy](../../docs/concepts/formats.md#files-for-gamut-30)
that Gamut 3.0 opens.

Files that earlier development builds marked `gamut-draft/2`
are refused. Ask the producer to write them again.

Start with the observation. A run can give one pressure, a spectrum at
several frequencies and temperatures on two conductors. These belong in
one row if they describe the same observation. Give each solver run its
own row if the runs are alternatives. A group label can link the runs
for one design.

| What you have | How to store it |
|---|---|
| One value per run | A scalar quantity with units |
| A spectrum or an ordered list of components | An array with a frequency or label axis |
| Values on points or cells | A field that names its mesh |
| Two fields on different grids | Two meshes in the same row |
| A shared reference area | A study constant, which a coefficient names in `"reference_values"` |
| A force, or a mesh in axes of its own | A vector or a mesh that names a frame |

A **mesh** has points and their positions, and cells that connect them.
Leave out how it varies when it is the same in every row. Declare
`"varies": "points"` when the same points move, and `"mesh"` when the points can
change too. When a model computes the positions, or they were measured with
an uncertainty, make the points of the mesh
[a quantity](../../docs/guide/exchange.md#ask-a-model-for-a-prediction).
Matching array lengths alone say nothing about which points
correspond. An explicit correspondence pairs point IDs on two meshes.

A **frame** is a named set of right-handed axes. A vector, a coefficient or a
mesh names the frame that it is given in, and a frame can say how it lies in another one, row by
row. The library checks that the axes are possible and returns every number as it was
given. [Frames](../../docs/guide/13-frames.md) has examples, and
[section 2.11](SPEC.md#211-frames-31) the rules.

A **result** can name the quantity it describes. For a quantile, record
the probability. For a derivative, name the input that varies. If a
floating-point result is missing, store a NaN and a
[reason](#fixed-axes-and-missing-values).

A **model contract** describes the inputs, results and application data.
You can inspect it without running the model. A model contract can take
fields on meshes that do not vary, and compute a shape or take one as fields. The [duct example](examples/README.md#run-the-duct-receiver-in-five-languages)
follows two rows through a request. Here is one of them.

![For row 12, Gamut checks the study against the model contract. The application computes heat flux of 249 W per square meter. A new prediction records both source revisions.](duct.png)

Gamut compares declared units exactly. The application decides whether
to convert values, accept inputs outside the model bounds or decline
the request. A saved prediction reports which sources the producer
declared. That record alone cannot establish how the numbers were
calculated.

For a study in any of the five languages, start with [your first file](../../docs/first-file.md).

## Quickstart

You need Python 3.11 or later and a checkout of this repository for the
example files. In an activated virtual environment, install the package.

```bash
python -m pip install "bijective-gamut>=3.0.0"
```

The package brings its own compiled core, so this needs no compiler. To
build it from the checkout instead, see the
[installation guide](../../docs/install.md) and the
[build requirements](../../CONTRIBUTING.md).

Then, at the repository root, run the quickstart.

```bash
python formats/gamut2/examples/quickstart.py
```

The [quickstart](examples/quickstart.py) writes three scalar observations
without a mesh, reopens the file and reads the IDs, values and units
back unchanged.

```text
Study 'observations.nc' (gamut/2)
  rows      3, IDs 7, 9007199254740993, 12
  results   inlet_pressure  kPa  one per row
  row 7: inlet_pressure 101.3 kPa
  row 9007199254740993: inlet_pressure 99.8 kPa
  row 12: inlet_pressure 100.4 kPa
read back exactly
```

The file goes to a temporary directory that is removed afterwards. With
`--out DIR` it is kept in `DIR`, a new directory the example creates. An
existing directory is refused. The short examples on this page all work like
this, and need Gamut 3.1. To run them with a core that you built from the
checkout, give its path as the first argument.

### Use the library from C or C++

You need a C++17 compiler, CMake 3.16 or later and HDF5 1.14 or later.
Build the core and the example programs with CMake.

```bash
cmake -S . -B build -DHDF5_ROOT=/path/to/hdf5
cmake --build build -j2
```

The programs on this page are then in `build/`. To use the library from
another project, install this build into a separate directory with
`cmake --install build --prefix /path/to/prefix`. The native install
includes `gamut/exchange.h`, `gamut/exchange.hpp` and
`bin/exchange_migrate` even when built with `GAMUT_BUILD_TESTS=OFF`.
Set `CMAKE_PREFIX_PATH` to the prefix.

```cmake
find_package(gamut 3.0 REQUIRED)
target_link_libraries(my_reader PRIVATE gamut::gamut)
```

Use headers and a core from the same build. Include `<gamut/exchange.h>`
from C or `<gamut/exchange.hpp>` from C++17.

The [C++ receiver](examples/receiver.cpp) first creates a study and a
contract. It then opens both as a recipient, requests two rows, computes
the answer in the application and reads back the prediction. Give it a
new directory.

```bash
build/exchange_receiver duct-out
```

The last four lines show the result and its sources.

```text
prediction duct-flux revision 1, rows in the requested order
  row 12: heat_flux 249 W m-2
  row 9007199254740993: heat_flux 108 W m-2
  claims model duct-model revision 1, query duct-runs revision 1
```

The second ID is one above 2⁵³. Keep it as an integer throughout.

### Use the same contract from Python

The [Python receiver](examples/receiver.py) writes the same three files
and checks the same two rows with the installed package. Use a new
directory for each run.

```bash
python formats/gamut2/examples/receiver.py python-out
```

Use `from gamut import exchange`. Open the study with
`exchange.open_study` and the model with `exchange.open_contract`.
After you prepare a request, you can close both files. The request owns
its inputs. The application chooses which operations it understands,
computes the answers and checks for a notice on publication.

## Which reader opens this file?

Use [identify.c](examples/identify.c) when a collaborator sends a file.
The file name and the version of the installed library cannot tell which
reader to call. Try the study from the quickstart and a model that takes
three wall temperatures per run. Choose a new directory for the files.

```bash
python formats/gamut2/examples/quickstart.py --out incoming
build/exchange_model_inputs incoming/duct.nc
build/exchange_identify incoming/observations.nc
build/exchange_identify incoming/duct.nc
```

The last two commands print

```text
gamut/2 study or prediction. Use gamut_exchange_open.
Contents unchecked. File marking not shown.
gamut/2 model contract. Use gamut_exchange_open_contract.
Contents unchecked. File marking not shown.
```

`gamut_exchange_identify` reads the root declarations. Check the selected
reader's return value before using the file. A study can declare the
expected layout and still have a quantity with the wrong shape. For a
`gamut/1` file, use `gamut_validate` for a full report. If identification
fails, check the reported rule before asking the sender for a new file.
For a study, call `gamut_exchange_attribution_view` after opening to check
whether the producer declared a prediction. Its absence cannot establish
that the values were measured. A model declaration says nothing about
which evaluators are installed.

## Where is the distribution statement?

In Python, read `study.describe().portion_marking` for the producer's
whole-file statement.
An absent statement tells you nothing about permission to share a file.
Gamut records the text. Your application decides how to handle the file.

[notes.py](examples/notes.py) records a second kind of marking, the stripe
on a probe, alongside its serial number and gain.

```bash
python formats/gamut2/examples/notes.py
```

```text
Distribution: Example data for the design team
Probe 9007199254740993 (blue stripe), gain 0.125
```

`study.notes["marking"]` gives the stripe. These public notes hold
text, int64 or float64. Keep measurements with units in quantities.
Opening a marked file of either format gives a notice, once per file and
process. In C, read the text under the key `marking`.

| `gamut/2` file | Where to read the distribution statement in C |
|---|---|
| Study or prediction | `gamut_exchange_get_text` on the study |
| Model contract | `gamut_exchange_get_text` on `view->layout` |

A contract keeps the statement and notes on the layout. Its identity
belongs to the model. Read `view->file_id` and `view->revision`.

## How much precision did the solver report?

In [precision.py](examples/precision.py), two solvers report identical
pressures. Only the inlet solver reports rounding its results.

```bash
python formats/gamut2/examples/precision.py
```

```text
inlet (kPa), float64, 2 fraction bits declared
outlet (kPa), float64, no declaration
```

Read the storage type from `study.describe(name).dtype` and, on a study of
`gamut.exchange`, the producer's BitRound declaration from
`study.round_bits(name)`. A missing declaration says
nothing about the precision of the measurements. On a new study of `gamut.exchange`,
`study.set_round_bits("inlet", 2)` records the solver's statement.
It leaves every value unchanged. Pass `None` to clear the statement.

## Find the last observation in the test run

The last row in a file need not be the last observation. In
[runs.py](examples/runs.py), two runs are interleaved and the times
arrive out of order. Read the split by the names of its categories, check that each run is wholly in one partition, then
select the latest time in the held-out run.

```bash
python formats/gamut2/examples/runs.py
```

```text
Example study
Run B, row 8, 1.5 s
Pressure 94 Pa (float32)
```

The file supplies the split and group declarations. The example checks
the partition and chooses a row. Use `--out NEW_DIR` to keep the file.

## Which runs exceed a force limit?

Two columns give a 95th percentile in newtons. The name `force_p95`
suggests the right answer, but its declaration says it describes
`load_cell`. The column that describes `force` is `channel_7`.

[limits.py](examples/limits.py) looks up the target, statistic and
probability. It requires one match, checks the units and reads the
limit once for the whole study. A value equal to the limit passes.

```bash
python formats/gamut2/examples/limits.py
```

```text
Row 8, channel_7 = 124 N exceeds 120 N
```

The producer supplied both percentiles. The application chooses the
comparison and checks that every row has a value.

## Fixed axes and missing values

```bash
python formats/gamut2/examples/vibration.py
```

[vibration.py](examples/vibration.py) writes a made-up bench study
without a mesh. Each row holds a drive force in N along two directions
and the displacement in mm at three frequencies.

| Quantity | Dimensions in file order | Shape |
|---|---|---|
| `drive` | row, direction | 2 × 2 |
| `response` | row, frequency, direction | 2 × 3 × 2 |

**What was the lateral displacement at 20 Hz for rows 42 and 11?**
Find 20 among the values of the axis `frequency` and `lateral` among those of
`direction`. The example uses those positions in the array of the two rows.

![At 20 Hz, the lateral displacement is withheld for row 11 and zero for row 42. The result shows row 42 first.](selection.png)

```text
row 42: 0.00 mm
row 11: no value, withheld
```

Look at `study.reasons(name)` before using a number that is NaN. The reason
is empty where a value is there. [Missing values](../../docs/guide/12-missing-values.md)
explains the five words. The exchange interface gives a code: 0 means
present, 1 not observed, 2 failed, 3 withheld, 4 unspecified and 5 not
applicable. A present value can come from a measurement,
a simulation or another source. The example also tries a response with one
frequency missing from its shape, which is refused.

Add `--out vibration-out` to keep `vibration-out/vibration.nc`.
The file contains the coordinates, labels, units and missing reasons
needed to repeat the query.

## Where was the hottest probe?

In [probes.py](examples/probes.py), one row holds two fields. Pressure
taps have a distance along a duct. Temperature probes have positions in
space. Both sets use IDs 4 and 8. To locate the highest temperature, read
the mesh named by `describe("temperature")` and take the point at the same
position in its array.

```bash
python formats/gamut2/examples/probes.py
```

```text
Probe 8 at [0.0, 0.0, 1.0] m measured 324 K
Tap 4 at 0.15 m measured 105 Pa
Tap 8 at 0.5 m measured 90 Pa
```

The file gives no correspondence between probe 8 and tap 8.

## What pressure did each corner measure?

In [cells.py](examples/cells.py), a triangle and a quadrilateral share
an edge. Pressure is measured at five points. The two shared corners
each have one reading.

```bash
python formats/gamut2/examples/cells.py
```

```text
Cell 10, nodes [20, 50, 30] measured [92.0, 95.0, 93.0] Pa
Cell 11, nodes [10, 20, 30, 40] measured [91.0, 92.0, 93.0, 94.0] Pa
```

The cells of a mesh name their corners by position, so
`mesh.cell_connectivity` picks both the pressures and the `point_ids`. Point 20
comes second in the array and first in the triangle. Cell 10 and point 10 have
separate IDs and the triangle does not use point 10.

## Does ID 10 refer to a corner or a face?

[face_flux.py](examples/face_flux.py) measures pressure at four corners
and heat flux on four triangular faces. Both arrays have shape `(1, 4)`.
Both lists of IDs include 10.

```bash
python formats/gamut2/examples/face_flux.py
```

```text
pressure at a node, ID 10 measured 42.0 Pa
heat_flux at a cell, ID 10 measured 21.0 W/m2
```

Read `study.describe(name).at`. For `node`, pair the values with
`mesh.point_ids`. For `cell`, pair them with `mesh.cell_ids`. Point 10 is third
in its list. Face 10 is first in its own.

## Which edge is the inlet?

[regions.py](examples/regions.py) starts with an empty study. Its
rectangular boundary has four points and four line cells. The producer
labels the cells by patch and the points by vertex ID.

```bash
python formats/gamut2/examples/regions.py
```

```text
0 runs recorded
Inlet edge 70 joins vertices 302 and 301
```

`study.values("patch")` gives the name of the patch of each cell, and the inlet
is cell 70. Follow its corners into `study.values("vertex")`. This label has
no categories, so its values are the vertex IDs themselves.

## Which field gives the y component of velocity?

The solver gives both components of `velocity`, and the probe only the one
along y. [components.py](examples/components.py) looks up the field for y in
each study.

```bash
python formats/gamut2/examples/components.py
```

```text
probe: velocity_y = [-1.0, 3.0] m/s
The probe did not report the x component.
solver: velocity_y = [-1.0, 3.0] m/s
speed: [4.12, 5.83]
```

`study.describe("velocity").components` lists the fields of a vector, and
`describe(field).component` says which direction each has, also where another
producer chose other names. The probe gives too little information to calculate
speed. Its missing direction has no implied value.

## What inputs does the model expect?

The duct model takes a speed and three wall temperatures per run. Its
output key `flux` supplies the result `heat_flux`. You can inspect this
contract without the producer's software or any sample runs. This
example creates a new model file, closes it and reads it back.

```bash
build/exchange_model_inputs duct.nc
```

```text
wall takes 3 temperatures per run, each from 280 to 500 K.
```

[model_inputs.c](examples/model_inputs.c) uses the same declarations as
the first study. It adds an index axis named `station` and sets the
temperature limits on `wall`. It then names the inputs in order, binds
the output and creates the model. Choose a new path for each run.

| In the file | What a recipient can tell |
|---|---|
| `speed` with shape `[0]` | One speed per run in m/s |
| `wall` with shape `[0, 3]` | Three temperatures per run in K, in station order |
| `heat_flux` with shape `[0]` | One heat flux per run in W m⁻² |
| `cooling` with type `example.duct/1` | Which operation supplies the result |

The zero means the file contains no observations. A profile with one
station would keep shape `[0, 1]`. The operator stores no parameters
here. Other operations can store typed arrays and dictionaries. Their
internal order need not match the public input order.

Open with `gamut_exchange_open_contract`. The view from
`gamut_exchange_contract_view` stays valid until you release the model.
Its layout answers ordinary quantity and axis queries. The model owns the
identity. Pass the entire view to `gamut_exchange_create_contract` to
make a copy. No evaluator is needed for any of these steps.

## A field and a profile in one operation

A duct model needs three inlet temperatures, three wall temperatures
and one flow speed. It returns three outlet temperatures and a heat flux.
The three lists have the same length. Which values go where?

[boundary_model.c](examples/boundary_model.c) writes the declarations,
opens the file and follows the two fields to their sites. Choose a new
file name.

```bash
build/exchange_boundary_model boundary.nc
```

```text
T_in on inlet sites 9007199254740993, 7, 31
T_out on outlet sites 81, 14, 62
```

| Quantity | What one run requires or supplies |
|---|---|
| `T_in` | One temperature in K at each inlet site, in stored site order |
| `wall` | One temperature from 280 to 500 K at each station along the duct, at 0.25, 1 and 1.75 m |
| `speed` | One speed from 1 to 50 m/s |
| `T_out` | One temperature in K at each outlet site |
| `heat_flux` | One heat flux in W m⁻² |

Read the operation's `inputs` in order. Here they are `T_in`, `wall` and
`speed`. Read each `results` name with its matching `outputs` key. Here
`T_out` maps to `temperature` and `heat_flux` to `flux`. A field can be
an operation input even though it has no row parameter role. Look up its
support by name. A profile uses an axis instead.

The operation stores an integer `order` and three `calibration` bytes.
Their meaning belongs to the application. All byte values from 0 to
255 are data.

The same [request interface](SPEC.md#8-predictions) accepts one field
or a mixture of fields, arrays, scalars and categorical inputs. A field
can use the sites or cells of a support. To prepare a prediction,
select row IDs with `gamut_exchange_prepare_request`. Read the selected
inputs and expected answers through `gamut_exchange_request_view`.
After computing each result, pass its actual units, ordered dimensions,
IDs and values to `gamut_exchange_publish_prediction`. A refusal leaves
the request available for correction.

## Two coupled supports

![Two grids highlight local site 73 at different positions, on the far left of the first grid and near the right edge of the second.](sites.png)

*In case 42, site 73 reads 302.29 K on the left and 301.22 K on the right.
The same site ID can refer to different places.*

The left support has 9 x 13 sites on [0, 1] x [0, 1], the right 13 x 9 on
[1, 2] x [0, 1], and each numbers its sites 10 to 126. Ten cases give
temperatures in K from a manufactured formula, so every answer has an
exact reference for the exchange test.

```bash
lib=$(python -c "import gamut; print(gamut.library_path())")
python formats/gamut2/examples/coupled.py "$lib" build/exchange_evaluate_model
```

[coupled.py](examples/coupled.py) writes seven cases, fits a model from
`T_left` to `T_right` with NumPy and saves it. The three remaining cases
arrive in a batch with each support shuffled independently. The core
matches sites by ID and publishes revision 2. The example checks every
reading against the original locations.

```text
  ok: 117 x 117 weights, centered input rank 4
  ok: revision 2 published, 3 rows added
  ok: site IDs, points and both fields unchanged, by site ID
```

The rank describes the seven training inputs after subtracting 300 K.
The [C program](examples/evaluate_model.c) asks for rows 85, 42 and 11.

| Step | Gamut | Application |
|---|---|---|
| Inspect | Reads the operator type, data, units and support geometry | Decides whether it understands the model |
| Prepare | Checks source revisions, marking, units, geometry and input completeness | Chooses the row IDs and their order |
| Compute | Keeps a snapshot of the requested inputs and expected output layout | Decodes the model and computes the requested outputs |
| Write | Checks field and support names, row IDs, site IDs and values, then publishes a new study | Supplies the answers and declares their source |

Python checks the predicted field against the manufactured equation.
Both supports have 117 sites. Before comparing temperatures it checks
that the output has the right grid's units, ordered site IDs and points.

```text
  ok: all 351 values within 1e-7 K of the exact field
  ok: refused by rule P2, nothing written
```

The second query gives degrees Celsius where the model requires kelvin.
Gamut refuses it during preparation. Six more contracts open successfully.
The C program declines an unfamiliar operator, truncated coefficients,
a table of the right length with the wrong dimensions, reversed field
bindings, a different output key and units the evaluator does not
understand. None produces a prediction.

Add `--out coupled-out` to keep the files. The C program then runs on them
directly, here for the held-out rows 11 and 85.

```bash
build/exchange_evaluate_model coupled-out/model.nc coupled-out/study-r2.nc \
  coupled-out/rows-11-85.nc rows-11-85 1 11 85
```

Its arguments are the model, the query, a new result path, the result's
`file_id` and revision, and one or more row IDs. It exits 0 when the
prediction is published and read back, 1 when nothing is published, 2 on
a usage error, and 3 when the prediction is published but cannot be read
back or lacks its attribution. With exit 3 it prints no result.

## Moving supports

**Which cases used the bent beam, and how hot was its tip?**

```bash
python formats/gamut2/examples/moving_grid.py
```

[moving_grid.py](examples/moving_grid.py) records three cases on
the same two line cells. Site 20 is always the tip. The beam has
two shapes, so only two sets of positions are stored.

```text
Case 31, bent beam, tip at y = 0.3 m, 312 K
Case 52, straight beam, tip at y = 0.0 m, 308 K
Case 84, bent beam, tip at y = 0.3 m, 315 K
```

![The same tip, site 20, reads 312 K and 315 K in bent cases 31 and 84, and 308 K in straight case 52.](beam.png)

To find the tip in a row, read `mesh = study.mesh("beam", row=row)` and the
position of 20 in `mesh.point_ids`. That position gives the height in
`mesh.points` and the temperature in `mesh.point_data["temperature"]`.
Cases 31 and 84 share a tip height of 0.3 m and have different temperatures.

`group="shape"` says that the beam has one shape for each category of the label
`shape`. Without a group, `shape_of_row` says which shape each row has. A shape
ID has meaning only within its mesh.

Declare `"varies": "points"` when a point keeps its identity. If a solver
remeshes and the same local number can name another point, declare
`"varies": "mesh"`.

## Changing supports

**Which wall and probe samples belong to row 42?**

```bash
python formats/gamut2/examples/moving.py "$lib"
```

`lib` is the path of the core, as above. [moving.py](examples/moving.py) uses the
exchange interface, since it adds a row to a study. It writes a made-up study, `moving-r1.nc`,
with rows 11, 42 and 85. Each row selects one set of wall sites for
temperature in K and one set of probes for pressure in kPa. Each set is
an **instance**. The example asks for rows 42 and 11, in that order.

```text
  wall row 42: instance 3, sites 1 2 3, T_wall 310.00 310.50 311.00 K
  wall row 11: instance 7, sites 1 2, T_wall 300.00 301.00 K
  probes row 42: instance 9, sites 20, p_probes 99.50 kPa
  probes row 11: instance 4, sites 10 11 12, p_probes 101.00 101.50 102.00 kPa
  ok: revision 1: row 42, wall site 2 at (0.5, 0) reads 310.50 K
```

Read a field together with its row boundaries. This call checks that
`T_wall` belongs to `wall`. Positions count sites, starting at zero.

```python
rows = np.array([42, 11], dtype=np.int64)
wall = study.changing_block("T_wall", "wall", rows)
start, stop = wall.row_offsets[:2]
temperatures = wall.values[start:stop]  # 310.0, 310.5, 311.0 K
```

The first row in this request occupies samples 0 through 2. Its
instance ID is `wall.instance_ids[0]`. To locate a particular site,
find that instance in `study.catalog("wall")` as
[`by_row`](examples/moving.py) does. The values and their reasons
follow site order within the instance.

Each box shows the row ID at one position in the stored field.

![Each field drawn as seven boxes labeled by the row each sample belongs to: the wall reads 11, 11, 42, 42, 42, 85, 85 and the probes 11, 11, 11, 42, 85, 85, 85, with the boxes of row 42 highlighted.](changing.png)

| Support | Instance IDs | Geometry offsets | Selectors | Row offsets |
|---|---|---|---|---|
| `wall` | 7, 3 | 0, 2, 5 | 0, 1, 0 | 0, 2, 5, 7 |
| `probes` | 4, 9 | 0, 3, 4 | 0, 1, 0 | 0, 3, 4, 7 |

The **selector** is a catalog position, starting at zero. Position 1
selects instance 3 of `wall` and instance 9 of `probes`. Row 85 reuses
the geometry of row 11 and has its own values. Geometry offsets locate
sites in the catalog. Row offsets locate values in the field. Check
the instance ID and point when comparing a site across observations.

The example then adds row 97 as revision 2, `moving-r2.nc`. Its batch
lists a new wall instance 5 beside instance 3, and the probe instances in
the other order with the sites of instance 4 listed as 12, 10, 11. The
revision keeps the base's catalog order and appends instance 5. It finds
each batch selector's instance by ID and moves values with their site IDs.

```text
  ok: catalogs wall 7 3 5 and probes 4 9, the base's order kept
  probes row 97: instance 4, sites 10 11 12, p_probes 97.00 97.50 98.00 kPa
  ok: row 97, probes site 12 at (0.8, 0.5) reads 98.00 kPa
```

Rows 42 and 11 then read back as in revision 1. Add `--out moving-out`
to keep `moving-r1.nc` and `moving-r2.nc` in `moving-out`. A changing
support has no correspondences, models or predictions, and its sample
dimension takes no span.

### Reading cell data after remeshing

**What pressure did each case report in the cell next to the outlet?**

```bash
python formats/gamut2/examples/remeshing.py
```

[remeshing.py](examples/remeshing.py) divides a two-meter pipe into one
or two cells. Node 2 lies at the outlet on the coarse grid and halfway
along the fine grid. To find the outlet cell, look up the `end` label
within the grid selected by the case.

```text
Case 84, fine grid, cell 9, 106 kPa
Case 52, coarse grid, cell 4, 101 kPa
Case 31, fine grid, cell 9, 103 kPa
```

![The fine grid has cells 4 and 9. Case 31 reports 108 and 103 kPa, case 84 reports 114 and 106 kPa. Case 52 has a single coarse cell 4 at 101 kPa. Blue marks the outlet cell, 9 on the fine grid and 4 on the coarse grid.](pipe.png)

The file stores two grids for three cases, since the cases name their shape
with `shape_id`. `study.mesh("pipe", row_id=84)` gives the grid of a case with
its pressures and labels in `cell_data`, in the order of its cells. Cases
84 and 31 have the same grid and report 106 and 103 kPa at the outlet.

Each grid has its own cell IDs. A cell number alone cannot tell
you which part of the pipe a reading describes.

## Exchanging a study with netCDF

A netCDF-4 producer can write a `gamut/2` study directly. See the
[small producer and round trip](tests/netcdf_interop.py). It writes
two rows and two wall sites. Those dimensions have the same length,
so only their names and order distinguish which pressure belongs where.

Use fixed dimensions and contiguous variables without filters, scale
factors, offsets or fill attributes. With Python's `netCDF4`, use
`f.marking = text.encode("utf-8")` to store non-ASCII text as fixed bytes.
A Unicode string can select the unsupported variable-length type instead.
`gamut repack` lifts these restrictions. It reads a file with
compression, unlimited dimensions or variable-length text, checks every value
and writes it as Gamut stores it. Leave netCDF's fill mode on, so that a value
that was never written shows.
Read raw values with `f.set_auto_maskandscale(False)` and use the reason
plane to distinguish missing values. Keep IDs as integers.

With Python 3.11 or later, NumPy, h5py and netCDF4 installed, the build
adds `exchange_netcdf_interop` to the tests below. It asks the core to
copy the file and reads the copy with netCDF. It also checks refusals
when a second declaration disagrees with the attached scales.
See [the encodings](SPEC.md#31-reading-a-netcdf-writers-file).

## Running the examples as tests

The Python examples and a test of the exchange interface
([glue_test.py](examples/glue_test.py))
run as tests when CMake finds Python 3.11 or later with NumPy.
`vibration.py` and `moving.py` also run under `python -O`, since their
checks do not use `assert`. With h5py, CMake runs separate
[migration checks](tests/migration.py) for tables, point sets, models and
meshes with cells. Run `ctest -R migration` in the build directory for all four.

```bash
(cd build && ctest -R exchange_)
```

With `-DGAMUT_SANITIZE=ON`, preload the platform's sanitizer runtime
when starting Python so it is active before Python opens the library.
If you use a launcher for this, pass its absolute path to CMake as
`Python3_EXECUTABLE`. CTest also supplies that path through
`GAMUT_TEST_PYTHON` to both the Python receiver and `received.py`.

## Concepts

**Versions.** `gamut/2` and `gamut/1` are separate formats. `gamut.open`
reads both. To carry a `gamut/1` file forward, use
the [migration tool](#check-a-legacy-study-or-model). Files that earlier
development builds marked `gamut-draft/2` are refused. A file's `revision` numbers
its own lineage. Each application versions its own operator types and
data.

**One case or two?** Keep readings in one row when their pairing is
part of the observation. Use separate rows for independent runs from
alternative solvers when the quantities and supports agree. Each row
must have every quantity. Use separate studies for different layouts
and state explicitly how to join them.

**IDs.** Row IDs are exact nonnegative int64 values, also above 2⁵³. A revision never
renumbers them, and rows are told apart by ID, never by their values. Site
IDs are unique within a fixed or moving support, or within one
instance of a changing support. Only an explicit correspondence relates
sites across supports. Both ends must have stable site IDs.

**Positions.** In the exchange interface, pass points as `[sites, dimensions]`, including `[sites, 1]`
for a line and `[0, 3]` for an empty set in space. For moving sites
pass `[instances, sites, dimensions]`. Every instance of one support
has the same coordinate width. In C, query
`gamut_exchange_support_dimensions` on a study or a contract layout
and use `gamut_exchange_moving_support` for a moving grid or the
`_nd` calls for other kinds. The original calls take two
coordinates per site and refuse other counts.

**Dimensions.** Start with `[row]` for a scalar or array, `[row, site]` for
a node field on stable sites or `[row, cell]` for a field on shared cells.
Changing supports start with `[sample]` for a node field and
`[cell_sample]` for a cell field. Append any fixed axes in declared order. A
constant has no dimensions.

| Values | Write | Read |
|---|---|---|
| Per row | `add_quantity(name, units, values)` | `values(name)` |
| At the points of a mesh | the same with `mesh=` | `values(name)`, or `mesh(row=...).point_data` |
| In its cells | the same with `mesh=` and `at="cell"` | `values(name)`, or `mesh(row=...).cell_data` |
| Where each row has its own mesh | one part per row | one row at a time |

The exchange interface has a call for each kind of support beside these:
`block`, `cell_block`, `changing_block` and `changing_cell_block`, which take
row IDs.

All of them return float32, float64 and int64 values in their stored type.
In the exchange interface, the `quantity` shortcut reads float64 scalars and dense node fields
without trailing axes. Reason codes use uint8 and have the same shape
as the values. Supply plain native `numpy.ndarray` arrays.
Each must be C-contiguous and of exactly the shape
the core reports. Those calls never convert, flatten or broadcast them.
They reject array subclasses because reading a masked array's raw buffer
would silently discard its mask. Reason codes go in their own array
instead. Shape cannot catch everything. Both supports in `coupled.py`
have 117 sites, so transposed weights would have the right shape. Two
fixed axes of equal length can hide a similar mistake in the numbers.
The reader checks declared axes against stored scales. A producer that
transposes the values alone can still write a plausible answer.
`coupled.py` transposes the least-squares result into stored order and
folds the 300 K centering back into the bias itself.

**Missing values.** A missing value is NaN beside a nonzero reason code.
A file with NaN and code 0, or with a number and a nonzero code, is refused.
`gamut.create` stores a NaN without a reason with code 4 and says so. The
calls that Gamut 3.0 had refuse it. The code describes that one value.
Gamut does not fill, interpolate or skip missing values.
A model is evaluated only for rows whose inputs are all present.

**Blocks.** In the exchange interface, a block read selects rows by exact ID in the caller's order.
Each named span restricts one other dimension by position. Omitted
dimensions are read in full. On a changing support a block takes whole
rows in the requested order. The same read returns the field values,
missing reasons, instance IDs and row offsets. From a file of version 3.1
the core reads only what the block needs.

**Writing in parts.** In Python, `add_quantity` takes a generator of parts
([large studies](../../docs/guide/large-studies.md)). A C producer can supply a
quantity a few values at a time. Begin with its shape, write consecutive blocks and finish
after the last value. If a block fails, correct it and retry at the same
position. The study cannot be published with a quantity pending.
The core holds the complete array in memory, unless the study is written by
column.
[Supplying a quantity in parts](SPEC.md#28-supplying-a-quantity-in-parts)
gives the calls and the coverage checks.

**Adding rows.** A revision combines a base study with a batch, a
study holding only the new rows. It keeps the base's `file_id`, or makes one
if the base has none. The batch has no note, keyed note or description that differs
from the base's, unless the call gives the keyed notes of the revision. Repeat the base's
marking, supports, quantities, correspondences and generalization group.
Row labels use the same declarations and supply codes for the new rows.
Fixed axes
must match in name, kind, units and order, including every coordinate
or label.

The batch may list sites, cells and correspondence pairs in any order.
Repeat each mesh label with the same declaration and the same code at
each site or cell ID. Each cell must have the same type and the same
sequence of site IDs. Swapping two corners changes the cell and stops
the revision. Moving and changing supports keep the base catalog
and append new instances in batch order. A shared instance must have
the same positions by site ID, even if the site order differs.
For changing supports, compare cells and mesh labels within each shared
instance and append the cells and labels of new instances. Both kinds of
catalog keep their group link, if present. A model request requires
the support of an input field to match the model, including site
order, the positions of a fixed support and any cells (rule P2).

**Units.** The core checks the syntax and compares unit strings exactly.
The application owns any conversion, including the new values and units.

**Writing files.** The core stages every new study, revision, model and
prediction beside its destination. It reads the file back, checks it and
flushes it before publishing it in one step on a supported local filesystem.
An existing destination stays intact.

The C call returns zero on success. A revision also reports the added row
count. Check for a cleanup notice even on success. The Python examples
return and print these notices. If a process stops mid-write, a staging
file may remain. Inspect the destination before retrying.
[Publication guarantees](SPEC.md#63-publication) gives the filesystem limits.

**Declarations and evidence.** Names, units, correspondences and a
prediction's attribution are the producer's declarations. Structural checks
cannot establish the truth of those claims. A model does not
record which rows trained it. A query may also hold data that looks like
the model's output. Gamut checks that field as part of the study.
It never uses the field to compute or assess a prediction. Inspection reads what a file declares.
Assessment compares values with an independent reference, after checking
the support's geometry, units and ordered site IDs. The checks in
`coupled.py` are evidence for this manufactured case only.

**Markings.** A marking is free text set by the producer. It is carried
byte for byte into revisions, models and predictions. The batch must match
the base and the query must match the model. The library gives it no meaning.
In the coupled study examples, names, markings and messages from a file
are printed with every byte outside printable ASCII, and backslash, shown
as `\xNN`.

**Application data.** The operator type is an identifier. Gamut never
uses it as a module, library or command to load. The application chooses
which types to accept and checks its own data before use. Give each
operation its inputs, the results it supplies, the output key of each
result and a dictionary of application data. A recipient can inspect
the bindings and data through `gamut_exchange_contract_view`.

Only the two coupled example programs define `example.affine/1`.
Their `coefficients` entry is a uint8 array. It starts
with two little-endian unsigned 64-bit integers, output and input site
counts. The rest is little-endian binary64, first a row-major matrix
`[output site, input site]`, then one bias per output site. The C program
checks the extents and byte length and computes one matrix product plus
the bias per row. A different application can store its own representation
without changing Gamut. Document the encoding and evaluator alongside a
model you intend to share.

**File handling.** Files of version 3.0 are read whole, within the limits of
the spec. A study of version 3.1 can be read a part at a time
([large studies](../../docs/guide/large-studies.md)).
HDF5 itself can hang on a damaged file. Open files from others in a
separate process, as [security](../../docs/security.md) describes. Treat
model bytes as untrusted data in your application.

## Check a legacy study or model

The native build includes [exchange_migrate](tools/migrate.cpp). Use it to
find out what a `gamut/1` file would lose. Inspection reads the file without
changing it. An ordinary open never upgrades a file.

Try a table with two scalar results. After the quickstart and the CMake
build, run all three blocks in one shell from the repository root. The
first block prints the path to a new temporary directory for the study
and its reports.

```bash
work=$(mktemp -d)
echo "$work"
python - "$work/loads.gamut" <<'PY'
import sys
import gamut

with gamut.create(sys.argv[1], writer="load test",
                  scalars={"lift": "N", "drag": "N"},
                  portion_marking="Example study") as study:
    study.add_run({"lift": 12.5, "drag": 1.2})
    study.add_run({"lift": 14.0, "drag": 1.8})
PY
build/exchange_migrate inspect "$work/loads.gamut"
```

Read each line as a status, a path, an attribute name (blank for the
object itself) and an explanation. Fields are separated by tabs. The
program escapes `%` and bytes outside printable ASCII as `%HH`. Names
can include private paths. Treat the report, receipt and diagnostic
output with the same care as the file.

| Status | Example | Meaning |
|---|---|---|
| `preserved` | `/lift` | Same name, values, units and row order |
| `mapped` | `/lift` attribute `role` | The `gamut/2` file declares a scalar quantity |
| `source` | Root attribute `file_id` | Retained with the original and listed in the receipt |
| `blocked` | `/private` | No `gamut/2` file is written |

Tables can mix float32 and float64 scalar results. Each column keeps its
precision, even in an empty table. A legacy result NaN means missing.
The new file carries that NaN with code 4 because the old format gives no
per-value cause. A run marked `failed` keeps its label, including any
other results the run did produce.

A result can also carry a [BitRound declaration](SPEC.md#256-declared-precision).
The migration reads `_QuantizeBitRoundNumberOfSignificantBits` as a
signed scalar, checks the count against the result type and stores it
as `gamut_round_bits`. Restore uses the original file to recover the
attribute's int32 or int64 width. Both steps preserve the stored values,
even when a sample has more fraction bits than the producer declared.

Check the inventory before using the data. A split across a group
(`W1`), an unconverged run (`W2`), a missing result (`W3`), a value
outside the declared domain (`W4`) or a repeated time in one run
(`W9`) can travel unchanged. The report names the warning on the
affected column. The application decides which observations to use.

Infinities and missing inputs are refused. `gamut/2` also excludes
the finite netCDF fill value
`9.969209968386869e+36` because readers can interpret it as missing.
The reader checks exact numeric types, row IDs and the limits of both
writers. A nonempty portion marking becomes the `gamut/2` marking byte
for byte. An empty marking means none.

Parameters and array inputs keep their roles, bounds, types and units.
Each array gets its own index axis, including arrays of length one. The
axis records position alone. Remove the reserved prefix from the
`gamut/1` dimension to get its name. For example, `wall` on
`gamut_wall_d1` uses `wall_d1` in both a model and a separately
transferred study. Other arrays of the same length get their own axes.
The `_d1` suffix leaves 125 bytes for the array name. A longer name or
a conflict with an existing name stops the transfer.

The optional CF coordinate list on a result must match the list the original
writer would regenerate. A scale for array positions or category codes
must have no stored values or custom fill. Bounds and quantile probabilities
must use little-endian IEEE float64.

Each row label keeps its code width, category order and role. A time
input names its run group when one was given. The study retains its
generalization group. Each source dictionary must have its label's
name. A table with any name other than ASCII letters, digits, `_`, `-`, `.`
and `+`, such as `k-omega SST`, `a/b` or `-5`, travels as a
[category table](SPEC.md#257-category-tables-31), which needs version 3.1.
A title, license, source
description and references can travel with the table.

Public notes in `/notes` retain each key and its text, int64 or float64
value within the [limits](SPEC.md#keyed-public-notes). Empty text
survives. An empty group, a nested object, a variable-length string or a
different numeric type blocks migration. A key called `marking` never
changes the distribution statement. Private records block migration.

A constant keeps one value, even with no runs. A standard deviation
or quantile keeps the name of the result it describes and any stated
method. A derivative names both the result and the scalar input. No
calculation or unit conversion takes place.

A point cloud or mesh becomes a support named `mesh`. Each point keeps
its one, two or three float64 coordinates and their units. Cells keep
their VTK types, offsets and ordered node references. Node and cell
fields retain their location and precision.

A shared mesh becomes a fixed support when its coordinates are fixed
and a moving support when they vary per run or per group. Site and cell
IDs are the original zero-based positions. A field on a single point
or cell keeps its shape `[rows, 1]`. Restoration must reproduce the
original `support_id`.

A changing mesh becomes a changing support. Number sites and cells
from zero within each instance. Grouped rows can share cells and labels
while keeping their own observations. For example, two rows using the
same five cells have five stored cell labels and ten pressure values.
The original writer requires consistent cell presence across instances.

For either catalog, each per-run instance ID is the original row ID.
Per group, the ID is the category code. The catalog
keeps the order in which the categories first occurred. For example,
codes `2, 2, 0, 1` give catalog IDs `2, 0, 1` and selectors
`0, 0, 1, 2`. Restoration checks all three against the original.

A node or cell label travels with its support, even in a file with
no runs. Migration keeps the signed codes and their stored width
(int32 or int64). A category table must have the label's name and at
least one entry. All entries keep their order, including unused ones.
A raw identifier stays a number. The ordinary legacy writer continues
to create int32 mesh labels.

For a vector field, each component keeps its vector name and direction
(`x`, `y` or `z`). A single component is enough. Both declarations must
be present. An axis on a coordinate derivative has a different meaning
and blocks migration.

A model with scalar, array or categorical inputs can become a
[model contract](SPEC.md#74-model-contracts). Its results can be
scalars or fields on a fixed mesh. Each
`/models/<id>` becomes an operation with that ID. For example, if
`fit` takes `alpha` then `mach`, pass them in that order even if a
stored table lists `mach` first. Look up a result's output key through
its binding. You can inspect or copy the file without installing the
original evaluator.

Use the same commands below with your model path. The new model starts
at revision 1 under the ID you supply. Its bounds, units, categories,
input order, output keys, descriptions, marking and stored parameters
must survive both steps. A parameterless operation keeps an empty
dictionary. The tool never computes a result or infers training data.

For example, a heat transfer model might return a temperature at each
node and a heat flow on each cell. The stored mesh locates those
results. Migration preserves the coordinates, cell connectivity and
result bindings. The mesh must have fixed float64 coordinates and
carry at least one field.

Migration stops if the model reads or computes coordinates, or the
model file carries mesh labels. It also stops at unsupported dictionary
encodings, explicit lineage (`trained_on` on a model or `evaluated_from`
on a study), private records, float32 coordinates, empty descriptive
fields or unknown attributes.

A nested field or label can have a name such as `notes` that the original
writer reserves. Inspection blocks it before a file is written.

For a scalar table the report checks each eligible column even when
another column or an attribute prevents migration. If private records
prevent a complete check, the report marks unchecked columns
as blocked and explains why. A file that fails legacy
validation gets the validation errors instead of a full inventory.

A successful inspection ends with the source byte count, SHA-256,
original file ID, writer and creation time. Choose an unused ID for the
new file. Keep the original and save the output of a successful lift.

```bash
build/exchange_migrate lift "$work/loads.gamut" "$work/loads.nc" \
  loads-study-1 > "$work/loads.tsv"
```

The receipt adds `target_id` and `target_bytes` for the new file. A study,
like a model, starts at revision 1 under the ID you supply.
Use the two lowercase digests as printed to restore a legacy copy.

```bash
source_hash=$(awk -F '\t' '$1 == "source_bytes" {print $3}' "$work/loads.tsv")
target_hash=$(awk -F '\t' '$1 == "target_bytes" {print $3}' "$work/loads.tsv")
build/exchange_migrate restore "$work/loads.gamut" "$work/loads.nc" \
  "$work/restored.gamut" "$source_hash" "$target_hash"
```

Restore checks both files against the receipt and the new file against
the source declarations and values. Even a change to the bits of a NaN
prevents restoration. Use the tool that made the receipt. Receipts from
earlier development builds used a different mapping. To transfer the
same source with this build, lift the original again under a new ID. A
restored file carries the source ID, writer and
creation time. The restored file has the same meaning and may have a
different byte layout. Both commands reopen and compare the staged file
before taking a new path. Keep inputs unchanged throughout each command.
The receipt checks bytes. It cannot establish who produced them.

Exit status 0 means success, 2 means a blocked source and 1 means a
command or I/O error. For a blocked source the command also says on
standard error how many items are blocked. Use a receipt only after a
successful command. Keep a fresh path for each report too, since shell
redirection can overwrite an existing file.

## Not available

Packages before 3.0 do not include `gamut/2`. `gamut-vtk` does not take its
files. In Python, `study.mesh(row=...).to_pyvista()` gives the mesh of a run.
It writes new files. In-place updates and automatic transfer of `gamut/1`
files are unavailable. A file from an
earlier development build is refused. Ask the producer for a model contract
and a new prediction.

Fields and mesh labels attach to sites or cells. Correspondences
require stable sites on fixed or moving supports. Model contracts can combine
scalars, arrays, categorical inputs and fields. Their supports are fixed or have
positions that are fields.
Applications supply the model implementation, site alignment, unit
conversions and any estimates for missing values.

For what version 1 offers, see the
[specification](../../SPEC.md), [meshes](../../docs/concepts/meshes.md),
[models](../../docs/guide/07-models.md),
[reading parts](../../docs/guide/08-reading-parts.md) and
[security](../../docs/security.md).

## Reference

- [SPEC.md](SPEC.md), the `gamut/2` format and its rules
- [include/gamut/exchange.h](include/gamut/exchange.h), the C interface
- [include/gamut/exchange.hpp](include/gamut/exchange.hpp), the C++17 interface
- [Examples](examples/README.md), including the same prediction in five languages
- [examples/model_inputs.c](examples/model_inputs.c), a model contract
- [examples/boundary_model.c](examples/boundary_model.c), fields and a profile
- [examples/evaluate_model.c](examples/evaluate_model.c), the C program
- [examples/exchange_ctypes.py](examples/exchange_ctypes.py), which loads the
  exchange interface of this checkout, and
  [examples/glue_test.py](examples/glue_test.py), its test
- [examples/quickstart.py](examples/quickstart.py),
  [examples/vibration.py](examples/vibration.py),
  [examples/coupled.py](examples/coupled.py),
  [examples/moving_grid.py](examples/moving_grid.py),
  [examples/remeshing.py](examples/remeshing.py) and
  [examples/moving.py](examples/moving.py), listed in
  [examples/README.md](examples/README.md)
- [Studies larger than memory](../../docs/guide/large-studies.md)
