"""What a message advises is done here as it says, and has to work."""

import re

import numpy as np
import pytest

import gamut

NAN = float("nan")
A = {"units": "1", "role": "design"}
CL = {"units": "1", "description": "lift, positive up"}


def triangle(z=0.0):
    return gamut.Mesh([[0, 0, z], [1, 0, z], [0, 1, z]], ([5], [0, 3], [0, 1, 2]))


def study(path, rows, *, inputs=None, results=None, **words):
    """`rows` is a run and the words of add_run by row ID."""
    path.unlink(missing_ok=True)
    with gamut.create(path, format="gamut/2", inputs=inputs or {"a": A}, results=results or {"cl": CL}, **words) as s:
        for row, (values, more) in rows.items():
            s.add_run({"a": float(row), **values}, row_id=row, **more)
    return gamut.open(path)


def refused(words, call, *args, **kw):
    with pytest.raises(gamut.GamutError) as e:
        call(*args, **kw)
    assert words in str(e.value), str(e.value)
    return str(e.value)


def test_an_input_says_its_role(tmp_path):
    said = refused("say its role", gamut.create, tmp_path / "a", format="gamut/2", inputs={"seed": {"units": "1"}}, results={"cl": "1"})
    for role in re.findall(r'"(\w+)"', said):
        gamut.create(tmp_path / role, format="gamut/2", inputs={"seed": {"units": "1", "role": role}}, results={"cl": "1"})
    assert '"condition" for everything else that is set for the run, such as a speed, a mesh size or a seed' in said
    # "added by column, with add_quantity in a study that is created with its rows"
    with gamut.create(tmp_path / "b", format="gamut/2", n_rows=2) as s:
        s.add_quantity("seed", "1", [1.0, 2.0])


def test_an_input_that_a_run_does_not_have(tmp_path):
    with gamut.create(tmp_path / "s", format="gamut/2", inputs={"flap": A}, results={"cl": "1"}) as s:
        for value in (NAN, "not applicable"):
            assert "add_quantity without a role, with the reason where it is missing" in refused("input", s.add_run, {"flap": value, "cl": 1.0})
        refused('flap is given as the text "0.3"; give the number', s.add_run, {"flap": "0.3", "cl": 1.0})
        s.add_run({"flap": 0.3, "cl": 1.0})
    with gamut.create(tmp_path / "c", format="gamut/2", n_rows=2) as s:
        s.add_quantity("flap", "degree", [NAN, 0.3], reasons=["not applicable", ""])


@pytest.mark.parametrize("format", ("gamut/1", "gamut/2"))
def test_a_result_that_is_no_number(tmp_path, format):
    with gamut.create(tmp_path / "s", format=format, results={"cl": "1"}, labels={"state": "categorical"}) as s:
        run = {"cl": 1.0, "state": "good"}
        refused('cl is given as the text "0.3"; give the number', s.add_run, {**run, "cl": "0.3"})
        refused("give the number", s.add_run, {**run, "cl": "0.3 "})
        said = refused('"diverged"', s.add_run, {**run, "cl": "diverged"})
        if format == "gamut/1":
            assert "Give NaN where the run has none; gamut/1 has no place for why a value is missing, so say it in a label" in said
            refused("Give NaN where the run has none", s.add_run, {**run, "cl": "failed"})
            s.add_run({"cl": NAN, "state": "diverged"})
        else:
            words = re.findall(r'"([a-z ]+)"', said)[:-1]
            assert len(words) == 5
            for word in words:
                s.add_run({**run, "cl": word})


def test_a_value_with_a_reason_beside_it(tmp_path):
    with gamut.create(tmp_path / "s", format="gamut/2", results={"cl": "1"}, labels={"state": "categorical"}) as s:
        said = refused("a value and the reason", s.add_run, {"cl": 87.3, "state": "diverged"}, reasons={"cl": "failed"})
        assert "Give NaN or the reason in its place to leave the value out, or keep it without a reason and say in a label" in said
        s.add_run({"cl": NAN, "state": "diverged"}, reasons={"cl": "failed"})
        s.add_run({"cl": "failed", "state": "diverged"})
        s.add_run({"cl": 87.3, "state": "diverged"})
        # The words that a study gives back are taken: "" is that there is a value.
        s.add_run({"cl": 87.3, "state": "good"}, reasons={"cl": ""})
        refused('its reason "" says that it is there', s.add_run, {"cl": NAN, "state": "good"}, reasons={"cl": ""})
    with gamut.open(tmp_path / "s") as old, gamut.create(tmp_path / "t", format="gamut/2", results={"cl": "1"}, labels={"state": "categorical"}) as new:
        for row in range(old.n_rows):
            new.add_run({"cl": old.values("cl", rows=row), "state": old.values("state", rows=row)}, reasons={"cl": old.reasons("cl", rows=row)})
    with gamut.open(tmp_path / "s") as old, gamut.open(tmp_path / "t") as new:
        assert np.array_equal(old.values("cl"), new.values("cl"), equal_nan=True) and old.reasons("cl").tolist() == new.reasons("cl").tolist()


