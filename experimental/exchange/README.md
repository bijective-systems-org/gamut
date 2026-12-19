# Coupled-study exchange draft

One observation can include readings taken at different points.
A temperature on the left conductor and one on the right share a case
ID. Each field names its own **support**, the points where its values
belong.

- A **study** has one row per observation. Each quantity has the rows as
  its first dimension. The sites of one support may follow, then any
  fixed axes. Every quantity carries units.
- A **support** has a fixed set of sites, each with an integer ID and
  an (x, y) position. Row IDs and site IDs are nonnegative int64 values.
- A **fixed axis** is a named list of numeric coordinates with units, such
  as frequencies, or of labels, such as directions. It keeps the
  producer's order.
- Any quantity value may be **missing**. It is then NaN, and a reason code
  says why.
- A **model** stores the numbers for an affine map from a field on one
  support to a field on another. Evaluating it writes a new study.
  Adding rows also writes a new file. Neither operation replaces a file.

This opt-in prototype reads small, trusted files on a local filesystem.
Its marker is `gamut-draft/2`. Later drafts may change any part of the
format. For the released library, start with [your first file](../../docs/first-file.md).

## Quickstart

Use Python 3.11 or later with NumPy, CMake 3.16 or later, a C++17 compiler
and HDF5 1.14 or later. See the [build requirements](../../CONTRIBUTING.md)
and [installation guide](../../docs/install.md). From the repository root
on macOS, supply your HDF5 installation directory.

```bash
cmake -S . -B build -DGAMUT_EXPERIMENTAL_EXCHANGE=ON -DHDF5_ROOT=/path/to/hdf5
cmake --build build -j2
python3 experimental/exchange/examples/quickstart.py build/libgamut.dylib
```

On Linux the library is `build/libgamut.so`.

[quickstart.py](examples/quickstart.py) writes three scalar observations
without any support, reopens the file and reads the IDs, values and units
back unchanged.

```text
wrote observations.nc (gamut-draft/2)
study quickstart revision 1, 3 rows
  row 7: inlet_pressure 101.3 kPa
  row 9007199254740993: inlet_pressure 99.8 kPa
  row 12: inlet_pressure 100.4 kPa
read back exactly
```

The file goes to a temporary directory that is removed afterwards. With
`--out DIR` it is kept in `DIR`, a new directory the example creates. An
existing directory is refused.

## Fixed axes and missing values

```bash
python3 experimental/exchange/examples/vibration.py build/libgamut.dylib
```

[vibration.py](examples/vibration.py) writes a synthetic bench study
without a mesh. Each row holds a drive force in N along two directions
and the displacement in mm at three frequencies.

| Quantity | Dimensions in file order | Shape |
|---|---|---|
| `drive` | row, direction | 2 × 2 |
| `response` | row, frequency, direction | 2 × 3 × 2 |

**What was the lateral displacement at 20 Hz for rows 42 and 11?**
Find 20 in the frequency coordinates and `lateral` in the direction
labels. The example uses those positions to request one value per row.

![At 20 Hz, the lateral displacement is withheld for row 11 and zero for row 42. The result shows row 42 first.](selection.png)

```text
  ok: block shape (2, 1, 1), rows in the requested order
  row 42: 0.00 mm, present
  row 11: no value, withheld (code 3)
```

The result keeps all three dimensions. Check the reason code before
using a number. Code 0 means present, 1 means not observed, 2 means
failed and 3 means withheld. A present value can come from a measurement,
a simulation or another source. The example also tries a response with one
frequency missing from its shape. The Python interface rejects that array.

Add `--out vibration-out` to keep `vibration-out/vibration.nc`.
The file contains the coordinates, labels, units and missing reasons
needed to repeat the query.

## Two coupled supports

![Two grids highlight local site 73 at different positions, on the far left of the first grid and near the right edge of the second.](sites.png)

*In case 42, site 73 reads 302.29 K on the left and 301.22 K on the right.
The same site ID can refer to different places.*

The left support has 9 x 13 sites on [0, 1] x [0, 1], the right 13 x 9 on
[1, 2] x [0, 1], and each numbers its sites 10 to 126. Ten cases give
temperatures in K from a manufactured formula, so every answer has an
exact reference. This is an operator check, not a physical model.

```bash
python3 experimental/exchange/examples/coupled.py \
  build/libgamut.dylib build/exchange_evaluate_model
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
The [C program](examples/evaluate_model.c) evaluates rows 85, 42 and 11
in that order. Python first inspects what the prediction declares. It then
assesses it. The output support must have the right grid's units, its
site IDs in order and its points before any temperature is compared with
the formula. Matching dimensions are not enough, since both supports have
117 sites. A second query supplies degrees Celsius. The model expects
kelvin, so the evaluator refuses the query with rule P2.

```text
  ok: all 351 values within 1e-7 K of the exact field
  ok: refused by rule P2, nothing written
