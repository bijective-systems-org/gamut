"""gamut info and gamut validate on both formats: what a gamut/2 file
declares, the one error its reader stops at, and the gamut/1 output, notices
and diagnoses as they were."""

from __future__ import annotations

import json
import re
import os
import sys

import h5py
import numpy as np
import pytest

import gamut
from gamut import _notice, cli, exchange

MARKING = "Example data for the design team"
LARGE = 2**53 + 1   # not a float64
HOSTILE = "a\x1b[2J\\b\nc\u202edé"   # clear screen, backslash, line feed, RLO, e acute
BLOCK = "---- portion marking ----"


def ids(*values):
    return np.array(values, dtype=np.int64)


def run(capsys, *argv):
    capsys.readouterr()   # what the test itself opened may have shown a marking
    code = cli.main([str(a) for a in argv])
    out = capsys.readouterr()
    return code, out.out, out.err


def write_study(path, marking=MARKING, file_id="tunnel"):
    with exchange.new_study() as s:
        s.set_text("file_id", file_id)
        s.set_revision(LARGE, 1)
        s.set_text("marking", marking)
        s.set_rows(ids(7, LARGE))
        s.add_row_label("case", "group", ["A", "B", "C"], np.array([0, 1], dtype=np.int32))
        s.set_generalisation_group("case")
        s.add_typed_quantity("angle", "degree", np.array([1.0, 2.0]))
        s.declare_input("angle", "condition", (0.0, 10.0))
        s.add_constant("count", "1", np.array(LARGE, dtype=np.int64))
        s.add_support("wing", "m", ids(10, 20, 30), np.array([[0.0, 0.0], [1.0, 0.0], [0.0, 1.0]]))
        s.set_cells("wing", ids(90), np.array([5], dtype=np.uint8), ids(0, 3), ids(10, 20, 30))
        s.add_mesh_label("zone", "wing", "cells", np.array([0], dtype=np.int32), ["wall"])
        s.add_cell_quantity("pressure", "Pa", np.array([[101200.0], [101300.0]]), "wing")
        s.add_cell_quantity("pressure_std", "Pa", np.array([[3.0], [4.0]]), "wing")
        s.set_relation("pressure_std", "pressure", statistic="std")
        s.add_support("probes", "m", ids(9, 4), np.array([[0.0, 0.0], [0.3, 0.6]]))
        s.add_correspondence("seam", "probes", "wing", ids(9), ids(10))
        s.add_coordinate_axis("frequency", "Hz", np.array([10.0, 20.0]))
        s.add_typed_quantity("spectrum", "Pa", np.array([[4, 5], [6, 7]], dtype=np.float32),
                             ("frequency",))
        s.create(path)
    return path


def write_contract(path, marking=MARKING, model_id="lift-model", type="example.lift/1", trained=()):
    with exchange.new_study() as layout:
        layout.set_text("marking", marking)
        if trained:
            layout.set_text("trained_on_version_ids", "/".join(trained))
        layout.add_typed_quantity("angle", "degree", np.empty(0))
        layout.declare_input("angle", "condition", (0.0, 10.0))
        layout.add_typed_quantity("lift", "N", np.empty(0))
        layout.create_contract(model_id, 3, [exchange.Operation(
            "fit", type, ["angle"], {"lift": "force"}, {"slope": np.array([987.25])})], path)
    return path


def write_prediction(path, study, contract):
    with exchange.open_study(study) as s, exchange.open_contract(contract) as model:
        request = model.prepare_request(s, ids(LARGE), "lift-answers", 1)
    with request:
        e, = request.expected()
        request.publish(request.rows(), [exchange.Answer(e.result, e.units, e.dimensions, e.entities,
                                                         np.array([0.5]))], path)
    return path


@pytest.mark.parametrize("choice,expected", [({"marking": "Combined"}, "Combined"),
                                             ({"marking_from": "query"}, "Measured"),
                                             ({"marking_from": "model"}, "Fitted")])
