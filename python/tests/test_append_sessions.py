"""Appending in sessions (spec section 11.5): a writer stopped partway
leaves the file as it was, readers keep reading it, one session at a time."""

from __future__ import annotations

import os
import subprocess
import sys
import textwrap
import time

import numpy as np
import pytest

import gamut


def table(path, runs):
    with gamut.create(path, writer="t", parameters={"a": "1"},
                      labels={"member": {"role": "group", "categories": []}},
                      scalars={"cl": "1"}) as s:
        for i in range(runs):                    # one run at a time, as the README writes
            s.add_run({"a": float(i), "member": f"m{i % 7}", "cl": float(i)})


def beside(path):
    folder, name = os.path.split(os.path.abspath(path))
    return sorted(f for f in os.listdir(folder) if f.startswith(name + ".appending"))


def test_a_killed_append_leaves_the_file_as_it_was(tmp_path):
    p = str(tmp_path / "c.gamut")
    table(p, 3000)
    child = subprocess.Popen([sys.executable, "-c", textwrap.dedent(f"""
        import gamut
        s = gamut.open({p!r}, mode="a")
        i = 0
        while True:
            s.add_run({{"a": float(i), "member": "m1", "cl": float(i)}})
            if i == 100:
                print("appending", flush=True)
            i += 1
        """)], stdout=subprocess.PIPE, text=True)
    try:
        assert child.stdout.readline().strip() == "appending"
    finally:
        child.kill()
        child.wait()
    assert not gamut.validate(p).findings
    with gamut.open(p) as s:
        assert s.row_count == 3000
        assert s.get_scalar("cl")[:3].tolist() == [0.0, 1.0, 2.0]
    assert beside(p)                              # the stopped session's lock and copy
    with gamut.open(p, mode="a") as s:            # the next session removes them
        s.add_run({"a": 1.0, "member": "m1", "cl": 1.0})
    assert beside(p) == []
    with gamut.open(p) as s:
        assert s.row_count == 3001


def test_one_session_at_a_time_and_readers_keep_the_file(tmp_path):
    p = str(tmp_path / "t.gamut")
    table(p, 2)
    with gamut.open(p, mode="a") as s:
        s.add_run({"a": 9.0, "member": "m0", "cl": 9.0})
        with gamut.open(p) as r:
            assert r.row_count == 2
        with pytest.raises(gamut.GamutError, match="being appended to by another session"):
            gamut.open(p, mode="a")
    with gamut.open(p) as r:
        assert r.row_count == 3
    assert beside(p) == []


def test_an_error_inside_append_keeps_the_runs_before_it(tmp_path):
    # Leaving the block on an error finishes the session, as it always has:
    # the runs added before the error are kept.
    p = str(tmp_path / "e.gamut")
    table(p, 2)
    with pytest.raises(RuntimeError):
        with gamut.open(p, mode="a") as s:
            s.add_run({"a": 9.0, "member": "m0", "cl": 9.0})
            raise RuntimeError("stop")
    with gamut.open(p) as r:
        assert r.row_count == 3
    assert beside(p) == []


@pytest.mark.parametrize("stored", [{"fletcher32": True}, {"compression": "lzf"}])
def test_a_column_stored_as_gamut_does_not_read_is_refused_at_once(tmp_path, stored):
    # Refused at the first run, or at the close, the session's work was lost.
    h5py = pytest.importorskip("h5py")
    p = str(tmp_path / "f.gamut")
    table(p, 3)
    with h5py.File(p, "r+") as f:
        old = f["cl"]
        new = f.create_dataset("new", data=old[:], maxshape=(None,), chunks=(512,), **stored)
        for name in set(old.attrs) - {"DIMENSION_LIST"}:
            new.attrs.create(name, old.attrs[name], dtype=old.attrs.get_id(name).dtype)
        del f["cl"]
        f.move("new", "cl")
        f["cl"].dims[0].attach_scale(f["row"])
    before = open(p, "rb").read()
    with pytest.raises(gamut.GamutError, match="E20"):
        gamut.open(p, mode="a")
    assert open(p, "rb").read() == before
    assert beside(p) == []


def test_a_damaged_value_met_partway_leaves_the_file_as_it_was(tmp_path):
    # The runs reach a chunk that no longer reads after other columns took
    # them; the session ends there, and its close says why.
    h5py = pytest.importorskip("h5py")
    p = str(tmp_path / "d.gamut")
    with gamut.create(p, writer="t", parameters={"a": "1"}, scalars={"q": "1", "r": "1"}) as s:
        x = np.random.default_rng(0).normal(size=5000)
        s.add_runs({"a": x, "q": x, "r": x})
    with h5py.File(p) as f:
        size = f["q"].chunks[0]
        last = f["q"].id.get_chunk_info_by_coord((4999 // size * size,))
    with open(p, "r+b") as f:
        f.seek(last.byte_offset + last.size // 2)
        f.write(b"\xff" * 32)
    before = open(p, "rb").read()
    x = np.ones(size)
    s = gamut.open(p, mode="a")
    with pytest.raises(gamut.GamutError, match="is unchanged") as said:
        s.add_runs({"a": x, "q": x, "r": x})
    assert said.value.rule == "E23"
    with pytest.raises(gamut.GamutError):
        s.close()
    assert open(p, "rb").read() == before
    assert beside(p) == []


def test_a_reader_opening_while_a_session_closes_gets_the_file(tmp_path):
    # Each close renames the copy over the file; an open that meets the
    # rename is tried again, through a symbolic link too.
    p = str(tmp_path / "r.gamut")
    table(p, 1)
    paths = [p]
    if hasattr(os, "symlink") and sys.platform != "win32":
        os.symlink(p, p + ".link")
        paths.append(p + ".link")
    child = subprocess.Popen([sys.executable, "-c", textwrap.dedent(f"""
        import gamut
        for i in range(150):
            with gamut.open({p!r}, mode="a") as s:
                s.add_run({{"a": float(i), "member": "m0", "cl": float(i)}})
        """)])
    failures = []
    while child.poll() is None:
        for q in paths:
            try:
                with gamut.open(q) as s:
                    s.row_count
            except gamut.GamutError as e:
                failures.append(str(e))
        if sys.platform == "win32":
            # Windows replaces a file only while no one has it open, so a
            # session's close waits for gaps such as any reader leaves.
            time.sleep(0.05)
    assert child.returncode == 0
    assert failures == []
    with gamut.open(p) as s:
        assert s.row_count == 151