```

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

The three examples, and a test of the glue ([glue_test.py](examples/glue_test.py)),
run as tests when CMake finds Python 3.11 or later with NumPy.
`vibration.py` also runs under `python -O`, since its checks do not use
`assert`.

```bash
(cd build && ctest -R exchange_)
```

With `-DGAMUT_SANITIZE=ON`, preload the platform's sanitizer runtime
when starting Python so it is active before Python opens the library.

## Concepts

**Versions.** `gamut-draft/2` and `gamut/1` are separate formats. Neither
reader opens the other's files. The draft is built only with
`GAMUT_EXPERIMENTAL_EXCHANGE=ON`, its header is not installed, and the
released library, Python package and documentation are unchanged by it. A
file's `revision` numbers its own lineage, and `affine/1` is the version
of the operator.

**One case or two?** Keep readings in one row when their pairing is
part of the observation. Use separate rows for independent runs from
alternative solvers when the quantities and supports agree. Each row
must have every quantity. Use separate studies for different layouts
and state explicitly how to join them.

**IDs.** Row IDs are exact nonnegative int64 values, also above 2^53. A revision never
renumbers them, and rows are told apart by ID, never by their values. Site
IDs are unique within their support and mean nothing across supports. Only
a correspondence in the file relates sites of two supports.

**Axes.** Points are `[site, 2]` as (x, y). A quantity is `[row]`, then
`[site]` when it has a support, then its fixed axes in declared order, all
in C order. Reason codes have exactly the shape of their values. Weights
are `[output site, input site]` and the bias is `[output site]`. The
Python glue accepts only plain `numpy.ndarray` arrays of native int64,
float64 or uint8 codes. Each must be C-contiguous and of exactly the shape
the core reports. The glue never converts, flattens or broadcasts them.
It rejects array subclasses because reading a masked array's raw buffer
would silently discard its mask. Reason codes go in their own array
instead. Shape cannot catch everything. Both supports in `coupled.py`
have 117 sites, so transposed weights would have the right shape. Two
fixed axes of equal length can hide a similar mistake in the numbers.
The reader checks declared axes against stored scales. A producer that
transposes the values alone can still write a plausible answer.
`coupled.py` transposes the least-squares result into stored order and
folds the 300 K centering back into the bias itself.

**Missing values.** A missing value is NaN beside a nonzero reason code.
The core refuses NaN with code 0 and a number with a nonzero code, so
neither array is silently dropped. A code says why a value is missing and
nothing more. The draft does not fill, interpolate or skip missing values.
A model is evaluated only for rows whose inputs are all present.

**Blocks.** A block read selects rows by exact ID in the caller's order.
Each named span restricts one other dimension by position. Omitted
dimensions are read in full. The core loads the study into memory before
copying a block.

**Writing in blocks.** A C producer can supply a quantity a few values
at a time. Begin with its shape, write consecutive blocks and finish
after the last value. If a block fails, correct it and retry at the same
position. The study cannot be published with a quantity pending.
The core still holds the complete array in memory.
[Supplying a quantity in parts](SPEC.md#28-supplying-a-quantity-in-parts)
gives the calls and the coverage checks.

**Adding rows.** A revision combines a base study with a batch, an
anonymous study holding only the new rows. The batch has no `file_id`,
revision or note. It carries the base's marking, supports, quantities and
correspondences. Fixed axes must match in name, kind, units and order,
including every coordinate or label. It may list
each support's sites, and each correspondence's pairs, in any order,
matched by site ID. Evaluation does not realign. A query must list the
model's input sites in the model's order (rule P2).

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
the model's output. Evaluation ignores it, and nothing validates it or
relates it to the prediction. Inspection reads what a file declares.
Assessment compares values with an independent reference, after checking
the support's geometry, units and ordered site IDs. The checks in
`coupled.py` are evidence for this manufactured case only.

**Markings.** A marking is free text set by the producer. It is carried
byte for byte into revisions, models and predictions. The batch must match
the base and the query must match the model. The library gives it no meaning.
The examples print markings as authored notices, never as release
approval. Names, markings and messages from a file are printed with every
byte outside printable ASCII, and backslash, shown as `\xNN`.

**The numerical model.** `affine/1` computes
`y[o] = bias[o] + w[o, 0] x[0] + ... + w[o, n-1] x[n-1]` in float64, left
to right, without fused multiply-add, unit conversion or reordering. Any
other operator is refused by name. The example compares results within a
tolerance and claims nothing about bit-identical results across platforms.
Files are read whole, within the limits of the spec. HDF5 itself can hang
on a damaged file, so keep to small, trusted files.

## Not available

Only the C interface and the local glue in [examples/](examples) exist.
There is no Python package, other language layer, command line, validator
or VTK conversion for the draft. It has no meshes or cells, partial reads
from disk, compression, appending in place, unit conversion, filling of
missing values, models over fixed axes, site realignment in evaluation,
operators beyond `affine/1`, or reading of `gamut/1` files. For what version 1 offers, see the
[specification](../../SPEC.md), [meshes](../../docs/concepts/meshes.md),
[models](../../docs/guide/07-models.md),
[reading parts](../../docs/guide/08-reading-parts.md) and
[security](../../docs/security.md).

## Reference

- [SPEC.md](SPEC.md), the draft format and its rules
- [include/gamut/exchange.h](include/gamut/exchange.h), the C interface
- [examples/evaluate_model.c](examples/evaluate_model.c), the C program
- [examples/exchange_ctypes.py](examples/exchange_ctypes.py), the glue, and
  [examples/glue_test.py](examples/glue_test.py), its test
- [examples/quickstart.py](examples/quickstart.py),
  [examples/vibration.py](examples/vibration.py) and
  [examples/coupled.py](examples/coupled.py), listed in
  [examples/README.md](examples/README.md)