def test_the_prediction_has_the_chosen_marking(tmp_path, choice, expected):
    study = write_study(tmp_path / "study", marking="Measured")
    contract = write_contract(tmp_path / "contract", marking="Fitted")
    before = study.read_bytes(), contract.read_bytes()
    with exchange.open_study(study) as s, exchange.open_contract(contract) as model:
        for wrong in ({}, {"marking_from": "base"}, {"marking": "X", "marking_from": "query"}):
            with pytest.raises(gamut.GamutError, match="marking") as e:
                model.prepare_request(s, ids(LARGE), "lift-answers", 1, **wrong)
            assert e.value.rule == "P4"
        request = model.prepare_request(s, ids(LARGE), "lift-answers", 1, **choice)
    with request:
        result, = request.expected()
        answer = exchange.Answer(result.result, result.units, result.dimensions, result.entities, np.array([0.5]))
        request.publish(request.rows(), [answer], tmp_path / "out")
    with exchange.open_study(tmp_path / "out") as out:
        assert out.text("marking") == expected
    assert (study.read_bytes(), contract.read_bytes()) == before


def write_gamut1(path, **settings):
    with gamut.create(str(path), writer="tests", parameters={"alpha": "degree"},
                      scalars={"cl": "1"}, **settings) as s:
        s.add_runs({"alpha": [2.0, 3.0], "cl": [0.25, np.nan]})
    return path


def edited(path, edit):
    with h5py.File(path, "r+") as f:
        edit(f)
    return path


def refusal(call, *args):
    with pytest.raises(exchange.ExchangeError) as e:
        call(*args)
    assert e.value.rule and e.value.path
    return e.value


def undated(out):
    """The lines of info without the time and the version of Gamut."""
    lines = out.splitlines()
    made, = [k for k, line in enumerate(lines) if line.startswith("  made  ")]
    assert re.fullmatch(r"  made +20\S+Z with Gamut \S+", lines[made])
    return lines[:made] + lines[made + 1:]


def test_info_explains_a_statistic_and_preserves_the_note(tmp_path, capsys):
    path = tmp_path / "lab.gamut"
    note = "Measured at the upper tap. " * 10
    with exchange.new_study() as s:
        s.set_rows(ids(LARGE))
        s.set_text("note", note)
        s.add_quantity("p", "Pa", [120.])
        s.add_quantity("noise", "Pa", [2.], of="p", statistic="std", method="Calibration")
        s.create(path)
    code, text, _ = run(capsys, "info", path)
    assert code == 0 and "standard deviation of p" in text
    assert "noise: Calibration" in text and text.count("  note ") == 1
    doc = json.loads(run(capsys, "info", path, "--json")[1])
    assert doc["metadata"]["note"] == note
    assert doc["quantities"][1]["relation"]["method"] == "Calibration"


