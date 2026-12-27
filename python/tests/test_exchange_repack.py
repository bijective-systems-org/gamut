"""Repacking files that other programs saved (formats/gamut2/SPEC.md 3.3)."""

import json
import subprocess
import sys

import h5py
import numpy as np
import pytest

from gamut import exchange
from gamut.exchange import ExchangeError
from test_exchange_stored import everything, same, study

netCDF4 = pytest.importorskip("netCDF4")
NAMES = ["spectrum", "speed", "flux", "profile", "mach", "count"]


def compare(a, b):
    a, b = exchange.open_study(a), exchange.open_study(b)
    rows = a.rows()
    for x, y in zip(everything(a), everything(b), strict=True):
        same(x, y)
    for name in NAMES:
        read = [s.cell_block(name, "wall", rows) if name == "flux" else s.block(name, rows)
                for s in (a, b)]
        same(tuple(read[0]), tuple(read[1]))
    for name in ("modes", "temp", "temp_std"):
        same(tuple(a.changing_block(name, "mesh", rows)), tuple(b.changing_block(name, "mesh", rows)))
    for key in ("file_id", "note"):
        assert a.text(key) == b.text(key)


@pytest.fixture
def path(tmp_path):
    s, _ = study(5)
    s.set_text("note", "Größe")
    s.create(tmp_path / "s.gamut")
    return tmp_path / "s.gamut"


def test_a_file_of_our_own(path, tmp_path):
    exchange.repack(path, tmp_path / "new.gamut", compression=9)
    compare(path, tmp_path / "new.gamut")
    versions = [exchange.open_study(p).text("version_id") for p in (path, tmp_path / "new.gamut")]
    assert versions[0] == versions[1]   # nothing in it changed
    with pytest.raises(ExchangeError, match="never replaced"):
        exchange.repack(path, tmp_path / "new.gamut")


def test_there_and_back_for_an_older_reader(tmp_path):
    s = exchange.new_study()
    s.set_rows(np.array([1, 2]))
    s.add_quantity("p", "Pa", np.array([1.0, 2.0]))
    s.create(tmp_path / "31.gamut")
    exchange.repack(tmp_path / "31.gamut", tmp_path / "30.gamut", for_reader="3.0")
    exchange.repack(tmp_path / "30.gamut", tmp_path / "again.gamut")
    seen = [exchange.open_study(tmp_path / n) for n in ("31.gamut", "30.gamut", "again.gamut")]
    assert [s.text("format_version") for s in seen] == ["3.1", "3.0", "3.1"]
    for s in seen:
        np.testing.assert_array_equal(s.block("p", s.rows())[0], [1.0, 2.0])


def test_h5repack_like_copy_with_other_storage(path, tmp_path):
    """Contiguous, by HDF5's oldest structures and with fill value 0."""
    plain = tmp_path / "plain.h5"
    with h5py.File(path, "r") as f, h5py.File(plain, "w", libver="earliest") as g:
        for k, v in f.attrs.items():
            g.attrs.create(k, v, dtype=f.attrs.get_id(k).dtype)
        scales = {}
        for name, d in f.items():
            bare = d.attrs.get("NAME", b"").startswith(b"This is a netCDF")
            new = g.create_dataset(name, shape=d.shape, dtype=d.dtype) if bare else \
                g.create_dataset(name, data=d[()], dtype=d.dtype)
            for k in d.attrs:
                if k not in ("DIMENSION_LIST", "CLASS", "NAME", "REFERENCE_LIST"):
                    new.attrs.create(k, d.attrs[k], dtype=d.attrs.get_id(k).dtype)
            if d.is_scale:
                new.make_scale(d.attrs["NAME"].decode())
                scales[name] = new
        for name, d in f.items():
            for axis in range(d.ndim):
                if not d.is_scale:
                    g[name].dims[axis].attach_scale(scales[d.dims[axis][0].name[1:]])
    with pytest.raises(ExchangeError, match="gamut repack"):
        exchange.open_study(plain)
    with pytest.raises(ExchangeError, match="X5.*whether every value was written.*spectrum") as e:
        exchange.repack(plain, tmp_path / "new.gamut")
    assert not (tmp_path / "new.gamut").exists()
    listed = e.value.message.split("written in ")[1].split(":")[0].split(", ")
    exchange.repack(plain, tmp_path / "new.gamut", complete=listed)
    compare(path, tmp_path / "new.gamut")
    with pytest.raises(ExchangeError, match="nothing.*no such array"):
        exchange.repack(plain, tmp_path / "2.gamut", complete=[*listed, "nothing"])


