"""Adding runs to a gamut/2 study, and the runs of a program that stops before it closes one."""
import os
import shutil
import subprocess
import sys

import gamut
import numpy as np
import pytest
from gamut import exchange

ALPHA = {"units": "degree", "role": "condition"}
NEW = {"format": "gamut/2", "inputs": {"a": ALPHA}, "results": {"cl": "1", "p": {"units": "Pa", "at": "node"}}, "meshes": {"wing": "m"}}


def wing(points=5, seed=1):
    return gamut.Mesh(np.random.default_rng(seed).random((points, 3)))


def program(code, *args, **how):
    return subprocess.Popen([sys.executable, "-c", "import gamut, numpy as np, os, sys\n" + code, *map(str, args)],
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=dict(os.environ), **how)


def run(code, *args):
    p = program(code, *args)
    out, err = p.communicate(timeout=120)
    return p.returncode, out, err


def files(folder):
    return sorted(p.name for p in folder.iterdir())


def left_by_a_stopped_program(path, runs, how="create"):
    code = f"""
s = gamut.create(sys.argv[1], **{NEW!r}) if {how!r} == "create" else gamut.open(sys.argv[1], "a")
for k in {runs!r}:
    s.add_run({{"a": float(k), "cl": k / 10, "p": np.full(5, float(k))}}, mesh=gamut.Mesh(np.random.default_rng(1).random((5, 3))))
os._exit(9)
"""
    assert run(code, path)[0] == 9
    assert (path.parent / f"{path.name}.unfinished").exists()


def test_adding_runs(tmp_path, capfd):
    path = tmp_path / "s"
    with gamut.create(path, source="solver A", notes={"grid": "fine"}, **NEW) as s:
        for k in range(2):
            s.add_run({"a": k, "cl": 0.1 * k, "p": np.full(5, k)}, mesh=wing())
    first = gamut.open(path).describe()
    with gamut.open(path, "a") as s:
        assert isinstance(s, gamut.NewStudy) and s.row_ids.tolist() == [0, 1]
        assert "2 runs so far" in repr(s)
        assert s.add_run({"a": 2, "cl": "failed", "p": np.full(5, 2.0)}) == 2      # the mesh is not needed again
        assert s.row_ids.tolist() == [0, 1, 2]
        assert "3 runs so far" in repr(s)
        s.notes["added"] = "after the review"
        with gamut.open(path) as before:                                          # readers have the version before
            assert before.n_rows == 2
    assert files(tmp_path) == ["s"]
    with gamut.open(path) as s:
        info = s.describe()
        assert s.values("a").tolist() == [0, 1, 2] and s.reasons("cl").tolist() == ["", "", "failed"]
        assert (info.file_id, info.revision, info.parent_revision) == (first.file_id, 2, 1)
        assert info.ancestor_version_ids == [first.version_id] and info.version_id != first.version_id and info.source == "solver A"
        assert s.notes == {"grid": "fine", "added": "after the review"}
    assert gamut.validate(path).ok
    assert "neither" not in capfd.readouterr().err                                 # the study says of its runs what it says
    before = path.read_bytes()
    with gamut.open(path, "a"):
        pass
    assert path.read_bytes() == before and files(tmp_path) == ["s"]                # nothing was added
    with gamut.open(path, "a") as s:
        s.notes["added"] = "twice"
    assert gamut.open(path).describe().revision == 3 and gamut.open(path).notes["added"] == "twice"


def test_a_run_that_does_not_fit_the_study(tmp_path):
    path = tmp_path / "s"
    with gamut.create(path, **NEW) as s:
        s.add_run({"a": 0.0, "cl": 1.0, "p": np.zeros(5)}, mesh=wing())
    with gamut.open(path, "a") as s:
        for values, mesh, words in (({"a": 1.0, "cl": 1.0}, None, "p is missing"), ({"a": 1.0, "cl": 1.0, "p": np.zeros(4)}, None, "p needs an array of 5"),
                                    ({"a": 1.0, "cl": 1.0, "p": np.zeros(5)}, wing(seed=2), "the points of wing moved"),
                                    ({"a": 1.0, "cl": 1.0, "cd": 1.0, "p": np.zeros(5)}, None, "cd is not declared")):
            with pytest.raises(gamut.GamutError, match=words):
                s.add_run(values, mesh=mesh)
        with pytest.raises(gamut.GamutError, match="was declared before the first run|before the first run"):
            s._declare("result", "cd", {"units": "1"})
        with pytest.raises(gamut.GamutError, match="copy it first"):
            s.close(tmp_path / "other")
    assert gamut.open(path).n_rows == 1 and gamut.open(path).describe().revision == 1