def test_info_describes_a_study(tmp_path, capsys):
    path = write_study(tmp_path / "tunnel.nc")
    code, out, err = run(capsys, "info", path)
    assert (code, err) == (0, "")
    assert undated(out) == [
        f"Study '{path}' (gamut/2, version 3.1)",
        f"  rows             2, IDs 7, {LARGE}",
        "  inputs           angle         degree  one per row, condition from 0 to 10",
        "  other            pressure      Pa      in the cells of wing, input or result not stated",
        "                   pressure_std  Pa      in the cells of wing, input or result not stated, "
        "standard deviation of pressure",
        "                   spectrum      Pa      one per row, over frequency, float32, input or result not stated",
        "  labels           case                  one per row, group: A and B; without rows: C",
        f"  constants        count         1       {LARGE}",
        "  axes             frequency     Hz      2 positions",
        "  meshes           wing          m       the same in every row, 3 points, 1 cell",
        "                   probes        m       the same in every row, 2 points",
        "  mesh labels      zone                  in the cells of wing: wall",
        "  correspondences  seam                  points of probes to points of wing",
        f"  identity         tunnel revision {LARGE}, parent revision 1",
        f"  marking          {MARKING}",
        "  grouping         by case for generalisation tests",
        "  checked          what the file declares; gamut validate checks every value",
    ]

    code, out, err = run(capsys, "info", path, "--json")
    doc = json.loads(out)
    assert code == 0 and err.count(BLOCK) == 1 and MARKING in err   # as for gamut/1
    assert (doc["file"], doc["format"], doc["kind"]) == (str(path), "gamut/2", "study")
    assert (doc["file_id"], doc["revision"], doc["parent_revision"]) == ("tunnel", LARGE, 1)
    assert doc["row_count"] == 2 and doc["file_bytes"] == path.stat().st_size
    assert doc["format_version"] == "3.1" and doc["validated"] is False and len(doc["version_id"]) == 36
    assert doc["metadata"] == {"marking": MARKING, "generalisation_group": "case"}
    assert "operations" not in doc and "attribution" not in doc
    quantities = {q["name"]: q for q in doc["quantities"]}
    assert quantities["angle"] == {
        "name": "angle", "units": "degree", "dtype": "float64", "support": None,
        "dimensions": [{"role": "row", "name": "row", "extent": 2}],
        "role": "condition", "lower": 0.0, "upper": 10.0}
    assert quantities["count"]["value"] == LARGE and isinstance(quantities["count"]["value"], int)
    assert quantities["pressure_std"]["relation"] == {"of": "pressure", "statistic": "std"}
    assert doc["supports"][0] == {"name": "wing", "kind": "fixed", "units": "m", "dimensions": 2,
                                  "sites": 3, "cells": 1}
    assert doc["axes"] == [{"name": "frequency", "kind": "coordinates", "units": "Hz", "length": 2}]
    assert doc["row_labels"] == [{"name": "case", "role": "group", "categories": ["A", "B", "C"],
                                  "without_rows": ["C"]}]
    with gamut.open(path) as study:
        assert study.describe("case").without_rows == ["C"]
        assert "group: A and B; without rows: C" in str(study)
    assert doc["mesh_labels"] == [{"name": "zone", "support": "wing", "dimension": "cells",
                                   "categories": ["wall"]}]
    assert doc["correspondences"] == [{"name": "seam", "from_support": "probes",
                                       "to_support": "wing", "pairs": 1}]
    assert "101200" not in out                   # observations stay in the file


@pytest.mark.skipif(os.name != "posix", reason="POSIX filenames can contain non-UTF-8 bytes")
def test_info_of_a_path_that_is_not_text(tmp_path, capsys):
    path = write_study(tmp_path / "cell.nc")
    name = os.fsdecode(b"cell-\xff.nc")
    if sys.platform.startswith("linux"):          # other systems refuse this name
        renamed = path.rename(tmp_path / name)
        code, out, err = run(capsys, "info", renamed)
        assert (code, err) == (0, "") and "cell-\ufffd.nc' (gamut/2, version 3.1)" in out
        assert json.loads(run(capsys, "info", renamed, "--json")[1])["file"] == str(renamed)
        assert run(capsys, "validate", renamed)[0] == 0


def test_info_counts_a_changing_support_and_states_what_is_absent(tmp_path, capsys):
    path = tmp_path / "pipe.nc"
    with exchange.new_study() as s:
        s.set_rows(ids(31, 52, 84))
        s.add_row_label("grid", "group", ["coarse", "fine"], np.array([1, 0, 1], dtype=np.int32))
        s.add_changing_support("pipe", "m", ids(0, 1), ids(0, 2, 5), ids(1, 2, 1, 2, 3),
                               np.array([[0.0], [2.0], [0.0], [1.0], [2.0]]), ids(1, 0, 1), "grid")
        s.add_quantity("p", "kPa", np.arange(8.0), "pipe")
        s.create(path)
    code, out, _ = run(capsys, "info", path)
    assert code == 0
    assert re.search(r"  identity  [0-9a-f-]{36} revision 1\n  made      20\S+Z with Gamut \S+\n  marking   none declared\n", out)
    assert "  meshes    pipe  m    a mesh per row, 2 shapes\n" in out
    assert "  p     kPa  at the nodes of pipe, input or result not stated\n" in out
    doc = json.loads(run(capsys, "info", path, "--json")[1])
    assert len(doc["file_id"]) == 36 and doc["revision"] == 1 and doc["metadata"] == {}
    assert doc["created"].endswith("Z") and doc["written_with"].startswith("Gamut ")
    assert "without rows" not in out and doc["row_labels"][0]["without_rows"] == []
    assert doc["supports"] == [{"name": "pipe", "kind": "changing", "units": "m", "dimensions": 1,
                                "sites": 5, "cells": 0, "instances": 2, "group": "grid"}]


