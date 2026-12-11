# Benchmarks

The scripts behind [docs/benchmarks.md](../docs/benchmarks.md). Each writes
a study in every format from the same data, measures each format in a fresh
process, checks that each read's values sum to the same total in every
format, and saves a JSON result with the machine and the versions.

```bash
pip install "bijective-gamut[vtk]" h5py netCDF4 xarray zarr pyarrow

# A study on one mesh (a Gamut file with a shared mesh whose geometry is fixed or per group):
python bench/shared_mesh.py run STUDY.gamut WORK_DIR bench/results/NAME.json

# A folder of VTK runs on their own meshes; this fetches 100 runs of
# AirfRANS (1.5 GB) by range requests from its 10 GB zip:
python bench/airfrans.py AIRFRANS_DIR
python bench/changing_mesh.py run AIRFRANS_DIR WORK_DIR bench/results/airfrans.json

# The page's tables and figures, from bench/results/:
python bench/figures.py
```

`shared_mesh.py` reads pressure by default; `--field`, `--row`, `--node`,
`--region`, `--where` and `--scalar` choose other reads for another study.
The capsule family on the page is not published (it is not the capsule
aeroheating dataset the README links); any such study can be compared the
same way.

Run one benchmark at a time on an otherwise quiet machine, with the work
directory on the machine's own disk.

`append_space.py` measures the size of a file appended a row at a time, reopened for each (SPEC.md section 11.4).

## Scaling

`scaling.py` times Gamut alone as studies grow: run tables to a million
rows, one shared mesh to 1000 runs or 100000 nodes, and a mesh per run.
It writes each study, reads it the common ways and validates it, and saves
the times as JSON. Run it once for each build of the core you compare.

```bash
python bench/scaling.py WORK_DIR bench/results/scaling-NAME.json
```

## Native simulation formats

`study_formats.py` measures Exodus II and CGNS result files written by
their own C libraries, PhysicsNeMo-Mesh files written by `Mesh.save`, and
an h5py read of the Gamut file itself. It takes scalar node fields on a
shared topology with one cell type. Each geometry is one file holding all
its runs, with the run table beside it in `runs.csv` and `schema.json`,
counted in its size. Every copy is read back whole and must match the
source before any read is timed.

Use an environment of its own with numpy, pandas, h5py, Gamut and, for
PhysicsNeMo-Mesh, nvidia-physicsnemo and its dependencies. The native
libraries are named explicitly:

```bash
export CGNS_LIBRARY=/path/to/libcgns
export CGNS_INDEX_BYTES=8        # cgsize_t in that installation's cgnstypes.h
export EXODUS_LIBRARY=/path/to/libexodus
export EXODUS_API_VERSION=904   # EX_API_VERS_NODOT in that exodusII.h
export OMP_NUM_THREADS=1 OPENBLAS_NUM_THREADS=1
python bench/study_formats.py run naca4412.gamut WORK_DIR bench/results/xfoil_native.json \
  --field cp --scalar cl --row 100 --node 12 --region 0:80 \
  --where 'alpha > 5 and reynolds > 1000000'
```

Library names and extensions depend on the platform; the bindings also
take the libraries VTK ships with a `vtk` prefix. `CGNS_INDEX_BYTES` and
`EXODUS_API_VERSION` must match those libraries; nothing infers them from
a file name.
PhysicsNeMo-Mesh is written and read with `Mesh.save` and `Mesh.load` on
the CPU, and each read sums the tensors it gets, so that their data is
read and not only mapped. PhysicsNeMo-Mesh stores simplices only: for a
study of quadrilaterals, such as the capsule family, select
`--formats gamut gamut_threads exodus exodus_gzip cgns h5py`.

To bring PhysicsNeMo-Mesh into such a study, split each quadrilateral into
two triangles, keeping the nodes and nodal results, and run every format
on the result:

```bash
python bench/triangulate_quads.py capsule.gamut capsule-triangles.gamut > preparation.json
python bench/study_formats.py run capsule-triangles.gamut WORK_DIR bench/results/capsule_tri_native.json
```

The preparation record holds both files' hashes and the split order. Keep
the quadrilateral and triangle results in separate files;
[what the measurements cover](../docs/benchmarks.md#what-these-measurements-cover)
says what the split changes.

Do not add newly measured rows to an older result file. Run all the
selected formats together, keep the input and source hashes and the
package versions, set the day of the run in `MEASURED` in
`bench/figures.py` (a result file holds no date), and regenerate
`docs/benchmarks.md` and its figures with `python bench/figures.py`.
