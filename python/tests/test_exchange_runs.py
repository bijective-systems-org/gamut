"""The short way to a gamut/2 study (exchange.new_runs)."""

from collections import deque
from itertools import repeat

import numpy as np
import pytest

from gamut import exchange
from gamut.exchange import ExchangeError

POINTS = [[0.0, 0.0], [1.0, 0.0], [0.0, 1.0]]
WING = {"units": "m", "points": POINTS, "cells": ([5], [0, 3], [0, 1, 2])}


def tunnel(**more):
    return exchange.new_runs(
        inputs={"angle": "degree", "mach": {"units": "1", "role": "condition", "lower": 0.0, "upper": 1.0}},
        results={"cl": "1", "pressure": {"units": "Pa", "support": "wing", "at": "cell"},
                 "heat": {"units": "W m-2", "support": "wing"}, **more},
        supports={"wing": WING})


def test_runs_are_added_and_written(tmp_path):
    runs = tunnel()
    heat = np.array([1.0, 2.0, 3.0], np.float32)
    assert runs.add_run({"angle": 1, "mach": 0.5, "cl": 0.11, "pressure": [4.0], "heat": heat}) == 0
    heat += 1   # the run keeps what it was given
    assert runs.add_run({"angle": 2.0, "mach": 0.6, "cl": "failed", "pressure": "not observed", "heat": heat}) == 1
    assert not list(tmp_path.iterdir())
    runs.create(tmp_path / "a.gamut")
    with exchange.open_study(tmp_path / "a.gamut") as s:
        s.validate()
        rows = s.rows()
        assert rows.tolist() == [0, 1]
        assert s.block("angle", rows)[0].tolist() == [1.0, 2.0]
        assert s.input("angle") == ("design", None) and s.input("mach") == ("condition", (0.0, 1.0))
        cl, why = s.block("cl", rows)
        assert cl[0] == 0.11 and np.isnan(cl[1]) and why.tolist() == [0, exchange.FAILED]
        pressure, why = s.cell_block("pressure", "wing", rows)
        assert pressure[0, 0] == 4.0 and why.tolist() == [[0], [exchange.NOT_OBSERVED]]
        assert s.dtype("heat") == np.float32 and s.dtype("cl") == np.float64
        assert s.block("heat", rows)[0].tolist() == [[1, 2, 3], [2, 3, 4]]
        assert s.geometry("wing").points.tolist() == POINTS
        assert s.cells("wing").node_ids.tolist() == [0, 1, 2]
    # The runs go on after a write, to a new file.
    runs.add_run({"angle": 3.0, "mach": 0.7, "cl": 0.3, "pressure": [5.0], "heat": [1, 2, 3]})
    with pytest.raises(ExchangeError):
        runs.create(tmp_path / "a.gamut")
    runs.create(tmp_path / "b.gamut", for_reader="3.0")
    with exchange.open_study(tmp_path / "b.gamut") as s:
        assert s.row_count() == 3 and s.dtype("heat") == np.float64


def test_a_declaration_is_what_it_was_when_given(tmp_path):
    upper, points = np.array(10.0), np.array(POINTS)
    runs = exchange.new_runs(inputs={"angle": {"units": "degree", "lower": 0, "upper": upper}},
                             results={"heat": {"units": "W m-2", "support": "wing"}},
                             supports={"wing": {"units": "m", "points": points}})
    upper += 10
    points += 1
    runs.add_run({"angle": 1.0, "heat": [1.0, 2.0, 3.0]})
    with runs.study() as s:
        assert s.input("angle") == ("design", (0.0, 10.0))
        assert s.geometry("wing").points.tolist() == POINTS