def test_one_line_says_how_to_give_reasons(tmp_path, capfd):
    names = [f"r{k}" for k in range(14)]
    with gamut.create(tmp_path / "s", format="gamut/2", results={n: "1" for n in names} | {"p": {"units": "1", "axes": ["k"]}}, axes={"k": 2}) as s:
        s.add_run({n: 1.0 for n in names} | {"p": [1.0, 2.0]})
        s.add_run({n: NAN for n in names} | {"p": [1.0, NAN]})
    said = capfd.readouterr().err.splitlines()
    assert len(said) == 1 and "15 values of p, r0, r1 and 12 more are NaN without a reason, first in run 1" in said[0]
    with gamut.create(tmp_path / "t", format="gamut/2", results={"r0": "1", "p": {"units": "1", "axes": ["k"]}}, axes={"k": 2}) as s:
        s.add_run({"r0": "failed", "p": [1.0, NAN]}, reasons={"p": "failed"})
        s.add_run({"r0": 1.0, "p": [1.0, NAN]}, reasons={"p": ["", "failed"]})
    assert capfd.readouterr().err == ""


WING = {"meshes": {"wing": {"units": "m", "varies": "mesh"}}, "results": {"cl": CL, "p": {**CL, "at": "cell"}}}


def test_a_run_without_its_mesh(tmp_path):
    with gamut.create(tmp_path / "s", format="gamut/2", **WING) as s:
        assert 'give the reason in its place, such as "failed"' in refused("wing is missing", s.add_run, {"cl": 1.0})
        s.add_run({"cl": 1.0}, mesh="failed")
    with gamut.open(tmp_path / "s") as s:
        refused('row 0 has no wing, for the reason "failed"', s.mesh, row=0)
        refused('the shape 0 of wing has no points, for the reason "failed"', s.mesh, shape_id=0)


def test_a_mesh_that_came_out_the_second_time(tmp_path):
    wing = {**WING, "labels": {"note": "categorical"}}
    base = study(tmp_path / "a", {12: ({"cl": 1.0, "note": "first"}, {"mesh": "failed"})}, **wing)
    late = {"cl": 1.0, "p": [2.0], "note": "first"}
    said = refused("sites in the results", base.add_results, study(tmp_path / "b", {12: (late, {"mesh": triangle()})}, **wing), 2, tmp_path / "c",
                   assume_same_study=True)
    assert "give the run that has them a row of its own and a shape ID that the base does not have" in said
    again = study(tmp_path / "d", {212: ({**late, "note": "repeats 12"}, {"mesh": triangle()})}, **wing)
    base.create_revision(again, 2, tmp_path / "e")
    with gamut.open(tmp_path / "e") as s:
        assert s.reasons("wing").tolist() == ["failed", ""]
    # With a group, a category of its own.
    group = {**WING, "meshes": {"wing": {"units": "m", "varies": "mesh", "group": "design"}}, "labels": {"design": "group"}}
    base = study(tmp_path / "f", {1: ({"cl": 1.0, "design": "x"}, {"mesh": "failed"})}, **group)
    run = {"cl": 1.0, "p": [2.0]}
    said = refused("sites in the batch", base.create_revision, study(tmp_path / "g", {2: ({**run, "design": "x"}, {"mesh": triangle()})}, **group),
                   2, tmp_path / "h")
    assert 'a category of "design" that the base does not have' in said
    base.create_revision(study(tmp_path / "i", {2: ({**run, "design": "x again"}, {"mesh": triangle()})}, **group), 2, tmp_path / "j")


def test_what_is_not_applicable(tmp_path):
    base, late = study(tmp_path / "a", {0: ({"cl": 1.0}, {})}), study(tmp_path / "b", {0: ({"cl": "not applicable"}, {})})
    said = refused("results say that it is not applicable", base.add_results, late, 2, tmp_path / "c", assume_same_study=True)
    assert 'Where they only lack it, give "not observed"' in said
    more = {"cl": CL, "cd": CL}
    late = study(tmp_path / "d", {0: ({"cl": "not observed", "cd": 0.1}, {})}, results=more)
    base.add_results(late, 2, tmp_path / "e", assume_same_study=True)
    base = study(tmp_path / "f", {0: ({"cl": "not applicable"}, {})})
    late = study(tmp_path / "g", {0: ({"cl": 1.0}, {})})
    said = refused("base says that it is not applicable", base.add_results, late, 2, tmp_path / "h", assume_same_study=True)
    assert "Where the base is wrong, write it again with another reason" in said
    study(tmp_path / "i", {0: ({"cl": "not observed"}, {})}).add_results(late, 2, tmp_path / "j", assume_same_study=True)


def test_notes_and_sources_of_joined_files(tmp_path):
    base = study(tmp_path / "a", {0: ({"cl": 1.0}, {})}, notes={"grid": 3, "solver": "v1"}, source="A")
    more = study(tmp_path / "b", {1: ({"cl": 1.0}, {})}, notes={"grid": 3.0, "solver": "v2"})
    said = refused('In Python, pass source="..." to create_revision', base.create_revision, more, 2, tmp_path / "c")
    said = refused('In Python, pass notes={"solver": "..."} to create_revision', base.create_revision, more, 2, tmp_path / "c", source="A")
    assert "grid" not in said                                            # 3 and 3.0 are one number
    base.create_revision(more, 2, tmp_path / "c", source="A", notes={"solver": "v2 from run 1"})
    other = study(tmp_path / "d", {1: ({"cl": 1.0}, {})}, notes={"grid": 3.5, "solver": "v1"}, source="A")
    refused('the note "grid"', base.create_revision, other, 2, tmp_path / "e")


