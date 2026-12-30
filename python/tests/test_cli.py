"""The command line, used the way an agent uses it: write a document and
files, build, inspect with --json, extract data to files."""

from __future__ import annotations

import csv
import errno
import json
import re
import os
import signal
import subprocess
import sys
import time

import numpy as np
import pytest

import gamut
from gamut import _study, cli
from _model_types import Stored, legacy_nearest


def run(capsys, *argv):
    code = cli.main(list(argv))
    out = capsys.readouterr()
    return code, out.out, out.err


def make_inputs(tmp_path, n_runs=4):
    xs, ys = np.meshgrid(np.arange(3.0), np.arange(2.0))
    pts = np.stack([xs.ravel(), ys.ravel(), np.zeros(6)], axis=1)
    np.savez(tmp_path / "mesh.npz", points=pts, types=np.array([9, 9], np.uint8),
             offsets=np.array([0, 4, 8]), connectivity=np.array([0, 1, 4, 3, 1, 2, 5, 4]),
             zone=np.array([0, 1]))
    rows = []
    for i in range(n_runs):
        np.save(tmp_path / f"p_{i}.npy", np.full(6, float(i)))
        rows.append({"mach": 0.3 + 0.1 * i, "alpha": float(i), "status": "converged" if i else "failed",
                     "cl": 0.1 * i, "cd": 0.01, "p": f"p_{i}.npy"})
    with open(tmp_path / "runs.csv", "w", newline="") as fh:
        w = csv.DictWriter(fh, fieldnames=list(rows[0]))
        w.writeheader()
        w.writerows(rows)


def test_build_info_validate_get(tmp_path, capsys):
    code, out, err = run(capsys, "build", "--example")
    assert code == 0
    doc = json.loads(out)
    assert "runs.csv" in doc["runs"] and "mesh.npz" in err
    make_inputs(tmp_path)
    doc["portion_marking"] = "Example marking"
    (tmp_path / "doc.json").write_text(json.dumps(doc))
    target = str(tmp_path / "study.gamut")
    code, out, _ = run(capsys, "build", str(tmp_path / "doc.json"), "-o", target, "--json")
    assert code == 0, out
    assert json.loads(out) == {"wrote": target, "rows": 4}

    code, out, _ = run(capsys, "info", target, "--json")
    info = json.loads(out)
    assert info["type"] == "shared" and info["row_count"] == 4
    assert info["metadata"]["portion_marking"] == "Example marking"
    assert info["mesh"]["nodes"] == 6 and info["mesh"]["cells"] == 2
    assert [p["name"] for p in info["parameters"]] == ["alpha", "mach"]
    assert info["labels"][0]["counts"] == {"converged": 3, "failed": 1}
    code, text, err = run(capsys, "info", target)
    assert re.search(r"  rows +4, IDs 0, 1, 2, 3\n", text) and re.search(r" p +Pa +at the nodes of the mesh", text)
    assert re.search(r"  meshes +mesh +m +.*, 6 points, 2 cells\n", text) and re.search(r"status +one per row, status: 3 converged, 1 failed\n", text)
    assert "---- portion marking ----\nExample marking\n---- end of portion marking ----" in text
    assert err == ""                       # shown in the output, not again on stderr

    code, out, _ = run(capsys, "validate", target, "--json")
    v = json.loads(out)
    assert code == 0 and v["errors"] == 0 and [f["rule"] for f in v["findings"]] == ["W2"]

    csv_out = str(tmp_path / "cl.csv")
    code, out, _ = run(capsys, "get", target, "mach", "cl", "status", "--where",
                       "status == converged and mach > 0.35", "-o", csv_out, "--json")
    got = json.loads(out)
    assert got["rows"] == 3 and got["units"]["cl"] == "1"    # mach 0.4, 0.5, 0.6
    lines = open(csv_out).read().splitlines()
    assert lines[0] == "row,mach,cl,status" and lines[1].startswith("1,")
    npz = str(tmp_path / "p.npz")
    code, out, _ = run(capsys, "get", target, "p", "--rows", "1:3", "-o", npz, "--json")
    assert code == 0
    z = np.load(npz)
    assert z["p"].shape == (2, 6) and z["row"].tolist() == [1, 2]
    # A zone of cells cannot select the nodes of a node field.
    code, out, _ = run(capsys, "get", target, "p", "--zone", "zone=inlet", "-o", npz, "--json")
    assert code == 2 and "at nodes" in json.loads(out)["problems"][0]["message"]   # the arguments'


def test_vtk_command_without_its_extra_says_what_to_install():
    # A fresh interpreter, so no other test has imported pandas already.
    code = ("import sys; sys.modules['pandas'] = None; from gamut.cli import vtk_main; "
            "raise SystemExit(vtk_main(['--help']))")
    result = subprocess.run([sys.executable, "-c", code], capture_output=True, text=True)
    assert result.returncode == 2, result.stderr
    assert 'pip install "bijective-gamut[vtk]"' in result.stderr
    assert "Traceback" not in result.stderr


def _zoned(path):
    import gamut
    xs, ys = np.meshgrid(np.arange(3.0), np.arange(2.0))
    pts = np.stack([xs.ravel(), ys.ravel()], axis=1)
    cells = (np.array([9, 9], np.uint8), np.array([0, 4, 8]), np.array([0, 1, 4, 3, 1, 2, 5, 4]))
    with gamut.create(path, writer="t", mesh="shared", per="fixed", coordinates={"units": "m", "axes": 2},
                      parameters={"x": "1"}, fields={"q": {"units": "1", "at": "cell"}},
                      mesh_labels={"zone": {"at": "cell", "categories": ["a", "b"]}}) as s:
        s.set_mesh(pts, cells, labels={"zone": np.array([0, 1])})
        s.add_runs({"x": [1.0, 2.0, 3.0]}, fields={"q": np.ones((3, 2))})


def test_malformed_input_is_reported_with_the_guides_exit_status(tmp_path, capsys):
    m = str(tmp_path / "m.gamut")
    _zoned(m)
    bad = tmp_path / "bad.json"
    bad.write_text("{not json")
    code, _, err = run(capsys, "build", str(bad), "-o", str(tmp_path / "x.gamut"))
    assert code == 1 and err.startswith("error: ") and "is not JSON at line 1" in err
    for argv, says in ((["--zone", "zone=c"], "'c' is not a name in zone's table (a, b)"),
                       (["--zone", "zone"], "--zone takes LABEL=NAME"),
                       (["--rows", "7"], "--rows: "),
                       (["--rows", "-1"], "--rows: ")):
        for out in ("z.csv", "z.gamut"):
            if out == "z.gamut" and argv[0] == "--zone":
                continue
            names = [] if out == "z.gamut" else ["q"]
            code, _, err = run(capsys, "get", m, *names, *argv, "-o", str(tmp_path / out))
            assert code == 2 and err.startswith("error: ") and says in err, (argv, out, err)
    code, _, _ = run(capsys, "get", m, "q", "--zone", "zone=b", "-o", str(tmp_path / "b.csv"))
    assert code == 0


def test_rows_are_checked_without_reading_every_row_and_file_faults_stay_exit_1(tmp_path, capsys):
    m = str(tmp_path / "m.gamut")
    _zoned(m)
    code, _, _ = run(capsys, "get", m, "x", "--rows", "1", "-o", str(tmp_path / "x.npy"))
    assert code == 0 and np.load(tmp_path / "x.npy").tolist() == [2.0]
    import h5py
    with h5py.File(m, "r") as f:       # a damaged row chunk: a file fault, exit 1
        info = f["row"].id.get_chunk_info(0)
    with open(m, "r+b") as fh:
        fh.seek(info.byte_offset)
        fh.write(b"\xff" * info.size)
    code, _, err = run(capsys, "get", m, "x", "--rows", "0", "-o", str(tmp_path / "y.csv"))
    assert code in (1,) and err.startswith("error: "), err


def test_a_zone_code_that_is_not_a_number_is_a_usage_error(tmp_path, capsys):
    import gamut
    p = str(tmp_path / "c.gamut")
    xs, ys = np.meshgrid(np.arange(3.0), np.arange(2.0))
    pts = np.stack([xs.ravel(), ys.ravel()], axis=1)
    cells = (np.array([9, 9], np.uint8), np.array([0, 4, 8]), np.array([0, 1, 4, 3, 1, 2, 5, 4]))
    with gamut.create(p, writer="t", mesh="shared", per="fixed", coordinates={"units": "m", "axes": 2},
                      parameters={"x": "1"}, fields={"q": {"units": "1", "at": "cell"}},
                      mesh_labels={"zone": {"at": "cell"}}) as s:
        s.set_mesh(pts, cells, labels={"zone": np.array([0, 1])})
        s.add_runs({"x": [1.0]}, fields={"q": np.ones((1, 2))})
    for bad in ("--1", "\u00b2", "1.5"):
        code, out, _ = run(capsys, "get", p, "q", "--zone", f"zone={bad}", "-o",
                           str(tmp_path / "z.csv"), "--json")
        assert code == 2 and json.loads(out)["problems"][0]["message"].startswith("--zone"), (bad, out)


def test_rows_of_a_huge_file_are_checked_without_an_array_of_every_row(tmp_path, capsys):
    import gamut
    import h5py
    p = str(tmp_path / "h.gamut")
    with gamut.create(p, writer="t", parameters={"x": "1"}) as s:
        s.add_runs({"x": [1.0, 2.0]})
        s.set_private("room", bytes(1 << 20))   # a file too small for its rows' chunks is refused
    with h5py.File(p, "r+") as f:          # 2**28 rows declared, two stored
        for name in ("row", "x"):
            f[name].resize((1 << 28,))
    code, _, err = run(capsys, "get", p, "x", "--rows", "1", "-o", str(tmp_path / "x.npy"))
    assert code == 0, err
    assert np.load(tmp_path / "x.npy").tolist() == [2.0]


def test_an_existing_export_is_replaced_only_with_force(tmp_path, capsys):
    m = str(tmp_path / "m.gamut")
    _zoned(m)
    out = tmp_path / "x.csv"
    out.write_text("keep me")
    code, _, err = run(capsys, "get", m, "x", "-o", str(out))
    assert code == 2 and "--force" in err and out.read_text() == "keep me"
    code, _, _ = run(capsys, "get", m, "x", "--force", "-o", str(out))
    assert code == 0 and out.read_text() != "keep me"


@pytest.mark.parametrize("encoding", ["cp1252", "utf-8"])
def test_unicode_paths_keep_export_success_and_retry_refusal(tmp_path, encoding):
    source = tmp_path / "study-\u03b1.gamut"
    output = tmp_path / "answer-\u03b1.csv"
    with gamut.create(str(source), writer="t", parameters={"x": "1"}, scalars={"y": "1"}) as s:
        s.add_run({"x": 1.0, "y": 2.0})
    original_bytes = source.read_bytes()
    env = {**os.environ, "PYTHONIOENCODING": encoding}

    def command(*args):
        return subprocess.run([sys.executable, "-m", "gamut", *map(str, args)],
                              capture_output=True, text=True, encoding=encoding, env=env)

    displayed = "\\u03b1" if encoding == "cp1252" else "\u03b1"
    info = command("info", source)
    assert info.returncode == 0 and info.stderr == ""
    assert f"study-{displayed}.gamut" in info.stdout

    exported = command("get", source, "y", "-o", output)
    assert exported.returncode == 0 and exported.stderr == ""
    assert f"answer-{displayed}.csv" in exported.stdout
    written_bytes = output.read_bytes()
    assert output.read_text().splitlines() == ["row,y", "0,2.0"]

    retry = command("get", source, "y", "-o", output)
    assert retry.returncode == 2 and retry.stdout == "" and "--force" in retry.stderr
    assert "Traceback" not in retry.stderr
    assert output.read_bytes() == written_bytes
    assert source.read_bytes() == original_bytes

    info_json = command("info", source, "--json")
    assert info_json.returncode == 0 and info_json.stderr == ""
    assert json.loads(info_json.stdout)["file"] == str(source)


def test_an_npy_output_named_in_capitals_is_checked_where_numpy_writes(tmp_path, capsys):
    m = str(tmp_path / "m.gamut")
    _zoned(m)
    written = tmp_path / "x.NPY.npy"
    written.write_bytes(b"keep me")
    code, _, err = run(capsys, "get", m, "x", "-o", str(tmp_path / "x.NPY"))
    assert code == 2 and "--force" in err and written.read_bytes() == b"keep me"


