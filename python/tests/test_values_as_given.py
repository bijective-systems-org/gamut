"""Values the core would store as something else than what was given: each
is taken for what it is, or refused by name."""

from __future__ import annotations

import enum
import importlib.util
import multiprocessing
import os
import pickle
import subprocess
import sys
import warnings

import numpy as np
import pytest

import gamut
from gamut import _models, _study
from _model_types import Stored

SQUARE = np.array([[0.0, 0.0], [1.0, 0.0], [1.0, 1.0], [0.0, 1.0]])
CELLS = ([9], [0, 4], [0, 1, 2, 3])


def table(path, **declared):
    return gamut.create(str(path), writer="t", parameters={"a": "1"}, scalars={"c": "1"}, **declared)


def labelled(path):
    return gamut.create(str(path), writer="t", parameters={"a": "1"}, labels={"s": "status"})


def meshed(path, **declared):
    return gamut.create(str(path), writer="t", parameters={"a": "1"}, fields={"p": "Pa"},
                        **{"mesh": "shared", "per": "fixed", "coordinates": {"units": "m", "axes": 2},
                           "mesh_labels": {"zone": {"at": "node"}}, **declared})


def masked(*values):
    return np.ma.masked_array(values, mask=[False] * (len(values) - 1) + [True])


@pytest.mark.parametrize("columns, name", [
    ({"a": [1.0, 2.0], "c": masked(1.0, 9.96921e36)}, "c"),
    ({"a": masked(1.0, 9.96921e36), "c": [1.0, 2.0]}, "a"),
    ({"a": masked(1, 2), "c": [1.0, 2.0]}, "a"),
])
def test_a_masked_value_is_refused_not_stored_as_its_fill(tmp_path, columns, name):
    with table(tmp_path / "m.gamut") as s:
        with pytest.raises(gamut.GamutError, match=f"E5: {name}: 1 of 2 values are masked") as e:
            s.add_runs(columns)
        assert e.value.path == name
        # An array whose mask hides nothing, and the missing result as NaN.
        s.add_runs({"a": np.ma.masked_array([1.0, 2.0], mask=[0, 0]),
                    "c": masked(1.0, 9.96921e36).filled(np.nan)})
    with gamut.open(str(tmp_path / "m.gamut")) as g:
        assert g.get_parameter("a").tolist() == [1.0, 2.0]
        np.testing.assert_array_equal(g.get_scalar("c"), [1.0, np.nan])


@pytest.mark.filterwarnings("ignore:Warning. converting a masked element to nan")
def test_one_missing_value_is_nan(tmp_path):
    """netCDF4 gives `numpy.ma.masked` for a missing value read alone."""
    p = str(tmp_path / "m.gamut")
    with table(p) as s:
        s.add_run({"a": 1.0, "c": np.ma.masked})
        s.add_runs({"a": [2.0, 3.0], "c": [np.ma.masked, 1.5]})
        with pytest.raises(gamut.GamutError, match="E5: .*a"):
            s.add_run({"a": np.ma.masked, "c": 1.0})
    with gamut.open(p) as g:
        np.testing.assert_array_equal(g.get_scalar("c"), [np.nan, np.nan, 1.5])


@pytest.mark.parametrize("given, message", [
    (np.ma.masked, "E5: .*masked"),               # netCDF4's value for a variable never written
    (np.ma.array([1.2, 1.3], mask=[1, 1]).mean(), "E5: .*masked"),
    (np.ma.array(3.0, mask=True), "E5: .*masked"),
    (np.ma.array(3, mask=True), "E5: .*masked"),
    (np.complex128(2 + 3j), "E4: .*complex"),
    (np.array(2 + 3j), "E4: .*complex"),
])
@pytest.mark.filterwarnings("error")
def test_a_declared_number_that_is_masked_or_complex_is_refused(tmp_path, given, message):
    p = tmp_path / "c.gamut"
    model = {"writer": "t", "parameters": {"x": {"units": "1", "lower": 0, "upper": 9}},
             "scalars": {"y": {"units": "1", "model": "m", "output": "y"}}}
    bounds = {"units": "1", "lower": 0.0, "upper": given}
    for declare, name in (
            (lambda: table(p, constants={"area": (given, "m2")}), "area"),
            (lambda: gamut.create_model(str(p), constants={"area": (given, "m2")}, **model), "area"),
            (lambda: gamut.create(str(p), writer="t", parameters={"x": bounds}), "x: upper"),
            (lambda: gamut.create_model(str(p), **{**model, "parameters": {"x": bounds}}), "x: upper"),
            (lambda: table(p, arrays={"w": {**bounds, "length": 2}}), "w: upper")):
        with pytest.raises(gamut.GamutError, match=message) as e:
            declare()
        assert e.value.path == name and not p.exists()


def test_a_constant_whose_mask_hides_nothing_is_stored(tmp_path):
    p = str(tmp_path / "c.gamut")
    with table(p, constants={"u": (np.ma.array(3.5, mask=False), "m"), "n": (np.ma.array(3), "1"),
                             "z": (np.complex128(2), "1")}):
        pass
    with gamut.open(p) as g:
        assert [g.get_constant(k) for k in "unz"] == [3.5, 3, 2.0]


def test_masked_fields_arrays_labels_and_points_are_refused(tmp_path):
    with meshed(tmp_path / "f.gamut", arrays={"w": {"units": "K", "length": 2}}, labels={"s": "group"}) as s:
        with pytest.raises(gamut.GamutError, match="points: 1 of 8 values are masked"):
            s.set_mesh(np.ma.masked_array(SQUARE, mask=np.arange(8).reshape(4, 2) == 7))
        s.set_mesh(SQUARE, labels={"zone": [0] * 4})
        run = {"a": 1.0, "w": [1.0, 2.0], "s": "x"}
        fields = {"p": np.zeros(4)}
        for values, given, name in (
                (run, {"p": masked(1.0, 2.0, 3.0, 4.0)}, "p"),
                ({**run, "w": masked(1.0, 2.0)}, fields, "w"),
                ({**run, "s": np.ma.masked_array(["x"], mask=[True])}, fields, "s")):
            with pytest.raises(gamut.GamutError, match=f"E5: {name}: 1 of . values are masked"):
                s.add_run(values, fields=given)
        with pytest.raises(gamut.GamutError, match="E5: p: 1 of 4 values are masked"):
            s.add_runs({k: [v] * 2 for k, v in run.items()}, fields={"p": [np.zeros(4), masked(1, 2, 3, 4)]})
        s.add_run(run, fields=fields)


