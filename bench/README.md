# Benchmarks

The scripts behind [docs/benchmarks.md](../docs/benchmarks.md). The
retained results are historical and were measured with Gamut 1.0.0.dev0 and
1.1.0. None measures Gamut 3.0.

`shared_mesh.py` and `changing_mesh.py` write a study in several formats
from the same data and measure each format in a fresh process. They save a
JSON result with the machine and the versions.

```bash
pip install "bijective-gamut[vtk]" h5py netCDF4 xarray zarr pyarrow

# A study on one mesh (any gamut file with a shared mesh):
python bench/shared_mesh.py run STUDY.gamut WORK_DIR WORK_DIR/NAME.json

# A folder of VTK runs on their own meshes; this fetches 100 runs of
# AirfRANS (1.5 GB) by range requests from its 10 GB zip:
python bench/airfrans.py AIRFRANS_DIR
python bench/changing_mesh.py run AIRFRANS_DIR WORK_DIR WORK_DIR/airfrans.json

# The page's tables and figures, from bench/results/:
python bench/figures.py
```

Both scripts skip *Open* and compare one number per data read across
formats, within a relative tolerance of 10⁻⁹ plus an absolute tolerance of
10⁻⁸. The number is a sum of the values read, except in the condition query
of `changing_mesh.py`, which sums the chosen row indices and reads no
field data. These checks do not compare arrays in order.

`shared_mesh.py` reads the pressure coefficient by default. Its options
choose other reads for another study, and `--help` lists them. The capsule
family on the page is not public. Any shared-mesh study can be measured the
same way.

Run one benchmark at a time on an otherwise quiet machine, with the work
directory on the machine's own disk.

## Provenance

Each result records the package versions and, as `source`, the commit of
the checkout the script ran from. `(modified)` after the commit marks
uncommitted changes to the core, the Python layer or the benchmark scripts.
`figures.py` prints the Gamut version and commit above each table. It
refuses to describe results from different environments with one machine
line.

`results/airfrans.json` was measured at a commit whose writer identified
its file as `mestra/1`, before the format was renamed. Its labels were
changed to Gamut later, without repeating the measurement.

## Scaling

`scaling.py` times Gamut alone as studies grow: run tables to a million
rows, one shared mesh to 1000 runs or 100000 nodes, and a mesh per run.
It writes each study, reads it the common ways and validates it, and saves
the times as JSON. Run it once for each build of the core you compare.

```bash
python bench/scaling.py WORK_DIR WORK_DIR/scaling-NAME.json
```

## Native simulation formats

`study_formats.py` adds native Exodus II and CGNS files, official
PhysicsNeMo-Mesh serialization, and a matched h5py read of the Gamut file
itself. It measures scalar node fields on a shared topology with one cell
type. Every geometry has one native file containing all its runs, with CSV
and schema companions counted in its size. These are benchmark layouts, not
new converter products.

Before timing, the complete ordered fields, meshes and run tables must match
the input. The Gamut file is read for that check through the study interface
on one thread. After timing, the sums from each read must agree within a
relative tolerance of 10⁻¹² plus an absolute tolerance of 10⁻¹². The timed
reads themselves, including the four-thread and h5py reads, are checked
only through those sums.

Use an isolated environment with numpy, pandas, h5py, Gamut and, for
PhysicsNeMo-Mesh, nvidia-physicsnemo and its dependencies. Native libraries
are explicit:

```bash
export CGNS_LIBRARY=/path/to/libcgns
export CGNS_INDEX_BYTES=8        # cgsize_t in that installation's cgnstypes.h
export EXODUS_LIBRARY=/path/to/libexodus
export EXODUS_API_VERSION=904   # EX_API_VERS_NODOT in that exodusII.h
export OMP_NUM_THREADS=1 OPENBLAS_NUM_THREADS=1
python bench/study_formats.py run naca4412.gamut WORK_DIR WORK_DIR/xfoil_native.json \
  --field cp --scalar cl --row 100 --node 12 --region 0:80 \
  --where 'alpha > 5 and reynolds > 1000000'
```

Library names and extensions depend on the platform. The bindings also
accept VTK's prefixed native libraries, except Exodus II in its Linux wheels. The ABI values must match those
libraries and are not inferred from a filename. `Mesh.save` and `Mesh.load`
are used unchanged, on CPU. Reads consume the tensors, so opening a mapping
handle alone is not counted as a read. PhysicsNeMo-Mesh requires simplices
and cannot preserve the capsule's quadrilaterals. For the unchanged
quadrilateral capsule study, select
`--formats gamut gamut_threads exodus exodus_gzip cgns h5py`.

The separate converted case uses two triangles per quadrilateral, with
unchanged nodes and nodal results. Prepare it once and run every format on
that input:

```bash
python bench/triangulate_quads.py capsule.gamut capsule-triangles.gamut > preparation.json
python bench/study_formats.py run capsule-triangles.gamut WORK_DIR WORK_DIR/capsule_tri_native.json
```

The preparation receipt records both hashes and the split order. No solver
is rerun, and the new connectivity need not describe the same nonplanar
surface. Only the common benchmark payload is copied, with no cell results.
Keep the original quadrilateral and converted triangle measurements
separate.

Do not add newly measured rows to an older result file. Run all selected
formats together, keep input and source hashes and package versions, and
regenerate `docs/benchmarks.md` and its figures with
`python bench/figures.py`.
