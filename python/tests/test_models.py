"""Model files, the plug-in interface and evaluation, end to end. Every
model type here is the caller's: Gamut stores and checks model data and
computes no model."""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
import warnings

import numpy as np
import pytest

import gamut
from _model_types import Affine, Stored, legacy_nearest


def test_portion_marking_is_copied_into_every_answer(tmp_path):
    """Spec section 7.4: the answer carries the model file's marking; a model
    file without one gives an answer without one."""
    gamut.register_model_type(Affine)
    marked, plain = str(tmp_path / "marked.gamut"), str(tmp_path / "plain.gamut")
    marking = "Example marking — for the study team only"      # free text, UTF-8
    for path, mark in ((marked, marking), (plain, None)):
        with gamut.create_model(path, writer="t", portion_marking=mark,
                                 parameters={"x": {"units": "1", "lower": 0, "upper": 1}},
                                 scalars={"y": {"units": "1", "model": "fit", "output": "y"}}) as mf:
            mf.add_model("fit", Affine("x", {"y": (0.0, 10.0)}), ["x"])
        assert not gamut.validate(path).findings
    with gamut.open(marked) as f:
        assert f.describe()["portion_marking"] == marking
    with gamut.open(plain) as f:
        assert "portion_marking" not in f.describe()
    out = str(tmp_path / "answer.gamut")
    with gamut.evaluate(marked, {"x": [0.2, 0.8]}, path=out) as a:
        assert a.describe()["portion_marking"] == marking
        np.testing.assert_allclose(a.get_scalar("y"), [2.0, 8.0])
    assert not gamut.validate(out).findings
    with gamut.evaluate(plain, {"x": [0.2]}) as a:
        assert "portion_marking" not in a.describe()


def test_model_file_and_evaluation(tmp_path):
    gamut.register_model_type(Affine)
    mp = str(tmp_path / "cl_model.gamut")
    pts = np.array([[0.0], [1.0], [2.0]])
    model = Affine("mach", {"cl": (0.0, 1.0), "p": ([1.0, 1.0, 1.0], [0.0, 10.0, 20.0])})
    with gamut.create_model(mp, writer="example fit", mesh="shared", per="fixed",
                             coordinates={"units": "m", "axes": 1},
                             parameters={"mach": {"units": "1", "role": "condition", "lower": 0.3, "upper": 0.6},
                                         "alpha": {"units": "degree", "role": "condition", "lower": 0.0, "upper": 4.0}},
                             scalars={"cl": {"units": "1", "model": "fit", "output": "cl"}},
                             fields={"p": {"units": "Pa", "at": "node", "model": "fit", "output": "p"}},
                             trained_on=["0000-training-file"]) as f:
        f.set_mesh(pts)
        f.add_model("fit", model, inputs=["mach", "alpha"], repr="affine in mach")
    assert gamut.validate(mp).findings == ()
    with gamut.open(mp) as f:
        assert f.kind == "model" and f.row_count == 0
        assert f.describe("models/fit")["type"] == "tests.affine"
        assert f.describe()["trained_on"] == "0000-training-file"
        file_id = f.describe()["file_id"]
    inputs = {"mach": [0.31, 0.58, 0.45], "alpha": [3.9, 0.2, 2.0]}
    mach = np.array(inputs["mach"])
    out_path = str(tmp_path / "pred.gamut")
    with gamut.evaluate(mp, inputs, path=out_path) as pred:
        np.testing.assert_allclose(pred.get_scalar("cl"), mach)
        np.testing.assert_allclose(pred.get_field("p"), 1.0 + mach[:, None] * [0.0, 10.0, 20.0])
        assert pred.describe()["evaluated_from"] == file_id
        np.testing.assert_array_equal(pred.get_points(), pts)
    assert gamut.validate(out_path).findings == ()
    with gamut.evaluate(mp, {"mach": [], "alpha": []}) as none:
        assert none.row_count == 0 and none.get_scalar("cl").shape == (0,)
    # An answer of the wrong width is refused.
    wide = str(tmp_path / "wide.gamut")
    with gamut.create_model(wide, writer="t", parameters={"x": {"units": "1", "lower": 0, "upper": 1}},
                             scalars={"y": {"units": "1", "model": "fit", "output": "y"}}) as mf:
        mf.add_model("fit", Affine("x", {"y": ([10.0, 11.0], [0.0, 0.0])}), ["x"])
    with pytest.raises(gamut.GamutError, match="fit gave 2 values for the values of y, not 1") as err:
        gamut.evaluate(wide, {"x": [0.5]})
    assert err.value.rule == "E5"
    # In memory: a temporary file that disappears on close.
    p = gamut.evaluate(mp, inputs)
    path = p.path
    assert p.row_count == 3
    p.close()
    assert not os.path.exists(path)


def _legacy_file(path):
    with gamut.create_model(path, writer="an older release",
                             parameters={"x": {"units": "1", "lower": 0, "upper": 1}},
                             scalars={"y": {"units": "1", "model": "fit", "output": "y"}}) as mf:
        mf.add_model("fit", legacy_nearest(), ["x"], repr="nearest of 2 points")


def test_a_nearest_file_is_read_validated_and_copied_but_never_evaluated_by_gamut(tmp_path):
    p, cp, out = (str(tmp_path / n) for n in ("old.gamut", "copy.gamut", "answer.gamut"))
    _legacy_file(p)
    assert not hasattr(gamut, "Nearest") and "Nearest" not in gamut.__all__
    assert "nearest" not in gamut._models._REGISTRY
    assert gamut.validate(p).findings == ()
    with gamut.open(p) as f:
        d = f.describe("models/fit")
        assert (d["type"], d["inputs"], d["repr"]) == ("nearest", "x", "nearest of 2 points")
        numbers = f.model_numbers("fit")
    assert numbers["columns"] == ["x"] and numbers["x"].tolist() == [[0.1], [0.9]]
    assert numbers["lower"].tolist() == [0.0] and numbers["outputs"]["y"].tolist() == [1.0, 2.0]
    gamut.write_copy(p, cp)
    assert gamut.validate(cp).findings == ()
    with gamut.open(cp) as f:
        assert f.describe("models/fit")["type"] == "nearest"
        assert f.model_numbers("fit")["outputs"]["y"].tolist() == [1.0, 2.0]
    # Evaluating names the missing type and leaves nothing: no file, and no
    # warning for the input outside the bounds.
    for path in (out, None):
        with warnings.catch_warnings(record=True) as caught:
            warnings.simplefilter("always")
            with pytest.raises(gamut.GamutError, match="the model fit is of type 'nearest'.*not registered"):
                gamut.evaluate(p, {"x": [0.5, 2.0]}, path=path)
        assert caught == []
    assert not os.path.exists(out)
    assert "nearest" not in gamut._models._REGISTRY


