"""Files that another process or thread touches while Gamut writes them,
and files whose form an append meets for the first time."""

import os
import random
import stat
import subprocess
import sys
import tempfile
import threading
import time

import numpy as np
import pytest

import gamut
from gamut import _lib

posix = pytest.mark.skipif(os.name == "nt", reason="fork, flock and file owners are POSIX's")
forks = pytest.mark.skipif(not hasattr(os, "fork"), reason="needs os.fork")
A = {"a": {"units": "1"}}


def table(path, n=1):
    with gamut.create(str(path), writer="t", parameters=A, scalars={"y": {"units": "1"}}) as s:
        for i in range(n):
            s.add_run({"a": float(i), "y": 10.0 * i})
    return str(path)


def in_child(work):
    """Runs `work` in a forked child that then ends as sys.exit does, its open files let go."""
    pid = os.fork()
    if pid == 0:
        code = 1
        try:
            work()
            code = 0
        finally:
            sys.stdout.flush()
            os._exit(code)
    assert os.waitstatus_to_exitcode(os.waitpid(pid, 0)[1]) == 0


@posix
def test_a_closed_file_opens_while_a_program_started_meanwhile_runs(tmp_path):
    p = str(tmp_path / "s.gamut")
    s = gamut.create(p, writer="t", parameters=A)
    s.add_run({"a": 1.0})
    other = subprocess.Popen([sys.executable, "-c", "import sys; sys.stdin.read()"],
                             stdin=subprocess.PIPE, close_fds=False)
    try:
        s.close()
        with gamut.open(p) as r:
            assert r.get_scalar("a").tolist() == [1.0]
    finally:
        other.communicate()


@forks
def test_a_closed_file_opens_while_a_forked_child_runs(tmp_path):
    p = str(tmp_path / "s.gamut")
    s = gamut.create(p, writer="t", parameters=A)
    s.add_run({"a": 1.0})
    ready, go = os.pipe()
    pid = os.fork()
    if pid == 0:
        os.close(go)
        os.read(ready, 1)          # until the parent closes its end
        os._exit(0)
    try:
        s.close()
        with gamut.open(p) as r:
            assert r.get_scalar("a").tolist() == [1.0]
        with gamut.open(p, "a") as more:
            more.add_run({"a": 2.0})
    finally:
        os.close(go)
        os.waitpid(pid, 0)


@pytest.mark.parametrize("mode", ["create", "append"])
def test_a_file_still_being_written_is_said_to_be(tmp_path, mode):
    p = str(tmp_path / "s.gamut")
    if mode == "create":
        s = gamut.create(p, writer="t", parameters=A)
        s.add_run({"a": 1.0})
    else:                                # the copy, whose name says little to who finds it
        s = gamut.open(table(p), "a")
        s.add_run({"a": 1.0, "y": 1.0})
        p = str(next(f for f in tmp_path.iterdir() if ".appending-" in f.name))
    script = "import gamut, sys\ntry: gamut.open(sys.argv[1])\nexcept gamut.GamutError as e: print(e)"
    says = subprocess.run([sys.executable, "-c", script, p], capture_output=True, text=True).stdout
    assert "is still being written" in says, says
    s.close()


@forks
@pytest.mark.parametrize("mode", ["create", "append"])
def test_a_forked_child_leaves_its_parents_file_alone(tmp_path, mode):
    p = str(tmp_path / "s.gamut")
    if mode == "append":
        table(p, 3)
        s = gamut.open(p, "a")
    else:
        s = gamut.create(p, writer="t", parameters=A, scalars={"y": {"units": "1"}})
    before = 3 if mode == "append" else 0
    s.add_run({"a": 5.0, "y": 50.0})

    def child():
        with pytest.raises(gamut.GamutError, match="forked"):
            s.add_run({"a": 6.0, "y": 60.0})
        with pytest.raises(gamut.GamutError, match="forked"):
            s.close()
        s._abandon(remove=True)

    in_child(child)
    if mode == "append":           # until the parent closes, the file is as it was
        with gamut.open(p) as r:
            assert r.row_count == 3
    s.add_run({"a": 7.0, "y": 70.0})
    s.close()
    with gamut.open(p) as r:
        assert r.get_scalar("y")[before:].tolist() == [50.0, 70.0]
    assert gamut.validate(p).ok
    assert os.listdir(tmp_path) == ["s.gamut"]