def test_group_without_runs_keeps_dictionary_order(tmp_path, capsys):
    path = tmp_path / "planned.nc"
    members = ["Z", "B", "A", "F", "E", "C", "D"]
    with exchange.new_study() as s:
        s.set_rows(ids())
        s.add_row_label("design", "group", members, np.array([], dtype=np.int32))
        s.add_row_label("status", "status", ["pending"], np.array([], dtype=np.int32))
        s.create(path)
    code, text, _ = run(capsys, "info", path)
    assert code == 0 and "group; without rows: Z, B, A, F, E and 2 more" in text
    labels = {item["name"]: item for item in json.loads(run(capsys, "info", path, "--json")[1])["row_labels"]}
    assert labels["design"]["without_rows"] == members
    assert "without_rows" not in labels["status"]


@pytest.mark.parametrize("members, expected", [
    (["A; without rows: B"], '"A; without rows: B"'),
    (["A", "B"], "A; without rows: B"),
    (["A", "A "], 'A; without rows: "A "'),
    (["A and B", 'x"y', "x\\y"], r'"A and B"; without rows: "x\"y" and "x\\y"'),
])
def test_group_names_cannot_read_as_a_list_or_a_missing_member(tmp_path, capsys, members, expected):
    path = tmp_path / "names.nc"
    with exchange.new_study() as s:
        s.set_rows(ids(1))
        s.add_row_label("member", "group", members, np.array([0], dtype=np.int32))
        s.create(path)
    assert f"group: {expected}\n" in run(capsys, "info", path)[1]
    doc = json.loads(run(capsys, "info", path, "--json")[1])
    assert doc["row_labels"][0]["categories"] == members
    assert doc["row_labels"][0]["without_rows"] == members[1:]


def test_group_uses_categories_beyond_the_inline_list(tmp_path, capsys):
    path = tmp_path / "family.nc"
    members = [f"m{i}" for i in range(258)]
    with exchange.new_study() as s:
        s.set_rows(ids(LARGE, 5, 6))
        s.add_row_label("design", "group", members, np.array([257, 0, 257], dtype=np.int64))
        s.create(path)
    with gamut.open(path) as study:
        assert study.describe("design").without_rows == members[1:257]
        assert "group: m0 and m257; without rows: m1, m2, m3, m4, m5 and 251 more" in str(study)
    doc = json.loads(run(capsys, "info", path, "--json")[1])
    assert doc["row_labels"][0]["without_rows"] == members[1:257]


def test_group_coverage_refuses_an_unknown_code(tmp_path, capsys):
    path = write_study(tmp_path / "bad.nc")
    with h5py.File(path, "r+", libver=("v110", "v110")) as f:
        f["case"][1] = 3
    with gamut.open(path) as study:
        with pytest.raises(gamut.GamutError) as failure:
            study.describe("case")
        assert failure.value.rule == "X7"
    code, text, error = run(capsys, "info", path)
    assert code != 0 and "X7" in error and "without rows" not in text


