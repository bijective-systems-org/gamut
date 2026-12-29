# 11. Several meshes

One wind tunnel run can give pressures on a wing, temperatures at two probes
and a spectrum. They belong to the same run, and each quantity has a place of
its own.

| Quantity | Values per run | Where |
|---|---|---|
| Angle of attack, lift coefficient | one | the run |
| Pressure | one per cell | the mesh `wing` |
| Temperature | one per point | the mesh `probes`, points without cells |
| Spectrum | one per frequency | the axis `frequency` |

This needs [`gamut/2`](../concepts/formats.md). A `gamut/1` file has one mesh
and no axes.

## Writing

```python
wing = gamut.Mesh([[0.0, 0.0], [1.0, 0.0], [0.0, 1.0]],
                  ([5], [0, 3], [0, 1, 2]), cell_ids=[90])           # one triangle
probes = gamut.Mesh([[0.2, 0.3], [0.3, 0.6]], point_ids=[9, 4])      # points alone

with gamut.create("tunnel.gamut", format="gamut/2",
                  inputs={"angle": {"units": "degree", "role": "condition"}},
                  results={"cl": "1",
                           "pressure": {"units": "Pa", "mesh": "wing", "at": "cell"},
                           "temperature": {"units": "K", "mesh": "probes", "at": "node"},
                           "spectrum": {"units": "Pa", "axes": ["frequency"]}},
                  axes={"frequency": ([10.0, 20.0], "Hz")},
                  meshes={"wing": "m", "probes": "m"},
                  portion_marking="Example data for the design team") as study:
    study.add_run({"angle": 1.0, "cl": 0.44, "pressure": [1200.0],
                   "temperature": [280.0, 281.0], "spectrum": [4.0, 5.0]},
                  meshes={"wing": wing, "probes": probes}, row_id=7)
    study.add_run({"angle": 2.0, "cl": "failed", "pressure": [1300.0],
                   "temperature": [282.0, 283.0], "spectrum": [6.0, 7.0]}, row_id=12)
```

- `meshes` declares each mesh by name, and a result names its own with
  `"mesh"`. A run gives its meshes by the same names. Both are the same in
  every run here, so the second run leaves them out.
- `axes` declares positions other than nodes and cells: values with a unit,
  as here, a list of names such as `["real", "imaginary"]`, or a length
  alone. A result or input names its axes in order.
- `cell_ids` and `point_ids` are your own numbers for the cells and points,
  and `row_id` numbers the run. Each is stored exactly and counts from 0
  unless given. Give `row_id` for every run or for none.
- The second run has no lift coefficient. The reason, `"failed"`, is given in
  its place and stored.
- `portion_marking` is free text about who may see the file. Opening the file
  shows it on standard error, once per file.
- Nothing is on the disk until the `with` block ends. An error inside it
  leaves no file.

Use one row for measurements of the same case. To compare two solvers'
answers to that case, a row per solver with a common label of the role
`group` is easier to select.

## Reading

```python
with gamut.open("tunnel.gamut") as study:
    print(study)
    print("lift:", study.values("cl"), study.reasons("cl"))
    probes = study.mesh("probes", row_id=12)
    for number, point, kelvin in zip(probes.point_ids, probes.points, probes.point_data["temperature"]):
        print(f"probe {number} at {point} {probes.units}: {kelvin:g} K")
    at_20 = study.values("frequency") == 20.0
    print("spectrum at 20 Hz, run by run:", study.values("spectrum")[:, at_20].ravel(), "Pa")
```

```text
Study 'tunnel.gamut' (gamut/2)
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
lift: [0.44  nan] ['' 'failed']
probe 9 at [0.2 0.3] m: 282 K
probe 4 at [0.3 0.6] m: 283 K
spectrum at 20 Hz, run by run: [5. 7.] Pa
```

`rows` and `row` are positions, counted from 0. `row_ids` and `row_id` are the
numbers that the producer gave: here run 12 is at position 1. `mesh` takes the
name of the mesh where a study has several. It has one array for each field
that lives on it, and `point_ids` in the order of the points.

`reasons` has the shape of `values`, with `""` where a value is there. The
reason is `"not observed"`, `"failed"`, `"withheld"`, `"unspecified"` or `"not applicable"`
where one is missing.

## Say what the numbers mean

A name and a unit leave open what two engineers can take to be opposite. Say
it where the number is.

```python
with gamut.create("described.gamut", format="gamut/2",
                  inputs={"angle": {"units": "degree", "role": "condition", "lower": -5.0, "upper": 15.0,
                                    "description": "Angle of attack, positive nose up"}},
                  results={"ld": {"units": "1", "long_name": "L/D"},
                           "pressure": {"units": "Pa", "at": "cell",
                                        "description": "Gauge pressure, mean over the cell"}},
                  meshes={"wing": {"units": "m", "description": "Body axes: x aft, y up, origin at the nose"}}) as study:
    study.add_run({"angle": 1.0, "ld": 12.0, "pressure": [1200.0]}, mesh=wing)

with gamut.open("described.gamut") as study:
    print(study.describe("pressure").description)
    print(study.describe("ld").long_name, "for angles", study.describe("angle").bounds)
```

```text
Gauge pressure, mean over the cell
L/D for angles (-5.0, 15.0)
```

- **`description`** is for a sign convention, gauge or absolute pressure, a
  coordinate frame, or what a mean was taken over. An input, result, label,
  mesh, axis or constant can have one.
- **`long_name`** is a name for people, for a plot or a table. xarray uses it
  as the label of an axis.
- **`lower` and `upper`** say where the study is meant to be used. A run
  outside them is stored.
- **Uncertainty** is a result of its own that names what it describes
  ([uncertainty and gradients](06-uncertainty-and-gradients.md)). In `gamut/2`
  an input can have one too.
- **A label** has the role `design` or `condition` when its category was set,
  such as the turbulence model, and `result` when it was found, such as the
  flow regime.
- **Complex numbers** go on an axis with the labels `real` and `imaginary`.
  Say in the description which sign the phase has.

Descriptions and long names are in `gamut info`. They need `gamut/2`.

## Notes

- Equal IDs on two meshes imply no link between their points. State which
  points correspond with a
  [correspondence](exchange.md#pair-the-points-of-two-meshes).
- Rows with their own numbers, 7 and 12 here, let you
  [add results that arrive later](exchange.md#add-results-that-arrive-later).
- When all values are at hand, or are larger than memory, write the study
  [a column at a time](large-studies.md).

Source: [Python](https://github.com/bijective-systems-org/gamut/blob/main/examples/11_several_meshes.py).
[Run the examples](README.md#run-the-examples) with
`examples/11_several_meshes.py`.

Next: [studies larger than memory](large-studies.md).
