"""Write with netCDF-C, copy via Gamut, read the result with netCDF-C."""

from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

import h5py
import netCDF4
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "examples"))
from exchange_ctypes import ExchangeError, Library, MESH_LABELS, ROW_LABELS


ROWS = np.array([2**53 + 1, 17], dtype="i8")
SITES = np.array([7, 3], dtype="i8")
COUNTS = np.array([2**53, 2**53 + 1], dtype="i8")
FLUX = np.array([[-0.0, 0.1], [np.nan, -1.25]], dtype="f4")
MARKING = "Example — équipe A "
VALUES = np.array([[0.0, -0.0], [12.0, np.nan]])
REASONS = np.array([[0, 0], [0, 2]], dtype="u1")


def write(path, *, pressure_storage=None, fill=True, fills=None):
    # Equal extents ensure a reader cannot infer axis order from lengths.
    with netCDF4.Dataset(path, "w", format="NETCDF4", clobber=False) as f:
        if not fill:
            f.set_fill_off()
        f.setncattr("format", "gamut/2")
        f.file_id = "duct"
        f.revision = np.int64(4)
        f.marking = MARKING.encode("utf-8")  # NC_CHAR, including the final space
        f.generalisation_group = "run"
        for name in ("wall", "row", "gamut_xy"):
            f.createDimension(name, 2)

        def put(name, dims, data, **attrs):
            storage = pressure_storage if name == "pressure" and pressure_storage else {"contiguous": True}
            if fills and name in fills:
                storage = {**storage, "fill_value": fills[name]}
            v = f.createVariable(name, data.dtype, dims, endian="little", **storage)
            for key, value in attrs.items():
                v.setncattr(key, value)
            v[...] = data

        put("row", ("row",), ROWS)
        # Rank zero is distinct from one observation or one component.
        put("serial", (), np.array(2**53 + 1, dtype="i8"), gamut_kind="constant",
            units="1", gamut_dtype="int64")
        put("area", (), np.array(-0., dtype="f4"), gamut_kind="constant",
            units="m2", gamut_dtype="float32")
        put("wall", ("wall",), SITES, gamut_kind="support")
        put("run", ("row",), np.array([0, 1], dtype="i8"), gamut_kind="label",
            gamut_role="group", gamut_labels="B/A", gamut_dtype="int64")
        put("fold", ("row",), np.array([1, 0], dtype="i4"), gamut_kind="label",
            gamut_role="split", gamut_labels="test/train")
        put("time", ("row",), np.array([0., 0.]), gamut_kind="scalar",
            units="s", gamut_role="time", gamut_run_group="run")
        put("gamut_points_wall", ("wall", "gamut_xy"), np.eye(2), gamut_kind="points", units="m")
        # Declare the statistic before its target. Link by name in both directions.
        put("low", ("row", "wall"), np.zeros((2, 2)), gamut_kind="node", units="Pa",
            gamut_support="wall", gamut_of="pressure", gamut_statistic="quantile",
            gamut_q=np.float64(0.05), gamut_method="ordered observations")
        put("spread", ("row", "wall"), np.array([[-0., 1.], [2., 3.]], dtype="f4"),
            gamut_kind="node", gamut_dtype="float32", units="Pa", gamut_support="wall",
            gamut_of="pressure", gamut_statistic="std")
        put("pressure", ("row", "wall"), VALUES, gamut_kind="node", units="Pa", gamut_support="wall")
        put("slope", ("row", "wall"), np.eye(2), gamut_kind="node", units="Pa s-1",
            gamut_support="wall", gamut_of="pressure", gamut_with_respect_to="time")
        put("gamut_reason_pressure", ("row", "wall"), REASONS, gamut_kind="reasons")
        put("cycles", ("row",), COUNTS, gamut_kind="scalar", units="1", gamut_dtype="int64",
            gamut_role="design", gamut_lower=np.float64(-0.0), gamut_upper=np.float64(2**54))
        put("flux", ("row", "wall"), FLUX, gamut_kind="node", units="W m-2",
            gamut_support="wall", gamut_dtype="float32", gamut_round_bits=np.int64(22))
        put("gamut_reason_flux", ("row", "wall"), np.isnan(FLUX).astype("u1"), gamut_kind="reasons")


def check_copy(lib, src, dst):
    with lib.open_study(src) as study:
        np.testing.assert_equal(study.rows(), ROWS)
        np.testing.assert_equal(study.text("marking"), MARKING)
        np.testing.assert_equal(study.revision(), (4, None))
        np.testing.assert_equal(study.input("cycles"), ("design", (-0.0, 2**54)))
        np.testing.assert_equal(study.input("pressure"), None)
        np.testing.assert_equal(study.round_bits("pressure"), None)
        np.testing.assert_equal(study.describe("serial"), ("1", None, []))
        np.testing.assert_equal(study.constant("serial")[()], 2**53 + 1)
        np.testing.assert_equal(study.constant("area").dtype, np.dtype("f4"))
        np.testing.assert_equal(np.signbit(study.constant("area")), True)
        np.testing.assert_equal(study.relation("pressure"), None)
        np.testing.assert_equal(study.relation("low"), dict(
            of="pressure", statistic="quantile", q=0.05, method="ordered observations"))
        np.testing.assert_equal(study.relation("slope"), dict(of="pressure", with_respect_to="time"))
        with np.testing.assert_raises(ExchangeError):
            study.block("area", ROWS)
        with np.testing.assert_raises(ExchangeError):
            study.quantity("serial")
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
        np.testing.assert_equal(study.round_bits("flux"), 22)
        np.testing.assert_equal(flux.dtype, FLUX.dtype)
        np.testing.assert_equal(flux, FLUX)
        np.testing.assert_equal(codes, np.isnan(FLUX))
        study.create(dst)
    with netCDF4.Dataset(dst) as f:
        f.set_auto_maskandscale(False)
        np.testing.assert_equal(f.getncattr("format"), "gamut/2")
        np.testing.assert_equal("gamut_draft" in f.ncattrs(), False)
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
        np.testing.assert_equal(f["area"].dimensions, ())
        np.testing.assert_equal(f["area"].dtype, np.dtype("f4"))
        np.testing.assert_equal(np.signbit(f["area"][...]), True)
        np.testing.assert_equal(f["serial"].dimensions, ())
        np.testing.assert_equal(f["serial"].getValue(), 2**53 + 1)
        np.testing.assert_equal(f["low"].gamut_q, 0.05)
        np.testing.assert_equal(f["low"].gamut_method, "ordered observations")
        np.testing.assert_equal(f["low"].gamut_of, "pressure")
        np.testing.assert_equal(f["slope"].gamut_with_respect_to, "time")
        np.testing.assert_equal(f["pressure"].units, "Pa")
        np.testing.assert_equal(f["flux"].gamut_round_bits, 22)
        np.testing.assert_equal(f["flux"][:].tobytes(), FLUX.tobytes())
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


def fill_state(dataset):
    return dataset.id.get_create_plist().fill_value_defined()


