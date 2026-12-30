# Two formats

A Gamut study is stored in one of two formats, `gamut/1` or `gamut/2`.
`gamut.open` reads either. Opening a file leaves its format unchanged.
The new study calls in Gamut 3.1 write `gamut/2` by default. The earlier
calls with `parameters`, `scalars` or `fields` still write `gamut/1`.

## Which one to choose

Use `gamut/2` for new studies. If a recipient needs `gamut/1`, choose
`format="gamut/1"` in Python, Julia or MATLAB,
`gamut::create_study(path, "gamut/1")` in C++ or
`study::create_with_format(path, "gamut/1")?` in Rust.

Choose `gamut/2` when you need any of these:

- several [meshes in one run](../guide/11-several-meshes.md), such as a wing and a set of probes
- values over axes, such as frequency or the [directions of a force](../guide/11-several-meshes.md#say-where-the-axes-point)
- the [reason why a value is missing](../guide/12-missing-values.md), or a run whose mesh failed
- a [description](../guide/11-several-meshes.md#say-what-the-numbers-mean) of a number, such as its sign convention
- your own numbers for runs, points and cells
- [results that arrive](../guide/exchange.md#add-results-that-arrive-later) after their study
- [models](../guide/exchange.md#ask-a-model-for-a-prediction) that take or give fields

Irregular data that is at hand in arrays or tables can be written to `gamut/2`
[by column](../guide/12-missing-values.md#what-only-some-runs-have) instead of run by run.
Both formats let you add runs later. For a long sweep, see
[what a stopped program leaves behind](#a-long-sweep).

| | `gamut/1` | `gamut/2` |
|---|---|---|
| Meshes in one run | one, or none | several, such as a wing and a set of probes |
| Inputs and results over named axes, such as frequency | an input with a fixed number of values | any quantity, over one or more axes |
| Why a value is missing | not recorded; say it in a label | recorded, as one of [five reasons](../guide/12-missing-values.md) |
| A run whose mesh failed | no place for it | kept, with the reason in place of the mesh |
| Your own numbers for runs, points and cells | runs are numbered 0, 1, 2 and so on | recorded |
| Long names and descriptions | no | yes |
| Named axes for forces, coefficients and meshes, and reference values | no | [frames](../guide/13-frames.md) |
| One shape shared by several runs | [per member of a group](../guide/03-geometry-families.md) | per member of a group, or for any runs with `shape_id` |
| Runs of a new study | each is in the file at once | kept beside the file until you close the study |
| Studies larger than memory | written run by run | written [a column at a time](../guide/large-studies.md) |
| More runs later | added [in place](../guide/02-one-mesh.md#adding-runs), or from [another file](../guide/09-combining-files.md) | a new revision [at another path](../guide/exchange.md#add-runs) or [in place of the original](../guide/09-combining-files.md#join-runs-from-parallel-jobs) |
| Results that arrive later | no | [added by run and node](../guide/exchange.md#add-results-that-arrive-later) in a new file |
| Choose runs by a condition written as text | [`select`](../reference/selecting.md) | no; use a NumPy condition |
| Models | [evaluated by one call](../guide/07-models.md) | take and give [fields and shapes](../guide/exchange.md#ask-a-model-for-a-prediction), through a request |
| Derivatives with respect to node positions | yes | no |
| Command line beyond `info` and `validate` | `get`, `build`, `append`, VTK import and export | [`get`](../reference/command-line.md#taking-data-out), [`append`](../guide/09-combining-files.md#join-runs-from-parallel-jobs), `repack` |
| Opens in | every version of Gamut | Gamut 3.1 and later; a [copy for 3.0](#files-for-gamut-30) can be made |

Changing the format later means writing the study again. Reading it run by
run and giving each run to a new study is one way
([an example by column](../guide/03-geometry-families.md#adding-a-field-to-an-existing-family)).
[`exchange_migrate`](../reference/command-line.md#move-an-existing-file)
moves a whole `gamut/1` file and reports what it cannot move.

## What a stopped program leaves behind {#a-long-sweep}

- **`gamut/1`** has each run on the disk when `add_run` returns. If an error
  ends the `with` block, the file is finished with the runs it has. If the
  program is killed, the file opens with every run that `add_run` returned for. A run
  that was being added is not in it. Only a kill in the moment in which the last bytes of
  a run are put in place, under a millisecond for most studies, leaves a file that cannot be
  opened. A power failure can cost more, since the system writes to the drive when it
  suits it. If the disk is full, the run is refused and the file keeps the others. Memory
  use does not grow with the number of runs.
- **`gamut/2`** saves each accepted run beside the study, in a file such
  as `sweep.gamut.unfinished`. Closing the study writes the complete file.
  If an error ends the block, Gamut tries to finish it with the accepted runs.
  If the program is killed, keep the two files together. The first time you
  write a study, only the unfinished file may exist.

To resume a `gamut/2` sweep, open the **original path** to add runs. Check
which IDs are already there before submitting any more. Closing this block
without adding a run finishes the interrupted write.

```python
with gamut.open("sweep.gamut", "a") as study:
    print(study.row_ids)
```

Two engineers can add the same run number to different copies of a study.
Gamut checks the original version before resuming. For a 3.0 file without
a version ID, it checks the original file's checksum. If the check fails,
keep both files and put the original study back beside its unfinished runs.
If the new version was already saved, Gamut recognizes its version ID and
leaves the runs in the study exactly once.

When [adding runs](../guide/02-one-mesh.md#adding-runs) to an existing
study, Gamut replaces the file only when the new one is ready. A killed
`gamut/1` writer leaves the original **without the runs of that session**.
For `gamut/2`, a session that adds runs makes one new revision. Leave room
for the old study, the [uncompressed runs](../guide/large-studies.md)
and the new file. If the disk fills at close, free space and try closing
again. If an open reader prevents replacement, close the reader and
retry the writer's close. Reopen the study before adding further runs
or notes.

If Gamut detects that another program replaced the study during the
append, it leaves that file in place. The error names a separate copy
with the added runs. Inspect both files before deciding which to use.
Closing again cannot combine them.

A `gamut/2` study whose rows are known in advance can be written a column at a
time. The values then go to the disk as they are given, and only the part in
hand is in memory ([studies larger than memory](../guide/large-studies.md)).
A study written by column needs a successful close. It cannot resume partway through a column.

## Small differences in the calls

| | `gamut/1` | `gamut/2` |
|---|---|---|
| The name of the mesh | always `mesh` | yours |
| A missing result in `add_run` | NaN; a reason such as `"failed"` is refused, since it could not be kept | its reason, or NaN with the reason in `reasons` |
| `reasons` of a missing value | always `"unspecified"` | the reason given, or `"unspecified"` for a NaN without one |
| Order of the names in `print` | alphabetical | the order they were declared in |

A study of `gamut/1` also has [the calls of earlier versions](../reference/earlier-calls.md).

## Files for Gamut 3.0

Gamut 3.0 refuses a `gamut/2` file marked `NEEDS_GAMUT_3.1_OR_LATER`.
The error usually names the marker. An older limit can stop the reader
first. For example, a study with 1025 keyed notes gives the error
`too many keyed notes` in Gamut 3.0. A copy for 3.0 can hold at most
1024 keyed notes, so `repack` refuses that study.

For someone using 3.0, make a separate copy on the command line or use
`exchange.repack(source, path, for_reader="3.0")` in Python.

```bash
gamut repack study.gamut -o study-3.0.gamut --for-reader 3.0
```

The new file is not compressed. Gamut lists what it left out, such as
descriptions and which quantities are results. A study that version 3.0 has no
place for is refused, for example one with a run without a mesh, the reason
`"not applicable"`, a category with a space in its name, or more than 2 GiB of values
([limits](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/SPEC.md#93-limits)).

Gamut 3.0 can add runs to such a copy and cannot add the copy to another study. Join
studies in 3.1 and make the copy afterwards.

Every Gamut 3.x release reads the `gamut/2` versions published up to
that release, starting with 3.0.
