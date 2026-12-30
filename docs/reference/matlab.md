# MATLAB

The toolbox, `Gamut.mltbx`, installs with no compiler
([installing](../install.md)). It brings the package `gamut`, for studies of both
formats, and `gamutexchange`, for what only `gamut/2` has. The calls are those of
Python in MATLAB's spelling: methods on a study object in camelCase, settings
by name, and declarations as structs. **Rows, nodes, cells and the points of the
cells are positions counted from 1.** `help gamut.create`, or
`help gamut.OpenStudy/values` for a method, says the same as this page in MATLAB.

The calls in short:

| To do this | Call |
|---|---|
| Write a study, run by run | `study = gamut.create(path, inputs=..., results=..., meshes=...)`, `study.addRun(values, mesh=...)`, `study.close()` |
| Write it a column at a time (`gamut/2`) | `gamut.create(path, format="gamut/2", nRows=n)`, `study.addMesh`, `addQuantity`, `addLabel`, `addFrame` |
| Open a study of either format | `gamut.open(path)` |
| Add runs to either format | `gamut.open(path, mode="a")`, `study.addRun(values, mesh=...)` |
| Join study files of the same format | [`gamut.append(dst, src)`](../guide/09-combining-files.md#join-runs-from-parallel-jobs) |
| See what it holds | `disp(study)`, `study.names(kind)`, `study.describe(name)` |
| Read values, and why some are missing | `study.values(name, rows=..., nodes=...)`, `study.reasons(name)` |
| Read the mesh of a run | `study.mesh(row=...)` |
| Check a file | `gamut.validate(path)` |

`rows` and `row` are positions, `rowIds` and `rowId` the producer's numbers. Settings
can also be written as `'rows', 2`. One that a call does not have is refused.

## Files

### gamut.create

`study = gamut.create(path, name=value, ...)` makes a new study and returns it as a
`gamut.NewStudy`, open to give it its runs. `path` must be free.

Each of these is a struct with a field for each name. A `containers.Map` in its
place holds names that no field can have, such as `p-mean`.

| Setting | What it declares |
|---|---|
| `inputs` | A struct with `units`; `role`, `"design"` for what is built, `"time"`, or `"condition"` for everything else that is set for the run, such as a speed or a mesh size; `lower` and `upper`, both or neither; `dtype`; `runGroup`, the group label of a time; in `gamut/1` also `length`, for an array of that many values per run |
| `results` | The units alone, or a struct with `units`; for a field `at`, `"node"` or `"cell"`, and `mesh` where there are several; `vector`, its directions, such as `["x" "y" "z"]`; `frame`, whose directions these are, with `vector`, or with `component`, such as `"-z"`, for a single value; `referenceValues`, a struct of the names of what it was made with, `struct('area', 'sref')`; `dtype`; `of`, the result it describes, with `statistic` `"std"` or `"quantile"`, `q` and `method`, or with `withRespectTo` an input |
| `meshes` | The units alone, or a struct with `units` and `varies`: `"points"` where the points move from run to run, `"mesh"` where each run has a mesh of its own, left out where every run has the same. Where runs share shapes, `group` names the label, of the role `"group"`, that says which shape each has: every run brings its mesh, and each shape is stored once. `frame`, that the points are in, and `coordinates`, which of its coordinates they have, such as `["x" "z"]`. In `gamut/1`, which has one mesh, called `mesh`, also `dtype` |
| `labels` | The role alone, `"categorical"`, `"group"`, `"split"` or `"status"`, or a struct with `role` and `categories` |
| `meshLabels` | Where the values are, `"node"` or `"cell"`, or a struct with `at`, `mesh` and `categories`. Without categories the values are whole numbers |
| `constants` | The value and its units, `struct('area', {{2.5, 'm2'}})`. In `gamut/2` a vector is a struct with `value`, `units`, `vector` and `frame` |
| `axes` | `gamut/2`: `{coordinates, units}`, labels as a string array, or a length. An input or result names those it has in `axes` |
| `frames` | `gamut/2`: coordinate frames, each its description alone, or a struct with `parent`, `origin`, `axes`, a struct of `x`, `y` and `z`, `cylindricalAxis`, `longName` and `description`. The origin and each axis is the name of a vector, `'same'` for that of the parent, or numbers: `[1 0 0]` for an axis, and `{[6 0 0.5], 'm'}` for an origin, in `struct()` in double braces ([frames](../guide/13-frames.md)) |
| `notes` | Free public notes: text, `int64` or `double` |

`dtype` is `"double"`, `"single"` or `"int64"`. Without it numbers are stored as
`double`, whole ones too, or as `single` where all of them are given so. In
`gamut/2` all but the notes also take `longName` and `description`.

| Setting | Meaning |
|---|---|
| `format` | `"gamut/2"` by default. Use `"gamut/1"` for an older reader. |
| `source`, `title`, `license`, `references`, `portionMarking` | Texts about the file. `source` says where the numbers come from, such as your program |
| `generalisationGroup` | A label of the role `group` |
| `compression` | `true`, `false` or a level from 0 to 9 |
| `nRows` or `rowIds` | `gamut/2`: the study is written a column at a time, with this many rows, or with these numbers for them |
| `fileId`, `revision`, `parentRevision`, `computedFromVersionId`, `derivedFromVersionIds` | `gamut/2`: where the study comes from |

All declarations are checked together before `create` returns. If one is refused, there
is no file.

### gamut.open

`study = gamut.open(path)` opens a study of either format. A `gamut/2` file gives a
`gamut.OpenStudy` and a `gamut/1` file a `gamut.Study`, which has the same calls and the
[earlier ones](#the-earlier-calls).

`gamut.open(path, mode="a")` opens either format to add runs. `addRun` then takes a
run as it does in a new study, and a mesh that is the same in every run is there
already. To [resume an interrupted `gamut/2` study](../concepts/formats.md#a-long-sweep),
open it this way and check `study.rowIds` before adding runs.
To join two `gamut/2` studies, `study.createRevision` writes the combined study to a new
path. Its `notes=struct(...)` add to or replace notes in the study.
`gamut.append(dst, src)` writes the new revision at `dst`, replacing the original.
For `gamut/2`, the second output of `gamut.append` and `addResults` and
the third output of `createRevision` list the comparisons and choices.
Use [`Strict=true`](../guide/09-combining-files.md#check-the-join) on
`gamut.append`, or `strict=true` on the study methods, to refuse a join
that needs your judgment.

`threads=4` decompresses the fields of a `gamut/1` file in 4 threads. For a `gamut/2` file,
`check="all"` checks every value first, where otherwise each is checked before it is
returned, and `memory` bounds the bytes that values may take together.

## Writing

### addRun

`id = study.addRun(values, mesh=m)` adds one run and returns its row ID, an `int64`.

`values` is a struct, or a `containers.Map`, with every input, result and label by
name, in the units declared. A result on a mesh has a value for each node or
cell first, then its axes, and for a vector a column for each direction. A list of
values can be a row or a column. A label is given its category as text, `true` or `false`.
For a result that the run does not have, give `NaN`, or in `gamut/2` the reason: `"not observed"`,
`"failed"`, `"withheld"`, `"unspecified"` or `"not applicable"`.

| Setting | Meaning |
|---|---|
| `mesh` | The [mesh](#meshes) of the run. A declared result that is an array on it is taken from there. Other arrays are left out, with the warning `gamut:remark` the first time. A mesh that is the same in every run is needed once |
| `meshes` | A struct with the mesh for each name, where the study has several |
| `reasons` | `gamut/2`: a struct that says why values of a result are `NaN`, by name: a string array in the size of the values, `""` where there is one, or one word for all that are `NaN`, as `reasons=struct('cp', 'failed')` |
| `rowId` | `gamut/2`: your number for the run. Give it for every run or for none |
| `shapeId` | `gamut/2`: the number of a shape that several runs have, which is then stored once, or a struct with one for each mesh name |

Where every run has a mesh of its own in `gamut/2`, a run without one says why in its place, as
`mesh="failed"`, and leaves out the results on it.

A `NaN` without a reason is stored as `"unspecified"`, and `close` says how many there are of
each result, as the warning `gamut:remark`.

A run that is refused leaves nothing behind, and the study takes the next one. The points
of a mesh from another study have units, and other units than those declared are
refused. So is another frame, for the points and for the vectors on the mesh.

### close

`study.close()` finishes the file. Clearing a study without `close` tries to save the
runs it has. A study written by column needs a successful `close`. Clearing it
without closing it draws the warning `gamut:notWritten`. If `close` is
refused because the path was taken meanwhile, `study.close(path)` writes a `gamut/2` study
to another.

`study.setNote(key, value)` adds a note before that.

### addMesh

`study.addMesh(name, mesh, units="m")` adds a mesh to a study created with `nRows` or
`rowIds`. `mesh` is one `gamut.Mesh`, the same in every row. With `varies`, `"points"` or
`"mesh"`, it is one for each row in order: an array, a cell array, or a function that
gives the mesh of row `k`, for meshes larger than memory. With `varies="mesh"`, a reason such as
`"failed"` in the cell array, or from the function, says why there is none.

| Setting | Meaning |
|---|---|
| `shapeOfRow` | The position of the shape that each row has. `mesh` then has one for each shape |
| `shapeIds` | Your numbers for the shapes |
| `group` | A label of the rows, of the role `group`. There is one shape for each of its categories, in their order |
| `counts` | With `varies="mesh"`, `{nPoints, nCells, nCorners}`: the points of each shape, the cells of each, and the length of all their connectivity together. Without it all shapes are held in memory to be counted |
| `positions` | The vector that holds the points of each row, for a shape that a model predicts or that was measured. The points of `mesh` are then a shape to compare with, unless `reference=false` |
| `frame`, `coordinates` | The frame that the points are in, and which of its coordinates they have |
| `longName`, `description` | What it is, for people |

### addQuantity

`study.addQuantity(name, units, values, role="result")` adds an input or a result for all
rows. `values` is one array: a value for each row; or rows × nodes, or with `at="cell"`
rows × cells, of `mesh`; then its axes; and for a vector a column for each direction.
For one larger than memory it is a function that gives the values of row `k`, or a
cell array of parts. A part is the array of one row, without the dimension of the rows, and
in a cell array it can also be several whole rows. Where each row has a mesh of its
own, give the values in parts, one for each row.

`role` is `"result"`, or for an input `"design"`, `"condition"` or `"time"`. Without it the
study does not say which it is. A missing value is `NaN`. `reasons` says why: a string array
of the same size that is `""` where there is a value, or one word for all that are `NaN`. A part
can be the cell `{values, reasons}`. A `NaN` without a reason is stored as `"unspecified"`, and the
warning `gamut:remark` says how many there are.

The other settings are the words of a declaration in `gamut.create`: `mesh`, `at`, `axes`,
`dtype`, `lower`, `upper`, `vector`, `frame`, `component`, `referenceValues`, `of`, `statistic`, `q`, `method`, `withRespectTo`,
`runGroup`, `longName` and `description`.

### addLabel

`study.addLabel(name, values, role="group")` adds a label: a category for each row, as a
string array, a cell array of text, `categorical` or `logical`. With `mesh` and `at` it has one
for each node or cell of a mesh, as text or as whole numbers. `categories` lists those
that come first, and others follow as they appear. A label that `gamut.create` declared
needs only its values.

### addFrame

`study.addFrame(name, description, parent="body", origin="same", axes=struct('x', 'drag_direction'))`
adds a frame, by the words of `frames` in `gamut.create`. The description can be left out. A frame comes
after its parent and before the meshes and quantities that name it. The vectors that hold its
origin and its axes can follow, and are needed at `close`.

## Reading

An open study has the properties `format`, `nRows`, `rowIds`, an `int64` column, and `notes`,
a `containers.Map`. `disp(study)`, or `study` without a semicolon, shows what it holds.
`study.close()` closes the file. Meshes and values that were read stay.

### names

`study.names(kind)` gives the names of one kind as a cell column. The kinds are `'inputs'`,
`'results'`, `'other'` (quantities whose producer said neither), `'labels'`, `'constants'`,
`'meshes'`, `'mesh_labels'`, `'axes'`, `'vectors'`, `'correspondences'` and `'frames'`.

### describe

`study.describe(name)` says what one name is, and `study.describe()` what the file is, as a
struct. What does not apply is `[]`, and lists of names are cell columns.

| Of | Fields |
|---|---|
| A quantity, label or vector | `units`; `at`, `'row'`, `'node'` or `'cell'`, `[]` for a constant; `mesh`; `role`; `dtype`; `bounds`, `[lower upper]`; `axes`; `length`; `categories`; `relation`, a struct with `of`, `statistic`, `q`, `method`, `withRespectTo` and `axis`; `vector` and `component`, or for a vector its `components` and `directions`; `frame`; `referenceValues`, a struct with the producer's words as its fields; `runGroup`; `longName`; `description` |
| A mesh | `units`; `dimensions`; `varies`; `nPoints` and `nCells`, `[]` where they differ from row to row; `nShapes`; `group`; `positions`; `hasReference`; `frame`; `coordinates`; `longName`; `description` |
| A frame | `parent`; `origin`; `axes`, a struct of `x`, `y` and `z`; `cylindricalAxis`; `longName`; `description` |
| An axis | `units`; `kind`, `'coordinates'`, `'labels'` or `'index'`; `length`; `longName`; `description` |
| The file | `format`; `kind`; `nRows`; its texts; and for `gamut/2` `fileId`, `versionId`, `revision` and where it comes from |

`dtype` has the core's names, `'float64'`, `'float32'` and `'int64'`. For a `gamut/1` study the
struct also has the attributes of the file as text, as it had before 3.1. An attribute that the
file does not have is no field there, so ask with `isfield`.

### values

`study.values(name)` gives the values of a quantity, label, axis or mesh label, as
stored: one for each row, or rows × nodes or cells; then its axes; and for a vector a
column for each direction. A label gives its categories as a string array. A missing
value is `NaN`.

| Setting | Meaning |
|---|---|
| `rows` | Positions from 1: one, a vector or range, `':'` for all, `[]` for none, or a logical mask with an element for each row |
| `rowIds` | The producer's numbers in place of positions |
| `nodes` or `cells` | A part of a field, chosen as rows are |

`study.values("cp", rows=mach == 0.7)` reads the rows that a comparison chooses. One row, node
or cell chosen by its number has no dimension in the result, so a field in one row is a
column. A mask, a range or `':'` keeps the dimension, also where it chooses one.
Where each row has a mesh of its own, a field is read one row at a time.

### reasons

`study.reasons(name)` says why values are missing, with the settings of `values`: a string array
of the size that `values` gives, `""` where there is a value. `gamut/1` stores no reason, so there
it is `"unspecified"`. For a changing mesh, give its name for one reason per row.
For positions stored as fields, give the position vector's name for one
reason per coordinate. The second output gives the reasons as `uint8` codes,
0 where there is a value.

### mesh

`study.mesh(row=2)` gives the mesh of one row as a `gamut.Mesh`, with the values on it.
`study.mesh("wing", row=2)` names it, where the study has several. A mesh that is the same in every
row needs no `row`, and then has no values of results.

| Setting | Meaning |
|---|---|
| `row` or `rowId` | A position, or the producer's number |
| `shapeId` | A stored shape alone (`gamut/2`) |
| `reference` | `true` for the shape that a mesh with predicted or measured points is compared with |
| `data` | `false` reads the points and cells alone |

## Meshes

`m = gamut.Mesh(points, cells, pointData=struct(...), cellData=struct(...))` makes one.
`points` has a row for each point and 1 to 3 coordinates. `cells` is
`{celltypes, cellOffsets, cellConnectivity}`: a VTK type for each cell, where each cell starts in
the connectivity and last where the last one ends, and the points of the cells one after the
other, all from 1. Two triangles are `{[5 5], [1 4 7], [1 2 3 2 4 3]}`. Leave `cells` out for
points alone.

`pointData` and `cellData` have an array for each name, a value for each point or cell first,
such as `m.cellData.pressure`. `pointIds` and `cellIds` are your own numbers, counted from 0 unless
given. `nPoints` and `nCells` are the sizes. A mesh from a study also has the `units` of its points,
its `name` there, the `shapeId` of the stored shape it is, and the `frame` of its points with their
`coordinates`. If you convert the points, set the
units with them: `m.points = m.points / 1000; m.units = 'm';`.

The cells index the points, so a mesh of triangles is drawn by
`patch(Faces=reshape(m.cellConnectivity, 3, []).', Vertices=m.points, FaceVertexCData=m.cellData.pressure, FaceColor="flat")`.

## Checking

`gamut.validate(path)` checks a file of either format and gives a struct array with the fields
`rule`, `severity`, `path` and `message`, empty for a file without findings. For `gamut/2` it stops
at the first error.

## Conventions

A refusal is an error whose identifier names the rule, such as `gamut:E16`, or is `gamut:error`
when no rule applies. An argument that the interface cannot pass on gives `gamut:usage`.

In `struct()`, write a cell array in double braces: `struct('area', {{2.5, 'm2'}})`. MATLAB uses
the outer pair itself, and with single braces makes one struct for each cell. A string array
needs none: `struct('categories', ["converged" "failed"])`.

Whole numbers of every class are taken exactly or refused, and complex, sparse and logical
arrays are refused where numbers are needed. IDs are `int64`. Keep that type to preserve
distinct IDs above 2^53. Values are `double`, `single` or `int64`, as stored.

A study is open only in the MATLAB session that opened it. One loaded from a MAT-file, or
sent to a `parfor` worker, is not open, and its calls say so. Open its file again there. With
`parfor` or `spmd`, open the study and register the model types inside the loop or block.

MATLAB loads its own HDF5. The toolbox's library carries its own HDF5 linked in, so the
two never meet. A gateway built from a checkout needs such a core too
([installing](../install.md)).

## The earlier calls of gamut/1 {#the-earlier-calls}

These work on `gamut/1` files alone. [Earlier calls](earlier-calls.md) says what has replaced
the ones that new programs do not need, in Python's spelling.

| Python | MATLAB |
|---|---|
| `gamut.create(path, writer=w, fields={...})` | `gamut.create(path, 'writer', w, 'fields', struct(...))` |
| `study.add_run(values, fields=...)` | `study.addRun(values, 'fields', ...)` |
| `study.add_runs(pandas.read_csv(path))` | `study.addRuns(readtable(path))`, or a struct of columns |
| `study.get_field("p", rows=r, nodes=n)` | `study.getField('p', 'rows', r, 'nodes', n)` |
| `study.get_array("wall", rows=r)` | `study.getArray('wall', 'rows', r)`: runs × length |
| `study.select("mach > 0.7")` | `study.select('mach > 0.7')`, positions from 1 |
| `study.outside("alpha", rows=r)` | `study.outside('alpha', 'rows', r)` |
| `study.table()` | `study.table()`: a MATLAB `table`, labels as `categorical` |
| `gamut.register_model_type(cls)` | `gamut.registerModelType(className)` |
| `study.related("cl")` | `study.related('cl')`: a struct, its quantiles and derivatives as `containers.Map` |
| `study.model_numbers("fit")` | `study.modelNumbers('fit')`: a struct |
| `gamut.append`, `extract`, `write_copy` | `gamut.append`, `extract`, [`writeCopy`](../guide/09-combining-files.md#write-copy) |
| `gamut.set_marking_notice(False)` | `warning('off', 'gamut:marking')` |

- The cells of `setMesh` and of `'cells'` in `addRun` are `{types, offsets, connectivity}` with
  node numbers from 0, as in VTK. So are those of `getCells`. The codes of `getMeshLabel` also
  count from 0: a zone's code is its place in `categories` minus one.
- `addRuns` takes one struct that holds a column for each name, or a table. If a loop collected
  one struct for each run, `r(k).alpha = ...`, give `addRuns(struct2table(r))`, with each run's
  array as a row. `'points'`, `'cells'` and `'meshLabels'` are cell arrays with one entry for
  each run. It returns a row vector of IDs.
- An array is runs × length and a field runs × sites, each run's values in one row. Values kept
  on a grid, runs × nx × ny, are refused, because the order of a grid's values and that of the
  points must agree. If nx varies fastest along your points, give `reshape(p, size(p, 1), [])`.
  If ny does, give `reshape(permute(p, [1 3 2]), size(p, 1), [])`. On a shared mesh `addRun` takes
  one run's nx × ny values as `p(:)` lists them, nx fastest.
- A word that a declaration of the earlier `create` does not know has no effect, and the warning
  `gamut:noEffect` says so.
- `getLabel` gives names. For a label's stored codes, use `ncread(path, name)`.
- `study.table()` gives labels as `categorical`, which drops the spaces around a name and takes an
  empty name as undefined. `getLabel` gives the names as stored.
- `related` gives one standard deviation, and one result for each quantile and derivative. If the
  file has two, it gives the last, and the warning `gamut:related` names both.
- The fields of a struct in a model's numbers come back in alphabetical order (`layer10` before
  `layer2`), not in the order `save` gave them. Read each field by its name.
- MATLAB cannot evaluate a model that has an input whose name is no MATLAB name, such as
  `cl-alpha`, because a struct cannot hold it. Use letters, digits and underscores, with a letter
  first and at most 63 characters.
- The toolbox neither writes nor reads private records. `gamut info` lists them, and Python reads
  them with `study.get_private(name)`.
- Keep names, table entries and labels to ASCII if MATLAB will read the file with `ncread`. The
  format allows any UTF-8.

## Reading without the package

MATLAB can read study arrays with `ncread`. First create `first.gamut`
with the [starter example](../first-file.md).

```matlab
f = 'first.gamut';
cl = ncread(f, 'cl');
```

A label comes as its codes, counted from 0; its names are the table under
`/categories` that its `category` attribute names. Values come in the
units they were stored in (`ncreadatt(f, 'cl', 'units')`). A field on a
shared mesh is `/mesh/node_fields/<name>` (or `cell_fields`), which
`ncread` gives as nodes × runs, the axes reversed as for every netCDF
array MATLAB reads. `ncinfo(f)` lists everything in a file. Writing,
reasons, models and validation need the package
([`examples/matlab/read_with_ncread.m`](https://github.com/bijective-systems-org/gamut/blob/main/examples/matlab/read_with_ncread.m)
is the whole program).

## Inputs outside a model's range

`gamut.evaluate` evaluates a [model file](../guide/07-models.md) and returns its
answer, a study open to read. An input outside the range the model was
fitted on is evaluated with a warning (`gamut:W4`), and the answer keeps
the model's bounds, so it can say which rows lie outside and how far.
[`evaluate_model.m`](https://github.com/bijective-systems-org/gamut/blob/main/examples/matlab/evaluate_model.m) asks the
models page's quadratic about 5 and 12 degrees. Run
[`07_models.py`](https://github.com/bijective-systems-org/gamut/blob/main/examples/07_models.py)
first to write `lift_model.gamut` in MATLAB's current folder, and keep
[`Polynomial.m`](https://github.com/bijective-systems-org/gamut/blob/main/examples/matlab/Polynomial.m)
on the MATLAB path.

```matlab
answer = gamut.evaluate('lift_model.gamut', struct('alpha', [5; 12]));
outside = answer.outside('alpha');
answer.close();
```

```text
degrees outside the fitted range: 0 2
```

`outside` gives a number per row in the parameter's units: 0 inside the
bounds or on one, negative below them, positive above.

## gamut/2 exchange

The `gamutexchange` package has what only `gamut/2` needs: model contracts, requests,
predictions, revisions, late results and correspondences ([the guide](../guide/exchange.md)). Its study
also keeps the calls of 3.0. To write and read a study, use the calls above. When building
from source, [build both gateways and set the MATLAB path](../install.md).

| Python | MATLAB |
|---|---|
| `exchange.open_contract(path)` | `gamutexchange.openContract(path)` |
| `model.prepare_request(query, rows, result_id, result_revision)` | `model.prepareRequest(query, rows, resultId, resultRevision)` |
| `request.publish(rows, answers, path)` | `request.publish(rows, answers, path)` |
| `study.create_contract(model_id, revision, operations, path)` | `study.createContract(modelId, revision, operations, path)` |
| `study.create_revision(batch, revision, path)` | `study.createRevision(batch, revision, path)`, also of a study from `gamut.open` |
| `study.add_results(results, revision, path)` | `study.addResults(results, revision, path)`, also of a study from `gamut.open` |
| `exchange.open_study(path)`, `exchange.new_study()` | `gamutexchange.openStudy(path)`, `gamutexchange.newStudy()` |
| `study.block(name, rows)`, `study.attribution()` | `study.block(name, rows)`, `study.attribution()` |
| `study.block(name, rows, {"wall": (4, 5)})` | `study.block(name, rows, {'wall', 5:9})`, positions from 1 |
| `study.add_frame(name, parent=..., axes=...)`, `study.frame(name)` | `study.addFrame(name, parent=..., axes=struct(...))`, `study.frame(name)` |
| `study.set_support_frame`, `set_frame_component`, `set_reference_values` | `study.setSupportFrame`, `setFrameComponent`, `setReferenceValues` |
| `study.support_frame(name)`, `frame_component`, `reference_values` | `study.supportFrame(name)`, `frameComponent`, `referenceValues` |
| `study.create(path)` | `study.create(path)` |
| `exchange.repack(source, path, for_reader="3.0")` | `gamutexchange.repack(source, path, 'forReader', '3.0')` |
| `exchange.identify(path)` | `gamutexchange.identify(path)`: `'study'`, `'contract'`, `'v1_data'` or `'v1_model'` |

**A `gamutexchange.Study` has its rows by ID**, as `rows` in `block` and `prepareRequest`. Its
`values`, `reasons` and `mesh` take `rowIds` or `rowId`, and refuse a position. It takes `addMesh`,
`addQuantity`, `addLabel` and `addFrame` too, once `setRows` has given the rows. `gamut.OpenStudy(study)`
gives the other calls of an open study, such as `describe` with a role, and `prepareRequest`,
`createRevision` and `addResults` take either kind of study.

Values keep their class, `double`, `single` or `int64`, with rows first. Row, site and cell IDs are
`int64`. File, model and result IDs are text. Selectors and offsets keep the stored convention and
count from 0. A refusal is an error whose identifier names the rule, such as `gamutexchange:P9`, or is
`gamutexchange:error` when no rule applies. An argument the interface cannot pass on gives
`gamutexchange:usage`. `help gamutexchange.Study` describes the study object.
[`receiver.m`](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/examples/receiver.m)
writes a study and a contract, computes a prediction and reads it back
([build and run](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/examples/README.md#run-each-receiver)).

Next: [Julia](julia.md).