def test_evaluation_and_model_data_refuse_masked_values(tmp_path):
    p = str(tmp_path / "m.gamut")
    with gamut.create_model(p, writer="t", parameters={"x": {"units": "1", "lower": 0, "upper": 9}},
                            labels={"s": {"role": "categorical", "categories": ["u", "v"]}},
                            scalars={"y": {"units": "1", "model": "m", "output": "y"}}) as f:
        with pytest.raises(gamut.GamutError, match="k: 1 of 2 values are masked"):
            f.add_model("m", Stored("t.data", {"k": masked(1.0, 2.0)}), ["x", "s"])
        f.add_model("m", Stored("t.data", {"k": np.array([1.0])}), ["x", "s"])
    for inputs, name in (({"x": masked(1.0, 1e20), "s": ["u", "v"]}, "x"),
                         ({"x": [1.0, 2.0], "s": np.ma.masked_array(["u", "v"], mask=[False, True])}, "s"),
                         ({"x": [1.0, 2.0], "s": ["u", None]}, "s")):
        with pytest.raises(gamut.GamutError, match=f"E5: {name}: "):
            gamut.evaluate(p, inputs)


@pytest.mark.parametrize("given", [
    np.array([b"x", b"caf\xc3\xa9"]), np.array([b"x", b"caf\xc3\xa9"], dtype=object), [b"x", b"caf\xc3\xa9"]])
def test_labels_read_as_bytes_are_their_text(tmp_path, given):
    """h5py reads text as bytes."""
    p = tmp_path / "b.gamut"
    with table(p, labels={"s": {"role": "group", "categories": [b"x"]}}) as s:
        s.add_runs({"a": [1.0, 2.0], "s": given, "c": [1.0, 2.0]})
    with gamut.open(str(p)) as g:
        assert g.get_label("s").tolist() == ["x", "café"]
        assert g.categories("s") == ["x", "café"]


class Status(str, enum.Enum):
    CONVERGED = "converged"
    FAILED = "2"


class Shown(str):
    def __str__(self):
        return "shown"


@pytest.mark.parametrize("given", [Status.CONVERGED, enum.StrEnum("S", {"C": "converged"}).C,
                                   np.str_("converged"), Shown("converged")])
def test_text_of_a_type_of_its_own_is_its_characters(tmp_path, given):
    """str() of a member of Status is "Status.CONVERGED"."""
    p = str(tmp_path / "e.gamut")
    with table(p, title=given, labels={"s": {"role": "status", "categories": ["converged"]}}) as s:
        s.add_run({"a": 1.0, "s": given, "c": 1.0})
        s.add_runs({"a": [1.0, 2.0], "s": [given, "failed"], "c": [1.0, 2.0]})
        s.notes["last"] = given
    with gamut.open(p) as g:
        assert g.categories("s") == ["converged", "failed"]
        assert g.select("s == converged").tolist() == [0, 1]
        assert g.describe()["title"] == g.notes["last"] == "converged"


def test_an_enum_of_text_declares_its_values_as_categories(tmp_path):
    p = str(tmp_path / "e.gamut")
    with table(p, labels={"s": {"role": "status", "categories": Status}}) as s:
        s.add_run({"a": 1.0, "s": Status.FAILED, "c": 1.0})
        with pytest.raises(gamut.GamutError, match="E9: s: the integer 1 .* the name '2'"):
            s.add_run({"a": 1.0, "s": 1, "c": 1.0})
    with gamut.open(p) as g:
        assert g.categories("s") == ["converged", "2"]
        assert g.get_label("s").tolist() == ["2"]


def test_labels_in_numpys_own_text_type(tmp_path):
    p = str(tmp_path / "t.gamut")
    if not hasattr(getattr(np, "dtypes", None), "StringDType"):
        pytest.skip("this NumPy has no StringDType")
    kind = np.dtypes.StringDType(na_object=np.nan)
    with table(p, labels={"s": "group"}) as s:
        s.add_runs({"a": [1.0, 2.0], "s": np.array(["x", "caf\u00e9"], dtype=kind), "c": [1.0, 2.0]})
        with pytest.raises(gamut.GamutError, match="E5: s: a label is never missing"):
            s.add_runs({"a": [1.0, 2.0], "s": np.array(["x", np.nan], dtype=kind), "c": [1.0, 2.0]})
    with gamut.open(p) as g:
        assert g.get_label("s").tolist() == ["x", "caf\u00e9"]


def test_bytes_that_are_not_text_and_values_that_are_not_there_are_refused(tmp_path):
    pd = pytest.importorskip("pandas")
    with table(tmp_path / "b.gamut", labels={"s": "group"}) as s:
        for given, message in (
                (np.array([b"x", b"\xff"]), "E3: s: the label .* is not UTF-8"),
                (pd.Series(["x", pd.NA], dtype="string"), "E5: s: a label is never missing"),
                (["x", pd.NA], "E5: s: a label is never missing"),
                (["x", pd.NaT], "E5: s: a label is never missing"),
                (["x", np.nan], "E5: s: a label is never missing"),
                ([["x"], ["y"]], "E5: s: .* is not one value; a label takes one name")):
            with pytest.raises(gamut.GamutError, match=message):
                s.add_runs({"a": [1.0, 2.0], "s": given, "c": [1.0, 2.0]})
        s.add_runs({"a": [1.0, 2.0], "s": pd.Series(["x", "y"], dtype="string"), "c": [1.0, 2.0]})
    with gamut.open(str(tmp_path / "b.gamut")) as g:
        assert g.categories("s") == ["x", "y"]


def test_integers_are_not_taken_as_codes_where_the_names_are_numbers(tmp_path):
    p = str(tmp_path / "n.gamut")
    labels = {"case": {"role": "group", "categories": ["1", "2", "3"]},
              "status": {"role": "status", "categories": ["converged", "failed"]}}
    with table(p, labels=labels) as s:
        with pytest.raises(gamut.GamutError, match="E9: case: the integer 1 .* the name '2', .* as text, as '1'"):
            s.add_runs({"a": [1.0, 2.0], "case": [1, 2], "status": [0, 1], "c": [1.0, 2.0]})
        # No name reads as a number: codes, as get_label_codes gives them.
        s.add_runs({"a": [1.0, 2.0], "case": ["1", "2"], "status": [0, 1], "c": [1.0, 2.0]})
    with gamut.open(p, "a") as s, pytest.raises(gamut.GamutError, match="E9: case"):
        s.add_runs({"a": [1.0], "case": np.array([1]), "status": ["failed"], "c": [1.0]})
    with gamut.open(p) as g:
        assert g.get_label("case").tolist() == ["1", "2"]
        assert g.get_label("status").tolist() == ["converged", "failed"]


