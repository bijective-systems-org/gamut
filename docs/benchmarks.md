# Benchmarks

Gamut combines compressed array storage with a defined simulation study:
inputs, meshes, results, units and run relationships. These benchmarks
measure the storage and read costs of that choice through the Python
interface. The [comparison](comparison.md) explains each format's purpose
and interoperability. Timings alone do not measure clarity or language
support.

All results on this page are historical. They were measured with Gamut
1.0.0.dev0 and 1.1.0, at the source commit given above each table. This
page has no measurements of Gamut 3.0.

HDF5 and netCDF-4 are Gamut's foundations. The matched h5py baseline below
reads the **same Gamut file**, with identical arrays, chunks and filters.
It measures direct storage access beside the study interface. The earlier
"HDF5, a group per run" result measures one custom layout and does not show
the limits of HDF5.

The Gamut files measured here are `gamut/1` files, with one exception. The
AirfRANS results predate the format's change of name, and the writer at
that commit identified its file as `mestra/1`. The labels were later
changed to Gamut without repeating the measurements.

A `gamut/2` file stores its values uncompressed and is written and read
whole, within the limits of its specification, so these partial-read and
size results do not apply to it. To choose between the formats, see
[exchanging studies](guide/exchange.md).

## Native simulation formats — 20 October 2026

Exodus II and CGNS are measured through their native C libraries, called
from Python. PhysicsNeMo-Mesh uses NVIDIA's official `Mesh.save` and
`Mesh.load` on CPU. The results apply to the stated layouts, libraries and
settings.