class FirstPoint:
    """A caller's own evaluator for files of type "nearest": it answers every
    row with the first stored point's outputs."""

    type = "nearest"

    def __init__(self, outputs):
        self.outputs = {k: np.asarray(v) for k, v in outputs.items()}

    @classmethod
    def load(cls, numbers):
        return cls(numbers["outputs"])

    def save(self):
        return {"outputs": self.outputs}

    def call(self, inputs, wanted):
        rows = len(inputs["x"])
        return {o: {"values": np.repeat(self.outputs[o][:1], rows, axis=0)} for o, *_ in wanted}


def test_an_older_core_cannot_answer_in_place_of_the_application():
    # A 2.x core can answer a nearest model without asking the caller: the
    # package refuses to load one, before calling it (test_binding loads).
    with pytest.raises(ImportError, match="GAMUT_LIBRARY") as refused:
        gamut._lib._check_major("/old/libgamut.so", "2.3.2")
    assert "the Gamut 2.3.2 core; this package needs a 3.x core" in str(refused.value)


def test_an_application_evaluates_a_nearest_file_with_its_own_type(tmp_path):
    p, out = str(tmp_path / "old.gamut"), str(tmp_path / "answer.gamut")
    _legacy_file(p)
    gamut.register_model_type(FirstPoint)
    with gamut.evaluate(p, {"x": [0.2, 0.8]}, path=out) as answer:
        assert answer.get_scalar("y").tolist() == [1.0, 1.0]
    assert gamut.validate(out).findings == ()


@pytest.mark.parametrize("damage", ["missing", "bounds", "columns", "output", "x", "outputs/y"])
def test_a_bad_legacy_table_never_reaches_the_application(tmp_path, damage):
    import h5py

    model, out = str(tmp_path / "old.gamut"), str(tmp_path / "answer.gamut")
    _legacy_file(model)
    with h5py.File(model, "r+") as f:
        table = f["models/fit"]
        if damage == "missing":
            del table["upper"]
        elif damage == "bounds":
            table["upper"][0] = 3.0
        elif damage == "columns":
            table["columns"][0] = b"z"
        elif damage == "output":
            del table["outputs/y"]
        else:
            values = table[damage][:].astype(np.int64)
            del table[damage]
            table.create_dataset(damage, data=values)

    @gamut.register_model_type
    class NeverLoad(FirstPoint):
        @classmethod
        def load(cls, numbers):
            pytest.fail("dispatched a structurally invalid table")

    with pytest.raises(gamut.GamutError) as refused:
        gamut.evaluate(model, {"x": [0.5]}, path=out)
    assert refused.value.rule == "E17"
    assert not os.path.exists(out)


CALLS: list = []


class Linear(Affine):
    """A caller's type under a plain name any software may use."""

    type = "linear"

    def call(self, inputs, wanted):
        CALLS.append((self.type, sorted(inputs)))
        return super().call(inputs, wanted)


class Typed:
    """Doubles an int64 input, and checks each input's type as given."""

    type = "tests.typed"

    @classmethod
    def load(cls, numbers):
        return cls()

    def save(self):
        return {"k": 1}

    def call(self, inputs, wanted):
        CALLS.append((self.type, sorted(inputs)))
        assert inputs["n"].dtype == np.int64 and inputs["x"].dtype == np.float64
        return {"z": {"values": 2 * inputs["n"]}}


def test_each_model_is_evaluated_by_the_type_its_file_names(tmp_path):
    """No fallback between types: a model is evaluated by the type registered
    under exactly the name its file records, with only the inputs it reads,
    as their declared types; a missing type stops the evaluation before any
    model runs."""
    CALLS.clear()
    mp, out = str(tmp_path / "two.gamut"), str(tmp_path / "answer.gamut")
    with gamut.create_model(mp, writer="t",
                             parameters={"x": {"units": "1", "lower": 0.0, "upper": 1.0},
                                         "n": {"units": "1", "dtype": "int64", "lower": 0, "upper": 10}},
                             scalars={"y": {"units": "1", "model": "a", "output": "y"},
                                      "z": {"units": "1", "model": "b", "output": "z"}}) as m:
        m.add_model("a", Linear("x", {"y": (1.0, 4.0)}), ["x"])
        m.add_model("b", Typed(), ["x", "n"])
    gamut.register_model_type(Affine)            # Linear's base, under another name
    gamut.register_model_type(Typed)
    with pytest.raises(gamut.GamutError, match="the model a is of type 'linear'"):
        gamut.evaluate(mp, {"x": [0.25, 0.5], "n": [3, 7]}, path=out)
    assert CALLS == [] and not os.path.exists(out)
    gamut.register_model_type(Linear)
    with gamut.evaluate(mp, {"x": [0.25, 0.5], "n": [3, 7]}, path=out) as answer:
        assert answer.get_scalar("y").tolist() == [2.0, 3.0]
        assert answer.get_scalar("z").tolist() == [6.0, 14.0]
    assert sorted(CALLS) == [("linear", ["x"]), ("tests.typed", ["n", "x"])]
    assert gamut.validate(out).findings == ()


class Line:
    """A model type of a user's own: y = a * x + b with a constant spread."""

    type = "tests.line"

    def __init__(self, a, b, sigma):
        self.a, self.b, self.sigma = a, b, sigma

    @classmethod
    def load(cls, numbers):
        return cls(numbers["a"], numbers["b"], numbers["sigma"])

    def save(self):
        return {"a": self.a, "b": self.b, "sigma": self.sigma, "note": None}

    def call(self, inputs, wanted):
        x = np.asarray(inputs["x"], dtype=float)
        y = self.a * x + self.b
        record = {"values": y, "std": np.full_like(y, self.sigma),
                  "quantiles": {0.025: y - 1.96 * self.sigma, 0.975: y + 1.96 * self.sigma},
                  "derivatives": {"x": np.full_like(y, self.a)}}
        return {"y": record}


def test_plug_in_with_std_quantiles_and_derivatives(tmp_path):
    gamut.register_model_type(Line)
    mp = str(tmp_path / "line.gamut")
    with gamut.create_model(mp, writer="tests",
                             parameters={"x": {"units": "m", "lower": 0.0, "upper": 10.0}},
                             scalars={"y": {"units": "1", "model": "line", "output": "y"},
                                      "y_std": {"units": "1", "model": "line", "output": "y", "of": "y", "statistic": "std"},
                                      "y_lo": {"units": "1", "model": "line", "output": "y", "of": "y",
                                               "statistic": "quantile", "q": 0.025},
                                      "dy_dx": {"units": "m-1", "model": "line", "output": "y", "of": "y",
                                                "with_respect_to": "x"}}) as f:
        f.add_model("line", Line(2.0, 1.0, 0.1), inputs=["x"])
    assert gamut.validate(mp).findings == ()
    with pytest.warns(UserWarning, match="W4"):
        pred = gamut.evaluate(mp, {"x": [1.0, 2.0, 11.0]})
    with pred:
        np.testing.assert_allclose(pred.get_scalar("y"), [3.0, 5.0, 23.0])
        np.testing.assert_allclose(pred.get_scalar("y_std"), [0.1] * 3)
        np.testing.assert_allclose(pred.get_scalar("y_lo"), [3.0 - 0.196, 5.0 - 0.196, 23.0 - 0.196])
        np.testing.assert_allclose(pred.get_scalar("dy_dx"), [2.0] * 3)
        assert pred.related("y")["quantiles"] == {0.025: "y_lo"}