@forks
def test_a_forked_child_that_exits_leaves_its_parents_file_alone(tmp_path):
    p = table(tmp_path / "s.gamut", 2)
    script = ("import gamut, os, sys\n"
              "with gamut.open(sys.argv[1], 'a') as s:\n"
              "    s.add_run({'a': 5.0, 'y': 50.0})\n"
              "    pid = os.fork()\n"
              "    if pid == 0: sys.exit(0)\n"
              "    os.waitpid(pid, 0)\n"
              "    s.add_run({'a': 6.0, 'y': 60.0})\n")
    subprocess.run([sys.executable, "-W", "ignore", "-c", script, p], check=True, capture_output=True)
    with gamut.open(p) as r:
        assert r.get_scalar("y").tolist() == [0.0, 10.0, 50.0, 60.0]
    assert gamut.validate(p).ok


def test_threads_adding_runs_to_one_study_keep_each_run_whole(tmp_path):
    p = str(tmp_path / "s.gamut")
    n, names = 600, "bcdef"
    old = sys.getswitchinterval()
    sys.setswitchinterval(1e-6)
    failed = []
    try:
        with gamut.create(p, writer="t", parameters=A,
                          scalars={x: {"units": "1"} for x in names}) as s:
            def work(k):
                for i in range(k, n, 6):
                    try:
                        s.add_run({"a": float(i), **{x: float(i) for x in names}})
                    except Exception as e:          # noqa: BLE001
                        failed.append(e)
            threads = [threading.Thread(target=work, args=(k,)) for k in range(6)]
            for t in threads:
                t.start()
            for t in threads:
                t.join()
    finally:
        sys.setswitchinterval(old)
    assert not failed
    with gamut.open(p) as r:
        a = r.get_scalar("a")
        assert sorted(a) == list(range(n))
        for x in names:
            np.testing.assert_array_equal(r.get_scalar(x), a)


@posix
@pytest.mark.skipif(hasattr(os, "geteuid") and os.geteuid() == 0, reason="root may write any file")
def test_an_append_says_which_permission_is_missing(tmp_path):
    p = table(tmp_path / "s.gamut")
    os.chmod(p, 0o444)
    with pytest.raises(gamut.GamutError, match="Permission denied"):
        gamut.open(p, "a")
    os.chmod(p, 0o644)
    os.chmod(tmp_path, 0o555)
    try:
        with pytest.raises(gamut.GamutError, match="Permission denied"):
            gamut.open(p, "a")
    finally:
        os.chmod(tmp_path, 0o755)


@posix
@pytest.mark.skipif(not hasattr(os, "geteuid") or os.geteuid() != 0, reason="needs root to give a file away")
def test_an_append_keeps_the_files_owner_group_and_mode(tmp_path):
    p = table(tmp_path / "s.gamut")
    os.chown(p, 1234, 2345)
    os.chmod(p, 0o664)
    with gamut.open(p, "a") as s:
        s.add_run({"a": 2.0, "y": 2.0})
    now = os.stat(p)
    assert (now.st_uid, now.st_gid, stat.S_IMODE(now.st_mode)) == (1234, 2345, 0o664)


def test_a_note_longer_than_a_file_can_copy_is_refused(tmp_path):
    p = table(tmp_path / "s.gamut")
    most = 65496
    with gamut.open(p, "a") as s:
        s.notes["log"] = "x" * most
        with pytest.raises(gamut.GamutError, match=f"holds at most {most}"):
            s.notes["log"] = "y" * (most + 1)
    with gamut.open(p) as r:
        assert r.notes["log"] == "x" * most
    q = str(tmp_path / "q.gamut")
    gamut.write_copy(p, q)
    with gamut.open(q) as r:
        assert r.notes["log"] == "x" * most
    assert gamut.validate(q).ok


TRIANGLE = ([5], [0, 3], [0, 1, 2])