def test_ids_of_rows_and_shapes(tmp_path):
    def study(name, rows, shapes=None, varies="points"):
        with gamut.create(tmp_path / name, format="gamut/2", inputs={"a": ALPHA}, meshes={"wing": {"units": "m", "varies": varies}}) as s:
            for k, row in enumerate(rows):
                s.add_run({"a": 1.0}, mesh=wing(seed=k), row_id=row, shape_id=shapes[k] if shapes else None)
        return tmp_path / name

    with gamut.open(study("own", [7, 3]), "a") as s:
        with pytest.raises(gamut.GamutError, match="have IDs of their own, so give row_id"):
            s.add_run({"a": 1.0}, mesh=wing())
        with pytest.raises(gamut.GamutError, match="row_id 3 is used already"):
            s.add_run({"a": 1.0}, mesh=wing(), row_id=3)
        assert s.add_run({"a": 1.0}, mesh=wing(), row_id=0) == 0
        assert s.row_ids.tolist() == [7, 3, 0]
    for given in (True, False):              # 0 and 1 can be the caller's numbers or the count
        with gamut.open(study(f"count{given}", [None, None]), "a") as s:
            if given:
                with pytest.raises(gamut.GamutError, match="row_id 1 is used already"):
                    s.add_run({"a": 1.0}, mesh=wing(), row_id=1)
            s.add_run({"a": 1.0}, mesh=wing(), row_id=9 if given else None)
            with pytest.raises(gamut.GamutError, match="for every run or for none"):
                s.add_run({"a": 1.0}, mesh=wing(), row_id=None if given else 5)
        assert gamut.open(tmp_path / f"count{given}").row_ids.tolist() == [0, 1, 9 if given else 2]
    for varies in ("points", "mesh"):
        path = study(varies, [None, None], [40, 41], varies)
        with gamut.open(path, "a") as s:
            with pytest.raises(gamut.GamutError, match="give shape_id for every run"):
                s.add_run({"a": 1.0}, mesh=wing(seed=0))
            with pytest.raises(gamut.GamutError, match="differs from the shape 40"):
                s.add_run({"a": 1.0}, mesh=wing(seed=5), shape_id=40)
            s.add_run({"a": 1.0}, mesh=wing(seed=0), shape_id=40)
            s.add_run({"a": 1.0}, mesh=wing(seed=7), shape_id=42)
        with gamut.open(path) as s:
            assert s.describe("wing").n_shapes == 3 and (s.mesh(row=2).points == wing(seed=0).points).all()


def test_a_study_that_was_written_by_column(tmp_path):
    """What add_run could not declare stays: positions that are results, pairs of points, a study of its own names."""
    path = tmp_path / "s"
    n, cells = 4, (np.array([5, 5], "u1"), np.array([0, 3, 6]), np.array([0, 1, 2, 1, 2, 3]))
    with exchange.new_study() as x:
        x.set_rows(np.arange(2))
        x.add_quantity("a", "degree", np.array([1.0, 2.0]), role="condition", lower=0.0, upper=9.0)
        x.add_support("panel", "m", np.arange(n) + 10, np.random.default_rng(0).random((n, 3)))
        x.add_quantity("east", "m s-1", np.ones((2, n)), role="result", mesh="panel")
        x.add_quantity("up", "m s-1", np.ones((2, n), "f4"), role="result", mesh="panel")
        x.set_component("east", "wind", "x"), x.set_component("up", "wind", "z")
        x.add_support("probe", "m", np.arange(n), np.random.default_rng(1).random((n, 3)))
        x.add_quantity("t", "K", np.ones((2, n)), role="result", mesh="probe")
        x.add_correspondence("same", "panel", "probe", np.arange(n) + 10, np.arange(n))
        x.create(path)
    with gamut.open(path, "a") as s:
        s.add_run({"a": 3.0, "wind": np.arange(8.0).reshape(4, 2), "t": np.zeros(n)})
    with gamut.open(path) as s:
        assert s.values("up").dtype == np.float32 and s.values("up", rows=2).tolist() == [1, 3, 5, 7] and s.names("correspondences") == ["same"]
        assert s.describe("a").bounds == (0.0, 9.0) and s.mesh("panel", row=2).point_ids.tolist() == [10, 11, 12, 13]
    assert gamut.validate(path).ok

    moved = tmp_path / "moved"
    with gamut.create(moved, format="gamut/2", n_rows=1) as s:
        s.add_mesh("panel", gamut.Mesh(np.zeros((n, 3)), cells), units="m", positions="at")
        s.add_quantity("at", "m", np.ones((1, n, 3)), mesh="panel", role="result", vector=["x", "y", "z"])
    with gamut.open(moved, "a") as s:
        with pytest.raises(gamut.GamutError, match="takes its points from at in every run"):
            s.add_run({"at": np.zeros((n, 3))}, mesh=gamut.Mesh(np.zeros((n, 3)), cells))
        s.add_run({"at": np.full((n, 3), 2.0)})
    assert (gamut.open(moved).mesh(row=1).points == 2).all() and gamut.validate(moved).ok