def test_inputs_come_as_a_data_frame_too(tmp_path):
    pd = pytest.importorskip("pandas")
    gamut.register_model_type(Line)
    mp = str(tmp_path / "line.gamut")
    with gamut.create_model(mp, writer="tests", parameters={"x": {"units": "m", "lower": 0.0, "upper": 10.0}},
                            scalars={"y": {"units": "1", "model": "line", "output": "y"}}) as f:
        f.add_model("line", Line(2.0, 1.0, 0.1), inputs=["x"])
    frame = pd.DataFrame({"x": [1.0, 2.0]})
    with gamut.evaluate(mp, frame) as answer:
        assert answer.get_scalar("y").tolist() == [3.0, 5.0]
    with pytest.raises(gamut.GamutError, match="two columns are called x"):
        gamut.evaluate(mp, pd.concat([frame, frame], axis=1))
    with pytest.raises(gamut.GamutError, match="one column of values per name.*not a list"):
        gamut.evaluate(mp, [{"x": 1.0}])


def test_an_answer_of_another_shape_says_what_call_returns(tmp_path):
    mp = str(tmp_path / "m.gamut")
    with gamut.create_model(mp, writer="t", parameters={"x": {"units": "m", "lower": 0, "upper": 1}},
                            scalars={"y": {"units": "1", "model": "m", "output": "y"}}) as f:
        f.add_model("m", Affine("x", {"y": (0, 1)}), inputs=["x"])

    @gamut.register_model_type
    class Bare(Affine):
        def call(self, inputs, wanted):
            return answer

    try:
        for answer, says in (({"y": np.ones(1)}, "gave ndarray for y"), (np.ones(1), "gave ndarray;")):
            with pytest.raises(gamut.GamutError, match=says + ".*dictionary keyed by output"):
                gamut.evaluate(mp, {"x": [0.5]})
    finally:
        gamut.register_model_type(Affine)


def test_refusals(tmp_path):
    mp = str(tmp_path / "bad.gamut")
    with pytest.raises(gamut.GamutError) as e:
        gamut.create_model(mp, writer="t", parameters={"x": "m"})
    assert e.value.rule == "E16"
    with pytest.raises(gamut.GamutError) as e:
        with gamut.create_model(mp, writer="t", parameters={"x": {"units": "m", "lower": 0, "upper": 1}},
                                 scalars={"y": {"units": "1", "model": "missing", "output": "y"}}):
            pass
    assert e.value.rule in ("E16", "E17")
    # A model whose software is not registered can be read but not evaluated.
    mp2 = str(tmp_path / "foreign.gamut")

    class Foreign:
        type = "elsewhere.secret"

        def save(self):
            return {"w": np.zeros(3)}

    with gamut.create_model(mp2, writer="t", parameters={"x": {"units": "m", "lower": 0, "upper": 1}},
                             scalars={"y": {"units": "1", "model": "m", "output": "y"}}) as f:
        f.add_model("m", Foreign(), inputs=["x"])
    with pytest.raises(gamut.GamutError, match="of type 'elsewhere.secret', whose software is not registered"):
        gamut.evaluate(mp2, {"x": [0.5]})
    # What save returns must be a dictionary of data: anything else is named
    # as such, a ragged list is refused, and a float32 array (as model
    # weights often are) is refused by its dtype.
    for numbers, says in (({"w": object()}, "w: object is not model data"),
                          (object(), "save\\(\\) gave object"),
                          ([1.0], "save\\(\\) gave list"),
                          ({"w": [[1], [2, 3]]}, "w: not an array of model data"),
                          ({"w": [1.0, "a"]}, "w: text is stored as one list"),
                          ({"w": [["a"], ["b"]]}, "w: text is stored as one list"),
                          ({"w": np.zeros(2, np.float32)}, "not float32")):
        Foreign.save = lambda self, numbers=numbers: numbers
        with pytest.raises(gamut.GamutError, match=says) as e:
            with gamut.create_model(str(tmp_path / "data.gamut"), writer="t",
                                     parameters={"x": {"units": "m", "lower": 0, "upper": 1}},
                                     scalars={"y": {"units": "1", "model": "m", "output": "y"}}) as f:
                f.add_model("m", Foreign(), inputs=["x"])
        assert e.value.rule == "E18"


def test_malformed_nearest_data_is_refused_as_e17(tmp_path):
    """The writer checks stored data of type "nearest" against spec section
    7.5, as format: columns, bounds and each output's width per point."""
    declared = dict(writer="t", parameters={"x": {"units": "m", "lower": 0, "upper": 1}},
                    scalars={"y": {"units": "1", "model": "n", "output": "y"}})
    for i, (data, says) in enumerate(((legacy_nearest(upper=(2.0,)), "bounds equal its inputs' bounds"),
                                      (legacy_nearest(x=[[0.1, 0.9]]), "x is points x columns"),
                                      (legacy_nearest(columns=("z",)), "columns are exactly its inputs"),
                                      (Stored("nearest", {"columns": ["x"]}), "lower and upper are required"))):
        with gamut.create_model(str(tmp_path / f"add{i}.gamut"), **declared) as f:
            with pytest.raises(gamut.GamutError, match=says) as e:
                f.add_model("n", data, inputs=["x"])
            assert e.value.rule == "E17"
            f.add_model("n", legacy_nearest(), inputs=["x"])
    path = str(tmp_path / "wide.gamut")
    with pytest.raises(gamut.GamutError, match="holds 2 values a point, not 1") as e:
        with gamut.create_model(path, **declared) as f:
            f.add_model("n", legacy_nearest(outputs={"y": [[10, 11], [20, 21]]}), inputs=["x"])
    assert e.value.rule == "E17" and not os.path.exists(path)


class Stretch:
    """A model of the geometry itself: a triangle stretched along x by s."""

    type = "tests.stretch"

    def __init__(self, base):
        self.base = np.asarray(base, dtype=float)

    @classmethod
    def load(cls, numbers):
        return cls(numbers["base"])

    def save(self):
        return {"base": self.base}

    def call(self, inputs, wanted):
        s = np.asarray(inputs["s"], dtype=float)
        pts = np.repeat(self.base[None], len(s), axis=0)
        pts[:, :, 0] *= s[:, None]
        return {"coordinates": {"values": pts}}


