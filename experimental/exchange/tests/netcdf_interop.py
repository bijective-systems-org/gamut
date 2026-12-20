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
COUNTS = np.array([2**53, 2**53 + 1], dtype="i8")
FLUX = np.array([[-0.0, 0.1], [np.nan, -1.25]], dtype="f4")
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
        f.generalisation_group = "run"
        for name in ("wall", "row", "gamut_xy"):
            f.createDimension(name, 2)

        def put(name, dims, data, **attrs):
            v = f.createVariable(name, data.dtype, dims, contiguous=True, endian="little")
            for key, value in attrs.items():
                v.setncattr(key, value)
            v[:] = data

        put("row", ("row",), ROWS)
        put("wall", ("wall",), SITES, gamut_kind="support")
        put("run", ("row",), np.array([0, 1], dtype="i8"), gamut_kind="label",
            gamut_role="group", gamut_labels="B/A", gamut_dtype="int64")
        put("fold", ("row",), np.array([1, 0], dtype="i4"), gamut_kind="label",
            gamut_role="split", gamut_labels="test/train")
        put("time", ("row",), np.array([0., 0.]), gamut_kind="scalar",
            units="s", gamut_role="time", gamut_run_group="run")
        put("gamut_points_wall", ("wall", "gamut_xy"), np.eye(2), gamut_kind="points", units="m")
        put("pressure", ("row", "wall"), VALUES, gamut_kind="node", units="Pa", gamut_support="wall")
        put("gamut_reason_pressure", ("row", "wall"), REASONS, gamut_kind="reasons")
        put("cycles", ("row",), COUNTS, gamut_kind="scalar", units="1", gamut_dtype="int64",
            gamut_role="design", gamut_lower=np.float64(-0.0), gamut_upper=np.float64(2**54))
        put("flux", ("row", "wall"), FLUX, gamut_kind="node", units="W m-2",
            gamut_support="wall", gamut_dtype="float32")
        put("gamut_reason_flux", ("row", "wall"), np.isnan(FLUX).astype("u1"), gamut_kind="reasons")


def check_copy(lib, src, dst):
    with lib.open_study(src) as study:
        np.testing.assert_equal(study.rows(), ROWS)
        np.testing.assert_equal(study.text("marking"), MARKING)
        np.testing.assert_equal(study.revision(), (4, None))
        np.testing.assert_equal(study.input("cycles"), ("design", (-0.0, 2**54)))
        np.testing.assert_equal(study.input("pressure"), None)
        np.testing.assert_equal(study.run_group("time"), "run")
        np.testing.assert_equal(study.generalisation_group(), "run")
        role, labels, codes = study.row_label("fold")
        np.testing.assert_equal((role, labels), ("split", ["test", "train"]))
        np.testing.assert_equal(codes, [1, 0])
        np.testing.assert_equal(codes.dtype, np.dtype("i4"))
        counts, codes = study.block("cycles", ROWS[::-1].copy())
        np.testing.assert_equal(counts.dtype, COUNTS.dtype)
        np.testing.assert_equal(counts, COUNTS[::-1])
        np.testing.assert_equal(codes, [0, 0])
        flux, codes = study.block("flux", ROWS)
        np.testing.assert_equal(flux.dtype, FLUX.dtype)
        np.testing.assert_equal(flux, FLUX)
        np.testing.assert_equal(codes, np.isnan(FLUX))
        study.create(dst)
    with netCDF4.Dataset(dst) as f:
        f.set_auto_maskandscale(False)
        np.testing.assert_equal(f.marking, MARKING)
        np.testing.assert_equal(f["cycles"].gamut_role, "design")
        np.testing.assert_equal(np.signbit(f["cycles"].gamut_lower), True)
        np.testing.assert_equal(f["cycles"].gamut_upper, 2**54)
        np.testing.assert_equal(f["row"][:], ROWS)
        np.testing.assert_equal(f.generalisation_group, "run")
        np.testing.assert_equal(f["time"].gamut_run_group, "run")
        for name, width, dictionary, codes in [("run", "i8", "B/A", [0, 1]),
                                               ("fold", "i4", "test/train", [1, 0])]:
            np.testing.assert_equal(f[name].gamut_labels, dictionary)
            np.testing.assert_equal(f[name].dtype, np.dtype(width))
            np.testing.assert_equal(f[name].dimensions, ("row",))
            np.testing.assert_equal(f[name][:], codes)
        np.testing.assert_equal(f["wall"][:], SITES)
        np.testing.assert_equal(f["pressure"].units, "Pa")
        np.testing.assert_equal(f["pressure"].dimensions, ("row", "wall"))
        np.testing.assert_equal(f["pressure"][:], VALUES)
        np.testing.assert_equal(np.signbit(f["pressure"][0, 1]), True)
        np.testing.assert_equal(f["gamut_reason_pressure"].dimensions, ("row", "wall"))
        np.testing.assert_equal(f["gamut_reason_pressure"][:], REASONS)
        for name, expected in (("cycles", COUNTS), ("flux", FLUX)):
            v = f[name]
            np.testing.assert_equal(v.gamut_dtype, expected.dtype.name)
            np.testing.assert_equal(v.dtype, expected.dtype)
            np.testing.assert_equal(v[:], expected)
        np.testing.assert_equal(np.signbit(f["flux"][0, 0]), True)
        np.testing.assert_equal(f["gamut_reason_flux"][:], np.isnan(FLUX))