@pytest.mark.parametrize("per", ["run", "group:shape"])
@pytest.mark.parametrize("cells", [True, False])
def test_a_changing_mesh_made_before_its_first_run_takes_cells(tmp_path, per, cells):
    p = str(tmp_path / "s.gamut")
    labels = {"shape": {"role": "group"}} if per != "run" else {}
    kw = dict(writer="t", parameters=A, labels=labels, mesh="changing", per=per,
              coordinates={"units": "m", "axes": 2}, fields={"u": {"units": "K"}})
    gamut.create(p, **kw).close()
    assert gamut.validate(p).ok
    points = [np.array([[0, 0], [1, 0], [0, 1.0]]), np.array([[0, 0], [2, 0], [0, 2], [2, 2.0]])]
    given = {"cells": TRIANGLE} if cells else {}
    for i in (0, 1):
        with gamut.open(p, "a") as s:
            s.add_run({"a": float(i), **({"shape": f"s{i}"} if labels else {})},
                      fields={"u": np.arange(len(points[i])) + 10.0 * i}, points=points[i], **given)
    with gamut.open(p, "a") as s:                     # settled now by the first run
        with pytest.raises(gamut.GamutError, match="cells"):
            s.add_run({"a": 9.0, **({"shape": "s9"} if labels else {})}, fields={"u": np.zeros(3)},
                      points=points[0], **({} if cells else {"cells": TRIANGLE}))
    assert gamut.validate(p).ok, gamut.validate(p)
    with gamut.open(p) as r:
        for i in (0, 1):
            np.testing.assert_array_equal(r.get_points(row=i), points[i])
            assert r.get_field("u", rows=i).tolist() == (np.arange(len(points[i])) + 10.0 * i).tolist()
            if cells:
                assert r.get_cells(row=i)[2].tolist() == [0, 1, 2]
    empty = str(tmp_path / "e.gamut")                 # and by the first file appended
    gamut.create(empty, **kw).close()
    assert gamut.append(empty, p) == 2
    assert gamut.validate(empty).ok


def test_values_never_written_are_a_finding(tmp_path):
    h5py = pytest.importorskip("h5py")
    p = table(tmp_path / "s.gamut", 3)
    with h5py.File(p, "r+") as f:
        rows = f["y"].chunks[0] + 5
        for name, d in list(f.items()):
            if isinstance(d, h5py.Dataset) and d.maxshape == (None,):
                d.resize((rows,))
                if name != "y":
                    d[:] = np.arange(rows)
    report = gamut.validate(p)
    assert not report.ok and any(f.rule == "E20" and "never written" in f.message
                                 for f in report.errors), report


@forks
def test_a_worker_forked_during_the_writing_reads_and_appends_the_finished_file(tmp_path):
    """HDF5 in the worker still had the file open as it was at the fork, and
    served that: no runs, and an append that replaced the file by its own."""
    p = str(tmp_path / "s.gamut")
    s = gamut.create(p, writer="t", parameters=A)
    s.add_run({"a": 0.0})
    s.set_private("deck", b"solver restart data")
    ready, go = os.pipe()
    pid = os.fork()
    if pid == 0:
        code = 1
        try:
            os.close(go)
            os.read(ready, 1)                    # until the parent has closed the file
            with gamut.open(p) as r:
                good = r.row_count == 3 and r.get_private("deck") == b"solver restart data"
            with gamut.open(p, mode="a") as more:
                more.add_run({"a": 9.0})
            code = 0 if good else 2
        finally:
            os._exit(code)
    os.close(ready)
    s.add_runs({"a": [1.0, 2.0]})
    s.close()
    os.write(go, b"x")
    os.close(go)
    assert os.waitstatus_to_exitcode(os.waitpid(pid, 0)[1]) == 0
    with gamut.open(p) as r:
        assert r.get_parameter("a").tolist() == [0.0, 1.0, 2.0, 9.0]