def test_info_counts_stored_arrays_without_copying_them(tmp_path, capsys, monkeypatch):
    fixed, changing = write_study(tmp_path / "tunnel.nc"), tmp_path / "pipe.nc"
    with exchange.new_study() as s:
        s.set_rows(ids(31, 52, 84))
        s.add_label_axis("side", ["left", "right"])
        s.add_changing_support("pipe", "m", ids(0, 1), ids(0, 2, 5), ids(1, 2, 1, 2, 3),
                               np.array([[0.0], [2.0], [0.0], [1.0], [2.0]]), ids(1, 0, 1))
        s.set_changing_cells("pipe", ids(0, 1, 3), ids(4, 4, 9), np.array([3, 3, 3], dtype=np.uint8),
                             ids(0, 2, 4, 6), ids(1, 2, 1, 2, 2, 3))
        s.add_mesh_label("end", "pipe", "sites", ids(-1, -2, -1, -3, -2))
        s.add_quantity("p", "kPa", np.arange(8.0), "pipe")
        s.create(changing)

    copies = {f"gamut_exchange_{name}" for name in (
        "cells", "changing_cells", "axis_coordinates", "axis_label", "row_label_codes",
        "mesh_label_codes", "correspondence_pairs")}
    called, call = set(), exchange.Library.call

    def recorded(library, name, *args):
        called.add(name)
        return call(library, name, *args)

    monkeypatch.setattr(exchange.Library, "call", recorded)
    assert run(capsys, "info", fixed)[0] == 0
    code, out, _ = run(capsys, "info", changing, "--json")
    assert code == 0 and "gamut_exchange_changing_cell_info" in called
    assert not called & copies
    doc = json.loads(out)
    assert doc["supports"][0]["cells"] == 3
    assert doc["axes"] == [{"name": "side", "kind": "labels", "units": None, "length": 2}]
    assert doc["mesh_labels"] == [{"name": "end", "support": "pipe", "dimension": "sites",
                                   "categories": None}]

    # The readers share the counts and do make every one of these calls.
    with exchange.open_study(fixed) as s:
        assert s.cells("wing").node_ids.tolist() == [10, 20, 30]
        assert s.axis("frequency")[2].tolist() == [10.0, 20.0]
        assert s.row_label("case")[2].tolist() == [0, 1]
        assert s.correspondence("seam").to_sites.tolist() == [10]
        assert s.cells("probes") is None
    with exchange.open_study(changing) as s:
        assert s.changing_cells("pipe").node_ids.tolist() == [1, 2, 1, 2, 2, 3]
        assert s.axis("side") == ("labels", "", ["left", "right"])
        assert s.mesh_label("end").codes.tolist() == [-1, -2, -1, -3, -2]
    assert copies <= called


def test_info_identifies_declared_training_studies_without_claiming_a_split(tmp_path, capsys):
    versions = []
    for name in ("first", "second"):
        with exchange.open_study(write_study(tmp_path / name)) as study:
            versions.append(study.text("version_id"))
        path = write_contract(tmp_path / (name + ".model"), trained=versions)
        text = run(capsys, "info", path)[1]
        assert "  training " in text and "declared" in text and "held out" not in text
        if len(versions) == 1:
            assert versions[0] in text
        else:
            assert "2 study versions" in text and "--json" in text
        assert json.loads(run(capsys, "info", path, "--json")[1])["trained_on_version_ids"] == versions


