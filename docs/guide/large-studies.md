# Studies larger than memory

A study of 2000 runs on a mesh of 12.5 million nodes holds 100 GB of one
`float32` field. A `gamut/2` study of this size is written a column at a time,
each field in parts, and read a part at a time. The same calls work for a
small study, so a script can be tried on a few runs first.

When a solver produces one run at a time, `add_run` saves the values on
disk. In `gamut/2` these runs are **uncompressed** in a `.unfinished`
file beside the study.
At close, allow space for both the saved runs and the finished file.
For the example above, the field alone takes 100 GB before compression.
The size of the finished file depends on the values and the compression
setting. If you know the rows in advance, writing by column as shown below
avoids the separate file of runs.
See [how to resume an interrupted sweep](../concepts/formats.md#a-long-sweep).

The examples on this page write 40 runs of 20000 nodes. Run them in order in
an empty directory.

## Write a field in parts

Tell `create` the rows, with `n_rows` or with your own `row_ids`. Inputs,
results and meshes are then not declared there. Each is added with its
values: `add_mesh` for a mesh, `add_label` for a label, and `add_quantity` for
an input or a result, which its `role` says.

```python
import numpy as np
import gamut

nodes = 20000
mach = np.linspace(0.4, 0.8, 40)
x = np.linspace(0.0, 1.0, nodes)
wing = gamut.Mesh(np.stack([x, x**2], axis=1))      # points alone, to keep the example short

def pressure(run):
    """Stands for reading one run's result."""
    return (1000 * mach[run] * np.sin(6 * x)).astype(np.float32)

def fields():
    for run in range(40):
        yield np.full(nodes, np.nan, np.float32) if run == 17 else pressure(run)      # run 17 failed

with gamut.create("sweep.gamut", format="gamut/2", n_rows=40, labels={"status": "status"}) as study:
    study.add_quantity("mach", "1", mach, role="condition")
    study.add_label("status", ["failed" if run == 17 else "converged" for run in range(40)])
    study.add_mesh("wing", wing, units="m")
    study.add_quantity("p", "Pa", fields(), mesh="wing", role="result", reasons="failed")
```

`add_quantity` takes one array for all rows, or a generator or list of parts
that follow each other: each part is one run, or several whole runs. A part
is asked for when the one before it is written, and an array of another shape
is refused. `reasons="failed"` says why the values that are NaN
[are missing](12-missing-values.md). Where the reasons differ, give each part as
a pair, the values and an array of reasons with `""` where a value is there.

The values go to the disk as they are given. Until the study is closed the
file has a temporary name beside the path, and an error leaves nothing at the
path. Values are compressed with gzip, and every stored block has a checksum.
Pass `compression=1` to `create` for faster writing or `compression=False` for
none.

## Read a part

`gamut.open` checks what the file declares and leaves the values in it.
`values` then returns the part you ask for, checked first. `rows` chooses
runs, and `nodes` or `cells` a part of the mesh, each as a position, a list, a
slice, or true or false for each.

```python
with gamut.open("sweep.gamut") as study:
    one_run = study.values("p", rows=3)
    print("run 3:", one_run.shape, one_run.max().round(1), "Pa")

    one_node = study.values("p", nodes=5000)
    print("node 5000:", np.isfinite(one_node).sum(), "runs,", np.nanmax(one_node).round(1), "Pa at most")

    leading_edge = study.values("p", rows=slice(0, 10), nodes=x < 0.01)
    print("the leading edge in ten runs:", leading_edge.shape)
    print("run 17:", study.reasons("p", rows=17, nodes=0))

print("valid:", gamut.validate("sweep.gamut").ok)       # now every value of the file
```

```text
run 3: (20000,) 430.8 Pa
node 5000: 39 runs, 798.0 Pa at most
the leading edge in ten runs: (10, 200)
run 17: failed
valid: True
```

`study.values("p")` without a choice reads the whole field into memory.

A value is never returned before it is checked, but a read says nothing about
the rest of the file. Damage in one field is reported when that field is
read, and other fields stay readable. `gamut.validate` checks everything, in
bounded memory, and `gamut validate` on the command line does the same. If a
program should stop at the first fault anywhere in a small file, open it with
`check="all"`, which checks and loads the whole file first.

The file stays open until the study is closed, at the end of the `with`
block here. Leave the file as it is until then. If another program changes it,
the next read is refused, unless that program also sets the file's old
modification time again, which can hide the change. On Windows an open file
can't be changed, replaced or deleted. To keep hundreds of studies open at
once, use `check="all"`, which closes the file.

A program that is stopped while it writes leaves a file whose name ends in
`.staging-` and eight characters beside the one it was writing. It is
incomplete. Delete it once no program is writing.

## A mesh for every run

When each run has a mesh of its own, give the meshes one at a time as well,
with `varies="mesh"`, and a reason such as `"failed"` in place of a mesh that a
run does not have. The file stores them one after the other, so their sizes
are needed first: `counts` has the number of points of each, the number of
cells of each, and the length of all their connectivity together. Without
`counts`, all meshes are held in memory to be counted.

```python
def section(run):
    """The upper side of an airfoil section, as line cells."""
    n = 1000 + 10 * run
    t = np.linspace(0.0, 1.0, n)
    ends = np.stack([np.arange(n - 1), np.arange(1, n)], axis=1)
    return gamut.Mesh(np.stack([t, t * (1 - t) * mach[run]], axis=1),
                      (np.full(n - 1, 3), np.arange(0, 2 * n - 1, 2), ends.ravel()))

n_points = 1000 + 10 * np.arange(40)
n_cells = n_points - 1
with gamut.create("sections.gamut", format="gamut/2", n_rows=40) as study:
    study.add_mesh("section", (section(run) for run in range(40)), units="m", varies="mesh",
                   counts=(n_points, n_cells, 2 * n_cells.sum()))
    study.add_quantity("height", "m", (section(run).points[:, 1] for run in range(40)),
                       mesh="section", role="result")

with gamut.open("sections.gamut") as study:
    mesh = study.mesh(row=12)
    print(mesh.n_points, "points,", mesh.n_cells, "cells, highest", mesh.point_data["height"].max().round(3), "m")
```

```text
1120 points, 1119 cells, highest 0.131 m
```

Each part of a field on such a mesh is one run, and `mesh(row=...)` or
`values(name, rows=...)` reads one run at a time. If only the points move and
the cells stay the same, use `varies="points"`, which needs no counts. The
file then holds the cells once. Where several rows have the same shape, give
each shape once and say in `shape_of_row` which one each row has, by its
position.

## What it costs

These timings were measured on 27 December 2026 with one field of 2000 runs × 12.5 million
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

## Later

Results that arrive after the study, such as those of run 17, are
[added in a new file](exchange.md#add-results-that-arrive-later). Give the
rows `row_ids` of your own if you expect this.

Someone with Gamut 3.0 needs [a file made for that version](../concepts/formats.md#files-for-gamut-30),
which holds at most 2 GiB of values.