def test_a_study_this_process_still_writes_is_not_read_or_appended_to(tmp_path):
    """It read as a file without runs, and an append replaced it, so that
    close reported success over lost runs."""
    p, q = str(tmp_path / "s.gamut"), table(tmp_path / "q.gamut")
    s = gamut.create(p, writer="t", parameters=A, scalars={"y": {"units": "1"}})
    s.add_runs({"a": np.arange(5.0), "y": np.arange(5.0)})
    for use in (lambda: gamut.open(p), lambda: gamut.open(p, mode="a"), lambda: gamut.append(p, q),
                lambda: gamut.append(q, p)):
        with pytest.raises(gamut.GamutError, match="still being written; close it first"):
            use()
    s.close()
    with gamut.open(p) as r:
        assert r.row_count == 5
    assert gamut.append(p, q) == 1
    # An open append works on a copy, and the file is read meanwhile.
    more = gamut.open(p, mode="a")
    more.add_run({"a": 7.0, "y": 7.0})
    with gamut.open(p) as r:
        assert r.row_count == 6
    more.close()


def test_closing_waits_for_the_run_another_thread_adds(tmp_path):
    """The core freed the file under the batch, which ended the process."""
    script = """
import sys, threading, gamut
sys.setswitchinterval(1e-6)
for rep in range(30):
    p = f"{sys.argv[1]}/{rep}.gamut"
    s = gamut.create(p, writer="t", parameters={"a": "1"}, scalars={"b": "1"})
    done = [0] * 3
    def work(k):
        try:
            for i in range(100):
                s.add_run({"a": float(i), "b": float(i)})
                done[k] += 1
        except gamut.GamutError as e:
            assert "is closed" in str(e)
    threads = [threading.Thread(target=work, args=(k,)) for k in range(3)]
    for t in threads:
        t.start()
    s.close()
    for t in threads:
        t.join()
    with gamut.open(p) as r:
        assert r.row_count == sum(done) and (r.get_parameter("a") == r.get_scalar("b")).all()
"""
    subprocess.run([sys.executable, "-c", script, str(tmp_path)], check=True, timeout=120)


def test_closing_waits_for_the_reads_of_other_threads(tmp_path):
    """The core freed the file under a read, which ended the process; a read that comes later is refused."""
    script = """
import sys, threading, gamut
sys.setswitchinterval(1e-6)
p = f"{sys.argv[1]}/s.gamut"
with gamut.create(p, writer="t", parameters={"a": "1"}, labels={"s": "group"}, scalars={"y": "1"}) as s:
    s.add_runs({"a": [float(i) for i in range(200)], "s": ["x"] * 200, "y": [1.0] * 200})
    s.notes["n"] = 1
    s.set_private("k", b"v")
for rep in range(30):
    s = gamut.open(p)
    reads = [lambda: s.get_scalar("y"), lambda: s.get_label("s"), lambda: s.select("a > 1"), lambda: s.names("labels"),
             lambda: s.notes, lambda: s.addons, lambda: s.kind, lambda: s.private_names(), lambda: s.get_private("k"),
             lambda: s.related("y"), lambda: s.categories("s"), lambda: s.table()]
    said = []
    def work(k):
        try:
            while True:
                reads[k % len(reads)]()
                k += 1
        except gamut.GamutError as e:
            said.append(str(e))
    threads = [threading.Thread(target=work, args=(k,)) for k in range(4)]
    for t in threads:
        t.start()
    s.close()
    for t in threads:
        t.join()
    assert said == [f"{p} is closed"] * 4, said
"""
    subprocess.run([sys.executable, "-c", script, str(tmp_path)], check=True, timeout=120)


def test_a_long_read_holds_only_its_own_study(tmp_path, monkeypatch):
    slow, other = table(tmp_path / "slow.gamut", 3), table(tmp_path / "other.gamut", 3)
    reading, go_on, got = threading.Event(), threading.Event(), []
    read = _lib.read

    def held(handle, *args):
        if handle is s._h:
            reading.set()
            assert go_on.wait(60)
        return read(handle, *args)

    monkeypatch.setattr(_lib, "read", held)
    with gamut.open(slow) as s, gamut.open(other) as r, gamut.open(table(tmp_path / "w.gamut"), "a") as w:
        long = threading.Thread(target=lambda: got.append(s.get_scalar("y").tolist()))
        long.start()
        assert reading.wait(60)

        def work():
            got.append(r.get_scalar("a").tolist())
            w.add_run({"a": 5.0, "y": 50.0})
        beside = threading.Thread(target=work)
        beside.start()
        beside.join(60)
        done = not beside.is_alive()
        go_on.set()
        long.join()
        beside.join()
    assert done and got == [[0.0, 1.0, 2.0], [0.0, 10.0, 20.0]]