def test_an_integer_that_is_its_own_code_is_taken(tmp_path):
    p = str(tmp_path / "n.gamut")
    with table(p, labels={"zone": {"role": "group", "categories": range(2)}}) as s:
        s.add_runs({"a": [1.0, 2.0], "zone": np.array([1, 0]), "c": [1.0, 2.0]})
        s.add_run({"a": 3.0, "zone": "5", "c": 3.0})
        with pytest.raises(gamut.GamutError, match="E9: zone: the integer 2 .* the name '5'"):
            s.add_run({"a": 3.0, "zone": 2, "c": 3.0})
    with gamut.open(p) as g:
        codes = g.get_label_codes("zone")[:2]
    with gamut.open(p, "a") as s:
        s.add_runs({"a": [1.0, 2.0], "zone": codes, "c": [1.0, 2.0]})
    with gamut.open(p) as g:
        assert g.get_label("zone").tolist() == ["1", "0", "5", "1", "0"]


def test_labels_in_the_shapes_programs_hold_them(tmp_path):
    p = str(tmp_path / "l.gamut")
    np.savez(tmp_path / "s.npz", s="z")
    with table(p, labels={"s": "group"}) as s:
        s.add_runs({"a": [1.0], "s": {"x": 1}.keys(), "c": [1.0]})
        s.add_runs({"a": [1.0, 2.0], "s": {"x": 1, "y": 2}.keys(), "c": [1.0, 2.0]})
        with np.load(tmp_path / "s.npz") as given:
            s.add_run({"a": 1.0, "s": given["s"], "c": 1.0})
        s.add_runs({"a": [1.0, 2.0], "s": [True, "unknown"], "c": [1.0, 2.0]})
        s.add_run({"a": 1.0, "s": True, "c": 1.0})
    with gamut.open(p) as g:
        assert g.get_label("s").tolist() == ["x", "x", "y", "z", "True", "unknown", "True"]


@pytest.mark.parametrize("names, kept", [
    (["True", "False"], ["True", "False"]),       # a CSV that pandas wrote
    (["True"], ["True", "False"]),
    (["True", "unknown"], ["True", "unknown", "False"]),
    (["False", "True", "unknown"], ["False", "True", "unknown"]),
    (["false", "true"], ["false", "true"]),
    (["True", "False", "true", "false"], ["True", "False", "true", "false"]),
    ([], ["true", "false"]),
])
def test_booleans_take_the_names_a_label_already_has(tmp_path, names, kept):
    p = str(tmp_path / "b.gamut")
    with table(p, labels={"s": {"categories": names}}) as s:
        s.add_runs({"a": [1.0, 2.0], "s": np.array([True, False]), "c": [1.0, 2.0]})
        s.add_run({"a": 3.0, "s": True, "c": 3.0})
    with gamut.open(p, "a") as s:
        s.add_runs({"a": [4.0, 5.0], "s": [False, True], "c": [4.0, 5.0]})
    with gamut.open(p) as g:
        yes = "true" if "true" in kept else "True"
        assert g.categories("s") == kept
        assert g.select(f"s == {yes}").tolist() == [0, 2, 4]
        assert g.select(f"s != {yes}").tolist() == [1, 3]


def test_a_column_name_given_twice_is_refused(tmp_path):
    pd = pytest.importorskip("pandas")
    runs = pd.DataFrame([[1.0, 0.1, 0.9]], columns=["a", "c", "c"])
    with table(tmp_path / "d.gamut") as s:
        with pytest.raises(gamut.GamutError, match="E5: two columns are called c"):
            s.add_runs(runs)
        for _, row in runs.iterrows():
            with pytest.raises(gamut.GamutError, match="E5: two columns are called c"):
                s.add_run(row)
            s.add_run(row.iloc[:2])
        s.add_runs(runs.iloc[:, :2])


def test_what_does_not_name_its_values_is_refused_by_its_type(tmp_path):
    class DataFrame:                              # another library's, which has no `items`
        pass
    with table(tmp_path / "d.gamut") as s:
        with pytest.raises(gamut.GamutError, match=r"a pandas DataFrame, not a test_values_as_given\..*DataFrame;"):
            s.add_runs(DataFrame())
        with pytest.raises(gamut.GamutError, match="one value per name, .* not a list"):
            s.add_run([1.0, 2.0])


@pytest.mark.parametrize("cells, labels, message", [
    (([265], [0, 4], [0, 1, 2, 3]), {}, "E6: cell types: 265 is not a VTK cell type"),
    (([9.5], [0, 4], [0, 1, 2, 3]), {}, "E4: cell types"),
    (([9], [0, 4.2], [0, 1, 2, 3]), {}, "E4: cell offsets"),
    (([9], [0, 4], [0.9, 1.9, 2.2, 3.7]), {}, "E4: cell connectivity"),
    (([9], [0, 4], np.array([0, 1, 2, 2**64 - 1], np.uint64)), {}, "E4: cell connectivity"),
    (CELLS, {"zone": [0.5, 1.7, 2.2, 3]}, "E4: mesh label zone"),
    (CELLS, {"zone": np.array([2**63 + 5, 1, 2, 3], np.uint64)}, "E4: mesh label zone"),
    (CELLS, {"zone": np.arange(12).reshape(4, 3)}, "E5: mesh label zone: one integer per node"),
    (CELLS, {"zone": masked(0, 1, 2, 3)}, "E5: mesh label zone: 1 of 4 values are masked"),
])
def test_a_mesh_is_stored_as_given_or_refused(tmp_path, cells, labels, message):
    p = str(tmp_path / "g.gamut")
    with meshed(p) as s:
        with pytest.raises(gamut.GamutError, match=message):
            s.set_mesh(SQUARE, cells, labels={"zone": [0] * 4, **labels})
        # Whole numbers held as floats, and a column of labels, lose nothing.
        s.set_mesh(SQUARE, ([9.0], [0.0, 4.0], [0.0, 1.0, 2.0, 3.0]), labels={"zone": [[3], [2], [1], [0]]})
        s.add_run({"a": 1.0}, fields={"p": np.zeros(4)})
    with gamut.open(p) as g:
        assert [x.tolist() for x in g.get_cells()] == [list(x) for x in CELLS]
        assert g.get_mesh_label("zone").tolist() == [3, 2, 1, 0]


