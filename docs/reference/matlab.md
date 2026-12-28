# MATLAB

MATLAB reads and writes the same files with the same calls, in MATLAB's
spelling: methods on a study object in camelCase, options as name–value
pairs, declarations as structs, and positions counted from 1. The toolbox,
`Gamut.mltbx`, installs it with no compiler ([installing](../install.md)).
An example written in MATLAB has a MATLAB tab, quoted from a program in
`examples/matlab`; the [examples](../guide/README.md) say which are.

## The same calls

| Python | MATLAB |
|---|---|
| `gamut.create(path, writer=w, fields={...})` | `gamut.create(path, 'writer', w, 'fields', struct(...))` |
| `study.add_run(values, fields=...)` | `study.addRun(values, 'fields', ...)` |
| `study.add_runs(pandas.read_csv(path))` | `study.addRuns(readtable(path))`, or a struct of columns |
| `study.get_field("p", rows=r, nodes=n)` | `study.getField('p', 'rows', r, 'nodes', n)` |
| `study.select("mach > 0.7")` | `study.select('mach > 0.7')`, positions from 1 |
| `study.get_array("wall", rows=r)` | `study.getArray('wall', 'rows', r)`: runs × length |
| `study.outside("alpha", rows=r)` | `study.outside('alpha', 'rows', r)` |
| `study.row_count` | `study.rowCount()` |
| `study.table()` | `study.table()`: a MATLAB `table`, labels as `categorical` |
| `gamut.register_model_type(cls)` | `gamut.registerModelType(className)` |
| `study.related("cl")` | `study.related('cl')`: a struct, its quantiles and derivatives as `containers.Map` |
| `study.model_numbers("fit")` | `study.modelNumbers('fit')`: a struct |
| `gamut.append`, `extract`, `write_copy`, `validate` | `gamut.append`, `extract`, [`writeCopy`](../guide/09-combining-files.md#write-copy), `validate` |
| `gamut.set_marking_notice(False)` | `warning('off', 'gamut:marking')` |

`help gamut.Study` describes the study object, and `methods(study)` lists
what it can do.

## Conventions

Declarations are structs, one field per name: `struct('cl', '1')` for a
scalar in units of 1, `struct('alpha', struct('units', 'degree', 'role',
'condition'))` for a parameter. A declaration's fields are in camelCase
too: `runGroup`, `withRespectTo`, `roundBits`. `select` returns positions counted from 1,
and every read takes them as `'rows'`: left out, or `':'`, is every row,
and `[]` is none, so the rows of a `select` that matched nothing read
nothing. Cells are a cell array `{types, offsets, connectivity}` in VTK's
convention, as in every language, so the node numbers inside
`connectivity` count from 0. The stored codes of a label or mesh label
also count from 0 in every language: a zone's code is its place in
`categories` minus one. A refusal is an error whose identifier names the
rule, such as `gamut:E16`, or is `gamut:error` when no rule applies. An
argument the interface cannot pass on gives `gamut:usage`.

In `struct()`, write a list of names in double braces:
`struct('status', {{'converged', 'failed'}})`. MATLAB uses the outer pair
itself. With single braces it makes two structs, one for each name, not
one struct that holds both. This applies to a label's `categories`, to a
column of labels given to `addRuns`, and to a constant:
`struct('s_ref', {{12.5, 'm2'}})`. Assigning a field needs no second pair:
`columns.status = {'converged', 'failed'}`.

`addRuns` takes one struct that holds a column per name, or a table. If a
loop collected one struct per run, `r(k).alpha = ...`, give
`addRuns(struct2table(r))`, with each run's array as a row. A struct array
is refused, because reading a field of it gives the first run alone.

An array is runs × length and a field runs × sites, each run's values in
one row. Values kept on a grid, runs × nx × ny, are refused, because the
order of a grid's values and that of the points must agree. If nx varies
fastest along your points, give `reshape(p, size(p, 1), [])`. If ny does,
give `reshape(permute(p, [1 3 2]), size(p, 1), [])`. On a shared mesh
`addRun` takes one run's nx × ny values as `p(:)` lists them, nx fastest. `'points'`, `'cells'` and `'meshLabels'` are cell
arrays with one entry per run.

`addRun` returns a single row id. `addRuns` returns a row vector with one
id per run. Both use `int64`, just like `getRowIds`. Keep that type to
preserve distinct ids above 2^53.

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
selecting by condition, models and validation need the package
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

The `gamutexchange` package reads and writes `gamut/2` studies, model
contracts and predictions. The toolbox includes both `gamutexchange`
and the original `gamut` package for `gamut/1`. When building from
source, [build both gateways and set the MATLAB path](../install.md).

| Python | MATLAB |
|---|---|
| `exchange.open_study(path)` | `gamutexchange.openStudy(path)` |
| `exchange.open_contract(path)` | `gamutexchange.openContract(path)` |
| `exchange.new_study()` | `gamutexchange.newStudy()` |
| `exchange.new_runs(inputs=..., results=...)`, `runs.add_run(values)`, `runs.create(path)` | `gamutexchange.newRuns('inputs', ..., 'results', ...)`, `runs.addRun(values)`, `runs.create(path)` |
| `exchange.identify(path)` | `gamutexchange.identify(path)`: `'study'`, `'contract'`, `'v1_data'` or `'v1_model'` |
| `model.prepare_request(query, rows, result_id, result_revision)` | `model.prepareRequest(query, rows, resultId, resultRevision)` |
| `request.publish(rows, answers, path)` | `request.publish(rows, answers, path)` |
| `study.create_revision(batch, revision, path)` | `study.createRevision(batch, revision, path)` |
| `study.block(name, rows)`, `study.attribution()` | `study.block(name, rows)`, `study.attribution()` |
| `study.block(name, rows, {"wall": (4, 5)})` | `study.block(name, rows, {'wall', 5:9})`, positions from 1 |
| `study.add_results(results, revision, path)` | `study.addResults(results, revision, path)` |
| `exchange.new_study(path)`, `study.add_quantity_in_parts(...)` | `gamutexchange.newStudy(path)`, then `beginQuantity`, `writeValues` for each part and `finishQuantity` |
| `exchange.open_study(path, check="all")` | `gamutexchange.openStudy(path, 'check', 'all')` |
| `study.geometry(name, row=7)` | `study.geometry(name, 'row', int64(7))` |
| `study.add_position_field_support(name, units, site_ids, vector, reference=points)` | `study.addPositionFieldSupport(name, units, [], siteIds, vector, points)` |
| `study.create(path, for_reader="3.0")` | `study.create(path, 'forReader', '3.0')` |
| `exchange.repack(source, path)` | `gamutexchange.repack(source, path)` |

Values keep their class, `double`, `single` or `int64`, with rows first.
Row, site and cell IDs are `int64`. File, model and result IDs are text.
Selectors and offsets keep the stored
convention and count from 0. A refusal is an error whose identifier names
the rule, such as `gamutexchange:P9`, or is `gamutexchange:error` when no
rule applies. An argument the interface cannot pass on gives
`gamutexchange:usage`. `help gamutexchange.Study` describes
the study object.
[`receiver.m`](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/examples/receiver.m)
writes a study and a contract, computes a prediction and reads it back
([build and run](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/examples/README.md#run-each-receiver)).
The guide describes
[model contracts and predictions](../guide/exchange.md#exchange-a-model-or-a-prediction).

## Notes

- A file written by MATLAB is the same file Python, Julia and C read: the
  library underneath is one and the same.
- MATLAB loads its own HDF5. The toolbox's library carries its own HDF5
  linked in, so the two never meet; a gateway built from a checkout needs
  such a core too ([installing](../install.md)).
- `study.setNote(key, value)` writes a public note. The toolbox does not
  read notes; use `h5readatt(path, '/notes', key)`. It neither writes nor
  reads private records. `gamut info` lists both, and Python reads them,
  with `study.notes` and `study.get_private(name)`.
- `getLabel` gives names. For a label's stored codes, use
  `ncread(path, name)`.
- Read a quantity's units with `study.describe(name).units`.
  Values arrive in those units. Convert them in your application if needed.
- A study is open only in the MATLAB session that opened it. One loaded
  from a MAT-file, or sent to a `parfor` worker, is not open, and its calls
  say so. Open its file again there. With `parfor` or `spmd`, open the
  study and register the model types inside the loop or block.
- `study.table()` gives labels as `categorical`, which drops the spaces
  around a name and takes an empty name as undefined. `getLabel` gives the
  names as stored.
- `related` gives one standard deviation, and one result for each quantile
  and derivative. If the file has two, it gives the last and the warning
  `gamut:related` names both.
- The fields of a struct in a model's numbers come back in alphabetical
  order (`layer10` before `layer2`), not in the order `save` gave them.
  Read each field by its name.
- MATLAB reads a file whose names are not MATLAB names, such as `cl-alpha`.
  It cannot evaluate a model that has such an input, or add runs to such a
  file, because a struct cannot hold the name. If MATLAB will do either,
  use letters, digits and underscores, with a letter first and at most 63
  characters.
- Keep names, table entries and labels to ASCII if MATLAB will read the
  file; the format allows any UTF-8.

Next: [Julia](julia.md).