class IntStretch(Stretch):
    """Stretch, in whole numbers: int64 coordinates."""

    type = "tests.int_stretch"

    def call(self, inputs, wanted):
        s = np.asarray(inputs["s"]).astype(np.int64)
        pts = np.repeat(self.base.astype(np.int64)[None], len(s), axis=0)
        pts[:, :, 0] *= s[:, None]
        return {"coordinates": {"values": pts}}


def test_a_model_computes_the_coordinates(tmp_path):
    gamut.register_model_type(Stretch)
    gamut.register_model_type(IntStretch)
    mp = str(tmp_path / "shape.gamut")
    base = np.array([[0.0, 0.0, 0.0], [1.0, 0.0, 0.0], [0.0, 1.0, 0.0]])
    with gamut.create_model(mp, writer="tests", mesh="shared", per="run",
                             coordinates={"units": "m", "axes": 3, "model": "shape",
                                          "output": "coordinates"},
                             parameters={"s": {"units": "1", "lower": 1.0, "upper": 3.0}}) as f:
        f.set_mesh(cells=([5], [0, 3], [0, 1, 2]), n_nodes=3)
        f.add_model("shape", Stretch(base), inputs=["s"])
    assert gamut.validate(mp).findings == ()
    with gamut.open(mp) as f:
        d = f.describe("coordinates")
        assert (d["model"], d["output"]) == ("shape", "coordinates")
    # The validator holds the coordinates' model to the rules a result's is.
    import shutil
    import h5py
    for rule, edit in (("E17", lambda a: a.modify("model", np.bytes_(b"nothing"))),
                       ("E17", lambda a: a.__delitem__("output")),
                       ("E16", lambda a: (a.__delitem__("model"), a.__delitem__("output")))):
        bad = str(tmp_path / "bad.gamut")
        shutil.copy(mp, bad)
        with h5py.File(bad, "r+") as h:
            edit(h["mesh/coordinates"].attrs)
        assert rule in {f.rule for f in gamut.validate(bad).errors}
    # The writer refuses a computing model without its output.
    with pytest.raises(gamut.GamutError, match="E17"):
        gamut.create_model(str(tmp_path / "no_output.gamut"), writer="tests", mesh="shared",
                           per="run", coordinates={"units": "m", "axes": 3, "model": "shape"},
                           parameters={"s": {"units": "1", "lower": 1.0, "upper": 3.0}})
    # A copy keeps which model computes the coordinates.
    cp = str(tmp_path / "copy.gamut")
    gamut.write_copy(mp, cp)
    with gamut.open(cp) as f:
        assert f.describe("coordinates")["model"] == "shape"
    with gamut.evaluate(mp, {"s": [1.0, 2.5]}) as pred:
        np.testing.assert_array_equal(pred.get_points(0), base)
        np.testing.assert_array_equal(pred.get_points(1)[:, 0], [0.0, 2.5, 0.0])
    # Integer coordinates are stored as floats, where exact.
    ip = str(tmp_path / "int_shape.gamut")
    with gamut.create_model(ip, writer="tests", mesh="shared", per="run",
                             coordinates={"units": "m", "axes": 3, "model": "shape",
                                          "output": "coordinates"},
                             parameters={"s": {"units": "1", "lower": 1.0, "upper": 3.0}}) as f:
        f.set_mesh(cells=([5], [0, 3], [0, 1, 2]), n_nodes=3)
        f.add_model("shape", IntStretch(base.astype(np.int64)), inputs=["s"])
    with gamut.evaluate(ip, {"s": [2.0, 3.0]}) as pred:
        np.testing.assert_array_equal(pred.get_points(1)[:, 0], [0.0, 3.0, 0.0])


def test_model_numbers_read_back_without_the_type_registered(tmp_path):
    mp = str(tmp_path / "line.gamut")
    with gamut.create_model(mp, writer="tests",
                             parameters={"x": {"units": "m", "lower": 0.0, "upper": 10.0}},
                             scalars={"y": {"units": "1", "model": "line", "output": "y"}}) as f:
        f.add_model("line", Line(2.0, 1.0, 0.1), inputs=["x"])
    assert "tests.line" not in gamut._models._REGISTRY
    with gamut.open(mp) as f:
        assert f.model_numbers("line") == Line(2.0, 1.0, 0.1).save()
        with pytest.raises(gamut.GamutError):
            f.model_numbers("missing")


class Short:
    """A model that returns one value too few."""

    type = "tests.short"

    @classmethod
    def load(cls, numbers):
        return cls()

    def save(self):
        return {"k": 1}

    def call(self, inputs, wanted):
        return {"y": {"values": np.zeros(len(inputs["x"]) - 1)}}


def test_a_failed_evaluation_leaves_no_file(tmp_path):
    gamut.register_model_type(Short)
    mp = str(tmp_path / "short.gamut")
    with gamut.create_model(mp, writer="tests",
                             parameters={"x": {"units": "m", "lower": 0.0, "upper": 10.0}},
                             scalars={"y": {"units": "1", "model": "short", "output": "y"}}) as m:
        m.add_model("short", Short(), ["x"])
    out = str(tmp_path / "out.gamut")
    with pytest.raises(gamut.GamutError):
        gamut.evaluate(mp, {"x": [1.0, 2.0]}, path=out)
    assert not os.path.exists(out)
    import tempfile
    before = set(os.listdir(tempfile.gettempdir()))
    with pytest.raises(gamut.GamutError):
        gamut.evaluate(mp, {"x": [1.0, 2.0]})
    assert {f for f in set(os.listdir(tempfile.gettempdir())) - before if f.endswith(".gamut")} == set()
    # Refused while the new file is being declared, before any model runs.
    import h5py
    with h5py.File(mp, "r+") as f:
        del f["x"].attrs["units"]
    with pytest.raises(gamut.GamutError) as e:
        gamut.evaluate(mp, {"x": [1.0]}, path=out)
    assert e.value.rule == "E7"
    assert not os.path.exists(out)
    with pytest.raises(gamut.GamutError):
        gamut.evaluate(mp, {"x": [1.0]})
    assert {f for f in set(os.listdir(tempfile.gettempdir())) - before if f.endswith(".gamut")} == set()


def test_one_bound_is_refused(tmp_path):
    """Neither bound is taken as 0 when only the other is given."""
    for i, bound in enumerate(({"lower": 0.0}, {"upper": 1.0})):
        for create in (gamut.create, gamut.create_model):
            with pytest.raises(gamut.GamutError) as e:
                create(str(tmp_path / f"{create.__name__}{i}.gamut"), writer="tests",
                       parameters={"x": {"units": "1", **bound}})
            assert e.value.rule == "E16" and "give both bounds" in e.value.message