@pytest.mark.parametrize("given", [np.asarray, np.ma.asarray, list, lambda x: x.astype(object)])
def test_a_condition_on_the_points_is_a_mesh_label(tmp_path, given):
    p = str(tmp_path / "w.gamut")
    with meshed(p) as s:
        s.set_mesh(SQUARE, labels={"zone": given(SQUARE[:, 0] > 0.5)})
    with gamut.open(p) as g:
        assert g.get_mesh_label("zone").tolist() == [0, 1, 1, 0]


def test_a_count_with_a_fraction_is_refused(tmp_path):
    with meshed(tmp_path / "n.gamut", per="run") as s:
        with pytest.raises(gamut.GamutError, match="E4: n_nodes: 4.9 is not a whole number"):
            s.set_mesh(n_nodes=4.9)
        s.set_mesh(n_nodes=4.0, labels={"zone": [0] * 4})
        s.add_run({"a": 1.0}, fields={"p": np.zeros(4)}, points=SQUARE)
    with pytest.raises(gamut.GamutError, match="E4: w: length: 2.5 is not a whole number"):
        table(tmp_path / "w.gamut", arrays={"w": {"units": "K", "length": 2.5}})


def test_group_geometries_are_one_per_run(tmp_path):
    with meshed(tmp_path / "p.gamut", per="group:m", labels={"m": "group"}) as s:
        s.set_mesh(n_nodes=4, labels={"zone": [0] * 4})
        runs = {"a": [1.0, 2.0, 3.0], "m": ["x", "x", "y"]}
        for given in ([SQUARE] * 4, [SQUARE, SQUARE + 1]):
            with pytest.raises(gamut.GamutError, match=f"E5: points: {len(given)} given for 3 runs"):
                s.add_runs(runs, fields={"p": np.zeros((3, 4))}, points=given)
        s.add_runs(runs, fields={"p": np.zeros((3, 4))}, points=[SQUARE, SQUARE, SQUARE + 1])


def test_a_float32_result_refuses_what_only_infinity_could_hold(tmp_path):
    p = str(tmp_path / "f.gamut")
    with gamut.create(p, writer="t", parameters={"a": "1"},
                      scalars={"c": {"units": "1", "precision": "float32"}}) as s:
        with pytest.raises(gamut.GamutError, match="E4: c: 1e[+]300 is beyond float32's range"):
            s.add_runs({"a": [1.0, 2.0], "c": [1.0, 1e300]})
        s.add_runs({"a": [1.0, 2.0, 3.0], "c": [3.4e38, np.inf, np.nan]})
    with gamut.open(p) as g:
        np.testing.assert_array_equal(g.get_scalar("c"), np.float32([3.4e38, np.inf, np.nan]))


def test_model_data_keeps_its_keys_and_integers(tmp_path):
    with gamut.create_model(str(tmp_path / "k.gamut"), writer="t",
                            parameters={"x": {"units": "1", "lower": 0, "upper": 9}},
                            scalars={"y": {"units": "1", "model": "m", "output": "y"}}) as f:
        for numbers, message in (
                ({"dense/kernel": np.ones(2), "dense": np.zeros(1)}, "E8: model-data key 'dense/kernel'"),
                ({"n": np.array([2**63 + 1], np.uint64)}, "E4: n: 9223372036854775809 is above int64")):
            with pytest.raises(gamut.GamutError, match=message):
                f.add_model("m", Stored("t.data", numbers), ["x"])
        f.add_model("m", Stored("t.data", {"dense": {"kernel": np.array([7], np.uint64)}, "names": np.array([b"u", b"v"]),
                                           "swapped": np.array([1, 2], ">i4"), "wide": np.array([0.1], ">f8")}),
                    ["x"])
    with gamut.open(str(tmp_path / "k.gamut")) as g:
        stored = g.model_numbers("m")
        assert stored["dense"]["kernel"].tolist() == [7]
        assert stored["names"] == ["u", "v"]
        assert stored["swapped"].tolist() == [1, 2] and stored["swapped"].dtype == np.int32
        assert stored["wide"].tolist() == [0.1]


@pytest.mark.parametrize("given, stored", [
    (["wing runs", "b"], None), (["a", ""], None), ([""], None), ([None], None), ("a  b", None), (" a", None),
    (["a", b"b"], "a b"), ("a", "a"), ("a b", "a b"),   # the attribute of another model file
])
def test_a_training_file_that_spaces_would_split_is_refused(tmp_path, given, stored):
    """A gamut/2 file_id is free text; "wing runs" became two files that do not exist."""
    p = tmp_path / "k.gamut"

    def model():
        return gamut.create_model(str(p), writer="t", trained_on=given,
                                  parameters={"x": {"units": "1", "lower": 0, "upper": 9}},
                                  scalars={"y": {"units": "1", "model": "m", "output": "y"}})
    if stored is None:
        with pytest.raises(gamut.GamutError, match="trained_on: .* spaces separate the file_ids"):
            model()
        assert not p.exists()
        return
    with model() as f:
        f.add_model("m", Stored("t.data", {"k": 1}), ["x"])
    with gamut.open(str(p)) as g:
        assert g.describe()["trained_on"] == stored


def test_a_mixed_list_of_model_data_is_refused(tmp_path):
    with gamut.create_model(str(tmp_path / "k.gamut"), writer="t",
                            parameters={"x": {"units": "1", "lower": 0, "upper": 9}},
                            scalars={"y": {"units": "1", "model": "m", "output": "y"}}) as f:
        for given, message in (
                ([True, 2], "booleans or numbers, not both"),
                ([[1.5, 2.0], [0.0, np.True_]], "booleans or numbers, not both"),
                ([np.array([1, 2]), np.array([True, False])], "booleans or numbers, not both"),
                ([2**53 + 1, 0.5], "9007199254740993 is in a list with other numbers"),
                ((np.int64(2**53 + 1), np.float64(0.5)), "9007199254740993 is in a list"),
                ([2**64 - 1, -1], "18446744073709551615 is in a list")):
            with pytest.raises(gamut.GamutError, match=f"E18: k: .*{message}"):
                f.add_model("m", Stored("t.data", {"k": given}), ["x"])
        f.add_model("m", Stored("t.data", {"a": [1, 2.5], "b": [True, False], "c": [2**53 + 1, 2],
                                           "d": [2**60, 0.5], "e": []}), ["x"])
    with gamut.open(str(tmp_path / "k.gamut")) as g:
        stored = {k: v.tolist() for k, v in g.model_numbers("m").items()}
    assert stored == {"a": [1.0, 2.5], "b": [True, False], "c": [2**53 + 1, 2], "d": [2.0**60, 0.5], "e": []}