def test_a_status_of_late_results(tmp_path, capfd):
    def runs(name, value, status, *categories):
        return study(tmp_path / name, {1: ({"cl": value, "status": status}, {})}, labels={"status": {"role": "status", "categories": list(categories)}})

    base, late = runs("a", "failed", "failed", "converged", "failed"), runs("b", 1.0, "converged", "converged", "failed")
    capfd.readouterr()
    lines = ["stale"]
    with pytest.raises(gamut.GamutError, match="converged") as e:
        base.add_results(late, 2, tmp_path / "c", assume_same_study=True, strict=True, remarks=lines)
    assert e.value.rule == "R7" and not lines and not (tmp_path / "c").exists()
    added = base.add_results(late, 2, tmp_path / "c", assume_same_study=True, remarks=lines)
    assert added.status == {1: "failed"} and not added.notice
    assert any("converged" in line and "failed" in line for line in lines)
    assert any("on your word" in line for line in lines)
    with pytest.raises(ValueError, match="missing"):
        base.add_results(late, 2, tmp_path / "bad", missing="bad", remarks=lines)
    assert not lines
    status = re.search(r"give status=(\{.*?\}) with the call", capfd.readouterr().err)[1]
    assert status == '{1: "converged"}'
    assert base.add_results(late, 2, tmp_path / "d", assume_same_study=True, status=eval(status)).status == {1: "converged"}
    base.add_results(runs("e", 1.0, "repeated", "converged", "repeated"), 2, tmp_path / "f", assume_same_study=True)
    said = capfd.readouterr().err
    assert "the base has no such status" in said and "give status=" not in said


def test_a_category_that_was_not_listed(tmp_path):
    with gamut.create(tmp_path / "s", format="gamut/2", results={"cl": "1"},
                      labels={"wing": {"role": "group", "categories": ["wing_A", "wing_B"]}, "tool": "categorical"}) as s:
        with pytest.warns(UserWarning, match='wing: "wing_a" was not among its categories, "wing_A" and "wing_B", and is one now'):
            s.add_run({"cl": 1.0, "wing": "wing_a", "tool": "any"})
        s.add_run({"cl": 1.0, "wing": "wing_a", "tool": "other"})        # said once, and nothing of a label without a list


def test_a_row_that_has_nothing_of_a_field(tmp_path, capfd):
    """By column, as run by run: the reason, or NaN, in place of the values."""
    p = {"mesh": "wing", "at": "cell", "role": "result"}
    for name, meshes, parts in (("a", [triangle(), "failed", triangle()], [np.ones(1), "failed", "not observed"]),
                                ("b", ["failed", triangle(), triangle()], ["failed", (np.array(NAN), "withheld"), np.ones(1, np.float32)]),
                                ("c", ["failed"] * 3, ["failed", NAN, np.empty(0)])):
        with gamut.create(tmp_path / name, format="gamut/2", n_rows=3) as s:
            s.add_mesh("wing", meshes, units="m", varies="mesh")
            s.add_quantity("p", "Pa", iter(parts), **p)
        with gamut.open(tmp_path / name) as s:
            got = [s.reasons("p", rows=k).tolist() for k in range(3)]
        assert got == {"a": [[""], [], ["not observed"]], "b": [[], ["withheld"], [""]], "c": [[], [], []]}[name]
    assert capfd.readouterr().err == ""
    assert gamut.validate(tmp_path / "c").ok


def test_a_list_with_a_reason_in_place_of_a_number(tmp_path, capfd):
    with gamut.create(tmp_path / "s", format="gamut/2", n_rows=3) as s:
        s.add_quantity("q", "1", [1.0, "failed", 3.0], role="result")
        s.add_quantity("n", "1", ["failed", "withheld", "failed"], role="result")
        refused("the reason 'lost' is none of", s.add_quantity, "z", "1", [1.0, "lost", 2.0])
        s.add_quantity("m", "1", [1.0, NAN, 2.0], role="result")
    assert "1 value of m is NaN without a reason, and stored" in (said := capfd.readouterr().err) and "give reasons beside the values" in said
    with gamut.open(tmp_path / "s") as s:
        assert s.reasons("q").tolist() == ["", "failed", ""] and s.values("q", rows=2) == 3.0 and s.reasons("n").tolist() == ["failed", "withheld", "failed"]


def test_reasons_of_what_is_no_result(tmp_path):
    with gamut.create(tmp_path / "s", format="gamut/2", inputs={"a": A}, results={"cl": "1"}) as s:
        refused('cq has reasons and is no declared result; "cl" is', s.add_run, {"a": 1.0, "cl": NAN}, reasons={"cq": "failed"})