def check_fill(lib, folder):
    # In fill mode netCDF-C sets each variable's HDF5 fill value to the
    # default of its own type; without fill it leaves HDF5's default.
    source = folder / "fill.nc"
    write(source)
    with h5py.File(source) as f:
        for name, kind in (("row", "i8"), ("pressure", "f8"), ("flux", "f4"), ("cycles", "i8"),
                           ("fold", "i4"), ("gamut_reason_pressure", "u1")):
            np.testing.assert_equal(fill_state(f[name]), h5py.h5d.FILL_VALUE_USER_DEFINED)
            np.testing.assert_equal(f[name].fillvalue, netCDF4.default_fillvals[kind])
    with lib.open_study(source, check="all"):
        pass
    unfilled = folder / "no-fill.nc"
    write(unfilled, fill=False)
    with h5py.File(unfilled) as f:
        np.testing.assert_equal(fill_state(f["pressure"]), h5py.h5d.FILL_VALUE_DEFAULT)
    check_copy(lib, unfilled, folder / "no-fill-copy.nc")

    # Any other fill value, kept in the creation properties alone once its
    # _FillValue is removed. Each variable holds a value equal to it, or the
    # fill is the default of another type.
    changed = folder / "custom-fill.nc"
    for k, (name, value) in enumerate((
            ("pressure", np.float64(0.)), ("pressure", np.float64(-0.)),
            ("pressure", np.float64(np.nan)), ("flux", np.float32(-0.)),
            ("cycles", np.int64(netCDF4.default_fillvals["i4"])),
            ("fold", np.int32(0)), ("gamut_reason_pressure", np.uint8(0)))):
        changed.unlink(missing_ok=True)
        write(changed, fills={name: value})
        if k == 0:
            with np.testing.assert_raises(ExchangeError) as error:
                with lib.open_study(changed, check="all"):
                    raise AssertionError("accepted _FillValue")
            np.testing.assert_equal(error.exception.rule, "X2")
        with h5py.File(changed, "r+") as f:
            del f[name].attrs["_FillValue"]
            np.testing.assert_equal(fill_state(f[name]), h5py.h5d.FILL_VALUE_USER_DEFINED)
        with np.testing.assert_raises(ExchangeError) as error:
            with lib.open_study(changed, check="all"):
                raise AssertionError(f"accepted {name} fill {value!r}")
        np.testing.assert_equal(error.exception.rule, "X5")
        if "fill value" not in error.exception.message:
            raise AssertionError(error.exception.message)


def check_support_dimensions(lib, folder):
    # Two supports share one coordinate scale. Equal lengths of the volume
    # and its site axis make a transposition invisible in the extents.
    points = {"rake": np.array([[0.], [0.25], [0.5]]),
              "wing": np.arange(9, dtype="f8").reshape(3, 3),
              "tail": np.array([[3., 2., 1.]])}
    scales = {"rake": "gamut_x", "wing": "gamut_xyz", "tail": "gamut_xyz"}
    for variant in ("good", "unused", "swapped", "wrong", "populated", "fill"):
        src = folder / f"coordinates-{variant}.nc"
        with netCDF4.Dataset(src, "w", format="NETCDF4", clobber=False) as f:
            f.setncattr("format", "gamut/2")
            f.createDimension("row", 1)
            f.createVariable("row", "i8", ("row",), contiguous=True)[:] = [17]
            f.createDimension("gamut_x", 1)
            f.createDimension("gamut_xyz", 3)
            if variant == "unused":
                f.createDimension("gamut_xy", 2)
            for name, data in points.items():
                f.createDimension(name, len(data))
                ids = f.createVariable(name, "i8", (name,), contiguous=True)
                ids.gamut_kind = "support"
                ids[:] = np.arange(len(data))
                dims = (name, scales[name])
                if variant == "swapped" and name == "wing":
                    dims = dims[::-1]
                if variant == "wrong" and name == "rake":
                    dims = (name, "row")
                v = f.createVariable("gamut_points_" + name, "f8", dims, contiguous=True)
                v.gamut_kind = "points"
                v.units = "m"
                v[:] = data
        if variant == "populated":
            with h5py.File(src, "r+") as f:
                f["gamut_xyz"][:] = [12., 16., 19.]
        if variant == "fill":
            with h5py.File(src, "r+") as f:
                v, scale = f["gamut_points_rake"], f["gamut_x"]
                v.dims[1].detach_scale(scale)
                del f["gamut_x"]
                other = f.create_dataset("gamut_x", (1,), dtype=scale.dtype, fillvalue=-1.)
                other.make_scale(scale.attrs["NAME"])
                other.attrs["_Netcdf4Dimid"] = scale.attrs["_Netcdf4Dimid"]
                v.dims[1].attach_scale(other)
        if variant != "good":
            with np.testing.assert_raises(ExchangeError) as error:
                with lib.open_study(src, check="all"):
                    raise AssertionError(f"accepted {variant} scale")
            np.testing.assert_equal(error.exception.rule, "X6")
            if variant in ("fill", "populated"):
                expected = "custom fill" if variant == "fill" else "stored values"
                if expected not in error.exception.message:
                    raise AssertionError(error.exception.message)
            continue
        dst = folder / "coordinates-copy.nc"
        with lib.open_study(src) as study:
            for name, data in points.items():
                np.testing.assert_equal(study.support(name)[2], data)
            study.create(dst)
        with netCDF4.Dataset(dst) as f:
            np.testing.assert_equal(set(f.dimensions), {"row", "gamut_x", "gamut_xyz", *points})
            for name, data in points.items():
                v = f["gamut_points_" + name]
                np.testing.assert_equal(v.dimensions, (name, scales[name]))
                np.testing.assert_equal(v[:], data)