def test_tables_are_refused_and_columns_taken(tmp_path):
    pd = pytest.importorskip("pandas")
    runs, good = tunnel(), {"angle": 1.0, "mach": 0.5, "cl": 0.11, "pressure": [4.0]}
    with pytest.raises(TypeError, match="not DataFrame"):
        runs.add_run({**good, "heat": pd.DataFrame([[12.0, 18.0, 24.0]])})
    runs.add_run({**good, "heat": pd.DataFrame({"q": [12.0, 18.0, 24.0]})["q"]})
    with runs.study() as s:
        assert s.block("heat", s.rows())[0].tolist() == [[12.0, 18.0, 24.0]]


def test_a_support_without_points_stores_no_reason(tmp_path):
    runs = exchange.new_runs(inputs={"angle": "degree"}, results={"p": {"units": "Pa", "support": "none"}},
                             supports={"none": {"units": "m", "points": np.empty((0, 2))}})
    with pytest.raises(ValueError, match="no reason can be stored"):
        runs.add_run({"angle": 1.0, "p": "failed"})
    runs.add_run({"angle": 1.0, "p": []})
    runs.create(tmp_path / "a.gamut")


def test_the_study_behind_the_runs_takes_more(tmp_path):
    runs = exchange.new_runs(inputs={"angle": "degree"}, results={"cl": "1"})
    runs.add_run({"angle": 1.0, "cl": 0.1})
    with runs.study() as s:
        s.set_text("title", "A sweep")
        s.add_constant("area", "m2", np.array(2.0))
        s.create(tmp_path / "a.gamut")
    with exchange.open_study(tmp_path / "a.gamut") as s:
        assert s.text("title") == "A sweep" and s.constant("area") == 2.0


@pytest.mark.parametrize("change, message", [
    ({"cl": None}, "numbers are needed"),
    ({"cl": "broken"}, "one of the reasons not observed, failed"),
    ({"cl": float("nan")}, "NaN or infinity.*give the reason"),
    ({"cl": [1.0]}, "one number is needed"),
    ({"cl": True}, "numbers are needed"),
    ({"cl": 2**60}, "may not fit float64"),
    ({"heat": [2**53 + 1, 0.0, 0.5]}, "may not fit float64"),
    ({"heat": deque([1.0, 0.0, 0.5])}, "a list or a NumPy array, not deque"),
    ({"heat": repeat(0.0)}, "a list or a NumPy array, not repeat"),
    ({"heat": {0: 1.0, 1: 2.0, 2: 3.0}}, "a list or a NumPy array, not dict"),
    ({"heat": [np.array(True), 0.0, 0.5]}, "not bool"),
    ({"heat": [True, 0.0, 0.5]}, "numbers are needed, not bool"),
    ({"heat": ["1", 0.0, 0.5]}, "numbers are needed"),
    ({"cl": np.ma.masked}, "masked"),
    ({"angle": "failed"}, "an input, which is never missing"),
    ({"heat": [1.0, 2.0]}, "3 numbers are needed, one per site of wing"),
    ({"heat": np.ma.array([1.0, 2.0, 3.0], mask=[0, 1, 0])}, "masked"),
    ({"pressure": [1.0, 2.0, 3.0]}, "1 numbers are needed, one per cell of wing"),
    ({"drag": 1.0}, "drag is not declared"),
])
def test_a_wrong_run_is_refused_and_not_added(change, message):
    runs = tunnel()
    good = {"angle": 1.0, "mach": 0.5, "cl": 0.11, "pressure": [4.0], "heat": [1.0, 2.0, 3.0]}
    with pytest.raises((ValueError, TypeError), match=message):
        runs.add_run({**good, **change})
    for name in good:
        with pytest.raises(ValueError, match=f"{name} is missing"):
            runs.add_run({k: v for k, v in good.items() if k != name})
    assert runs.add_run(good) == 0


