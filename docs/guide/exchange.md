# Several supports in one study

One wind tunnel run can produce pressures on a wing mesh, temperatures
at probes and a spectrum. The run ID ties the observations together.
Each quantity says where its values belong.

| Quantity | Shape | Location |
|---|---|---|
| Angle of attack | run | A scalar per run |
| Pressure | run × face | Cells of the wing mesh |
| Temperature | run × probe | Sites of a point cloud |
| Spectrum | run × frequency | An axis with units, independent of either support |

A **support** names sites and their positions. A point cloud has no cells.
A mesh adds cells that connect sites by ID. Keep probes on a separate
support when they have their own positions. A probe coinciding with a
mesh site can be linked by an explicit correspondence. Equal IDs on
two supports alone imply no link.

Use one row for measurements of the same case. If you compare two
solvers' answers to that case, a row per solver with a common case
label may be easier to select.

## Choose a format

[Install Gamut 3](../install.md) for both formats. The 2.3.2 package
has no `gamut.exchange`.

- Use `gamut.create` and `gamut.open` for `gamut/1`, the default. Choose it
  for run tables and studies with one mesh per run, above all when runs are
  added one at a time. It can select runs by a condition, evaluate a model
  from its file and convert from and to VTK. The
  [command line](../reference/command-line.md) can also build, append
  and extract data from these files.
- Use `gamut.exchange` for `gamut/2`. Choose it for multiple supports,
  named axes, explicit correspondence or models with field inputs, and when
  results arrive after their study. A study can be
  [larger than memory](large-studies.md).

`gamut/2` does not replace `gamut/1`. Adding runs or results to a `gamut/2`
study writes the whole study to a new file, which takes as long as writing it
the first time. Models whose geometry is computed, and derivatives with respect
to node positions, need `gamut/1`.

