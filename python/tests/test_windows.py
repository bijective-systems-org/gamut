"""What Windows does otherwise than Linux and macOS: another program holds a
file for a moment, a file's permissions are a list, a colon is no part of a
name, and one file has several spellings."""

from __future__ import annotations

import ctypes
import os
import subprocess
import threading
import time

import numpy as np
import pytest

import gamut
from gamut import exchange

pytestmark = pytest.mark.skipif(os.name != "nt", reason="Windows alone does this")


def table(path, n=1):
    with gamut.create(str(path), writer="t", parameters={"a": "1"}, scalars={"y": "1"}) as s:
        for i in range(n):
            s.add_run({"a": float(i), "y": 10.0 * i})
    return str(path)


def publish(path):
    study = exchange.new_study()
    study.set_text("file_id", "study-1")
    study.set_revision(1)
    study.set_rows(np.array([1, 2], dtype=np.int64))
    study.create(str(path))


class Scanner:
    """Opens each new file whose name holds `mark` for a moment, as a virus
    scanner or a search indexer does: Python's own open lets others read and
    write the file meanwhile, but not move or delete it."""

    def __init__(self, folder, mark, seconds=0.4):
        self.folder, self.mark, self.seconds = str(folder), mark, seconds
        self.held, self.stop = [], False
        self.thread = threading.Thread(target=self.watch)

    def watch(self):
        while not self.stop:
            for base, _, names in os.walk(self.folder):
                for name in names:
                    path = os.path.join(base, name)
                    if self.mark in name and path not in self.held:
                        try:
                            with open(path, "rb"):
                                self.held.append(path)
                                time.sleep(self.seconds)
                        except OSError:
                            pass
            time.sleep(0.0005)

    def __enter__(self):
        self.thread.start()
        return self

    def __exit__(self, *_):
        self.stop = True
        self.thread.join()


def hold(path, seconds):
    """Another program has the file open for `seconds` from now and lets
    others only read it meanwhile, as .NET's File.OpenRead does."""
    from ctypes import wintypes
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.CreateFileW.restype = wintypes.HANDLE
    k.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.LPVOID,
                              wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
    k.CloseHandle.argtypes = [wintypes.HANDLE]
    h = k.CreateFileW(str(path), 0x80000000, 1, None, 3, 0, None)     # GENERIC_READ, FILE_SHARE_READ
    if h == wintypes.HANDLE(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    threading.Timer(seconds, k.CloseHandle, [h]).start()


def test_an_append_waits_for_a_scanner(tmp_path):
    p = table(tmp_path / "s.gamut")
    with Scanner(tmp_path, ".appending-") as scan:
        with gamut.open(p, "a") as s:
            s.add_run({"a": 5.0, "y": 50.0})
    with gamut.open(p) as s:
        assert s.row_count == 2
    assert os.listdir(tmp_path) == ["s.gamut"]
    if not scan.held:
        pytest.skip("the scanner came too late")


def test_a_gamut2_publication_waits_for_a_scanner(tmp_path):
    with Scanner(tmp_path, ".staging-") as scan:
        publish(tmp_path / "s.nc")
    with exchange.open_study(str(tmp_path / "s.nc")) as back:
        assert back.row_count() == 2
    assert os.listdir(tmp_path) == ["s.nc"]
    if not scan.held:
        pytest.skip("the scanner came too late")


def test_closing_waits_for_a_program_that_reads_the_file(tmp_path):
    p = table(tmp_path / "s.gamut")
    with gamut.open(p, "a") as s:
        s.add_run({"a": 5.0, "y": 50.0})
        hold(p, 0.6)
    with gamut.open(p) as s:
        assert s.row_count == 2
    assert os.listdir(tmp_path) == ["s.gamut"]


def test_an_append_waits_for_a_program_that_opens_its_copy_once_written(tmp_path):
    # As a scanner does that acts when a file is closed: the copy's flush
    # meets it before the rename does.
    p = table(tmp_path / "s.gamut")
    s = gamut.open(p, "a")
    s.add_run({"a": 5.0, "y": 50.0})
    copy = next(f for f in tmp_path.iterdir() if ".appending-" in f.name)
    done, met = threading.Event(), []

    def watch():
        while not done.is_set() and not met:
            try:
                hold(copy, 0.6)              # refused while the copy is open to write
                met.append(copy)
            except OSError:
                pass

    watcher = threading.Thread(target=watch)
    watcher.start()
    try:
        s.close()
    finally:
        done.set()
        watcher.join()
    with gamut.open(p) as s:
        assert s.row_count == 2
    if not met:
        pytest.skip("the other program came too late")


def rights(path):
    """Who may do what; not whether an entry says that it comes from the folder, (I):
    one in a folder Python made with mode 0o700, as pytest's are, does not say so."""
    said = subprocess.run(["icacls", path], capture_output=True, text=True, errors="replace").stdout
    return sorted(line.replace(path, "").replace("(I)", "").strip() for line in said.splitlines() if ":(" in line)


@pytest.mark.parametrize("own", [True, False])
def test_an_append_keeps_the_files_permissions(tmp_path, own):
    p = table(tmp_path / "s.gamut")
    if own:                                  # not the folder's: this user alone, and everyone may read
        subprocess.run(["icacls", p, "/inheritance:r", "/grant:r", f"{os.environ['USERNAME']}:(F)",
                        "/grant", "*S-1-1-0:(R)"], check=True, capture_output=True)
    before = rights(p)
    if not before:
        pytest.skip("icacls says nothing here")
    with gamut.open(p, "a") as s:
        s.add_run({"a": 5.0, "y": 50.0})
    assert rights(p) == before


def test_a_name_with_a_colon_is_refused(tmp_path):
    # NTFS takes "run 12:30.gamut" as a hidden part of an empty file "run 12",
    # which a mail or a zip file loses.
    p = table(tmp_path / "s.gamut", 2)
    new = str(tmp_path / "run 12:30.gamut")
    for make in (lambda: table(new), lambda: gamut.extract(p, new, [0]), lambda: gamut.write_copy(p, new),
                 lambda: publish(new)):
        with pytest.raises((gamut.GamutError, exchange.ExchangeError), match="holds no colon"):
            make()
    assert os.listdir(tmp_path) == ["s.gamut"]


@pytest.mark.parametrize("spelling", [lambda p: p.replace("\\", "/"), str.upper, lambda p: "\\\\?\\" + p,
                                      lambda p: os.path.splitdrive(p)[1]])
def test_one_file_under_other_spellings(tmp_path, monkeypatch, spelling):
    p = table(tmp_path / "Study.gamut")
    monkeypatch.chdir(tmp_path)              # the drive of a path that names none
    q = spelling(p)
    with gamut.open(q, "a") as s:
        s.add_run({"a": 5.0, "y": 50.0})
        with pytest.raises(gamut.GamutError, match="another session"):
            gamut.open(p, "a")
    with pytest.raises(gamut.GamutError):
        gamut.append(p, q)                   # a file is not appended to itself
    with gamut.open(p) as s:
        assert s.row_count == 2
    assert os.listdir(tmp_path) == ["Study.gamut"]


def test_a_path_with_the_long_prefix_can_be_made(tmp_path):
    p = "\\\\?\\" + str(tmp_path / "s.gamut")
    table(p, 2)
    gamut.write_copy(p, p + ".copy.gamut")
    publish("\\\\?\\" + str(tmp_path / "s.nc"))
    assert sorted(os.listdir(tmp_path)) == ["s.gamut", "s.gamut.copy.gamut", "s.nc"]