def test_a_model_file_declares_a_bool_label_as_a_data_file_does(tmp_path):
    mp = str(tmp_path / "flag.gamut")
    with gamut.create_model(mp, writer="tests", labels={"on": bool},
                             parameters={"x": {"units": "m", "lower": 0.0, "upper": 1.0}},
                             scalars={"y": {"units": "1", "model": "m", "output": "y"}}) as m:
        m.add_model("m", Stored("tests.any", {"k": 1}), ["x"])
    with gamut.open(mp) as f:
        assert f.categories("on") == ["false", "true"]


@pytest.mark.parametrize("results, path", [({"scalars": {"y": "1"}}, "y"),
                                           ({"fields": {"p": "Pa"}}, "node_fields/p")])
def test_a_result_declared_by_its_units_alone_is_refused_in_a_model_file(tmp_path, results, path):
    # Units alone declare a data file's result; a model file's also names
    # its model and output, and the core says so.
    mp = tmp_path / "m.gamut"
    with pytest.raises(gamut.GamutError, match="names its model and output") as e:
        gamut.create_model(str(mp), writer="tests", mesh="shared",
                           coordinates={"units": "m", "axes": 2},
                           parameters={"x": {"units": "1", "lower": 0.0, "upper": 1.0}}, **results)
    assert (e.value.rule, e.value.path) == ("E16", path)
    assert not mp.exists()


def test_outside_measures_each_row_against_the_bounds(tmp_path):
    """Zero inside and on a bound, value - lower below, value - upper above,
    NaN for a missing value; a parameter without bounds is refused, not
    reported as inside."""
    import h5py
    p = str(tmp_path / "bounded.gamut")
    with gamut.create(p, writer="tests",
                       parameters={"x": {"units": "m", "lower": 0.0, "upper": 1.0},
                                   "n": {"units": "1", "lower": 2, "upper": 4}, "mach": "1"},
                       scalars={"cl": "1"}) as s:
        s.add_runs({"x": [-0.5, 0.0, 0.25, 1.0, 1.5, 0.5], "n": [1, 2, 3, 4, 5, 6],
                    "mach": [0.5] * 6, "cl": [0.0] * 6})
    with h5py.File(p, "r+") as f:       # the writer never stores a missing parameter (E5)
        f["x"][5] = np.nan
    with gamut.open(p) as s:
        np.testing.assert_array_equal(s.outside("x"), [-0.5, 0.0, 0.0, 0.0, 0.5, np.nan])
        np.testing.assert_array_equal(s.outside("x", rows=[0, 4]), [-0.5, 0.5])
        np.testing.assert_array_equal(s.outside("x", rows=slice(1, 4)), [0.0, 0.0, 0.0])
        assert s.outside("x", rows=4) == 0.5
        assert s.outside("x", rows=[]).shape == (0,)
        np.testing.assert_array_equal(s.outside("n"), [-1.0, 0.0, 0.0, 0.0, 1.0, 2.0])
        with pytest.raises(gamut.GamutError, match="mach declares no bounds"):
            s.outside("mach")
        with pytest.raises(gamut.GamutError, match='no parameter or array "cl"'):
            s.outside("cl")
        with pytest.raises(gamut.GamutError, match='nothing is called "y"'):
            s.outside("y")
        for rows, says in (([6], "outside the 6 positions"), ([3, 1], "strictly increasing"),
                           ([1.5], "positions are integers")):
            with pytest.raises(gamut.GamutError, match=says):
                s.outside("x", rows=rows)


def test_an_answer_marks_the_inputs_outside_the_fitted_range(tmp_path):
    """The answer of evaluate keeps the model's bounds: each row says which
    input lies outside the range the model was fitted on, and how far."""
    gamut.register_model_type(Affine)
    mp = str(tmp_path / "lift.gamut")
    with gamut.create_model(mp, writer="tests",
                             parameters={"mach": {"units": "1", "lower": 0.25, "upper": 0.75},
                                         "alpha": {"units": "degree", "lower": 0.0, "upper": 4.0}},
                             scalars={"cl": {"units": "1", "model": "fit", "output": "cl"}}) as m:
        m.add_model("fit", Affine("alpha", {"cl": (0.0, 0.25)}), inputs=["mach", "alpha"])
    out = str(tmp_path / "answer.gamut")
    with pytest.warns(UserWarning, match="W4"):
        answer = gamut.evaluate(mp, {"mach": [0.125, 0.5, 0.75], "alpha": [2.0, 5.5, -1.0]}, path=out)
    with answer:
        np.testing.assert_array_equal(answer.outside("mach"), [-0.125, 0.0, 0.0])
        np.testing.assert_array_equal(answer.outside("alpha"), [0.0, 1.5, -1.0])
    assert gamut.validate(out).warning_ids == ["W4"]


class Echo:
    """Gives back x as y, and the first node's x coordinate as x0."""

    type = "tests.echo"

    @classmethod
    def load(cls, numbers):
        return cls()

    def save(self):
        return {"k": 1}

    def call(self, inputs, wanted):
        out = {}
        for output, *_ in wanted:
            if output == "x0":
                out[output] = {"values": np.asarray(inputs["coordinates"])[:, 0, 0]}
            else:
                out[output] = {"values": np.asarray(inputs["x"], dtype=float)}
        return out


def test_an_int64_input_past_2_53_is_evaluated_as_an_integer(tmp_path):
    # Bounds are compared exactly and the model is given int64 as int64, so
    # a large integer is neither refused nor misjudged against its bounds.
    big = 2**53 + 1
    seen = []

    class Keep(Echo):
        type = "tests.keep"

        def call(self, inputs, wanted):
            seen.append(inputs["x"])
            return super().call(inputs, wanted)

    gamut.register_model_type(Keep)
    mp = str(tmp_path / "big.gamut")
    with gamut.create_model(mp, writer="tests",
                             parameters={"x": {"units": "1", "dtype": "int64", "lower": 0.0, "upper": float(2**53)}},
                             scalars={"y": {"units": "1", "model": "keep", "output": "y"}}) as m:
        m.add_model("keep", Keep(), ["x"])
    with pytest.warns(UserWarning, match="x is outside the model's domain .* in 1 of 2 rows"):
        out = gamut.evaluate(mp, {"x": [big, 2**53]})
    with out:
        assert out.get_parameter("x").tolist() == [big, 2**53]
        assert out.outside("x").tolist() == [1.0, 0.0]
    assert seen[0].dtype == np.int64 and seen[0].tolist() == [big, 2**53]


def _echo_model(path, per="fixed"):
    with gamut.create_model(path, writer="tests", mesh="shared", per=per,
                             coordinates={"units": "m", "axes": 2},
                             parameters={"x": {"units": "1", "lower": 0.0, "upper": 2.0}},
                             scalars={"x0": {"units": "m", "model": "echo", "output": "x0"}}) as m:
        m.set_mesh(np.array([[1.0, 0.0], [0.0, 1.0]]), cells=([3], [0, 2], [0, 1]))
        m.add_model("echo", Echo(), ["x", "coordinates"])


