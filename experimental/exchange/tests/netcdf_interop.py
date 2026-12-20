"""Write with netCDF-C, copy via Gamut, read the result with netCDF-C."""

from pathlib import Path
import shutil
import sys
import tempfile

import h5py
import netCDF4
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "examples"))
from exchange_ctypes import ExchangeError, Library


ROWS = np.array([2**53 + 1, 17], dtype="i8")
SITES = np.array([7, 3], dtype="i8")
MARKING = "Example — équipe A "
VALUES = np.array([[0.0, -0.0], [12.0, np.nan]])
REASONS = np.array([[0, 0], [0, 2]], dtype="u1")


def write(path):
    # Equal extents ensure a reader cannot infer axis order from lengths.
    with netCDF4.Dataset(path, "w", format="NETCDF4", clobber=False) as f:
        f.gamut_draft = "gamut-draft/2"
        f.file_id = "duct"
        f.revision = np.int64(4)
        f.marking = MARKING.encode("utf-8")  # NC_CHAR, including the final space
        for name in ("wall", "row", "gamut_xy"):
            f.createDimension(name, 2)

        def put(name, dims, data, **attrs):
            v = f.createVariable(name, data.dtype, dims, contiguous=True, endian="little")
            for key, value in attrs.items():
                v.setncattr(key, value)
            v[:] = data

        put("row", ("row",), ROWS)
        put("wall", ("wall",), SITES, gamut_kind="support")
        put("gamut_points_wall", ("wall", "gamut_xy"), np.eye(2), gamut_kind="points", units="m")
        put("pressure", ("row", "wall"), VALUES, gamut_kind="node", units="Pa", gamut_support="wall")
        put("gamut_reason_pressure", ("row", "wall"), REASONS, gamut_kind="reasons")


def check_copy(lib, src, dst):
    with lib.open_study(src) as study:
        np.testing.assert_equal(study.rows(), ROWS)
        np.testing.assert_equal(study.text("marking"), MARKING)
        np.testing.assert_equal(study.revision(), (4, None))
        study.create(dst)
    with netCDF4.Dataset(dst) as f:
        f.set_auto_maskandscale(False)
        np.testing.assert_equal(f.marking, MARKING)
        np.testing.assert_equal(f["row"][:], ROWS)
        np.testing.assert_equal(f["wall"][:], SITES)
        np.testing.assert_equal(f["pressure"].units, "Pa")
        np.testing.assert_equal(f["pressure"].dimensions, ("row", "wall"))
        np.testing.assert_equal(f["pressure"][:], VALUES)
        np.testing.assert_equal(np.signbit(f["pressure"][0, 1]), True)
        np.testing.assert_equal(f["gamut_reason_pressure"].dimensions, ("row", "wall"))
        np.testing.assert_equal(f["gamut_reason_pressure"][:], REASONS)


def check_conflicts(lib, src, dst):
    # Change only the extra netCDF declarations. All attached HDF5 scales,
    # quantities and values still agree with each other.
    coords = "_Netcdf4Coordinates"
    dim = "_Netcdf4Dimid"
    with h5py.File(src) as f:
        row = f["row"].attrs[dim]
        wall = f["wall"].attrs[dim]
    for name, attr, value, rule in [
        ("pressure", coords, [wall, row], "X6"),
        ("gamut_reason_pressure", coords, [wall, row], "X6"),
        ("wall", coords, [row], "X6"),
        ("wall", dim, row, "X6"),
        ("wall", dim, np.int32(9), "X6"),
        ("row", dim, None, "X6"),
        ("pressure", coords, None, "X6"),
        ("pressure", dim, wall, "X6"),
        ("pressure", dim, np.array([row], dtype="i4"), "X4"),
        ("/", dim, row, "X6"),
        ("gamut_xy", coords, [row], "X6"),
        ("pressure", coords, np.array([-1, wall], dtype="i4"), "X6"),
        ("pressure", coords, [row], "X4"),
        ("pressure", coords, [[row, wall]], "X4"),
        ("pressure", coords, np.array([row, wall], dtype="i8"), "X4"),
        ("/", "revision", np.array([[4]], dtype="i8"), "X4"),
        ("/", "revision", np.array([4], dtype="i4"), "X4"),
        ("/", "revision", np.array([4], dtype=">i8"), "X4"),
        ("/", "marking", "variable text", "X4"),
        ("/", "revision", np.array([4, 5], dtype="i8"), "X4"),
        ("pressure", "scale_factor", 1.0, "X2"),
        ("pressure", "_FillValue", 12.0, "X2"),
    ]:
        shutil.copyfile(src, dst)
        with h5py.File(dst, "r+") as f:
            attrs = f[name].attrs
            if attr in attrs:
                del attrs[attr]
            if value is not None:
                attrs[attr] = value
        try:
            with lib.open_study(dst):
                raise AssertionError(f"accepted {name} {attr} = {value}")
        except ExchangeError as e:
            if e.rule != rule:
                raise AssertionError(f"expected {rule} for {name} {attr} = {value}") from e


if __name__ == "__main__":
    library = Library(sys.argv[1])
    with tempfile.TemporaryDirectory() as folder:
        source = Path(folder) / "source.nc"
        write(source)
        check_copy(library, source, Path(folder) / "copy.nc")
        check_conflicts(library, source, Path(folder) / "conflict.nc")
