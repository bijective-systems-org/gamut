"""Files that another process or thread touches while Gamut writes them,
and files whose form an append meets for the first time."""

import os
import stat
import subprocess
import sys
import threading

import numpy as np
import pytest

import gamut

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


@posix
def test_a_file_still_being_written_is_said_to_be(tmp_path):
    p = str(tmp_path / "s.gamut")
    s = gamut.create(p, writer="t", parameters=A)
    s.add_run({"a": 1.0})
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