def test_files_that_take_no_runs(tmp_path):
    with pytest.raises(gamut.GamutError, match="E1: there is no file"):
        gamut.open(tmp_path / "none", "a")
    late = tmp_path / "late"
    with gamut.create(tmp_path / "s", format="gamut/2", results={"cl": "1"}) as s:
        s.add_run({"cl": 1.0})
    with gamut.create(late, format="gamut/2", results={"cd": "1"}, computed_from_version_id=gamut.open(tmp_path / "s").describe().version_id) as s:
        s.add_run({"cd": 1.0})
    with pytest.raises(gamut.GamutError, match="results for the rows of another study"):
        gamut.open(late, "a")
    with pytest.raises(gamut.GamutError, match="for reading"):
        gamut.open(tmp_path / "s", "a", memory=10**9)
    exchange.repack(tmp_path / "s", tmp_path / "old", for_reader="3.0")
    with gamut.open(tmp_path / "old", "a") as s:
        s.add_run({"cl": 2.0})
    with gamut.open(tmp_path / "old") as s:
        assert s.values("cl").tolist() == [1, 2] and s.describe().version_id


def test_a_file_for_3_0_is_said_to_be_one_no_longer(tmp_path, capfd):
    with gamut.create(tmp_path / "s", format="gamut/2", results={"cl": "1"}) as s:
        s.add_run({"cl": 1.0})
    exchange.repack(tmp_path / "s", tmp_path / "old", for_reader="3.0")
    with gamut.open(tmp_path / "old", "a") as s:
        s.add_run({"cl": 2.0})
    assert "which Gamut 3.0 does not open" in capfd.readouterr().err


def test_a_refused_first_run_does_not_reserve_a_name(tmp_path):
    path = tmp_path / "s"

    def writer():
        return gamut.create(path, format="gamut/2", results={"cl": "1"})

    first = writer()
    with pytest.raises(gamut.GamutError):
        first.add_run({"cl": "faild"})
    assert files(tmp_path) == []
    with writer() as second:
        second.add_run({"cl": 2.0})
        with pytest.raises(gamut.GamutError, match="unfinished"):
            first.add_run({"cl": 1.0})
        with pytest.raises(gamut.GamutError, match="unfinished"):
            first.close()
    with pytest.raises(gamut.GamutError, match="there already"):
        first.add_run({"cl": 1.0})
    assert files(tmp_path) == ["s"]
    with gamut.open(path) as saved:
        assert saved.values("cl").tolist() == [2.0]


def test_moving_a_study_respects_another_writers_runs(tmp_path):
    a, b = tmp_path / "a", tmp_path / "b"
    with gamut.create(a, results={"cl": "1"}) as first, gamut.create(b, results={"cl": "1"}) as second:
        first.add_run({"cl": 1.0})
        second.add_run({"cl": 2.0})
        with pytest.raises(gamut.GamutError, match="unfinished"):
            second.close(a)
        assert files(tmp_path) == ["a.unfinished", "b.unfinished"]
    assert files(tmp_path) == ["a", "b"]
    with gamut.open(a) as first, gamut.open(b) as second:
        assert first.values("cl").tolist() == [1.] and second.values("cl").tolist() == [2.]


def test_largest_revision_has_no_successor(tmp_path):
    a, b = tmp_path / "a", tmp_path / "b"
    with gamut.create(a, file_id="mine", revision=2**63 - 1, results={"cl": "1"}) as s:
        s.add_run({"cl": 1.0}, row_id=7)
    with gamut.create(b, results={"cl": "1"}) as s:
        s.add_run({"cl": 2.0}, row_id=8)
    before = a.read_bytes(), b.read_bytes()
    with gamut.open(a, "a") as s:
        with pytest.raises(gamut.GamutError, match="largest revision"):
            s.add_run({"cl": 2.0}, row_id=8)
    with pytest.raises(gamut.GamutError, match="largest revision"):
        gamut.append(a, b)
    assert files(tmp_path) == ["a", "b"]
    assert before == (a.read_bytes(), b.read_bytes())