def test_every_json_failure_has_one_shape_and_its_exit_status(tmp_path, capsys):
    p = str(tmp_path / "t.gamut")
    with gamut.create(p, writer="t", parameters={"x": "1"}, scalars={"y": "1"}) as s:
        s.add_runs({"x": [1.0, 2.0], "y": [3.0, 4.0]})
    bad_doc = tmp_path / "bad.json"
    bad_doc.write_text(json.dumps({"writer": "t"}))
    null_doc = tmp_path / "null.json"
    null_doc.write_text("null")
    cases = [
        (1, ["info", str(tmp_path / "none.gamut"), "--json"], "there is no file"),
        (1, ["build", str(null_doc), "-o", str(tmp_path / "n.gamut"), "--json"], "not a JSON object"),
        (2, ["get", p, "-o", str(tmp_path / "none.csv"), "--json"], "name what to write"),
        (2, ["get", p, "x", "-o", str(tmp_path / "x.gamut"), "--json"], "keeps every name"),
        (2, ["get", p, "x", "-o", str(tmp_path / "no" / "dir.csv"), "--json"], "No such file"),
        (1, ["build", str(bad_doc), "-o", str(tmp_path / "b.gamut"), "--json"], ""),
        (2, ["get", p, "x", "y", "-o", str(tmp_path / "two.npy"), "--json"], "a .npy holds one array"),
        (2, ["get", p, "x", "-o", str(tmp_path / "x.txt"), "--json"], "or in .gamut for a smaller study"),
        (2, ["get", p, "x", "--json"], "-o/--output"),                       # argparse's own mistake
        (2, ["build", "--json"], "gamut build DOC.json"),
    ]
    for status, argv, says in cases:
        code, out, err = run(capsys, *argv)
        doc = json.loads(out)
        assert code == status, (argv, out, err)
        assert list(doc) == ["problems"] and doc["problems"], (argv, out)
        assert all(set(x) == {"rule", "path", "message"} for x in doc["problems"]), (argv, out)
        assert says in doc["problems"][0]["message"], (argv, out)
    assert not (tmp_path / "two.npy").exists() and not (tmp_path / "x.txt").exists()
    # validate's document is its findings, a file it cannot open among them.
    code, out, _ = run(capsys, "validate", str(tmp_path / "none.gamut"), "--json")
    assert code == 1 and json.loads(out)["findings"][0]["rule"] == "E1"


def test_a_constant_is_refused_for_csv_before_the_output_exists(tmp_path, capsys):
    p = str(tmp_path / "c.gamut")
    with gamut.create(p, writer="t", parameters={"x": "1"}, constants={"area": (2.5, "m2")}) as s:
        s.add_runs({"x": [1.0, 2.0]})
    out = tmp_path / "area.csv"
    out.write_text("kept")
    code, text, _ = run(capsys, "get", p, "area", "-o", str(out), "--force", "--json")
    assert code == 2 and "is a constant" in json.loads(text)["problems"][0]["message"]
    assert out.read_text() == "kept"                          # not truncated before the refusal


def test_a_malformed_document_or_argument_is_reported_not_raised(tmp_path, capsys):
    p = str(tmp_path / "t.gamut")
    with gamut.create(p, writer="t", parameters={"x": "1"}, scalars={"y": "1"}) as s:
        s.add_runs({"x": [1.0, 2.0], "y": [3.0, 4.0]})

    def doc(name, body, csv_text="x,y\n1,2\n"):
        (tmp_path / f"{name}.csv").write_text(csv_text)
        (tmp_path / f"{name}.json").write_text(json.dumps({**body, "runs": f"{name}.csv"}))
        return str(tmp_path / f"{name}.json")

    base = {"writer": "t", "parameters": {"x": "1"}, "scalars": {"y": "1"}}
    cases = [
        (1, doc("list", {**base, "parameters": ["x"]}), "parameters", "is a list"),
        (1, doc("short", base, "x,y\n1\n"), "runs line 2", "fewer cells"),
        (1, doc("long", base, "x,y\n1,2,3\n"), "runs line 2", "more cells"),
        (1, doc("spec", {**base, "parameters": {"x": 5}}), "parameters.x", "give its units"),
        (1, doc("const", {**base, "constants": {"c": 5}}), "constants.c", "[number, units]"),
    ]
    for status, path, key, says in cases:
        code, out, err = run(capsys, "build", path, "-o", str(tmp_path / "o.gamut"), "--json")
        problems = json.loads(out)["problems"]
        assert code == status and any(x["path"] == key and says in x["message"] for x in problems), \
            (path, out, err)
        assert not (tmp_path / "o.gamut").exists()

    code, out, _ = run(capsys, "get", p, "x", "--where", "x >>> 1", "-o", str(tmp_path / "w.csv"), "--json")
    assert code == 2 and json.loads(out)["problems"][0]["message"].startswith("where")
    code, out, _ = run(capsys, "get", p, "-o", p, "--json")      # the input itself
    assert code == 2 and "never replaced" in json.loads(out)["problems"][0]["message"]

    # Any name goes to .npz, row included, as np.savez's own keyword would not.
    code, out, _ = run(capsys, "get", p, "row", "x", "-o", str(tmp_path / "r.npz"), "--json")
    assert code == 0, out
    z = np.load(tmp_path / "r.npz")
    assert z["row"].tolist() == [0, 1] and z["x"].tolist() == [1.0, 2.0]


def test_the_contract_holds_for_odd_documents_files_and_arguments(tmp_path, capsys):
    import h5py
    p = str(tmp_path / "t.gamut")
    with gamut.create(p, writer="t", parameters={"x": "1"}, scalars={"y": "1"}) as s:
        s.add_runs({"x": [1.0, 2.0], "y": [3.0, 4.0]})
    mesh = str(tmp_path / "m.gamut")
    with gamut.create(mesh, writer="t", mesh="shared", per="fixed", coordinates={"units": "m", "axes": 2},
                      parameters={"x": "1"}, fields={"q": {"units": "1", "at": "node"}}) as s:
        s.set_mesh(np.zeros((2, 2)))
        s.add_runs({"x": [1.0]}, fields={"q": np.zeros((1, 2))})
    np.save(tmp_path / "ok.npy", np.zeros(2))
    (tmp_path / "empty.npy").write_bytes(b"")

    def doc(name, body, csv_text="x,y\n1,2\n"):
        (tmp_path / f"{name}.csv").write_text(csv_text)
        (tmp_path / f"{name}.json").write_text(json.dumps({"writer": "t", "parameters": {"x": "1"},
                                                           "scalars": {"y": "1"}, **body,
                                                           "runs": f"{name}.csv"}))
        return str(tmp_path / f"{name}.json")

    documents = [
        doc("meshfile", {"mesh": {"kind": "shared", "per": "fixed", "units": "m", "file": ["m.npz"]}}),
        doc("axes", {"mesh": {"kind": "shared", "per": "fixed", "units": "m", "axes": 1e300}}),
        doc("emptynpy", {"fields": {"q": "1"}}, "x,q\n1,empty.npy\n"),
        doc("missing", {}, "x,y,points\n1,2,missing.npy\n"),
        doc("wide", {}, "x,y\n1," + "1" * 140000 + "\n"),
    ]
    for path in documents:
        code, out, err = run(capsys, "build", path, "-o", str(tmp_path / "o.gamut"), "--json")
        assert code == 1 and json.loads(out)["problems"], (path, out, err)
        assert not (tmp_path / "o.gamut").exists()
    code, out, _ = run(capsys, "build", documents[0], "-o", p, "--json")         # an existing output
    assert code == 2 and "never replaced" in json.loads(out)["problems"][0]["message"]

    for argv in (["get", p, "absent", "-o", str(tmp_path / "a.csv")],
                 ["get", mesh, "q", "--zone", "absent=a", "-o", str(tmp_path / "z.csv")]):
        code, out, _ = run(capsys, *argv, "--json")
        assert code == 2 and json.loads(out)["problems"], (argv, out)

    # A value that is not one per row is refused for CSV, and --force keeps the output until then.
    kept = tmp_path / "coords.csv"
    kept.write_text("kept")
    code, out, _ = run(capsys, "get", mesh, "coordinates", "-o", str(kept), "--force", "--json")
    assert code == 2 and "not one per row" in json.loads(out)["problems"][0]["message"]
    assert kept.read_text() == "kept"

    # Text stored as invalid UTF-8 is shown, not raised; the validator calls it E3.
    with h5py.File(p, "r+") as f:
        f.attrs.create("writer", np.bytes_(b"\xff"))
    code, out, _ = run(capsys, "info", p, "--json")
    assert code == 0, out


def test_damaged_files_deep_documents_and_missing_folders(tmp_path, capsys):
    import h5py
    p = str(tmp_path / "t.gamut")
    with gamut.create(p, writer="t", parameters={"x": "1"}, scalars={"y": "1"},
                      labels={"status": {"role": "status", "categories": ["converged"]}}) as s:
        s.add_runs({"x": [1.0], "y": [2.0], "status": ["converged"]})
    damaged = str(tmp_path / "d.gamut")
    with open(p, "rb") as src, open(damaged, "wb") as dst:
        dst.write(src.read())
    with h5py.File(damaged, "r+") as f:
        del f["y"].attrs["units"]
        del f["status"].attrs["category"]
    code, out, err = run(capsys, "info", damaged)                       # text: no traceback
    assert code == 1 and "gamut validate" in err, (out, err)
    code, out, _ = run(capsys, "get", damaged, "status", "-o", str(tmp_path / "s.csv"), "--json")
    assert code == 1 and json.loads(out)["problems"][0]["rule"] == "E2"     # the file's, not a usage error

    deep = tmp_path / "deep.json"
    deep.write_text('{"writer":' + "[" * 1100 + "0" + "]" * 1100 + "}")
    code, out, _ = run(capsys, "build", str(deep), "-o", str(tmp_path / "n.gamut"), "--json")
    # Too deep for this Python's parser, or parsed and refused as a list: a document error either way.
    assert code == 1 and json.loads(out)["problems"], out

    for argv in (["get", p, "-o", str(tmp_path / "no" / "x.gamut")],
                 ["build", str(deep), "-o", str(tmp_path / "no" / "y.gamut")]):
        code, out, _ = run(capsys, *argv, "--json")
        assert code == 2 and "cannot create" in json.loads(out)["problems"][0]["message"], (argv, out)



def test_odd_outputs_and_self_append_are_usage_errors(tmp_path, capsys):
    p = str(tmp_path / "t.gamut")
    with gamut.create(p, writer="t", parameters={"x": "1"}) as s:
        s.add_runs({"x": [1.0, 2.0]})
    code, out, _ = run(capsys, "append", p, p, "--json")
    assert code == 2 and "one file" in json.loads(out)["problems"][0]["message"]
    long_name = str(tmp_path / ("a" * 300 + ".gamut"))
    code, out, _ = run(capsys, "get", p, "-o", long_name, "--json")
    assert code == 2 and "cannot create" in json.loads(out)["problems"][0]["message"]
    m = str(tmp_path / "m.gamut")
    with gamut.create(m, writer="t", mesh="shared", per="run", coordinates={"units": "m", "axes": 2},
                      parameters={"x": "1"}) as s:
        s.set_mesh(n_nodes=2)
        s.add_runs({"x": [1.0, 2.0]}, points=[np.zeros((2, 2)), np.ones((2, 2))])
    code, out, _ = run(capsys, "get", m, "coordinates", "-o", str(tmp_path / "c.csv"), "--json")
    assert code == 2 and "more than a CSV" in json.loads(out)["problems"][0]["message"]
    assert not (tmp_path / "c.csv").exists()



def test_rows_of_a_model_file_are_a_usage_error(tmp_path, capsys):
    data, model = str(tmp_path / "d.gamut"), str(tmp_path / "m.gamut")
    with gamut.create(data, writer="t", parameters={"x": "1"}) as s:
        s.add_runs({"x": [0.2, 0.8]})
    with gamut.create_model(model, writer="t", parameters={"x": {"units": "1", "lower": 0, "upper": 1}},
                            scalars={"y": {"units": "1", "model": "fit", "output": "y"}}) as s:
        s.add_model("fit", legacy_nearest(), ["x"])
    (tmp_path / "runs.csv").write_text("x\n0.5\n")
    (tmp_path / "add.json").write_text(json.dumps({"runs": "runs.csv"}))
    for argv in (["get", model, "-o", str(tmp_path / "sub.gamut")], ["append", data, model],
                 ["append", model, str(tmp_path / "add.json")]):
        code, out, _ = run(capsys, *argv, "--json")
        assert code == 2 and "is a model file" in json.loads(out)["problems"][0]["message"], (argv, out)
    assert not (tmp_path / "sub.gamut").exists()


