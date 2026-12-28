"""Appending in sessions (spec section 11.5): a writer stopped partway
leaves the file as it was, readers keep reading it, one session at a time."""

from __future__ import annotations

import gc
import os
import shutil
import subprocess
import sys
import textwrap
import threading
import time
import warnings

import numpy as np
import pytest

import gamut


def table(path, runs):
    with gamut.create(path, writer="t", parameters={"a": "1"},
                      labels={"member": {"role": "group", "categories": []}},
                      scalars={"cl": "1"}) as s:
        for i in range(runs):                    # one run at a time, as the README writes
            s.add_run({"a": float(i), "member": f"m{i % 7}", "cl": float(i)})


def beside(path, suffix=".appending"):
    folder, name = os.path.split(os.path.abspath(path))
    return sorted(f for f in os.listdir(folder) if f.startswith(name + suffix))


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


def values(path):
    with gamut.open(path) as s:
        return s.get_scalar("cl").tolist()


def replaced_by_another(p):
    table(p + ".new", 5)
    os.replace(p + ".new", p)


def replaced_by_an_append_without_the_lock(p):
    copy = p + ".copy.gamut"
    shutil.copyfile(p, copy)
    with gamut.open(copy, mode="a") as s:
        s.add_run({"a": 7.0, "member": "m0", "cl": 7.0})
    os.replace(copy, p)


def replaced_by_its_twin(p):
    h5py = pytest.importorskip("h5py")
    # One size and one time: only the file's number tells.
    was = os.stat(p)
    shutil.copy2(p, p + ".new")
    with h5py.File(p + ".new", "r+") as f:
        h5py.h5a.open(f.id, b"writer").write(np.array(b"u", h5py.string_dtype("utf-8", 1)))
    os.utime(p + ".new", ns=(was.st_atime_ns, was.st_mtime_ns))
    assert os.stat(p + ".new").st_size == was.st_size
    os.replace(p + ".new", p)


def changed_in_place(p):
    h5py = pytest.importorskip("h5py")
    size = os.path.getsize(p)
    time.sleep(0.05)                              # longer than a step of the file's clock
    with h5py.File(p, "r+", locking=False) as f:
        h5py.h5a.open(f.id, b"writer").write(np.array(b"u", h5py.string_dtype("utf-8", 1)))
    assert os.path.getsize(p) == size


CHANGES = [replaced_by_another, replaced_by_an_append_without_the_lock, changed_in_place, replaced_by_its_twin]


@pytest.mark.parametrize("change", CHANGES)
def test_a_file_changed_while_it_is_appended_to_is_kept(tmp_path, change):
    p = str(tmp_path / "f.gamut")
    table(p, 2)
    with pytest.importorskip("h5py").File(p, "r+"):
        pass                                      # its size is from here on what h5py leaves
    s = gamut.open(p, mode="a")
    s.add_run({"a": 9.0, "member": "m0", "cl": 9.0})
    change(p)
    with open(p, "rb") as f:
        theirs = f.read()
    with pytest.raises(gamut.GamutError, match="replaced or changed") as e:
        s.close()
    kept, = beside(p, ".appended-")
    assert kept in str(e.value) and p in str(e.value)
    with pytest.raises(gamut.GamutError) as again:   # closing again cannot help, and says the same
        s.close()
    assert str(again.value) == str(e.value)
    with pytest.raises(gamut.GamutError):
        s.add_run({"a": 9.0, "member": "m0", "cl": 9.0})
    with warnings.catch_warnings(record=True) as said:
        warnings.simplefilter("always")
        s.__del__()                               # as Python does, whenever nothing holds it
    assert not said                               # the refused close said it
    with open(p, "rb") as f:
        assert f.read() == theirs
    assert beside(p) == []
    # The next session goes on from the newer file and leaves the kept copy.
    with gamut.open(p, mode="a") as s:
        s.add_run({"a": 1.0, "member": "m1", "cl": 1.0})
    kept = str(tmp_path / kept)
    assert values(kept) == [0.0, 1.0, 9.0]
    assert not gamut.validate(kept).findings
    if os.name != "nt":
        assert os.stat(kept).st_mode == os.stat(p).st_mode


def test_a_file_deleted_while_it_is_appended_to_does_not_come_back(tmp_path):
    p = str(tmp_path / "d.gamut")
    table(p, 2)
    with pytest.raises(gamut.GamutError, match="moved or deleted") as e:
        with gamut.open(p, mode="a") as s:
            s.add_run({"a": 9.0, "member": "m0", "cl": 9.0})
            os.remove(p)
    kept, = beside(p, ".appended-")
    assert kept in str(e.value)
    assert not os.path.exists(p) and beside(p) == []
    assert values(str(tmp_path / kept)) == [0.0, 1.0, 9.0]