def test_two_programs_at_once(tmp_path):
    path = tmp_path / "s"
    with gamut.create(path, **NEW) as s:
        s.add_run({"a": 0.0, "cl": 1.0, "p": np.zeros(5)}, mesh=wing())
        code, _, err = run(f"gamut.create(sys.argv[1], **{NEW!r}).add_run({{'a': 1.0, 'cl': 1.0, 'p': np.zeros(5)}}, mesh=gamut.Mesh(np.zeros((5, 3))))", path)
        assert code and "is being written by another program" in err
        code, _, err = run("gamut.open(sys.argv[1], 'a')", path)
        assert code and "another program is writing now" in err
        code, _, err = run("gamut.open(sys.argv[1])", path)
        assert code and "a program is writing it now" in err
    with gamut.open(path, "a") as s:
        code, _, err = run("gamut.open(sys.argv[1], 'a')", path)
        assert code and "another session" in err
        s.add_run({"a": 1.0, "cl": 1.0, "p": np.zeros(5)})
    assert gamut.open(path).n_rows == 2 and files(tmp_path) == ["s"]


@pytest.mark.skipif(os.name == "nt", reason="Windows keeps the open study from being replaced")
@pytest.mark.parametrize("explicit", [True, False])
def test_a_study_that_changes_while_runs_are_added(tmp_path, explicit, capfd):
    def study(name, cl):
        with gamut.create(tmp_path / name, format="gamut/2", results={"cl": "1"}) as s:
            s.add_run({"cl": cl})
        return tmp_path / name

    path = study("s", 1.0)
    s = gamut.open(path, "a")
    os.utime(path, (10**9 - 1, 10**9 - 1))             # before reading the base for the first run
    s.add_run({"cl": 2.0})
    os.utime(path, (10**9, 10**9))                      # the same version, whatever its time
    s.close()
    assert gamut.open(path).values("cl").tolist() == [1, 2]
    s = gamut.open(path, "a")
    s.add_run({"cl": 3.0})
    os.replace(study("other", 8.0), path)
    capfd.readouterr()
    if explicit:
        with pytest.raises(gamut.GamutError, match="another program replaced or changed .* the added runs is"):
            s.close()
    del s
    kept = [f for f in tmp_path.iterdir() if ".appended-" in f.name]
    assert len(kept) == 1
    assert (kept[0].name in capfd.readouterr().err) == (not explicit)
    assert gamut.open(path).values("cl").tolist() == [8] and gamut.open(kept[0]).values("cl").tolist() == [1, 2, 3]


@pytest.mark.skipif(os.name != "nt", reason="Windows keeps the open study from being replaced")
def test_a_reader_on_windows_delays_replacement_without_losing_ids(tmp_path):
    path = tmp_path / "s"
    with gamut.create(path, format="gamut/2", results={"cl": "1"}) as s:
        s.add_run({"cl": 1.0}, row_id=7)
    s = gamut.open(path, "a")
    try:
        os.utime(path, (10**9, 10**9))
    except PermissionError:
        pass  # Some Windows filesystems refuse even a timestamp change on an open file.
    s.add_run({"cl": 2.0}, row_id=3)
    other = tmp_path / "other"
    other.write_bytes(path.read_bytes())
    with pytest.raises(PermissionError):
        os.replace(other, path)
    with gamut.open(path) as reader:
        with pytest.raises(gamut.GamutError, match="replace"):
            s.close()
        with pytest.raises(gamut.GamutError, match="close again"):
            s.add_run({"cl": 3.0}, row_id=9)
        with pytest.raises(gamut.GamutError, match="close again"):
            s.notes["review"] = "changed"
        assert reader.row_ids.tolist() == [7]
        assert s.row_ids.tolist() == [7, 3]
    s.close()
    with gamut.open(path) as saved:
        assert saved.row_ids.tolist() == [7, 3]
        assert saved.values("cl").tolist() == [1., 2.]


# --- A program that stops ------------------------------------------------------------------------