def test_getters_answer_only_for_the_kind_they_name(tmp_path):
    p = str(tmp_path / "k.gamut")
    with meshed(p, scalars={"c": "1"}, labels={"s": "group"}) as s:
        s.set_mesh(SQUARE, labels={"zone": [0, 1, 2, 3]})
        s.add_run({"a": 1.0, "c": 1.5, "s": "x"}, fields={"p": np.zeros(4)})
    with gamut.open(p) as g:
        for name in ("c", "p", "s"):
            with pytest.raises(gamut.GamutError, match=f"no mesh label '{name}'"):
                g.get_mesh_label(name)
        with pytest.raises(gamut.GamutError, match="no label 'c'"):
            g.get_label_codes("c")
        assert g.get_label_codes("s").tolist() == [0]
        assert g.get_scalar("row").tolist() == [0.0]


def test_get_scalar_refuses_an_integer_it_would_round(tmp_path):
    p = str(tmp_path / "i.gamut")
    with gamut.create(p, writer="t", parameters={"n": {"units": "1", "dtype": "int64"}}, scalars={"c": "1"}) as s:
        s.add_runs({"n": [3, 2**53 + 1], "c": [1.0, 2.0]})
    with gamut.open(p) as g:
        assert g.get_scalar("n", 0) == 3.0 and isinstance(g.get_scalar("n", 0), float)
        with pytest.raises(gamut.GamutError, match="E4: n: 9007199254740993 is not exact"):
            g.get_scalar("n")
        assert g.get_parameter("n").tolist() == [3, 2**53 + 1]


def refuse(_):
    raise gamut.GamutError("E7", "no units", "cl")


def test_a_refusal_crosses_processes():
    e = pickle.loads(pickle.dumps(gamut.GamutError("E7", "no units", "cl")))
    assert (str(e), e.rule, e.message, e.path) == ("E7: no units", "E7", "no units", "cl")
    with multiprocessing.get_context("spawn").Pool(1) as pool:
        with pytest.raises(gamut.GamutError, match="E7: no units"):
            pool.map_async(refuse, [0]).get(timeout=60)


def open_exchange(path):
    gamut.exchange.open_study(path)


def test_every_refusal_crosses_processes(tmp_path):
    """A gamut/2 refusal in a worker left Pool.map waiting for ever."""
    from gamut import cli
    missing = str(tmp_path / "none.nc")
    with pytest.raises(gamut.exchange.ExchangeError) as refused:
        open_exchange(missing)
    e, usage = refused.value, cli._Usage("", "no such name", "cl")
    listed = [cli.Problems([("runs", "names no file"), ("mesh.per", "is required")])]
    if importlib.util.find_spec("pyvista"):
        from gamut import vtk
        listed.append(vtk.Problems(["a.vtu: cannot be read", "b.vtu: has other cells"]))
    for given in (e, usage, *listed):
        back = pickle.loads(pickle.dumps(given))
        assert type(back) is type(given) and str(back) == str(given) and vars(back) == vars(given)
    with multiprocessing.get_context("spawn").Pool(1) as pool:
        with pytest.raises(gamut.exchange.ExchangeError, match="X1.*no file"):
            pool.map_async(open_exchange, [missing]).get(timeout=60)


@pytest.mark.parametrize("moment", ["before", "after"])
def test_an_interrupted_close_releases_the_file_once(tmp_path, monkeypatch, moment):
    """An interrupt can land on either side of the core's return; a handle
    released twice ends the process."""
    p = str(tmp_path / "i.gamut")
    call = _study.call

    def interrupted(name, *args, **kwargs):
        if name != "gamut_close":
            return call(name, *args, **kwargs)
        if moment == "after":
            call(name, *args, **kwargs)
        raise KeyboardInterrupt

    s = table(p)
    s.add_run({"a": 1.0, "c": 2.0})
    monkeypatch.setattr(_study, "call", interrupted)
    with pytest.raises(KeyboardInterrupt):
        s.close()
    monkeypatch.undo()
    s.close()
    s.close()
    with gamut.open(p) as g:
        assert g.get_scalar("c").tolist() == [2.0]


@pytest.mark.parametrize("moment", ["gamut_batch_begin", "gamut_batch_commit"])
def test_an_interrupted_add_says_when_the_runs_were_added(tmp_path, monkeypatch, moment):
    """The cell run again added them twice."""
    p = str(tmp_path / "i.gamut")
    call = _study.call

    def interrupted(name, *args, **kwargs):       # as Python does with a Ctrl-C while the core works
        call(name, *args, **kwargs)
        if name == moment:
            raise KeyboardInterrupt

    added = moment == "gamut_batch_commit"
    with table(p, labels={"s": "group"}) as s:
        for add, note in (
                (lambda: s.add_runs({"a": [1.0, 2.0], "s": ["7", "8"], "c": [1.0, 2.0]}),
                 f"the 2 runs were already added to {p}; do not add them again"),
                (lambda: s.add_run({"a": 3.0, "s": "7", "c": 3.0}),
                 f"the run was already added to {p}; do not add it again")):
            monkeypatch.setattr(_study, "call", interrupted)
            with pytest.raises(KeyboardInterrupt) as e:
                add()
            monkeypatch.setattr(_study, "call", call)
            assert getattr(e.value, "__notes__", []) == ([note] if added else [])
        if added:                                 # the names that came with them are known
            with pytest.raises(gamut.GamutError, match="E9: s: the integer 1 .* the name '8'"):
                s.add_run({"a": 3.0, "s": 1, "c": 3.0})
    with gamut.open(p) as g:
        assert g.row_count == (3 if added else 0)


@pytest.mark.parametrize("name, use", [
    ("gamut_open_append", lambda p: gamut.open(p, "a")),
    ("gamut_open", gamut.open),
    ("gamut_create", lambda p: table(p + ".new")),
    ("gamut_create_model", lambda p: gamut.create_model(p + ".new", writer="t")),
])
def test_an_interrupt_as_a_file_opens_gives_it_up(tmp_path, monkeypatch, name, use):
    """Python raises it once the core has the file, before anyone holds it: a
    second append was refused as long as the first process ran."""
    p = str(tmp_path / "i.gamut")
    with table(p) as s:
        s.add_run({"a": 1.0, "c": 2.0})
    call, opened = _study.call, []

    def interrupted(which, *args, **kwargs):
        call(which, *args, **kwargs)
        if which == name:
            opened.append(args[-1]._obj)
            raise KeyboardInterrupt

    for module in (_study, _models):
        monkeypatch.setattr(module, "call", interrupted)
    with pytest.raises(KeyboardInterrupt):
        use(p)
    monkeypatch.undo()
    assert [h.value for h in opened] == [None] and os.listdir(tmp_path) == ["i.gamut"]
    with gamut.open(p, "a") as s:
        s.add_run({"a": 1.0, "c": 3.0})
    with gamut.open(p) as g:
        assert g.get_scalar("c").tolist() == [2.0, 3.0]


