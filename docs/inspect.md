# Inspect a file

Start with the file you received. `gamut.open` in Python and the two commands
below read both formats and choose the reader from declarations inside the
file. Neither command changes the file or runs a model.

[Install the Python package](install.md) for the command line. Run
`gamut --version` to check that it lists both formats. For a file from
an unfamiliar source, [use a separate process with a time limit](security.md).
For a 3.1 study or prediction, `info` reads the declarations and the data it needs
for the summary, including the group label on each row. `validate`
checks every value.

## See what it holds

`gamut info FILE` lists the inputs, results, labels and meshes, each with its
unit and where its values belong. The source and the notes of the file follow, a
long note shortened. In Python, `print(gamut.open(path))` gives much the same list.
For a script, `gamut info FILE --json` gives the same facts
under fixed names. Look for `format`, which is `gamut/1` or `gamut/2`, and
`kind`.

## Read a column

For the study in [First file](first-file.md), choose `cl` from the results
and write its values and row IDs to a new CSV file.

```console
$ gamut info first.gamut
Study 'first.gamut' (gamut/2, version 3.1)
  rows      3, IDs 0, 1, 2
  inputs    alpha  degree  one per row, condition
  results   cl     1       one per row
  source    example sweep
  identity  ... revision 1
  made      ... with Gamut ...
  marking   none declared
  checked   what the file declares; gamut validate checks every value
$ gamut validate first.gamut
gamut/2: no errors
```

Use [`gamut get`](reference/command-line.md#taking-data-out) with either
format. The first column holds the run IDs, which can differ from row
positions. The command reports the unit in brackets.

```console
$ gamut get first.gamut cl -o lift.csv
wrote lift.csv: cl 3 [1]
```

Here is the same export in Python.

```python
import csv
import gamut

with gamut.open("first.gamut") as study, open("lift-python.csv", "x", newline="") as output:
    table = csv.writer(output)
    table.writerow(["row", "cl"])
    table.writerows(zip(study.row_ids, study.values("cl")))
```

In `lift.csv`, the three lift coefficients are 0, 0.22 and 0.44.
For a different table, substitute its path and a result name from its
report. Read the unit before using the numbers.

## Read a gamut/2 report

For a study with several meshes, look at the identity and marking
before the quantities. To reproduce this example,
[write the two wind tunnel runs](guide/11-several-meshes.md) first.

```console
$ gamut info tunnel.gamut
Study 'tunnel.gamut' (gamut/2, version 3.1)
  rows      2, IDs 7, 12
  inputs    angle        degree  one per row, condition
  results   cl           1       one per row
            pressure     Pa      in the cells of wing
            temperature  K       at the nodes of probes
            spectrum     Pa      one per row, over frequency
  axes      frequency    Hz      2 positions
  meshes    wing         m       the same in every row, 3 points, 1 cell
            probes       m       the same in every row, 2 points
  marking   Example data for the design team
  also      missing values in cl
  identity  ... revision 1
  made      ... with Gamut ...
  checked   what the file declares; gamut validate checks every value
$ gamut validate tunnel.gamut
gamut/2: no errors
```

The file is a study with two runs, which its producer numbered 7 and 12. The
identity tells this file and its revisions from others. The producer
supplies a marking. Check how you may handle the data before sharing it. An
absent marking makes no statement about who may receive the file.

Both temperature and spectrum have two values per run. The report says what
each pair means. Temperatures belong to the two points of `probes`. Spectrum
values belong to two frequencies.
[Read them by name](guide/11-several-meshes.md#reading).

## What to do next

| What you received | How to use it |
|---|---|
| A `gamut/1` table or mesh study | [Read a column](#read-a-column) or [select runs and fields](guide/08-reading-parts.md). |
| A `gamut/1` model file | [Inspect its inputs and results](concepts/models.md). An application supplies the evaluator. |
| A `gamut/2` study | Check the units, location and missing values for each quantity. [See the study example](guide/11-several-meshes.md#reading). |
| A `gamut/2` model contract | Inspect the operation and its inputs and outputs. Running it requires an implementation of its type. |
| A `gamut/2` prediction | Check the model and query IDs and revisions. When `info --json` gives a `version_id` for either source under `attribution`, match that too. Two engineers can independently make revision 2 of the same study. [Trace a prediction](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/examples/README.md#inspect-a-result). |

A successful check means the reader found no errors within its
[validation limits](security.md#the-limits). A prediction's attribution
is the producer's statement. A file check cannot establish which software
ran or whether a value is physically correct.

If the check fails, keep the original and send the producer the rule,
path and message. For an earlier draft, ask for a fresh export.
For scripts, use the [JSON reports](reference/command-line.md#gamut2-files).