def test_a_program_that_is_killed_leaves_its_runs(tmp_path, capfd):
    path = tmp_path / "s"
    left_by_a_stopped_program(path, [0, 1, 2])
    assert files(tmp_path) == ["s.unfinished"]
    with pytest.raises(gamut.GamutError, match="has the finished runs of a program that stopped"):
        gamut.open(path)
    with pytest.raises(gamut.GamutError, match="To keep them, open"):
        gamut.create(path, **NEW).add_run({"a": 0.0, "cl": 0.0, "p": np.zeros(5)}, mesh=wing())
    capfd.readouterr()
    with gamut.open(path, "a") as s:
        assert "3 finished runs of a program that stopped" in capfd.readouterr().err
        assert s.row_ids.tolist() == [0, 1, 2]
        s.add_run({"a": 3.0, "cl": 0.3, "p": np.full(5, 3.0)})
    assert files(tmp_path) == ["s"]

    left_by_a_stopped_program(path, [4, 5], "a")
    # Windows deletes the append lock as the process exits.
    expected = ["s", "s.unfinished"] if os.name == "nt" else ["s", "s.appending", "s.unfinished"]
    assert files(tmp_path) == expected
    capfd.readouterr()
    with gamut.open(path) as s:                         # the study as it was, and a word on the rest
        assert s.n_rows == 4 and "check whether it already contains them" in capfd.readouterr().err
    left_by_a_stopped_program(path, [6], "a")           # it took them up, and stopped again
    with gamut.open(path, "a"):
        pass
    with gamut.open(path) as s:
        assert s.values("a").tolist() == list(range(7)) and s.values("p")[:, 0].tolist() == list(range(7))
        assert s.values("cl").tolist() == [k / 10 for k in range(7)] and s.describe().revision == 2
    assert gamut.validate(path).ok and files(tmp_path) == ["s"]


def test_a_program_that_is_killed_at_any_time(tmp_path):
    code = f"""
s = gamut.create(sys.argv[1], **{NEW!r})
m = gamut.Mesh(np.random.default_rng(1).random((3000, 3)))
for k in range(10**6):
    s.add_run({{"a": float(k), "cl": 1.0, "p": np.full(3000, float(k))}}, mesh=m)
    print(k, flush=True)
"""
    for i, wanted in enumerate((1, 2, 7, 40)):
        path = tmp_path / str(i)
        with program(code, path) as p:
            seen = [p.stdout.readline() for _ in range(wanted)]
            p.kill()
            # readline can buffer several more acknowledgements. On POSIX
            # communicate reads the pipe directly and misses those lines.
            seen.extend(p.stdout)
        added = len(seen)
        assert list(map(int, seen)) == list(range(added))
        with gamut.open(path, "a") as s:
            assert added <= len(s.row_ids) <= added + 1
            recovered = s.row_ids.tolist()
            assert recovered == list(range(len(recovered)))
        with gamut.open(path, check="all") as s:
            assert s.row_ids.tolist() == recovered
            assert (s.values("p") == np.arange(s.n_rows)[:, None]).all()


def test_a_run_that_was_cut_short_is_not_one(tmp_path):
    path, beside = tmp_path / "s", tmp_path / "s.unfinished"
    left_by_a_stopped_program(path, [0, 1])
    whole = beside.read_bytes()
    for size in (len(whole) - 1, len(whole) - 100, len(whole) - 200):
        beside.write_bytes(whole[:size])
        shutil.copy(beside, tmp_path / "copy")
        with gamut.open(path, "a") as s:
            assert s.row_ids.tolist() == [0]
            s.add_run({"a": 5.0, "cl": 1.0, "p": np.zeros(5)})
        assert gamut.open(path).values("a").tolist() == [0, 5]
        path.unlink()
    damaged = bytearray(whole)
    damaged[-60] ^= 1
    beside.write_bytes(damaged)
    with gamut.open(path, "a") as s:
        assert s.row_ids.tolist() == [0]
    path.unlink()
    beside.write_bytes(b"something else entirely, and long enough to be read as a start")
    with pytest.raises(gamut.GamutError, match="is not what Gamut .* keeps the runs"):
        gamut.open(path, "a")
    beside.write_bytes(b"")
    with pytest.raises(gamut.GamutError, match="there is no file"):
        gamut.open(path, "a")
    assert files(tmp_path) == ["copy"]


def runs_during_close(path, writer):
    # Keep a read handle through removal so we see exactly what close wrote.
    if os.name == "nt":
        import _winapi
        import msvcrt
        handle = _winapi.CreateFile(str(path), 0x80000000, 7, 0, 3, 0, 0)  # share read, write and delete
        stream = os.fdopen(msvcrt.open_osfhandle(handle, os.O_RDONLY | os.O_BINARY), "rb")
    else:
        stream = path.open("rb")
    with stream:
        writer.close()
        return stream.read()