def check_cells(lib, folder):
    # All three ID spaces overlap. Equal dimensions on row, cells and
    # coordinates cannot substitute for one another.
    high = 2**53 + 1
    sites = np.array([high, 7, 6, 3, 9], dtype="i8")
    points = np.array([[0., 1.], [1., 0.], [0., 0.], [2., 0.], [1., 1.]])
    arrays = {
        "cells": ("cells", np.array([high, 17], dtype="i8")),
        "cell_types": ("cells", np.array([5, 7], dtype="u1")),
        "cell_offsets": ("cell_boundary", np.array([0, 3, 7], dtype="i8")),
        "cell_nodes": ("cell_entry", np.array([7, 3, 9, 6, 7, 9, high], dtype="i8")),
    }

    def key(name):
        return "gamut_" + name + "_plate"

    failures = {"wrong_scale": "X6", "wrong_type": "X4", "missing": "X2",
                "orphan": "X2", "populated": "X6"}
    for variant in ("good", *failures):
        src = folder / f"cells-{variant}.nc"
        with netCDF4.Dataset(src, "w", format="NETCDF4", clobber=False) as f:
            f.setncattr("format", "gamut/2")
            for name, size in (("row", 2), ("plate", 5), ("gamut_xy", 2),
                               (key("cells"), 2), (key("cell_boundary"), 3),
                               (key("cell_entry"), 7)):
                f.createDimension(name, size)
            f.createVariable("row", "i8", ("row",), contiguous=True)[:] = ROWS
            ids = f.createVariable("plate", "i8", ("plate",), contiguous=True)
            ids.gamut_kind = "support"
            ids[:] = sites
            xyz = f.createVariable("gamut_points_plate", "f8", ("plate", "gamut_xy"),
                                   contiguous=True)
            xyz.gamut_kind, xyz.units = "points", "m"
            xyz[:] = points
            for name, (dim, data) in arrays.items():
                if (variant, name) in (("missing", "cell_nodes"), ("orphan", "cells")):
                    continue
                axis = "row" if (variant, name) == ("wrong_scale", "cell_types") else key(dim)
                dtype = "i4" if (variant, name) == ("wrong_type", "cell_types") else data.dtype
                v = f.createVariable(key(name), dtype, (axis,), contiguous=True)
                v.gamut_kind = name
                v[:] = data
            if variant == "good":
                dims = ("row", key("cells"))
                flux = f.createVariable("flux", "f4", dims, contiguous=True)
                flux.gamut_kind, flux.gamut_support = "cell", "plate"
                flux.gamut_dtype, flux.units = "float32", "W m-2"
                flux.gamut_vector, flux.gamut_component = "heat", "y"
                flux[:] = FLUX
                # Same vector and axes, different precision and missingness.
                across = f.createVariable("across", "f8", dims, contiguous=True)
                across.gamut_kind, across.gamut_support = "cell", "plate"
                across.units = "W m-2"
                across.gamut_vector, across.gamut_component = "heat", "x"
                across[:] = [[-0., 3.], [4., 5.]]
                reasons = f.createVariable("gamut_reason_flux", "u1", dims, contiguous=True)
                reasons.gamut_kind = "reasons"
                reasons[:] = np.isnan(FLUX)
                zone = f.createVariable("zone", "i8", ("plate",), contiguous=True)
                zone.gamut_kind, zone.gamut_support = "node_label", "plate"
                zone.gamut_dtype = "int64"
                zone[:] = np.array([-7, high, 42, 42, 0], dtype="i8")
                patch = f.createVariable("patch", "i4", (key("cells"),), contiguous=True)
                patch.gamut_kind, patch.gamut_support = "cell_label", "plate"
                patch.gamut_labels = "wall/outlet/inlet"
                patch[:] = [2, 0]
        if variant == "populated":
            with h5py.File(src, "r+") as f:
                f[key("cell_boundary")][:] = [0., 1., 2.]
        if variant != "good":
            with np.testing.assert_raises(ExchangeError) as error:
                with lib.open_study(src, check="all"):
                    raise AssertionError(variant)
            np.testing.assert_equal(error.exception.rule, failures[variant])
            continue
        dst = folder / "cells-copy.nc"
        with lib.open_study(src) as study:
            np.testing.assert_equal(set(study.names(MESH_LABELS)), {"zone", "patch"})
            np.testing.assert_equal(study.names(ROW_LABELS), [])
            np.testing.assert_equal(study.mesh_label("zone"),
                                    ("plate", "sites", None, np.array([-7, high, 42, 42, 0])))
            np.testing.assert_equal(study.mesh_label("patch"),
                                    ("plate", "cells", ["wall", "outlet", "inlet"], np.array([2, 0])))
            np.testing.assert_equal(study.component("across"), ("heat", "x"))
            np.testing.assert_equal(study.component("flux"), ("heat", "y"))
            values, codes = study.cell_block("flux", "plate", ROWS)
            np.testing.assert_equal(values, FLUX)
            np.testing.assert_equal(codes, np.isnan(FLUX))
            cells = study.cells("plate")
            for actual, (_, data) in zip(cells, arrays.values(), strict=True):
                np.testing.assert_equal(actual, data)
            study.create(dst)
        with netCDF4.Dataset(dst) as f:
            flux = f["flux"]
            zone, patch = f["zone"], f["patch"]
            np.testing.assert_equal(zone.dimensions, ("plate",))
            np.testing.assert_equal(patch.dimensions, (key("cells"),))
            np.testing.assert_equal(zone.gamut_kind, "node_label")
            np.testing.assert_equal(patch.gamut_kind, "cell_label")
            np.testing.assert_equal(zone.gamut_support, "plate")
            np.testing.assert_equal(patch.gamut_support, "plate")
            np.testing.assert_equal("gamut_labels" in zone.ncattrs(), False)
            np.testing.assert_equal(patch.gamut_labels, "wall/outlet/inlet")
            np.testing.assert_equal(zone.dtype, np.dtype("i8"))
            np.testing.assert_equal(patch.dtype, np.dtype("i4"))
            np.testing.assert_equal(zone[:], [-7, high, 42, 42, 0])
            np.testing.assert_equal(patch[:], [2, 0])
            np.testing.assert_equal(flux.dimensions, ("row", key("cells")))
            np.testing.assert_equal(flux.gamut_kind, "cell")
            np.testing.assert_equal(flux.gamut_support, "plate")
            np.testing.assert_equal(flux.dtype, FLUX.dtype)
            np.testing.assert_equal((flux.gamut_vector, flux.gamut_component), ("heat", "y"))
            other = f["across"]
            np.testing.assert_equal((other.gamut_vector, other.gamut_component), ("heat", "x"))
            np.testing.assert_equal(other.dtype, np.dtype("f8"))
            np.testing.assert_equal(np.signbit(other[0, 0]), True)
            np.testing.assert_equal(flux[:].tobytes(), FLUX.tobytes())
            np.testing.assert_equal(f["gamut_reason_flux"].dimensions, flux.dimensions)
            np.testing.assert_equal(f["gamut_reason_flux"][:], np.isnan(FLUX))
            for name, (dim, data) in arrays.items():
                v = f[key(name)]
                np.testing.assert_equal(v.dimensions, (key(dim),))
                np.testing.assert_equal(v.gamut_kind, name)
                np.testing.assert_equal(v.dtype, data.dtype)
                np.testing.assert_equal(v[:], data)

    check_changes(lib, dst, folder / "component-invalid.nc", [
        ("flux", "gamut_vector", None, "X2"),
        ("flux", "gamut_component", None, "X2"),
        ("flux", "gamut_component", "", "X2"),
        ("flux", "gamut_component", "x", "X2"),
        ("flux", "gamut_component", "z", "X3"),
        ("flux", "gamut_component", "t", "X2"),
        ("flux", "units", "W", "X9"),
        ("patch", "gamut_component", "x", "X2"),
    ])

    for name, i, wrong, rule in (("cells", 1, -1, "X7"), ("cells", 1, high, "X7"),
                                 ("cell_offsets", 0, 1, "X14"), ("cell_offsets", 1, -1, "X14"),
                                 ("cell_offsets", 1, 4, "X14"), ("cell_offsets", 2, 5, "X14"),
                                 ("cell_offsets", 2, 8, "X14"), ("cell_types", 0, 0, "X14"),
                                 ("cell_nodes", 0, 1, "X14")):
        broken = folder / "cells-invalid.nc"
        shutil.copyfile(dst, broken)
        with h5py.File(broken, "r+") as f:
            f[key(name)][i] = wrong
        with np.testing.assert_raises(ExchangeError) as error:
            with lib.open_study(broken, check="all"):
                raise AssertionError((name, i, wrong))
        np.testing.assert_equal(error.exception.rule, rule)

    # Reorder both the cells and the points. A revision may keep the
    # base order only if it preserves the ordered vertices of each cell.
    revision = folder / "cells-revision.nc"
    with lib.new_study() as base:
        base.set_text("file_id", "plate")
        base.set_revision(1)
        base.set_rows(np.array([11], dtype="i8"))
        base.add_support("plate", "m", sites, points)
        np.testing.assert_equal(base.cells("plate"), None)
        base.set_cells("plate", *(data for _, data in arrays.values()))
        base.add_quantity("p", "Pa", np.array([[0., 1., 2., 3., 4.]]), "plate")
        for variant in ("removed", "renamed", "reversed", "type", "good"):
            with lib.new_study() as batch:
                batch.set_rows(np.array([12], dtype="i8"))
                batch.add_support("plate", "m", sites[::-1].copy(), points[::-1].copy())
                batch.add_quantity("p", "Pa", np.array([[9., 8., 7., 6., 5.]]), "plate")
                ids = np.array([18 if variant == "renamed" else 17, high], dtype="i8")
                types = np.array([9 if variant == "type" else 7, 5], dtype="u1")
                nodes = np.array([6, 7, 9, high, 7, 3, 9], dtype="i8")
                if variant == "reversed":
                    nodes[-2:] = nodes[-2:][::-1]
                if variant != "removed":
                    batch.set_cells("plate", ids, types, np.array([0, 4, 7], dtype="i8"), nodes)
                if variant == "good":
                    base.create_revision(batch, 2, revision)
                else:
                    with np.testing.assert_raises(ExchangeError) as error:
                        base.create_revision(batch, 2, revision)
                    np.testing.assert_equal(error.exception.rule, "R3")
                    np.testing.assert_equal(revision.exists(), False)
    with lib.open_study(revision) as study:
        for actual, (_, data) in zip(study.cells("plate"), arrays.values(), strict=True):
            np.testing.assert_equal(actual, data)
        np.testing.assert_equal(study.quantity("p")[2], np.arange(10.).reshape(2, 5))