def test_numbers_read_alike_in_a_locale_with_a_decimal_comma(tmp_path):
    p = str(tmp_path / "l.gamut")
    with gamut.create(p, writer="t", parameters={"x": {"units": "1", "lower": 0.25, "upper": 1.5}},
                      scalars={"y": "1", "y_hi": {"units": "1", "of": "y", "statistic": "quantile", "q": 0.975}}) as s:
        s.notes["residual"] = 1.5e-6
        s.add_runs({"x": [0.25, 0.75], "y": [1.0, 2.0], "y_hi": [1.5, 2.5]})
    script = f"""
import locale, sys
for name in ("de_DE.UTF-8", "de_DE.utf8", "fr_FR.UTF-8", "German_Germany.1252"):
    try:
        locale.setlocale(locale.LC_ALL, name)
        break
    except locale.Error:
        pass
else:
    sys.exit(77)
assert locale.localeconv()["decimal_point"] == ","
import gamut
with gamut.open({p!r}) as g:
    assert float(g.describe("x")["lower"]) == 0.25
    assert list(g.related("y")["quantiles"]) == [0.975]
    assert g.select("x > 0.25").tolist() == [1] and g.select("x <= 2.5e-1").tolist() == [0]
    assert g.notes == {{"residual": 1.5e-6}}
"""
    done = subprocess.run([sys.executable, "-c", script], capture_output=True, text=True, env=dict(os.environ))
    if done.returncode == 77:
        pytest.skip("this machine has no locale with a decimal comma")
    assert done.returncode == 0, done.stderr


@pytest.mark.skipif(sys.platform == "win32", reason="limits a process's file size")
def test_a_model_that_does_not_fit_the_disk_says_what_became_of_the_file(tmp_path):
    p = str(tmp_path / "full.gamut")
    script = f"""
import resource, signal, numpy as np, gamut
signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
resource.setrlimit(resource.RLIMIT_FSIZE, (200_000, 200_000))
class Big:
    type = "t.big"
    def save(self): return {{"a": np.ones(400_000), "b": np.ones(400_000)}}
with gamut.create_model({p!r}, writer="t", parameters={{"x": {{"units": "1", "lower": 0, "upper": 1}}}},
                        scalars={{"y": {{"units": "1", "model": "m", "output": "y"}}}}) as f:
    f.add_model("m", Big(), ["x"])
"""
    done = subprocess.run([sys.executable, "-c", script], capture_output=True, text=True, env=dict(os.environ))
    assert "GamutError: cannot write the file (no space left on the device?)" in done.stderr, done.stderr
    assert "was removed" in done.stderr
    assert not os.path.exists(p)


@pytest.mark.skipif(sys.platform == "win32", reason="limits a process's file size")
def test_an_exchange_file_that_does_not_fit_the_disk_names_the_disk(tmp_path):
    p = str(tmp_path / "full.nc")
    script = f"""
import resource, signal, numpy as np, gamut.exchange
signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
resource.setrlimit(resource.RLIMIT_FSIZE, (200_000, 200_000))
with gamut.exchange.new_study() as s:
    s.set_rows(np.arange(400_000))
    s.add_quantity("p", "Pa", np.random.default_rng(0).random(400_000))
    s.create({p!r})
"""
    done = subprocess.run([sys.executable, "-c", script], capture_output=True, text=True, env=dict(os.environ))
    assert "(no space left on the device?)" in done.stderr and "was removed" in done.stderr, done.stderr
    assert not os.path.exists(p)


def test_a_label_that_holds_its_name_in_a_container_is_refused(tmp_path):
    """A one-row Series or DataArray was stored as its printed text."""
    pd = pytest.importorskip("pandas")
    xr = pytest.importorskip("xarray")
    with labelled(tmp_path / "s.gamut") as s:
        for given in (pd.Series(["ok"], index=[3]), xr.DataArray(["ok"], dims="run"), pd.Index(["ok"])):
            with pytest.raises(gamut.GamutError, match=r"(?s)E5: s: .*is not one value"):
                s.add_run({"a": 1.0, "s": given})
        s.add_run({"a": 1.0, "s": xr.DataArray("ok")})
        s.add_runs({"a": [2.0], "s": pd.Series(["ok"], index=[3])})
    with gamut.open(str(tmp_path / "s.gamut")) as r:
        assert list(r.get_label("s")) == ["ok", "ok"] and r.categories("s") == ["ok"]


def test_none_for_a_number_says_what_a_missing_one_is(tmp_path):
    with labelled(tmp_path / "s.gamut") as s:
        with pytest.raises(gamut.GamutError, match="every value must be a number, or NaN for a missing result"):
            s.add_run({"a": None, "s": "ok"})


def test_a_word_and_a_blank_among_numbers_say_what_a_column_of_numbers_takes(tmp_path):
    # As pandas reads a results table in which one run says "diverged" and another nothing.
    with labelled(tmp_path / "s.gamut") as s:
        with pytest.raises(gamut.GamutError, match="every value must be a number, or NaN for a missing result"):
            s.add_runs({"a": np.array([0.1, "diverged", np.nan], dtype=object), "s": ["ok"] * 3})


def test_nullable_pandas_numbers_are_numbers(tmp_path):
    pd = pytest.importorskip("pandas")
    p = str(tmp_path / "s.gamut")
    with gamut.create(p, writer="t", parameters={"n": {"units": "1", "dtype": "int64"}},
                      scalars={"y": {"units": "1"}}) as s:
        s.add_runs(pd.DataFrame({"n": pd.array([2**53 + 1, 2], dtype="Int64"),
                                 "y": pd.array([0.5, None], dtype="Float64")}))
    with gamut.open(p) as r:
        assert r.get_parameter("n").tolist() == [2**53 + 1, 2]
        np.testing.assert_array_equal(r.get_scalar("y"), [0.5, np.nan])


def test_a_whole_constant_in_a_data_array_stays_whole(tmp_path):
    xr = pytest.importorskip("xarray")
    p = str(tmp_path / "s.gamut")
    gamut.create(p, writer="t", parameters={"a": {"units": "1"}},
                 constants={"k": (xr.DataArray(2**53 + 1), "1")}).close()
    with gamut.open(p) as r:
        assert int(r.get_constant("k")) == 2**53 + 1


