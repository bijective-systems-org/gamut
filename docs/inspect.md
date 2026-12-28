# Inspect a file

Start with the file you received. The name alone cannot tell you which
reader to use. Gamut 3 chooses the reader from declarations inside
the file. Neither command below changes the file or runs a model.

[Install the Python package](install.md) for the command line. Run
`gamut --version` to check that it lists both formats. For a file from
an unfamiliar source, [use a separate process with a time limit](security.md).
For a `gamut/2` study, `info` checks what the file declares, which is quick at
any size. `validate` checks every value.

## Choose the reader

Run `gamut info FILE --json` with the path to your file. Look for
`format` and `kind`. The format will be `gamut/1` or `gamut/2`.
The same command without `--json` gives the shorter reports below.

## Read a gamut/1 result

For the study in [First file](first-file.md), the text report starts
with `table`. Choose `cl` from the results line and write its values
and row IDs to a new CSV file.

```console
$ gamut info first.gamut
first.gamut: table, 3 runs
  parameters  alpha [degree] 0 to 4
  results     cl [1]
  file        ... kB
$ gamut validate first.gamut
no errors, no warnings
$ gamut get first.gamut cl -o lift.csv
wrote lift.csv: cl 3 [1]
```

In `lift.csv`, the three lift coefficients are 0, 0.22 and 0.44.
For a different table, substitute its path and a result name from its
report. Read the unit in brackets before using the numbers.

## Read a gamut/2 report

For a study with several supports, look at the identity and marking
before the quantities. To reproduce this example,
[write the two wind tunnel runs](guide/exchange.md#write-two-runs) first.

```console
$ gamut info tunnel.nc
tunnel.nc: gamut/2 study of version 3.1, 2 rows
  identity        tunnel revision 1
  made            ... with Gamut ...
  marking         Example data for the design team
  support         wing [m] fixed, 2 dimensions, 3 sites, 1 cell
  support         probes [m] fixed, 2 dimensions, 2 sites
  axis            frequency [Hz] coordinates, 2 positions
  quantity        angle [degree] float64: 2 rows; input condition
  quantity        pressure [Pa] float64: 2 rows, cells wing 1; result
  quantity        temperature [K] float64: 2 rows, sites probes 2; result
  quantity        spectrum [Pa] float64: 2 rows, axis frequency 2; result
  checked         what the file declares; gamut validate checks every value
$ gamut validate tunnel.nc
gamut/2: no errors
```

Read the first three lines before using the numbers. The file is a study
with two runs. Its producer calls it `tunnel`, revision 1, and supplies a
marking. Check how you may handle the data before sharing it. An absent
marking makes no statement about who may receive the file.

Both temperature and spectrum have two values per run. The dimension names
explain what each pair means. Temperatures belong to
two **probe sites**. Spectrum values belong to two **frequencies**.
[Read those pairs by run ID](guide/exchange.md#read-one-run-by-id).

## What to do next

| What you received | How to use it |
|---|---|
| A `gamut/1` table or mesh study | [Read a column](#read-a-gamut1-result) or [select runs and fields](guide/08-reading-parts.md). |
| A `gamut/1` model file | [Inspect its inputs and results](concepts/models.md). An application supplies the evaluator. |
| A `gamut/2` study | Check the units, location and missing values for each quantity. [See the study example](guide/exchange.md). |
| A `gamut/2` model contract | Inspect the operation and its inputs and outputs. Running it requires an implementation of its type. |
| A `gamut/2` prediction | Match its declared model and query IDs **and revisions** to the files you expected. [Trace a prediction](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/examples/README.md#inspect-a-result). |

A successful check means the reader found no errors within its
[validation limits](security.md#the-limits). A prediction's attribution
is the producer's statement. A file check cannot establish which software
ran or whether a value is physically correct.

If the check fails, keep the original and send the producer the rule,
path and message. For an earlier draft, ask for a fresh export.
For scripts, use the [JSON reports](reference/command-line.md#gamut2-files).