def test_xarray_saves_it(path, tmp_path):
    xarray = pytest.importorskip("xarray")
    with xarray.open_dataset(path, decode_cf=False, engine="netcdf4") as d:
        d.load()
    d.to_netcdf(tmp_path / "x.nc", engine="netcdf4")
    exchange.repack(tmp_path / "x.nc", tmp_path / "new.gamut")
    compare(path, tmp_path / "new.gamut")


def test_netcdf_copies_it(path, tmp_path):
    """Dimensions made unlimited, zlib, text as NC_STRING, categories as characters."""
    with netCDF4.Dataset(path) as f, netCDF4.Dataset(tmp_path / "n.nc", "w") as g:
        f.set_auto_maskandscale(False)
        for k in f.ncattrs():
            v = f.getncattr(k)
            g.setncattr_string(k, v) if isinstance(v, str) and k != "format" else g.setncattr(k, v)
        for name, d in f.dimensions.items():
            g.createDimension(name, None if name == "row" else d.size)
        g.createDimension("width", 24)
        for name, v in f.variables.items():
            text = v.dtype is str or v.dtype.kind in "SUO"
            zlib = {} if not v.ndim else {"zlib": True, "complevel": 1}
            if text:
                n = g.createVariable(name, "S1", (*v.dimensions[:1], "width"), **zlib)
                entries = [e.encode() if isinstance(e, str) else e for e in
                           (v[:] if v.ndim == 1 else netCDF4.chartostring(v[:]))]
                n[:] = np.array(entries, "S24").view("S1").reshape(-1, 24)
            else:
                n = g.createVariable(name, v.dtype, v.dimensions, **zlib)
                n[...] = v[...]
            for k in v.ncattrs():
                if k != "_FillValue":
                    n.setncattr(k, v.getncattr(k))
    exchange.repack(tmp_path / "n.nc", tmp_path / "new.gamut")
    compare(path, tmp_path / "new.gamut")


def test_an_incomplete_file_is_refused(path, tmp_path):
    with netCDF4.Dataset(path) as f, netCDF4.Dataset(tmp_path / "n.nc", "w") as g:
        f.set_auto_maskandscale(False)
        g.setncatts({k: f.getncattr(k) for k in f.ncattrs()})
        for name, d in f.dimensions.items():
            g.createDimension(name, d.size)
        for name, v in f.variables.items():
            n = g.createVariable(name, v.dtype, v.dimensions)
            if name != "temp":
                n[...] = v[...]
            n.setncatts({k: v.getncattr(k) for k in v.ncattrs() if k != "_FillValue"})
        g["temp"][:-1] = f["temp"][:-1]        # the last value forgotten
    with pytest.raises(ExchangeError, match="X5.*temp"):
        exchange.repack(tmp_path / "n.nc", tmp_path / "new.gamut")


def test_a_fill_value_that_could_mean_missing_is_refused(path, tmp_path):
    with h5py.File(path, "r+") as f:
        f["temp"].attrs["_FillValue"] = np.float64(0.0)
    with pytest.raises(ExchangeError, match="X2.*_FillValue 0"):
        exchange.repack(path, tmp_path / "new.gamut")


