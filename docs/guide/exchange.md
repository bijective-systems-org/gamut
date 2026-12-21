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

[Build the 3.0 release candidate from source](../install.md) for both
formats. The published 2.3.2 package has no `gamut.exchange`.

- Use `gamut.create` and `gamut.open` for `gamut/1`. Choose it for
  compression, appending runs or reading parts of a large field. The
  [command line](../reference/command-line.md) works with these files.
- Use `gamut.exchange` for `gamut/2`. Choose it for multiple supports,
  named axes, explicit correspondence or models with field inputs.
  A revision writes a new file. The reader loads the whole study into
  memory. Study values are uncompressed. The numeric content is limited
  to 2 GiB, and peak memory can exceed that. A support has at most
  16,777,216 stored sites, summed over instances for changing sites.
  Check [all limits](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/SPEC.md#5-limits)
  in section 5 of `formats/gamut2/SPEC.md` before collecting a large study.

## Write two runs

Run this example in an empty directory with the Python package from
Gamut 3.0. Row IDs, site IDs and cell IDs are integers. Keep them as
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

    # One triangle. Its connectivity lists site IDs in order.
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

The temperature and spectrum both have shape `(2, 2)`. Use the declarations
to tell them apart. An application can convert temperatures after reading
their units. It also decides how to handle the producer's marking.

## Read one run by ID

Continue in the same session. Select the second run by its ID and keep
the declared site order. A reason code of zero means the value is present.

```python
with exchange.open_study("tunnel.nc") as study:
    unit, support, dims = study.describe("temperature")
    _, ids, points = study.support(support)
    values, reasons = study.block("temperature", rows[1:])
    assert not reasons.any()
    print(list(zip(ids.tolist(), values[0].tolist())), unit)
    assert study.describe("spectrum")[1] is None
    assert study.describe("pressure")[2][1][0] == "cells"
```

```text
[(9, 282.0), (4, 283.0)] K
```

For an unfamiliar file, `exchange.identify(path)` selects a reader
from the root declarations. Open it with that reader to check the
contents. The filename alone cannot tell you the format.

## Exchange a model or a prediction

A model contract lists each operation's inputs and results. A field
can be an input even though it has no row parameter role. Contracts
use fixed supports. A study can also describe moving points or a
changing set of sites.

The [duct example](https://github.com/bijective-systems-org/gamut/tree/main/formats/gamut2/examples)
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
