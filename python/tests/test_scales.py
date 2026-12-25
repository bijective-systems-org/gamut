"""Dimension scales of any number of axes (spec section 9.4, E19): the
validator, the reader, an append and both copies say the same of each."""

from __future__ import annotations

import shutil

import numpy as np
import pytest

import gamut
from _model_types import legacy_nearest

h5py = pytest.importorskip("h5py")

POINTS = np.array([[0.0, 0.0], [1.0, 0.0], [0.0, 1.0]])
CELLS = ([5], [0, 3], [0, 1, 2])
BARE = "This is a netCDF dimension but not a netCDF variable.%10d"
FIXED = ["gamut_wall_d1", "mesh/axis", "mesh/cell", "mesh/cell_plus_one", "mesh/index", "mesh/node"]
CHANGING = ["category_wing", "mesh/axis", "mesh/cell", "mesh/cell_plus_one", "mesh/cell_value",
            "mesh/index", "mesh/instance_plus_one", "mesh/node", "mesh/node_value"]
EVERY = [("fixed", s) for s in FIXED] + [("changing", s) for s in CHANGING] + [("group", "mesh/instance")]


def add(f, kind, i):
    row = {"wall": [i, 1.0], "wing": "ab"[i % 2], "cl": float(i)}
    q = {"q": [float(i)]} if kind != "group" else {}
    mesh = {} if kind == "fixed" else {"points": POINTS + i % 2}
    f.add_run(row, fields={"T": np.arange(3.0) + i, **q}, **mesh,
              **({"cells": CELLS} if kind == "changing" else {}))


def study(path, kind):
    fields = {"T": "K", "q": {"at": "cell", "units": "K"}}
    if kind == "group":
        del fields["q"]
    with gamut.create(path, writer="t", mesh="changing" if kind == "changing" else "shared",
                      per={"fixed": "fixed", "changing": "run", "group": "group:wing"}[kind],
                      coordinates={"units": "m", "axes": 2}, arrays={"wall": {"units": "m", "length": 2}},
                      labels={"wing": "group"}, scalars={"cl": "1"}, fields=fields) as f:
        if kind == "fixed":
            f.set_mesh(POINTS, cells=CELLS)
        elif kind == "group":
            f.set_mesh(n_nodes=3)
        for i in range(2):
            add(f, kind, i)


def values(path, kind):
    with gamut.open(path) as f:
        out = list(f.table().values())
        for row in range(2):
            out += [f.get_points(row), f.get_field("T", rows=row)]
            if kind != "group":
                out += [f.get_field("q", rows=row), *f.get_cells(row)]
        return [np.asarray(x).tolist() for x in out]


def exchange_scale(path, name, make):
    """The scale at `name` replaced by the one `make(file, length)` returns."""
    with h5py.File(path, "r+") as f:
        old = f[name]
        uses = []
        f.visititems(lambda n, d: uses.extend(
            (n, a) for a in range(d.ndim) if old in d.dims[a].values())
            if isinstance(d, h5py.Dataset) and not d.is_scale else None)
        for n, a in uses:
            f[n].dims[a].detach_scale(old)
        length = len(old)
        del f[name]
        new = make(f, length)
        for n, a in uses:
            f[n].dims[a].attach_scale(new)


def of_shape(name, *trailing, first=None):
    def make(f, length):
        shape = (length if first is None else first, *trailing) if first != () else ()
        d = f.create_dataset(name, shape, ">f4", track_order=True)
        d.make_scale(BARE % length)
        return d
    return make


def written_by(writer, name, path):
    """A character coordinate of the dimension, as `writer` stores one."""
    leaf = name.rpartition("/")[2]

    def make(f, length):
        text = np.array([f"n{i}" for i in range(length)], "S3")
        letters = text.view("S1").reshape(length, 3)
        if writer == "h5py":
            d = f.create_dataset(name, data=letters, track_order=True)
            d.make_scale(leaf)
            return d
        if writer == "netCDF4":
            with pytest.importorskip("netCDF4").Dataset(path, "w") as nc:
                nc.createDimension(leaf, length)
                nc.createDimension("nchar", 3)
                nc.createVariable(leaf, "S1", (leaf, "nchar"))[:] = letters
        else:
            pytest.importorskip("netCDF4")
            xr = pytest.importorskip("xarray")
            xr.Dataset({"use": ((leaf,), np.zeros(length))}, coords={leaf: text}).to_netcdf(path, engine="netcdf4")
        with h5py.File(path) as nc:
            nc.copy(leaf, f, name)
        assert f[name].shape == (length, 3) and "_Netcdf4Coordinates" in f[name].attrs
        if "REFERENCE_LIST" in f[name].attrs:      # it names the other file's datasets
            del f[name].attrs["REFERENCE_LIST"]
        return f[name]
    return make


