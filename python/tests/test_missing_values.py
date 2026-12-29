"""Values that a run does not have: why, and what each call makes of them
(formats/gamut2/SPEC.md 2.6)."""

from __future__ import annotations

import h5py
import numpy as np
import pytest

import gamut
from gamut import exchange

NAN = float("nan")


def wings(path, **more):
    return gamut.create(path, format="gamut/2", inputs={"alpha": {"units": "degree", "role": "condition"}},
                        results={"cl": "1", "flap_angle": "degree"}, labels={"status": {"role": "status"}}, **more)


def refused(what, call, *args, **kw):
    with pytest.raises((gamut.GamutError, ValueError)) as e:
        call(*args, **kw)
    assert what in str(e.value), str(e.value)
    return e.value


# --- not applicable ---------------------------------------------------------------------


def test_a_value_that_the_run_cannot_have(tmp_path):
    path = tmp_path / "s.gamut"
    with wings(path) as study:
        study.add_run({"alpha": 1.0, "cl": 0.1, "flap_angle": "not applicable", "status": "converged"})
        study.add_run({"alpha": 2.0, "cl": "failed", "flap_angle": 20.0, "status": "stalled"})
    study = gamut.open(path)
    assert study.reasons("flap_angle").tolist() == ["not applicable", ""]
    assert np.isnan(study.values("flap_angle")[0])
    assert exchange.open_study(path).block("flap_angle", np.array([0, 1]))[1].tolist() == [exchange.NOT_APPLICABLE, 0]
    assert exchange.REASON_NAMES[exchange.NOT_APPLICABLE] == "not applicable"
    copy = tmp_path / "copy.gamut"
    exchange.repack(path, copy)
    assert gamut.open(copy).reasons("flap_angle").tolist() == ["not applicable", ""]


def test_by_column_as_a_word_or_a_code(tmp_path):
    for k, why in enumerate((["not applicable", ""], [exchange.NOT_APPLICABLE, 0])):
        with gamut.create(tmp_path / f"{k}.gamut", format="gamut/2", n_rows=2) as study:
            study.add_quantity("flap", "degree", [NAN, 5.0], reasons=why)
        assert gamut.open(tmp_path / f"{k}.gamut").reasons("flap").tolist() == ["not applicable", ""]
    with gamut.create(tmp_path / "n.gamut", format="gamut/2", n_rows=2) as study:
        refused("is 0 to 5", study.add_quantity, "flap", "degree", [NAN, 5.0], reasons=[6, 0])


def test_gamut1_has_no_place_for_it(tmp_path):
    with gamut.create(tmp_path / "s.gamut", inputs={"alpha": {"units": "degree", "role": "condition"}}, results={"cl": "1"}) as study:
        refused("gamut/1 has no place for why a value is missing", study.add_run, {"alpha": 1.0, "cl": "not applicable"})
        study.add_run({"alpha": 1.0, "cl": NAN})
    assert gamut.open(tmp_path / "s.gamut").reasons("cl").tolist() == ["unspecified"]


def test_a_file_for_gamut_30_has_the_first_four_alone(tmp_path):
    path = tmp_path / "s.gamut"
    with wings(path) as study:
        study.add_run({"alpha": 1.0, "cl": 0.1, "flap_angle": "not applicable", "status": "converged"})
    assert refused("not applicable", exchange.repack, path, tmp_path / "old.gamut", for_reader="3.0").rule == "X12"
    assert not (tmp_path / "old.gamut").exists()
    # And a file without the marker that has the code all the same is not valid.
    with wings(tmp_path / "f.gamut") as study:
        study.add_run({"alpha": 1.0, "cl": 0.1, "flap_angle": "failed", "status": "converged"})
    old = tmp_path / "older.gamut"
    exchange.repack(tmp_path / "f.gamut", old, for_reader="3.0")
    with h5py.File(old, "r+") as f:
        f["gamut_reason_flap_angle"][0] = 5
    assert refused("not applicable", gamut.open, old).rule == "X12"


def test_late_results_do_not_contradict_it(tmp_path):
    base = tmp_path / "base.gamut"
    with wings(base) as study:
        study.add_run({"alpha": 1.0, "cl": "failed", "flap_angle": "not applicable", "status": "stalled"})
        study.add_run({"alpha": 2.0, "cl": 0.2, "flap_angle": 20.0, "status": "converged"})
    first = gamut.open(base)

    def late(flap):
        with gamut.create(tmp_path / f"{flap}.gamut", format="gamut/2", row_ids=[0],
                          computed_from_version_id=first.describe().version_id) as study:
            study.add_quantity("alpha", "degree", [1.0], role="condition")
            study.add_quantity("cl", "1", [0.1], role="result")
            study.add_quantity("flap_angle", "degree", [NAN if isinstance(flap, str) else flap], role="result",
                               reasons=[flap if isinstance(flap, str) else ""])
        return gamut.open(tmp_path / f"{flap}.gamut")

    e = refused("the base says that it is not applicable there", first.add_results, late(5.0), 2, tmp_path / "no.gamut")
    assert e.rule == "R6"
    first.add_results(late("not applicable"), 2, tmp_path / "yes.gamut")
    out = gamut.open(tmp_path / "yes.gamut")
    assert out.reasons("flap_angle").tolist() == ["not applicable", ""] and out.values("cl").tolist() == [0.1, 0.2]
    # As the reason for the rows that a new quantity does not have.
    with gamut.create(tmp_path / "hinge.gamut", format="gamut/2", row_ids=[1], computed_from_version_id=first.describe().version_id) as study:
        study.add_quantity("alpha", "degree", [2.0], role="condition")
        study.add_quantity("hinge_moment", "N m", [7.0], role="result")
    first.add_results(gamut.open(tmp_path / "hinge.gamut"), 2, tmp_path / "with.gamut", missing="not applicable")
    assert gamut.open(tmp_path / "with.gamut").reasons("hinge_moment").tolist() == ["not applicable", ""]