@pytest.mark.parametrize("extra", [{"cells": ([5], [0, 3], [0, 2, 1])}, {"mesh_labels": {"zone": [1, 1, 1]}}])
def test_cells_and_mesh_labels_without_points_are_refused(tmp_path, extra):
    """They were left out without a word."""
    p = str(tmp_path / "s.gamut")
    with gamut.create(p, writer="t", mesh="shared", per="fixed", parameters={"a": {"units": "1"}},
                      coordinates={"units": "m", "axes": 2},
                      mesh_labels={"zone": {"at": "node"}}) as s:
        s.set_mesh([[0.0, 0.0], [1.0, 0.0], [0.0, 1.0]], ([5], [0, 3], [0, 1, 2]), {"zone": [0, 0, 1]})
        with pytest.raises(gamut.GamutError, match="come with a run's points"):
            s.add_run({"a": 1.0}, **extra)
        s.add_run({"a": 1.0}, mesh_labels={})
    with gamut.open(p) as r:
        assert r.row_count == 1 and r.get_mesh_label("zone").tolist() == [0, 0, 1]


def test_an_interrupted_append_says_the_rows_were_added(tmp_path, monkeypatch):
    p, q = str(tmp_path / "p.gamut"), str(tmp_path / "q.gamut")
    for path in (p, q):
        with labelled(path) as s:
            s.add_run({"a": 1.0, "s": "ok"})
    from gamut import _files
    done = _files.call

    def interrupted(*args):              # as Python does with a Ctrl-C while the core works
        done(*args)
        raise KeyboardInterrupt

    monkeypatch.setattr(_files, "call", interrupted)
    with pytest.raises(KeyboardInterrupt) as e:
        gamut.append(p, q)
    assert "1 rows were already added" in e.value.__notes__[0]


def test_big_endian_float32_results_stay_float32(tmp_path):
    p = str(tmp_path / "s.gamut")
    with table(p) as s:
        s.add_runs({"a": np.array([1.0], ">f8"), "c": np.array([0.1], ">f4")})
        s.add_runs({"a": np.array([2.0]), "c": np.array([0.2], "f4")})
    with gamut.open(p) as r:
        assert r.describe("c")["dtype"] == "float32"
        assert r.get_scalar("c").tolist() == [np.float32(0.1), np.float32(0.2)]


def test_a_mesh_label_of_one_row_is_a_code_per_node(tmp_path):
    with meshed(tmp_path / "s.gamut") as s:
        s.set_mesh(SQUARE, CELLS, {"zone": [3, 2, 1, 0]})
        s.add_run({"a": 1.0}, fields={"p": np.zeros(4)})
    with gamut.open(str(tmp_path / "s.gamut")) as g:
        assert g.get_mesh_label("zone", 0).tolist() == g.get_mesh_label("zone").tolist() == [3, 2, 1, 0]


def test_cells_of_a_member_given_no_points_are_refused(tmp_path):
    with gamut.create(str(tmp_path / "s.gamut"), writer="t", mesh="changing", per="group:g",
                      parameters={"a": "1"}, labels={"g": "group"}, coordinates={"units": "m", "axes": 2}) as s:
        s.add_run({"a": 1.0, "g": "x"}, points=SQUARE, cells=CELLS)
        with pytest.raises(gamut.GamutError, match="come with a run's points"):
            s.add_runs({"a": [2.0], "g": ["x"]}, points=[None], cells=[([5], [0, 3], [0, 1, 2])])
        s.add_runs({"a": [2.0], "g": ["x"]}, points=[None], cells=[None])


def test_points_may_come_from_a_generator(tmp_path):
    p = str(tmp_path / "s.gamut")
    with meshed(p, mesh="changing", per="run", mesh_labels=None) as s:
        s.add_runs({"a": [1.0, 2.0]}, fields={"p": np.arange(8.0)}, points=(SQUARE + k for k in range(2)),
                   cells=(CELLS for _ in range(2)))
    with gamut.open(p) as r:
        assert r.get_points(1).tolist() == (SQUARE + 1).tolist()


def test_one_name_given_as_text_is_one_name(tmp_path):
    """Its letters were stored: `trained_on` named no study."""
    p, m = str(tmp_path / "s.gamut"), str(tmp_path / "m.gamut")
    with meshed(p, labels={"s": {"role": "status", "categories": "converged"}},
                mesh_labels={"zone": {"at": "node", "categories": "wall"}}) as s:
        s.set_mesh(SQUARE, CELLS, {"zone": [0] * 4})
        s.add_run({"a": 1.0, "s": "converged"}, fields={"p": np.zeros(4)})
    with gamut.open(p) as r:
        assert r.categories("s") == ["converged"] and r.categories("zone") == ["wall"]
        assert list(r.table("a")) == ["a"]
        study = r.describe()["file_id"]
    for given, stored in ((study, study), ([study, "other"], f"{study} other"), ([study.encode()], study)):
        with gamut.create_model(m, writer="t", parameters={"alpha": {"units": "1", "lower": 0, "upper": 1}},
                                labels={"c": {"categories": "clean"}}, trained_on=given,
                                scalars={"y": {"units": "1", "model": "m", "output": "y"}}) as f:
            f.add_model("m", Stored("t.m", {"k": 1}), inputs="alpha")
        with gamut.open(m) as r:
            assert r.describe()["trained_on"] == stored
            assert r.describe("models/m")["inputs"] == "alpha" and r.categories("c") == ["clean"]
        os.remove(m)


def test_what_is_given_in_the_wrong_shape_says_the_right_one(tmp_path):
    p = str(tmp_path / "s.gamut")
    with meshed(p) as s:
        with pytest.raises(gamut.GamutError, match="cells are three arrays, .types, offsets, connectivity."):
            s.set_mesh(SQUARE, [[0, 1, 2, 3]])
        s.set_mesh(SQUARE, CELLS, {"zone": [0] * 4})
        with pytest.raises(gamut.GamutError, match="one column of values per name.*not a list"):
            s.add_runs([{"a": 1.0}, {"a": 2.0}])
        s.add_run({"a": 1.0}, fields={"p": np.zeros(4)})
    with pytest.raises(gamut.GamutError, match="give what select returns"):
        gamut.extract(p, str(tmp_path / "x.gamut"), "a == 1")
    for make in (gamut.create, gamut.create_model):
        with pytest.raises(gamut.GamutError, match="A: a constant is its value and its units.*got 12.5"):
            make(str(tmp_path / "c.gamut"), writer="t", constants={"A": 12.5})
        with pytest.raises(gamut.GamutError, match="E7.*A: a constant is its value and its units.*2.0 is not units"):
            make(str(tmp_path / "c.gamut"), writer="t", constants={"A": [1.0, 2.0]})