@pytest.mark.parametrize("given, message", [
    ({"results": {"cl": {"unit": "1"}}}, "'unit' is none of units, support, at"),
    ({"results": {"cl": {}}}, '"units" is missing'),
    ({"results": {"cl": 1.0}}, "give its units"),
    ({"results": {"angle": "1"}}, "both an input and a result"),
    ({"results": {"p": {"units": "Pa", "support": "tail"}}}, "'tail' is none of the supports"),
    ({"results": {"p": {"units": "Pa", "at": "cell"}}}, 'needs a "support"'),
    ({"results": {"p": {"units": "Pa", "support": "wing", "at": "node"}}}, '"site" or "cell"'),
    ({"results": {"p": {"units": "Pa", "support": "dots", "at": "cell"}}}, "dots has no cells"),
    ({"inputs": {"angle": {"units": "degree", "lower": 1.0}}}, "both"),
    ({"inputs": {"angle": {"units": "degree", "role": "speed"}}}, "role"),
    ({"inputs": {"angle": {"units": "degree", "role": None}}}, "the role is .*not None"),
    ({"inputs": {"angle": {"units": "degree", "lower": 0, "upper": None}}}, "numbers are needed"),
    ({"inputs": {"angle": {"units": "degree", "lower": 0, "upper": 2**53 + 1}}}, "may not fit"),
    ({"supports": {"wing": {"units": "m", "points": [[2**53 + 1, 0.5]]}}}, "may not fit"),
    ({"inputs": {"a/b": "1"}}, "a/b"),
    ({"supports": {"wing": {**WING, "cells": ([5], [0, 3], [1, 2, 3])}}}, "3"),
    ({"supports": {"wing": {**WING, "cells": ([5], [0, 3], [True, 0, 2])}}}, "not bool"),
    ({"supports": {"wing": {**WING, "cells": ([5], [0, 3], [np.array(True), 0, 2])}}}, "not bool"),
    ({"supports": {"wing": {**WING, "cells": ([5], [0, 3], iter([0, 1, 2]))}}}, "a list or a NumPy array"),
    ({"supports": {"wing": {**WING, "cells": {5, 6, 7}}}}, "three arrays"),
    ({"supports": {"wing": {**WING, "cells": ([5], [0, 3], [[0, 1, 2]])}}}, "one list of whole numbers"),
    ({"supports": {"wing": {"units": "m", "points": [1.0, 2.0]}}}, "sites x dimensions"),
])
def test_a_wrong_declaration_is_refused_before_any_run(given, message):
    whole = {"inputs": {"angle": "degree"}, "results": {"cl": "1"},
             "supports": {"wing": WING, "dots": {"units": "m", "points": POINTS}}}
    with pytest.raises((ValueError, TypeError, ExchangeError), match=message):
        exchange.new_runs(**{**whole, **given})


def test_a_failed_run_goes_into_a_study_of_float32_fields(tmp_path):
    def heated(first_row, value, **more):
        runs = exchange.new_runs(inputs={"angle": "degree"}, first_row=first_row, supports={"wing": WING},
                                 results={"heat": {"units": "W m-2", "support": "wing", **more}})
        runs.add_run({"angle": float(first_row), "heat": value})
        return runs

    heated(0, np.ones(3, np.float32)).create(tmp_path / "a.gamut")
    with exchange.open_study(tmp_path / "a.gamut") as a:
        with heated(1, "failed").study() as untyped, pytest.raises(ExchangeError) as e:
            a.create_revision(untyped, 2, tmp_path / "b.gamut")
        assert e.value.rule == "R3"
        with heated(1, "failed", dtype="float32").study() as batch:
            a.create_revision(batch, 2, tmp_path / "b.gamut")
    with exchange.open_study(tmp_path / "b.gamut") as b:
        assert b.dtype("heat") == np.float32 and b.block("heat", b.rows())[1][1].tolist() == [exchange.FAILED] * 3

    with heated(0, [0.1, 1, 2], dtype=np.float32).study() as s:
        assert s.block("heat", s.rows())[0][0, 0] == np.float32(0.1)
    with pytest.raises(ValueError, match="too large for float32"):
        heated(0, [1e39, 1, 2], dtype="float32")
    for bad in ("int64", None, 3, "nothing"):
        with pytest.raises(ValueError, match="dtype"):
            heated(0, [1, 1, 2], dtype=bad)