def _part(path, row, member, *, units="Pa", marking="Design team", offset=0, notes=None):
    # Each job's only member has local category code zero.
    with gamut.create(path, format="gamut/2", source="solver", portion_marking=marking, notes=notes,
                      labels={"member": {"role": "group"}},
                      meshes={"wing": {"units": "m", "varies": "points", "group": "member"}},
                      results={"p": {"at": "node", "units": units}}) as study:
        points = np.array([[offset, 0., 0.], [offset, 1., 0.]])
        study.add_run({"member": member, "p": [float(offset), np.nan]},
                      row_id=row, mesh=gamut.Mesh(points))
    with gamut.open(path) as study:
        return study.describe()


@pytest.mark.parametrize("reverse", [False, True])
def test_append_explains_an_absent_result_in_either_file(tmp_path, capsys, reverse):
    a, b = tmp_path / "a", tmp_path / "b"
    for path, row in ((a, 1), (b, 3)):
        angle = {"role": "condition", "units": "degree"}
        with gamut.create(path, inputs={"angle": angle}, results={"lift": "N"} if path == a else {}) as s:
            s.add_run({"angle": float(row), **({"lift": 9.0} if path == a else {})}, row_id=row)
    dst, src = (b, a) if reverse else (a, b)
    code, report, _ = run(capsys, "append", str(dst), str(src), "--json")
    problem = json.loads(report)["problems"][0]
    assert code == 2 and problem["rule"] == "R3" and problem["path"] == "quantity/lift"
    assert ("missing from the base" if reverse else "missing from the batch") in problem["message"]
    assert "--fill-missing-results" in problem["message"] and "unspecified" in problem["message"]


def test_append_fills_only_absent_result_columns_on_request(tmp_path, capsys):
    a, b = tmp_path / "a", tmp_path / "b"
    for path, row, name in ((a, 1, "lift"), (b, 3, "drag")):
        with gamut.create(path, results={name: "N"}) as study:
            study.add_run({name: float(row)}, row_id=row)
    code, _, _ = run(capsys, "append", str(a), str(b))
    assert code == 2
    code, report, _ = run(capsys, "append", str(a), str(b), "--fill-missing-results", "--strict", "--json")
    assert code == 0 and json.loads(report)["rows"] == 1
    lines = json.loads(report)["remarks"]
    assert len(lines) == 2 and 'base lacks "drag"' in lines[0] and 'batch lacks "lift"' in lines[1]
    assert all(f'base "{a}", batch "{b}"' in line for line in lines)
    with gamut.open(a) as study:
        assert study.reasons("lift").tolist() == ["", "unspecified"]
        assert study.reasons("drag").tolist() == ["unspecified", ""]


def test_append_reports_members_still_without_runs(tmp_path, capsys):
    dst, src = tmp_path / "first.nc", tmp_path / "second.nc"
    for path, row, name, members in ((dst, 2, "b", ["c", "a", "b"]), (src, 5, "a", ["a", "b", "c"])):
        with gamut.create(path, labels={"member": {"role": "group", "categories": members}},
                          meshes={"wing": {"units": "m", "varies": "points", "group": "member"}}) as study:
            study.add_run({"member": name}, row_id=row, mesh=gamut.Mesh(np.array([[float(row), 0.]])))
    with gamut.open(dst) as study:
        assert study.describe("member").without_rows == ["c", "a"]
    original = src.read_bytes()
    assert run(capsys, "append", str(dst), str(src), "--strict")[0] == 0
    assert src.read_bytes() == original
    assert "group: a and b; without rows: c" in run(capsys, "info", str(dst))[1]
    with gamut.open(dst) as joined:
        assert joined.values("member").tolist() == ["b", "a"]
        assert joined.describe("member").without_rows == ["c"]
        assert joined.describe("wing").n_shapes == 2


def test_append_parallel_studies(tmp_path, capsys):
    dst, a, b = (tmp_path / name for name in ("family.gamut", "second.nc", "third"))
    big = 2**53 + 1
    first = _part(dst, 42, "root")
    second = _part(a, big, "tip", offset=4)
    third = _part(b, 7, "mid", offset=2)
    originals = a.read_bytes(), b.read_bytes()
    before = dst.read_bytes()
    code, out, err = run(capsys, "append", str(dst), str(a), str(b), "--strict")
    assert code == 2 and 'neither file describes "p"' in out + err
    assert dst.read_bytes() == before
    code, out, err = run(capsys, "append", str(dst), str(a), str(b), "--json")
    assert code == 0, (out, err)
    report = json.loads(out)
    lines = report.pop("remarks")
    assert report == {"appended": str(dst), "rows": 2}
    assert len(lines) == 2
    for line, path in zip(lines, (a, b)):
        assert str(path) in line and 'neither file describes "p"' in line
    assert (a.read_bytes(), b.read_bytes()) == originals
    assert gamut.validate(dst).ok
    with gamut.open(dst) as joined:
        assert joined.row_ids.tolist() == [42, big, 7]
        assert joined.values("member").tolist() == ["root", "tip", "mid"]
        for row, expected in [(42, 0), (big, 4), (7, 2)]:
            assert joined.mesh("wing", row_id=row).points[0, 0] == expected
        assert joined.values("p")[:, 0].tolist() == [0, 4, 2]
        assert joined.reasons("p")[:, 1].tolist() == ["unspecified"] * 3
        info = joined.describe()
        assert info.file_id == first.file_id and info.version_id != first.version_id
        assert (info.revision, info.parent_revision) == (2, 1)
        assert info.ancestor_version_ids == [first.version_id]
        assert info.added_version_ids == [third.version_id, second.version_id]
        assert info.portion_marking == "Design team"
    with gamut.exchange.open_study(dst) as study:
        assert study.text("ancestor_row_counts") == "1"
    doc = json.loads(run(capsys, "info", str(dst), "--json")[1])
    assert doc["ancestor_version_ids"] == info.ancestor_version_ids
    assert doc["ancestor_row_counts"] == list(info.ancestor_row_counts) == [1]
    assert doc["added_version_ids"] == info.added_version_ids
    assert "computed_from_version_id" not in doc


@pytest.mark.parametrize("suffix", [".appending", ".appending-1234abcd"])
@pytest.mark.parametrize("fmt", ["gamut/1", "gamut/2"])
def test_append_preserves_a_source_named_like_session_files(tmp_path, capsys, suffix, fmt):
    dst = tmp_path / "family.gamut"
    src = dst.with_name(dst.name + suffix)
    for row, path in enumerate((dst, src)):
        with gamut.create(path, format=fmt, results={"p": "Pa"}) as study:
            study.add_run({"p": float(row)}, **({"row_id": row} if fmt == "gamut/2" else {}))
    before = dst.read_bytes(), src.read_bytes()
    code, out, err = run(capsys, "append", str(dst), str(src))
    assert (dst.read_bytes(), src.read_bytes()) == before
    assert code == 2 and "rename" in err, (out, err)


@pytest.mark.parametrize("problem, rule", [("row", "R4"), ("units", "R3"), ("member", "R3"),
                                         ("note", "R2"), ("marking", "R2"), ("unfinished", ""), ("legacy", "E1")])
def test_append_refuses_the_whole_batch(tmp_path, capsys, problem, rule):
    dst, a, b = (tmp_path / name for name in ("family.gamut", "a.gamut", "b.gamut"))
    notes = {"spacing": "coarse"} if problem == "note" else None
    _part(dst, 0, "root", notes=notes)
    _part(a, 1, "tip", offset=1, notes=notes)
    if problem == "legacy":
        with gamut.create(b, format="gamut/1", results={"p": "Pa"}) as study:
            study.add_run({"p": 1.})
    else:
        _part(b, 1 if problem == "row" else 2, "tip" if problem == "member" else "mid",
              offset=2, units="K" if problem == "units" else "Pa",
              marking=None if problem == "marking" else "Design team",
              notes={"spacing": "fine"} if notes else None)
    if problem == "unfinished":
        (tmp_path / "b.gamut.unfinished").write_bytes(b"pending")
    before = {p.name: p.read_bytes() for p in tmp_path.iterdir()}
    code, out, _ = run(capsys, "append", str(dst), str(a), str(b), "--json")
    assert code == (1 if problem == "legacy" else 2)
    error = json.loads(out)["problems"][0]
    assert error["rule"] == rule and "source 2 of 2" in error["message"]
    if problem == "row":
        message = error["message"]
        assert 'row ID 1 is in the base (member="tip") and in the batch (member="mid")' in message
        assert "include it only once" in message and "new ID only for a different observation" in message
    if problem == "marking":
        assert "--marking-from destination" in error["message"] and "--marking-from source:N" in error["message"]
        assert "marking_from" not in error["message"]
    if problem == "note":
        assert error["path"] == "keyed_note/spacing"
        assert '"fine"' in error["message"] and '"coarse"' in error["message"]
        assert error["message"].index("files belong together") < error["message"].index("Give the note")
        assert "Python" in error["message"] and "create_revision" in error["message"]
    if problem == "units":
        assert "--fill-missing-results" not in error["message"]
    assert {p.name: p.read_bytes() for p in tmp_path.iterdir()} == before


@pytest.mark.parametrize("option,choice,expected", [("--marking", "Shared", "Shared"),
                                                  ("--marking-from", "destination", "Original"),
                                                  ("--marking-from", "source:2", "Later")])
def test_append_selects_a_marking_for_all_sources(tmp_path, capsys, option, choice, expected):
    dst, a, b = (tmp_path / name for name in ("family.gamut", "a.gamut", "b.gamut"))
    _part(dst, 0, "root", marking="Original")
    _part(a, 1, "tip", offset=1, marking=None)
    _part(b, 2, "mid", offset=2, marking="Later")
    before = dst.read_bytes(), a.read_bytes(), b.read_bytes()
    code, out, _ = run(capsys, "append", str(dst), str(b), "--json")
    message = json.loads(out)["problems"][0]["message"]
    assert code == 2 and "--marking-from source" in message and "source:N" not in message
    assert dst.read_bytes() == before[0] and b.read_bytes() == before[2]
    for selected in ("source", "source:0", "source:1", "source:3", "batch", ""):
        code, out, err = run(capsys, "append", str(dst), str(a), str(b), "--marking-from", selected)
        assert "marking_from" not in out + err
        assert code == 2 and (dst.read_bytes(), a.read_bytes(), b.read_bytes()) == before
    code, out, err = run(capsys, "append", str(dst), str(a), str(b), option, choice, "--json")
    assert code == 0 and json.loads(out)["rows"] == 2, err
    with gamut.open(dst) as joined:
        assert joined.describe().portion_marking == expected
        assert joined.row_ids.tolist() == [0, 1, 2]
    assert (a.read_bytes(), b.read_bytes()) == before[1:]


@pytest.mark.parametrize("invalid", ["  ", None])
def test_append_names_the_source_of_an_invalid_marking(tmp_path, capsys, invalid):
    dst, a, b = (tmp_path / name for name in ("dst", "a", "b"))
    _part(dst, 0, "root")
    _part(a, 1, "tip", offset=1)
    _part(b, 2, "mid", offset=2, marking=invalid)
    before = dst.read_bytes(), a.read_bytes(), b.read_bytes()
    code, out, _ = run(capsys, "append", str(dst), str(a), str(b), "--marking-from", "source:2", "--json")
    problem, = json.loads(out)["problems"]
    assert code == 2 and problem["rule"] == "R2" and "source 2 of 2" in problem["message"]
    assert (dst.read_bytes(), a.read_bytes(), b.read_bytes()) == before


def test_append_rejects_a_blank_choice_even_when_markings_agree(tmp_path, capsys):
    a, b = tmp_path / "a", tmp_path / "b"
    _part(a, 0, "root")
    _part(b, 1, "tip", offset=1)
    before = a.read_bytes(), b.read_bytes()
    for option, expected in (("--marking", "nonblank"), ("--marking-from", "destination")):
        code, out, _ = run(capsys, "append", str(a), str(b), option, "", "--json")
        assert code == 2 and expected in json.loads(out)["problems"][0]["message"]
        assert (a.read_bytes(), b.read_bytes()) == before


def test_append_keeps_recovery_files_and_refuses_ambiguous_choices(tmp_path, capsys):
    dst, src = tmp_path / "a.gamut", tmp_path / "b.gamut"
    _part(dst, 1, "a")
    _part(src, 2, "b")
    doc = tmp_path / "rows.json"
    doc.write_text("{}")
    before = dst.read_bytes()
    for args in [(src, "--marking", "Other", "--marking-from", "destination"), (doc,), (src, src), (dst,)]:
        code, out, _ = run(capsys, "append", str(dst), *map(str, args), "--json")
        assert code == 2 and json.loads(out)["problems"]
        assert dst.read_bytes() == before
    log = tmp_path / "a.gamut.unfinished"
    log.write_bytes(b"pending")
    code, _, err = run(capsys, "append", str(dst), str(src))
    assert code == 2 and "unfinished" in err
    assert dst.read_bytes() == before and log.read_bytes() == b"pending"