@pytest.mark.parametrize("missing", [True, False])
def test_evaluation_needs_a_model_identity(tmp_path, monkeypatch, missing):
    import h5py
    gamut.register_model_type(Echo)
    model, out = tmp_path / "echo.gamut", tmp_path / "predictions.gamut"
    _echo_model(str(model))
    with h5py.File(model, "r+") as f:
        del f.attrs["file_id"]
        if not missing:
            f.attrs.create("file_id", np.bytes_(""))
    monkeypatch.setattr(Echo, "call", lambda *args: pytest.fail("model was called"))
    with pytest.raises(gamut.GamutError, match="file_id"):
        gamut.evaluate(str(model), {"x": [1.0]}, path=str(out))
    assert not out.exists()


@pytest.mark.parametrize("shape", [(), (1,)])
def test_evaluation_records_only_a_scalar_model_identity(tmp_path, monkeypatch, shape):
    # The same UUID in a one-element array decodes as the same text, but
    # breaks spec section 9.2: it must not become an answer's evaluated_from.
    import h5py
    gamut.register_model_type(Echo)
    model, out = tmp_path / "echo.gamut", tmp_path / "predictions.gamut"
    _echo_model(str(model))
    with gamut.open(str(model)) as m:
        uuid = m.describe()["file_id"].encode()
    with h5py.File(model, "r+") as f:
        del f.attrs["file_id"]
        f.attrs.create("file_id", np.full(shape, uuid), dtype=h5py.string_dtype("utf-8", len(uuid)))
    if shape:
        assert gamut.validate(str(model)).error_ids == ["E3"]
        monkeypatch.setattr(Echo, "call", lambda *args: pytest.fail("model was called"))
        with pytest.raises(gamut.GamutError, match="E3: file_id"):
            gamut.evaluate(str(model), {"x": [1.0]}, path=str(out))
        assert not out.exists()
    else:
        assert not gamut.validate(str(model)).findings
        with gamut.evaluate(str(model), {"x": [1.0]}, path=str(out)) as a:
            assert a.describe()["evaluated_from"] == uuid.decode()
        assert not gamut.validate(str(out)).findings


@pytest.mark.parametrize("marking", [np.int64(1), np.array([b"a", b"b"])])
def test_evaluation_does_not_carry_a_malformed_marking_as_none(tmp_path, monkeypatch, marking):
    import h5py
    gamut.register_model_type(Echo)
    model, out = tmp_path / "echo.gamut", tmp_path / "predictions.gamut"
    _echo_model(str(model))
    with h5py.File(model, "r+") as f:
        f.attrs.create("portion_marking", marking)
    with monkeypatch.context() as m:
        m.setattr(Echo, "call", lambda *args: pytest.fail("model was called"))
        with pytest.raises(gamut.GamutError, match="E3: portion_marking"):
            gamut.evaluate(str(model), {"x": [1.0]}, path=str(out))
    assert not out.exists()
    raw = "Example marking".encode()
    with h5py.File(model, "r+") as f:
        del f.attrs["portion_marking"]
        f.attrs.create("portion_marking", np.array(raw, dtype=h5py.string_dtype("utf-8", len(raw))))
    with gamut.evaluate(str(model), {"x": [1.0]}, path=str(out)) as a:
        assert a.describe()["portion_marking"] == "Example marking"


def test_coordinates_can_supply_the_only_rows(tmp_path):
    gamut.register_model_type(Echo)
    path = str(tmp_path / "geometry.gamut")
    with gamut.create_model(path, writer="tests", mesh="shared", per="fixed",
                             coordinates={"units": "m", "axes": 2},
                             scalars={"x0": {"units": "m", "model": "echo", "output": "x0"}}) as m:
        m.set_mesh(np.array([[1.0, 0.0], [0.0, 1.0]]), cells=([3], [0, 2], [0, 1]))
        m.add_model("echo", Echo(), ["coordinates"])
    points = np.arange(12, dtype=float).reshape(3, 2, 2)
    with gamut.evaluate(path, {}, coordinates=points) as result:
        np.testing.assert_array_equal(result.get_scalar("x0"), points[:, 0, 0])


def test_given_coordinates_are_the_answers_per_run(tmp_path):
    # Spec section 7.4: coordinates the caller gives are the data file's,
    # per run, though the model file's are fixed.
    gamut.register_model_type(Echo)
    mp = str(tmp_path / "echo.gamut")
    _echo_model(mp)
    given = np.array([[[10.0, 0.0], [0.0, 1.0]], [[50.0, 0.0], [0.0, 1.0]]])
    with gamut.evaluate(mp, {"x": [1.0, 2.0]}, coordinates=given) as out:
        assert out.describe()["per"] == "run"
        assert out.get_scalar("x0").tolist() == [10.0, 50.0]
        np.testing.assert_array_equal(out.get_points(1), given[1])
    # Without them, the stored ones, fixed; and for no rows, no rows.
    with gamut.evaluate(mp, {"x": [1.0]}) as out:
        assert out.describe()["per"] == "fixed" and out.get_scalar("x0").tolist() == [1.0]
    with gamut.evaluate(mp, {"x": []}) as out:
        assert out.row_count == 0


def test_given_coordinates_are_read_rows_first(tmp_path):
    # Coordinates of the same count in another layout are refused, not read
    # as rows x nodes x axes: every value differs, so a misreading would show.
    gamut.register_model_type(Echo)
    mp = str(tmp_path / "echo.gamut")
    _echo_model(mp)
    given = np.arange(12.0).reshape(3, 2, 2)
    x = [0.5, 1.0, 1.5]
    with gamut.evaluate(mp, {"x": x}, coordinates=given) as out:
        assert out.get_scalar("x0").tolist() == [0.0, 4.0, 8.0]
    with gamut.evaluate(mp, {"x": x[:1]}, coordinates=given[:1]) as out:
        assert out.get_scalar("x0").tolist() == [0.0]
    bad = str(tmp_path / "bad.gamut")
    with pytest.raises(gamut.GamutError, match=r"E5: coordinates were given as 2 x 3 x 2, "
                                               r"not rows x nodes x axes \(3 x 2 x 2\)"):
        gamut.evaluate(mp, {"x": x}, path=bad, coordinates=given.swapaxes(0, 1))
    assert not os.path.exists(bad)
    for wrong in (given.reshape(3, 4), given.reshape(-1), given.reshape(3, 2, 2, 1)):
        with pytest.raises(gamut.GamutError, match="E5: coordinates were given"):
            gamut.evaluate(mp, {"x": x}, path=bad, coordinates=wrong)
        assert not os.path.exists(bad)