def check_notes(lib, folder):
    # An independent producer. The first two keys also name file metadata.
    source = folder / "notes.nc"
    copy = folder / "copy-notes.nc"
    write(source)
    expected = {"marking": "indigo  ", "title": "ΔT", "serial": 2**53 + 1, "offset": -0.0}
    with netCDF4.Dataset(source, "r+") as f:
        f.gamut_note_marking = b"indigo  "
        f.gamut_note_title = "ΔT".encode()
        f.gamut_note_serial = np.int64(expected["serial"])
        f.gamut_note_offset = np.float64(-0.0)
    with lib.open_study(source) as study:
        notes = study.notes()
        np.testing.assert_equal(notes, expected)
        np.testing.assert_equal(np.signbit(notes["offset"]), True)
        np.testing.assert_equal(study.text("marking"), MARKING)
        with np.testing.assert_raises(ExchangeError):
            study.set_notes({})
        study.create(copy)
    with netCDF4.Dataset(copy) as f:
        np.testing.assert_equal(f.gamut_note_serial, expected["serial"])
        np.testing.assert_equal(f.gamut_note_marking, expected["marking"])
        np.testing.assert_equal(f.gamut_note_title, expected["title"])
        np.testing.assert_equal(np.signbit(f.gamut_note_offset), True)
    check_changes(lib, source, folder / "bad-note.nc", [
        ("/", "gamut_note_offset", np.float32(1.0), "X4"),
        ("/", "gamut_note_bad", np.bytes_(b"bad\x00key"), "X4"),
        ("/", "gamut_note_" + "x" * 129, 0, "X3"),
        ("/", "gamut_note_gamut_x", np.int64(8), "X3"),
        ("/", "gamut_note_", np.int64(8), "X3"),
        ("/", "gamut_note_offset", np.array([1.0, 2.0]), "X4"),
        ("/", "gamut_note_serial", np.uint64(3), "X4"),
        ("/row", "gamut_note_description", "delta", "X2"),
    ])

    # Base notes survive. There is no implicit merge of batch notes.
    with lib.new_study() as base, lib.new_study() as batch:
        for study, i in ((base, 0), (batch, 1)):
            study.set_rows(ROWS[i:i + 1])
            study.add_quantity("p", "Pa", np.array([12.0 + i]))
        base.set_text("file_id", "notes")
        base.set_revision(1)
        base.set_text("note", "keep")
        base.set_notes({"note": "", "row": 2**63 - 1, "low": -(2**63), "gain": -0.0})
        batch.set_notes({"extra": ""})
        out = folder / "more.nc"
        with np.testing.assert_raises(ExchangeError) as caught:
            base.create_revision(batch, 2, out)
        np.testing.assert_equal(caught.exception.rule, "R2")
        np.testing.assert_equal(out.exists(), False)
        batch.set_notes({})
        base.create_revision(batch, 2, out)
        with lib.open_study(out) as back:
            np.testing.assert_equal(back.text("note"), "keep")
            np.testing.assert_equal(back.notes(), base.notes())
            np.testing.assert_equal(np.signbit(back.notes()["gain"]), True)

    with lib.new_study() as study:
        study.set_rows(ROWS)
        study.add_quantity("p", "Pa", np.array([2.0, 4.0]))
        # 1,024 keys and exactly 4 MiB, counting four bytes per key.
        full = {f"N{i:03x}": "z" * 4092 for i in range(1024)}
        study.set_notes(full)
        for notes in ({"": 1}, {"gamut_a": 1}, {"x": np.inf}, {"x": np.nan},
                      {"x": -9223372036854775806}, {"x": float.fromhex("0x1.ep+122")},
                      {"x": "a" * 65489}, {**full, "N000": "z" * 4093}, {**full, "extra": ""}):
            with np.testing.assert_raises(ExchangeError):
                study.set_notes(notes)
        for bad in (True, 2**63, "a\x00b", [1], np.float32(1)):
            with np.testing.assert_raises((TypeError, ValueError)):
                study.set_notes({"x": bad})
        many = folder / "many-notes.nc"
        study.create(many)
        with lib.open_study(many) as back:
            np.testing.assert_equal(back.notes(), full)
        with netCDF4.Dataset(many) as f:
            np.testing.assert_equal(f.gamut_note_N3ff, full["N3ff"])
        # A long key leaves less space for text in the same HDF5 message.
        limit = {"x": "a" * 65488, "y" * 128: "b" * 65360}
        study.set_notes(limit)
        study.create(folder / "long-notes.nc")
        with lib.open_study(folder / "long-notes.nc") as back:
            np.testing.assert_equal(back.notes(), limit)


def check_precision(lib, folder):
    with lib.new_study() as s:
        s.set_rows(ROWS)
        s.add_index_axis("band", 2)
        s.add_quantity_on_axes("p", "Pa", np.ones((2, 2)), ("band",))
        s.add_typed_quantity("n", "1", COUNTS)
        s.add_quantity("x", "m", np.ones(2))
        s.set_round_bits("p", np.int64(51))
        for name, bits in [("n", 4), ("p", 52), ("p", 0), ("p", -1), ("p", 2**32 + 1)]:
            with np.testing.assert_raises(ExchangeError) as err:
                s.set_round_bits(name, bits)
            np.testing.assert_equal(err.exception.rule, "X2")
            np.testing.assert_equal(s.round_bits("p"), 51)
            np.testing.assert_equal(s.round_bits("n"), None)
        for value, error in [(True, TypeError), (1.25, TypeError), (np.timedelta64(2, "ns"), TypeError),
                             (2**64 + 5, ValueError)]:
            with np.testing.assert_raises(error):
                s.set_round_bits("p", value)
        s.set_round_bits("x", 1)
        with np.testing.assert_raises(ExchangeError):
            s.declare_input("x", "condition")
        np.testing.assert_equal(s.input("x"), None)
        np.testing.assert_equal(s.round_bits("x"), 1)
        s.set_round_bits("x", None)
        s.declare_input("x", "condition")
        with np.testing.assert_raises(ExchangeError):
            s.set_round_bits("x", 2)
        out = folder / "bands.nc"
        s.create(out)
    with netCDF4.Dataset(out) as f:
        np.testing.assert_equal(f["p"].gamut_round_bits, 51)
        np.testing.assert_equal("gamut_round_bits" in f["x"].ncattrs(), False)