@pytest.mark.parametrize("writer", ["netCDF4", "xarray", "h5py"])
@pytest.mark.parametrize("kind, name", EVERY)
def test_a_coordinate_of_characters_is_the_scale_of_its_first_axis(tmp_path, kind, name, writer):
    p, copy = str(tmp_path / "s.gamut"), str(tmp_path / "copy.gamut")
    study(p, kind)
    was = values(p, kind)
    exchange_scale(p, name, written_by(writer, name, str(tmp_path / "c.nc")))
    assert not gamut.validate(p).findings
    assert values(p, kind) == was
    with pytest.raises(gamut.GamutError, match="must have no stored values"):
        gamut.write_copy(p, copy)
    if name in FIXED and kind == "fixed" or name == "mesh/axis":
        shutil.copyfile(p, copy)
    else:
        with pytest.raises(gamut.GamutError, match="with 2 axes.*read-only; extract makes a copy") as e:
            gamut.open(p, mode="a")
        assert e.value.rule == "E25"
        gamut.extract(p, copy, slice(None))
        assert values(copy, kind) == was
    with gamut.open(copy, mode="a") as f:
        add(f, kind, 1)
    assert gamut.validate(copy).ok


@pytest.mark.parametrize("kind, name", EVERY)
def test_a_scalar_is_not_a_scale_of_any_axis(tmp_path, kind, name):
    p, copy = str(tmp_path / "s.gamut"), tmp_path / "copy.gamut"
    study(p, kind)
    was = values(p, kind)
    exchange_scale(p, name, of_shape(name, first=()))
    errors = gamut.validate(p).errors
    assert {x.rule for x in errors} == {"E19"} and "is a scalar" in errors[0].message, errors
    before = (tmp_path / "s.gamut").read_bytes()
    for refused in (lambda: gamut.open(p, mode="a"), lambda: gamut.write_copy(p, str(copy)),
                    lambda: gamut.extract(p, str(copy), slice(None))):
        with pytest.raises(gamut.GamutError, match="a scalar") as e:
            refused()
        assert e.value.rule == "E19" and not copy.exists()
    assert (tmp_path / "s.gamut").read_bytes() == before
    try:                                  # the values, or a refusal: never no values
        assert values(p, kind) == was
    except gamut.GamutError as e:
        assert e.rule == "E19"


@pytest.mark.parametrize("trailing", [(), (2,)])
@pytest.mark.parametrize("name", ["gamut_wall_d1", "mesh/axis", "mesh/cell_plus_one", "mesh/index"])
def test_runs_are_not_added_beside_a_scale_of_another_length(tmp_path, name, trailing):
    p = str(tmp_path / "s.gamut")
    study(p, "fixed")
    exchange_scale(p, name, of_shape(name, *trailing, first=7))
    assert [x.rule for x in gamut.validate(p).errors] == ["E19"]
    with pytest.raises(gamut.GamutError, match=f'"/{name}" says 7 and') as e:
        gamut.open(p, mode="a")
    assert e.value.rule == "E19"


@pytest.mark.parametrize("shape, says", [((3,), None), ((3, 2), None), ((2, 3), "says 2"), ((), "is a scalar")])
def test_a_scale_in_model_data_is_as_long_as_its_first_axis(tmp_path, shape, says):
    p = str(tmp_path / "m.gamut")
    with gamut.create_model(p, writer="t", parameters={"x": {"units": "1", "lower": 0, "upper": 1}},
                            scalars={"y": {"units": "1", "model": "fit", "output": "y"}}) as f:
        f.add_model("fit", legacy_nearest(), ["x"])
    with h5py.File(p, "r+") as f:
        g = f["models/fit"]
        d = g.create_dataset("extra", data=np.arange(3.0))
        scale = g.create_dataset("gamut_extra_d0", shape, ">f4", track_order=True)
        scale.make_scale(BARE % 3)
        d.dims[0].attach_scale(scale)
    errors = gamut.validate(p).errors
    assert [x.rule for x in errors] == (["E19"] if says else [])
    assert not says or says in errors[0].message