@pytest.mark.parametrize("identity", [{}, {"file_id": "mine"}])
def test_a_program_that_is_killed_once_the_study_is_there(tmp_path, identity, capfd):
    """Between the study and the removal of its runs, nothing is added twice."""
    path, beside = tmp_path / "s", tmp_path / "s.unfinished"
    s = gamut.create(path, results={"cl": "1"}, **identity)
    s.add_run({"cl": 1.0})
    runs = runs_during_close(beside, s)
    beside.write_bytes(runs)
    with gamut.open(path) as read:
        assert read.n_rows == 1 and "check whether it already contains them" in capfd.readouterr().err
    s = gamut.open(path, "a")
    assert s.row_ids.tolist() == [0]
    s.add_run({"cl": 2.0})
    runs = runs_during_close(beside, s)
    beside.write_bytes(runs)
    with gamut.open(path, "a") as s:
        assert s.row_ids.tolist() == [0, 1]
    assert files(tmp_path) == ["s"]
    # The published version itself can now be an ancestor.
    with gamut.open(path, "a") as s:
        s.add_run({"cl": 3.0})
    beside.write_bytes(runs)
    with gamut.open(path, "a") as s:
        assert s.row_ids.tolist() == [0, 1, 2]
    assert files(tmp_path) == ["s"]
    path.unlink()
    with gamut.create(path, format="gamut/2", results={"cl": "1"}) as s:
        s.add_run({"cl": 8.0})
    beside.write_bytes(runs)
    with pytest.raises(gamut.GamutError, match="1 finished run that a stopped program left, to be added to another version"):
        gamut.open(path, "a")
    assert files(tmp_path) == ["s", "s.unfinished"]


@pytest.mark.parametrize("case", ["new", "sibling", "unversioned"])
def test_a_matching_row_id_is_not_proof_the_run_was_saved(tmp_path, case):
    path, beside, other = (tmp_path / name for name in ("s", "s.unfinished", "other"))

    def create(there, value):
        with gamut.create(there, file_id="mine", results={"cl": "1"}) as s:
            s.add_run({"cl": value})

    if case == "new":
        create(other, 9.)
        writer = gamut.create(path, file_id="mine", results={"cl": "1"})
    else:
        create(path, 1.)
        if case == "sibling":
            shutil.copyfile(path, other)
            with gamut.open(other, "a") as s:
                s.add_run({"cl": 9.})
        else:
            create(other, 9.)
            for study in (path, other):
                exchange.repack(study, tmp_path / "old", for_reader="3.0")
                (tmp_path / "old").replace(study)
        original = path.read_bytes()
        writer = gamut.open(path, "a")
    writer.add_run({"cl": 2.})
    writer._free()    # stopped without closing
    other.replace(path)
    before = path.read_bytes(), beside.read_bytes()
    with pytest.raises(gamut.GamutError, match="finished run"):
        gamut.open(path, "a")
    assert before == (path.read_bytes(), beside.read_bytes())
    if case == "new":
        path.unlink()
    else:
        path.write_bytes(original)
    with gamut.open(path, "a"):
        pass
    with gamut.open(path) as saved:
        assert saved.values("cl").tolist() == ([2.] if case == "new" else [1., 2.])
    assert files(tmp_path) == ["s"]


@pytest.mark.skipif(sys.platform == "win32", reason="limits a process's file size")
def test_a_full_disk(tmp_path):
    path = tmp_path / "s"
    code, out, err = run("""
import resource, signal
signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
s = gamut.create(sys.argv[1], format="gamut/2", results={"p": {"units": "1", "axes": ["k"]}}, axes={"k": 20000})
s.add_run({"p": np.random.rand(20000)})
resource.setrlimit(resource.RLIMIT_FSIZE, (500_000, resource.RLIM_INFINITY))
for k in range(9):
    try:
        s.add_run({"p": np.random.rand(20000)})
    except gamut.GamutError as e:
        print(e, flush=True)
        break
resource.setrlimit(resource.RLIMIT_FSIZE, (100_000, resource.RLIM_INFINITY))
try:
    s.close()
except gamut.GamutError as e:
    print(e, flush=True)
os._exit(0)
""", path)
    assert code == 0 and "The run is not added; those before it are kept" in out and "The runs are kept in" in out, out + err
    assert files(tmp_path) == ["s.unfinished"]
    with gamut.open(path, "a") as s:
        assert len(s.row_ids) == 3
    before = path.read_bytes()
    code, out, err = run("""
import resource, signal
signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
s = gamut.open(sys.argv[1], "a")
s.add_run({"p": np.random.rand(20000)})
resource.setrlimit(resource.RLIMIT_FSIZE, (300_000, resource.RLIM_INFINITY))
try:
    s.close()
except gamut.GamutError as e:
    print(e)
resource.setrlimit(resource.RLIMIT_FSIZE, (resource.RLIM_INFINITY, resource.RLIM_INFINITY))
print(os.path.getsize(sys.argv[1]))
s.close()
""", path)
    assert code == 0 and "is as it was, and the runs that were added are kept in" in out and str(len(before)) in out, out + err
    assert gamut.open(path).n_rows == 4 and files(tmp_path) == ["s"]


