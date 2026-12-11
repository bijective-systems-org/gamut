# Benchmarks

Three cases, each written in every format that can hold it and read back
the same ways:

- **A capsule family of 1364 runs.** A Gamut file takes 66 MB, about as
  much as Exodus II with gzip and 0.4 times as much as uncompressed
  Exodus II or CGNS. Gamut reads one run 3 to 12 times faster than those
  three, and writes the family more slowly (1.4 s, against 0.3 to 1.2 s).
  Reading one node across every run, it is 1.7 times slower than
  uncompressed Exodus II on one thread and 2.9 times faster on four.
- **The same capsules split into triangles**, which PhysicsNeMo-Mesh
  needs. Gamut's file is 0.4 times the size of PhysicsNeMo-Mesh's
  memory-mapped files, and Gamut reads one run 2.5 times faster.
  PhysicsNeMo-Mesh writes 3.6 times faster, and reads one node across
  every run 4 times faster than Gamut on one thread and 1.2 times slower
  than Gamut on four.
- **An airfoil sweep of 363 runs** on a 160-node mesh. Gamut's file is
  the smallest and the fastest to write. PhysicsNeMo-Mesh reads 1.4 to
  1.9 times faster than Gamut on one thread, and faster than Gamut on
  four.

These were measured on 20 October 2026 on an Apple M3, with Gamut built
from source between releases 1.1.0 and 1.2.0;
[what these measurements cover](#what-these-measurements-cover) gives
their limits. The
[earlier measurements](#earlier-storage-layout-measurements-17-and-18-october-2026)
compare Gamut with VTK files, VTKHDF, HDF5, netCDF-4, Zarr, NumPy arrays
and Parquet.

<figure>
  <img src="assets/bench-study.svg" alt="File size and read times of Exodus II, CGNS and PhysicsNeMo-Mesh relative to Gamut, for the capsule family split into triangles and the airfoil sweep." width="760">
  <figcaption>Each format's size and read times relative to Gamut on one thread, on the capsule family split into triangles and on the airfoil sweep.</figcaption>
</figure>

## Native simulation formats, 20 October 2026

Exodus II and CGNS are written and read through their own C libraries,
called from Python, and PhysicsNeMo-Mesh through NVIDIA's `Mesh.save` and
`Mesh.load`, on the CPU. The last row of each table reads the Gamut
file's own datasets with h5py, without Gamut's interface.

### A geometry family

The capsule study ([described below](#the-two-studies)) has 1364 runs: 44
shapes meshed with one topology of 6722 nodes and 6720 quadrilaterals,
each run at 31 conditions. Each Exodus II and CGNS file holds one shape
and its 31 runs.

<!-- results: capsule_native -->
| Format | Size (MB) | Write (ms) | One run (ms) | One node, every run (ms) | A region, every run (ms) | Runs by condition (ms) |
|---|---:|---:|---:|---:|---:|---:|
| **Gamut** | 66.0 | 1391 | 1.86 | 121 | 133 | 1.87 |
| **Gamut, 4 threads** | 66.0 | — | 1.92 | 25 | 27 | 2.02 |
| Exodus II, native defaults | 160.0 | 327 | 6.06 | 73 | 113 | 4.44 |
| Exodus II, gzip 1 + shuffle | 67.9 | 1186 | 5.74 | 183 | 225 | 4.35 |
| CGNS, native defaults | 166.7 | 485 | 22.68 | 836 | 844 | 4.16 |
| Storage baseline: same file via h5py | 66.0 | — | 0.49 | 126 | 138 | 0.31 |
<!-- end -->

Gamut and compressed Exodus II take about the same space. Gamut reads a
whole run, and the runs chosen by condition, faster than Exodus II and
CGNS. Each of Gamut's default chunks here holds four whole runs, so
reading one node or a region across every run decompresses every chunk:
uncompressed Exodus II does these reads faster than Gamut on one thread,
and Gamut on four threads is the fastest. CGNS opens a file by
traversing its tree of solutions, here one per run. The h5py row reads
the same file as Gamut does: on the small reads Gamut takes 1.4 to 1.6 ms
more, the cost of its interface, and on the large ones the two are within
4% of each other.

### The capsule with triangulated connectivity

PhysicsNeMo-Mesh stores simplices only: points, segments, triangles and
tetrahedra ([NVIDIA's mesh model](https://docs.nvidia.com/physicsnemo/latest/user-guide/mesh/using_mesh.html)).
For this case each quadrilateral `[a,b,c,d]` of the capsule is split into
`[a,b,c]` and `[a,c,d]`, in source-cell order, giving 13440 triangles on
the same 6722 nodes, with the same nodal values and run table. Every
format is written and measured again on this input, Gamut included.

<!-- results: capsule_tri_native -->
| Format | Size (MB) | Write (ms) | One run (ms) | One node, every run (ms) | A region, every run (ms) | Runs by condition (ms) |
|---|---:|---:|---:|---:|---:|---:|
| **Gamut** | 66.1 | 1421 | 1.95 | 119 | 122 | 1.85 |
| **Gamut, 4 threads** | 66.1 | — | 1.81 | 25 | 26 | 1.84 |
| Exodus II, native defaults | 162.3 | 716 | 5.91 | 74 | 113 | 4.37 |
| Exodus II, gzip 1 + shuffle | 68.1 | 1169 | 5.68 | 182 | 226 | 4.16 |
| CGNS, native defaults | 171.4 | 638 | 22.89 | 851 | 861 | 4.23 |
| PhysicsNeMo-Mesh (PMSH) | 168.4 | 398 | 4.94 | 29 | 31 | 4.37 |
| Storage baseline: same file via h5py | 66.1 | — | 0.49 | 127 | 131 | 0.32 |
<!-- end -->

Gamut's file is 0.4 times the size of PhysicsNeMo-Mesh's, and Gamut
reads one run 2.5 times faster. PhysicsNeMo-Mesh writes 3.6 times faster,
and reads one node across every run 4 times faster than Gamut on one
thread and 1.2 times slower than Gamut on four. Relative to Gamut, the
sizes and read times of Exodus II and CGNS are within 12% of what they
are on the quadrilaterals.

### An airfoil sweep

The NACA 4412 sweep behind the README's picture has 363 XFOIL 6.99 runs
on one fixed mesh of 160 nodes joined by line segments, which
PhysicsNeMo-Mesh stores as they are, with pressure coefficient and skin
friction.

<!-- results: xfoil_native -->
| Format | Size (kB) | Write (ms) | One run (ms) | One node, every run (ms) | A region, every run (ms) | Runs by condition (µs) |
|---|---:|---:|---:|---:|---:|---:|
| **Gamut** | 825 | 16.9 | 1.62 | 2.20 | 2.24 | 1042 |
| **Gamut, 4 threads** | 825 | — | 1.40 | 1.37 | 1.40 | 1071 |
| Exodus II, native defaults | 1018 | 53.0 | 1.72 | 2.25 | 12.27 | 595 |
| Exodus II, gzip 1 + shuffle | 945 | 55.1 | 2.12 | 4.81 | 15.15 | 618 |
| CGNS, native defaults | 1647 | 85.6 | 198.61 | 206.94 | 210.51 | 592 |
| PhysicsNeMo-Mesh (PMSH) | 960 | 39.0 | 1.16 | 1.13 | 1.18 | 576 |
| Storage baseline: same file via h5py | 825 | — | 0.86 | 1.44 | 1.42 | 186 |
<!-- end -->

On this small study PhysicsNeMo-Mesh reads faster than Gamut, and Gamut's
file is the smallest. The h5py read of the same file, and the other
formats' run tables read from CSV, answer the runs-by-condition query
faster than Gamut's interface does.

### What these measurements cover

- One machine, an Apple M3 with 8 GB of memory, with every file already
  in the operating system's cache: the times are of library work and
  decoding, not of reading a disk. Reads from a cold disk or over a
  network, GPUs and training throughput were not measured.
- Exodus II holds each run as a time step, CGNS as a solution and
  PhysicsNeMo-Mesh as a column of each field's tensor. That is this
  benchmark's convention, not part of those formats, and their
  runs-by-condition read takes the run table from a CSV file beside them.
- PhysicsNeMo-Mesh was measured with `Mesh.save` only. Its Zarr writer
  (`physicsnemo.mesh.io.to_zarr`), which compresses with zstd, was not
  measured.
- Splitting the capsule's quadrilaterals changes its connectivity only:
  no solver was run again, and the two triangles of a nonplanar
  quadrilateral need not describe the surface it did.
- Each copy holds the study's run table, node fields, coordinates and
  connectivity, but not its constants, node labels, uncertainty,
  gradients or notes, so these are not tests of converting whole files.
- Releases from 1.2.0 on, whose core reads compressed data itself, a
  chunk at a time, have not been measured.
- Other desktop applications were open during the runs, so small
  differences between two formats should not be read as a ranking.

### What the copies contain

The timed reads are the same for every format in a case:

| Read | Capsule family | Airfoil sweep |
|---|---|---|
| One run | All nodal `pressure_coefficient` values for row 100 | All nodal `cp` values for row 100 |
| One node, every run | Node 3000 in every row | Node 12 in every row |
| A region, every run | Nodes 0–671 in every row | Nodes 0–79 in every row |
| Runs by condition | `mach > 20 and alpha > 0`, then `axial_force_coefficient` | `alpha > 5 and reynolds > 1000000`, then `cl` |

Positions start at zero. Field reads leave out coordinates and cells. Each
read sums the values it returns, skipping missing values such as a failed
run's results, so that every value is read: opening a PhysicsNeMo-Mesh
file maps its tensors without reading them.

Every copy holds the same run table, node fields, coordinates and
connectivity, with missing results and failed-run labels. Beside the
Exodus II, CGNS and PhysicsNeMo-Mesh files, `runs.csv` gives each run's
file and its time step or solution, and `schema.json` the units and
declarations; both are counted in the size. Before any read is timed,
each copy is read back whole and compared with the source: every array,
mesh and table, in order, with missing values in place.

| Copy | Layout and settings |
|---|---|
| Gamut | One study, default chunks, shuffle and gzip level 1; float64 fields |
| Exodus II | One netCDF-4 result file per geometry, each run a time step, with float64 nodal variables; uncompressed by default, and with gzip level 1 and shuffle, set through `ex_set_option`, in the second Exodus II row |
| CGNS | One HDF5-based file per geometry, with a `FlowSolution_t` per run and float64 vertex fields; the library's default storage, without gzip |
| PhysicsNeMo-Mesh | One `Mesh` per geometry, saved by `Mesh.save`; each point field a nodes × runs tensor of float64, memory-mapped and uncompressed |
| Same file via h5py | Gamut's own datasets and slices, read without the study interface |

### How they were measured

Each read opens and closes the file and reads any CSV or JSON file it
needs. Imports are outside the clocks; the ctypes bindings to the CGNS
and Exodus libraries are made inside each read, and their small cost is
included. Each read runs twice untimed, then five times timed: the tables
give the median, and the JSON files also hold the fastest and the
slowest. Writes are timed once, from arrays already in memory. The
formats are measured one after another, each in a fresh process, with
numerical libraries held to one thread (`OMP_NUM_THREADS=1`,
`OPENBLAS_NUM_THREADS=1`); "Gamut, 4 threads" reads the same file with
four decompression threads.

<!-- results: machine_native -->
Apple M3, 8 GB, macOS-27.0.1-arm64-arm-64bit; Python 3.11.11; gamut 1.1.0, numpy 2.3.5, h5py 3.15.1, netCDF4 1.7.4, xarray 2026.2.0, zarr 3.1.6, pyarrow 23.0.1, pandas 2.3.3, pyvista 0.48.1, vtk 9.5.2, nvidia-physicsnemo 2.2.2, tensordict 0.15.2, torch 2.13.0; Gamut built from 58ef5b1 (the capsule family), 5233f4d (the triangulated capsule) and beab197 (the airfoil sweep), all measured on 20 October 2026. For the triangulated capsule, the processor, memory and core count were read on the same machine after the run.
<!-- end -->

The CGNS library is 4.5.0, with a 64-bit `cgsize_t`, and the Exodus
library 9.04, both as VTK ships them, with a `vtk` prefix.

### Repeating the native comparisons

Install the benchmark's dependencies in an environment of their own, and
point it at the CGNS and Exodus shared libraries, with the values their
installed headers give:

```bash
export CGNS_LIBRARY=/path/to/libcgns
export CGNS_INDEX_BYTES=8          # sizeof(cgsize_t), from cgnstypes.h
export EXODUS_LIBRARY=/path/to/libexodus
export EXODUS_API_VERSION=904     # EX_API_VERS_NODOT, from exodusII.h
export OMP_NUM_THREADS=1 OPENBLAS_NUM_THREADS=1
python bench/study_formats.py run naca4412.gamut WORK_DIR bench/results/xfoil_native.json \
  --field cp --scalar cl --row 100 --node 12 --region 0:80 \
  --where 'alpha > 5 and reynolds > 1000000'
```

`docs/assets/hero_sweep.py` writes the airfoil sweep; the capsule input
is private. A solver run again can give results that differ from these
inputs, so measure every format together rather than adding rows to
these results. The bindings also take the libraries VTK ships with a
`vtk` prefix. `--formats` chooses the formats; for a study of
quadrilaterals, leave out `pmsh`. The triangulated case is prepared
first, then every format is run on it:

```bash
python bench/triangulate_quads.py capsule.gamut capsule-triangles.gamut > preparation.json
python bench/study_formats.py run capsule-triangles.gamut WORK_DIR bench/results/capsule_tri_native.json
```

The preparation checks every retained array and records both files'
hashes and the split, and `capsule_tri_native.json` carries that record.

## Earlier storage-layout measurements, 17 and 18 October 2026

These compare Gamut with the VTK files a study comes as, VTKHDF, and
array and table layouts. They were measured with Gamut 1.0.0.dev0, before
the 1.0.0 release, with other package versions and the method below, so
compare their times with each other and not with the native tables above.

### The two studies

The capsule family is a Bijective Systems study: 44 capsule shapes meshed
with one topology by a mapping tool, each run at 31 conditions (Mach number, angle of
attack, sideslip), with surface pressure and heating from engineering
methods (modified Newtonian pressure, laminar heating by Lees' similarity)
on 6722 nodes. It has many runs, a small mesh, and a geometry per shape.
It is not published, and it is not the
[capsule aeroheating dataset](https://huggingface.co/datasets/bijective/capsule-aeroheating)
that the README links, a separate study.

AirfRANS is public: 100 runs of the AirfRANS dataset (Bonnet et al.,
NeurIPS 2022; ODbL), two-dimensional RANS solutions around NACA 4-digit
airfoils from OpenFOAM, each on its own mesh of about 176000 nodes, with
pressure, velocity and turbulent viscosity at nodes and cells. It has few
runs, large meshes, and a mesh per run. `bench/airfrans.py` fetches the
same subset.

### Size and read times

<figure>
  <img src="assets/bench-size.svg" alt="Size on disk of each format, relative to the folder of VTK files" width="680">
  <figcaption>Size on disk of each copy of the two studies, each bar scaled to the folder of VTK files the study came as; Gamut in blue.</figcaption>
</figure>

<figure>
  <img src="assets/bench-one-node.svg" alt="Time to read one node across every run of the capsule family, by format" width="680">
  <figcaption>Time to read one node's pressure in all 1364 runs of the capsule family, median of five, on a logarithmic axis; Gamut in blue.</figcaption>
</figure>

<figure>
  <img src="assets/bench-one-run.svg" alt="Time to read one run's points and pressure from AirfRANS, by format" width="680">
  <figcaption>Time to read one run's points and pressure from AirfRANS, whose runs each have a mesh of their own, median of five; Gamut in blue.</figcaption>
</figure>

#### The capsule family

<!-- results: capsule -->
| Format | Size (MB) | Write (s) | Open (ms) | One run (ms) | One node, every run (ms) | A region, every run (ms) | Runs by condition (ms) |
|---|---:|---:|---:|---:|---:|---:|---:|
| **Gamut** | 66.04 | 1.19 | 0.894 | 1.26 | 127.4 | 128.4 | 1.15 |
| **Gamut, 4 threads** | 66.04 | — | 0.896 | 1.26 | 38.8 | 40.3 | 1.18 |
| VTK folder | 419.28 | 10.69 | 2.268 | 2.90 | 4242.5 | 3892.8 | 2.47 |
| VTK folder, zipped | 294.84 | 11.76 | — | — | — | — | — |
| VTKHDF, a step per run | 79.12 | 1.32 | 0.097 | 0.33 | 165.5 | 171.5 | 0.20 |
| HDF5, a group per run | 77.77 | 2.09 | 0.293 | 0.28 | 88.3 | 93.7 | 74.04 |
| netCDF-4 (xarray) | 64.57 | 1.47 | 5.611 | 58.11 | 57.2 | 78.9 | 5.95 |
| Zarr (xarray) | 67.47 | 0.18 | 2.406 | 5.01 | 4.7 | 5.6 | 3.82 |
| NumPy, a file per run | 254.18 | 6.92 | 3.277 | 0.86 | 272.9 | 252.3 | 2.42 |
| NumPy arrays, uncompressed | 154.18 | 0.18 | 2.157 | 0.09 | 0.7 | 1.5 | 2.24 |
| Parquet, run table only | 0.14 | 0.45 | — | — | — | — | 1.32 |
<!-- end -->

#### AirfRANS

<!-- results: airfrans -->
| Format | Size (MB) | Write (s) | Open (µs) | One run (ms) | Runs by condition (µs) |
|---|---:|---:|---:|---:|---:|
| VTK folder | 1463 | — | 330 | 123.9 | 420 |
| VTK folder, zipped | 976 | 42.4 | — | — | — |
| **Gamut** | 710 | 55.0 | 703 | 15.3 | 728 |
| HDF5, a group per run | 725 | 31.3 | 84 | 16.3 | 2992 |
<!-- end -->

### How the earlier runs were measured

#### Formats

Gamut; the folder of VTK files the runs came as (written by PyVista with
its defaults for the capsule family, the published files for AirfRANS)
with a `parameters.csv` of the run table; that folder zipped; HDF5 written
with h5py, a group per run, with each field a dataset compressed with
shuffle and gzip level 4 and the run's parameters as attributes; netCDF-4
written by xarray with netCDF's default chunking, compressed by the
benchmark with shuffle and zlib level 4; Zarr written by xarray with
Zarr's default chunking and compression (zstd); and the run table alone
as Parquet. Gamut uses shuffle and gzip level 1. netCDF and Zarr have no
standard layout for a set of different meshes, so they appear for the
capsule family only. The AirfRANS files carry three integer id arrays
that the Gamut and HDF5 copies leave out.

For the capsule family there are three more. VTKHDF 2.2 holds the study
as an unstructured grid with one time step per run: each shape's points
stored once, each field chunked a step at a time and compressed as the
HDF5 copy is, and the run table's number columns as field data; VTK's own
reader opens it, and the benchmark reads it with h5py. A compressed NumPy
file per run (`numpy.savez_compressed`) and one uncompressed `.npy` array
per field, read memory-mapped, each come with a `parameters.csv`. The
NumPy copies hold the fields, the points and the run table, but not the
cells. CGNS was not part of these runs; the native comparison above
measures it through its C library.

#### What each read does

*Open* opens the study and lists what it holds. *One run* reads one run's
pressure (with its points, for AirfRANS). *One node, every run* and *a
region, every run* read the pressure at one node, or at 672 consecutive
nodes, in all 1364 runs. *Runs by condition* chooses the runs with Mach
number above 20 and positive angle of attack and reads a result of each;
for AirfRANS it chooses the runs with inflow speed above 50 m/s and angle
of attack above 5°, and reads no result.

#### Timing

Each format is measured in a fresh process, so no library's cache serves
another. Each read opens and closes the file, as a script does. Times are
the median of five, after one untimed read. The files are in the
operating system's cache (clearing it needs administrator rights), so the
times measure decoding and library work rather than the disk. Writes are
timed once, from arrays in memory (the capsule family) or from the
published VTK files (AirfRANS, where every format reads them). During the
capsule run another process used one of the machine's eight cores part
of the time. Against the run before it, without that process
(`capsule_incidence.json` as committed in `fa46d1f`), every read's median
was within 17%, faster or slower, except Parquet's (893 µs then, 1.32 ms
in this run).

The run checks that, for every read but opening, the values each format
returns sum to the same total, to a relative 10⁻⁹; it does not compare
them value by value. At node 3000 of the capsule family the values sum to
zero, so on that read the check cannot tell the formats apart.

#### Machine

<!-- results: machine -->
Apple M3, 8 GB, macOS-27.0.1-arm64-arm-64bit; Python 3.11.11; gamut 1.0.0.dev0, numpy 2.4.6, h5py 3.16.0, netCDF4 1.7.5, xarray 2026.9.0, zarr 3.1.6, pyarrow 26.0.0, pandas 3.0.6, pyvista 0.49.1, vtk 9.7.1; Gamut built from 0893621 (the capsule family, 18 October 2026) and 1cbf047 (AirfRANS, 17 October 2026).
<!-- end -->

The scripts are in [`bench/`](https://github.com/bijective-systems-org/gamut/tree/main/bench), the results beside them in
`bench/results/`, and this page's tables and figures are generated from
those results by `bench/figures.py`.
