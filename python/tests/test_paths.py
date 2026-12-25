"""One file under the names an operating system knows it by: outside ASCII,
and spelled in other ways where the disk or the system takes them."""

from __future__ import annotations

import io
import os
import subprocess
import sys

import numpy as np
import pytest

import gamut
from gamut import exchange
from _model_types import Affine


def table(path, n=1):
    with gamut.create(str(path), writer="t", parameters={"a": "1"}, scalars={"y": "1"}) as s:
        for i in range(n):
            s.add_run({"a": float(i), "y": 10.0 * i})
    return str(path)


def command(folder, *args):
    said = subprocess.run([sys.executable, "-m", "gamut.cli", *args], cwd=folder, capture_output=True,
                          text=True, encoding="utf-8", errors="replace")
    assert said.returncode == 0, said.stderr


@pytest.mark.parametrize("name", ["Z\u00fcrich", "\u6771\u4eac \u7814\u7a76", "e\u0301tude",
                                  "\u00dcn\u00efcode Ordner/Gr\u00f6\u00dfe", "\u03a9mega \U0001f680"])
def test_a_path_in_any_script(tmp_path, name):
    p = tmp_path / f"{name}.gamut"
    p.parent.mkdir(exist_ok=True)
    table(p, 2)
    assert p.exists()
    with gamut.open(str(p), "a") as s:
        s.add_run({"a": 5.0, "y": 50.0})
    part = f"{p}.part.gamut"
    gamut.extract(str(p), part, [0, 2])
    assert gamut.append(str(p), part) == 2
    gamut.write_copy(str(p), f"{p}.copy.gamut")
    assert gamut.validate(f"{p}.copy.gamut").ok
    command(p.parent, "info", p.name)
    command(p.parent, "get", p.name, "y", "-o", f"{p.stem}.csv")
    assert len((p.parent / f"{p.stem}.csv").read_text(encoding="utf-8").splitlines()) == 6
    with exchange.new_study() as study:
        study.set_text("file_id", "path-1")
        study.set_revision(1)
        study.set_rows(np.array([1], dtype=np.int64))
        study.create(f"{p}.nc")
    with exchange.open_study(f"{p}.nc") as back:
        assert back.row_count() == 1


def test_what_is_not_a_path_is_refused(tmp_path, monkeypatch):
    """A buffer's printed form was taken as the file's name."""
    monkeypatch.chdir(tmp_path)
    table("a.gamut")
    declared = {"writer": "t", "parameters": {"a": {"units": "1", "lower": 0, "upper": 1}}}
    for given in (io.BytesIO(), 5, None):
        for use in (lambda: gamut.create(given, **declared), lambda: gamut.create_model(given, **declared),
                    lambda: gamut.open(given), lambda: gamut.open(given, "a"), lambda: gamut.validate(given),
                    lambda: gamut.evaluate(given, {"a": [0.5]}), lambda: gamut.append("a.gamut", given),
                    lambda: gamut.append(given, "a.gamut"), lambda: gamut.extract("a.gamut", given, [0]),
                    lambda: gamut.write_copy(given, "b.gamut"), lambda: exchange.open_study(given)):
            with pytest.raises(TypeError, match=type(given).__name__):
                use()
    with gamut.create_model("m.gamut", writer="t", parameters={"x": {"units": "1", "lower": 0, "upper": 1}},
                            scalars={"y": {"units": "1", "model": "m", "output": "y"}}) as f:
        f.add_model("m", Affine("x", {"y": (0.0, 1.0)}), ["x"])
    with pytest.raises(TypeError, match="BytesIO"):
        gamut.evaluate("m.gamut", {"x": [0.5]}, io.BytesIO())
    assert sorted(os.listdir()) == ["a.gamut", "m.gamut"]


def test_every_kind_of_path_is_taken(tmp_path):
    table(tmp_path / "a.gamut")
    (entry,) = os.scandir(tmp_path)
    for path in (entry, tmp_path / "a.gamut", os.fsencode(entry.path)):
        with gamut.open(path, "a") as s:
            s.add_run({"a": 5.0, "y": 50.0})
        assert gamut.validate(path).ok
    with gamut.open(entry) as s:
        assert s.row_count == 4


@pytest.mark.skipif(os.name != "nt", reason="Windows spells one path in these ways")
@pytest.mark.parametrize("spelled", [lambda p: p.replace("\\", "/"), str.upper, lambda p: os.path.splitdrive(p)[1]],
                         ids=["slashes", "capitals", "no drive"])
def test_one_file_spelled_in_another_way(tmp_path, monkeypatch, spelled):
    monkeypatch.chdir(tmp_path)                   # whose drive a path without one is on
    p = table(tmp_path / "Study.gamut")
    with gamut.open(spelled(p), "a") as s:
        s.add_run({"a": 5.0, "y": 50.0})
        with pytest.raises(gamut.GamutError, match="another session"):
            gamut.open(p, "a")
    with pytest.raises(gamut.GamutError):
        gamut.append(p, spelled(p))               # a file is not appended to itself
    with gamut.open(p) as s:
        assert s.row_count == 2
    assert os.listdir(tmp_path) == ["Study.gamut"]


def test_an_append_keeps_the_letters_of_the_files_name(tmp_path):
    p, q = table(tmp_path / "Study.gamut"), str(tmp_path / "study.gamut")
    if not os.path.exists(q):
        pytest.skip("this disk tells the two names apart")
    with gamut.open(q, "a") as s:
        s.add_run({"a": 5.0, "y": 50.0})
    assert os.listdir(tmp_path) == ["Study.gamut"]
    with gamut.open(p) as s:
        assert s.row_count == 2