def test_a_constant_and_a_models_array_never_written_are_found(tmp_path):
    h5py = pytest.importorskip("h5py")
    p = str(tmp_path / "s.gamut")
    gamut.create(p, writer="t", parameters=A, constants={"k": (3.5, "1")}).close()
    with h5py.File(p, "r+") as f:
        kept = dict(f["k"].attrs)
        del f["k"]
        f.create_dataset("k", (), "<f8")
        for name, value in kept.items():
            f["k"].attrs.create(name, value, dtype=h5py.string_dtype("utf-8", len(value)))
    assert [(x.rule, x.path) for x in gamut.validate(p).errors] == [("E20", "k")]


def test_notes_another_tool_wrote_are_read_as_they_are_or_reported(tmp_path):
    """True read as 0, a small integer as True, and the largest integers cut."""
    h5py = pytest.importorskip("h5py")
    p, q = table(tmp_path / "s.gamut"), str(tmp_path / "q.gamut")
    with h5py.File(p, "r+") as f:
        notes = f.require_group("notes").attrs
        notes["converged"], notes["level"], notes["count"] = True, np.int8(-3), np.uint16(7)
        notes["seed"], notes["pair"] = np.uint64(2**64 - 1), np.array([1.0, 2.0])
        notes.create("place", np.bytes_("caf\xe9".encode("latin-1")))
    want = {"converged": True, "level": -3, "count": 7}
    with gamut.open(p) as r:
        assert r.notes == want and type(r.notes["level"]) is int
    report = gamut.validate(p)
    assert report.ok and [(x.rule, x.path) for x in report.warnings] == \
        [("W5", f"notes/{n}") for n in ("pair", "place", "seed")]
    gamut.extract(p, q, [0])
    with gamut.open(q) as r:
        assert r.notes == want
    assert not gamut.validate(q).findings


def test_a_group_that_cannot_be_listed_is_not_an_empty_one(tmp_path):
    """Its fields were gone without a word, from a file that validated."""
    h5py = pytest.importorskip("h5py")
    p = str(tmp_path / "s.gamut")
    with gamut.create(p, writer="t", parameters=A, fields={"p": "Pa"}, mesh="shared", per="fixed",
                      coordinates={"units": "m", "axes": 2}) as s:
        s.set_mesh(np.random.default_rng(1).random((50, 2)))
        s.add_run({"a": 1.0}, fields={"p": np.arange(50.0)})
    raw = bytearray((tmp_path / "s.gamut").read_bytes())
    with h5py.File(p) as f:
        at = h5py.h5o.get_info(f["mesh/node_fields"].id).addr
    message = raw.find(b"\x11\x00\x10\x00", at, at + 600)       # the group's symbol table
    if message < 0:
        pytest.skip("the group keeps its links another way")
    index = int.from_bytes(raw[message + 8:message + 16], "little")
    assert raw[index:index + 4] == b"TREE"
    raw[index:index + 4] = bytes(4)
    (tmp_path / "s.gamut").write_bytes(raw)
    assert "E23" in {x.rule for x in gamut.validate(p).errors}
    with pytest.raises(gamut.GamutError, match="E23.*cannot list"):
        gamut.write_copy(p, str(tmp_path / "copy.gamut"))


@posix
@pytest.mark.skipif(hasattr(os, "geteuid") and os.geteuid() == 0, reason="root may read any file")
def test_a_file_one_may_not_read_says_so(tmp_path):
    """It was "not an HDF5 file", and `validate` said the same."""
    p, q = table(tmp_path / "s.gamut"), table(tmp_path / "q.gamut")
    os.chmod(p, 0o200)
    for use in (gamut.open, lambda path: gamut.append(q, path), lambda path: gamut.append(path, q)):
        with pytest.raises(gamut.GamutError, match='^E1: cannot open "[^"]*": Permission denied$'):
            use(p)
    assert gamut.validate(p).errors[0].message.endswith("Permission denied")