def check_local_cells(lib, folder):
    # Site and cell counts agree everywhere. IDs and order differ, and
    # the last observation reuses the first one's mesh with a new reading.
    src, out = folder / "local.nc", folder / "local-copy.nc"
    high = 2**53 + 1
    rows = np.array([8, high, 0], dtype="i8")
    with netCDF4.Dataset(src, "w", clobber=False) as f:
        f.setncattr("format", "gamut/2")
        for name, size in (("row", 3), ("rail", 2), ("gamut_x", 1), ("gamut_row_boundary", 4),
                           ("gamut_boundary_rail", 3), ("gamut_sites_rail", 3),
                           ("gamut_cells_rail", 3), ("gamut_cell_entry_rail", 3),
                           ("gamut_cell_boundary_rail", 4), ("gamut_samples_rail", 4),
                           ("gamut_cell_samples_rail", 4)):
            f.createDimension(name, size)

        def put(name, dims, values, kind=None, dtype="i8", **attrs):
            var = f.createVariable(name, dtype, dims, endian="little")
            if kind:
                var.gamut_kind = kind
            var.setncatts(attrs)
            var[:] = values

        put("row", ("row",), rows)
        put("rail", ("rail",), [0, 1], "changing", gamut_group="shape")
        put("shape", ("row",), [1, 0, 1], "label", "i4", gamut_role="group",
            gamut_labels="pair/single")
        put("gamut_points_rail", ("gamut_sites_rail", "gamut_x"), [[0.], [2.], [3.]],
            "points", "f8", units="m")
        parts = {
            "geometry": ("gamut_boundary_rail", [0, 2, 3]),
            "ids": ("gamut_sites_rail", [8, 5, 5]),
            "selector": ("row", [1, 0, 1]),
            "offsets": ("gamut_row_boundary", [0, 1, 3, 4]),
            "cells": ("gamut_cells_rail", [2, high, 2]),
            "cell_geometry": ("gamut_boundary_rail", [0, 2, 3]),
            "cell_starts": ("gamut_row_boundary", [0, 1, 3, 4]),
            "cell_types": ("gamut_cells_rail", [1, 1, 1]),
            "cell_offsets": ("gamut_cell_boundary_rail", [0, 1, 2, 3]),
            "cell_nodes": ("gamut_cell_entry_rail", [5, 8, 5]),
        }
        for kind, (dim, data) in parts.items():
            put("gamut_" + kind + "_rail", (dim,), data, kind, "u1" if kind == "cell_types" else "i8")
        put("tip", ("gamut_sites_rail",), [1, 2, 3], "node_label", "i4", gamut_support="rail")
        put("zone", ("gamut_cells_rail",), [4, 5, 6], "cell_label", "i4", gamut_support="rail")
        put("T", ("gamut_samples_rail",), [301, 302, 303, 304], "node", "f8",
            units="K", gamut_support="rail")
        put("F", ("gamut_cell_samples_rail",), [7, np.nan, -0., 9], "cell", "f4",
            units="N", gamut_dtype="float32", gamut_support="rail")
        put("gamut_reason_F", ("gamut_cell_samples_rail",), [0, 2, 0, 0], "reasons", "u1")

    with lib.open_study(src) as study:
        cells = study.changing_cells("rail")
        np.testing.assert_equal(cells.instance_offsets, [0, 2, 3])
        np.testing.assert_equal(cells.ids, [2, high, 2])
        np.testing.assert_equal(study.mesh_label("tip").codes, [1, 2, 3])
        np.testing.assert_equal(study.mesh_label("zone").codes, [4, 5, 6])
        force = study.changing_cell_block("F", "rail", rows[::-1].copy())
        np.testing.assert_equal(force.instance_ids, [1, 0, 1])
        np.testing.assert_equal(force.row_offsets, [0, 1, 3, 4])
        np.testing.assert_equal(force.values, [9., np.nan, -0., 7.])
        np.testing.assert_equal(np.signbit(force.values[2]), True)
        np.testing.assert_equal(force.reasons, [0, 2, 0, 0])
        for read in (lambda: study.cells("rail"), lambda: study.cell_block("F", "rail", rows),
                     lambda: study.changing_block("F", "rail", rows),
                     lambda: study.changing_cell_block("T", "rail", rows)):
            with np.testing.assert_raises(ExchangeError):
                read()
        study.create(out)
        # detach_scale needs a REFERENCE_LIST, which a file of version 3.1 has not.
        study.create(folder / "cells31.nc")
        lib.repack(folder / "cells31.nc", folder / "cells30.nc", for_reader="3.0")
    with netCDF4.Dataset(src) as a, netCDF4.Dataset(out) as b:
        np.testing.assert_equal(set(a.variables), set(b.variables))
        for name, v in a.variables.items():
            np.testing.assert_equal(b[name].dimensions, v.dimensions)
            np.testing.assert_equal(b[name][:].tobytes(), v[:].tobytes())
    altered = folder / "misplaced.nc"
    for name, wrong in (("F", "gamut_samples_rail"), ("gamut_reason_F", "gamut_row_boundary"),
                        ("tip", "gamut_cells_rail"), ("zone", "gamut_sites_rail"),
                        ("gamut_cell_geometry_rail", "row"),
                        ("gamut_cell_starts_rail", "gamut_cell_boundary_rail")):
        shutil.copyfile(folder / "cells30.nc", altered)
        with h5py.File(altered, "r+") as f:
            dim = f[name].dims[0]
            dim.detach_scale(dim[0])
            dim.attach_scale(f[wrong])
        with np.testing.assert_raises(ExchangeError) as err:
            with lib.open_study(altered, check="all"):
                raise AssertionError(name)
        np.testing.assert_equal(err.exception.rule, "X6")


def check_moving(lib, folder):
    # Independent producer. Every dimension has length two. Row 0
    # selects catalog position 1, whose instance ID is group code 0.
    src, copy = folder / "moving.nc", folder / "moving-copy.nc"
    xyz = np.array([[[-0., 0.], [1., .5]], [[0., 0.], [1., 0.]]])
    with netCDF4.Dataset(src, "w", clobber=False) as f:
        f.setncattr("format", "gamut/2")
        for name in ("row", "beam", "gamut_instances_beam", "gamut_xy"):
            f.createDimension(name, 2)

        def put(name, dims, values, kind=None, **attrs):
            var = f.createVariable(name, values.dtype, dims, endian="little")
            if kind:
                var.gamut_kind = kind
            var.setncatts(attrs)
            var[:] = values

        put("row", ("row",), ROWS)
        put("beam", ("beam",), SITES, "moving", gamut_group="shape")
        put("gamut_instances_beam", ("gamut_instances_beam",), np.array([1, 0], "i8"), "instances")
        put("gamut_points_beam", ("gamut_instances_beam", "beam", "gamut_xy"), xyz, "points",
            units="m")
        put("gamut_selector_beam", ("row",), np.array([1, 0], "i8"), "selector")
        put("shape", ("row",), np.array([0, 1], "i4"), "label", gamut_role="group",
            gamut_labels="straight/bent")
        put("force", ("row", "beam"), np.eye(2), "node", units="N", gamut_support="beam")

    with lib.open_study(src) as study:
        grid = study.moving_support("beam")
        np.testing.assert_equal(grid.group, "shape")
        np.testing.assert_equal(grid.points[grid.selectors], xyz[::-1])
        study.create(copy)
    with netCDF4.Dataset(copy) as f:
        np.testing.assert_equal(f["beam"].gamut_group, "shape")
        np.testing.assert_equal(f["gamut_points_beam"].dimensions,
                                ("gamut_instances_beam", "beam", "gamut_xy"))
        np.testing.assert_equal(f["gamut_points_beam"][:].tobytes(), xyz.tobytes())
        np.testing.assert_equal(f["gamut_selector_beam"][:], [1, 0])
        np.testing.assert_equal(f["gamut_instances_beam"][:], [1, 0])
        np.testing.assert_equal(f["force"].dimensions, ("row", "beam"))
        np.testing.assert_equal(f["force"][:], np.eye(2))
    check_changes(lib, src, folder / "moving-change.nc",
                  [("gamut_selector_beam", None, 0, "X13"),
                   ("beam", "gamut_group", "force", "X3"),
                   ("gamut_instances_beam", "gamut_kind", "support", "X2")])


def check_components(lib, folder):
    # Equally shaped quantities need the same support and ordered axes.
    with lib.new_study() as s:
        s.set_rows(ROWS)
        for name in ("wall", "floor"):
            s.add_support(name, "m", SITES, np.eye(2))
        for name in ("band", "time"):
            s.add_index_axis(name, 2)
        axis = ("band", "time")
        for name, support, dims in (("u", "wall", axis), ("v", "wall", axis),
                                    ("w", "floor", axis), ("d", "wall", axis[::-1])):
            s.add_quantity_on_axes(name, "m/s", np.ones((2, 2, 2, 2)), dims, support)
        s.set_component("u", "velocity", "x")
        s.set_component("v", "velocity", "y")
        for key, vector, direction in (("v", "velocity", "x"), ("v", "", "y"),
                                       ("v", None, "y"), ("v", "velocity", None),
                                       ("v", "velocity", "z")):
            with np.testing.assert_raises(ExchangeError):
                s.set_component(key, vector, direction)
            np.testing.assert_equal(s.component("v"), ("velocity", "y"))
        s.set_component("v", None, None)
        np.testing.assert_equal(s.component("v"), None)
        for key in ("w", "d"):
            with np.testing.assert_raises(ExchangeError):
                s.set_component(key, "velocity", "y")
            np.testing.assert_equal(s.component(key), None)
        s.set_component("v", "velocity", "y")
        path = folder / "components.nc"
        s.create(path)
    with lib.open_study(path) as study:
        np.testing.assert_equal(study.component("u"), ("velocity", "x"))
        np.testing.assert_equal(study.component("v"), ("velocity", "y"))
        np.testing.assert_equal(study.component("w"), None)