def test_appending_files_that_do_not_fit_together_is_a_usage_error(tmp_path, capsys):
    a, b = str(tmp_path / "a.gamut"), str(tmp_path / "b.gamut")
    with gamut.create(a, writer="t", parameters={"x": "1"}) as s:
        s.add_runs({"x": [1.0]})
    with gamut.create(b, writer="t", parameters={"x": "1"}, scalars={"y": "1"}) as s:
        s.add_runs({"x": [2.0], "y": [3.0]})
    code, out, _ = run(capsys, "append", a, b, "--json")
    assert code == 2 and "only in the source" in json.loads(out)["problems"][0]["message"], out
    code, out, _ = run(capsys, "append", a, b, "--marking-from", "source", "--json")
    assert code == 2 and "gamut/2" in json.loads(out)["problems"][0]["message"]



def test_documents_paths_and_permissions_have_their_exit_status(tmp_path, capsys):
    p = str(tmp_path / "t.gamut")
    with gamut.create(p, writer="t", parameters={"x": "1"}) as s:
        s.add_runs({"x": [1.0]})
    (tmp_path / "runs.csv").write_text("x\n2\n")
    add = tmp_path / "add.json"
    add.write_text(json.dumps({"runs": "runs.csv"}))
    code, out, _ = run(capsys, "append", p, str(tmp_path / "none.json"), "--json")
    assert code == 1 and "cannot read" in json.loads(out)["problems"][0]["message"]
    long_number = tmp_path / "long.json"
    long_number.write_text('{"writer": ' + "1" * 5000 + "}")
    code, out, _ = run(capsys, "build", str(long_number), "-o", str(tmp_path / "n.gamut"), "--json")
    assert code == 1 and json.loads(out)["problems"], out
    code, out, _ = run(capsys, "get", str(tmp_path / "none.gamut"), "-o", p, "--json")   # output first
    assert code == 2 and "never replaced" in json.loads(out)["problems"][0]["message"]
    if os.name != "nt":                      # argv carries bytes that are not UTF-8 as surrogates on POSIX
        odd = str(tmp_path / "bad\udcff.gamut")
        code, out, _ = run(capsys, "validate", odd, "--json")
        assert code == 1 and json.loads(out)["findings"][0]["rule"] == "E1", out
    os.chmod(p, 0o444)
    try:
        if not os.access(p, os.W_OK):                                   # not as root
            code, out, _ = run(capsys, "append", p, str(add), "--json")
            assert code == 2 and json.loads(out)["problems"], out
    finally:
        os.chmod(p, 0o644)


def test_marked_files_and_documents_meet_the_append_rule(tmp_path, capsys):
    """E27 is the command's (exit 2), as E25 is; --marking states the
    result's marking for a file or a document; the notice is on stderr unless
    --no-marking-notice."""
    a, u = str(tmp_path / "a.gamut"), str(tmp_path / "u.gamut")
    for path, marking in ((a, "PLACEHOLDER-A"), (u, None)):
        with gamut.create(path, writer="t", parameters={"x": "1"}, portion_marking=marking) as s:
            s.add_runs({"x": [1.0]})
    gamut.set_marking_notice(True)
    code, out, err = run(capsys, "append", u, a, "--json")
    assert code == 2 and json.loads(out)["problems"][0]["rule"] == "E27", out
    assert "carries a portion marking" in err and "\nPLACEHOLDER-A\n" in err
    code, out, err = run(capsys, "--no-marking-notice", "info", a, "--json")
    assert code == 0 and err == "" and json.loads(out)["metadata"]["portion_marking"] == "PLACEHOLDER-A"
    code, out, err = run(capsys, "append", u, a, "--marking", "", "--json")
    assert code == 2 and "is empty" in out
    code, out, _ = run(capsys, "append", u, a, "--marking", "PLACEHOLDER-C", "--json")
    assert code == 0 and json.loads(out)["rows"] == 1
    (tmp_path / "runs.csv").write_text("x\n2\n")
    doc = tmp_path / "add.json"
    doc.write_text(json.dumps({"runs": "runs.csv", "portion_marking": "PLACEHOLDER-D"}))
    # A refused document leaves the file's bytes as they were: E27, a stated
    # marking too long to store, an empty one, and runs that do not read.
    (tmp_path / "bad.csv").write_text("x\nnot a number\n")
    bad = tmp_path / "bad.json"
    bad.write_text(json.dumps({"runs": "bad.csv"}))
    for argv, code_wanted, says in (([str(doc)], 2, "E27"),
                                    ([str(doc), "--marking", "m" * 65489], 2, "at most"),
                                    ([str(doc), "--marking", ""], 2, "is empty"),
                                    ([str(bad), "--marking", "PLACEHOLDER-E"], 1, "not a number")):
        before = open(u, "rb").read()
        code, out, _ = run(capsys, "append", u, *argv, "--json")
        assert code == code_wanted and says in out, out
        assert open(u, "rb").read() == before
    code, out, _ = run(capsys, "append", u, str(doc), "--marking", "PLACEHOLDER-D", "--json")
    assert code == 0 and json.loads(out)["rows"] == 1
    code, out, _ = run(capsys, "append", u, str(doc), "--json")      # the same marking now
    assert code == 0, out
    with gamut.open(u) as f:
        assert f.describe()["portion_marking"] == "PLACEHOLDER-D" and f.row_count == 4


def test_info_names_a_point_cloud_and_marks_the_generalisation_group(tmp_path, capsys):
    p = str(tmp_path / "cloud.gamut")
    with gamut.create(p, writer="t", mesh="shared", per="fixed", coordinates={"units": "m", "axes": 2},
                      labels={"shape": "group", "split": "split"}, fields={"p": "Pa"},
                      generalisation_group="shape") as s:
        s.set_mesh(np.stack([np.arange(1500.0), np.zeros(1500)], axis=1))
        s.add_runs({"shape": ["a", "b"], "split": ["train", "test"]}, fields={"p": np.zeros((2, 1500))})
    code, out, _ = run(capsys, "info", p)
    assert code == 0
    assert re.search(r"  meshes +mesh +m +the same in every row, 1500 points\n", out)
    assert re.search(r"  labels +shape +one per row, group: 1 a, 1 b\n", out)
    assert "  grouping  by shape for generalisation tests\n" in out
    assert re.search(r"\n +split +one per row, split: 1 train, 1 test\n", out)
    assert out.rstrip().endswith(" kB")          # thousands of bytes: kB, not KB


def test_arrays_are_built_appended_described_and_read(tmp_path, capsys):
    """An array in a build document: a column naming each run's .npy, as a
    field does; info shows it on its own line; get writes it runs x length."""
    for i in range(3):
        np.save(tmp_path / f"wall_{i}.npy", np.array([300.0 + i, 310.0, 320.0]))
    with open(tmp_path / "runs.csv", "w", newline="") as fh:
        w = csv.writer(fh)
        w.writerow(["mach", "wall", "q"])
        for i in range(3):
            w.writerow([0.5 + i / 10, f"wall_{i}.npy", float(i)])
    doc = {"writer": "t", "parameters": {"mach": "1"},
           "arrays": {"wall": {"units": "K", "length": 3, "role": "condition"}},
           "scalars": {"q": "1"}, "runs": "runs.csv"}
    (tmp_path / "doc.json").write_text(json.dumps(doc))
    out_file = str(tmp_path / "s.gamut")
    assert run(capsys, "build", str(tmp_path / "doc.json"), "-o", out_file)[0] == 0
    assert run(capsys, "append", out_file, str(tmp_path / "doc.json"))[0] == 0
    code, out, _ = run(capsys, "info", out_file)
    assert code == 0 and re.search(r" wall +K +3 per row, condition.*; values 300 to 320\n", out)
    code, out, _ = run(capsys, "info", out_file, "--json")
    entry = json.loads(out)["arrays"][0]
    assert (entry["name"], entry["role"], entry["length"], entry["range"]) == ("wall", "condition", 3, [300, 320])
    code, _, _ = run(capsys, "get", out_file, "wall", "-o", str(tmp_path / "w.csv"))
    assert code == 0
    lines = (tmp_path / "w.csv").read_text().splitlines()
    assert lines[0] == "row,wall[0],wall[1],wall[2]" and lines[2] == "1,301.0,310.0,320.0" and len(lines) == 7
    doc["arrays"]["wall"].pop("length")
    (tmp_path / "bad.json").write_text(json.dumps(doc))
    code, out, err = run(capsys, "build", str(tmp_path / "bad.json"), "-o", str(tmp_path / "b.gamut"))
    assert code != 0 and "arrays.wall.length" in out + err


HOSTILE = "a\x1b[2Jb\x9bc\u202ed\re\x07f"   # clear screen, C1 CSI, RLO, CR, BEL
RAW = "\x1b\x9b\u202e\r\x07"


def test_info_shows_a_files_text_as_the_core_shows_a_marking(tmp_path, capsys):
    """A category name is a file's free text: it cannot clear or move the
    terminal, or reorder what is shown (docs/security.md)."""
    path = tmp_path / "hostile.gamut"
    with gamut.create(str(path), writer="tests", parameters={"mach": "1"}, labels={"case": {}},
                      scalars={"cl": "1"}) as s:
        s.add_runs({"mach": [0.3], "case": [HOSTILE], "cl": [0.1]})
    code, out, _ = run(capsys, "info", str(path))
    assert code == 0
    assert re.search("case +one per row, categorical: 1 a\ufffd\\[2Jb\ufffdc\ufffdd\ne\ufffdf", out)
    assert not any(c in out for c in RAW)


def test_a_documents_problems_show_its_text_as_the_core_shows_a_marking(tmp_path, capsys):
    (tmp_path / "doc.json").write_text(json.dumps({"writer": "t", HOSTILE: 1, "runs": "runs.csv"}))
    code, _, err = run(capsys, "build", str(tmp_path / "doc.json"), "-o", str(tmp_path / "s.gamut"))
    assert code == 1
    assert "  a\ufffd[2Jb\ufffdc\ufffdd\ne\ufffdf: is not a key of a build document" in err
    assert not any(c in err for c in RAW)


def test_gamut_vtk_shows_a_tables_text_as_the_core_shows_a_marking(tmp_path, capsys):
    pytest.importorskip("pandas")
    pytest.importorskip("pyvista")
    column = HOSTILE.replace("\r", "")               # one line of a CSV header
    (tmp_path / "parameters.csv").write_text(f"file,{column}\nunits,\nrun_000.vtu,\n", encoding="utf-8")
    (tmp_path / "fields.csv").write_text("name,units\ncoordinates,m\n", encoding="utf-8")
    code = cli.vtk_main(["import", str(tmp_path), "-o", str(tmp_path / "s.gamut")])
    err = capsys.readouterr().err
    assert code == 1
    assert "column a\ufffd[2Jb\ufffdc\ufffdde\ufffdf: blank" in err
    assert not any(c in err for c in RAW)


@pytest.mark.parametrize("marking", [HOSTILE, "x\r\ny\rz", "\x01\x7f\x85\u2066\u2069\t\n", "plain"])
def test_the_command_lines_show_text_as_the_core_composes_a_marking(tmp_path, marking):
    path = tmp_path / "marked.gamut"
    with gamut.create(str(path), writer="tests", parameters={"mach": "1"}, scalars={"cl": "1"},
                      portion_marking=marking) as s:
        s.add_runs({"mach": [0.3], "cl": [0.1]})
    notices = []
    gamut.set_marking_notice(lambda p, text: notices.append(text))
    try:
        gamut.open(str(path)).close()
    finally:
        gamut.set_marking_notice(True)
    core = notices[0].split("---- portion marking ----\n", 1)[1].rsplit("\n---- end of portion marking ----", 1)[0]
    assert cli._text(marking).rstrip("\n") == core.rstrip("\n")


def _build(tmp_path, capsys, name, doc, runs, target):
    """`gamut build` (or `append`, for a file that exists) of a document and its runs' CSV:
    its exit status, and each problem as "path: message"."""
    (tmp_path / f"{name}.csv").write_text(runs, encoding="utf-8")
    (tmp_path / f"{name}.json").write_text(json.dumps({**doc, "runs": f"{name}.csv"}))
    path = str(tmp_path / f"{name}.json")
    argv = ["append", str(target), path] if target.exists() else ["build", path, "-o", str(target)]
    code, out, _ = run(capsys, *argv, "--json")
    return code, [f"{p['path']}: {p['message']}" for p in json.loads(out).get("problems", [])]


