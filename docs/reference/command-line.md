# Command line

Use [`gamut info` and `gamut validate`](../inspect.md) with either
file format. Both commands choose a reader from the file's declarations.
[`append`](../guide/09-combining-files.md#join-runs-from-parallel-jobs)
joins studies of the same format. [`get`](#taking-data-out) exports values
from either format. `build` and appending a JSON document work with
`gamut/1` studies, and `repack` with
[`gamut/2` files](#gamut2-files).

The sessions below use `polar.gamut` and `cylinder.gamut` from the first
two examples, `parts.gamut` from [Reading parts](../guide/08-reading-parts.md)
and the documents in
[`examples/cli/`](https://github.com/bijective-systems-org/gamut/tree/main/examples/cli).

## Looking inside

```console
$ gamut info cylinder.gamut
Study 'cylinder.gamut' (gamut/2, version 3.1)
  rows         9, IDs 0, 1, 2, 3, ...
  inputs       gamma    m2 s-1  one per row, condition
  results      cp       1       at the nodes of mesh
  meshes       mesh     m       the same in every row, 576 points, 528 cells
  mesh labels  surface          at the nodes of mesh: field and wall
  identity     ... revision 2, parent revision 1, grew from 1 earlier version
  source       example sweep
  made         ... with Gamut ...
  marking      none declared
  checked      what the file declares; gamut validate checks every value
$ gamut validate polar.gamut
gamut/2: no errors
```

`info` prints what `print(study)` prints in Python, and more about the values and
the file. For a program, use `--json`. The text can change between releases.

For `gamut/1`, `validate` reports errors and warnings within the
[limits](../security.md#the-limits) of what it reads. Warnings can
describe failed runs or missing values in a valid file. W11 means
some values were too large in number to check. A row in a finding is
a position counted from 0, separate from the row ID.
For `gamut/2`, see [the commands for its files](#gamut2-files).

## Taking data out

`gamut get` reads a study of either format or a `gamut/2` prediction.
Find the names with `gamut info`. Give the names you want and a new
output path. To select runs by position, use `--rows 0:3` for the first
three or `--rows 0,2,5` for three positions in increasing order.

In `gamut/2`, `--row-ids` takes the producer's run IDs in the order you
want. Here the last run of the [wing study](../guide/01-run-tables.md)
has no lift coefficient. Ask for the values first and then the reasons.

```console
$ gamut get polar.gamut mach cl --row-ids 17,2 -o selected.csv
wrote selected.csv: mach 2 [1], cl 2 [1]
$ gamut get polar.gamut cl --row-ids 17,2 --reasons -o reasons.csv
wrote reasons.csv: cl 2 [reasons]
```

Run 17 has `nan` for lift and the [reason](../guide/12-missing-values.md)
`failed`. Run 2 has a value and an empty reason. To ask why a changing
mesh is absent, give its name with `--reasons`. For a field on a changing
mesh, select one run at a time. If a vector gives the positions of the
points, ask for the reasons of that vector in a NumPy file.

Choose the output by its extension. Keep the Gamut file for the units,
geometry, source identities and distribution statement.

- `.csv` has one line per run with the ID first. A field or array with
  one more dimension goes alone. Column numbers such as `cp[0]` count
  positions from zero. To look up a node or cell ID, use the mesh's
  `point_ids` or `cell_ids` in [Python](python.md).
- `.npy` holds one array. `.npz` holds the named arrays and `row`, the run
  IDs. Use NumPy for more than two dimensions or for values independent
  of the runs, such as a frequency axis. NumPy can confuse `x.npy` with
  `x` in the same archive. If both names occur, write `x.npy` separately
  as a single array. The same rule applies to `row.npy` because every
  archive includes `row`.
- Existing outputs require `--force`. If the path is a link, this
  replaces the file it points to. The input file cannot be the output.

### Filters and smaller studies in gamut/1

Only `gamut/1` supports `--where`, `--zone` and writing a smaller
`.gamut` study. For a `gamut/2` study, [select by condition in
Python](../guide/08-reading-parts.md#runs) or choose runs by ID.

```console
$ gamut get parts.gamut speed gamma --where "speed >= 20" -o speeds.csv
wrote speeds.csv: speed 6 [m s-1], gamma 6 [m2 s-1]
$ gamut get parts.gamut p --zone surface=wall --rows 0:3 -o wall.npy
wrote wall.npy: p 3x48 [Pa]
$ gamut get parts.gamut --where "speed == 40" -o fast.gamut
wrote 3 runs to fast.gamut
```

- `--where` chooses runs by condition and `--zone LABEL=NAME` the nodes or cells of one zone, for
  fields, coordinates and mesh labels alike. When no run meets the
  condition, the output holds no runs and a note on stderr says so. The
  exit status is still 0.
- A smaller study needs a new `.gamut` path, even with `--force`.
  It holds the chosen runs and their IDs. It keeps everything else of the file:
  declarations, label names (also those no chosen run has), notes, models
  and private records. Look at `gamut info` before sending it to someone:
  it lists what the file still holds, with at most six of a label's names
  that no run has. `gamut info --json` gives every name.

## Building a file

A file can be built from a JSON document that declares what it holds, and
a CSV with one line per run:

```json
{
  "writer": "wind tunnel log",
  "title": "Model B, first entry",
  "parameters": {"mach": {"units": "1", "role": "condition"},
                 "alpha": {"units": "degree", "role": "condition"}},
  "labels": {"status": {"role": "status", "categories": ["converged", "failed"]}},
  "scalars": {"cl": "1", "cd": "1"},
  "runs": "sweep_runs.csv"
}
```

```csv
mach,alpha,status,cl,cd
0.3,0,converged,0.012,0.0081
0.3,4,converged,0.452,0.0154
0.5,0,converged,0.014,0.0083
0.5,4,failed,nan,nan
```

```console
$ gamut build sweep.json -o sweep.gamut
wrote sweep.gamut: 4 runs
$ gamut append sweep.gamut second_entry.json
appended 2 runs to sweep.gamut
```

The document has the words of the [earlier form](earlier-calls.md) of
`gamut.create`: inputs are `parameters`, and results `scalars` or `fields`.
The document and the CSV are UTF-8, or UTF-16 with a byte order mark, as
Windows PowerShell can write them. Each column is named once. A blank
scalar is a missing value. A parameter declared `"dtype": "int64"`
takes whole numbers.

In `gamut/1`, an appended document needs only its `runs`, whose values are in the
file's units. What else it declares must be what the file declares, the
mesh included: a difference in units, for one, is refused. As between two
files, bounds, rounding, the title and the other texts may differ, and a
label may gain names. `gamut append` also takes
another study file, whatever its suffix, and adds all of its runs. Runs
whose portion marking is not the file's, from a document's `portion_marking` or another study
file, are refused (E27) unless `--marking TEXT` states the marking the
result carries. A file evaluated from a model names that model's
`file_id` in `evaluated_from`. Another study file is appended only when
both files name the same model, or neither does, a missing
`evaluated_from` counting as empty. A file evaluated from a model takes
no runs from a document. For fields, the document names
a mesh file (`.npz`), and each run's line names a `.npy` of its values;
`gamut build --example` prints a complete document with the layout of
both explained.

## Joining gamut/2 studies

`gamut append FILE SOURCE...` adds the sources in order as a single
revision of FILE. Give every job distinct row IDs. A repeated ID refuses
the whole command (R4). If markings differ (R2), [choose the output
marking](../guide/09-combining-files.md#choose-the-marking-for-the-whole-file)
with `--marking TEXT` or `--marking-from destination|source|source:N`.
Count the sources from 1. Use `source` alone only for a single source.
If jobs intentionally saved different results, [`--fill-missing-results`](../guide/09-combining-files.md#when-jobs-return-different-results)
fills missing floating-point result columns. Without it all files must
declare the same quantities. Use [`--strict`](../guide/09-combining-files.md#check-the-join)
to stop on a comparison that requires judgment (R7). With `--json` a
successful `gamut/2` append returns `appended`, `rows` and a list of
`remarks`. Each comparison names its source file.
The new revision requires Gamut 3.1 or later.

## For scripts

- `--json` prints one report on stdout. `gamut get` writes the data
  to the output file. With `--reasons` its report includes `"reasons": true`.
  A command error gives a `problems` list with
  `rule`, `path` and `message` for each problem. A completed `validate`
  gives a `findings` list, including when the file is invalid or
  cannot be opened. Check `ok` and the exit status.
- The exit status is 0 on success, 1 when a file or document has errors,
  and 2 for a command used wrongly, such as appending to a valid file that
  cannot grow (E25) or runs marked otherwise (E27).
- A `gamut/1` portion marking appears on stderr when a file opens.
  `get` also reports the marking of a `gamut/2` study or prediction there.
  `info` in text mode shows it in the report instead. With `--json`,
  the notice goes to stderr and the report to stdout.
  `gamut --no-marking-notice COMMAND ...` suppresses the stderr notice.
  `validate` shows no marking.
- `gamut --version` gives the package version and formats the command
  line can read and write.

## gamut/2 files

`validate` checks every value of a file, in bounded memory for a study of
version 3.1, and stops at the first error. For a study or prediction of
version 3.1, `info` checks the declarations and reads what the summary
needs, including group codes.
It checks other `gamut/2` files in full. Neither command evaluates a model.

For a group with runs for A and B and none for C, `info` shows
`group: A and B; without rows: C`. The summary quotes names that contain
spaces or list punctuation and shortens long lists. In `--json`,
each group in `row_labels` has the full `categories` list and a
`without_rows` list in the same order, empty if every category has a row.
An unused name alone gives no reason for the absence.

- For the full text of a note shortened in the summary, use
  `gamut info FILE --json`. It reports the file's `format`, `kind`,
  identity, revision, metadata, meshes (as `supports`), axes and quantities. Inspect
  `metadata.marking` if present. A model contract lists `operations` and,
  when supplied, `trained_on_version_ids`. These name studies. To determine
  which rows went into the fit, check the producer’s training record.
  A prediction names its model and query under `attribution`. Each has
  a `file_id`, a `revision` and, when recorded, a `version_id`.
  For each entry in `ancestor_version_ids`, the corresponding
  `ancestor_row_counts` entry says how many rows at the start came from
  that version. The files in `added_version_ids` contributed rows or results.
  To see which rows, check the contributing files. A results file can name
  its source in `computed_from_version_id`.
  `format_version` is `3.0` or `3.1`, and `validated` is false until the
  whole file has been checked. `metadata.note` gives the full note and `notes`
  gives the notes by key. For a statistic, look for `relation.method` on
  the quantity. The summary omits observation arrays.
- `gamut validate FILE --json` returns `file`, `ok`, `errors`,
  `warnings` and `findings`. An identified `gamut/2` file adds
  `"format": "gamut/2"`. A failed identification has no format.
  For example, a retired draft gives X1. A valid file can have a warning
  when two statistics of the same quantity lack distinct methods.
  A successful check cannot
  establish whether a model can run.
- `gamut repack FILE -o NEW` checks a `gamut/2` file and writes it again as
  Gamut stores it. Use it on a file that netCDF, xarray, h5py or h5repack
  saved, to compress a file of version 3.0, or with `--for-reader 3.0` to
  write one that Gamut 3.0 opens. `--compression` is the gzip level, 0 to 9.
  If nothing in the file shows whether every value of an array was written,
  the command names those arrays and stops. Give `--complete NAME` for each
  one you know to be complete. With `--json` it returns `file`, `output` and
  `bytes`.

To read values or create a study, use [`gamut.open` and
`gamut.create`](python.md). Model contracts and predictions have
[calls of their own](../guide/exchange.md).

### Move an existing file

The native package also installs `exchange_migrate`, which
checks what a `gamut/1` study or model would keep in `gamut/2`.
Inspect the inventory before converting.

```bash
exchange_migrate inspect loads.gamut
exchange_migrate lift loads.gamut loads.nc loads-study-1 > loads.tsv
```

`inspect` changes nothing. Items marked `preserved` or `mapped` carry
over. A `source` item, such as the original file ID, stays with the
original and appears in the receipt. Any `blocked` item prevents conversion.
A common cause is that the file names the files it came from: `trained_on` in a
model file, or `evaluated_from` in a study that holds a model's results.
`gamut/2` does not carry them.

`lift` writes a new `gamut/2` file under the ID you give and prints a
receipt. Keep the original. `restore` checks both files against the
receipt and writes a `gamut/1` copy with the same meaning. Give it the
SHA-256 digests in the third column of the receipt's `source_bytes` and
`target_bytes` lines, in that order:

```bash
exchange_migrate restore loads.gamut loads.nc back.gamut SOURCE_SHA256 TARGET_SHA256
```

The exit status is 0 on success, 2 for a file that cannot be converted
and 1 for any other error.

Next: [MATLAB](matlab.md).