def check_cell_fields(lib, folder):
    # Each node and face of this shell has an ID in the other set.
    # Keep independent permutations, including each value's reason code.
    sites = np.array([40, 20, 10, 30], dtype="i8")
    cells = np.array([10, 40, 30, 20], dtype="i8")
    xyz = np.vstack((np.zeros((1, 3)), np.eye(3)))
    faces = np.array([[20, 10, 30], [40, 30, 10], [40, 20, 30], [40, 10, 20]], dtype="i8")
    pressure = np.arange(8.).reshape(2, 4)
    flux = np.arange(16, dtype="f4").reshape(2, 4, 2)
    # Face 40 moves from batch position 0 to base position 1.
    flux[1, 1, 1] = np.nan
    reasons = (np.isnan(flux) * 3).astype("u1")
    counts = np.arange(8, dtype="i8").reshape(2, 4) + 2**53

    zone = np.array([-7, 42, 42, 2**53 + 1], dtype="i8")
    patch = np.array([2, 0, 2, 0], dtype="i4")
    categories = ["inlet", "outlet", "wall"]

    def fill(s, k, nodes, faces_order, conflict=None):
        s.set_rows(ROWS[k:k + 1])
        s.add_support("shell", "m", sites[nodes], xyz[nodes])
        s.set_cells("shell", cells[faces_order], np.full(4, 5, dtype="u1"),
                    np.arange(0, 13, 3, dtype="i8"), faces[faces_order].ravel())
        s.add_mesh_label("zone", "shell", "sites", zone[nodes])
        if conflict != "absent":
            codes = patch[faces_order]
            if conflict == "code":
                codes[0] = 1
            if conflict == "width":
                codes = codes.astype("i8")
            s.add_mesh_label("patch", "shell", "sites" if conflict == "domain" else "cells",
                             codes, categories[::-1] if conflict == "dictionary" else categories)
        s.add_index_axis("band", 2)
        s.add_quantity("pressure", "Pa", pressure[k, nodes][None], "shell")
        s.add_quantity("speed", "m/s", np.array([4. + k]))
        s.declare_input("speed", "condition")
        s.add_cell_quantity("flux", "W/m2", flux[k, faces_order][None], "shell",
                            ("band",), reasons[k, faces_order][None])
        if conflict != "undeclared":
            s.set_round_bits("flux", 3 if conflict == "bits" else 2)
        if conflict != "ungrouped":
            s.set_component("flux", "heat", "x" if conflict == "axis" else "y")
        s.add_cell_quantity("slope", "W s/m3", np.ones((1, 4, 2)), "shell", ("band",))
        s.set_relation("slope", "flux", with_respect_to="speed")
        s.add_cell_quantity("load", "N", np.ones((1, 4)), "shell")
        if conflict == "field":
            s.add_typed_quantity("hits", "1", counts[k, nodes][None], support="shell")
        else:
            s.add_cell_quantity("hits", "1", counts[k, faces_order][None], "shell")

    path = folder / "shell.nc"
    with lib.new_study() as base:
        base.set_text("file_id", "shell")
        base.set_revision(1)
        fill(base, 0, np.arange(4), np.arange(4))
        with np.testing.assert_raises(ExchangeError) as err:
            base.set_relation("load", "pressure", with_respect_to="speed")
        np.testing.assert_equal(err.exception.rule, "X3")
        with np.testing.assert_raises(ExchangeError) as err:
            base.declare_input("load", "time")   # a field is no time
        np.testing.assert_equal(err.exception.rule, "X2")
        with np.testing.assert_raises(ExchangeError) as err:
            base.set_generalisation_group("patch")
        np.testing.assert_equal(err.exception.rule, "X3")
        with np.testing.assert_raises(ExchangeError) as err:
            base.add_row_label("zone", "group", ["a"], np.array([0], dtype="i4"))
        np.testing.assert_equal(err.exception.rule, "X3")
        for conflict in ("field", "absent", "code", "dictionary", "domain",
                         "axis", "ungrouped", "bits", "undeclared", None):
            with lib.new_study() as batch:
                fill(batch, 1, [2, 3, 0, 1], [1, 3, 2, 0], conflict)
                if conflict:
                    with np.testing.assert_raises(ExchangeError) as err:
                        base.create_revision(batch, 2, path)
                    np.testing.assert_equal(err.exception.rule, "R3")
                    np.testing.assert_equal(path.exists(), False)
                else:
                    base.create_revision(batch, 2, path)

    with lib.open_study(path) as study:
        np.testing.assert_equal(study.describe("flux"), ("W/m2", "shell", [
            ("row", "row", 2), ("cells", "shell", 4), ("axis", "band", 2)]))
        np.testing.assert_equal(study.relation("slope")["of"], "flux")
        np.testing.assert_equal(study.mesh_label("zone"), ("shell", "sites", None, zone))
        np.testing.assert_equal(study.mesh_label("patch"), ("shell", "cells", categories, patch))
        np.testing.assert_equal(study.mesh_label("patch").codes.dtype, patch.dtype)
        np.testing.assert_equal(study.quantity("pressure")[2], pressure)
        np.testing.assert_equal(study.cell_block("hits", "shell", ROWS)[0], counts)
        np.testing.assert_equal(study.component("flux"), ("heat", "y"))
        np.testing.assert_equal(study.component("slope"), None)
        np.testing.assert_equal(study.round_bits("flux"), 2)
        np.testing.assert_equal(study.round_bits("slope"), None)
        np.testing.assert_equal(study.cell_block("flux", "shell", ROWS), (flux, reasons))
        block = study.cell_block("flux", "shell", ROWS[::-1].copy(),
                                 {"shell": (1, 2), "band": (1, 1)})
        np.testing.assert_equal(block, (flux[::-1, 1:3, 1:], reasons[::-1, 1:3, 1:]))
        empty, _ = study.cell_block("flux", "shell", ROWS[:0])
        np.testing.assert_equal(empty.shape, (0, 4, 2))
        for read in (lambda: study.quantity("load"), lambda: study.block("load", ROWS),
                     lambda: study.changing_block("load", "shell", ROWS),
                     lambda: study.cell_block("pressure", "shell", ROWS),
                     lambda: study.cell_block("load", "other", ROWS)):
            with np.testing.assert_raises(ExchangeError):
                read()

    # All swaps preserve every extent. They need a file with REFERENCE_LIST.
    with lib.open_study(path) as study:
        study.create(folder / "shell31.nc")
        lib.repack(folder / "shell31.nc", folder / "shell30.nc", for_reader="3.0")
    for name, axis, wrong in (("pressure", 1, "gamut_cells_shell"), ("flux", 1, "shell"),
                              ("gamut_reason_flux", 1, "shell"), ("zone", 0, "gamut_cells_shell"),
                              ("patch", 0, "shell")):
        altered = folder / "wrong-scale.nc"
        shutil.copyfile(folder / "shell30.nc", altered)
        with h5py.File(altered, "r+") as f:
            dim = f[name].dims[axis]
            dim.detach_scale(dim[0])
            dim.attach_scale(f[wrong])
        with np.testing.assert_raises(ExchangeError) as err:
            with lib.open_study(altered, check="all"):
                raise AssertionError(name)
        np.testing.assert_equal(err.exception.rule, "X6")

    # A category table may be absent only for raw IDs. An explicit
    # declaration cannot be ignored, even if all codes fit either form.
    check_changes(lib, path, altered, [
        ("patch", None, -1, "X7"), ("patch", None, 3, "X7"),
        ("zone", None, -9223372036854775806, "X8"),
        ("patch", "gamut_labels", "", "X7"),
        ("patch", "gamut_labels", "inlet/wall/inlet", "X7"),
        ("zone", "gamut_support", None, "X2"),
        ("zone", "gamut_support", "missing", "X3"),
        ("zone", "gamut_dtype", None, "X4"),
        ("patch", "gamut_dtype", "int64", "X4"),
        ("patch", "gamut_role", "group", "X2"),
    ])