def test_an_appended_document_whose_declarations_are_not_the_files_is_refused(tmp_path, capsys):
    """0.5 rad is not stored as 0.5 degree: every difference is listed, and the file is as it was."""
    doc = {"writer": "t", "title": "first", "parameters": {"a": {"units": "degree", "role": "condition"}},
           "arrays": {"w": {"units": "K", "length": 2}},
           "labels": {"s": {"role": "status", "categories": ["converged"]}, "g": "group"},
           "scalars": {"cl": "N", "cl_std": {"units": "N", "of": "cl", "statistic": "std"}},
           "constants": {"area": [2.5, "m2"], "count": [3, "1"]}, "generalisation_group": "g"}
    np.save(tmp_path / "w.npy", np.array([1.0, 2.0]))
    target, runs = tmp_path / "s.gamut", "a,w,s,g,cl,cl_std\n10,w.npy,converged,one,1000,1\n"
    assert _build(tmp_path, capsys, "first", doc, runs, target) == (0, [])
    before = target.read_bytes()
    other = {**doc, "parameters": {"a": {"units": "rad", "role": "design"}, "b": "1"},
             "arrays": {"w": {"units": "degree_C", "length": 3}}, "labels": {"s": "categorical"},
             "scalars": {"cl": "kN", "cl_std": {"units": "N", "of": "cl", "statistic": "quantile", "q": 0.5}},
             "constants": {"area": [2.0, "ft2"], "count": [3, "1"], "span": [1, "m"]},
             "fields": {"p": "Pa"}, "generalisation_group": "s",
             "mesh": {"kind": "shared", "per": "fixed", "units": "m"}}
    code, problems = _build(tmp_path, capsys, "other", other, runs, target)
    assert code == 1 and target.read_bytes() == before
    assert problems[0].startswith('parameters.a.units: is "rad", and s.gamut has "degree"; convert the values')
    assert [p.split(": ")[0] for p in problems] == [
        "parameters.a.units", "parameters.a.role", "parameters.b", "arrays.w.units", "arrays.w.length",
        "labels.s.role", "scalars.cl.units", "scalars.cl_std.statistic", "scalars.cl_std.q", "fields.p",
        "constants.area.units", "constants.area", "constants.span", "generalisation_group",
        "mesh.kind", "mesh.per", "mesh.units"]
    # The document that built the file still adds runs to it, as one with nothing but runs does,
    # and as one whose texts, bounds and new names of a label's table are its own.
    assert _build(tmp_path, capsys, "again", doc, runs, target) == (0, [])
    assert _build(tmp_path, capsys, "bare", {}, runs, target) == (0, [])
    doc.update(title="second", labels={"s": {"role": "status", "categories": ["converged", "failed"]}},
               parameters={"a": {"units": "degree", "lower": 0, "upper": 90}})
    assert _build(tmp_path, capsys, "more", doc, runs.replace("converged", "failed"), target) == (0, [])
    with gamut.open(str(target)) as f:
        assert f.get_label("s").tolist() == ["converged"] * 3 + ["failed"]


def test_an_appended_document_on_another_mesh_is_refused(tmp_path, capsys):
    make_inputs(tmp_path)
    doc = {**cli.EXAMPLE, "mesh": dict(cli.EXAMPLE["mesh"])}
    target, runs = tmp_path / "s.gamut", (tmp_path / "runs.csv").read_text()
    assert _build(tmp_path, capsys, "a", doc, runs, target) == (0, [])
    assert _build(tmp_path, capsys, "a", doc, runs, target) == (0, [])
    mesh = dict(np.load(tmp_path / "mesh.npz"))
    for changed, says in (({"points": mesh["points"] * 2}, "its points differ"),
                          ({"zone": np.array([1, 0])}, "its zone differ"),
                          ({"connectivity": mesh["connectivity"][::-1]}, "its cells differ")):
        np.savez(tmp_path / "mesh.npz", **{**mesh, **changed})
        code, problems = _build(tmp_path, capsys, "a", doc, runs, target)
        assert code == 1 and len(problems) == 1 and says in problems[0], problems
    # A mesh label's codes are compared by the names they stand for.
    np.savez(tmp_path / "mesh.npz", **{**mesh, "zone": np.array([1, 0])})
    doc["mesh_labels"] = {"zone": {"at": "cell", "categories": ["wall", "inlet"]}}
    assert _build(tmp_path, capsys, "a", doc, runs, target) == (0, [])
    doc["mesh_labels"] = {"zone": {"at": "node", "categories": ["wall", "outlet"]}}
    doc["mesh"]["units"] = "mm"
    code, problems = _build(tmp_path, capsys, "a", doc, runs, target)
    assert code == 1
    assert [p.split(": ")[0] for p in problems] == ["mesh_labels.zone.at", "mesh.units",
                                                    "mesh_labels.zone.categories"]


def test_a_field_file_of_another_run_of_a_changing_mesh_is_refused(tmp_path, capsys):
    """Fields of a changing mesh go to the core end to end: two runs' files exchanged keep the total."""
    square = np.array([[0.0, 0], [1, 0], [1, 1], [0, 1]])
    np.save(tmp_path / "pa.npy", np.vstack([square, [[2, 2]]]))
    np.save(tmp_path / "pb.npy", square)
    np.savez(tmp_path / "ca.npz", types=np.array([9, 5], np.uint8), offsets=[0, 4, 7],
             connectivity=[0, 1, 2, 3, 1, 2, 4])
    np.savez(tmp_path / "cb.npz", types=np.array([9], np.uint8), offsets=[0, 4], connectivity=[0, 1, 2, 3])
    for name, n in (("fa", 5), ("fb", 4), ("qa", 2), ("qb", 1)):
        np.save(tmp_path / f"{name}.npy", np.arange(float(n)))
    doc = {"writer": "t", "parameters": {"a": "1"}, "fields": {"p": "Pa", "q": {"units": "Pa", "at": "cell"}},
           "mesh": {"kind": "changing", "per": "run", "units": "m", "axes": 2}}
    head = "a,p,q,points,cells\n"
    swapped = head + "1,fb.npy,qb.npy,pa.npy,ca.npz\n2,fa.npy,qa.npy,pb.npy,cb.npz\n"
    target = tmp_path / "s.gamut"
    code, problems = _build(tmp_path, capsys, "d", doc, swapped, target)
    assert code == 1 and not target.exists() and len(problems) == 4
    assert "runs line 2, column p: holds 4 values, and this run's mesh has 5 nodes" in problems
    assert "runs line 3, column q: holds 2 values, and this run's mesh has 1 cell" in problems
    good = head + "1,fa.npy,qa.npy,pa.npy,ca.npz\n2,fb.npy,qb.npy,pb.npy,cb.npz\n"
    assert _build(tmp_path, capsys, "d", doc, good, target) == (0, [])
    assert _build(tmp_path, capsys, "d", {}, swapped, target)[0] == 1

    # A mesh per group member: later runs, in the document or appended, leave the geometry blank.
    doc.update(labels={"g": "group"}, mesh={**doc["mesh"], "per": "group:g"})
    head, members = "g," + head, tmp_path / "m.gamut"
    good = head + "x,1,fa.npy,qa.npy,pa.npy,ca.npz\ny,1,fb.npy,qb.npy,pb.npy,cb.npz\nx,2,fa.npy,qa.npy,,\n"
    assert _build(tmp_path, capsys, "m", doc, good, members) == (0, [])
    assert _build(tmp_path, capsys, "m", {}, head + "y,3,fb.npy,qb.npy,,\n", members) == (0, [])
    code, problems = _build(tmp_path, capsys, "m", {}, head + "x,3,fb.npy,qa.npy,,\ny,3,fa.npy,qb.npy,,\n",
                            members)
    assert code == 1 and [p.split(":")[0] for p in problems] == ["runs line 2, column p", "runs line 3, column p"]


def test_a_name_given_twice_is_refused(tmp_path, capsys):
    doc = {"writer": "t", "parameters": {"a": "1"}, "scalars": {"cl": "1"}}
    code, problems = _build(tmp_path, capsys, "d", doc, "a,cl,cl\n1,0.1,0.9\n", tmp_path / "s.gamut")
    assert code == 1 and problems == ['runs line 1: the column "cl" is given twice']
    (tmp_path / "twice.json").write_text('{"writer": "t", "parameters": {"a": "1"}, "scalars": '
                                         '{"cl": "Pa", "cl": "kPa"}, "runs": "d.csv"}')
    code, _, err = run(capsys, "build", str(tmp_path / "twice.json"), "-o", str(tmp_path / "s.gamut"))
    assert code == 1 and "'cl' twice" in err and not (tmp_path / "s.gamut").exists()


def test_integers_in_the_runs_csv_are_kept_or_refused(tmp_path, capsys):
    big = 2**53 + 1
    doc = {"writer": "t", "parameters": {"a": "1", "n": {"units": "1", "dtype": "int64"}}, "scalars": {"y": "1"}}
    target = tmp_path / "s.gamut"
    code, problems = _build(tmp_path, capsys, "d", doc, f"a,n,y\n{big},1,2\n1,4.0,{big}\n1,,1_000\n1,{2**63},1\n",
                            target)
    assert code == 1 and [p.split(":")[0] for p in problems] == [
        "runs line 2, column a", "runs line 3, column n", "runs line 3, column y", "runs line 4, column n",
        "runs line 4, column y", "runs line 5, column n"]
    assert f"{big} is not exact as a float64" in problems[0] and "is not a whole number" in problems[1]
    # Integers a float64 equals, whatever their size, are stored as before.
    good = f"a,n,y\n{2**60},{big},100\n-0,-7,1e3\n"
    assert _build(tmp_path, capsys, "d", doc, good, target) == (0, [])
    assert _build(tmp_path, capsys, "d", {}, good, target) == (0, [])
    with gamut.open(str(target)) as f:
        assert f.get_parameter("n").tolist() == [big, -7] * 2 and f.get_parameter("n").dtype == np.int64
        assert f.get_parameter("a").tolist() == [2.0**60, 0.0] * 2 and f.get_scalar("y")[:2].tolist() == [100, 1000]


def test_a_number_float64_cannot_hold_is_refused_and_inf_kept(tmp_path, capsys):
    doc = {"writer": "t", "parameters": {"a": "1"}, "scalars": {"y": {"units": "1", "precision": "float32"}}}
    target = tmp_path / "s.gamut"
    code, problems = _build(tmp_path, capsys, "d", doc, f"a,y\n1,1e400\n-1e400,1\n{10**400},1\n", target)
    assert code == 1 and [p.split(" is ")[1] for p in problems] == ["outside float64's range"] * 3
    assert problems[0].startswith("runs line 2, column y: E4: 1e400") and \
        problems[1].startswith("runs line 3, column a: E4: -1e400")
    assert _build(tmp_path, capsys, "d", doc, "a,y\ninf,1\n1,-Infinity\n", target) == (0, [])
    with gamut.open(str(target)) as f:
        assert f.get_parameter("a").tolist() == [np.inf, 1.0] and f.get_scalar("y").tolist() == [1.0, -np.inf]

    text = '{"writer": "t", "runs": "d.csv", "parameters": {"a": "1"}, "constants": {"c": [%s, "m"]}}'
    for number, status in (("1e400", 1), (str(-10**400), 1), ("Infinity", 0)):
        (tmp_path / "c.json").write_text(text % number)
        (tmp_path / "d.csv").write_text("a\n1\n")
        code, _, err = run(capsys, "build", str(tmp_path / "c.json"), "-o", str(tmp_path / "c.gamut"))
        assert code == status and (not status or "c is " in err and "outside float64's range" in err), err


@pytest.mark.parametrize("section, spec", [
    ("labels", "bool"), ("labels", {"role": "boolean"}), ("labels", True),
    ("parameters", {"units": "1", "dtype": "bool"}), ("scalars", {"units": "1", "precision": "bool"})])
def test_a_true_or_false_value_is_said_to_be_a_label_of_two_categories(tmp_path, capsys, section, spec):
    doc = {"writer": "t", "parameters": {"a": "1"}}
    doc[section] = {**doc.get(section, {}), "ok": spec}
    target = tmp_path / "s.gamut"
    code, problems = _build(tmp_path, capsys, "d", doc, "a,ok\n1,true\n2,false\n", target)
    advice = '{"categories": ["false", "true"]}'
    assert code == 1 and len(problems) == 1 and problems[0].endswith(advice)
    doc = {"writer": "t", "parameters": {"a": "1"}, "labels": {"ok": json.loads(advice)}}
    assert _build(tmp_path, capsys, "d", doc, "a,ok\n1,true\n2,false\n", target) == (0, [])


