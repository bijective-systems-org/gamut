"""Studies that xarray saved again and tables that netCDF4 wrote: what is
stored as it means is read, and what is not is refused."""

from __future__ import annotations

import json
import re

import numpy as np
import pytest

import gamut

h5py = pytest.importorskip("h5py")
nc = pytest.importorskip("netCDF4")
xr = pytest.importorskip("xarray")


def saved_again(tmp_path, **encoding):
    given, path = str(tmp_path / "given.gamut"), str(tmp_path / "again.gamut")
    with gamut.create(given, writer="t", parameters={"x": "1"}, scalars={"cl": "1", "cd": "1"},
                      mesh="shared", per="fixed", coordinates={"units": "m", "axes": 1},
                      fields={"cp": {"units": "1", "at": "node"}}) as s:
        s.set_mesh(np.array([[0.0], [1.0]]))
        s.add_runs({"x": [1.0, 2.0, 3.0], "cl": [0.1, np.nan, 0.4], "cd": [1.0, 2.0, 3.0]},
                   fields={"cp": np.arange(6.0).reshape(3, 2)})
    with xr.open_datatree(given, engine="netcdf4") as tree:
        tree = tree.load()
    for name in ("cl", "mesh/node_fields/cp"):
        tree[name].encoding = encoding
    tree.to_netcdf(path, engine="netcdf4")
    return path


def test_a_study_saved_again_as_it_was_is_read(tmp_path):
    with gamut.open(saved_again(tmp_path)) as f:
        np.testing.assert_array_equal(f.get_scalar("cl"), [0.1, np.nan, 0.4])
        assert f.get_field("cp").tolist() == [[0, 1], [2, 3], [4, 5]]


@pytest.mark.parametrize("encoding, rule", [
    ({"dtype": "int16", "scale_factor": 0.001, "_FillValue": -32768}, "E4"), ({"_FillValue": -9999.0}, "E20")])
def test_packed_numbers_and_fill_values_are_not_read_as_results(tmp_path, encoding, rule):
    path = saved_again(tmp_path, **encoding)
    assert rule in {x.rule for x in gamut.validate(path).errors if x.path == "cl"}
    with gamut.open(path) as f:
        for read in (lambda: f.get_scalar("cl"), lambda: f.select("cl > 0.2")):
            with pytest.raises(gamut.GamutError) as e:
                read()
            assert e.value.rule == rule and "gamut validate" in str(e.value)
        assert f.get_scalar("cd").tolist() == [1, 2, 3] and f.get_parameter("x").tolist() == [1, 2, 3]


@pytest.mark.parametrize("name", ["a", "s"])
def test_info_reports_the_rest_of_a_file_with_a_column_it_cannot_read(tmp_path, name, capsys):
    from gamut import cli
    p = str(tmp_path / "i.gamut")
    with gamut.create(p, writer="t", parameters={"a": "1", "b": "1"}, labels={"s": "group"}) as s:
        s.add_runs({"a": [1.0, 2.0], "b": [3.0, 4.0], "s": ["x", "y"]})
    with h5py.File(p, "r+") as f:
        f[name].attrs["_FillValue"] = f[name][0]
    assert cli.main(["info", p]) == 0
    said = capsys.readouterr().out
    assert re.search(r"  b  1  one per row, design; values 3 to 4\n", said) and said.count("cannot be read") == 1
    assert cli.main(["info", p, "--json"]) == 0
    doc = json.loads(capsys.readouterr().out)
    entry, = [x for x in doc["parameters"] + doc["labels"] if x["name"] == name]
    assert "fill" in entry["unreadable"] and "range" not in entry and "counts" not in entry


def written_by_netcdf(path, names, length):
    with nc.Dataset(path, "w") as d:
        d.setncatts({"format": "gamut/1", "kind": "data", "writer": "w", "created": "2026-01-01T00:00:00Z",
                     "file_id": "716fe908-fa3b-455b-9ae7-c5a3c14063ba"})
        d.createDimension("row", 4)
        d.createDimension("category_grid", len(names))
        d.createDimension("strlen", length)
        d.createVariable("row", "i8", ("row",))[:] = np.arange(4)
        cl = d.createVariable("cl", "f8", ("row",))
        cl.setncatts({"role": "scalar", "units": "1"})
        cl[:3] = [0.1, 0.2, 0.3]
        grid = d.createVariable("grid", "i4", ("row",))
        grid.setncatts({"role": "categorical", "category": "grid"})
        grid[:] = [0, 1, 2, 1]
        table = d.createGroup("categories").createVariable("grid", "S1", ("category_grid", "strlen"))
        table[:] = np.array([list(n.ljust(length, "\0")) for n in names], "S1")


def test_names_stored_as_characters_are_not_read_as_one_letter_each(tmp_path):
    path = str(tmp_path / "c.gamut")
    for names, length in ((["G01", "G02", "G03"], 3), (["G1", "G02", "G3"], 3)):
        written_by_netcdf(path, names, length)
        assert "E5" in {x.rule for x in gamut.validate(path).errors if x.path == "categories/grid"}
        with pytest.raises(gamut.GamutError) as e:
            gamut.open(path)
        assert e.value.rule == "E5" and "characters" in str(e.value)
    written_by_netcdf(path, ["A", "B", "C"], 1)   # each name is one
    with gamut.open(path) as f:
        assert f.get_label("grid").tolist() == ["A", "B", "C", "B"]


def test_a_value_netcdf_never_wrote_is_not_read_as_a_result(tmp_path):
    path = str(tmp_path / "u.gamut")
    written_by_netcdf(path, ["A", "B", "C"], 1)
    with gamut.open(path) as f:
        assert f.get_scalar("cl", rows=slice(0, 3)).tolist() == [0.1, 0.2, 0.3]
        with pytest.raises(gamut.GamutError) as e:
            f.get_scalar("cl")
    assert e.value.rule == "E20"