@posix
def test_one_file_more_than_a_process_may_open_says_so(tmp_path):
    import resource
    p, held = table(tmp_path / "s.gamut"), []
    limits = resource.getrlimit(resource.RLIMIT_NOFILE)
    try:
        resource.setrlimit(resource.RLIMIT_NOFILE, (64, limits[1]))
        with pytest.raises(OSError):
            while True:
                held.append(open(p))
        with pytest.raises(gamut.GamutError, match="Too many open files"):
            gamut.open(p)
        assert "Too many open files" in gamut.validate(p).errors[0].message
    finally:
        for f in held:
            f.close()
        resource.setrlimit(resource.RLIMIT_NOFILE, limits)


KILLED = """
import gamut, numpy as np, sys
mesh = dict(mesh="shared", per="fixed", fields={"p": "Pa"}, coordinates={"units": "m", "axes": 2}) if sys.argv[2] == "mesh" else {}
s = gamut.create(sys.argv[1], writer="t", parameters={"a": "1"}, **mesh)
if mesh:
    s.set_mesh(np.random.rand(500, 2))
for i in range(int(sys.argv[3])):
    s.add_run({"a": i}, **({"fields": {"p": np.random.rand(500)}} if mesh else {}))
print("ready", flush=True)
sys.stdin.read()
"""


def stopped(path, kind="table", runs=1):
    """A file whose program ends before it closes it, as at a job's time limit."""
    with subprocess.Popen([sys.executable, "-c", KILLED, path, kind, str(runs)],
                          stdin=subprocess.PIPE, stdout=subprocess.PIPE) as child:
        assert child.stdout.readline().strip() == b"ready"
        child.kill()
    return path


@pytest.mark.parametrize("kind", ["table", "mesh"])
@pytest.mark.parametrize("runs", [1, 300, 5000])
def test_a_file_whose_program_was_stopped_has_its_runs(tmp_path, capfd, kind, runs):
    """A job that ran out of time leaves the runs it had. Whoever opens the file is told, until it is finished by adding more."""
    p = stopped(str(tmp_path / "s.gamut"), kind, runs)
    with gamut.open(p) as s:
        assert s.n_rows == runs and s.values("a").tolist() == list(range(s.n_rows))
        assert "unfinished" in str(s) and "is not finished: the program" in capfd.readouterr().err
        n = s.n_rows
        more = {"p": np.ones(500)} if kind == "mesh" else {}
        if more:
            assert s.values("p").shape == (n, 500)
    report = gamut.validate(p)
    assert report.ok and [x.rule for x in report.findings] == ["W12"]
    with gamut.open(p, "a") as s:
        s.add_run({"a": -1.0, **more})
    capfd.readouterr()
    with gamut.open(p) as s:
        assert s.n_rows == n + 1 and "unfinished" not in str(s) and capfd.readouterr().err == ""
    assert gamut.validate(p).findings == ()


@pytest.mark.parametrize("kind", ["table", "mesh"])
def test_a_file_whose_program_was_stopped_before_its_first_run_says_so(tmp_path, kind):
    """It was "not an HDF5 file" or named a rule of the other format; whoever finds it needs to
    know that it can go."""
    p, q = stopped(str(tmp_path / "s.gamut"), kind, 0), table(tmp_path / "q.gamut")
    says = "is not finished: .*delete the file and run the job again"
    for use in (gamut.open, lambda path: gamut.open(path, "a"), lambda path: gamut.append(q, path),
                lambda path: gamut.append(path, q)):
        with pytest.raises(gamut.GamutError, match=says):
            use(p)
    findings = gamut.validate(p).findings
    assert [x.rule for x in findings] == ["E1"] and "is not finished" in findings[0].message
    for read in (gamut.exchange.open_study, gamut.exchange.open_contract, gamut.exchange.identify):
        with pytest.raises(gamut.exchange.ExchangeError, match=says) as e:
            read(p)
        assert e.value.rule == "X1"