def test_info_describes_a_contract_and_a_prediction(tmp_path, capsys):
    contract = write_contract(tmp_path / "model.nc")
    operation = {"name": "fit", "type": "example.lift/1", "inputs": ["angle"],
                 "results": {"lift": "force"}}
    operation_line = "  operation  fit of type example.lift/1 takes angle and gives lift from output force"
    held = ["  inputs     angle  degree  one per row, condition from 0 to 10", "  results    lift   N       one per row"]
    code, out, err = run(capsys, "info", contract)
    assert (code, err) == (0, "")
    assert undated(out) == [
        f"Model '{contract}' (gamut/2, version 3.1)",
        "  rows       none; a model takes and gives values for the rows of a request",
        *held,
        f"  marking    {MARKING}",
        operation_line,
        "  identity   lift-model revision 3",
    ]
    code, out, _ = run(capsys, "info", contract, "--json")
    doc = json.loads(out)
    assert code == 0 and doc["kind"] == "model contract" and doc["row_count"] == 0
    assert (doc["file_id"], doc["revision"], doc["parent_revision"]) == ("lift-model", 3, None)
    assert doc["operations"] == [operation] and "987.25" not in out

    prediction = write_prediction(tmp_path / "answers.nc", write_study(tmp_path / "s.nc"), contract)
    code, out, _ = run(capsys, "info", prediction)
    assert code == 0
    assert undated(out) == [
        f"Prediction '{prediction}' (gamut/2, version 3.1)",
        f"  rows       1, ID {LARGE}",
        *held,
        "  model      lift-model revision 3",
        f"  query      tunnel revision {LARGE}",
        "  identity   lift-answers revision 1",
        f"  marking    {MARKING}",
        operation_line,
        "  checked    what the file declares; gamut validate checks every value",
    ]
    doc = json.loads(run(capsys, "info", prediction, "--json")[1])
    assert doc["kind"] == "prediction" and "operations" not in doc
    with exchange.open_contract(contract) as model, exchange.open_study(tmp_path / "s.nc") as study:
        version = model.layout().text("version_id")
        source = study.text("version_id")
    assert version and source and version != source
    assert doc["attribution"] == {"model": {"file_id": "lift-model", "revision": 3, "version_id": version},
                                  "query": {"file_id": "tunnel", "revision": LARGE, "version_id": source},
                                  "operations": [operation]}


def test_info_does_not_invent_version_ids_for_older_sources(tmp_path, capsys):
    study, model = tmp_path / "query", tmp_path / "model"
    exchange.repack(write_study(tmp_path / "s"), study, for_reader="3.0")
    exchange.repack(write_contract(tmp_path / "m"), model, for_reader="3.0")
    prediction = write_prediction(tmp_path / "prediction", study, model)
    doc = json.loads(run(capsys, "info", prediction, "--json")[1])
    assert doc["attribution"]["model"] == {"file_id": "lift-model", "revision": 3}
    assert doc["attribution"]["query"] == {"file_id": "tunnel", "revision": LARGE}


def test_info_keeps_a_results_source_separate_from_its_own_identity(tmp_path, capsys):
    with exchange.open_study(write_study(tmp_path / "input")) as study:
        origin = study.text("version_id")
    path = tmp_path / "late"
    with gamut.create(path, results={"drag": "N"}, computed_from_version_id=origin) as late:
        late.add_run({"drag": 1.}, row_id=LARGE)
    doc = json.loads(run(capsys, "info", path, "--json")[1])
    assert doc["computed_from_version_id"] == origin != doc["version_id"]
    assert f"study version {origin}" in run(capsys, "info", path)[1]
    assert "ancestor_version_ids" not in doc and "ancestor_row_counts" not in doc


def test_validate_accepts_each_gamut2_kind(tmp_path, capsys):
    study, contract = write_study(tmp_path / "s.nc"), write_contract(tmp_path / "m.nc")
    for path in (study, contract, write_prediction(tmp_path / "p.nc", study, contract)):
        assert run(capsys, "validate", path) == (0, "gamut/2: no errors\n", "")
        code, out, err = run(capsys, "validate", path, "--json")
        assert (code, err) == (0, "")
        assert json.loads(out) == {"file": str(path), "format": "gamut/2", "ok": True, "errors": 0,
                                   "warnings": 0, "findings": []}


def _unknown_kind(f):
    f["angle"].attrs["gamut_kind"] = np.bytes_(b"edge")


def _no_operation_data(f):
    del next(iter(f["gamut_operators"].values()))["data"]


def _unknown_root_attribute(f):
    f.attrs["kind"] = np.bytes_(b"data")


def _no_operations(f):
    del f["gamut_operators"]


def _unknown_content(f):
    f.attrs["gamut_content"] = np.bytes_(HOSTILE.encode())