In this section, *One run* reads one node field for one run: the pressure
coefficient at every node. It excludes the coordinates, the cells and the
other field. [What the copies contain](#what-the-copies-contain) defines
every read.

### A geometry family

The capsule study has 1364 runs on 44 geometries sharing one topology:
6722 nodes and 6720 quadrilaterals, with pressure and heating from
engineering methods. It is not CFD validation. Each native file holds one
geometry and all 31 of its runs, avoiding a file per run.

<!-- results: capsule_native -->
Historical measurement with Gamut 1.1.0 at source commit `58ef5b1`. Recorded in `bench/results/capsule_native.json`.

| Format | Size | Write | One run | One node, every run | A region, every run | Runs by condition |
|---|---:|---:|---:|---:|---:|---:|
| **Gamut** | 66 MB | 1.39 s | 1.86 ms | 121 ms | 133 ms | 1.87 ms |
| **Gamut, 4 threads** | 66 MB | — | 1.92 ms | 25.2 ms | 26.6 ms | 2.02 ms |
| Exodus II, native defaults | 160 MB | 327 ms | 6.06 ms | 73.1 ms | 113 ms | 4.44 ms |
| Exodus II, gzip 1 + shuffle | 67.9 MB | 1.19 s | 5.74 ms | 183 ms | 225 ms | 4.35 ms |
| CGNS, native defaults | 167 MB | 485 ms | 22.7 ms | 836 ms | 844 ms | 4.16 ms |
| Storage baseline: same file via h5py | 66 MB | — | 492 µs | 126 ms | 138 ms | 310 µs |
<!-- end -->

Gamut and compressed Exodus II occupy about the same space. Gamut reads
the pressure coefficient of one run and queries this run table faster than
Exodus II and CGNS in these implementations. With native defaults,
Exodus II reads a node and a region across all runs faster than Gamut
on one thread. Gamut's four-thread reads reduce that cost. Both Exodus II
settings and CGNS write faster. The matched h5py row shows the fixed interface cost on
small reads and the similar decoding cost on large ones.

PhysicsNeMo-Mesh cannot represent this quadrilateral mesh, because its mesh
model requires simplices. Gamut, Exodus II and CGNS preserve the
quadrilaterals. The separate conversion case below includes
PhysicsNeMo-Mesh by triangulating the input for every format.

### The capsule with triangulated connectivity

This is a separate storage and read case. Each original quadrilateral
`[a,b,c,d]` is split into `[a,b,c]` and `[a,c,d]`, in source-cell order,
giving 13440 triangles. All 6722 nodes, 44 geometries, 1364 runs, nodal
values and run table entries are retained without interpolation. Every
format, including Gamut, is rewritten and timed on that transformed input.
No row below comes from the quadrilateral measurements.

<!-- results: capsule_tri_native -->
Historical measurement with Gamut 1.1.0 at source commit `5233f4d`. Recorded in `bench/results/capsule_tri_native.json`.

| Format | Size | Write | One run | One node, every run | A region, every run | Runs by condition |
|---|---:|---:|---:|---:|---:|---:|
| **Gamut** | 66.1 MB | 1.42 s | 1.95 ms | 119 ms | 122 ms | 1.85 ms |
| **Gamut, 4 threads** | 66.1 MB | — | 1.81 ms | 25.2 ms | 26.2 ms | 1.84 ms |
| Exodus II, native defaults | 162 MB | 716 ms | 5.91 ms | 74.1 ms | 113 ms | 4.37 ms |
| Exodus II, gzip 1 + shuffle | 68.1 MB | 1.17 s | 5.68 ms | 182 ms | 226 ms | 4.16 ms |
| CGNS, native defaults | 171 MB | 638 ms | 22.9 ms | 851 ms | 861 ms | 4.23 ms |
| PhysicsNeMo-Mesh (PMSH) | 168 MB | 398 ms | 4.94 ms | 29.2 ms | 30.9 ms | 4.37 ms |
| Storage baseline: same file via h5py | 66.1 MB | — | 486 µs | 127 ms | 131 ms | 319 µs |
<!-- end -->

In this case Gamut is smaller than PhysicsNeMo-Mesh and reads the pressure
coefficient of one run faster. PhysicsNeMo-Mesh writes faster, and it reads
a node or a region across every run faster than Gamut on one thread. With
four threads, Gamut's times for those two reads are close to
PhysicsNeMo-Mesh's. The condition query for PhysicsNeMo-Mesh, Exodus II and
CGNS reads their CSV and schema companions and does not open their mesh
files. These warm-cache results do not rank cold storage or GPU training.

These timings measure storing and reading the converted data. No solver is
rerun, no cell-derived quantities are transferred, and nonplanar
quadrilaterals need not describe the same surface after splitting. Reading
this converted case does not give PhysicsNeMo-Mesh native quadrilateral
support. [NVIDIA documents its simplicial mesh model
and automatic triangulation on import](https://docs.nvidia.com/physicsnemo/latest/user-guide/mesh/using_mesh.html).

### An airfoil sweep

The NACA 4412 sweep from XFOIL 6.99 has 363 runs on one fixed 160-node mesh
of line segments, with pressure coefficient and skin friction. Its
simplicial mesh permits the PhysicsNeMo-Mesh comparison without conversion.

<!-- results: xfoil_native -->
Historical measurement with Gamut 1.1.0 at source commit `beab197`. Recorded in `bench/results/xfoil_native.json`.

| Format | Size | Write | One run | One node, every run | A region, every run | Runs by condition |
|---|---:|---:|---:|---:|---:|---:|
| **Gamut** | 0.825 MB | 16.9 ms | 1.62 ms | 2.2 ms | 2.24 ms | 1.04 ms |
| **Gamut, 4 threads** | 0.825 MB | — | 1.4 ms | 1.37 ms | 1.4 ms | 1.07 ms |
| Exodus II, native defaults | 1.02 MB | 53 ms | 1.72 ms | 2.25 ms | 12.3 ms | 595 µs |
| Exodus II, gzip 1 + shuffle | 0.945 MB | 55.1 ms | 2.12 ms | 4.81 ms | 15.1 ms | 618 µs |
| CGNS, native defaults | 1.65 MB | 85.6 ms | 199 ms | 207 ms | 211 ms | 592 µs |
| PhysicsNeMo-Mesh (PMSH) | 0.96 MB | 39 ms | 1.16 ms | 1.13 ms | 1.18 ms | 576 µs |
| Storage baseline: same file via h5py | 0.825 MB | — | 865 µs | 1.44 ms | 1.42 ms | 186 µs |
<!-- end -->

For this small sweep, PhysicsNeMo-Mesh is faster than Gamut in all four
reads, while Gamut is smaller and writes faster. Direct h5py access and the
CSV run tables also answer the small numeric query faster than Gamut's
study interface. Gamut is not the fastest path for every operation.

### What the copies contain

The timed operations are the same for every format in a case:

| Operation | Capsule family | XFOIL sweep |
|---|---|---|
| One run | All nodal `pressure_coefficient` values for row 100 | All nodal `cp` values for row 100 |
| One node, every run | Node 3000 in every row | Node 12 in every row |
| A region, every run | Nodes 0–671 in every row | Nodes 0–79 in every row |
| Runs by condition | `mach > 20 and alpha > 0`, then `axial_force_coefficient` | `alpha > 5 and reynolds > 1000000`, then `cl` |

Positions here start at zero. The first three operations read the one field
named in the table and exclude coordinates and cells. Each operation sums
the values it reads and ignores NaNs, including missing failed-run results.
A PhysicsNeMo-Mesh mapping handle alone does not count as reading its data.

Every copy contains the same run table, node fields, coordinates and
connectivity, including missing results and failed-run labels. Native
copies include `runs.csv` (row to geometry and solution mapping) and
`schema.json` (the copied units and declarations), and the bytes of both
are counted. Constants, node labels, uncertainty, gradients and notes are
outside this common payload, so these are not whole-file archival
conversion tests.

Two checks compare the copies:

- Before any read is timed, an untimed check compares each copy with the
  input. It covers every node field in run and node order, the coordinates,
  the connectivity and the run table, with NaNs in the same places. The
  Gamut file is read for this check through the study interface on one
  thread.
- After timing, the sums returned by each read must agree within a relative
  tolerance of 10⁻¹² plus an absolute tolerance of 10⁻¹².

The first check establishes what each copy stores. The timed reads
themselves, including the four-thread and h5py reads, are checked only
through their sums. In both capsule cases the one-node sum is zero, so
agreement there is weak evidence for that read.

| Representation | Layout and settings |
|---|---|
| Gamut | One study, default chunks, shuffle and gzip level 1, with float64 fields |
| Exodus II | One netCDF-4 file per geometry. Each run is a time index, with float64 nodal variables. Native defaults are uncompressed. A second row enables gzip level 1 and shuffle through `ex_set_option` |
| CGNS | One HDF5-backed file per geometry, with a `FlowSolution_t` per run and float64 vertex fields, in native storage defaults without gzip |
| PhysicsNeMo-Mesh | One official `Mesh` per geometry. Each point field is a nodes × runs tensor, with float64 values and uncompressed memory-mapped storage |
| Same file via h5py | Gamut's actual datasets and slices, without the study interface or its metadata interpretation |

The use of Exodus II time indices, CGNS solution names and PhysicsNeMo-Mesh
tensor columns for parametric runs is a benchmark convention and not part
of those formats' standards. The CSV and schema companions supply the study
mapping. CGNS open traverses its solution tree, which matters for these
many-solution files. These benchmark bindings support no conclusion about
ordinary API ease. No GPU, training throughput or cloud access is measured.

Each read includes opening and closing the file and any CSV or schema
access it needs. Imports are outside the clocks. The native ctypes bindings
are constructed per operation, with that small setup cost included. Each
operation runs twice untimed, first to load its imports and then as a
warm-up, and five times timed. The tables show medians, with the minimum
and maximum in the JSON. Files are in the operating system's cache, so
these times measure library work and decoding and exclude cold disk
throughput. Writes are timed once from arrays already in memory. Runs are
serial, with BLAS and OpenMP limited to one thread. Gamut's four-thread row
uses four decompression workers for the field reads. Its condition query
opens the file on one thread, as in the row above it. Other desktop
applications were open, so small timing differences should not be ranked.

The three native cases ran on one machine with one set of packages:

<!-- results: machine_native -->
Apple M3, 8 GB memory, macOS-27.0.1-arm64-arm-64bit, Python 3.11.11, numpy 2.3.5, h5py 3.15.1, netCDF4 1.7.4, xarray 2026.2.0, zarr 3.1.6, pyarrow 23.0.1, pandas 2.3.3, pyvista 0.48.1, vtk 9.5.2, nvidia-physicsnemo 2.2.2, tensordict 0.15.2, torch 2.13.0.
<!-- end -->

For the triangulated case, the processor, memory and core count were
recorded on the same host after the run, because the benchmark process
could not read them.

The native libraries are CGNS 4.5.0 (64-bit `cgsize_t`) and Exodus 9.04,
distributed as VTK-prefixed libraries in this environment. Each case ran
from a different source commit, given above its table. All three commits
report package version 1.1.0. They can include changes absent from the
PyPI 1.1.0 wheel, which was not measured.

### Repeating the native comparisons

Install the benchmark dependencies in an isolated environment. Use actual
CGNS and Exodus II shared libraries and the ABI values in their installed
headers:

```bash
export CGNS_LIBRARY=/path/to/libcgns
export CGNS_INDEX_BYTES=8          # sizeof(cgsize_t), from cgnstypes.h
export EXODUS_LIBRARY=/path/to/libexodus
export EXODUS_API_VERSION=904     # EX_API_VERS_NODOT, from exodusII.h
export OMP_NUM_THREADS=1 OPENBLAS_NUM_THREADS=1
python bench/study_formats.py run naca4412.gamut WORK_DIR WORK_DIR/xfoil_native.json \
  --field cp --scalar cl --row 100 --node 12 --region 0:80 \
  --where 'alpha > 5 and reynolds > 1000000'
```

`docs/assets/hero_sweep.py` generates an XFOIL input. The capsule input is
private. Regenerated solver results can differ from the retained input, so
rerun all formats together and keep new rows out of these historical
tables. The bindings also accept the prefixed libraries supplied by VTK, except the Exodus II library of its Linux wheels. No
replacement serializer is used. `--formats` selects formats explicitly. For
an unchanged quadrilateral study, omit `pmsh`. To reproduce the separate
capsule conversion case, prepare the common input first, then run **all**
formats on it:

```bash
python bench/triangulate_quads.py capsule.gamut capsule-triangles.gamut > preparation.json
python bench/study_formats.py run capsule-triangles.gamut WORK_DIR WORK_DIR/capsule_tri_native.json
```

Preparation checks the complete retained arrays and records the source and
output hashes and the connectivity transformation. That receipt is also in
`capsule_tri_native.json`, and its source hash matches the input hash in
`capsule_native.json`. The scripts and results are in
[`bench/`](https://github.com/bijective-systems-org/gamut/tree/main/bench). `python bench/figures.py` regenerates the tables and figures.

## Reading the study, in the same vocabulary

[First file](first-file.md) writes and reads the same study in five
languages, with matching numeric output. The runnable
[reading-parts example](guide/08-reading-parts.md) selects converged runs,
reads a named surface region and prints its pressure in kilopascals. Those
examples demonstrate the interface. They do not score ease of use, and
other scientific formats also have metadata and language APIs.

## Earlier storage-layout measurements

The following results are retained from Gamut 1.0.0.dev0. The two studies
were measured at different source commits: the capsule family at `0893621`
and AirfRANS at `1cbf047`. They compare existing VTK files, VTKHDF and
several array and table layouts. Their package versions, omissions and
measurement method are given below. They were measured separately from the
native-format tables above, so do not calculate speed ratios between the
two sets.

## The two studies

The capsule family has 44 capsule shapes meshed with one topology by a
mapping tool, each run at 31 conditions (Mach number, angle of attack,
sideslip), with surface pressure and heating from engineering methods
(modified Newtonian pressure, laminar heating by Lees' similarity) on
6722 nodes. It has many runs, a small mesh, and a geometry per shape. It is
not public.

AirfRANS is public: 100 runs of the AirfRANS dataset (Bonnet et al.,
NeurIPS 2022, ODbL), two-dimensional RANS solutions around NACA 4-digit
airfoils from OpenFOAM, each on its own mesh of about 176000 nodes, with
pressure, velocity and turbulent viscosity at nodes and cells. The pressure
array, `p`, is pressure divided by density. The study has few runs, large
meshes, and a mesh per run. `bench/airfrans.py` fetches the same subset.

## Size on disk

<p align="center"><a href="assets/bench-size.svg"><img src="assets/bench-size.svg" alt="Size on disk of each format, relative to the folder of VTK files, measured with Gamut 1.0.0.dev0" width="680"></a></p>

## Reads

<p align="center"><a href="assets/bench-one-node.svg"><img src="assets/bench-one-node.svg" alt="Time to read the pressure coefficient at one node across every run of the capsule family, by format, measured with Gamut 1.0.0.dev0" width="680"></a></p>

<p align="center"><a href="assets/bench-one-run.svg"><img src="assets/bench-one-run.svg" alt="Time to read one run's points and pressure from AirfRANS, by format, measured with Gamut 1.0.0.dev0" width="680"></a></p>

### The capsule family

<!-- results: capsule -->
Historical measurement with Gamut 1.0.0.dev0 at source commit `0893621`. Recorded in `bench/results/capsule_incidence.json`.

| Format | Size | Write | Open | One run | One node, every run | A region, every run | Runs by condition |
|---|---:|---:|---:|---:|---:|---:|---:|
| **Gamut** | 66 MB | 1.19 s | 894 µs | 1.26 ms | 127 ms | 128 ms | 1.15 ms |
| **Gamut, 4 threads** | 66 MB | — | 896 µs | 1.26 ms | 38.8 ms | 40.3 ms | 1.18 ms |
| VTK folder | 419 MB | 10.7 s | 2.27 ms | 2.9 ms | 4.24 s | 3.89 s | 2.47 ms |
| VTK folder, zipped | 295 MB | 11.8 s | — | — | — | — | — |
| VTKHDF, a step per run | 79.1 MB | 1.32 s | 97 µs | 334 µs | 165 ms | 172 ms | 196 µs |
| HDF5, a group per run | 77.8 MB | 2.09 s | 293 µs | 279 µs | 88.3 ms | 93.7 ms | 74 ms |
| netCDF-4 (xarray) | 64.6 MB | 1.47 s | 5.61 ms | 58.1 ms | 57.2 ms | 78.9 ms | 5.95 ms |
| Zarr (xarray) | 67.5 MB | 179 ms | 2.41 ms | 5.01 ms | 4.75 ms | 5.61 ms | 3.82 ms |
| NumPy, a file per run | 254 MB | 6.92 s | 3.28 ms | 855 µs | 273 ms | 252 ms | 2.42 ms |
| NumPy arrays, uncompressed | 154 MB | 179 ms | 2.16 ms | 91 µs | 697 µs | 1.49 ms | 2.24 ms |
| Parquet, run table only | 0.14 MB | 447 ms | — | — | — | — | 1.32 ms |
<!-- end -->

### AirfRANS

The Gamut row measures a file identified as `mestra/1`, the format's name
at this commit. The result labels were renamed later, and the measurements
were not rerun.

<!-- results: airfrans -->
Historical measurement with Gamut 1.0.0.dev0 at source commit `1cbf047`. Recorded in `bench/results/airfrans.json`.

| Format | Size | Write | Open | One run | Runs by condition |
|---|---:|---:|---:|---:|---:|
| VTK folder | 1.46 GB | — | 330 µs | 124 ms | 420 µs |
| VTK folder, zipped | 976 MB | 42.4 s | — | — | — |
| **Gamut** | 710 MB | 55 s | 703 µs | 15.3 ms | 728 µs |
| HDF5, a group per run | 725 MB | 31.3 s | 84 µs | 16.3 ms | 2.99 ms |
<!-- end -->

## How it was measured

This section describes the earlier storage-layout measurements.

### Formats

Both studies compare four layouts:

- Gamut, with gzip level 1.
- The folder of VTK files the runs came as, with a `parameters.csv` of the
  run table. PyVista wrote the capsule files with its defaults. The
  AirfRANS files are the published ones.
- That folder, zipped.
- HDF5 written with h5py, a group per run. Each field is a dataset
  compressed with shuffle and gzip level 4, and the run's parameters are
  attributes.

The AirfRANS files carry three integer id arrays that the Gamut and HDF5
copies leave out.

The capsule family adds netCDF-4 and Zarr, both written by xarray with
default chunking, and the run table alone as Parquet. The netCDF-4 copy
uses shuffle and zlib level 4, and the Zarr copy its default zstd. netCDF-4
and Zarr have no standard layout for a set of different meshes, so they are
not used for AirfRANS.

The capsule family also has three more layouts. VTKHDF 2.2 holds the study
as an unstructured grid with one time step per run. Each shape's points are
stored once, each field is chunked a step at a time and compressed as the
HDF5 copy is, and the run table's number columns are field data. The
benchmark reads it with h5py. The other two are a compressed NumPy file per
run (`numpy.savez_compressed`) and one uncompressed `.npy` array per field,
read memory-mapped, each with a `parameters.csv`. The NumPy copies hold the
fields, the points and the run table, and omit the cells. CGNS is not part
of these earlier results.

### Reads

The reads differ between the two studies:

| Operation | Capsule family | AirfRANS |
|---|---|---|
| Open | Opens the study and counts its runs, and in some formats its fields or variables | Opens the study and counts its runs |
| One run | The `pressure_coefficient` values of row 100, without points or cells | The points and the nodal `p` values of row 50, without cells |
| One node, every run | `pressure_coefficient` at node 3000 in all 1364 runs | Not measured |
| A region, every run | `pressure_coefficient` at nodes 0–671 in all 1364 runs | Not measured |
| Runs by condition | Chooses runs with `mach > 20 and alpha > 0`, then reads and sums `axial_force_coefficient` | Chooses runs with `inflow_speed > 50 and angle_of_attack > 5`, then sums their row indices |

The AirfRANS query uses the inflow speed in m/s and the angle in degrees.
It reads no field data. In the VTK folder, pandas parses the full
`parameters.csv` table. For the single-run read, PyVista loads the
entire VTK file before the benchmark takes the values it needs.

### Timing

Each format is measured in a fresh process, so no library's cache serves
another. Each read opens and closes the file, as a script does. Times are
the median of five, after one untimed read. The files are in the operating
system's cache (clearing it needs administrator rights), so the times
measure decoding and library work and exclude cold disk throughput.

Writes are timed once. For the capsule family they start from arrays in
memory, except the zipped folder, which starts from the VTK files. For
AirfRANS every write starts from the published VTK files and includes
reading them.

From one run of the whole benchmark to the next, medians generally moved by
up to a third. During the capsule run another process used one of the
machine's eight cores part of the time. Against an earlier run without it,
every read's median was within 17%, faster or slower, except Parquet's
(893 µs then, 1.32 ms in the table). Those other runs are not among the
retained results.

### Agreement checks

After timing, the benchmark compares one number per data read across
formats. It skips *Open* and compares sums. A change in array order can
leave a sum unchanged. The numbers must agree within a
relative tolerance of 10⁻⁹ plus an absolute tolerance of 10⁻⁸.

For the capsule family each number is the sum of the values read. The
one-node sum is zero in every format, so agreement there is weak evidence
for that read. For AirfRANS, *One run* is the sum of the points and `p`
together, and *Runs by condition* is the sum of the chosen row indices.
Matching sums do not establish that every value or its position matches.
The native-format measurements add the ordered comparison described
[above](#what-the-copies-contain).

### Machine

Both studies ran on one machine with one set of packages:

<!-- results: machine -->
Apple M3, 8 GB memory, macOS-27.0.1-arm64-arm-64bit, Python 3.11.11, numpy 2.4.6, h5py 3.16.0, netCDF4 1.7.5, xarray 2026.9.0, zarr 3.1.6, pyarrow 26.0.0, pandas 3.0.6, pyvista 0.49.1, vtk 9.7.1.
<!-- end -->

The scripts are in [`bench/`](https://github.com/bijective-systems-org/gamut/tree/main/bench), the results beside them in
`bench/results/`, and this page's tables and figures are generated from
those results by `bench/figures.py`.
