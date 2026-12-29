"""What one of two files alone says is refused or told, never passed over, when they are joined and when a model is asked."""
from __future__ import annotations

import re

import numpy as np
import pytest

from gamut import GamutError, exchange

SHARED = ("wall", "freq", "a", "gas", "area", "cl", "p", "other", "body")
UNUSED = ("kind", "zone", "pairs")   # by the model
SAY = {}
for thing in SHARED + UNUSED:
    SAY["long name of " + thing] = lambda s, n=thing: s.set_long_name(n, "Words")
    SAY["description of " + thing] = lambda s, n=thing: s.set_description(n, "Words")
for key in ("title", "license", "references", "source", "note", "marking"):
    SAY[key] = lambda s, k=key: s.set_text(k, "Words")
SAY["keyed note"] = lambda s: s.set_notes({"k": "Words"})
SAY["bounds"] = lambda s: s.declare_input("b", "condition", (0.0, 2.0))
SAY["reference value of a"] = lambda s: s.set_reference_values("a", {"area": "area"})
SAY["reference value of cl"] = lambda s: s.set_reference_values("cl", {"area": "area"})
SAY["direction of a"] = lambda s: s.set_frame_component("a", None, "body", "x")
SAY["direction of cl"] = lambda s: s.set_frame_component("cl", None, "body", "x")
SAY["frame of wall"] = lambda s: s.set_support_frame("wall", "body", ["x", "z"])
# What a frame says of itself comes with it.
WIND = {"axis of wind": {"axes": {"x": "ex"}}, "origin of wind": {"origin": "ex"}, "cylindrical axis of wind": {"cylindrical_axis": "x"}}
SAY.update(dict.fromkeys(WIND))
SAY["round_bits"] = lambda s: s.set_round_bits("cl", 20)


def ids(*values):
    return np.array(values, np.int64)


def study(row=None, missing=False, say=None, wind=None):
    """One row, or none for a model."""
    s, n = exchange.new_study(), 0 if row is None else 1
    if n:
        s.set_rows(ids(row))
    for name in ("wall", "other"):
        s.add_support(name, "m", ids(0, 1), np.array([[0.0, 0.0], [1.0, 0.0]]))
    s.add_coordinate_axis("freq", "Hz", np.array([1.0, 2.0]))
    for name in "ab":
        s.add_quantity(name, "1", np.ones(n))
    for name in "a" if n else "ab":   # a model declares each
        s.declare_input(name, "condition", (0.0, 5.0))
    s.add_typed_quantity("heat", "1", np.ones((n, 2)), (), "wall")
    s.add_row_label("gas", "condition", ["air"], np.zeros(n, np.int32))
    s.add_constant("area", "m2", np.array(2.0))
    s.add_frame("body")
    for axis, value in zip("xyz", (1.0, 0.0, 0.0)):
        s.add_constant(f"ex_{axis}", "1", np.array(value)), s.set_frame_component(f"ex_{axis}", "ex", "body", axis)
    s.add_frame("wind", **{"parent": "body", **(wind or {})})
    for name, axes, support, shape in (("cl", (), None, (n,)), ("p", (), "other", (n, 2)), ("sp", ("freq",), None, (n, 2))):
        s.add_typed_quantity(name, "1", np.full(shape, np.nan if missing else 1.0), axes, support, np.full(shape, 2, np.uint8) if missing else None)
    if n:
        s.add_row_label("kind", "categorical", ["x"], np.zeros(n, np.int32))
        s.add_mesh_label("zone", "wall", "sites", np.zeros(2, np.int32), ["w"])
        s.add_correspondence("pairs", "wall", "other", ids(0, 1), ids(0, 1))
    if say:
        say(s)
    return s


def saved(s, path, name):
    s.set_text("file_id", name), s.set_revision(1)
    s.create(path)
    return exchange.open_study(path)


def revision(d, first, second):
    a, b = saved(study(0, **first), d / "a", "a"), study(1, **second)
    return lambda: a.create_revision(b, 2, d / "c")


def results(d, first, second):
    a, b = saved(study(0, missing=True, **first), d / "a", "a"), study(0, **second)
    return lambda: a.add_results(b, 2, d / "c", assume_same_study=True)


def model(d, first, second):
    outputs = {name: name for name in ("cl", "p", "sp")}
    study(**first).create_contract("m", 1, [exchange.Operation("o", "t", ["a", "b", "heat", "gas"], outputs, {})], d / "a")
    m, q = exchange.open_contract(d / "a"), saved(study(0, **second), d / "q", "q")
    return lambda: m.prepare_request(q, ids(0), "r", 1)


# The request uses nothing else of a query (SPEC.md 8.1), and the prediction has none of these texts.
# What it holds under the name of a result is told where it is something else, and no words of one side make it that.
IGNORED = {"title", "license", "references", "source", "keyed note", "bounds", "round_bits",
           *(f"{what} of {thing}" for what in ("long name", "description") for thing in (*UNUSED, "cl", "p"))}


@pytest.mark.parametrize("ask", [revision, results, model])
def test_what_one_file_alone_says(tmp_path, capfd, ask):
    def lines():
        return {re.sub(r'"[^"]*/[^"]*"', "", line) for line in capfd.readouterr().err.replace(";", "\n").splitlines()}

    def asked(name, first, second):
        (tmp_path / name).mkdir()
        call = ask(tmp_path / name, first, second)
        lines()
        try:
            call()
        except GamutError:   # of the call alone: each file by itself is right
            return None
        return lines()

    usual = asked("usual", {}, {})
    for k, (what, say) in enumerate(SAY.items()):
        for side in (0, 1):
            if ask is model and (what in IGNORED or (what, side) == ("note", 1)):
                continue
            said = asked(f"{k}-{side}", *(({"say": say, "wind": WIND.get(what)}, {}) if side == 0 else ({}, {"say": say, "wind": WIND.get(what)})))
            assert said is None or said - usual, f"{ask.__name__}: the {what} of the {('first', 'second')[side]} file is passed over"