def check_support_revision(lib, folder):
    # The batch lists both sites in reverse order. Changing one z or the
    # width of an empty set must still be detected.
    def fill(s, batch, conflict=""):
        s.set_rows(np.array([12 if batch else 11], dtype="i8"))
        s.add_support("empty", "m", np.empty(0, dtype="i8"),
                      np.empty((0, 2 if conflict == "empty" else 1)))
        s.add_mesh_label("tags", "empty", "sites", np.empty(0, dtype="i8"))
        ids = np.array([3, 9], dtype="i8")
        points = np.array([[1., 0., 5.], [1., 0. if batch else -0., 6.]])
        if batch:
            ids, points = ids[::-1].copy(), points[::-1].copy()
        s.add_support("fixed", "m", ids, points)
        if conflict == "z":
            points[0, 2] = 7.
        if conflict == "width":
            points = points[:, :2].copy()
        instances = np.array([4], dtype="i8")
        offsets = np.array([0, 2], dtype="i8")
        if batch and not conflict:
            # A second instance has no observations yet. Its full geometry survives.
            instances = np.array([4, 6], dtype="i8")
            offsets = np.array([0, 2, 3], dtype="i8")
            points = np.vstack((points, [3., 4., 11.]))
            catalog_ids = np.append(ids, 9)
        else:
            catalog_ids = ids
        s.add_changing_support("frame", "m", instances, offsets, catalog_ids, points,
                               np.array([0], dtype="i8"))
        s.add_quantity("speed", "m/s", ids.astype("f8") + batch, "frame")
        s.set_round_bits("speed", 3 if conflict == "precision" else 1)
        s.add_quantity("pressure", "Pa", ids.astype("f8")[None, :] + batch, "fixed")

    dst = folder / "frames.nc"
    with lib.new_study() as base:
        base.set_text("file_id", "rig")
        base.set_revision(1)
        fill(base, False)
        for case in ("empty", "z", "width", "precision"):
            with lib.new_study() as batch:
                fill(batch, True, case)
                with np.testing.assert_raises(ExchangeError) as error:
                    base.create_revision(batch, 2, dst)
                np.testing.assert_equal(error.exception.rule, "R3")
                np.testing.assert_equal(dst.exists(), False)
        with lib.new_study() as batch:
            fill(batch, True)
            np.testing.assert_equal(base.create_revision(batch, 2, dst)[0], 1)
    with lib.open_study(dst) as study:
        np.testing.assert_equal(study.support("empty")[2].shape, (0, 1))
        np.testing.assert_equal(study.mesh_label("tags").codes.shape, (0,))
        np.testing.assert_equal(study.mesh_label("tags").codes.dtype, np.dtype("i8"))
        _, instances, offsets, ids, points = study.catalog("frame")
        np.testing.assert_equal(instances, [4, 6])
        np.testing.assert_equal(offsets, [0, 2, 3])
        np.testing.assert_equal(ids, [3, 9, 9])
        np.testing.assert_equal(points, [[1., 0., 5.], [1., 0., 6.], [3., 4., 11.]])
        np.testing.assert_equal(np.signbit(points[1, 1]), True)
        np.testing.assert_equal(np.signbit(study.support("fixed")[2][1, 1]), True)
        np.testing.assert_equal(study.quantity("pressure")[2], [[3., 9.], [4., 10.]])
        block = study.changing_block("speed", "frame", np.array([11, 12], dtype="i8"))
        np.testing.assert_equal(block.values, [3., 9., 4., 10.])
        np.testing.assert_equal(study.round_bits("speed"), 1)


def check_revision(lib, dst):
    def fill(s, row, dtype, labels, conflict=None):
        s.set_rows(np.array([row], dtype="i8"))
        s.add_row_label("run", "group", labels, np.array([row - 1], dtype=dtype))
        s.add_quantity("time", "s", np.array([0.]))
        s.declare_input("time", "time")
        s.set_run_group("time", "run")
        s.set_generalisation_group("run")
        s.add_constant("offset", "K", np.array(0. if conflict == "sign" else -0.))
        s.add_quantity("temperature", "K", np.array([296.]))
        s.add_quantity("upper", "K", np.array([297.]))
        s.add_quantity("rate", "K s-1", np.array([0.]))
        s.set_relation("upper", "temperature", statistic="quantile",
                       q=0.9 if conflict == "probability" else 0.95)
        s.set_relation("rate", "temperature", with_respect_to="time")

    with lib.new_study() as base:
        base.set_text("file_id", "runs")
        base.set_revision(1)
        fill(base, 1, "i4", ["B", "A"])
        with np.testing.assert_raises(ExchangeError):
            base.declare_input("time", "condition")
        np.testing.assert_equal(base.run_group("time"), "run")
        # An edit cannot silently change another result's interpretation.
        for change in (lambda: base.declare_input("temperature", "design"),
                       lambda: base.declare_input("offset", "condition"),
                       lambda: base.set_relation("upper", "rate", statistic="std"),
                       lambda: base.set_relation("upper", "temperature", statistic="quantile", q=0.)):
            with np.testing.assert_raises(ExchangeError):
                change()
        np.testing.assert_equal(base.input("temperature"), None)
        np.testing.assert_equal(base.relation("upper")["q"], 0.95)
        with lib.new_study() as other:
            other.set_rows(np.array([1], dtype="i8"))
            other.add_quantity("force", "N", np.array([-2.]))
            other.add_quantity("lower", "N", np.array([-3.]))
            other.set_relation("lower", "force", statistic="quantile", q=0.05)
            with np.testing.assert_raises(ExchangeError) as error:
                other.set_relation("lower", "force", statistic="std")
            np.testing.assert_equal(error.exception.rule, "X7")
            np.testing.assert_equal(other.relation("lower")["q"], 0.05)
        base.set_run_group("time", None)
        with np.testing.assert_raises(ExchangeError):
            base.declare_input("time", None)
        base.set_run_group("time", "run")
        for conflict in ("holdout", "run", "bounds", "sign",
                         "probability", "none"):
            with lib.new_study() as batch:
                # The categories in another order and codes of another width are the same label.
                fill(batch, 2, "i8", ["A", "B"], conflict)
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
        np.testing.assert_equal(study.constant("offset").shape, ())
        np.testing.assert_equal(np.signbit(study.constant("offset")), True)
        np.testing.assert_equal(study.relation("upper")["q"], 0.95)
        np.testing.assert_equal(study.relation("rate")["with_respect_to"], "time")
        role, names, codes = study.row_label("run")
        np.testing.assert_equal((role, names), ("group", ["B", "A"]))
        np.testing.assert_equal(codes, [0, 0])
        np.testing.assert_equal(codes.dtype, np.dtype("i4"))


def check_fixed_bytes(lib, src, dst):
    # h5netcdf stores fixed byte strings with the ASCII NUL-padding tag.
    # The width still equals the byte length, including trailing spaces.
    shutil.copyfile(src, dst)
    with h5py.File(dst, "r+") as f:
        for obj, key, value in [(f, "_NCProperties", b"version=2"), (f, "format", b"gamut/2"),
                                (f, "marking", MARKING.encode("utf-8")), (f["pressure"], "units", b"Pa")]:
            if key in obj.attrs:
                del obj.attrs[key]
            obj.attrs[key] = np.bytes_(value)
    with lib.open_study(dst) as study:
        np.testing.assert_equal(study.rows(), ROWS)
        np.testing.assert_equal(study.text("marking"), MARKING)