def test_a_reader_of_an_unfinished_file_is_not_taken_for_its_writer(tmp_path):
    p = stopped(str(tmp_path / "s.gamut"), runs=0)
    with open(p, "rb") as f:             # the lock that a program reading the file takes
        if os.name == "nt":
            import ctypes
            import msvcrt
            from ctypes import wintypes
            lock = ctypes.WinDLL("kernel32", use_last_error=True).LockFileEx
            lock.argtypes = [wintypes.HANDLE] + [wintypes.DWORD] * 4 + [ctypes.c_void_p]
            assert lock(msvcrt.get_osfhandle(f.fileno()), 1, 0, 0xffffffff, 0xffffffff, ctypes.create_string_buffer(32))
        else:
            import fcntl
            fcntl.flock(f, fcntl.LOCK_SH)
        with pytest.raises(gamut.GamutError, match="is not finished"):
            gamut.open(p)


def test_a_cut_or_damaged_file_is_not_called_unfinished(tmp_path):
    h5py = pytest.importorskip("h5py")
    p = table(tmp_path / "s.gamut", 100)
    raw = (tmp_path / "s.gamut").read_bytes()
    with h5py.File(p) as f:
        root = h5py.h5o.get_info(f["/"].id).addr
    for damaged in (raw[:len(raw) // 2], raw[:200], raw[:root] + bytes(16) + raw[root + 16:], b"", b"x" * 5000):
        (tmp_path / "s.gamut").write_bytes(damaged)
        with pytest.raises(gamut.GamutError) as e:
            gamut.open(p)
        assert "finished" not in str(e.value) and "as an HDF5 file" in str(e.value)


def test_a_file_still_being_written_without_file_locks_is_not_called_damaged(tmp_path):
    """HDF5_USE_FILE_LOCKING=FALSE, as clusters set it: nothing tells a writer from a stopped one."""
    p = str(tmp_path / "s.gamut")
    script = """
import gamut, subprocess, sys
s = gamut.create(sys.argv[1], writer="t", parameters={"a": "1"})
s.add_run({"a": 1.0})
read = "import gamut, sys; print(gamut.open(sys.argv[1]).row_count, 'run')"
done = subprocess.run([sys.executable, "-c", read, sys.argv[1]], capture_output=True, text=True)
print(done.stdout, done.stderr)
s.close()
print(gamut.open(sys.argv[1]).row_count)
"""
    says = subprocess.run([sys.executable, "-c", script, p], capture_output=True, text=True,
                          env={**os.environ, "HDF5_USE_FILE_LOCKING": "FALSE"}).stdout
    assert "1 run" in says and "still running" in says and says.strip().endswith("1"), says


@pytest.mark.skipif(os.name == "nt" or os.geteuid() != 0, reason="needs to become another user")
def test_an_append_gives_the_groups_permissions_to_no_other_group():
    """The user may write the file but is not in its group: the copy that
    replaces it is of the user's own group, which could not read the file."""
    with tempfile.TemporaryDirectory() as folder:   # pytest's own is closed to other users
        os.chmod(folder, 0o777)
        p, q = table(os.path.join(folder, "s.gamut")), table(os.path.join(folder, "q.gamut"))
        os.chown(p, 12345, 23456)
        os.chmod(q, 0o644)
        os.chmod(p, 0o640)

        def work():
            os.setgroups([])
            os.setgid(34567)
            os.setuid(12345)
            gamut.append(p, q)

        in_child(work)
        now = os.stat(p)
        assert (now.st_uid, now.st_gid, stat.S_IMODE(now.st_mode)) == (12345, 34567, 0o600)
        with gamut.open(p) as f:
            assert f.row_count == 2


def test_a_study_open_to_read_is_not_held_by_a_program_started_meanwhile(tmp_path):
    """On Windows the program would keep the append from replacing the file."""
    p, q = table(tmp_path / "s.gamut"), table(tmp_path / "q.gamut")
    with gamut.open(p):
        started = subprocess.Popen([sys.executable, "-c", "input()"], stdin=subprocess.PIPE, close_fds=False)
    try:
        assert gamut.append(p, q) == 1
    finally:
        started.communicate(b"\n")


def test_a_note_of_a_form_gamut_does_not_replace_says_what_to_do(tmp_path):
    h5py = pytest.importorskip("h5py")
    p = table(tmp_path / "s.gamut")
    with h5py.File(p, "r+") as f:
        f.require_group("notes").attrs["solver"] = "v1"   # variable-length text
    with gamut.open(p, "a") as s:
        with pytest.raises(gamut.GamutError, match="another tool wrote it.*delete it with that tool"):
            s.notes["solver"] = "v2"
        s.notes["mesh"] = "new"
    with gamut.open(p) as s:
        assert s.notes == {"solver": "v1", "mesh": "new"}


def check_interrupted_run(path):
    with pytest.raises(gamut.GamutError, match="in the instant in which it stored a run") as error:
        gamut.open(path)
    assert error.value.rule == "E1"


def test_the_mark_of_an_interrupted_run_prevents_reading_even_a_whole_file(tmp_path):
    import h5py

    p = table(tmp_path / "marked.gamut")
    with h5py.File(p, "r+") as f:
        f.attrs.modify("format", b"gamut/~")
    check_interrupted_run(p)


SWEEP = """
import sys, time, gamut, numpy as np
path, mode, n, stop, compression = sys.argv[1:]
varies, _, group = mode.partition(" ")
n, stop, compression = int(n), int(stop), compression == "True"
s = gamut.create(path, format="gamut/1", inputs={"a": {"units": "1", "role": "design"}}, results={"q": {"units": "1", "at": "node"}},
                 labels={"case": "group"}, meshes={"mesh": {"units": "m", "varies": varies or None, "group": group or None}}, compression=compression)
points = np.arange(3.0 * n).reshape(-1, 3)
for k in range(stop or 100000):
    s.add_run({"a": float(k), "case": f"c{k // 3}", "q": points[:, 0] + k}, mesh=gamut.Mesh(points + (k // 3 if group else k if varies else 0)))
    print(k, flush=True)
    if not stop:
        time.sleep(0.005)
sys.stdin.read()
"""


@pytest.mark.parametrize("varies", ["", "points", "mesh", "points case", "mesh case"])
@pytest.mark.parametrize("compression", [True, False])
@pytest.mark.parametrize("between", [True, False], ids=["between_runs", "at_any_time"])
def test_a_sweep_stopped_before_close(tmp_path, varies, compression, between, capfd):
    """Between runs every acknowledged row must be readable. At an arbitrary
    instant only the on-disk mark in section 11.6 permits a refusal."""
    import h5py

    chance = random.Random(varies + str(compression))
    for i, count in enumerate((1, 2, 3, 4, 7)):
        p = str(tmp_path / f"{i}.gamut")
        n = chance.choice([4, 300, 20000])
        delay = chance.random() * 0.5
        stop = count if between else 0
        # The pipe stays open until the writer is killed, so it cannot close the study normally.
        with subprocess.Popen([sys.executable, "-c", SWEEP, p, varies, str(n), str(stop), str(compression)],
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as child:
            try:
                for k in range(stop or 1):
                    assert child.stdout.readline().strip() == str(k)
                if not between:
                    time.sleep(delay)
                assert child.poll() is None
            finally:
                child.kill()
            rest = child.stdout.read().split()
        if between:
            assert not rest
        else:
            assert rest == [str(k) for k in range(1, len(rest) + 1)]
        with h5py.File(p) as f:
            marker = f.attrs["format"]
        if not between and marker == b"gamut/~":
            check_interrupted_run(p)
            continue
        assert marker == b"gamut/1"
        with gamut.open(p) as r:
            if between:
                assert r.n_rows == count
            else:
                added = 1 + len(rest)
                assert added <= r.n_rows <= added + 1
            assert r.values("a").tolist() == list(range(r.n_rows))
            assert r.values("case").tolist() == [f"c{k // 3}" for k in range(r.n_rows)]
            points = np.arange(3.0 * n).reshape(-1, 3)
            for k in range(r.n_rows):
                m = r.mesh(row=k)
                offset = k // 3 if " " in varies else k if varies else 0
                np.testing.assert_array_equal(m.points, points + offset)
                np.testing.assert_array_equal(m.point_data["q"], points[:, 0] + k)
        assert {f.rule for f in gamut.validate(p).findings} == {"W12"}
        with gamut.open(p, "a") as s:
            s.add_run({"a": -1.0, "case": "last", "q": np.ones(n)}, mesh=gamut.Mesh(np.arange(3.0 * n).reshape(-1, 3)))
        assert not gamut.validate(p).findings