def test_an_array_beside_a_scalar_in_a_csv_is_refused_by_its_name(tmp_path, capsys):
    p = str(tmp_path / "a.gamut")
    with gamut.create(p, writer="t", arrays={"wall": {"units": "K", "length": 2}}, scalars={"y": "1"}) as s:
        s.add_run({"wall": [1.0, 2.0], "y": 3.0})
    code, _, err = run(capsys, "get", p, "y", "wall", "-o", str(tmp_path / "o.csv"))
    assert code == 2 and "wall has many values per row" in err and "field" not in err


def test_int64_values_reach_the_outputs_exactly(tmp_path, capsys):
    p, big = str(tmp_path / "i.gamut"), 2**53 + 1
    with gamut.create(p, writer="t", parameters={"a": "1"}, constants={"seed": (big, "1")},
                      arrays={"ids": {"units": "1", "length": 2, "dtype": "int64"}}) as s:
        s.add_run({"a": 1.0, "ids": [big, 7]})
    assert run(capsys, "get", p, "ids", "-o", str(tmp_path / "i.csv"))[0] == 0
    assert (tmp_path / "i.csv").read_text().splitlines() == ["row,ids[0],ids[1]", f"0,{big},7"]
    assert run(capsys, "get", p, "seed", "-o", str(tmp_path / "c.npy"))[0] == 0
    assert int(np.load(tmp_path / "c.npy")) == big


def test_a_problem_names_its_line_and_a_blank_label_stays_blank(tmp_path, capsys):
    doc = {"writer": "t", "parameters": {"a": "1"}, "labels": {"s": "categorical"}}
    target = tmp_path / "s.gamut"
    code, problems = _build(tmp_path, capsys, "d", doc, "a,s\n1,x\n\n\nz,y\n", target)
    # The lines are an editor's, blank ones counted.
    assert code == 1 and [p.split(":")[0] for p in problems] == ["runs line 5, column a"]
    assert _build(tmp_path, capsys, "d", doc, "a,s\n1,x\n2,\n", target) == (0, [])
    with gamut.open(str(target)) as f:
        assert f.get_label("s").tolist() == ["x", ""]


def test_parameters_named_points_and_cells_are_numbers(tmp_path, capsys):
    """A mesh-convergence study names its parameter after what it counts."""
    doc = {"writer": "t", "parameters": {"cells": "1", "points": "1"}}
    target = tmp_path / "s.gamut"
    assert _build(tmp_path, capsys, "d", doc, "cells,points\n1000,1331\n", target) == (0, [])
    with gamut.open(str(target)) as f:
        assert f.get_parameter("cells").tolist() == [1000] and f.get_parameter("points").tolist() == [1331]


def test_a_shared_mesh_that_moves_needs_its_node_count(tmp_path, capsys):
    make_inputs(tmp_path, n_runs=1)
    z = dict(np.load(tmp_path / "mesh.npz"))
    np.save(tmp_path / "x.npy", z.pop("points"))
    np.savez(tmp_path / "mesh.npz", **z)
    doc = {"writer": "t", "parameters": {"a": "1"}, "fields": {"p": "Pa"},
           "mesh": {"kind": "shared", "per": "run", "units": "m", "file": "mesh.npz"}}
    runs, target = "a,p,points\n1,p_0.npy,x.npy\n", tmp_path / "s.gamut"
    code, problems = _build(tmp_path, capsys, "d", doc, runs, target)
    assert code == 1 and "holds no n_nodes" in problems[0]
    np.savez(tmp_path / "mesh.npz", n_nodes=6, **z)
    assert _build(tmp_path, capsys, "d", doc, runs, target) == (0, [])
    assert _build(tmp_path, capsys, "d", doc, runs, target) == (0, [])


def test_what_belongs_to_the_mesh_is_not_paired_with_runs_and_a_zone_chooses_it(tmp_path, capsys):
    """As many nodes as runs do not make node k's zone run k's."""
    p = str(tmp_path / "s.gamut")
    square = np.array([[0.0, 0], [1, 0], [1, 1], [0, 1]])
    with gamut.create(p, writer="t", parameters={"a": "1"}, fields={"p": "Pa"},
                      mesh_labels={"side": {"at": "node", "categories": ["l", "r"]}, "part": {"at": "cell"}},
                      mesh="shared", per="fixed", coordinates={"units": "m", "axes": 2}) as s:
        s.set_mesh(square, (np.array([9], np.uint8), [0, 4], [0, 1, 2, 3]), {"side": [0, 1, 1, 0], "part": [3]})
        s.add_runs({"a": [1.0, 2, 3, 4]}, fields={"p": np.arange(16.0).reshape(4, 4)})
    for names in (["a", "side"], ["side"], ["coordinates"]):
        code, out, _ = run(capsys, "get", p, *names, "-o", str(tmp_path / "x.csv"), "--json")
        assert code == 2 and "not one per row" in out, out
        assert not (tmp_path / "x.csv").exists()
    npz = str(tmp_path / "z.npz")
    assert run(capsys, "get", p, "coordinates", "side", "p", "a", "--zone", "side=r", "-o", npz)[0] == 0
    z = np.load(npz)
    assert z["coordinates"].tolist() == [[1, 0], [1, 1]] and z["side"].tolist() == [1, 1]
    assert z["p"][0].tolist() == [1, 2] and z["a"].tolist() == [1, 2, 3, 4]
    for name in ("coordinates", "side"):
        code, out, _ = run(capsys, "get", p, name, "--zone", "part=3", "-o", str(tmp_path / "y.npy"), "--json")
        assert code == 2 and "choose a zone at nodes" in out


def test_an_empty_condition_or_zone_is_a_usage_error_not_every_run(tmp_path, capsys):
    m = str(tmp_path / "m.gamut")
    _zoned(m)
    for argv in (["q", "--where", ""], ["q", "--zone", ""], ["--where", ""]):
        out = tmp_path / ("x.gamut" if argv[0] != "q" else "x.csv")
        code, _, err = run(capsys, "get", m, *argv, "-o", str(out))
        assert code == 2 and err.startswith("error: ") and not out.exists(), (argv, err)


def test_a_condition_on_a_name_the_table_lacks_is_the_arguments_mistake(tmp_path, capsys):
    p = str(tmp_path / "s.gamut")
    with gamut.create(p, writer="t", parameters={"a": "1"}, labels={"s": "categorical"}) as s:
        s.add_run({"a": 1.0, "s": "x"})
    code, out, _ = run(capsys, "get", p, "a", "--where", "s == typo", "-o", str(tmp_path / "x.csv"), "--json")
    assert code == 2 and json.loads(out)["problems"][0]["rule"] == "E9"


def test_tables_are_utf_8_whatever_the_machines_encoding(tmp_path):
    """Read with or without the mark Excel writes, and written, where the locale is not UTF-8."""
    (tmp_path / "runs.csv").write_text("a,place\n1,Z\u00fcrich\n2,\u6771\u4eac\n", encoding="utf-8-sig")
    (tmp_path / "doc.json").write_text(json.dumps({"writer": "t", "parameters": {"a": "1"},
                                                   "labels": {"place": "categorical"}, "runs": "runs.csv"}),
                                       encoding="utf-8-sig")
    env = {**os.environ, "PYTHONUTF8": "0", "PYTHONCOERCECLOCALE": "0", "LC_ALL": "C"}
    for argv in (["build", "doc.json", "-o", "s.gamut"], ["get", "s.gamut", "place", "-o", "o.csv"]):
        done = subprocess.run([sys.executable, "-m", "gamut", *argv], capture_output=True, text=True,
                              cwd=tmp_path, env=env)
        assert done.returncode == 0, done.stderr
    with gamut.open(str(tmp_path / "s.gamut")) as f:
        assert f.get_label("place").tolist() == ["Z\u00fcrich", "\u6771\u4eac"]
    assert (tmp_path / "o.csv").read_text(encoding="utf-8").splitlines() == \
        ["row,place", "0,Z\u00fcrich", "1,\u6771\u4eac"]
    (tmp_path / "runs.csv").write_bytes("a,place\n1,Z\u00fcrich\n".encode("cp1252"))
    done = subprocess.run([sys.executable, "-m", "gamut", "build", "doc.json", "-o", "t.gamut"],
                          capture_output=True, text=True, cwd=tmp_path, env=env)
    assert done.returncode == 1 and "runs.csv is not UTF-8 text" in done.stderr


@pytest.mark.parametrize("encoding", ["utf-16", "utf-16-be", "utf-8-sig"])
def test_a_document_and_its_runs_as_windows_powershell_writes_them(tmp_path, capsys, encoding):
    mark = "\ufeff" if encoding == "utf-16-be" else ""
    (tmp_path / "runs.csv").write_bytes((mark + "a,place\r\n1,Z\u00fcrich\r\n").encode(encoding))
    doc = {"writer": "t", "parameters": {"a": "1"}, "labels": {"place": "categorical"}, "runs": "runs.csv"}
    (tmp_path / "d.json").write_bytes((mark + json.dumps(doc, indent=1).replace("\n", "\r\n")).encode(encoding))
    p = str(tmp_path / "s.gamut")
    code, _, err = run(capsys, "build", str(tmp_path / "d.json"), "-o", p)
    assert code == 0, err
    with gamut.open(p) as s:
        assert s.get_label("place").tolist() == ["Z\u00fcrich"]


@pytest.mark.parametrize("pattern", ["parts/*.gamut", "parts/part_[01].gamut"])
def test_append_takes_the_files_a_wildcard_names(tmp_path, capsys, monkeypatch, pattern):
    """The guide's own command: the shells of Windows hand the pattern over as it is."""
    (tmp_path / "parts").mkdir()
    for name, values in (("study", [9.0]), ("parts/part_1", [1.0, 2.0]), ("parts/part_0", [0.0])):
        with gamut.create(str(tmp_path / f"{name}.gamut"), writer="t", parameters={"a": "1"}) as s:
            s.add_runs({"a": values})
    monkeypatch.chdir(tmp_path)
    monkeypatch.setattr(os, "name", "nt")
    code, out, err = run(capsys, "append", "study.gamut", pattern.replace("/", os.sep))
    assert code == 0 and "appended 3 runs from 2 files to" in out, err
    with gamut.open("study.gamut") as s:
        assert s.get_parameter("a").tolist() == [9.0, 0.0, 1.0, 2.0]      # in the order of their names
    code, _, err = run(capsys, "append", "study.gamut", "other/*.gamut")
    assert code == 1 and 'there is no file "other/*.gamut"' in err


@pytest.mark.parametrize("closed", [False, True])
def test_an_output_open_in_another_program_is_waited_for_and_named(tmp_path, capsys, monkeypatch, closed):
    """A table open in Excel, which the refusal called by the temporary file's name; or one
    that a virus scanner looks at, and closes."""
    m, out = str(tmp_path / "m.gamut"), tmp_path / "table.csv"
    _zoned(m)
    out.write_text("old")
    other, waits, replace = open(out), [], os.replace

    def wait(seconds):
        waits.append(seconds)
        if closed:
            other.close()

    def refused(src, dst):                        # as Windows does while the file is open
        if not other.closed:
            raise PermissionError(errno.EACCES, "Access is denied", src, None, dst)
        replace(src, dst)

    if os.name != "nt":
        monkeypatch.setattr(os, "name", "nt")
        monkeypatch.setattr(os, "replace", refused)
    monkeypatch.setattr(cli.time, "sleep", wait)
    with other:
        code, _, err = run(capsys, "get", m, "x", "-o", str(out), "--force")
    if closed:
        assert code == 0 and len(waits) == 1 and out.read_text().startswith("row,x"), err
    else:
        assert code == 2 and f"{out} is open in another program" in err and sum(waits) == pytest.approx(5)
        assert out.read_text() == "old"
    assert sorted(os.listdir(tmp_path)) == ["m.gamut", "table.csv"]


def test_a_new_output_a_virus_scanner_looks_at_is_waited_for(tmp_path, capsys, monkeypatch):
    m, out = str(tmp_path / "m.gamut"), tmp_path / "table.csv"
    _zoned(m)
    waits, replace = [], os.replace

    def refused(src, dst):                        # the new file itself is open for a moment
        if not waits:
            raise PermissionError(errno.EACCES, "The process cannot access the file", src, None, dst)
        replace(src, dst)

    monkeypatch.setattr(os, "name", "nt")
    monkeypatch.setattr(os, "replace", refused)
    monkeypatch.setattr(cli.time, "sleep", waits.append)
    assert run(capsys, "get", m, "x", "-o", str(out))[0] == 0
    assert len(waits) == 1 and out.read_text().startswith("row,x")