Gamut 3.0 refuses the `gamut/2` files that Gamut 3.1 writes, and names the
version they need. For a receiver who still has 3.0, pass
`for_reader="3.0"` to the call that writes the file. Such a file is
uncompressed and has the
[limits of version 3.0](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/SPEC.md#5-limits),
2 GiB of values among them.

## Write two runs

Run this example in an empty directory with the Python package from
Gamut 3. Row IDs, site IDs and cell IDs are integers. Keep them as
integers even when exchanging them with another tool.

```python
import numpy as np
from gamut import exchange

rows = np.array([7, 2**53 + 1], dtype=np.int64)
with exchange.new_study() as study:
    study.set_text("file_id", "tunnel")
    study.set_revision(1)
    study.set_text("marking", "Example data for the design team")
    study.set_rows(rows)
    study.add_typed_quantity("angle", "degree", np.array([1., 2.]))

    # Cell type 5 is a triangle. Connectivity lists site IDs in order.
    study.add_support("wing", "m", np.array([10, 20, 30], dtype=np.int64),
                      np.array([[0., 0.], [1., 0.], [0., 1.]]))
    study.set_cells("wing", np.array([90], dtype=np.int64),
                    np.array([5], dtype=np.uint8), np.array([0, 3], dtype=np.int64),
                    np.array([10, 20, 30], dtype=np.int64))
    study.add_cell_quantity("pressure", "Pa", np.array([[101200.], [101300.]]), "wing")

    study.add_support("probes", "m", np.array([9, 4], dtype=np.int64),
                      np.array([[0.2, 0.3], [0.3, 0.6]]))
    study.add_typed_quantity("temperature", "K", np.array([[280., 281.], [282., 283.]]),
                             support="probes")

    study.add_coordinate_axis("frequency", "Hz", np.array([10., 20.]))
    study.add_typed_quantity("spectrum", "Pa", np.array([[4., 5.], [6., 7.]]),
                             axes=("frequency",))
    notice = study.create("tunnel.nc")
    if notice:
        print(exchange.safe(notice))
```

The second run has one pressure, two temperatures and two spectrum values.

![The second run pairs pressure with cell 90, temperatures with sites 9 and 4, and spectrum values with 10 and 20 Hz.](../assets/one-run.svg#only-light)
![The second run pairs pressure with cell 90, temperatures with sites 9 and 4, and spectrum values with 10 and 20 Hz.](../assets/one-run-dark.svg#only-dark)

The temperature and spectrum both have shape `(2, 2)`. Use the declarations
to tell them apart. An application can convert temperatures after reading
their units. It also decides how to handle the producer's marking.

### Store a missing value

Keep the row of a run that failed. A missing value is NaN with a reason
code: 1 means not observed, 2 failed, 3 withheld and 4 missing for an
unspecified reason. Give `reasons` a `uint8` array with the shape of the
values and 0 where a value is present. This line, placed before
`study.create` above, records a lift coefficient that the second run
does not have because it failed.

```python
study.add_typed_quantity("cl", "1", np.array([0.44, np.nan]),
                         reasons=np.array([0, 2], dtype=np.uint8))
```

A NaN without a reason is refused (X8), and so is a number with one (X12).
Leave `reasons` out when no value is missing. Integers and inputs are
never missing. The [`gamut/2` page](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/README.md#fixed-axes-and-missing-values)
shows how a reader uses the codes.

## Read one run by ID

Run this block in the folder with `tunnel.nc`. It reads the row IDs
from the file and asks for the second ID. Keep the IDs as integers.
`study.describe` returns the units, support and dimensions. Each
dimension gives its role, name and length. For the three quantities
below, the first dimension selects runs. The second tells us how
to pair each value with its location.

- Pressure lives on mesh cells. Read it with `study.cell_block` and
  get the cell IDs from `study.cells`.
- Temperature lives at probe sites. Read it with `study.block` and
  get the site IDs from `study.support`.
- The spectrum has its own frequency axis. Read it with `study.block`
  and get the frequencies and their units from `study.axis`.

Values follow the declared order. A reason code of zero means the
value is present.

```python
from gamut import exchange

with exchange.open_study("tunnel.nc") as study:
    selected = study.rows()[1:2]
    for name in ("pressure", "temperature", "spectrum"):
        unit, support, dims = study.describe(name)
        role, dimension, length = dims[1]
        if role == "cells":
            positions = study.cells(support).ids
            values, reasons = study.cell_block(name, support, selected)
        else:
            values, reasons = study.block(name, selected)
            if role == "sites":
                _, positions, points = study.support(support)
            else:
                assert role == "axis" and support is None
                _, axis_unit, positions = study.axis(dimension)
                print(dimension, axis_unit)
        assert not reasons.any()
        print(name, list(zip(positions.tolist(), values[0].tolist())), unit)
```

```text
pressure [(90, 101300.0)] Pa
temperature [(9, 282.0), (4, 283.0)] K
frequency Hz
spectrum [(10.0, 6.0), (20.0, 7.0)] Pa
```

For a file you received, [inspect it first](../inspect.md).
In Python, `exchange.identify(path)` selects a reader
from the root declarations. Open it with that reader to check the
contents. The filename alone cannot tell you the format.

## Exchange a model or a prediction

A model contract lists each operation's inputs and results. A field
can be an input even though it has no row parameter role. Contracts
use fixed supports. A study can also describe moving points or a
changing set of sites.

The [duct example](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/examples/README.md#run-the-duct-receiver-in-five-languages)
in `formats/gamut2/examples` shows how to inspect a contract, request
two rows in a chosen order and
publish the application's answers. Gamut checks shapes, units and IDs.
The prediction names the declared model and query revisions. It cannot
tell you how the producer trained the model or whether the answers are
accurate.

## Move an existing study

Opening a file leaves its format unchanged. Use
[`exchange_migrate inspect`](../reference/command-line.md#gamut2-files)
from the native package to check what a new file could represent.
`lift` writes a separate file with its own ID. Keep both files and the
receipt for `restore`. The earlier `gamut-draft/2` files require a fresh
export from their producer.
