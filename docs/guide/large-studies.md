# Studies larger than memory

A study of 2000 runs on a mesh of 12 million nodes holds 100 GB of one
`float32` field. With Gamut 3.1 such a `gamut/2` study is written a run at a
time and read a part at a time. The same calls work for a small study, so a
script can be tried on a few runs first.

The examples on this page write 40 runs of 20000 nodes. Run them in order in
an empty directory.

## Write one run at a time

`exchange.new_study(path)` builds the study in the new file itself. Give a
field as one array per run, from a generator that loads or computes each run
when it is asked for. An array of another shape is refused. `create` with the same path checks the study and
publishes it. Until then the file has a temporary name beside the path, and
an error or an interruption leaves nothing at the path.

```python
import numpy as np
from gamut import exchange

nodes = 20000
runs = np.arange(40, dtype=np.int64)
mach = np.linspace(0.4, 0.8, runs.size)
x = np.linspace(0.0, 1.0, nodes)

def pressure(run):
    return (1000 * mach[run] * np.sin(6 * x)).astype(np.float32)

def fields():
    for run in runs:
        if run == 17:      # this run failed: every value missing, with the reason
            yield np.full(nodes, np.nan, np.float32), np.full(nodes, exchange.FAILED, np.uint8)
        else:
            yield pressure(run)

with exchange.new_study("sweep.gamut") as study:
    study.set_rows(runs)
    study.add_typed_quantity("mach", "1", mach)
    study.declare_input("mach", "condition", (0.4, 0.8))
    study.add_row_label("status", "status", ["converged", "stopped early (limit)"],
                        (runs == 17).astype(np.int32))
    study.add_support("wing", "m", np.arange(nodes), np.stack([x, x**2], axis=1))
    study.add_quantity_in_parts("p", "Pa", np.float32, fields(), support="wing")
    study.create("sweep.gamut")
```

Values are compressed with gzip, and every stored block has a checksum. Pass
`compression=1` to `new_study` for faster writing or `compression=0` for none.

## Read without loading

`open_study` checks what the file declares and leaves the values in it. Each read then returns the part you ask for and checks it
first. A span selects positions of one dimension.

```python
with exchange.open_study("sweep.gamut") as study:
    one_run, reasons = study.block("p", runs[3:4])
    print("run 3:", one_run.shape, one_run.max().round(1), "Pa")

    one_node, reasons = study.block("p", runs, {"wing": (5000, 1)})
    ran = reasons[:, 0] == exchange.PRESENT
    print("node 5000:", ran.sum(), "runs,", one_node[ran, 0].max().round(1), "Pa at most")

    study.validate()       # now every value of the file
    print("checked:", study.checked)
```

```text
run 3: (1, 20000) 430.8 Pa
node 5000: 39 runs, 798.0 Pa at most
checked: True
```

A value is never returned before it is checked, but a read says nothing about
the rest of the file. Damage in one field is reported when that field is
read, and other fields stay readable. `validate` checks everything, in bounded
memory, and `gamut validate` on the command line does the same. If a program
should stop at the first fault anywhere in a small file, open it with
`check="all"`, which checks and loads the whole file first.

The file stays open until the study is released, at the end of the `with`
block here. Leave the file as it is until then. If another program changes it,
the next read is refused, unless that program also sets the file's old
modification time again, which can hide the change. On Windows an open file
can't be changed, replaced or deleted. To keep hundreds of studies open at
once, use `check="all"`, which closes the file.

A program that is stopped while it writes leaves a file whose name ends in
`.staging-` and eight characters beside the one it was writing. It is
incomplete. Delete it once no program is writing.

## Add results that arrive later

Run 17 was repeated. Its result comes as a study of its own that names the
version of the study it was computed from. An unchanged copy of a study has the
same version, so results computed from a copy fit too. `add_results` writes a new
revision with the missing values filled in. It joins rows, sites and cells by
their IDs, and refuses to replace a value that is there. If the study has part
of a run's field, give the whole field: the part that both have must agree, so
that two runs are never mixed.

```python
with exchange.open_study("sweep.gamut") as study:
    with exchange.new_study() as repeated:
        repeated.set_text("computed_from_version_id", study.text("version_id"))
        repeated.set_rows(runs[17:18])
        repeated.add_support("wing", "m", np.arange(nodes), np.stack([x, x**2], axis=1))
        repeated.add_typed_quantity("p", "Pa", pressure(17)[None], support="wing")
        added = study.add_results(repeated, 2, "sweep-2.gamut", status={17: "converged"})
    print(added.values, "values added, run 17 is now", added.status[17])
```

```text
20000 values added, run 17 is now converged
```

`added.compared` counts the inputs and row labels that both files hold, without
labels of the role `status` or `result`. Here it
is 0, so only the run's ID says that the values are in the right row. Repeat an
input in the results, and a mix-up is refused.

Without `status` the run would still say that it stopped early, so look at the
status that is returned. A quantity that the study did not have can be added
in the same way. `missing="not observed"` then says why the other runs have no
value.

## A mesh for every run

When each run has a mesh of its own, give the meshes one at a time as well.
`site_counts` and `cell_counts` hold the size of each. `geometry` reads the
mesh of one run without the others.

```python
def mesh(run):
    n = 1000 + 10 * int(run)
    t = np.linspace(0.0, 1.0, n)
    ids = np.arange(n)
    lines = exchange.Cells(ids[:-1], np.full(n - 1, 3, np.uint8), 2 * ids,
                           np.stack([ids[:-1], ids[1:]], axis=1).ravel())
    return ids, np.stack([t, t * (1 - t) * mach[run]], axis=1), lines

sizes = 1000 + 10 * runs
with exchange.new_study("shapes.gamut") as study:
    study.set_rows(runs)
    study.add_changing_support_in_parts("section", "m", runs, sizes, (mesh(r) for r in runs), runs,
                                        dimensions=2, cell_counts=sizes - 1,
                                        node_id_count=int(2 * (sizes - 1).sum()))
    study.create("shapes.gamut")

with exchange.open_study("shapes.gamut") as study:
    section = study.geometry("section", row=12)
    print(section.points.shape, section.cells.ids.size, "cells")
```

```text
(1120, 2) 1119 cells
```

If only the positions change and the nodes stay the same, use
`add_moving_support_in_parts`. The file then holds the cells once.

## What it costs

Measured on 27 December 2026 with one field of 2000 runs × 12.5 million
nodes (`float32`, a smooth field with noise in the last digits), on an Apple
silicon laptop with 8 GB of memory and an external SSD.

| Step | Time | Memory |
|---|---:|---:|
| Write 100 GB in 2000 parts | 684 s (146 MB/s) | 1 GB |
| Open | 0.004 s | |
| Read one run (50 MB) | 0.07 to 0.24 s | |
| Read one node over all 2000 runs | 2.2 s | |
| Validate every value | 165 s (607 MB/s) | |

The file takes 55 GB. The time to read one run or one node depends on the
drive and on how well the values compress.

## Send it to someone with an older Gamut

Gamut 3.0 refuses a file that uses any of this and names the version it
needs. To write one that it opens, pass `for_reader="3.0"` to `create`. Such a
file has no version ids, display names or descriptions, lists its objects by name and does not say which
quantities are results or whether a category was set or found, so keep your own copy to add results to later. The
call reports what it left out. The file is uncompressed and has the
[limits of version 3.0](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/SPEC.md#5-limits),
2 GiB of values among them. `gamut repack` does the same for a file you have:

```bash
gamut repack small.gamut -o small-3.0.gamut --for-reader 3.0
```