def test_one_position_derivative_supplies_each_declared_axis(tmp_path):
    # The same count fits a transposed table. Even a correct shape can hide a repeated axis.
    gradient = np.array([[[11., 21.], [12., 22.]], [[31., 41.], [32., 42.]], [[51., 61.], [52., 62.]]])
    given = gradient

    @gamut.register_model_type
    class Sensitivity(Echo):
        type = "test.sensitivity"

        def call(self, inputs, wanted):
            assert wanted.count(("s", "derivative", "coordinates")) == 1
            return {"s": {"values": [1., 2., 3.], "derivatives": {"coordinates": given}}}

    path = str(tmp_path / "sensitivity.gamut")
    fields = {"d" + axis: {"units": "m-1", "at": "node", "of": "s", "model": "fit", "output": "s",
                           "with_respect_to": "coordinates", "axis": axis} for axis in "yx"}
    with gamut.create_model(path, writer="tests", mesh="shared", coordinates={"units": "m", "axes": 2},
                            parameters={"x": {"units": "1", "lower": 0., "upper": 1.}},
                            scalars={"s": {"units": "1", "model": "fit", "output": "s"}}, fields=fields) as m:
        m.set_mesh(np.array([[0., 0.], [1., 0.]]), cells=([3], [0, 2], [0, 1]))
        m.add_model("fit", Sensitivity(), ["x", "coordinates"])

    with gamut.evaluate(path, {"x": [0., 0.5, 1.]}) as result:
        np.testing.assert_array_equal(result.get_field("dx"), gradient[:, :, 0])
        np.testing.assert_array_equal(result.get_field("dy"), gradient[:, :, 1])
    out = str(tmp_path / "bad.gamut")
    for given in (gradient[:, :, 0], gradient.reshape(3, 4), gradient.swapaxes(0, 1)):
        with pytest.raises(gamut.GamutError, match="E5"):
            gamut.evaluate(path, {"x": [0., 0.5, 1.]}, path=out)
        assert not os.path.exists(out)


def test_one_output_read_at_two_widths_is_refused(tmp_path):
    # A scalar and a node field, or a scalar and the coordinates, cannot
    # both be one model output: refused whatever the number of rows.
    gamut.register_model_type(Affine)
    cases = {"field": dict(per="fixed", coordinates={"units": "m", "axes": 1},
                           fields={"f": {"units": "1", "at": "node", "model": "fit", "output": "same"}}),
             "coordinates": dict(per="run", coordinates={"units": "m", "axes": 1, "model": "fit", "output": "same"})}
    for case, kw in cases.items():
        path = str(tmp_path / f"{case}.gamut")
        with gamut.create_model(path, writer="t", mesh="shared",
                                 parameters={"x": {"units": "1", "lower": 0.0, "upper": 1.0}},
                                 scalars={"s": {"units": "1", "model": "fit", "output": "same"}}, **kw) as m:
            if case == "field":
                m.set_mesh(np.array([[0.0], [1.0]]))
            else:
                m.set_mesh(n_nodes=2)
            m.add_model("fit", Affine("x", {"same": (10.0, 10.0)}), ["x"])
        shape = "2" if case == "field" else "2 x 1"
        for x in ([0.5], []):
            with pytest.raises(gamut.GamutError, match=f"E17: .*is read with 1 and with {shape} values per row"):
                gamut.evaluate(path, {"x": x})


class Complex:
    """A model that answers with complex numbers."""

    type = "tests.complex"

    @classmethod
    def load(cls, numbers):
        return cls()

    def save(self):
        return {"k": 1}

    def call(self, inputs, wanted):
        return {"y": {"values": np.array([1 + 2j] * len(inputs["x"]))}}


def test_an_answer_or_input_that_is_not_real_is_refused(tmp_path):
    # A complex, boolean or text value is refused, not cast (which would
    # drop an imaginary part with only a NumPy warning).
    gamut.register_model_type(Complex)
    mp = str(tmp_path / "complex.gamut")
    with gamut.create_model(mp, writer="t", parameters={"x": {"units": "1", "lower": 0.0, "upper": 1.0}},
                             scalars={"y": {"units": "1", "model": "c", "output": "y"}}) as m:
        m.add_model("c", Complex(), ["x"])
    for given in ({"x": [0.5]}, {"x": [0.5 + 1j]}, {"x": [True]}, {"x": np.array([0.5, 1j], dtype=object)},
                  {"x": np.array([0.5, True], dtype=object)},
                  {"x": np.array([0.5, np.datetime64("2026-01-01")], dtype=object)},
                  {"x": np.array([0.5, np.void(b"1")], dtype=object)},
                  {"x": np.array([0.5, np.timedelta64(1, "ns")], dtype=object)},
                  # NumPy 2's variable-width strings
                  *([{"x": np.array(["1"], dtype=np.dtypes.StringDType())}]
                    if hasattr(np.dtypes, "StringDType") else [])):
        with pytest.raises(gamut.GamutError) as e:
            gamut.evaluate(mp, given)
        assert e.value.rule == "E4"


class Wide:
    """Gives back x as int64, past what a float64 holds exactly."""

    type = "tests.wide"

    @classmethod
    def load(cls, numbers):
        return cls()

    def save(self):
        return {"k": 1}

    def call(self, inputs, wanted):
        return {"y": {"values": np.full(len(inputs["x"]), 2**53 + 1, dtype=np.int64)}}


def test_an_answer_is_written_as_written_values_are(tmp_path):
    # The core converts an answer to the result's declared precision as the
    # writer converts written values: an int64 past 2^53 to a float32 result
    # is rounded there, as a float64 result refuses it.
    gamut.register_model_type(Wide)
    for precision, expect in (("float32", [float(2**53)]), ("float64", None)):
        mp = str(tmp_path / f"{precision}.gamut")
        with gamut.create_model(mp, writer="t", parameters={"x": {"units": "1", "lower": 0.0, "upper": 1.0}},
                                 scalars={"y": {"units": "1", "precision": precision, "model": "w",
                                                "output": "y"}}) as m:
            m.add_model("w", Wide(), ["x"])
        if expect is None:
            with pytest.raises(gamut.GamutError) as e:
                gamut.evaluate(mp, {"x": [0.5]})
            assert e.value.rule == "E4"
        else:
            with gamut.evaluate(mp, {"x": [0.5]}) as out:
                assert out.get_scalar("y").tolist() == expect


def test_the_rows_are_counted_on_a_parameter_or_a_label(tmp_path):
    # One run gives an array as a plain vector, wherever it stands among the inputs.
    gamut.register_model_type(Affine)
    mp = str(tmp_path / "m.gamut")
    with gamut.create_model(mp, writer="t", parameters={"x": {"units": "m", "lower": 0, "upper": 1}},
                            labels={"config": {"categories": ["clean", "flap"]}},
                            arrays={"wall": {"units": "K", "length": 4, "lower": 0, "upper": 9}},
                            scalars={"y": {"units": "1", "model": "m", "output": "y"}}) as f:
        f.add_model("m", Affine("x", {"y": (0, 2)}), inputs=["x", "wall", "config"])
    given = {"wall": [1.0, 2.0, 3.0, 4.0], "config": "flap", "x": 0.5}
    for order in (["wall", "config", "x"], ["wall", "x", "config"], ["x", "config", "wall"]):
        with gamut.evaluate(mp, {name: given[name] for name in order}) as answer:
            assert answer.get_scalar("y").tolist() == [1.0]
            assert answer.get_array("wall").tolist() == [given["wall"]]