def test_damage_is_not_repacked(path, tmp_path):
    with h5py.File(path) as f:
        chunk = f["temp"].id.get_chunk_info(0)
    data = bytearray(path.read_bytes())
    data[chunk.byte_offset + chunk.size // 2] ^= 1
    (tmp_path / "bad.gamut").write_bytes(data)
    with pytest.raises(ExchangeError, match="V3"):
        exchange.repack(tmp_path / "bad.gamut", tmp_path / "new.gamut")


def test_the_command(path, tmp_path):
    def run(*args):
        return subprocess.run([sys.executable, "-m", "gamut", "repack", *map(str, args)],
                              capture_output=True, text=True)
    done = run(path, "-o", tmp_path / "new.gamut", "--json")
    assert done.returncode == 0, done.stderr
    assert json.loads(done.stdout)["bytes"] == (tmp_path / "new.gamut").stat().st_size
    again = run(path, "-o", tmp_path / "new.gamut")
    assert again.returncode == 1 and "never replaced" in again.stderr and "Traceback" not in again.stderr
    old = run(path, "-o", tmp_path / "old.gamut", "--for-reader", "3.0")
    assert old.returncode == 1 and "3.0" in old.stderr


@pytest.fixture
def model_path(tmp_path):
    s = exchange.new_study()
    s.add_quantity("mach", "1", np.empty(0))
    s.declare_input("mach", "condition", (0.0, 1.0))
    s.add_quantity("cl", "1", np.empty(0))
    data = {"w": np.arange(10.0), "n": np.arange(4, dtype=np.int64)}
    op = exchange.Operation("lift", "example.poly/1", ["mach"], {"cl": "cl"}, data)
    s.create_contract("model", 1, [op], tmp_path / "model.gamut")
    return tmp_path / "model.gamut"


DATA = "gamut_operators/lift/data"


@pytest.mark.parametrize("name, fill, chunks", [
    ("w", 9.969209968386869e36, None), ("w", 9.969209968386869e36, (10,)), ("w", np.nan, None),
    ("w", 0.0, None), ("n", -9223372036854775806, None)])
def test_a_model_written_in_part(model_path, tmp_path, name, fill, chunks):
    """Unwritten weights are named, unless the caller knows them."""
    full = f"{DATA}/{name}"
    with h5py.File(model_path, "r+") as f:
        old, lists = f[full][()], f[full].attrs["DIMENSION_LIST"]
        del f[full]
        new = f.create_dataset(full, shape=old.shape, dtype=old.dtype, fillvalue=fill, chunks=chunks)
        new[:3] = old[:3]
        new.attrs.create("DIMENSION_LIST", lists, dtype=h5py.vlen_dtype(h5py.ref_dtype))
    with pytest.raises(ExchangeError, match=f"X5.*written in {full}"):
        exchange.repack(model_path, tmp_path / "new.gamut")
    exchange.repack(model_path, tmp_path / "new.gamut", complete=[full])


def test_a_model_that_netcdf_copied(model_path, tmp_path):
    def copy(a, b):
        b.setncatts({k: a.getncattr(k) for k in a.ncattrs()})
        for name, d in a.dimensions.items():
            b.createDimension(name, d.size)
        for name, v in a.variables.items():
            new = b.createVariable(name, v.dtype, v.dimensions)
            new.setncatts({k: v.getncattr(k) for k in v.ncattrs() if k != "_FillValue"})
            if v.size:
                new[...] = v[...]
        for name, group in a.groups.items():
            copy(group, b.createGroup(name))
    with netCDF4.Dataset(model_path) as a, netCDF4.Dataset(tmp_path / "n.nc", "w") as b:
        a.set_auto_maskandscale(False)
        copy(a, b)
    exchange.repack(tmp_path / "n.nc", tmp_path / "new.gamut")
    numbers = exchange.open_contract(tmp_path / "new.gamut").numbers("lift")
    np.testing.assert_array_equal(numbers["w"], np.arange(10.0))


@pytest.mark.parametrize("how", ["spaces", "unwritten", "shared width"])
def test_tables_of_other_programs(tmp_path, how):
    names = [b"a (x)", b"b (y)", b"c (z)"]
    s = exchange.new_study()
    s.set_rows(np.arange(3))
    s.add_row_label("shape", "categorical", [n.decode() for n in names], np.arange(3, dtype=np.int32))
    s.add_quantity("p", "Pa", np.ones(3))
    s.add_index_axis("spare", 12)
    s.create(tmp_path / "s.gamut")
    table = "gamut_table_shape"
    with h5py.File(tmp_path / "s.gamut", "r+") as f:
        old = f[table]
        kind, lists = old.attrs.get_id("gamut_kind"), old.attrs["DIMENSION_LIST"]
        kind = (old.attrs["gamut_kind"], kind.dtype)
        del old, f[table]
        if how == "spaces":   # as Fortran pads
            t = h5py.h5t.C_S1.copy()
            t.set_size(12)
            t.set_strpad(h5py.h5t.STR_SPACEPAD)
            new = h5py.Dataset(h5py.h5d.create(f.id, table.encode(), t, h5py.h5s.create_simple((3,))))
            new.id.write(h5py.h5s.ALL, h5py.h5s.ALL, np.array([n.ljust(12) for n in names]), mtype=t)
        elif how == "unwritten":
            new = f.create_dataset(table, (3,), h5py.string_dtype("utf-8", 8), chunks=(1,),
                                   fillvalue=b"other")
            new[0], new[1] = names[:2]
        else:
            new = f.create_dataset(table, data=np.array(names, "S12").view("S1").reshape(3, 12))
            new.dims[0].attach_scale(f["gamut_entry_shape"])
            new.dims[1].attach_scale(f["spare"])
        if new.ndim == 1:
            new.attrs.create("DIMENSION_LIST", lists, dtype=h5py.vlen_dtype(h5py.ref_dtype))
        new.attrs.create("gamut_kind", kind[0], dtype=kind[1])
    if how == "unwritten":
        with pytest.raises(ExchangeError, match="X5.*not stored"):
            exchange.repack(tmp_path / "s.gamut", tmp_path / "new.gamut")
        return
    exchange.repack(tmp_path / "s.gamut", tmp_path / "new.gamut")
    new = exchange.open_study(tmp_path / "new.gamut")
    assert new.row_label("shape")[1] == [n.decode() for n in names]
    assert new.names(exchange.AXES) == ["spare"]