@pytest.mark.parametrize("moment", ["gamut_batch_begin", "gamut_batch_values", "gamut_batch_commit", "gamut_close"])
def test_a_signal_handler_may_close_the_study(tmp_path, moment):
    """The call it interrupted went on with the freed file, which ended the process."""
    p = str(tmp_path / "s.gamut")
    script = f"""
import signal, gamut
from gamut import _study
s = gamut.create({p!r}, writer="t", parameters={{"a": "1"}})
s.add_run({{"a": 1.0}})
signal.signal(signal.SIGTERM, lambda *_: s.close())
call = _study.call
def signalled(name, *args, **kw):
    call(name, *args, **kw)
    if name == {moment!r}:
        _study.call = call
        signal.raise_signal(signal.SIGTERM)
_study.call = signalled
try:
    s.add_run({{"a": 2.0}})
    s.close()
    print("done")
except gamut.GamutError as e:
    print(e)
"""
    done = subprocess.run([sys.executable, "-c", script], capture_output=True, text=True, env=dict(os.environ))
    lost = moment in ("gamut_batch_begin", "gamut_batch_values")
    assert done.returncode == 0, done.stderr
    assert ("was closed before this call was done" if lost else "done") in done.stdout
    with gamut.open(p) as r:
        assert r.get_parameter("a").tolist() == ([1.0] if lost else [1.0, 2.0])


def test_a_signal_handler_may_close_a_study_being_read(tmp_path, monkeypatch):
    p = str(tmp_path / "s.gamut")
    with labelled(p) as s:
        s.add_run({"a": 1.0, "s": "ok"})
    s, call = gamut.open(p), _study._lib.call

    def signalled(name, *args, **kw):
        call(name, *args, **kw)
        if name == "gamut_shape":
            s.close()                    # as a handler does, on the thread that reads

    monkeypatch.setattr(_study._lib, "call", signalled)
    with pytest.raises(gamut.GamutError, match="was closed before this call was done$"):
        s.get_parameter("a")


def test_get_constant_names_the_call_that_reads_another_kind(tmp_path):
    p = str(tmp_path / "k.gamut")
    with meshed(p, scalars={"c": "1"}, labels={"s": "group"}, arrays={"w": {"units": "K", "length": 2}},
                constants={"area": (12.5, "m2")}) as s:
        s.set_mesh(SQUARE, labels={"zone": [0, 1, 2, 3]})
        s.add_run({"a": 1.0, "c": 1.5, "s": "x", "w": [1.0, 2.0]}, fields={"p": np.zeros(4)})
    with gamut.open(p) as g:
        assert g.get_constant("area") == 12.5
        for name, says in (("a", "a parameter, not a constant; use get_parameter"),
                           ("w", "an array, not a constant; use get_array"),
                           ("s", "a label, not a constant; use get_label"),
                           ("c", "a scalar, not a constant; use get_scalar"),
                           ("p", "a field, not a constant; use get_field"),
                           ("zone", "a mesh label, not a constant; use get_mesh_label")):
            with pytest.raises(gamut.GamutError) as e:
                g.get_constant(name)
            assert e.value.message == f"{name} is {says}"
            assert callable(getattr(g, says.split()[-1]))
        with pytest.raises(gamut.GamutError, match="coordinates is not a constant"):
            g.get_constant("coordinates")


def test_related_warns_of_two_results_of_one_kind(tmp_path):
    p = str(tmp_path / "r.gamut")
    std, low = {"units": "1", "of": "cl", "statistic": "std"}, {"units": "1", "of": "cl", "statistic": "quantile", "q": 0.05}
    slope = {"units": "m-1", "of": "cl", "with_respect_to": "x"}
    results = {"cl": "1", "s_noise": std, "s_model": std, "q_a": low, "q_b": low, "d_a": slope, "d_b": slope,
               "cd": "1", "cd_std": {**std, "of": "cd"}}
    with gamut.create(p, writer="t", parameters={"x": "m"}, scalars=results) as s:
        s.add_run({"x": 1.0, **{name: 0.5 for name in results}})
    with gamut.open(p) as f:
        with pytest.warns(UserWarning) as said:
            related = f.related("cl")
        assert related["std"] == "s_noise" and related["quantiles"] == {0.05: "q_b"}
        assert related["derivatives"] == {"x": "d_b"}
        assert sorted(str(w.message).split(" of cl;")[0] for w in said) == [
            "d_a and d_b are each declared as the derivative by x",
            "q_a and q_b are each declared as the 0.05 quantile",
            "s_model and s_noise are each declared as the std"]
        assert all(w.filename == __file__ for w in said)
        with warnings.catch_warnings():
            warnings.simplefilter("error")
            assert f.related("cd")["std"] == "cd_std"


def test_a_number_without_units_can_say_so_with_the_number_one(tmp_path):
    p = str(tmp_path / "u.gamut")
    given = {"a": (1.4, 1), "b": (1.4, np.int64(1)), "c": (2.0, np.array("m"))}
    with gamut.create(p, writer="t", parameters={"x": "1"}, constants=given) as s:
        s.add_run({"x": 1.0})
    with gamut.open(p) as f:
        assert [f.describe(n)["units"] for n in "abc"] == ["1", "1", "m"]
    for units in (2, 1.5, True, np.array([1])):
        with pytest.raises(gamut.GamutError, match='is not units .*has "1"'):
            gamut.create(str(tmp_path / "v.gamut"), writer="t", parameters={"x": "1"}, constants={"a": (1.4, units)})


def test_a_label_that_names_every_run_does_not_slow_the_next(tmp_path):
    names = gamut.create(str(tmp_path / "n.gamut"), writer="t", parameters={"x": "1"}, labels={"case": "group"})
    with names as s:
        class Counted(dict):
            def __iter__(self):
                raise AssertionError("the whole table was read for one run")
        s.add_run({"x": 0.0, "case": "c0"})
        s._tables["case"] = Counted(s._tables["case"])
        s.add_run({"x": 1.0, "case": "c1"})
        s.add_run({"x": 2.0, "case": "True"})
        s.add_run({"x": 3.0, "case": True})
    with gamut.open(str(tmp_path / "n.gamut")) as f:
        assert list(f.get_label("case")) == ["c0", "c1", "True", "True"]