def test_an_output_that_cannot_be_written_is_named_as_given(tmp_path, capsys, monkeypatch):
    m = str(tmp_path / "m.gamut")
    _zoned(m)
    out = str(tmp_path / "none" / "x.csv")
    code, _, err = run(capsys, "get", m, "x", "-o", out)
    assert code == 2 and err.startswith(f"error: {out}: ")

    def full(*_):
        raise OSError("400 requested and 0 written")          # NumPy's, on a full disk
    monkeypatch.setattr(cli, "_write", full)
    out = str(tmp_path / "x.npy")
    code, _, err = run(capsys, "get", m, "x", "-o", out)
    assert code == 2 and err == (f"error: {out}: not written whole, no space left on the device? "
                                 "(400 requested and 0 written)\n")


@pytest.mark.skipif(os.name == "nt", reason="POSIX permissions and links")
def test_an_output_has_the_permissions_of_a_new_file_or_the_one_it_replaces(tmp_path, capsys):
    m, out = str(tmp_path / "m.gamut"), tmp_path / "x.csv"
    _zoned(m)
    before = os.umask(0o027)
    try:
        assert run(capsys, "get", m, "x", "-o", str(out))[0] == 0
    finally:
        os.umask(before)
    assert out.stat().st_mode & 0o777 == 0o640
    out.chmod(0o664)
    link = tmp_path / "link.csv"
    link.symlink_to(out)
    out.write_text("old")
    assert run(capsys, "get", m, "x", "-o", str(link), "--force")[0] == 0
    assert link.is_symlink() and out.read_text().startswith("row,x") and out.stat().st_mode & 0o777 == 0o664


def _campaign(folder, files):
    folder.mkdir()
    np.savez(folder / "m.npz", points=np.zeros((4, 3)))
    np.save(folder / "four.npy", np.zeros(4))
    np.save(folder / "five.npy", np.zeros(5))
    (folder / "r.csv").write_text("x,p\n" + "".join(f"{i},{f}\n" for i, f in enumerate(files)))
    doc = {"writer": "t", "mesh": {"kind": "shared", "per": "fixed", "units": "m", "file": "m.npz"},
           "parameters": {"x": "1"}, "fields": {"p": "Pa"}, "runs": "r.csv"}
    (folder / "d.json").write_text(json.dumps(doc))
    return str(folder / "d.json")


def test_the_run_whose_field_file_is_wrong_is_named(tmp_path, capsys):
    doc = _campaign(tmp_path / "length", ["four.npy", "four.npy", "five.npy"])
    code, out, err = run(capsys, "build", doc, "-o", str(tmp_path / "s.gamut"))
    assert code == 1 and "runs line 4, column p" in out + err and "holds 5 values" in out + err
    doc = _campaign(tmp_path / "blank", ["four.npy", ""])
    code, out, err = run(capsys, "build", doc, "-o", str(tmp_path / "s.gamut"))
    assert code == 1 and "runs line 3, column p: names no file" in out + err


def test_a_text_column_nobody_declared_is_said_to_be(tmp_path, capsys):
    make_inputs(tmp_path)
    (tmp_path / "r.csv").write_text("x,remark\n1,hello\n")
    (tmp_path / "d.json").write_text(json.dumps({"writer": "t", "parameters": {"x": "1"}, "runs": "r.csv"}))
    code, out, err = run(capsys, "build", str(tmp_path / "d.json"), "-o", str(tmp_path / "s.gamut"))
    assert code == 1 and "1 problem:\n  runs column remark: the document does not declare it" in out + err
    p = str(tmp_path / "p.gamut")
    with gamut.create(p, writer="t", parameters={"x": "1"}) as s:
        s.add_run({"x": 1.0})
    (tmp_path / "d.json").write_text(json.dumps({"runs": "r.csv"}))
    code, out, err = run(capsys, "append", p, str(tmp_path / "d.json"))
    assert code == 1 and "1 problem:\n  runs column remark: p.gamut has no column of this name" in out + err


@pytest.mark.skipif(sys.platform == "win32", reason="sends SIGINT")
@pytest.mark.parametrize("command", ["append", "get"])
def test_an_interrupted_command_leaves_no_runs_and_no_file(tmp_path, command):
    """The core works on a while when Ctrl-C comes, and Python raises it only afterwards."""
    p, q, out = (str(tmp_path / f"{x}.gamut") for x in "pqo")
    for path in (p, q):
        with gamut.create(path, writer="t", parameters={"a": {"units": "1"}}) as s:
            s.add_runs({"a": np.arange(3.0)})
    args = ["append", p, q] if command == "append" else ["get", p, "-o", out]
    script = f"""
import os, signal, sys
from gamut import cli, _files
done = _files.call
def interrupted(*args):
    if args[0] == "gamut_append_files_with":
        os.kill(os.getpid(), signal.SIGINT)
    done(*args)
    if args[0] == "gamut_extract":
        os.kill(os.getpid(), signal.SIGINT)
_files.call = interrupted
sys.argv[1:] = {args!r}
sys.exit(cli.main())
"""
    done = subprocess.run([sys.executable, "-c", script], capture_output=True, text=True, env=dict(os.environ))
    assert done.returncode in (-2, 130) and "Traceback" not in done.stderr, done.stderr
    assert not os.path.exists(out)
    with gamut.open(p) as r:
        assert r.row_count == 3


@pytest.mark.skipif(sys.platform == "win32", reason="sends signals")
@pytest.mark.parametrize("name", ["SIGTERM", "SIGINT"])
def test_a_long_extraction_ends_at_once_and_leaves_nothing(tmp_path, name):
    """It went on to its end, and a job killed meanwhile left part of a file."""
    p, out = str(tmp_path / "p.gamut"), str(tmp_path / "out.gamut")
    with gamut.create(p, writer="t", parameters={"a": {"units": "1"}}) as s:
        s.add_runs({"a": np.arange(3.0)})
    script = f"""
import atexit, ctypes, os, signal, sys, threading
from gamut import cli
atexit.register(print, "ended around the thread", file=sys.stderr)     # HDF5 closes under it: a crash
def long(src, dst, rows):
    open(dst, "wb").close()
    threading.Timer(0.2, os.kill, (os.getpid(), signal.{name})).start()
    ctypes.CDLL(None).sleep(60)                   # one call, as the core's is
cli.gamut_extract = long
sys.argv[1:] = ["get", {p!r}, "-o", {out!r}]
sys.exit(cli.main())
"""
    began = time.monotonic()
    done = subprocess.run([sys.executable, "-c", script], capture_output=True, text=True, env=dict(os.environ))
    assert time.monotonic() - began < 30
    assert done.returncode == (-signal.SIGTERM if name == "SIGTERM" else 130), done.stderr
    assert done.stderr == ("" if name == "SIGTERM" else "interrupted\n") and os.listdir(tmp_path) == ["p.gamut"]


@pytest.mark.skipif(sys.platform == "win32", reason="sends signals")
@pytest.mark.parametrize("name", ["SIGTERM", "SIGINT"])
@pytest.mark.parametrize("ext", ["csv", "npy", "npz"])
def test_an_output_in_the_making_is_not_taken_for_one(tmp_path, name, ext):
    """A program that reads every *.csv read half a table, which a stopped job left for good."""
    p, out = str(tmp_path / "p.gamut"), str(tmp_path / f"out.{ext}")
    with gamut.create(p, writer="t", parameters={"a": {"units": "1"}}) as s:
        s.add_runs({"a": np.arange(3.0)})
    script = f"""
import os, pathlib, signal, sys
from gamut import cli
write = cli._write
def stopped(path, *args):
    write(path, *args)
    folder = pathlib.Path({str(tmp_path)!r})
    print(sorted(x.name for x in folder.iterdir()), list(folder.glob("*.{ext}")), flush=True)
    os.kill(os.getpid(), signal.{name})
cli._write = stopped
sys.argv[1:] = ["get", {p!r}, "a", "-o", {out!r}]
sys.exit(cli.main())
"""
    done = subprocess.run([sys.executable, "-c", script], capture_output=True, text=True, env=dict(os.environ))
    assert done.returncode == (-signal.SIGTERM if name == "SIGTERM" else 130), done.stderr
    assert f"['.out.{ext}." in done.stdout and done.stdout.endswith(" []\n"), done.stdout
    assert os.listdir(tmp_path) == ["p.gamut"]


def test_info_gives_ranges_with_the_digits_they_have(tmp_path, capsys):
    p, m = str(tmp_path / "p.gamut"), str(tmp_path / "m.gamut")
    whole = {"units": "1", "dtype": "int64"}
    with gamut.create(p, writer="t", parameters={"seed": whole, "id": whole, "p": "Pa", "t": "s", "a": "1"},
                      arrays={"w": {**whole, "length": 2}}, scalars={
                          "y": "1", "y_hi": {"units": "1", "of": "y", "statistic": "quantile", "q": 0.99999999}}) as s:
        s.add_runs({"seed": [20260101, 20260131], "id": [2**53 + 1, 2**53 + 3], "p": [101325.6] * 2,
                    "t": [1735084801.25, 1735084900], "a": [0.1 + 0.2, 1e-7], "w": [[2**53 + 1, 0], [1, 2]],
                    "y": [1.0, 2.0], "y_hi": [1.0, 2.0]})
    _, out, _ = run(capsys, "info", p)
    for name, shown in (("seed", "20260101 to 20260131"), ("id", "9007199254740993 to 9007199254740995"),
                        ("p", "101325.6"), ("t", "1735084801.25 to 1735084900"), ("a", "1e-07 to 0.3"),
                        ("w", "0 to 9007199254740993")):
        assert re.search(rf" {name} .*; values {re.escape(shown)}\n", out), (name, out)
    assert "quantile 0.99999999 of y" in out
    doc = json.loads(run(capsys, "info", p, "--json")[1])
    ranges = {x["name"]: x["range"] for x in doc["parameters"] + doc["arrays"]}
    assert ranges["id"] == [2**53 + 1, 2**53 + 3] and ranges["w"] == [0, 2**53 + 1]
    assert ranges["a"] == [1e-7, 0.1 + 0.2] and ranges["t"] == [1735084801.25, 1735084900.0]

    with gamut.create_model(m, writer="t", parameters={"x": {"units": "K", "lower": 299.99999, "upper": 300.0000001},
                                                       "n": {**whole, "lower": 2, "upper": 20260131}},
                            scalars={"y": {"units": "1", "model": "m", "output": "y"}}) as f:
        f.add_model("m", Stored("t.data", {"k": 1}), ["x", "n"])
    _, out, _ = run(capsys, "info", m)
    assert re.search(r"x +K +one per row, design from 299.99999 to 300.0000001\n", out)
    assert re.search(r"n +1 +one per row, design from 2 to 20260131, int64\n", out)


def test_names_may_stand_on_both_sides_of_an_option(tmp_path, capsys):
    p = str(tmp_path / "p.gamut")
    with gamut.create(p, writer="t", parameters={"a": "1", "b": "1"}) as s:
        s.add_run({"a": 1.0, "b": 2.0})
    out = ["-o", str(tmp_path / "x.csv")]
    assert run(capsys, "get", p, "a", "--where", "a > 0", "b", *out)[0] == 0
    code, said, _ = run(capsys, "get", p, "a", "--rows", "0", "b", "--json", "--force", *out)
    assert code == 0 and json.loads(said)["names"] == ["a", "b"]
    with pytest.raises(SystemExit):
        cli.main(["get", p, "a", "--nowhere", *out])
    assert "unrecognized arguments: --nowhere\n" in capsys.readouterr().err
    assert run(capsys, "get", p, "--where", "a > 0", "a", "b", "--force", *out)[0] == 0


def test_an_output_may_have_the_longest_name(tmp_path, capsys):
    p, out = str(tmp_path / "p.gamut"), tmp_path / f"{'n' * 251}.csv"
    with gamut.create(p, writer="t", parameters={"a": {"units": "1"}}) as s:
        s.add_run({"a": 1.0})
    try:
        out.write_text("")
    except OSError:
        pytest.skip("this disk takes no name of 255 characters")
    assert run(capsys, "get", p, "a", "-o", str(out), "--force")[0] == 0
    assert out.read_text().splitlines() == ["row,a", "0,1.0"]