@pytest.mark.parametrize("explicit", [True, False])
def test_a_failed_save_is_reported_once_even_on_cleanup(tmp_path, explicit):
    path = tmp_path / "s"
    code, out, err = run(f"""
s = gamut.create(sys.argv[1], format="gamut/2", results={{"cl": "1"}})
s.add_run({{"cl": 0.1}}, row_id=7)
with open(sys.argv[1], "w") as f:
    f.write("mine")
if {explicit!r}:
    try:
        s.close()
    except gamut.GamutError as e:
        print(e)
del s
""", path)
    assert code == 0 and path.read_text() == "mine"
    if explicit:
        assert "close the study with another path" in out and not err
    else:
        assert "s.unfinished" in err and "open" in err
    path.unlink()
    with gamut.open(path, "a") as s:
        assert s.row_ids.tolist() == [7]
    with gamut.open(path) as s:
        assert s.values("cl").tolist() == [0.1]


def test_an_error_keeps_the_runs_before_it(tmp_path, capfd):
    path = tmp_path / "s"
    with pytest.raises(gamut.GamutError, match="faild"):
        with gamut.create(path, format="gamut/2", results={"y": "1"}) as s:
            s.add_run({"y": 1.0})
            s.add_run({"y": 2.0})
            s.add_run({"y": "faild"})
    assert "is saved with the 2 runs that were added" in capfd.readouterr().err and gamut.open(path).values("y").tolist() == [1, 2]
    with pytest.raises(ValueError):
        with gamut.open(path, "a") as s:
            s.add_run({"y": 3.0})
            raise ValueError
    assert gamut.open(path).values("y").tolist() == [1, 2, 3]
    with pytest.raises(ValueError):
        with gamut.create(tmp_path / "none", format="gamut/2", results={"y": "1"}):
            raise ValueError
    assert files(tmp_path) == ["s"]


# --- Any study in several sessions -----------------------------------------------------------------