@pytest.mark.skipif(os.name == "nt", reason="Windows keeps a folder with a locked file in it")
def test_a_folder_deleted_while_its_file_is_appended_to(tmp_path):
    folder = tmp_path / "gone"
    folder.mkdir()
    p = str(folder / "d.gamut")
    table(p, 2)
    s = gamut.open(p, mode="a")
    s.add_run({"a": 9.0, "member": "m0", "cl": 9.0})
    shutil.rmtree(folder)
    with pytest.raises(gamut.GamutError, match="cannot find"):
        s.close()
    assert not folder.exists()


@pytest.mark.skipif(os.name == "nt", reason="Windows keeps a folder with a locked file in it")
def test_a_folder_moved_away_and_back_loses_nothing(tmp_path):
    folder, away = tmp_path / "here", tmp_path / "away"
    folder.mkdir()
    p = str(folder / "d.gamut")
    table(p, 2)
    s = gamut.open(p, mode="a")
    s.add_run({"a": 9.0, "member": "m0", "cl": 9.0})
    folder.rename(away)
    with pytest.raises(gamut.GamutError, match="cannot find"):
        s.close()
    away.rename(folder)
    s.close()
    assert values(p) == [0.0, 1.0, 9.0]
    assert beside(p) == beside(p, ".appended-") == []


def test_a_session_that_added_nothing_leaves_a_newer_file_quietly(tmp_path):
    p = str(tmp_path / "n.gamut")
    table(p, 2)
    with gamut.open(p, mode="a"):
        replaced_by_another(p)
    assert values(p) == [0.0, 1.0, 2.0, 3.0, 4.0]
    with gamut.open(p, mode="a") as s:
        with pytest.raises(gamut.GamutError):
            s.add_run({"a": 9.0, "member": "m0", "cl": float("nan"), "none": 1.0})
        os.remove(p)
    assert os.listdir(tmp_path) == []


@pytest.mark.skipif(os.name == "nt" or not os.path.isdir("/proc/self/fd"), reason="needs /proc")
def test_a_session_holds_no_handle_on_the_file_itself(tmp_path):
    # NFS moves a file that is open aside when another takes its name, and
    # then a rename that fails leaves nothing at the path.
    p = str(tmp_path / "h.gamut")
    table(p, 2)
    with gamut.open(p, mode="a") as s:
        s.add_run({"a": 9.0, "member": "m0", "cl": 9.0})
        held = [os.path.realpath(f"/proc/self/fd/{n}") for n in os.listdir("/proc/self/fd")]
        assert os.path.realpath(p) not in held


def test_a_forgotten_session_leaves_a_newer_file_and_warns(tmp_path):
    p = str(tmp_path / "g.gamut")
    table(p, 2)
    s = gamut.open(p, mode="a")
    s.add_run({"a": 9.0, "member": "m0", "cl": 9.0})
    replaced_by_another(p)
    with pytest.warns(UserWarning, match="replaced or changed"):
        del s
        gc.collect()
    assert values(p) == [0.0, 1.0, 2.0, 3.0, 4.0]
    assert len(beside(p, ".appended-")) == 1


def test_an_error_in_the_block_does_not_hide_that_the_runs_were_kept_apart(tmp_path):
    p = str(tmp_path / "e.gamut")
    table(p, 2)
    with pytest.warns(UserWarning, match="replaced or changed"), pytest.raises(RuntimeError, match="stop"):
        with gamut.open(p, mode="a") as s:
            s.add_run({"a": 9.0, "member": "m0", "cl": 9.0})
            replaced_by_another(p)
            raise RuntimeError("stop")
    assert values(p) == [0.0, 1.0, 2.0, 3.0, 4.0]


def test_what_leaves_the_bytes_alone_does_not_stop_an_append(tmp_path):
    # Reading it, its permissions and a second name.
    p = str(tmp_path / "f.gamut")
    table(p, 2)
    with gamut.open(p, mode="a") as s:
        s.add_run({"a": 9.0, "member": "m0", "cl": 9.0})
        assert values(p) == [0.0, 1.0]
        os.chmod(p, 0o600)
        if os.name != "nt":
            os.link(p, str(tmp_path / "second"))
    assert values(p) == [0.0, 1.0, 9.0]
    assert beside(p) == beside(p, ".appended-") == []