@pytest.mark.parametrize("write, edit, opener, identified, rule", [
    (write_study, _unknown_kind, exchange.open_study, exchange.STUDY, "X2"),
    (write_contract, _no_operation_data, exchange.open_contract, exchange.CONTRACT, "M6"),
    (write_study, _unknown_root_attribute, exchange.open_study, None, "X2"),
    (write_contract, _no_operations, exchange.open_contract, None, "M6"),
    (write_contract, _unknown_content, exchange.open_contract, None, "X2"),
])
def test_a_refused_gamut2_file_keeps_its_rule_and_path(tmp_path, capsys, write, edit, opener,
                                                       identified, rule):
    """The first two have a valid root, so only the open that follows
    identification refuses them. The others fail identification itself."""
    path = edited(write(tmp_path / "broken.nc"), edit)
    if identified is None:
        refusal(exchange.identify, path)
    else:
        assert exchange.identify(path) == identified
    e = refusal(opener, path)
    assert e.rule == rule
    message = exchange.safe(e.message).replace(r"\x5C", "\\")
    line = f"{e.rule} {exchange.safe(e.path)}: {message}\n"
    problem = {"rule": e.rule, "path": e.path, "message": e.message}

    head = "gamut/2" if identified else "cannot identify file"
    assert run(capsys, "validate", path) == (1, f"{head}: stopped at the first error\n  {line}", "")
    code, out, err = run(capsys, "validate", path, "--json")
    assert (code, err) == (1, "")
    expected = {"file": str(path), "ok": False, "errors": 1, "warnings": 0,
                "findings": [{**problem, "severity": "error"}]}
    if identified:
        expected["format"] = "gamut/2"
    assert json.loads(out) == expected
    assert run(capsys, "info", path) == (1, "", f"error: {line}")
    code, out, err = run(capsys, "info", path, "--json")
    assert (code, err) == (1, "") and json.loads(out) == {"problems": [problem]}


def test_gamut2_text_cannot_act_on_a_terminal(tmp_path, capsys):
    path = write_contract(tmp_path / "m.nc", HOSTILE, HOSTILE, HOSTILE)
    code, out, _ = run(capsys, "info", path)
    shown = exchange.safe(HOSTILE)
    assert code == 0
    assert f"  identity   {shown} revision 3" in out and out.count("\n") == len(undated(out)) + 1
    assert not any(c in out for c in "\x1b\u202e") and "  marking   " in out
    assert f"fit of type {shown} takes" in out
    assert not any(c in out for c in "\x1b\u202e")
    doc = json.loads(run(capsys, "info", path, "--json")[1])
    assert doc["file_id"] == doc["metadata"]["marking"] == doc["operations"][0]["type"] == HOSTILE


def _missing(folder):
    return folder / "none.gamut"


def _plain_text(folder):
    (folder / "notes.gamut").write_text("not HDF5\n")
    return folder / "notes.gamut"


def _later_format(folder):
    return edited(write_gamut1(folder / "later.gamut"), lambda f: f.attrs.update(format="gamut/3"))


def _retired_draft(folder):
    def edit(f):
        del f.attrs["format"]
        f.attrs["gamut_draft"] = np.bytes_(b"gamut-draft/2")
    return edited(write_study(folder / "draft.nc"), edit)


def _unknown_gamut1_kind(folder):
    return edited(write_gamut1(folder / "kind.gamut"), lambda f: f.attrs.update(kind="other"))


def _mixed_root(folder):
    return edited(write_gamut1(folder / "both.nc"),
                  lambda f: f.attrs.update(gamut_draft=np.bytes_(b"gamut-draft/2")))


@pytest.mark.parametrize("write", [_plain_text, _later_format, _retired_draft, _mixed_root])
def test_unrecognized_roots_cannot_pass_as_original_files(tmp_path, capsys, write):
    path = write(tmp_path)
    with pytest.raises(exchange.ExchangeError) as err:
        exchange.identify(path)
    assert (err.value.rule, err.value.path) == ("X1", "")
    if write is _mixed_root:
        assert gamut.validate(str(path)).ok  # The original reader alone would accept this.
    for command, key in (("info", "problems"), ("validate", "findings")):
        code, out, err = run(capsys, command, path, "--json")
        assert (code, err) == (1, "")
        doc = json.loads(out)
        assert "format" not in doc
        assert [entry["rule"] for entry in doc[key]] == ["X1"]
        if command == "validate":
            assert not doc["ok"] and doc["errors"] == 1