def random_study(rng):
    """The words of `create`, and the runs."""
    how = {"inputs": {"a": {"units": "1", "role": "condition"}}, "results": {}, "meshes": {}, "labels": {}, "mesh_labels": {}, "constants": {},
           "axes": {}, "frames": {}}
    points = int(rng.choice([4, 700]))
    framed, axes = rng.random() < 0.5, rng.random() < 0.4
    if framed:
        how["frames"] = {"body": "x aft, z up", "wind": {"parent": "body", "axes": {"x": "ex"}}}
        how["constants"]["sref"] = (2.0, "m2")
        how["results"]["f"] = {"units": "N", "vector": ["x", "y", str(rng.choice(["z", "-z"]))], "frame": "body"}
    how["results"]["cl"] = {"units": "1", **({"frame": "wind", "component": "z", "reference_values": {"area": "sref"}} if framed else {})}
    if rng.random() < 0.3:
        how["results"]["cl"]["dtype"] = "float32"
    if rng.random() < 0.4:
        how["results"]["s"] = {"units": "1", "of": "cl", "statistic": "std", "method": "m"}
    if axes:
        how["axes"]["freq"] = ([1.0, 2.0, 5.0], "Hz")
        how["results"]["sp"] = {"units": "1", "axes": ["freq"]}
    if rng.random() < 0.6:
        how["labels"]["status"] = {"role": "status", "categories": ["converged", "failed"]}
    if rng.random() < 0.3:
        how["labels"]["free"] = {"role": "categorical"}
    kind = str(rng.choice(["none", "one", "points", "mesh", "points group", "mesh group", "points ids", "mesh ids"]))
    varies = kind.split()[0] if kind.split()[0] in ("points", "mesh") else None
    if kind != "none":
        how["meshes"]["w"] = {"units": "m", **({"varies": varies} if varies else {}), **({"group": "shape"} if "group" in kind else {}),
                              **({"frame": "body"} if framed and rng.random() < 0.5 else {})}
        if "group" in kind:
            how["labels"]["shape"] = {"role": "group"}
        how["results"].update({"p": {"units": "Pa", "at": "node"}, "u": {"units": "m s-1", "at": "node", "vector": ["x", "y", "z"]}})
        if rng.random() < 0.5:
            how["results"]["q"] = {"units": "W", "at": "cell", **({"axes": ["freq"]} if axes else {})}
            how["mesh_labels"]["zone"] = {"at": "cell", "categories": ["in", "out"]} if rng.random() < 0.5 else {"at": "node"}
    shapes, shared = {}, []

    def mesh(j):
        if j not in shapes:
            n = points + (int(rng.integers(0, 4)) if varies == "mesh" else 0)
            if varies == "mesh" or not shared:
                corners = np.array([rng.choice(n, 3, replace=False) for _ in range(n // 3)])
                zone = how["mesh_labels"].get("zone")
                shared[:] = [corners, None if zone is None else rng.choice(["in", "out"], len(corners)) if zone["at"] == "cell" else rng.integers(0, 9, n)]
            corners, zones = shared
            shapes[j] = m = gamut.Mesh(rng.random((n, 3)), (np.full(len(corners), 5, "u1"), np.arange(0, 3 * len(corners) + 1, 3), corners.ravel()))
            if zones is not None:
                (m.cell_data if how["mesh_labels"]["zone"]["at"] == "cell" else m.point_data)["zone"] = zones
        return shapes[j]

    runs = []
    n_runs = int(rng.integers(2, 9))
    ids = [int(k) for k in rng.choice(1000, n_runs, replace=False)] if rng.random() < 0.35 else [None] * n_runs
    for k, row_id in enumerate(ids):
        values, words = {"a": k + 0.25, "cl": "failed" if rng.random() < 0.2 else float(np.float32(rng.random()))}, {"row_id": row_id}
        if framed:
            t = rng.random()
            values.update(f=rng.random(3) if rng.random() < 0.8 else "withheld", ex=[np.cos(t), 0, np.sin(t)])
        if "s" in how["results"]:
            values["s"] = float(rng.random()) if rng.random() < 0.8 else np.nan
        if axes:
            values["sp"] = rng.random(3)
        for label in set(how["labels"]) - {"shape"}:
            values[label] = str(rng.choice(["converged", "failed", "odd one"]))
        if kind != "none":
            j = 0 if varies is None else k if " " not in kind else int(rng.integers(0, 3))
            if "group" in kind:
                values["shape"] = f"m{j}"
            if "ids" in kind:
                words["shape_id"] = j + 40
            if kind == "mesh" and rng.random() < 0.2:
                words["mesh"] = "failed"
            else:
                words["mesh"] = m = mesh(j)
                values.update(p=np.where(rng.random(m.n_points) < 0.1, np.nan, 1.5), u=rng.random((m.n_points, 3)))
                if "q" in how["results"]:
                    values["q"] = rng.random((m.n_cells, 3) if axes else m.n_cells)
        runs.append((values, words))
    return {k: v for k, v in how.items() if v}, runs


def content(path):
    """Everything that a study holds but which version it is."""
    out = {}
    with gamut.open(path, check="all") as s:
        out["rows"] = s.row_ids.tolist()
        for kind in ("inputs", "results", "other", "labels", "constants", "meshes", "mesh_labels", "axes", "vectors", "frames"):
            out[kind] = sorted(s.names(kind))
            for name in out[kind]:
                out[name] = repr(s.describe(name))
                if kind in ("inputs", "results", "other", "labels"):
                    for k in range(s.n_rows):
                        try:
                            v = s.values(name, rows=k)
                        except gamut.GamutError as e:                # it has no mesh in this run
                            out[name, k] = str(e)
                            continue
                        out[name, k] = (np.asarray(v).tolist() if kind == "labels" else np.asarray(v).tobytes(), np.asarray(v).dtype)
                        if kind == "results":
                            out[name, k, "why"] = np.asarray(s.reasons(name, rows=k)).tolist()
        for name in s.names("meshes"):
            for k in range(s.n_rows):
                try:
                    m = s.mesh(name, row=k)
                except gamut.GamutError as e:
                    out[name, k] = str(e)
                    continue
                out[name, k] = (m.points.tobytes(), m.cell_connectivity.tolist(), {f: np.asarray(m.cell_data[f]).tolist() for f in m.cell_data if f == "zone"})
    return out


@pytest.mark.filterwarnings("ignore")
@pytest.mark.parametrize("seed", range(120))
def test_a_study_written_in_sessions_is_the_one_written_at_once(tmp_path, seed, capfd):
    rng = np.random.default_rng(seed)
    how, runs = random_study(rng)
    with gamut.create(tmp_path / "one", format="gamut/2", **how) as s:
        for values, words in runs:
            s.add_run(values, **words)
    done, open_one = 0, None
    while done < len(runs) or open_one is not None or done == 0:
        s = gamut.create(tmp_path / "two", format="gamut/2", **how) if done == 0 else gamut.open(tmp_path / "two", "a")
        for values, words in runs[done:done + int(rng.integers(1, 4))]:
            s.add_run(values, **words)
            done += 1
        if rng.random() < 0.4:
            s._free()                   # as a program that stops here
            open_one = True
        else:
            s.close()
            open_one = None
    assert files(tmp_path) == ["one", "two"] and gamut.validate(tmp_path / "two").ok
    one, two = content(tmp_path / "one"), content(tmp_path / "two")
    assert [k for k in one if one[k] != two.get(k)] == [] and one.keys() == two.keys()