def check_conflicts(lib, src, dst):
    # Change one item in an otherwise valid netCDF file. A missing
    # attribute name selects the first observation in the dataset.
    coords = "_Netcdf4Coordinates"
    dim = "_Netcdf4Dimid"
    with h5py.File(src) as f:
        row = f["row"].attrs[dim]
        wall = f["wall"].attrs[dim]
    check_changes(lib, src, dst, [
        ("time", "gamut_round_bits", np.int64(10), "X2"),
        ("area", "gamut_round_bits", np.int64(10), "X2"),
        ("pressure", "gamut_round_bits", np.int32(10), "X4"),
        ("pressure", "gamut_round_bits", np.array([2, 3], "i8"), "X4"),
        ("pressure", "gamut_round_bits", np.int64(2**32 + 10), "X2"),
        ("flux", "gamut_round_bits", np.int64(23), "X2"),
        ("time", "gamut_vector", "rate", "X2"),
        ("area", "gamut_component", "x", "X2"),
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
        ("/", "marking", np.bytes_(b"before\x00after"), "X4"),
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
        ("spread", None, [-1., 0.], "X7"),
        ("low", "gamut_q", np.float32(0.05), "X4"),
        ("low", "gamut_q", None, "X2"),
        ("low", "gamut_q", np.float64(1.), "X7"),
        ("low", "gamut_statistic", "std", "X2"),
        ("low", "gamut_of", "low", "X3"),
        ("low", "gamut_of", "slope", "X3"),
        ("low", "gamut_of", "velocity", "X3"),
        ("low", "gamut_of", "area", "X3"),
        ("low", "units", "kPa", "X9"),
        ("slope", "gamut_with_respect_to", "pressure", "X3"),
        ("slope", "gamut_with_respect_to", "serial", "X3"),
        ("slope", "gamut_method", "central", "X2"),
        ("slope", "gamut_statistic", "std", "X2"),
        ("cycles", "gamut_lower", None, "X2"),
        ("cycles", "gamut_role", None, "X2"),
        ("cycles", "gamut_lower", np.float32(0), "X4"),
        ("cycles", "gamut_upper", np.array([1.0], dtype=">f8"), "X4"),
        ("cycles", "gamut_upper", np.array([[1.0]]), "X4"),
        ("cycles", "gamut_upper", np.float64(-1), "X7"),
        ("cycles", "gamut_lower", np.float64(-np.inf), "X8"),
        ("pressure", "scale_factor", 1.0, "X2"),
        ("pressure", "_FillValue", 12.0, "X2"),
        ("/", "_NCProperties", np.int64(2), "X4"),
        ("wall", "_NCProperties", "version=2", "X2"),
        ("/", "DIMENSION_LIST", "row", "X2"),
        ("pressure", "NAME", "pressure", "X2"),
        ("pressure", "REFERENCE_LIST", "wall", "X2"),
        ("wall", "NAME", "wall", "X6"),
    ])


def check_changes(lib, src, dst, changes):
    for name, attr, value, rule in changes:
        shutil.copyfile(src, dst)
        with h5py.File(dst, "r+") as f:
            if attr is None:
                f[name][0] = value
            else:
                attrs = f[name].attrs
                if attr in attrs:
                    del attrs[attr]
                if isinstance(value, str) and attr != "marking":
                    attrs.create(attr, value, dtype=h5py.string_dtype("utf-8", max(1, len(value))))
                elif value is not None:
                    attrs[attr] = value
        try:
            with lib.open_study(dst, check="all"):
                raise AssertionError(f"accepted {name} {attr} = {value}")
        except ExchangeError as e:
            if e.rule != rule:
                raise AssertionError(f"expected {rule} for {name} {attr} = {value}") from e


def check_model_inputs(program, path):
    def run():
        return subprocess.run([program, path], capture_output=True, text=True)

    result = run()
    assert result.returncode == 0, result.stderr
    assert result.stdout.strip() == "wall takes 3 temperatures per run, each from 280 to 500 K."
    with netCDF4.Dataset(path) as ds:
        assert ds.getncattr("format") == "gamut/2"
        assert (ds.gamut_content, ds.file_id, ds.revision) == ("model", "duct-model", 1)
        wall = ds.variables["wall"]
        assert wall.shape == (0, 3) and wall.units == "K"
        assert (wall.gamut_lower, wall.gamut_upper) == (280, 500)
        op = ds.groups["gamut_operators"].groups["cooling"]
        assert (op.type, op.inputs) == ("example.duct/1", "speed/wall")
        assert (op.results, op.outputs) == ("heat_flux", "flux")
        data = op.groups["data"]
        assert not (data.ncattrs() or data.groups or data.variables)
    original = path.read_bytes()
    assert run().returncode == 1 and path.read_bytes() == original


def check_boundary_model(program, path):
    result = subprocess.run([program, path], capture_output=True, text=True)
    assert result.returncode == 0, result.stderr
    assert result.stdout.splitlines() == [
        "T_in on inlet sites 9007199254740993, 7, 31",
        "T_out on outlet sites 81, 14, 62",
    ]
    with netCDF4.Dataset(path) as ds:
        assert (ds.gamut_content, ds.file_id, ds.revision) == ("model", "duct-boundary", 1)
        assert ds.marking == "Example for the design team"
        assert len(ds.dimensions["row"]) == 0
        for field, support, ids, x in [
            ("T_in", "inlet", [2**53 + 1, 7, 31], 0),
            ("T_out", "outlet", [81, 14, 62], 2),
        ]:
            v = ds[field]
            assert v.dimensions == ("row", support) and v.shape == (0, 3)
            assert (v.gamut_kind, v.gamut_support, v.units) == ("node", support, "K")
            assert ds[support].dtype == np.dtype("i8")
            np.testing.assert_array_equal(ds[support][:], ids)
            points = ds["gamut_points_" + support]
            assert points.dimensions == (support, "gamut_xy") and points.units == "m"
            np.testing.assert_array_equal(points[:], [[x, 0], [x, 0.5], [x, 1]])
        wall, speed = ds["wall"], ds["speed"]
        assert wall.dimensions == ("row", "station") and wall.gamut_axes == "station"
        assert ds["station"].units == "m" and wall.units == "K"
        np.testing.assert_array_equal(ds["station"][:], [0.25, 1, 1.75])
        assert (wall.gamut_role, wall.gamut_lower, wall.gamut_upper) == ("condition", 280, 500)
        assert speed.dimensions == ("row",) and speed.units == "m/s"
        assert (speed.gamut_role, speed.gamut_lower, speed.gamut_upper) == ("condition", 1, 50)
        assert ds["heat_flux"].dimensions == ("row",) and ds["heat_flux"].units == "W m-2"
        op = ds.groups["gamut_operators"].groups["cooling"]
        assert (op.type, op.inputs) == ("example.boundary/1", "T_in/wall/speed")
        pairs = zip(op.results.split("/"), op.outputs.split("/"), strict=True)
        assert dict(pairs) == {"T_out": "temperature", "heat_flux": "flux"}
        assert op.groups["data"].getncattr("order") == 2
        calibration = op.groups["data"]["calibration"]
        calibration.set_auto_maskandscale(False)
        assert calibration.dtype == np.dtype("u1")
        assert calibration.dimensions == ("gamut_calibration_d0",)
        assert calibration[:].tobytes() == bytes([0, 128, 255])


if __name__ == "__main__":
    library = Library(sys.argv[1])
    with tempfile.TemporaryDirectory() as folder:
        source = Path(folder) / "source.nc"
        if len(sys.argv) > 2:
            check_model_inputs(sys.argv[2], Path(folder) / "duct.nc")
        write(source)
        if len(sys.argv) > 3:
            for path, kind, reader in [
                (source, "study or prediction", "gamut_exchange_open"),
                (Path(folder) / "duct.nc", "model contract", "gamut_exchange_open_contract"),
            ]:
                result = subprocess.run([sys.argv[3], path], capture_output=True, text=True)
                assert result.returncode == 0, result.stderr
                assert result.stdout.splitlines() == [
                    f"gamut/2 {kind}. Use {reader}.",
                    "Contents unchecked. File marking not shown.",
                ]
        if len(sys.argv) > 4:
            check_boundary_model(sys.argv[4], Path(folder) / "boundary.nc")
        check_copy(library, source, Path(folder) / "copy.nc")
        check_fill(library, Path(folder))
        # Same values as the contiguous control above, with another layout.
        for compressed in (False, True):
            chunked = Path(folder) / ("deflated.nc" if compressed else "chunked.nc")
            write(chunked, pressure_storage={"chunksizes": (1, 2), "zlib": compressed})
            with np.testing.assert_raises(ExchangeError) as error:
                with library.open_study(chunked, check="all"):
                    raise AssertionError("accepted chunked pressure")
            np.testing.assert_equal(error.exception.rule, "X5")
        check_support_dimensions(library, Path(folder))
        check_cells(library, Path(folder))
        check_precision(library, Path(folder))
        check_moving(library, Path(folder))
        check_local_cells(library, Path(folder))
        check_components(library, Path(folder))
        check_notes(library, Path(folder))
        check_cell_fields(library, Path(folder))
        check_support_revision(library, Path(folder))
        check_revision(library, Path(folder) / "revision.nc")
        check_fixed_bytes(library, source, Path(folder) / "fixed_bytes.nc")
        check_conflicts(library, source, Path(folder) / "conflict.nc")