def test_a_spread_or_derivative_not_given_is_named(tmp_path):
    mp = str(tmp_path / "m.gamut")
    y = {"units": "1", "model": "m", "output": "y"}
    with gamut.create_model(mp, writer="t", parameters={"x": {"units": "m", "lower": 0, "upper": 1}},
                            scalars={"y": y, "y_lo": {**y, "of": "y", "statistic": "quantile", "q": 0.05},
                                     "dy": {**y, "units": "m-1", "of": "y", "with_respect_to": "x"}}) as f:
        f.add_model("m", Affine("x", {"y": (0, 1)}), inputs=["x"])

    @gamut.register_model_type
    class Partial(Affine):
        def call(self, inputs, wanted):
            return {"y": {"values": inputs["x"], **answer}}

    one, by_x = np.ones(1), {"x": np.ones(1)}
    for answer, says in (({"derivatives": by_x, "quantiles": {"0.05": one}},
                          "gave no quantile 0.05 for y; quantiles are keyed by q as a number, not as text such as '0.05'"),
                         ({"derivatives": by_x, "quantiles": {0.95: one}}, "gave no quantile 0.05 for y"),
                         ({"quantiles": {0.05: one}}, "gave no derivative by x for y")):
        with pytest.raises(gamut.GamutError) as e:
            gamut.evaluate(mp, {"x": [0.5]})
        assert e.value.message == f"the model m {says}"


def test_a_model_type_registered_by_another_class_warns(tmp_path):
    def cell():                                   # a notebook cell, which defines its class anew each time
        class Fit(Affine):
            type = "tests.fit"
        return gamut.register_model_type(Fit)

    with warnings.catch_warnings():
        warnings.simplefilter("error")
        first = cell()
        assert cell() is not first
        gamut.register_model_type(gamut.register_model_type(Affine))

    class Other(Affine):
        type = "tests.fit"
    with pytest.warns(UserWarning, match="'tests.fit' was .*Fit and is now .*Other"):
        gamut.register_model_type(Other)
    assert gamut._models._REGISTRY["tests.fit"] is Other


def test_a_model_files_result_keeps_its_round_bits(tmp_path):
    gamut.register_model_type(Affine)
    mp = str(tmp_path / "m.gamut")
    declare = dict(writer="t", parameters={"x": {"units": "m", "lower": 0, "upper": 1}})
    y = {"units": "1", "model": "m", "output": "y"}
    with gamut.create_model(mp, scalars={"y": {**y, "round_bits": 8}}, **declare) as f:
        f.add_model("m", Affine("x", {"y": (0, 1)}), inputs=["x"])
    with gamut.evaluate(mp, {"x": [1 / 3]}) as answer:
        assert answer.describe("y")["round_bits"] == "8"
        assert answer.get_scalar("y").tolist() == [0.3330078125]
    with pytest.raises(gamut.GamutError, match="y: round_bits must be one integer"):
        gamut.create_model(str(tmp_path / "bad.gamut"), scalars={"y": {**y, "round_bits": 2**32 + 8}}, **declare)
    assert not (tmp_path / "bad.gamut").exists()


def test_model_numbers_come_in_alphabetical_order(tmp_path):
    # As the docstrings and the guide say; a list of names keeps the order save gave.
    layers = {name: {"b": 1.0} for name in ("layer0", "layer2", "layer10")}
    mp = str(tmp_path / "m.gamut")
    with gamut.create_model(mp, writer="t", parameters={"x": {"units": "m", "lower": 0, "upper": 1}},
                            scalars={"y": {"units": "1", "model": "m", "output": "y"}}) as f:
        f.add_model("m", Stored("tests.any", {"layers": layers, "order": list(layers)}), ["x"])
    with gamut.open(mp) as f:
        numbers = f.model_numbers("m")
    assert numbers["layers"] == layers and list(numbers["layers"]) == ["layer0", "layer10", "layer2"]
    assert numbers["order"] == list(layers)


def _one_model(path):
    gamut.register_model_type(Affine)
    with gamut.create_model(path, writer="t", parameters={"a": {"units": "1", "lower": 0, "upper": 1}},
                            scalars={"y": {"units": "1", "model": "fit", "output": "y"}}) as s:
        s.add_model("fit", Affine("a", {"y": (0.0, 10.0)}), ["a"])
    return path


def test_an_answer_never_closed_ends_quietly(tmp_path):
    """Windows removes no open file, and the program ended with a traceback after its results."""
    model, scratch = _one_model(str(tmp_path / "m.gamut")), tmp_path / "scratch"
    scratch.mkdir()
    script = f"""
import sys, tempfile, gamut
sys.path.insert(0, {os.path.dirname(__file__)!r})
from _model_types import Affine
tempfile.tempdir = {str(scratch)!r}
gamut.register_model_type(Affine)
answer = gamut.evaluate({model!r}, {{"a": [0.5]}})
print(answer.get_scalar("y").tolist())
"""
    said = subprocess.run([sys.executable, "-c", script], capture_output=True, text=True)
    assert (said.returncode, said.stdout.split(), said.stderr) == (0, ["[5.0]"], "")
    assert os.listdir(scratch) == []


def test_an_answer_whose_file_another_program_holds_closes(tmp_path):
    """On Windows its folder cannot go then, which is no failure of the answer."""
    model = _one_model(str(tmp_path / "m.gamut"))
    with gamut.evaluate(model, {"a": [0.25, 0.5]}) as answer:
        other = open(answer.path, "rb")
        assert answer.get_scalar("y").tolist() == [2.5, 5.0]
    other.close()
    shutil.rmtree(os.path.dirname(answer.path), ignore_errors=True)


def test_an_array_without_values_can_have_long_axes(tmp_path):
    """Nothing is read, so the axes before the empty one ask for no memory."""
    class Wide:
        type = "tests.wide"

        def save(self):
            return {"w": np.empty((50000, 50000, 0))}

    with gamut.create_model(tmp_path / "m.gamut", writer="t",
                            parameters={"x": {"units": "1", "lower": 0, "upper": 1}},
                            scalars={"y": {"units": "1", "model": "fit", "output": "y"}}) as f:
        f.add_model("fit", Wide(), ["x"])
    with gamut.open(tmp_path / "m.gamut") as f:
        assert f.model_numbers("fit")["w"].shape == (50000, 50000, 0)