@pytest.mark.skipif(sys.platform == "win32", reason="sends SIGINT")
@pytest.mark.parametrize("ignored", [False, True])
def test_an_interrupted_append_of_a_document_adds_no_runs(tmp_path, ignored):
    """A script's background job, which ignores Ctrl-C, finishes all the same."""
    p = str(tmp_path / "p.gamut")
    with gamut.create(p, writer="t", parameters={"a": {"units": "1"}}) as s:
        s.add_run({"a": 1.0})
    (tmp_path / "r.csv").write_text("a\n2\n3\n")
    (tmp_path / "d.json").write_text(json.dumps({"runs": "r.csv"}))
    script = f"""
import os, signal, sys
if {ignored}:
    signal.signal(signal.SIGINT, signal.SIG_IGN)
from gamut import cli, _study
done = _study.call
def interrupted(name, *args, **kw):
    done(name, *args, **kw)
    if name == "gamut_batch_commit":
        os.kill(os.getpid(), signal.SIGINT)
_study.call = interrupted
sys.argv[1:] = ["append", {p!r}, {str(tmp_path / "d.json")!r}]
sys.exit(cli.main())
"""
    done = subprocess.run([sys.executable, "-c", script], capture_output=True, text=True, env=dict(os.environ))
    with gamut.open(p) as r:
        assert (done.returncode, r.row_count) == ((0, 3) if ignored else (-2, 1)), done.stderr


@pytest.mark.skipif(sys.platform == "win32", reason="sends SIGINT")
def test_an_interrupted_append_leaves_the_program_that_called_it(tmp_path):
    """Its interrupt ended a notebook's whole process."""
    p, q = str(tmp_path / "p.gamut"), str(tmp_path / "q.gamut")
    for path in (p, q):
        with gamut.create(path, writer="t", parameters={"a": {"units": "1"}}) as s:
            s.add_run({"a": 1.0})
    script = f"""
import os, signal
from gamut import cli, _files
done = _files.call
def interrupted(*args):
    done(*args)
    os.kill(os.getpid(), signal.SIGINT)
_files.call = interrupted
print("status", cli.main(["append", {p!r}, {q!r}]))
"""
    done = subprocess.run([sys.executable, "-c", script], capture_output=True, text=True, env=dict(os.environ))
    assert done.returncode == 0 and "status 130" in done.stdout, done.stderr
    assert "1 rows were already added" in done.stderr


def test_an_interrupted_append_of_a_document_says_the_runs_were_added(tmp_path, capsys, monkeypatch):
    p = str(tmp_path / "p.gamut")
    with gamut.create(p, writer="t", parameters={"a": {"units": "1"}}) as s:
        s.add_run({"a": 1.0})
    (tmp_path / "r.csv").write_text("a\n2\n3\n")
    (tmp_path / "d.json").write_text(json.dumps({"runs": "r.csv"}))
    call = _study.call

    def interrupted(moment):                      # as Python does with a Ctrl-C while the core works
        def work(name, *args, **kw):
            call(name, *args, **kw)
            if name == moment:
                raise KeyboardInterrupt
        return work

    for moment, runs in (("gamut_batch_begin", 1), ("gamut_batch_commit", 3)):
        monkeypatch.setattr(_study, "call", interrupted(moment))
        code, _, err = run(capsys, "append", p, str(tmp_path / "d.json"))
        monkeypatch.setattr(_study, "call", call)
        with gamut.open(p) as r:
            assert (code, r.row_count) == (130, runs)
        assert ("2 rows were already added" in err) is (runs == 3) and err.count("already") <= 1, err

    # A build leaves no file, so it does not say that the file has the runs.
    (tmp_path / "d.json").write_text(json.dumps({"writer": "t", "parameters": {"a": {"units": "1", "role": "design"}}, "runs": "r.csv"}))
    monkeypatch.setattr(_study, "call", interrupted("gamut_batch_commit"))
    code, _, err = run(capsys, "build", str(tmp_path / "d.json"), "-o", str(tmp_path / "new.gamut"))
    assert code == 130 and err.strip() == "interrupted" and not (tmp_path / "new.gamut").exists()


def test_a_report_goes_to_any_object_that_can_be_written_to(tmp_path, monkeypatch, capsys):
    p = str(tmp_path / "p.gamut")
    with gamut.create(p, writer="t", parameters={"a": "1"}) as s:
        s.add_run({"a": 1.0})

    class Writes:
        text = ""

        def write(self, text):
            self.text += text

    class Refuses:
        def write(self, text):
            raise OSError(28, "No space left on device")

    monkeypatch.setattr(sys, "stdout", Writes())
    assert cli.main(["info", p]) == 0 and "  rows      1, ID 0\n" in sys.stdout.text
    monkeypatch.setattr(sys, "stdout", Refuses())
    with pytest.raises(SystemExit):
        cli.main(["info", p])
    assert "cannot write to the standard output: No space left" in capsys.readouterr().err


@pytest.mark.skipif(not os.path.exists("/dev/full"), reason="needs /dev/full")
def test_output_that_cannot_be_written_does_not_undo_what_was_done(tmp_path):
    """The append exited 120 with its runs added, so a script would add them again."""
    p, q = str(tmp_path / "p.gamut"), str(tmp_path / "q.gamut")
    for path in (p, q):
        with gamut.create(path, writer="t", parameters={"a": {"units": "1"}}) as s:
            s.add_run({"a": 1.0})
    with open("/dev/full", "w") as full:
        for args, code in ((["append", p, q], 0), (["append", p, q, "--json"], 0), (["info", p], 1)):
            done = subprocess.run([sys.executable, "-m", "gamut.cli", *args], stdout=full,
                                  stderr=subprocess.PIPE, text=True, env=dict(os.environ))
            assert done.returncode == code and "cannot write to the standard output" in done.stderr
            assert "Traceback" not in done.stderr
    with gamut.open(p) as r:
        assert r.row_count == 3


def test_info_names_what_a_smaller_file_still_holds(tmp_path, capsys):
    p, part = str(tmp_path / "p.gamut"), str(tmp_path / "part.gamut")
    with gamut.create(p, writer="t", parameters={"a": "1"}, scalars={"y": "1"},
                      labels={"customer": "categorical"}) as s:
        s.notes["contact"] = "Beta Ltd"
        s.set_private("deck", b"x")
        s.add_runs({"a": [1.0, 2.0], "y": np.array([1.0, 2.0], "f4"), "customer": ["Alpha", "Beta Ltd"]})
    assert run(capsys, "get", p, "--where", "customer == Alpha", "-o", part)[0] == 0
    out = run(capsys, "info", part)[1]
    assert re.search(r"customer +one per row, categorical: 1 Alpha; without rows: Beta Ltd\n", out)
    assert "  notes     contact: Beta Ltd\n" in out and "  private   deck\n" in out and re.search(r"y +1 +one per row, float32\n", out)
    doc = json.loads(run(capsys, "info", part, "--json")[1])
    assert doc["notes"] == {"contact": "Beta Ltd"} and doc["private_records"] == ["deck"]


def test_info_cuts_a_long_list_of_names_without_runs(tmp_path, capsys):
    p = str(tmp_path / "p.gamut")
    with gamut.create(p, writer="t", parameters={"a": "1"},
                      labels={"c": {"role": "categorical", "categories": [f"n{i}" for i in range(9)]}}) as s:
        s.add_run({"a": 1.0, "c": "n0"})
    assert re.search(r"c +one per row, categorical: 1 n0; without rows: n1, n2, n3, n4, n5, n6 and 2 more\n",
                     run(capsys, "info", p)[1])


@pytest.mark.parametrize("out", ["o.csv", "o.gamut"])
def test_a_condition_no_run_meets_is_said_on_stderr(tmp_path, capsys, out):
    p, out = str(tmp_path / "p.gamut"), str(tmp_path / out)
    with gamut.create(p, writer="t", parameters={"mach": "1"}) as s:
        s.add_runs({"mach": np.arange(0.5, 0.95, 0.1)})        # 0.7999999999999999
    names = ["mach"] if out.endswith(".csv") else []
    code, _, err = run(capsys, "get", p, *names, "--where", "mach == 0.8", "-o", out)
    assert code == 0 and err == "note: no run meets the condition mach == 0.8\n"
    os.remove(out)
    code, said, err = run(capsys, "get", p, *names, "--where", "mach == 0.8", "-o", out, "--json")
    assert code == 0 and err == "" and json.loads(said)["rows"] == 0
    os.remove(out)
    assert run(capsys, "get", p, *names, "--where", "mach > 0.79", "-o", out)[2] == ""


def test_append_names_what_differs_with_both_values(tmp_path, capsys):
    p, q = str(tmp_path / "p.gamut"), str(tmp_path / "q.gamut")
    for path, units in ((p, "m/s"), (q, "m s-1")):
        with gamut.create(path, writer="t", parameters={"a": "1"}, scalars={"u": units}) as s:
            s.add_run({"a": 1.0, "u": 2.0})
    code, out, err = run(capsys, "append", p, q)
    assert code == 2 and 'the units of u (the destination\'s is "m/s", the source\'s "m s-1")' in out + err


def test_the_row_column_of_a_written_csv_is_explained(tmp_path, capsys):
    p = str(tmp_path / "p.gamut")
    with gamut.create(p, writer="t", parameters={"a": "1"}) as s:
        s.add_run({"a": 1.0})
    assert run(capsys, "get", p, "a", "-o", str(tmp_path / "r.csv"))[0] == 0
    (tmp_path / "d.json").write_text(json.dumps({"runs": "r.csv"}))
    code, out, err = run(capsys, "append", p, str(tmp_path / "d.json"))
    assert code == 1 and "column row" in out + err and "leave it out" in out + err


def test_append_takes_a_study_file_whatever_its_suffix(tmp_path, capsys):
    dst, src, other = str(tmp_path / "a.gamut"), str(tmp_path / "b.nc"), str(tmp_path / "c.dat")
    for path in (dst, src, other):
        with gamut.create(path, writer="t", parameters={"x": "m"}) as s:
            s.add_run({"x": 1.0})
    assert run(capsys, "append", dst, src)[:2] == (0, f"appended 1 run from {src} to {dst}\n")
    assert run(capsys, "append", dst, src, other)[0] == 0
    with gamut.open(dst) as f:
        assert f.row_count == 4
    # A gamut/2 study is named as one, not as bad JSON.
    with gamut.exchange.new_study() as study:
        study.create(str(tmp_path / "two.nc"))
    code, _, err = run(capsys, "append", dst, str(tmp_path / "two.nc"))
    assert code == 1 and "gamut/2" in err and "JSON" not in err
    # A damaged study keeps its own refusal, and a document is still one.
    (tmp_path / "bad.gamut").write_bytes(b"\0" * 64)
    code, _, err = run(capsys, "append", dst, str(tmp_path / "bad.gamut"))
    assert code == 1 and "HDF5" in err and "JSON" not in err
    (tmp_path / "doc.json").write_text("{")
    code, _, err = run(capsys, "append", dst, str(tmp_path / "doc.json"))
    assert code == 1 and "is not JSON at line 1" in err


def test_a_document_that_does_not_say_what_is_built(tmp_path, capsys):
    (tmp_path / "r.csv").write_text("a,b,c\n1,2,3\n")
    (tmp_path / "d.json").write_text(json.dumps({
        "writer": "t", "parameters": {"a": "1", "b": {"units": "1"}, "c": {"units": "1", "role": "condition"}}, "runs": "r.csv"}))
    code, _, err = run(capsys, "build", str(tmp_path / "d.json"), "-o", str(tmp_path / "s.gamut"))
    assert code == 0 and 'note: a, b: no role is given, so it is "design"' in err


def test_appending_a_document_says_what_the_file_does_not_take(tmp_path, capsys):
    (tmp_path / "r.csv").write_text("a,cl\n1,2\n")
    doc = {"writer": "t", "parameters": {"a": {"units": "1", "role": "design"}}, "scalars": {"cl": "1"}, "runs": "r.csv"}
    p, d = str(tmp_path / "s.gamut"), tmp_path / "d.json"
    d.write_text(json.dumps({**doc, "title": "first", "source": "A"}))
    assert run(capsys, "build", str(d), "-o", p)[0] == 0
    d.write_text(json.dumps({**doc, "title": "second", "source": "B"}))
    code, _, err = run(capsys, "append", p, str(d))
    assert code == 0 and "which has its own or none: title, source" in err and "no source" not in err
    d.write_text(json.dumps(doc))
    code, _, err = run(capsys, "append", p, str(d))
    assert code == 0 and 'the document has no source, and its runs now stand under that of' in err and '"A"' in err