def check_revision(lib, dst):
    def fill(s, row, dtype, labels):
        s.set_rows(np.array([row], dtype="i8"))
        s.add_row_label("run", "group", labels, np.array([row - 1], dtype=dtype))
        s.add_quantity("time", "s", np.array([0.]))
        s.declare_input("time", "time")
        s.set_run_group("time", "run")
        s.set_generalisation_group("run")

    with lib.new_study() as base:
        base.set_text("file_id", "runs")
        base.set_revision(1)
        fill(base, 1, "i4", ["B", "A"])
        with np.testing.assert_raises(ExchangeError):
            base.declare_input("time", "condition")
        np.testing.assert_equal(base.run_group("time"), "run")
        for conflict in ("dictionary", "width", "holdout", "run", "bounds", "none"):
            with lib.new_study() as batch:
                fill(batch, 2, "i8" if conflict == "width" else "i4",
                     ["A", "B"] if conflict == "dictionary" else ["B", "A"])
                if conflict == "holdout":
                    batch.set_generalisation_group(None)
                if conflict == "run":
                    batch.set_run_group("time", None)
                if conflict == "bounds":
                    batch.declare_input("time", "time", (0., 2.))
                if conflict == "none":
                    count, _ = base.create_revision(batch, 2, dst)
                    np.testing.assert_equal(count, 1)
                else:
                    with np.testing.assert_raises(ExchangeError) as error:
                        base.create_revision(batch, 2, dst)
                    np.testing.assert_equal(error.exception.rule, "R3")
                    np.testing.assert_equal(dst.exists(), False)
    with lib.open_study(dst) as study:
        np.testing.assert_equal(study.run_group("time"), "run")
        np.testing.assert_equal(study.generalisation_group(), "run")
        role, names, codes = study.row_label("run")
        np.testing.assert_equal((role, names), ("group", ["B", "A"]))
        np.testing.assert_equal(codes, [0, 1])


def check_conflicts(lib, src, dst):
    # Change one item in an otherwise valid netCDF file. A missing
    # attribute name selects the first observation in the dataset.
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
        ("cycles", "gamut_dtype", None, "X4"),
        ("flux", "gamut_dtype", "int64", "X4"),
        ("pressure", "gamut_dtype", "float32", "X4"),
        ("cycles", None, np.int64(netCDF4.default_fillvals["i8"]), "X8"),
        ("flux", None, np.float32(netCDF4.default_fillvals["f4"]), "X8"),
        ("/", "generalisation_group", "fold", "X3"),
        ("time", "gamut_run_group", "absent", "X3"),
        ("cycles", "gamut_run_group", "run", "X2"),
        ("fold", "gamut_labels", "test/test", "X7"),
        ("fold", "gamut_role", "role", "X2"),
        ("run", None, -1, "X7"),
        ("fold", None, 2, "X7"),
        ("run", "gamut_dtype", None, "X4"),
        ("run", "gamut_labels", None, "X2"),
        ("run", coords, [wall], "X6"),
        ("cycles", "gamut_lower", None, "X2"),
        ("cycles", "gamut_role", None, "X2"),
        ("cycles", "gamut_lower", np.float32(0), "X4"),
        ("cycles", "gamut_upper", np.array([1.0], dtype=">f8"), "X4"),
        ("cycles", "gamut_upper", np.array([[1.0]]), "X4"),
        ("cycles", "gamut_upper", np.float64(-1), "X7"),
        ("cycles", "gamut_lower", np.float64(-np.inf), "X8"),
        ("pressure", "scale_factor", 1.0, "X2"),
        ("pressure", "_FillValue", 12.0, "X2"),
    ]:
        shutil.copyfile(src, dst)
        with h5py.File(dst, "r+") as f:
            if attr is None:
                f[name][0] = value
            else:
                attrs = f[name].attrs
                if attr in attrs:
                    del attrs[attr]
                if isinstance(value, str) and attr != "marking":
                    attrs.create(attr, value, dtype=h5py.string_dtype("utf-8", len(value)))
                elif value is not None:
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
        check_revision(library, Path(folder) / "revision.nc")
        check_conflicts(library, source, Path(folder) / "conflict.nc")