@pytest.mark.skipif(os.name == "nt", reason="Windows keeps lists of who may do what")
def test_permissions_changed_while_the_file_is_open_stay_changed(tmp_path):
    p = str(tmp_path / "p.gamut")
    table(p, 2)
    for mode in (0o600, 0o664, 0o440):
        with gamut.open(p, mode="a") as s:
            s.add_run({"a": 9.0, "member": "m0", "cl": 9.0})
            os.chmod(p, mode)
        assert os.stat(p).st_mode & 0o7777 == mode
    assert values(p) == [0.0, 1.0, 9.0, 9.0, 9.0]


@pytest.mark.skipif(os.name == "nt", reason="Windows copies without giving the bytes")
def test_a_time_that_moved_alone_does_not_stop_an_append(tmp_path):
    # A network drive can set a file's time after the program that wrote it is done.
    p = str(tmp_path / "t.gamut")
    table(p, 2)
    with gamut.open(p, mode="a") as s:
        s.add_run({"a": 9.0, "member": "m0", "cl": 9.0})
        os.utime(p, (1.0, 1.0))
    assert values(p) == [0.0, 1.0, 9.0]


@pytest.mark.parametrize("bits", [(7, 0x80, 35, 0x40), (3, 0x80, 31, 0x40), (0, 1, 8, 1), (0, 1, 32, 1)])
def test_two_small_changes_do_not_hide_each_other(tmp_path, bits):
    # -1 to 1 and 0 to 2 in float32 are a bit each, and once cancelled in the checksum.
    p = str(tmp_path / "t.gamut")
    table(p, 2)
    s = gamut.open(p, mode="a")
    s.add_run({"a": 9.0, "member": "m0", "cl": 9.0})
    with open(p, "r+b") as f:
        theirs = bytearray(f.read())
        for at, bit in (bits[:2], bits[2:]):
            theirs[1024 + at] ^= bit
        f.seek(0)
        f.write(theirs)
    os.utime(p, (1.0, 1.0))
    with pytest.raises(gamut.GamutError, match="replaced or changed"):
        s.close()
    with open(p, "rb") as f:
        assert f.read() == theirs


@pytest.mark.skipif(os.name == "nt", reason="a symbolic link needs a right on Windows")
def test_a_link_to_the_file_is_followed_and_a_new_link_is_not(tmp_path):
    p, link = str(tmp_path / "f.gamut"), str(tmp_path / "link.gamut")
    table(p, 2)
    os.symlink(p, link)
    with gamut.open(link, mode="a") as s:
        s.add_run({"a": 9.0, "member": "m0", "cl": 9.0})
    assert os.path.islink(link) and values(p) == [0.0, 1.0, 9.0]
    # The link points elsewhere before the close: the runs go to the file that was opened.
    table(str(tmp_path / "g.gamut"), 1)
    with gamut.open(link, mode="a") as s:
        s.add_run({"a": 8.0, "member": "m0", "cl": 8.0})
        os.remove(link)
        os.symlink(str(tmp_path / "g.gamut"), link)
    assert values(p) == [0.0, 1.0, 9.0, 8.0] and values(link) == [0.0]


@pytest.mark.skipif(not os.path.isdir("/proc/self/fd"), reason="needs /proc")
def test_a_file_replaced_while_its_bytes_are_compared_is_kept(tmp_path):
    # A time that moved alone has the bytes read, which takes a while.
    p, new = str(tmp_path / "b.gamut"), str(tmp_path / "new.gamut")
    with gamut.create(p, writer="t", parameters={"a": "1"}, scalars={"cl": "1"}) as s:
        s.add_runs({"a": np.random.default_rng(1).random(4_000_000), "cl": np.zeros(4_000_000)})
    table(new, 5)
    s = gamut.open(p, mode="a")
    s.add_run({"a": 9.0, "cl": 9.0})
    os.utime(p, (1.0, 1.0))
    started = threading.Event()

    def being_read():
        for n in os.listdir("/proc/self/fd"):
            try:
                if os.readlink(f"/proc/self/fd/{n}") == p:
                    return True
            except OSError:
                pass
        return False

    def replace():
        started.set()
        end = time.monotonic() + 60
        while time.monotonic() < end:             # open twice in a row: not only to look at its time
            if being_read() and not time.sleep(0.001) and being_read():
                os.replace(new, p)
                return

    replacing = threading.Thread(target=replace)
    replacing.start()
    started.wait()
    with pytest.raises(gamut.GamutError, match="replaced or changed"):
        s.close()
    replacing.join()
    assert values(p) == [0.0, 1.0, 2.0, 3.0, 4.0]
    assert len(beside(p, ".appended-")) == 1