@pytest.mark.parametrize("write", [_missing, _unknown_gamut1_kind])
def test_original_missing_path_and_kind_diagnoses(tmp_path, capsys, write):
    path = write(tmp_path)
    report = gamut.validate(str(path))
    first = next(f for f in report.errors if f.rule == "E1")
    code, out, err = run(capsys, "validate", path, "--json")
    assert (code, err) == (1, "")
    assert json.loads(out) == {
        "file": str(path), "ok": False, "errors": len(report.errors),
        "warnings": len(report.warnings), "findings": [f.__dict__ for f in report.findings]}
    code, out, _ = run(capsys, "validate", path)
    assert code == 1 and f"  E1 (file): {first.message}" in out
    with pytest.raises(gamut.GamutError) as e:
        gamut.open(str(path))
    code, out, _ = run(capsys, "info", path, "--json")
    assert code == 1 and json.loads(out) == {"problems": [
        {"rule": e.value.rule, "path": e.value.path, "message": e.value.message}]}
    code, out, err = run(capsys, "info", path)
    assert (code, out) == (1, "") and err == cli._text(f"error: {e.value}\n")


def test_a_windows_path_in_a_refusal_can_be_read(tmp_path, monkeypatch):
    monkeypatch.chdir(tmp_path)
    path = r"data\none.nc"
    with pytest.raises(exchange.ExchangeError) as refused:
        exchange.open_study(path)
    e = refused.value
    assert path in str(e) and "\\x5C" not in str(e) + cli._refusal(e)
    assert "\x1b" not in cli.safe_message("a\x1b[2J")


def test_gamut1_reports_and_notices_are_unchanged(tmp_path, capsys):
    path = write_gamut1(tmp_path / "polar.gamut", portion_marking=MARKING)
    warning, = gamut.validate(str(path)).findings
    gamut.set_marking_notice(True)
    # validate shows no marking, and leaves the notice to the next open.
    assert run(capsys, "validate", path) == (
        0, f"no errors, 1 warning\n  {warning.rule} {warning.path}: {warning.message}\n", "")
    code, out, err = run(capsys, "validate", path, "--json")
    assert (code, err) == (0, "")
    assert json.loads(out) == {"file": str(path), "ok": True, "errors": 0, "warnings": 1,
                               "findings": [warning.__dict__]}
    assert _notice._show is True

    code, out, err = run(capsys, "info", path, "--json")
    doc = json.loads(out)
    assert code == 0 and doc["format"] == "gamut/1" and doc["kind"] == "data"
    assert err.count(BLOCK) == 1 and MARKING in err
    code, out, err = run(capsys, "info", path)
    assert (code, err) == (0, "") and out.startswith(f"Study '{path}' (gamut/1)\n  rows      2, IDs 0, 1\n")
    assert out.count(BLOCK) == 1
    code, _, err = run(capsys, "--no-marking-notice", "info", path, "--json")
    assert (code, err) == (0, "")


def test_other_commands_refuse_gamut2_and_help_says_what_is_checked(tmp_path, capsys):
    path, out_file = write_study(tmp_path / "s.nc"), tmp_path / "angle.csv"
    code, out, _ = run(capsys, "get", path, "angle", "-o", out_file, "--json")
    assert code == 1 and json.loads(out)["problems"][0]["rule"] == "E1" and not out_file.exists()
    for command, says in (("validate", "the first error in a gamut/2 file"),
                          ("info", "check declarations and the data needed for the summary, including group codes.")):
        with pytest.raises(SystemExit) as stop:
            cli.main([command, "--help"])
        assert stop.value.code == 0
        assert says in " ".join(capsys.readouterr().out.split())
