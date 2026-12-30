"""Frames and reference values in the calls of gamut/2: the cases that they are for, read back
and checked against a calculation of their own; what is refused, and in which words; and what
later versions of a study, models and PyVista meshes make of them."""

from __future__ import annotations

import copy
import itertools
import json
import os
import pickle
import warnings

import numpy as np
import pytest

import gamut
from gamut import cli, exchange

XYZ = ["x", "y", "z"]
NAN = float("nan")
MADE = {"area": "sref", "dynamic_pressure": "q"}
ALPHA = {"units": "degree", "role": "design"}
Q = {"units": "Pa", "role": "condition"}
ONE = {"units": "1", "role": "design"}


def vector(frame, units, **more):
    return {"units": units, "vector": XYZ, "frame": frame, **more}


def triangle(points):
    return gamut.Mesh(np.array(points, float), ([5], [0, 3], [0, 1, 2]))


def turn(axis, angle):
    """The matrix whose columns are the axes of a frame turned about one of its parent's."""
    c, s = np.cos(angle), np.sin(angle)
    i, j = {"x": (1, 2), "y": (2, 0), "z": (0, 1)}[axis]
    out = np.eye(3)
    out[i, i] = out[j, j] = c
    out[j, i], out[i, j] = s, -s
    return out


def stated(study, name, row):
    """The origin of a frame in one row and its axes, as rows, each None where it is not stated."""
    d = study.describe(name)

    def at(part, same):
        if part is None:
            return None
        return same if part == "same" else study.values(part)[row] if study.describe(part).at else study.values(part)
    axes = d.axes or {}
    return at(d.origin, np.zeros(3)), [at(axes.get(axis), np.eye(3)[i]) for i, axis in enumerate(XYZ)]


def refused(tmp_path, words, run=None, *, mesh=None, fmt="gamut/2", **declared):
    """That the study is refused, in its declarations or in its run, and leaves no file."""
    path = tmp_path / f"{next(COUNT)}.gamut"
    with pytest.raises((gamut.GamutError, TypeError)) as e:
        with gamut.create(path, format=fmt, **{"inputs": {"a": ONE}, **declared}) as study:
            study.add_run({"a": 1.0, **(run or {})}, **({} if mesh is None else {"mesh": mesh}))
    assert words in str(e.value), str(e.value)
    assert not path.exists()


COUNT = itertools.count()


# --- the cases ----------------------------------------------------------------------------


def test_a_force_in_one_frame(tmp_path):
    with gamut.create(tmp_path / "s", format="gamut/2", frames={"body": "x aft, y to starboard, z up, origin at the nose"},
                      inputs={"alpha": ALPHA}, results={"force": vector("body", "N")}) as study:
        study.add_run({"alpha": 4.0, "force": [40.0, 0.0, 2800.0]})
        study.add_run({"alpha": 6.0, "force": "failed"})
    with gamut.open(tmp_path / "s") as study:
        assert study.names("frames") == ["body"] and study.names("vectors") == ["force"]
        assert study.values("force").shape == (2, 3)
        np.testing.assert_array_equal(study.values("force", rows=0), [40, 0, 2800])
        assert study.reasons("force", rows=1).tolist() == ["failed"] * 3
        force, body = study.describe("force"), study.describe("body")
        assert (force.frame, force.component, force.directions, force.reference_values) == ("body", None, XYZ, None)
        assert body == {"name": "body", "description": "x aft, y to starboard, z up, origin at the nose"}
        assert body.parent is body.origin is body.axes is body.cylindrical_axis is None
        lines = str(study).split("\n")
        assert lines[3] == "  results   force  N       one per row, along x, y, z of body"
        assert lines[4] == "  frames    body  x aft, y to starboard, z up, origin at the nose"
        assert "missing values in force" == lines[5].split(None, 1)[1]
        with pytest.raises(gamut.GamutError, match='"body" is a frame, which has directions and no values'):
            study.values("body")


def test_reference_values_need_no_frame(tmp_path):
    with gamut.create(tmp_path / "s", format="gamut/2", inputs={"alpha": ALPHA, "q": Q}, constants={"sref": (12.5, "m2")},
                      results={"cl": {"units": "1", "reference_values": MADE}}) as study:
        study.add_run({"alpha": 4.0, "q": 520.0, "cl": 0.43})
    with gamut.open(tmp_path / "s") as study:
        assert study.describe("cl").reference_values == MADE and study.names("frames") == []
        assert "  results    cl     1       one per row; made with area sref, dynamic_pressure q" in str(study).split("\n")


def test_reference_words_distinguish_typos_from_custom_references(tmp_path):
    def coefficient(word):
        return gamut.create(tmp_path / "c", constants={"bref": (8., "m")},
                            results={"cl": {"units": "1", "reference_values": {word: "bref"}}})

    with pytest.raises(gamut.GamutError, match="dynamic_presure.*dynamic_pressure.*own_span"):
        with coefficient("dynamic_presure") as s:
            s.add_run({"cl": .22})
    assert not (tmp_path / "c").exists()
    with coefficient("own_span") as s:
        s.add_run({"cl": .22})
    with gamut.open(tmp_path / "c") as s:
        assert s.describe("cl").reference_values == {"own_span": "bref"}
        assert s.values("bref") == 8.


def test_a_wind_tunnel_model_with_z_down(tmp_path):
    force, at, centre = np.array([-5, 2, -80.0]), np.array([-0.55, 0.01, 0.0]), np.array([-0.5, 0, 0])
    moment = np.cross(at - centre, force)
    made = {**MADE, "moment_center": "balance_center"}
    one = {"units": "1", "frame": "model"}
    with gamut.create(tmp_path / "s", format="gamut/2",
                      frames={"model": {"description": "x forward, y to starboard, z down, origin at the nose"}},
                      inputs={"alpha": ALPHA, "q": Q},
                      constants={"sref": (0.3, "m2"), "cref": (0.2, "m"), "bref": (1.5, "m"),
                                 "balance_center": vector("model", "m", value=centre)},
                      results={"force": vector("model", "N"), "moment": vector("model", "N m", reference_values={"moment_center": "balance_center"}),
                               "cn": {**one, "component": "-z", "reference_values": MADE},
                               "pitching": {**one, "component": "y", "reference_values": {**made, "length": "cref"}},
                               "yawing": {**one, "component": "z", "reference_values": {**made, "length": "bref"}}}) as study:
        study.add_run({"alpha": 4.0, "q": 900.0, "force": force, "moment": moment, "cn": 80 / 270,
                       "pitching": moment[1] / 54, "yawing": moment[2] / 405})
    with gamut.open(tmp_path / "s") as study:
        centre = study.values(study.describe("moment").reference_values["moment_center"])
        assert centre.shape == (3,)
        np.testing.assert_allclose(study.values("moment")[0] + np.cross(centre, study.values("force")[0]), np.cross(at, force))
        # A component by itself is no vector.
        assert study.names("vectors") == ["force", "moment", "balance_center"]
        assert (study.describe("cn").component, study.describe("cn").vector) == ("-z", None)
        assert "along -z of model; made with area sref, dynamic_pressure q" in str(study)
        assert "balance_center  m       -0.5, 0, 0, along x, y, z of model" in str(study)


def wind_axes(alpha, beta):
    a, b = np.radians((alpha, beta))
    return [np.cos(a) * np.cos(b), -np.sin(b), np.sin(a) * np.cos(b)], [-np.sin(a), 0, np.cos(a)]


def wind(path, points=((0, 0), (4, 0), (8, 3)), **more):
    force = np.array([12.0, 3.0, 150.0])
    one = {"units": "1", "frame": "wind", "reference_values": MADE}
    with gamut.create(path, format="gamut/2",
                      frames={"body": "x aft, y to starboard, z up, origin at the nose",
                              "wind": {"parent": "body", "origin": "same", "axes": {"x": "drag_direction", "z": "lift_direction"}}},
                      inputs={"alpha": ALPHA, "beta": {"units": "degree", "role": "condition"}, "q": Q},
                      constants={"sref": (12.5, "m2")},
                      results={"force": vector("body", "N"), "cd": {**one, "component": "x"}, "cl": {**one, "component": "z"}},
                      **more) as study:
        for alpha, beta in points:
            drag, lift = wind_axes(alpha, beta)
            study.add_run({"alpha": alpha, "beta": beta, "q": 500.0, "drag_direction": drag, "lift_direction": lift, "force": force,
                           "cd": force @ drag / 6250, "cl": force @ lift / 6250})
    return path


def test_wind_axes_that_turn_with_the_run(tmp_path):
    with gamut.open(wind(tmp_path / "s")) as study:
        frame = study.describe("wind")
        assert (frame.parent, frame.origin, frame.axes) == ("body", "same", {"x": "drag_direction", "z": "lift_direction"})
        # The directions that nobody declared: one per row, neither input nor result.
        assert study.names("other") == [f"{v}_{c}" for v in ("drag_direction", "lift_direction") for c in XYZ]
        assert study.describe("drag_direction") == {"name": "drag_direction", "units": "1", "at": "row", "dtype": "float64", "frame": "body",
                                                    "components": [f"drag_direction_{c}" for c in XYZ], "directions": XYZ}
        for row in range(3):
            origin, (x, y, z) = stated(study, "wind", row)
            assert y is None and not origin.any()
            of = study.describe("cd").reference_values
            made_with = study.values(of["area"]) * study.values(of["dynamic_pressure"])[row]
            force = study.values("force")[row]
            np.testing.assert_allclose([x @ force / made_with, z @ force / made_with], [study.values("cd")[row], study.values("cl")[row]])
            y = np.cross(z, x)
            np.testing.assert_allclose((force @ x) * x + (force @ y) * y + (force @ z) * z, force)
        text = str(study).split("\n")
        assert "  other      drag_direction  1       one per row, the x axis of wind, written in body" in text
        assert "             wind  in body, same origin, x along drag_direction, z along lift_direction, y is z cross x" in text


def test_a_store_that_falls_away(tmp_path):
    shape = triangle([[0, 0, 0], [2, 0, 0], [1, 0.2, 0]])
    with gamut.create(tmp_path / "s", format="gamut/2",
                      frames={"aircraft": "x aft, y to starboard, z up, origin at the nose",
                              "store": {"parent": "aircraft", "origin": "store_position", "axes": {"x": "store_x", "y": "store_y", "z": "store_z"}}},
                      inputs={"time": {"units": "s", "role": "time"}}, meshes={"skin": {"units": "m", "frame": "store"}},
                      results={"store_position": vector("aircraft", "m"), "pressure": {"units": "Pa", "mesh": "skin", "at": "node"}}) as study:
        for t in (0.0, 0.1):
            axes = turn("y", 0.3 * t)
            study.add_run({"time": t, "store_position": [5, 2, -1 - 4.9 * t * t], "store_x": axes[:, 0], "store_y": axes[:, 1],
                           "store_z": axes[:, 2], "pressure": np.ones(3)}, mesh=shape)
    with gamut.open(tmp_path / "s") as study:
        skin = study.describe("skin")
        assert (skin.frame, skin.coordinates, skin.varies) == ("store", XYZ, None)
        mesh = study.mesh(row=1)
        assert (mesh.frame, mesh.coordinates) == ("store", XYZ) and "x, y, z of store" in repr(mesh)
        for other in (copy.copy(mesh), pickle.loads(pickle.dumps(mesh)), mesh.outline()):
            assert (other.frame, other.coordinates) == ("store", XYZ)
        origin, axes = stated(study, "store", 1)
        np.testing.assert_allclose(origin + mesh.points @ axes, [5, 2, -1.049] + shape.points @ turn("y", 0.03).T)
        assert "one per row, the origin of store, written in aircraft" in str(study)
        assert "the same in every row, 3 points, 1 cell, its points in x, y, z of store" in str(study)
        assert "a value" not in str(study) and "pressure  " in str(study)


def test_an_elevator_on_a_fixed_hinge(tmp_path):
    with gamut.create(tmp_path / "s", format="gamut/2",
                      frames={"body": "x aft, y to starboard, z up",
                              "elevator": {"parent": "body", "origin": ([6.0, 0, 0.5], "m"), "axes": {"x": "elevator_chord", "y": "same"}},
                              "fin": {"parent": "body", "axes": {"x": [1, 0, 0], "y": (0, 0, 1), "z": np.array([0.0, -1.0, 0.0])}}},
                      inputs={"deflection": ALPHA},
                      results={"hinge_moment": {"units": "N m", "component": "y", "frame": "elevator",
                                                "reference_values": {"moment_center": "elevator_origin"}}}) as study:
        for d in (-10, 0, 10):
            study.add_run({"deflection": d, "elevator_chord": turn("y", np.radians(d))[:, 0], "hinge_moment": -3.0 * d})
    with gamut.open(tmp_path / "s") as study:
        origin, (x, y, z) = stated(study, "elevator", 2)
        assert (origin + x)[2] < 0.5 and y.tolist() == [0, 1, 0] and z is None
        assert study.describe("elevator_origin").units == "m" and study.describe("fin_y_axis").units == "1"
        assert study.values("fin_y_axis").tolist() == [0, 0, 1]
        text = str(study)
        assert "6, 0, 0.5, the origin of elevator, written in body" in text and "0, 0, 1, the y axis of fin, written in body" in text
        assert "in body, origin elevator_origin, x along elevator_chord, same y" in text


def test_a_turbine_blade_with_velocities_along_r_and_theta(tmp_path):
    along = ["r", "theta", "x"]
    field = {"units": "m/s", "mesh": "blade", "at": "node", "vector": along, "frame": "rotor"}
    m = triangle([[0, .5, 0], [0, 0, .6], [.1, .7, 0]])
    radius = np.hypot(m.points[:, 1], m.points[:, 2])
    with gamut.create(tmp_path / "s", format="gamut/2",
                      frames={"casing": {"cylindrical_axis": "x"},
                              "rotor": {"parent": "casing", "origin": "same", "cylindrical_axis": "x", "description": "turns with the blades",
                                        "axes": {"x": "same", "y": "rotor_y", "z": "rotor_z"}}},
                      inputs={"time": {"units": "s", "role": "time"}, "speed": {"units": "rad/s", "role": "condition"}},
                      meshes={"blade": {"units": "m", "frame": "rotor"}}, results={"w": field, "c": field}) as study:
        for t in (0, .001):
            axes, w = turn("x", 800 * t), np.stack([0 * radius, -100 + 0 * radius, 150 + 0 * radius], -1)
            study.add_run({"time": t, "speed": 800.0, "rotor_y": axes[:, 1], "rotor_z": axes[:, 2], "w": w,
                           "c": w + np.stack([0 * radius, 800 * radius, 0 * radius], -1)}, mesh=m)
    with gamut.open(tmp_path / "s") as study:
        assert study.describe("w").directions == along and study.describe("w").components == ["w_r", "w_theta", "w_x"]
        points = study.mesh(row=1).points
        np.testing.assert_allclose((study.values("c") - study.values("w"))[1][:, 1], 800 * np.hypot(points[:, 1], points[:, 2]))
        _, axes = stated(study, "rotor", 1)
        there = points @ axes
        # Turning about x takes y toward z, the way that theta grows.
        np.testing.assert_allclose(np.arctan2(there[:, 2], there[:, 1]) - np.arctan2(points[:, 2], points[:, 1]), .8)
        text = str(study)
        assert "at the nodes of blade, along r, theta, x of rotor" in text and "casing  r and theta about x" in text
        assert "rotor   in casing, same origin, same x, y along rotor_y, z along rotor_z, r and theta about x; turns with the blades" in text


def sections(path):
    with gamut.create(path, format="gamut/2", frames={"duct": {"cylindrical_axis": "x"}, "body": "x aft, y to starboard, z up"},
                      inputs={"mach": ONE},
                      meshes={"wall": {"units": "m", "frame": "duct", "coordinates": ["r", "x"]},
                              "section": {"units": "m", "frame": "body", "coordinates": ["x", "z"], "varies": "points"}},
                      results={"u": {"units": "m/s", "mesh": "wall", "at": "node", "vector": ["r", "theta", "x"], "frame": "duct"},
                               "v": {"units": "m/s", "mesh": "wall", "at": "node", "vector": ["r", "x"]},
                               "w": {"units": "m/s", "mesh": "section", "at": "node", "vector": ["x", "z"], "frame": "body"},
                               "minus": {"units": "m/s", "mesh": "section", "at": "node", "vector": ["x", "-z"], "frame": "body"},
                               "lone": {"units": "Pa", "mesh": "section", "at": "node", "component": "x", "frame": "body"},
                               "cp": {"units": "1", "mesh": "section", "at": "cell"}}) as study:
        study.add_run({"mach": .3, "u": np.arange(9.).reshape(3, 3), "v": np.arange(6.).reshape(3, 2), "w": np.arange(6.).reshape(3, 2),
                       "minus": np.arange(6.).reshape(3, 2), "lone": np.ones(3), "cp": np.ones(1)},
                      meshes={"wall": triangle([[0, 1], [1, 1], [1, 2]]), "section": triangle([[0, 0], [1, 0], [.3, .1]])})
    return path


def test_meshes_with_two_coordinates(tmp_path):
    with gamut.open(sections(tmp_path / "s")) as study:
        assert study.describe("wall").coordinates == ["r", "x"] and study.describe("section").coordinates == ["x", "z"]
        # What names no frame is along the coordinates of its mesh, and so of its frame.
        assert study.describe("v").frame == "duct" and study.describe("v_r").component == "r"
        assert study.describe("cp").frame is None
        assert "3 points, 1 cell, its points in r, x of duct" in str(study)
        assert "  v    " in str(study) and "at the nodes of wall, along r, x of duct" in str(study)


# --- what add_run checks --------------------------------------------------------------------


def turned(ex, ey, ez, *, dtype=None, **more):
    axes = {"frames": {"b": "", "w": {"parent": "b", "axes": {"x": "ex", "y": "ey", "z": "ez"}}}}
    if dtype:
        axes["results"] = {name: vector("b", "1", dtype=dtype) for name in ("ex", "ey", "ez")}
    return {"run": {"ex": ex, "ey": ey, "ez": ez}, **axes, **more}


def test_directions_with_three_decimals_pass(tmp_path):
    random = np.random.default_rng(1)
    with gamut.create(tmp_path / "s", format="gamut/2", inputs={"a": ONE}, frames=turned(0, 0, 0)["frames"]) as study:
        for k in range(200):
            axes = np.linalg.qr(random.normal(size=(3, 3)))[0]
            axes[2] *= np.linalg.det(axes)
            kind = (np.float64, np.float32)[k % 2]
            study.add_run({"a": k, **dict(zip(("ex", "ey", "ez"), np.round(axes, 3).astype(kind)))})
        # The type is that of all runs, and a run is checked as it is given.
        with pytest.raises(gamut.GamutError, match="run 200: w: its axes are left-handed"):
            study.add_run({"a": 1.0, "ex": [-1, 0, 0], "ey": [0, 1, 0], "ez": [0, 0, 1]})
    with gamut.open(tmp_path / "s") as study:
        assert study.n_rows == 200


def test_the_axes_of_a_run_are_refused_by_its_number_and_leave_nothing(tmp_path):
    for words, given in (('run 0: w: its x axis, "ex", has the length 4', turned([4, 0, 0], [0, 1, 0], [0, 0, 1])),
                         ("run 0: w: its x and y axes are not perpendicular", turned([1, 0, 0], [.1, .995, 0], [0, 0, 1])),
                         # Lengths come first, so that the message names the first cause.
                         ('its z axis, "ez", has the length', turned([1, 0, 0], [.1, .995, 0], [0, 0, 1.5])),
                         ("run 0: w: its axes are left-handed", turned([-1, 0, 0], [0, 1, 0], [0, 0, 1])),
                         ("run 0: w: its axes are left-handed", turned([-1, 0, 0], [0, 1, 0], [0, 0, 1], dtype="float32"))):
        refused(tmp_path, words, given.pop("run"), **given)
    with gamut.create(tmp_path / "s", format="gamut/2", inputs={"a": ONE}, frames=turned(0, 0, 0)["frames"]) as study:
        study.add_run({"a": 1.0, "ex": [1, 0, 0], "ey": [0, 1, 0], "ez": [0, 0, 1]})
        with pytest.raises(gamut.GamutError, match="run 1: w: its y and z axes are not perpendicular"):
            study.add_run({"a": 2.0, "ex": [1, 0, 0], "ey": [0, 1, 0], "ez": [0, 1, 0]})
        with pytest.raises(gamut.GamutError, match="run 1: ey is missing; it is the y axis of w"):
            study.add_run({"a": 2.0, "ex": [1, 0, 0], "ez": [0, 0, 1]})
        study.add_run({"a": 3.0, "ex": [0, 1, 0], "ey": [-1, 0, 0], "ez": [0, 0, 1]})
    with gamut.open(tmp_path / "s") as study:
        assert study.values("a").tolist() == [1, 3]


def test_a_run_that_lacks_an_axis_is_checked_for_the_others(tmp_path, capfd):
    with gamut.create(tmp_path / "s", format="gamut/2", inputs={"a": ONE}, frames=turned(0, 0, 0)["frames"]) as study:
        study.add_run({"a": 1.0, "ex": "failed", "ey": "failed", "ez": "failed"})
        study.add_run({"a": 2.0, "ex": [1, 0, 0], "ey": [5.0, NAN, 0], "ez": [0, 0, 1]})
        with pytest.raises(gamut.GamutError, match="run 2: w: its x and z axes are not perpendicular"):
            study.add_run({"a": 3.0, "ex": [1, 0, 0], "ey": "failed", "ez": [1, 0, 0]})
    assert "1 value of ey is NaN without a reason, in run 1" in capfd.readouterr().err
    with gamut.open(tmp_path / "s") as study:
        assert study.reasons("ex").tolist() == [["failed"] * 3, [""] * 3]
        study._exchange.validate()


def test_fixed_and_varying_axes_are_checked_together(tmp_path):
    frames = {"b": "", "w": {"parent": "b", "axes": {"x": [0.6, 0, 0.8], "y": "same", "z": "ez"}}}
    refused(tmp_path, "run 0: w: its x and z axes are not perpendicular", {"ez": [0, 0, 1]}, frames=frames)
    with gamut.create(tmp_path / "s", format="gamut/2", inputs={"a": ONE}, frames=frames) as study:
        study.add_run({"a": 1.0, "ez": [-0.8, 0, 0.6]})


# --- refusals of declarations ------------------------------------------------------------------


BODY = {"b": "x aft"}


@pytest.mark.parametrize("words, declared", [
    ("f: a vector that is not on a mesh needs the frame", {"results": {"f": {"units": "N", "vector": XYZ}}}),
    ('f: "bdy" is not declared as a frame; the frames are b', {"frames": BODY, "results": {"f": vector("bdy", "N")}}),
    ('f: "bdy" is not declared as a frame; declare it in frames', {"results": {"f": vector("bdy", "N")}}),
    ("its axes are left-handed", {"frames": {**BODY, "c": {"parent": "b", "axes": {"x": "same", "y": "same", "z": [0, 0, -1]}}}}),
    ('c: its x axis, "c_x_axis", has the length 2', {"frames": {**BODY, "c": {"parent": "b", "axes": {"x": [2, 0, 0]}}}}),
    ("b: every frame is right-handed", {"frames": {"b": {"handedness": "left"}}}),
    ("b: every frame is right-handed", {"frames": {"b": {"handedness": "right"}}}),
    ("its parents lead back to it", {"frames": {"a1": {"parent": "b1"}, "b1": {"parent": "a1"}}}),
    ('c: "d" is not declared as a frame', {"frames": {"c": {"parent": "d"}}}),
    ("b: its origin and axes are given in another frame", {"frames": {"b": {"origin": "same"}}}),
    ("f: r and theta point another way at each place",
     {"frames": {"b": {"cylindrical_axis": "x"}}, "results": {"f": {"units": "N", "component": "r", "frame": "b"}}}),
    ("f: vector lists its directions, each once", {"frames": BODY, "results": {"f": {"units": "N", "vector": ["x", "-x"], "frame": "b"}}}),
    ("in the order x, y, z, here x and -z", {"frames": BODY, "results": {"f": {"units": "N", "vector": ["-z", "x"], "frame": "b"}}}),
    ('s is along z of the frame "b" and describes "cl", which is along -z of the frame "b"',
     {"frames": BODY, "results": {"cl": {"units": "1", "component": "-z", "frame": "b"},
                                  "s": {"units": "1", "of": "cl", "statistic": "std", "component": "z", "frame": "b"}}}),
    ('it describes cl, which is no vector',
     {"results": {"cl": "1", "s": {"units": "1", "of": "cl", "statistic": "std", "vector": ["x"]}}}),
    ('f is a vector, so what describes it is one too, with the same directions in vector: x and -z',
     {"frames": BODY, "results": {"f": {"units": "1", "frame": "b", "vector": ["x", "-z"]}, "s": {"units": "1", "of": "f", "statistic": "std"}}}),
    ("f: component is a direction of a frame; name the frame", {"results": {"f": {"units": "1", "component": "x"}}}),
    ("f: a frame goes with the directions that the values are along", {"frames": BODY, "results": {"f": {"units": "1", "frame": "b"}}}),
    ("f: vector is for several directions and component for one",
     {"frames": BODY, "results": {"f": {"units": "1", "frame": "b", "vector": ["x"], "component": "x"}}}),
    ("f: component is one of", {"frames": BODY, "results": {"f": {"units": "1", "frame": "b", "component": "--z"}}}),
    ("Axes are given as directions, not as angles", {"frames": {**BODY, "c": {"parent": "b", "angles": [0, 10, 0]}}}),
    ("Axes are given as directions, not as angles", {"frames": {**BODY, "c": {"parent": "b", "rotation": np.eye(3)}}}),
    ("An angle is turned into directions first", {"frames": {**BODY, "c": {"parent": "b", "axes": {"x": 4.0}}}}),
    ("c: axes gives the direction of each axis by its letter", {"frames": {**BODY, "c": {"parent": "b", "axes": "same"}}}),
    ('c: the axes of a frame are x, y and z, not "r"', {"frames": {**BODY, "c": {"parent": "b", "axes": {"r": "same"}}}}),
    ("c: its origin is three numbers without units", {"frames": {**BODY, "c": {"parent": "b", "origin": [1, 0, 0]}}}),
    ('whose units are "1" and not "m"', {"frames": {**BODY, "c": {"parent": "b", "axes": {"x": ([1, 0, 0], "m")}}}}),
    ('c: its origin is "p", which is not declared', {"frames": {**BODY, "c": {"parent": "b", "origin": "p"}}}),
    ("only a quantity", {"constants": {"p": (1.0, "m")}, "frames": {**BODY, "c": {"parent": "b", "origin": "p"}}}),
    ('c: its x axis is "p", which is declared and is no vector', {"constants": {"p": (1.0, "1")}, "frames": {**BODY, "c": {"parent": "b", "axes": {"x": "p"}}}}),
    ("does not have all of x, y and z",
     {"results": {"d": {"units": "1", "vector": ["x", "y"], "frame": "b"}}, "frames": {**BODY, "c": {"parent": "b", "axes": {"x": "d"}}}}),
    ("without a minus sign",
     {"results": {"d": {"units": "1", "vector": ["x", "y", "-z"], "frame": "b"}}, "frames": {**BODY, "c": {"parent": "b", "axes": {"x": "d"}}}}),
    ('a direction has the units "1"', {"results": {"d": vector("b", "m")}, "frames": {**BODY, "c": {"parent": "b", "axes": {"x": "d"}}}}),
    ('which is given in the frame "c"', {"results": {"p": vector("c", "m")}, "frames": {**BODY, "c": {"parent": "b", "origin": "p"}}}),
    ("which is no constant, quantity or vector", {"results": {"cl": {"units": "1", "reference_values": {"area": "Sref"}}}}),
    ("the reference value area is the name of a constant", {"results": {"cl": {"units": "1", "reference_values": {"area": 12.5}}}}),
    ('is "cl", which is itself', {"results": {"cl": {"units": "1", "reference_values": {"area": "cl"}}}}),
    ("a constant is made with constants", {"constants": {"k": {"value": 1.0, "units": "1", "reference_values": {"area": "a"}}}}),
    ('"same" says that a part is that of the parent', {"results": {"same": "1"}, "frames": {**BODY, "c": {"parent": "b", "origin": "same"}}}),
    ('"b" is declared twice', {"results": {"b": "1"}, "frames": BODY}),
    ('"f_x" is declared, and is also the x of f', {"results": {"f": vector("b", "N")}, "frames": {**BODY, "f_x": ""}}),
    ('"h_minus_z" is declared, and is also the -z of h',
     {"constants": {"h": {"value": [1.0], "units": "m", "vector": ["-z"], "frame": "b"}}, "results": {"h_minus_z": "1"}, "frames": BODY}),
    ("The numbers of the origin of c are a constant of that name",
     {"constants": {"c_origin": (1.0, "m")}, "frames": {**BODY, "c": {"parent": "b", "origin": ([1, 2, 3], "m")}}}),
    ("h: value needs 3 numbers, along x, y and z, not an array of 2 numbers", {"constants": {"h": vector("b", "m", value=[1, 2])}, "frames": BODY}),
    ("h: a constant is one number; in gamut/2 several are a vector", {"constants": {"h": {"value": [1, 2, 3], "units": "m"}}}),
    ("h: value needs 3 numbers, along x, y and z, not one", {"constants": {"h": vector("b", "m", value=1.0)}, "frames": BODY}),
    ("give the description of the frame", {"frames": {"b": 3}}),
    ("m: its coordinates are those of a frame", {"meshes": {"m": {"units": "m", "coordinates": ["x", "z"]}}}),
])
def test_what_a_declaration_is_refused_for(tmp_path, words, declared):
    refused(tmp_path, words, **declared)


@pytest.mark.parametrize("words, coordinates, points, about", [
    ("b does not say which of its axes r is the distance from", ["r", "x"], [[0, 1], [1, 1], [1, 2]], None),
    ("point 1 of m has r -1", ["r", "x"], [[1, 0], [-1, 1], [2, 1]], "x"),
    ("and with r goes only x", ["r", "z"], [[1, 0], [1, 1], [2, 1]], "x"),
    ("m: its points have 2 coordinates; say which of b", None, [[0, 1], [1, 1], [1, 2]], "x"),
    ("m: coordinates names x and z, and its points have 3", ["x", "z"], np.eye(3), "x"),
    ("they are of x, y and z in this order", ["z", "x"], [[0, 1], [1, 1], [1, 2]], "x"),
    ("they are of x, y and z in this order", ["r", "theta", "x"], np.eye(3), "x"),
])
def test_what_the_coordinates_of_a_mesh_are_refused_for(tmp_path, words, coordinates, points, about):
    mesh = {"units": "m", "frame": "b", **({} if coordinates is None else {"coordinates": coordinates})}
    refused(tmp_path, words, {"v": np.ones(3)}, mesh=triangle(points), frames={"b": {"cylindrical_axis": about}}, meshes={"m": mesh},
            results={"v": {"units": "1", "at": "node"}})


def test_a_later_run_is_checked_for_a_negative_r_too(tmp_path):
    with gamut.create(tmp_path / "s", format="gamut/2", inputs={"a": ONE}, frames={"b": {"cylindrical_axis": "x"}},
                      meshes={"m": {"units": "m", "frame": "b", "coordinates": ["r", "x"], "varies": "points"}}) as study:
        study.add_run({"a": 1.0}, mesh=triangle([[0, 1], [1, 1], [1, 2]]))
        with pytest.raises(gamut.GamutError, match="run 1: point 2 of m has r -2"):
            study.add_run({"a": 2.0}, mesh=triangle([[1, 0], [1, 1], [-2, 1]]))


def test_a_vector_on_a_mesh_is_along_what_there_is(tmp_path):
    flat = triangle([[0, 1], [1, 1], [1, 2]])
    mesh = {"m": {"units": "m", "frame": "b", "coordinates": ["x", "z"]}}
    field = {"units": "1", "at": "node"}
    refused(tmp_path, 'its coordinates are "x/z"', {"v": np.ones((3, 2))}, mesh=flat, frames=BODY, meshes=mesh,
            results={"v": {**field, "vector": ["x", "y"]}})
    refused(tmp_path, "the direction -z is one of a frame", {"v": np.ones((3, 2))}, mesh=flat, frames=BODY, meshes=mesh,
            results={"v": {**field, "vector": ["x", "-z"]}})
    refused(tmp_path, "with r and theta goes only x", {"v": np.ones((3, 3))}, mesh=flat, frames={"b": {"cylindrical_axis": "x"}}, meshes=mesh,
            results={"v": {**field, "vector": ["r", "theta", "y"], "frame": "b"}})
    # One that names the frame needs no such coordinate.
    with gamut.create(tmp_path / "s", format="gamut/2", inputs={"a": ONE}, frames=BODY, meshes=mesh,
                      results={"v": {**field, "vector": XYZ, "frame": "b"}}) as study:
        study.add_run({"a": 1.0, "v": np.ones((3, 3))}, mesh=flat)


@pytest.mark.parametrize("words, declared", [
    ("b: gamut/1 has no frames; use format gamut/2", {"frames": {"b": "x aft"}}),
    ("f: gamut/1 has no frames; use format gamut/2", {"results": {"f": {"units": "1", "component": "x", "frame": "b"}}}),
    ("f: gamut/1 has no frames; use format gamut/2", {"results": {"f": {"units": "1", "vector": XYZ, "frame": "b"}}}),
    ("f: gamut/1 has no reference values; use format gamut/2", {"results": {"f": {"units": "1", "reference_values": MADE}}}),
    ("f: gamut/1 has no constant that is a vector; use format gamut/2", {"constants": {"f": {"value": [1, 2, 3], "units": "1", "vector": XYZ}}}),
    ("mesh: gamut/1 has no frames; use format gamut/2", {"meshes": {"mesh": {"units": "m", "frame": "b"}}}),
])
def test_gamut_1_refuses_each_in_one_sentence(tmp_path, words, declared):
    refused(tmp_path, words, fmt="gamut/1", **declared)


# --- a column at a time ------------------------------------------------------------------------


def test_the_same_study_by_column(tmp_path):
    points = [(0, 0), (4, 0), (8, 3)]
    drag, lift = (np.array(v) for v in zip(*(wind_axes(*p) for p in points)))
    force = np.array([12.0, 3.0, 150.0])
    with gamut.create(tmp_path / "s", format="gamut/2", n_rows=3, constants={"sref": (12.5, "m2")},
                      frames={"body": "x aft, y to starboard, z up, origin at the nose"}) as study:
        study.add_frame("wind", parent="body", origin="same", axes={"x": "drag_direction", "z": "lift_direction"})
        study.add_quantity("alpha", "degree", [0.0, 4.0, 8.0], role="design")
        study.add_quantity("beta", "degree", [0.0, 0.0, 3.0], role="condition")
        study.add_quantity("cd", "1", drag @ force / 6250, role="result", frame="wind", component="x", reference_values=MADE)
        study.add_quantity("q", "Pa", [500.0] * 3, role="condition")
        study.add_quantity("force", "N", np.tile(force, (3, 1)), role="result", frame="body", vector=XYZ)
        # The vectors of a frame can come after it, and one that is wrong leaves nothing.
        with pytest.raises(gamut.GamutError, match="row ID 1: its x axis"):
            study.add_quantity("drag_direction", "1", drag * [[1], [2], [1]], frame="body", vector=XYZ)
        with pytest.raises(gamut.GamutError, match="drag_direction is the x axis of wind, so it is a vector"):
            study.add_quantity("drag_direction", "1", drag[:, 0])
        with pytest.raises(gamut.GamutError, match="drag_direction is the x axis of wind, so it is a vector"):
            study.add_label("drag_direction", ["a", "b", "c"])
        study.add_quantity("drag_direction", "1", iter([drag[:2], drag[2:]]), frame="body", vector=XYZ)
        with pytest.raises(gamut.GamutError, match='its z axis is "lift_direction", and the study has no vector of that name'):
            study.close()
        study.add_quantity("lift_direction", "1", lift, frame="body", vector=XYZ)
        study.add_quantity("cl", "1", lift @ force / 6250, role="result", frame="wind", component="z", reference_values=MADE)
    with gamut.open(tmp_path / "s") as study, gamut.open(wind(tmp_path / "by_run")) as runs:
        for name in ("wind", "cd", "cl", "force", "drag_direction", "lift_direction"):
            assert study.describe(name) == runs.describe(name)
            if name != "wind":
                np.testing.assert_allclose(study.values(name), runs.values(name), rtol=1e-15)
        assert str(study).split("\n")[-2:] == str(runs).split("\n")[-2:]


def test_frames_and_meshes_by_column(tmp_path):
    flat = triangle([[0, 1], [1, 1], [1, 2]])
    with gamut.create(tmp_path / "s", format="gamut/2", n_rows=2) as study:
        with pytest.raises(gamut.GamutError, match='wall: "duct" is not declared as a frame'):
            study.add_mesh("wall", flat, units="m", frame="duct", coordinates=["r", "x"])
        study.add_frame("duct", "the outlet at x = 1", cylindrical_axis="x")
        with pytest.raises(gamut.GamutError, match="duct.*already"):
            study.add_frame("duct")
        with pytest.raises(gamut.GamutError, match="wall: its points have 2 coordinates; say which of duct"):
            study.add_mesh("wall", flat, units="m", frame="duct")
        with pytest.raises(gamut.GamutError, match="never negative"):
            study.add_mesh("wall", triangle([[1, 0], [1, 1], [-2, 1]]), units="m", frame="duct", coordinates=["r", "x"])
        with pytest.raises(gamut.GamutError, match="never negative"):
            study.add_mesh("wall", [flat, triangle([[1, 0], [1, 1], [-2, 1]])], varies="mesh", units="m", frame="duct", coordinates=["r", "x"])
        study.add_mesh("wall", flat, units="m", frame="duct", coordinates=["r", "x"])
        study.add_mesh("moving", [flat, flat], varies="points", units="m", frame="duct", coordinates=["r", "x"])
        study.add_mesh("own", [flat, "failed"], varies="mesh", units="m", frame="duct", coordinates=["r", "x"])
        study.add_mesh("plain", flat, units="m")
        # Points that are a quantity, along the coordinates by their names.
        study.add_mesh("solved", flat, units="m", frame="duct", coordinates=["r", "x"], positions="at")
        values = np.stack([flat.points] * 2)                   # the order of a mesh and of a vector is one
        with pytest.raises(gamut.GamutError, match="never negative"):
            study.add_quantity("at", "m", -values, mesh="solved", vector=["r", "x"], role="result")
        study.add_quantity("at", "m", values, mesh="solved", vector=["r", "x"], role="result")
        study.add_frame("hinge", parent="duct", origin=([1.0, 0.0, 2.0], "m"), axes={"x": "same"})
        with pytest.raises(gamut.GamutError, match="has the length 3"):
            study.add_frame("other", parent="duct", axes={"x": [3, 0, 0]})
        study.add_frame("other", parent="duct", axes={"x": [0, 1, 0]})
    with gamut.open(tmp_path / "s") as study:
        assert study.names("frames") == ["duct", "hinge", "other"] and study.values("hinge_origin").tolist() == [1, 0, 2]
        assert {m: study.describe(m).coordinates for m in study.names("meshes")} == \
            {"wall": ["r", "x"], "moving": ["r", "x"], "own": ["r", "x"], "plain": None, "solved": ["r", "x"]}
        np.testing.assert_array_equal(study.mesh("solved", row=1).points, flat.points)
        assert study.mesh("solved", reference=True).frame == "duct" and study.mesh("plain").frame is None


def test_add_frame_is_for_columns(tmp_path):
    with pytest.raises(gamut.GamutError, match="this study is written run by run"):
        with gamut.create(tmp_path / "s", format="gamut/2", inputs={"a": ONE}) as study:
            study.add_frame("body")


# --- later versions, models and other programs ----------------------------------------------------


def test_a_revision_has_the_same_frames_or_is_refused(tmp_path):
    wind(tmp_path / "a", file_id="wing", revision=1)
    drag, lift = wind_axes(2, 0)
    result, body = {"role": "result"}, {"frame": "body", "vector": XYZ}

    def one_more(path, words="x aft, y to starboard, z up, origin at the nose", **frame):
        with gamut.create(path, format="gamut/2", row_ids=[7], constants={"sref": (12.5, "m2")}, frames={"body": words, "wind": {
                "parent": "body", "origin": "same", "axes": {"x": "drag_direction", "z": "lift_direction"}, **frame}}) as study:
            for name, units, value, words in (("alpha", "degree", [2.0], {"role": "design"}), ("beta", "degree", [0.0], {"role": "condition"}),
                                              ("q", "Pa", [500.0], {"role": "condition"}), ("force", "N", [[1.0, 2, 3]], {**result, **body}),
                                              ("cd", "1", [0.1], {**result, "frame": "wind", "component": "x", "reference_values": MADE}),
                                              ("cl", "1", [0.2], {**result, "frame": "wind", "component": "z", "reference_values": MADE}),
                                              ("drag_direction", "1", [drag], body), ("lift_direction", "1", [lift], body)):
                study.add_quantity(name, units, value, **words)
        return exchange.open_study(path)

    with gamut.open(tmp_path / "a") as base:
        with one_more(tmp_path / "other", cylindrical_axis="x") as batch, \
                pytest.raises(gamut.GamutError, match="its cylindrical axis is not stated in the base and \"x\" in the batch"):
            base.create_revision(batch, 2, tmp_path / "no")
        for words in ("", "x aft, z down"):
            with one_more(tmp_path / f"words{len(words)}", words) as batch, pytest.raises(gamut.GamutError, match="frame/body: its description is") as e:
                base.create_revision(batch, 2, tmp_path / "no")
            assert e.value.rule == "R3"
        with one_more(tmp_path / "more") as batch:
            base.create_revision(batch, 2, tmp_path / "both")
    with gamut.open(tmp_path / "both") as study:
        assert study.n_rows == 4 and study.describe("wind").axes["z"] == "lift_direction"
        np.testing.assert_allclose(study.values("lift_direction", rows=3), lift)


NOSE = "x aft, y to starboard, z up, origin at the nose"


def test_late_results_bring_their_frame(tmp_path):
    wind(tmp_path / "a", file_id="wing", revision=1)
    with gamut.open(tmp_path / "a") as base:
        version = base.describe().version_id
    late = {"format": "gamut/2", "row_ids": [0, 1, 2], "computed_from_version_id": version}
    with gamut.create(tmp_path / "late", frames={"body": NOSE, "tail": {"parent": "body", "origin": ([9.0, 0, 1], "m"), "axes": {"x": "same"}}}, **late) as study:
        study.add_quantity("tail_load", "N", [1.0, 2, 3], role="result", frame="tail", component="-x", reference_values={"moment_center": "tail_origin"})
        study.add_quantity("side", "N", [1.0, 2, 3], role="result", frame="body", component="y")
    with gamut.create(tmp_path / "wrong", frames={"body": {"cylindrical_axis": "x", "description": NOSE}}, **late) as study:
        study.add_quantity("side", "N", [1.0, 2, 3], role="result", frame="body", component="y")
    with gamut.open(tmp_path / "a") as base:
        with exchange.open_study(tmp_path / "late") as results:
            base.add_results(results, 2, tmp_path / "whole")
        with exchange.open_study(tmp_path / "wrong") as results, pytest.raises(gamut.GamutError, match="its cylindrical axis is not stated in the base"):
            base.add_results(results, 2, tmp_path / "no")
    with gamut.open(tmp_path / "whole") as study:
        assert study.names("frames") == ["body", "wind", "tail"] and study.values("tail_origin").tolist() == [9, 0, 1]
        assert study.describe("tail_load").component == "-x" and study.describe("body").description.startswith("x aft")


def test_a_file_for_3_0_leaves_them_out_and_says_so(tmp_path, capfd):
    sections(tmp_path / "s")
    exchange.repack(tmp_path / "s", tmp_path / "old", for_reader="3.0")
    assert 'the frames "duct", "body"' in capfd.readouterr().err
    with gamut.open(tmp_path / "old") as study:
        assert study.names("frames") == [] and study.values("u_theta").shape == (1, 3) and study.describe("wall").frame is None
    exchange.repack(tmp_path / "s", tmp_path / "again")
    with gamut.open(tmp_path / "s") as study, gamut.open(tmp_path / "again") as again:
        assert str(study).split("\n")[1:] == str(again).split("\n")[1:]


def test_a_model_and_its_prediction(tmp_path):
    """The contract declares its frame with the calls of gamut.exchange."""
    with exchange.new_study() as layout:
        layout.set_rows(np.empty(0, np.int64))
        layout.add_frame("body", "x aft")
        layout.add_frame("wind", parent="body", axes={"x": "same", "z": [0, 0, 1]})
        layout.add_quantity("alpha", "degree", np.empty(0), role="design", lower=0.0, upper=8.0)
        layout.add_quantity("force", "N", np.empty((0, 3)), role="result", frame="body", vector=XYZ)
        layout.add_quantity("cl", "1", np.empty(0), role="result", frame="wind", component="z")
        assert layout.names(exchange.FRAMES) == ["body", "wind"]
        assert layout.frame("wind") == {"parent": "body", "axes": {"x": "same", "z": "wind_z_axis"}} and layout.frame("body") == {}
        operation = exchange.Operation("solve", "tests.none", ["alpha"],
                                       {"force_x": "force_x", "force_y": "force_y", "force_z": "force_z", "cl": "cl"})
        layout.create_contract("model", 1, [operation], tmp_path / "model")
    with gamut.create(tmp_path / "query", format="gamut/2", inputs={"alpha": ALPHA}, file_id="query", revision=1) as study:
        study.add_run({"alpha": 2.0})
    with exchange.open_contract(tmp_path / "model") as model, exchange.open_study(tmp_path / "query") as query:
        with model.prepare_request(query, np.array([0]), "prediction", 1) as request:
            answers = [exchange.Answer(e.result, e.units, e.dimensions, None, np.array([float(k)])) for k, e in enumerate(request.expected())]
            request.publish(request.rows(), answers, tmp_path / "prediction")
    with gamut.open(tmp_path / "prediction") as study:
        assert study.describe("wind").parent == "body" and study.describe("cl").component == "z"
        assert study.values("force").tolist() == [[0, 1, 2]]


def test_a_model_and_a_query_with_other_axes(tmp_path, capfd):
    """What the query says of its axes is refused, or told and refused with strict, never passed over."""
    def declared(study, words="x aft, z up", point=("x", "body"), lift=None, rows=0,
                 columns=None, along="z"):
        study.add_frame("body", words)
        study.add_frame("wing", parent="body", origin=([1.0, 0, 0], "m"))
        study.add_frame("wind", parent="body", axes={along: "lift"})
        if point:
            study.add_constant("point", "m", np.array(2.05))
            study.set_frame_component("point", None, point[1], point[0])
        study.add_quantity("alpha", "degree", np.arange(1.0, rows + 1), role="design", lower=0.0, upper=8.0)
        if columns:
            for k, name in enumerate(columns):
                study.add_quantity(name, "1", lift[:, k].copy())
                study.set_frame_component(name, "lift", "body", XYZ[k])
        elif lift is not None:
            study.add_quantity("lift", "1", lift, frame="body", vector=XYZ)

    with exchange.new_study() as layout:
        layout.set_rows(np.empty(0, np.int64))
        declared(layout, lift=np.empty((0, 3)))
        layout.add_quantity("cl", "1", np.empty(0), role="result", frame="wind", component="z")
        layout.create_contract("model", 1, [exchange.Operation("solve", "tests.none", ["alpha"], {n: n for n in ("lift_x", "lift_y", "lift_z", "cl")})],
                               tmp_path / "model")
    axes = np.array([[-0.1, 0, 0.995], [0, 0, 1.0]])
    model = exchange.open_contract(tmp_path / "model")

    def ask(name, **words):
        with exchange.new_study() as query:
            query.set_rows(np.arange(2))
            declared(query, rows=2, **words)
            query.set_text("file_id", "query"), query.set_revision(1)
            query.create(tmp_path / name)
        query = exchange.open_study(tmp_path / name)

        def publish(**how):
            with model.prepare_request(query, np.arange(2), "prediction", 1, **how) as request:
                given = {"lift_x": axes[:, 0], "lift_y": axes[:, 1], "lift_z": axes[:, 2], "cl": np.ones(2)}
                capfd.readouterr()
                request.publish(request.rows(), [exchange.Answer(e.result, e.units, e.dimensions, None, given[e.result].copy()) for e in request.expected()],
                                tmp_path / f"{name}-{len(how)}")
                return " ".join(request.remarks()), capfd.readouterr().err
        return publish

    told, late = ask("same", lift=axes)(strict=True)
    assert told == "" == late
    for name, point, words in (("frame", ("x", "wing"), 'along x of the frame "wing" in the query and along x of the frame "body"'),
                               ("sign", ("-x", "body"), 'along -x of the frame "body" in the query')):
        with pytest.raises(gamut.GamutError, match=words) as e:
            ask(name, lift=axes, point=point)()
        assert e.value.rule == "P2"
    with pytest.raises(gamut.GamutError, match="body"):
        ask("silent", lift=axes, words=None)(strict=True)
    assert "body" in ask("silent-told", lift=axes, words=None)()[0]
    with pytest.raises(gamut.GamutError, match='body is described as "x aft, z down" in the query and as "x aft, z up" in the model') as e:
        ask("down", lift=axes, words="x aft, z down")()
    assert e.value.rule == "P2"
    turned = ask("turned", lift=axes * [-1, 1, 1])
    assert "the query states other values than the model computes" in turned()[1]
    with pytest.raises(gamut.GamutError, match='the query states other values than .*"lift_x" 0.1 and -0.1 in row ID 0') as e:
        turned(strict=True)
    assert e.value.rule == "P2" and not (tmp_path / "turned-1").exists()
    columns = ["north", "east", "up"]
    assert ask("renamed", lift=axes, columns=columns)(strict=True) == ("", "")
    with pytest.raises(gamut.GamutError, match="lift_x.*row ID 0"):
        ask("renamed-turned", lift=axes * [-1, 1, 1], columns=columns)(strict=True)
    assert not (tmp_path / "renamed-turned-1").exists()
    with pytest.raises(gamut.GamutError, match="lift"):
        ask("swapped", lift=axes, columns=["lift_y", "lift_x", "lift_z"])()
    with pytest.raises(gamut.GamutError, match="lift"):
        ask("other-axis", lift=axes, along="y")()


@pytest.mark.parametrize("query_only", [False, True])
def test_the_basis_of_an_independent_measurement_is_compared(tmp_path, capfd, query_only):
    def declare(s, n, direction):
        s.set_rows(np.arange(n))
        s.add_frame("body", "x aft, z up")
        s.add_quantity("fuel", "kg", np.ones(n), role="condition", lower=0., upper=20.)
        center = [500000., 5300000., 400.] if query_only else [3., 0., 0.]
        s.add_quantity("cg", "m", np.array([center] * n).reshape(n, 3), role="result", vector=XYZ, frame="body")
        s.add_quantity("moment", "N m", np.ones((n, 3)), role="result", vector=XYZ, frame="body",
                       reference_values={"moment_center": "cg"} if n or not query_only else {})
        s.add_quantity("force", "N", np.ones((n, 3)), role="result", vector=["x", "y", direction], frame="body")

    with exchange.new_study() as layout:
        declare(layout, 0, "z")
        outputs = {f"{v}_{a}": f"{v}_{a}" for v in ("cg", "moment", "force") for a in XYZ}
        layout.create_contract("m", 1, [exchange.Operation("o", "t", ["fuel"], outputs)], tmp_path / "model")
    with exchange.new_study() as query:
        declare(query, 2, "-z")
        query.set_text("file_id", "q")
        query.set_revision(1)
        query.add_label("flaps", ["up", "down"])
        query.create(tmp_path / "query")
    with exchange.open_contract(tmp_path / "model") as model, exchange.open_study(tmp_path / "query") as query:
        request = model.prepare_request(query, np.array([1, 0]), "p", 1, strict=True)
    with request:
        remarks = " ".join(request.remarks())
        assert "force" in remarks and "-z" in remarks and "flaps" in remarks
        capfd.readouterr()
        values = {"cg_x": [1., 3.], "cg_y": [0., 0.], "cg_z": [0., 0.]}
        if query_only:
            values = {"cg_x": [500000.] * 2, "cg_y": [5300000.] * 2, "cg_z": [405., 400.]}
        request.publish(request.rows(), [exchange.Answer(e.result, e.units, e.dimensions, None,
                                                        np.array(values.get(e.result, [9., 9.]))) for e in request.expected()],
                        tmp_path / "prediction")
        notice = capfd.readouterr().err
        assert ("cg_z" if query_only else "cg_x") in notice and "row ID 1" in notice and "row ID 0" not in notice
    with gamut.open(tmp_path / "prediction") as saved:
        np.testing.assert_array_equal(saved.values("cg_x"), values["cg_x"])


def test_a_measurement_cannot_change_the_strict_input_check(tmp_path, capfd):
    def declare(s, n):
        s.set_rows(np.arange(n))
        s.add_frame("body", "x aft, z up")
        s.add_quantity("cg", "m", np.array([[1., 2., 0.]] * n).reshape(n, 3), vector=XYZ, frame="body")
        s.add_quantity("a", "1", np.ones(n), role="condition", lower=0., upper=2., reference_values={"length": "cg_x"})
        s.add_quantity("m", "N m", np.ones(n), role="result", reference_values={"moment_center": "cg"})

    with exchange.new_study() as layout:
        declare(layout, 0)
        outputs = {name: name for name in ("cg_x", "cg_y", "cg_z", "m")}
        layout.create_contract("m", 1, [exchange.Operation("o", "t", ["a"], outputs)], tmp_path / "model")
    with exchange.new_study() as query:
        declare(query, 1)
        query.set_text("file_id", "q")
        query.set_revision(1)
        query.create(tmp_path / "query")
    with exchange.open_contract(tmp_path / "model") as model, exchange.open_study(tmp_path / "query") as query:
        request = model.prepare_request(query, np.array([0]), "p", 1, strict=True)

    def give(x, name):
        values = {"cg_x": x, "cg_y": 3., "cg_z": 0., "m": 5.}
        request.publish(request.rows(), [exchange.Answer(e.result, e.units, e.dimensions, None,
                                                        np.array([values[e.result]])) for e in request.expected()],
                        tmp_path / name)

    with request:
        with pytest.raises(gamut.GamutError, match="cg_x"):
            give(2., "wrong")
        capfd.readouterr()
        give(1., "right")
        assert "cg_y" in capfd.readouterr().err
        assert (tmp_path / "right").exists() and not (tmp_path / "wrong").exists()


@pytest.mark.parametrize("shared", [False, True])
def test_an_unused_frame_does_not_make_its_origin_an_input(tmp_path, capfd, shared):
    def declare(s, n):
        s.set_rows(np.arange(n))
        s.add_frame("body", "x aft, z up")
        s.add_quantity("d", "1", np.array([[1., 0., 0.]] * n).reshape(n, 3), vector=XYZ, frame="body",
                       role="condition", lower=-1., upper=1.)
        s.add_quantity("cg", "m", np.ones((n, 3)), role="result", vector=XYZ, frame="body")

    with exchange.new_study() as layout:
        declare(layout, 0)
        if shared:
            layout.add_frame("display", parent="body", origin="cg", axes={"x": "d"})
        outputs = {f"cg_{a}": f"cg_{a}" for a in XYZ}
        layout.create_contract("m", 1, [exchange.Operation("o", "t", ["d_x", "d_y", "d_z"], outputs)], tmp_path / "model")
    with exchange.new_study() as query:
        declare(query, 1)
        query.add_frame("display", parent="body", origin="cg", axes={"x": "d"})
        query.set_text("file_id", "q")
        query.set_revision(1)
        query.create(tmp_path / "query")
    with exchange.open_contract(tmp_path / "model") as model, exchange.open_study(tmp_path / "query") as query:
        request = model.prepare_request(query, np.array([0]), "p", 1, strict=True)
    with request:
        capfd.readouterr()
        request.publish(request.rows(), [exchange.Answer(e.result, e.units, e.dimensions, None, np.zeros(1))
                                        for e in request.expected()], tmp_path / "ok")
        assert "cg_x" not in capfd.readouterr().err


@pytest.mark.parametrize("offset", [(0., 0.), (500000., 5300000.)])
@pytest.mark.parametrize("origin", ["frame", "moment_center"])
def test_a_translation_cannot_hide_a_different_position(tmp_path, capfd, offset, origin):
    def declare(s, n):
        s.set_rows(np.array([7, 12][:n], dtype=np.int64))
        s.add_frame("map", "x east, y north, z up")
        s.add_quantity("pos", "m", np.array([[*offset, 400.]] * n).reshape(n, 3), vector=XYZ, frame="map")
        basis = {"reference_values": {"moment_center": "pos"}}
        if origin == "frame":
            s.add_frame("local", parent="map", origin="pos", axes={a: "same" for a in XYZ})
            basis = {"frame": "local", "component": "y"}
        s.add_quantity("moment", "N m", np.ones(n), role="condition", lower=0., upper=2., **basis)

    with exchange.new_study() as layout:
        declare(layout, 0)
        outputs = {f"pos_{a}": f"pos_{a}" for a in XYZ}
        layout.create_contract("m", 1, [exchange.Operation("o", "t", ["moment"], outputs)], tmp_path / "model")
    with exchange.new_study() as query:
        declare(query, 2)
        query.set_text("file_id", "q")
        query.set_revision(1)
        query.create(tmp_path / "query")

    def publish(name, height, strict):
        values = {"pos_x": np.full(2, offset[0]), "pos_y": np.full(2, offset[1]), "pos_z": np.broadcast_to(height, 2)}
        with (exchange.open_contract(tmp_path / "model") as model,
              exchange.open_study(tmp_path / "query") as q,
              model.prepare_request(q, q.rows(), "p", 1, strict=strict) as request):
            answers = [exchange.Answer(e.result, e.units, e.dimensions, None, values[e.result].copy())
                       for e in request.expected()]
            request.publish(request.rows(), answers, tmp_path / name)

    publish("same", 400., True)
    capfd.readouterr()
    publish("reported", [405., 406.], False)
    notice = capfd.readouterr().err
    assert "2 rows differ" in notice and "pos_z" in notice and "row ID 12" in notice
    with pytest.raises(gamut.GamutError, match="pos_z.*row ID 7") as refused:
        publish("refused", 405., True)
    assert refused.value.rule == "P2" and not (tmp_path / "refused").exists()
    with pytest.raises(gamut.GamutError, match="pos_z.*row ID 7"):
        publish("rounded", np.nextafter(400., 401.), True)


@pytest.mark.parametrize("query_dtype,answer_dtype", [(np.int64, np.int64), (np.int64, np.float64), (np.float64, np.int64)])
def test_integer_positions_compare_without_rounding(tmp_path, query_dtype, answer_dtype):
    def declare(s, n, dtype):
        s.set_rows(np.arange(n))
        s.add_frame("base", "x along the rail")
        x = np.full((n, 1), 2**53 + int(dtype == np.int64), dtype=dtype)
        s.add_quantity("pos", "nm", x, dtype=np.dtype(dtype).name, vector=["x"], frame="base")
        s.add_quantity("moment", "N m", np.ones(n), role="condition", lower=0., upper=2.,
                       reference_values={"moment_center": "pos"})

    with exchange.new_study() as layout:
        declare(layout, 0, answer_dtype)
        layout.create_contract("m", 1, [exchange.Operation("o", "t", ["moment"], {"pos_x": "pos_x"})], tmp_path / "m")
    with exchange.new_study() as query:
        declare(query, 1, query_dtype)
        query.set_text("file_id", "q")
        query.set_revision(1)
        query.create(tmp_path / "q")
    with (exchange.open_contract(tmp_path / "m") as model,
          exchange.open_study(tmp_path / "q") as query,
          model.prepare_request(query, query.rows(), "p", 1, strict=True) as request):
        e, = request.expected()
        values = np.array([2**53 + int(query_dtype == np.float64)], dtype=answer_dtype)
        answer = exchange.Answer(e.result, e.units, e.dimensions, None, values)
        with pytest.raises(gamut.GamutError, match="pos_x.*9007199254740993.*row ID 0") as refused:
            request.publish(request.rows(), [answer], tmp_path / "p")
        assert refused.value.rule == "P2" and not (tmp_path / "p").exists()


def test_a_constant_axis_can_have_different_column_names(tmp_path):
    def declare(s, n, columns, sign):
        s.set_rows(np.arange(n))
        s.add_frame("body", "x aft, z up")
        s.add_frame("wind", parent="body", axes={"z": "lift"})
        for name, axis, value in zip(columns, XYZ, [0., 0., sign]):
            s.add_constant(name, "1", np.array(value))
            s.set_frame_component(name, "lift", "body", axis)
        s.add_quantity("a", "1", np.ones(n), role="condition", lower=0., upper=2.)

    with exchange.new_study() as layout:
        declare(layout, 0, ["lift_x", "lift_y", "lift_z"], 1.)
        layout.add_quantity("cl", "1", np.empty(0), frame="wind", component="z")
        layout.create_contract("m", 1, [exchange.Operation("o", "t", ["a"], {"cl": "cl"})], tmp_path / "model")
    for name, sign in (("up", 1.), ("down", -1.), ("described", 1.)):
        with exchange.new_study() as query:
            declare(query, 1, ["north", "east", "up"], sign)
            if name == "described":
                query.set_description("up", "measured direction")
            query.set_text("file_id", "q")
            query.set_revision(1)
            query.create(tmp_path / name)
        with exchange.open_contract(tmp_path / "model") as model, exchange.open_study(tmp_path / name) as query:
            if name == "described":
                with pytest.raises(gamut.GamutError, match="lift_z"):
                    model.prepare_request(query, np.array([0]), "p", 1, strict=True)
            elif sign == 1.:
                with model.prepare_request(query, np.array([0]), "p", 1, strict=True) as request:
                    assert request.remarks() == []
            else:
                with pytest.raises(gamut.GamutError, match="lift"):
                    model.prepare_request(query, np.array([0]), "p", 1, use_model_constants=True)


@pytest.mark.parametrize("shared", [False, True])
def test_an_axis_with_an_input_component_uses_its_whole_length(tmp_path, shared):
    def declare(s, n):
        s.set_rows(np.arange(n))
        s.add_frame("body", "x aft, z up")
        if shared or not n:
            s.add_frame("wind", parent="body", axes={"x": "d"})
        for axis, v in zip(XYZ, [1., 0., 0.]):
            s.add_quantity("d_" + axis, "1", np.full(n, v))
            s.set_frame_component("d_" + axis, "d", "body", axis)
        s.declare_input("d_x", "condition", (-1., 1.))

    with exchange.new_study() as layout:
        declare(layout, 0)
        layout.create_contract("m", 1, [exchange.Operation("o", "t", ["d_x"], {"d_y": "y", "d_z": "z"})], tmp_path / "model")
    with exchange.new_study() as query:
        declare(query, 1)
        query.set_text("file_id", "q")
        query.set_revision(1)
        query.create(tmp_path / "query")
    with exchange.open_contract(tmp_path / "model") as model, exchange.open_study(tmp_path / "query") as query:
        request = model.prepare_request(query, np.array([0]), "p", 1, strict=True)
    with request:
        def give(y):
            request.publish(request.rows(), [exchange.Answer(e.result, e.units, e.dimensions, None,
                                            np.array([y if e.result == "d_y" else 0.])) for e in request.expected()], tmp_path / "p")

        with pytest.raises(gamut.GamutError, match="d_y"):
            give(2e-6)
        give(5e-7)
    assert (tmp_path / "p").exists()


def test_missing_and_different_computed_references_on_selected_rows(tmp_path, capfd):
    with exchange.new_study() as layout:
        layout.add_quantity("cp", "1", np.empty(0), role="condition", lower=-1., upper=1.)
        layout.add_quantity("q", "Pa", np.empty(0))
        layout.set_reference_values("cp", {"dynamic_pressure": "q"})
        layout.create_contract("m", 1, [exchange.Operation("o", "t", ["cp"], {"q": "q"})], tmp_path / "model")
    with gamut.create(tmp_path / "query", format="gamut/2", file_id="q", revision=1,
                      inputs={"cp": {**ONE, "role": "condition", "reference_values": {"dynamic_pressure": "q"}}},
                      results={"q": "Pa"}) as s:
        for row, value in enumerate([500., "withheld", 500., 500.]):
            s.add_run({"cp": .5, "q": value}, row_id=row)

    def publish(name, rows, values, strict=True):
        with exchange.open_contract(tmp_path / "model") as model, exchange.open_study(tmp_path / "query") as query:
            request = model.prepare_request(query, np.array(rows), "p", 1, strict=strict)
        with request:
            e, = request.expected()
            capfd.readouterr()
            request.publish(request.rows(), [exchange.Answer("q", e.units, e.dimensions, None, np.array(values))], tmp_path / name)
            return capfd.readouterr().err

    assert publish("subset", [3, 0], [500., 500.]) == ""
    with pytest.raises(gamut.GamutError, match="withheld.*row ID 1") as e:
        publish("strict", [0, 1], [500., 900.])
    assert e.value.rule == "P2" and not (tmp_path / "strict").exists()
    notice = publish("prediction", [0, 1, 3, 2], [501., 900., 9000., 502.], False)
    assert "withheld" in notice and "row ID 1" in notice and "3 rows" in notice and "9000" in notice and "row ID 3" in notice


def test_a_frame_that_neither_the_model_nor_the_query_describes(tmp_path):
    def of(study, rows):
        study.set_rows(np.arange(rows))
        study.add_frame("body")
        study.add_quantity("push", "N", np.arange(float(rows)), role="condition", lower=0.0, upper=9.0, frame="body", component="z")
        return study

    with of(exchange.new_study(), 0) as layout:
        layout.add_quantity("cl", "1", np.empty(0), role="result", frame="body", component="z")
        layout.create_contract("model", 1, [exchange.Operation("solve", "tests.none", ["push"], {"cl": "cl"})], tmp_path / "model")
    with of(exchange.new_study(), 2) as query:
        query.set_text("file_id", "query"), query.set_revision(1)
        query.create(tmp_path / "query")
    model, query = exchange.open_contract(tmp_path / "model"), exchange.open_study(tmp_path / "query")
    words = 'neither the query nor the model says in words where the axes of "body" point'
    with model.prepare_request(query, np.arange(2), "prediction", 1) as request:
        assert words in " ".join(request.remarks())
    with pytest.raises(gamut.GamutError, match=words):
        model.prepare_request(query, np.arange(2), "prediction", 1, strict=True)


def test_print_says_what_a_coefficient_was_made_with_or_that_nothing_is_said(tmp_path):
    made = {"area": "sref"}
    with gamut.create(tmp_path / "s", format="gamut/2", frames={"body": "z up"}, constants={"sref": (2.0, "m2")},
                      results={"cl": {"units": "1", "frame": "body", "component": "z", "reference_values": made},
                               "cm": {"units": "1", "frame": "body", "component": "y"}, "f": {"units": "N", "frame": "body", "component": "z"},
                               "eta": "1"}) as s:
        s.add_run({"cl": 1.0, "cm": 1.0, "f": 1.0, "eta": 0.5})
    lines = {line.split()[1 if line.split()[0] == "results" else 0]: line for line in str(gamut.open(tmp_path / "s")).split("\n") if "per row" in line}
    assert lines["cl"].endswith("along z of body; made with area sref") and lines["cm"].endswith("along y of body; no reference values")
    assert lines["f"].endswith("along z of body") and lines["eta"].endswith("one per row")


def test_what_two_files_leave_out_of_their_frames(tmp_path, capfd):
    """What gives a number its meaning is the same in both, and what one of them leaves out counts."""
    def study(name, words, results, runs, frames=None):
        with gamut.create(tmp_path / name, format="gamut/2", inputs={"a": ONE}, results=results, frames={"body": words, **(frames or {})}) as s:
            for row, run in runs.items():
                s.add_run({"a": float(row), **run}, row_id=row)
        return gamut.open(tmp_path / name)

    force = {"units": "N", "component": "z", "frame": "body"}
    for k, (one, two) in enumerate((("", "z down"), ("z up", ""), ("z up", "z down"))):
        base = study(f"a{k}", one, {"f": force}, {0: {"f": 1.0}})
        for call, late in ((base.create_revision, study(f"b{k}", two, {"f": force}, {1: {"f": 1.0}})),
                           (lambda *a: base.add_results(*a, assume_same_study=True), study(f"c{k}", two, {"g": force}, {0: {"g": 1.0}}))):
            with pytest.raises(gamut.GamutError, match="frame/body: its description is") as e:
                call(late, 2, tmp_path / "no")
            assert e.value.rule == "R3"
    # Neither says where the axes point, or what a coefficient is made with.
    capfd.readouterr()
    study("d", "", {"f": force}, {0: {"f": 1.0}}).create_revision(study("e", "", {"f": force}, {1: {"f": 1.0}}), 2, tmp_path / "f")
    assert 'neither file says in words where the axes of "body" point' in capfd.readouterr().err
    cl = {**force, "units": "1"}
    study("g", "z up", {"cl": cl}, {0: {"cl": 1.0}}).create_revision(study("h", "z up", {"cl": cl}, {1: {"cl": 1.0}}), 2, tmp_path / "i")
    assert 'neither file gives reference values for "cl"' in capfd.readouterr().err


def test_a_join_reports_each_shared_frame_in_use_once(tmp_path, capfd):
    frames = {"body": {}, "wind": {"parent": "body"}, "unused": {}}
    gust = {"units": "m s-1", "role": "condition", "frame": "wind", "component": "x"}
    force = {"units": "N", "frame": "wind", "component": "z", "description": "Normal force."}

    def write(name, row, *, inputs=None, meshes=None, results=None):
        with gamut.create(tmp_path / name, inputs={"a": ONE, **(inputs or {})}, frames=frames,
                          meshes=meshes, results=results) as s:
            run = {"a": 1., **{k: 2. for k in (inputs or {})}, **{k: 3. for k in (results or {})}}
            s.add_run(run, row_id=row, mesh=gamut.Mesh(np.eye(3)) if meshes else None)
        return gamut.open(tmp_path / name)

    for k, options in enumerate((dict(inputs={"gust": gust}), dict(meshes={"wing": {"units": "m", "frame": "wind"}}),
                                 dict(results={"f": force, "g": force}))):
        with write(f"a{k}", 1, **options) as a, write(f"b{k}", 2, **options) as b:
            capfd.readouterr()
            a.create_revision(b, 2, tmp_path / f"c{k}")
            text = capfd.readouterr().err
            assert text.count('axes of "body"') == 1 and text.count('orientation of "wind"') == 1 and "unused" not in text
    with write("d", 1, results={"f": force}) as a, write("e", 1, results={"g": force}) as b:
        capfd.readouterr()
        a.add_results(b, 2, tmp_path / "f", assume_same_study=True)
        text = capfd.readouterr().err
        assert text.count('axes of "body"') == 1 and text.count('orientation of "wind"') == 1 and "unused" not in text


def test_a_join_distinguishes_missing_descriptions_from_checked_references(tmp_path, capfd):
    for row in (1, 2):
        with gamut.create(tmp_path / str(row), constants={"rho": (998., "kg m-3")},
                          results={"cp": {"units": "1", "reference_values": {"density": "rho"}}}) as s:
            s.add_run({"cp": .1}, row_id=row)
    with gamut.open(tmp_path / "1") as a, gamut.open(tmp_path / "2") as b:
        capfd.readouterr()
        a.create_revision(b, 2, tmp_path / "out")
        text = capfd.readouterr().err
        assert 'neither file describes "cp"' in text and "reference values are taken" not in text


def test_a_value_comes_with_what_gives_it_its_meaning_and_the_other_way(tmp_path):
    wind = {"body": "z up", "wind": {"parent": "body", "axes": {"x": "drag", "z": "lift"}}}
    made = {"cl": {"units": "1", "component": "z", "frame": "wind", "reference_values": {"dynamic_pressure": "q"}}, "q": {"units": "Pa", "description": "of the run"}}

    def study(name, **run):
        run = {"cl": "not observed", "q": "not observed", "drag": "not observed", "lift": "not observed", **run}
        with gamut.create(tmp_path / name, format="gamut/2", inputs={"a": ONE}, results=made, frames=wind) as s:
            s.add_run({"a": 1.0, **run})
        return gamut.open(tmp_path / name)

    def late(k, base, results):
        base.add_results(results, 2, tmp_path / f"out{k}", assume_same_study=True)

    axes = {"drag": [1.0, 0, 0], "lift": [0, 0, 1.0]}
    base = study("a", cl=0.4)
    for k, run in enumerate(({"q": 777.0}, {"lift": [0, 0, 1.0]}, axes)):
        with pytest.raises(gamut.GamutError, match='leave out values of quantity/cl that the base has there. "cl" depends on') as e:
            late(k, base, study(f"b{k}", **run))
        assert e.value.rule == "R5"
        late(k + 10, base, study(f"c{k}", cl=0.4, **run))              # repeated, so it is of that run
    base = study("d", q=500.0, **axes)
    for k, run in enumerate(({"q": 500.0}, axes, {"q": 500.0, "lift": axes["lift"]})):
        with pytest.raises(gamut.GamutError, match="that the base has there. .* depends on"):
            late(k + 20, base, study(f"e{k}", cl=0.4, **run))
    late(30, base, study("f", cl=0.4, q=500.0, **axes))
    # The axes of one frame are of one run.
    with pytest.raises(gamut.GamutError, match="quantity/drag_x"):
        late(31, study("g", drag=axes["drag"]), study("h", lift=axes["lift"]))


def test_the_calls_of_gamut_exchange(tmp_path):
    with exchange.new_study() as s:
        s.set_rows(np.array([3, 4]))
        s.add_frame("duct", cylindrical_axis="x")
        s.add_support("wall", "m", np.array([0, 1]), np.array([[0.0, 1.0], [1.0, 1.0]]))
        assert s.support_frame("wall") is None
        s.set_support_frame("wall", "duct", ["r", "x"])
        s.add_constant("sref", "m2", np.array(2.0))
        s.add_quantity("load", "N", np.array([1.0, 2.0]))
        assert s.frame_component("load") is None and s.reference_values("load") == {}
        s.set_frame_component("load", None, "duct", "-z")
        s.set_reference_values("load", {"area": "sref"})
        with pytest.raises(gamut.GamutError, match="has no frame|does not have"):
            s.set_frame_component("load", None, "dcut", "z")
        s.create(tmp_path / "s")
    with exchange.open_study(tmp_path / "s") as s:
        assert s.support_frame("wall") == ("duct", ["r", "x"]) and s.frame_component("load") == (None, "duct", "-z")
        assert s.reference_values("load") == {"area": "sref"} and s.frame("duct") == {"cylindrical_axis": "x"}
    with exchange.new_study() as s:
        s.add_frame("b")
        s.add_constant("k", "1", np.array(2.0))
        s.set_frame_component("k", None, "b", "x")
        s.set_reference_values("k", {"own_other": "later"})
        s.set_reference_values("k", {})
        s.set_frame_component("k", None, None, None)
        assert s.frame_component("k") is None and s.reference_values("k") == {}


def test_components_with_other_reference_values_are_no_vector(tmp_path):
    with gamut.create(tmp_path / "s", format="gamut/2", n_rows=1, frames=BODY, constants={"c": (1.0, "m"), "b_": (2.0, "m")}) as study:
        study.add_quantity("cm", "1", [[1.0, 2, 3]], frame="b", vector=XYZ, reference_values={"length": "c"})
    with exchange.new_study() as s:
        s.add_frame("b")
        for name, length in (("cl", "span"), ("cm", "chord")):
            s.add_constant(length, "m", np.array(1.0))
            s.add_constant(name, "1", np.array(1.0))
        s.set_reference_values("cl", {"length": "span"})
        s.set_frame_component("cl", "moment", "b", "x")
        with pytest.raises(gamut.GamutError, match="so they are not one vector"):
            s.set_frame_component("cm", "moment", "b", "y")


def test_gamut_info(tmp_path, capsys):
    path = wind(tmp_path / "s")
    assert cli.main(["info", str(path)]) == 0
    out = capsys.readouterr().out
    assert "one per row, along x of wind; made with area sref, dynamic_pressure q" in out
    assert "x aft, y to starboard, z up, origin at the nose" in out and out.count("x aft") == 1
    assert cli.main(["info", "--json", str(path)]) == 0
    doc = json.loads(capsys.readouterr().out)
    assert doc["frames"][1] == {"name": "wind", "parent": "body", "origin": "same", "axes": {"x": "drag_direction", "z": "lift_direction"}}
    of = {q["name"]: q for q in doc["quantities"]}
    assert of["cl"]["component"] == {"frame": "wind", "axis": "z"} and of["cl"]["reference_values"] == MADE
    assert of["force_z"]["component"] == {"vector": "force", "frame": "body", "axis": "z"} and "component" not in of["alpha"]
    assert cli.main(["info", "--json", str(sections(tmp_path / "two"))]) == 0
    wall = json.loads(capsys.readouterr().out)["supports"][0]
    assert (wall["frame"], wall["coordinates"]) == ("duct", ["r", "x"])
    assert cli.main(["validate", str(path)]) == 0


@pytest.mark.parametrize("axis, column", [("x", 1), ("y", 2), ("z", 0)])
def test_pyvista_places_a_radius_alone_at_zero_azimuth(tmp_path, axis, column):
    pytest.importorskip("pyvista")
    path = tmp_path / "section"
    with exchange.new_study() as s:
        s.set_rows(np.array([3]))
        s.add_frame("duct", cylindrical_axis=axis)
        s.add_support("probes", "m", np.array([0, 1]), np.array([[0.], [2.]]))
        s.set_support_frame("probes", "duct", ["r"])
        s.create(path)
    with gamut.open(path) as study:
        mesh = study.mesh("probes", row=0)
    points = np.zeros((2, 3))
    points[1, column] = 2.
    for view in (mesh, mesh.outline(), mesh.copy()):
        np.testing.assert_equal(view.to_pyvista().points, points)
    np.testing.assert_equal(mesh.points, [[0.], [2.]])


def test_pyvista_displays_a_force_and_keeps_its_uncertainty_by_component(tmp_path):
    pytest.importorskip("pyvista")
    path = tmp_path / "force"
    along = {"units": "N", "vector": ["x", "y", "-z"], "frame": "body", "mesh": "wall", "at": "node"}
    with gamut.create(path, frames={"body": "x aft, z up"},
                      meshes={"wall": {"units": "m", "frame": "body", "coordinates": ["x", "y", "z"]}},
                      results={"load": along, "spread": {**along, "of": "load", "statistic": "std"}}) as s:
        s.add_run({"load": [[1., 2., 3.]], "spread": [[.1, .2, .3]]}, mesh=gamut.Mesh([[0., 0., 0.]]))
    with gamut.open(path) as study:
        grid = study.mesh("wall", row=0).to_pyvista()
        names = study.describe("spread").components
    np.testing.assert_equal(grid.point_data["load"], [[1., 2., -3.]])
    assert "spread" not in grid.point_data
    for name, value in zip(names, [.1, .2, .3], strict=True):
        np.testing.assert_equal(grid.point_data[name], [value])
        assert f"{name} N" in grid.field_data["units"]


def test_pyvista_uses_component_relations_even_when_their_methods_differ(tmp_path):
    pytest.importorskip("pyvista")
    path = tmp_path / "methods"
    with exchange.new_study() as s:
        s.set_rows(np.array([3]))
        s.add_frame("body")
        s.add_support("wall", "m", np.array([0]), np.array([[0., 0., 0.]]))
        s.set_support_frame("wall", "body", ["x", "y", "z"])
        for suffix, direction in [("x", "x"), ("z", "-z")]:
            for field in ("load", "spread"):
                s.add_quantity(field + suffix, "N", np.array([[.1]]), support="wall")
                s.set_frame_component(field + suffix, field, "body", direction)
            s.set_relation("spread" + suffix, "load" + suffix, statistic="std", method="test" + suffix)
        s.create(path)
    with gamut.open(path) as study:
        assert "relation" not in study.describe("spread")
        grid = study.mesh("wall", row=0).to_pyvista()
    np.testing.assert_equal(grid.point_data["spreadz"], [.1])


def test_pyvista_only_reverses_components_that_fit(tmp_path):
    pytest.importorskip("pyvista")
    path = tmp_path / "counts"
    low = np.iinfo(np.int64).min
    with gamut.create(path, frames={"body": "z up"},
                      meshes={"wall": {"units": "m", "frame": "body", "coordinates": ["x", "z"]}},
                      results={"shift": {"units": "1", "dtype": "int64", "vector": ["x", "-z"],
                                         "frame": "body", "mesh": "wall", "at": "node"}}) as s:
        for pair in ([low, 1], [1, low]):
            s.add_run({"shift": [pair]}, mesh=gamut.Mesh([[0., 0.]]))
    with gamut.open(path) as study:
        np.testing.assert_equal(study.mesh("wall", row=0).to_pyvista().point_data["shift"], [[low, 0, -1]])
        with pytest.raises(gamut.GamutError, match="shift.*-z.*int64"):
            study.mesh("wall", row=1).to_pyvista()


def test_pyvista_has_each_coordinate_in_its_column(tmp_path):
    pytest.importorskip("pyvista")
    with gamut.open(sections(tmp_path / "s")) as study:
        section, wall = study.mesh("section", row=0), study.mesh("wall", row=0)
        there = section.to_pyvista()
        np.testing.assert_allclose(there.points, [[0, 0, 0], [1, 0, 0], [.3, 0, .1]], atol=1e-7)
        np.testing.assert_array_equal(there.point_data["w"], [[0, 0, 1], [2, 0, 3], [4, 0, 5]])
        # What is along -z is turned around in an arrow; one alone is no arrow.
        np.testing.assert_array_equal(there.point_data["minus"], [[0, 0, -1], [2, 0, -3], [4, 0, -5]])
        assert there.point_data["lone"].shape == (3,)
        assert "minus m/s" in there.field_data["units"] and "w m/s" in there.field_data["units"]
        # Where theta is 0 about x, r is y.
        there = wall.to_pyvista()
        np.testing.assert_allclose(there.points, [[1, 0, 0], [1, 1, 0], [2, 1, 0]])
        np.testing.assert_array_equal(there.point_data["v"], [[1, 0, 0], [3, 2, 0], [5, 4, 0]])
        assert "u" not in there.point_data and there.point_data["u_theta"].tolist() == [1, 4, 7]
        # An array that was put in its place says nothing of a frame.
        wall.point_data["u"] = np.ones((3, 3))
        assert wall.to_pyvista().point_data["u"].shape == (3, 3)
    m = gamut.Mesh([[1.0, 2.0]])
    m.frame, m.coordinates = "b", ["r", "z"]
    assert m.to_pyvista().points.tolist() == [[1, 0, 2]]
    m.coordinates = ["r", "y"]
    assert m.to_pyvista().points.tolist() == [[0, 2, 1]]


# --- without them -------------------------------------------------------------------------------


def test_a_study_without_frames_says_nothing_of_them(tmp_path):
    h5py = pytest.importorskip("h5py")
    with warnings.catch_warnings():
        warnings.simplefilter("error")
        with gamut.create(tmp_path / "s", format="gamut/2", inputs={"alpha": ALPHA}, constants={"sref": (1.0, "m2")}, meshes={"m": "m"},
                          results={"u": {"units": "m/s", "at": "node", "vector": XYZ}, "cl": "1"}) as study:
            study.add_run({"alpha": 1.0, "u": np.ones((3, 3)), "cl": 1.0}, mesh=triangle(np.eye(3)))
    with h5py.File(tmp_path / "s") as f:
        assert not any("frame" in a or "reference_value" in a or "directions" in a for k in f for a in f[k].attrs)
    with gamut.open(tmp_path / "s") as study:
        text = str(study).split("\n", 1)[1]
        assert "x of u" in text and "frame" not in text


def test_random_frames_agree_with_a_calculation_of_their_own(tmp_path):
    """Chains of frames whose origins and axes are fixed, the parent's or another in each run: a point
    and a force that were given in the last frame come out in the first one."""
    random = np.random.default_rng(7)

    def rotation():
        q = np.linalg.qr(random.normal(size=(3, 3)))[0]
        return q * np.linalg.det(q)

    for case in range(12):
        depth, rows = random.integers(1, 5), 3
        frames, results, truth = {"f0": "the first"}, {}, [[(np.zeros(3), np.eye(3))] * rows]
        runs = [{"a": float(r)} for r in range(rows)]
        for k in range(1, depth + 1):
            kinds = random.choice(["same", "fixed", "varies"], size=2)
            origins = {"same": np.zeros((rows, 3)), "fixed": np.tile(random.normal(size=3), (rows, 1)), "varies": random.normal(size=(rows, 3))}[kinds[0]]
            axes = {"same": [np.eye(3)] * rows, "fixed": [rotation()] * rows, "varies": [rotation() for _ in range(rows)]}[kinds[1]]
            some = random.permutation(3)[:random.integers(2, 4)]          # two or three of them
            frame = {"parent": f"f{k - 1}", "origin": {"same": "same", "fixed": (origins[0], "m"), "varies": f"o{k}"}[kinds[0]], "axes": {}}
            for i in some:
                frame["axes"]["xyz"[i]] = {"same": "same", "fixed": axes[0][:, i], "varies": f"e{k}{i}"}[kinds[1]]
                if kinds[1] == "varies":
                    for r in range(rows):
                        runs[r][f"e{k}{i}"] = axes[r][:, i]
            if kinds[0] == "varies":
                results[f"o{k}"] = vector(f"f{k - 1}", "m")
                for r in range(rows):
                    runs[r][f"o{k}"] = origins[r]
            frames[f"f{k}"] = frame
            truth.append([(o + A @ p, A @ R) for (p, R), o, A in zip([(np.zeros(3), np.eye(3))] * rows, origins, axes)])
        local = random.normal(size=(rows, 3))
        results["point"] = vector(f"f{depth}", "m")
        for r in range(rows):
            runs[r]["point"] = local[r]
        path = tmp_path / f"{case}"
        with gamut.create(path, format="gamut/2", inputs={"a": ONE}, frames=dict(sorted(frames.items(), key=lambda _: random.random())),
                          results=results) as study:
            for run in runs:
                study.add_run(run)
        with gamut.open(path) as study:
            for r in range(rows):
                p, want, name = study.values("point")[r], local[r], study.describe("point").frame
                for origin, axes in (truth[k][r] for k in range(depth, 0, -1)):
                    want = origin + axes @ want
                while (parent := study.describe(name).parent) is not None:
                    origin, axes = stated(study, name, r)
                    for i in range(3):                                   # the third follows from two
                        if axes[i] is None:
                            axes[i] = np.cross(axes[(i + 1) % 3], axes[(i + 2) % 3])
                    p, name = origin + p @ np.array(axes), parent
                np.testing.assert_allclose(p, want, atol=1e-12)


def test_a_mesh_and_its_values_say_the_frame_they_come_from(tmp_path):
    skin = triangle([[0, 0, 0], [1, 0, 0], [0, 1, 0]])

    def down(frame):
        return {"units": "Pa", "at": "node", "vector": ["x", "y", "-z"], "frame": frame}

    def study(name, frame, shear, mesh=None, **more):
        frames = {"frames": {f: "as told" for f in ("body", "store")}} if name != "old" else {"format": "gamut/1"}
        meshes = {"skin" if name != "old" else "mesh": {"units": "m", **({"frame": frame} if frame else {}), **(mesh or {})}}
        return gamut.create(tmp_path / name, **{"format": "gamut/2", "inputs": {"a": ONE}, "results": {"shear": shear}, "meshes": meshes,
                                                **frames, **more})

    with study("a", "store", down("store")) as s:
        s.add_run({"a": 1.0, "shear": np.ones((3, 3))}, mesh=skin)
    with gamut.open(tmp_path / "a") as s:
        there = s.mesh(row=0)
        assert there.point_data["shear"].shape == (3, 3)
    plain = {"units": "Pa", "at": "node", "vector": XYZ}
    with study("same", "store", down("store")) as s:
        s.add_run({"a": 1.0}, mesh=there)
    with study("b", "body", down("body")) as s:
        with pytest.raises(gamut.GamutError, match="skin is in the frame store where it comes from, and is declared in the frame body. Give its points"):
            s.add_run({"a": 1.0}, mesh=there)
        moved = there.copy()
        moved.frame = "body"
        with pytest.raises(gamut.GamutError, match="shear is in the frame store where it comes from, and is declared in the frame body"):
            s.add_run({"a": 1.0}, mesh=moved)
        moved.point_data["shear"] = np.ones((3, 3))           # a new array, of which nothing is known
        s.add_run({"a": 1.0}, mesh=moved)
    with study("c", "store", plain) as s:
        with pytest.raises(gamut.GamutError, match="shear is along x, y and -z where it comes from, and is declared along x, y and z"):
            s.add_run({"a": 1.0}, mesh=there)
        s.add_run({"a": 1.0, "shear": np.ones((3, 3))}, mesh=there.outline())
    with study("d", None, plain) as s:
        with pytest.raises(gamut.GamutError, match="in the frame store where it comes from, and is declared without a frame. If its points are right"):
            s.add_run({"a": 1.0, "shear": np.ones((3, 3))}, mesh=there.outline())
        s.add_run({"a": 1.0, "shear": np.ones((3, 3))}, mesh=skin)
    with study("old", None, plain) as s:
        with pytest.raises(gamut.GamutError, match="declared without a frame"):
            s.add_run({"a": 1.0, "shear": np.ones((3, 3))}, mesh=there.outline())
        s.add_run({"a": 1.0, "shear": np.ones((3, 3))}, mesh=skin)
    flat = gamut.Mesh(skin.points[:, :2], (skin.celltypes, skin.cell_offsets, skin.cell_connectivity))
    flat.frame, flat.coordinates = "store", ["x", "z"]
    with study("e", "store", {"units": "Pa", "at": "node"}, {"coordinates": ["x", "y"]}) as s:
        with pytest.raises(gamut.GamutError, match="skin is along x and z where it comes from, and is declared along x and y"):
            s.add_run({"a": 1.0, "shear": np.ones(3)}, mesh=flat)
        flat.coordinates = ["x", "y"]
        s.add_run({"a": 1.0, "shear": np.ones(3)}, mesh=flat)
    with gamut.create(tmp_path / "f", format="gamut/2", n_rows=1, frames={"body": "as told", "store": "as told"}) as s:
        with pytest.raises(gamut.GamutError, match="skin is in the frame store"):
            s.add_mesh("skin", there.outline(), units="m", frame="body")
        s.add_mesh("skin", there.outline(), units="m", frame="store")
        s.add_quantity("shear", "Pa", np.ones((1, 3, 3)), mesh="skin", at="node", vector=XYZ)


def test_by_column_what_can_never_be_right_is_refused_at_once(tmp_path):
    flat = triangle([[0, 0, 0], [1, 0, 0], [0, 1, 0]])
    with gamut.create(tmp_path / "s", format="gamut/2", n_rows=1, frames={"body": "z up", "wind": {"parent": "body", "axes": {"x": "drag"}}},
                      constants={"sref": (1.0, "m2")}) as s:
        with pytest.raises(gamut.GamutError, match='"drag", which does not have all of x, y and z'):
            s.add_quantity("drag", "1", [[1.0, 0.0]], vector=["x", "y"], frame="body")
        with pytest.raises(gamut.GamutError, match="so it is a vector"):
            s.add_quantity("drag", "1", [1.0])
        s.add_quantity("drag", "1", [[1.0, 0.0, 0.0]], vector=XYZ, frame="body")
        s.add_mesh("m", flat, units="m")
        s.add_quantity("cl", "1", [0.3], role="result", component="x", frame="wind", reference_values={"dynamic_pressure": "q"})
        with pytest.raises(gamut.GamutError, match="a reference value is one for the study or one per row"):
            s.add_quantity("q", "Pa", np.ones((1, 3)), mesh="m", at="node")
        s.add_quantity("q", "Pa", [500.0])
        s.add_quantity("two", "1", [[1.0, 0.0]], vector=["x", "y"], frame="body")
        with pytest.raises(gamut.GamutError, match="does not have all of x, y and z"):
            s.add_frame("other", parent="body", axes={"x": "two"})
        with pytest.raises(gamut.GamutError, match="only a quantity"):
            s.add_frame("other", parent="body", axes={"x": "sref"})
    assert gamut.validate(tmp_path / "s").ok
    for words, match in (({"constants": {"c": {"value": 1.0, "units": "1", "reference_values": {"own_q": "later"}}}}, "a constant is made with constants"),
                         ({"constants": {"ax": (1.0, "1")}, "frames": {"b": "z up", "w": {"parent": "b", "axes": {"x": "ax"}}}}, "only a quantity")):
        with pytest.raises(gamut.GamutError, match=match):
            gamut.create(tmp_path / "no", format="gamut/2", n_rows=1, **words)


def test_a_new_coefficient_names_the_same_point_in_both(tmp_path):
    def study(name, along, values, results):
        with gamut.create(tmp_path / name, format="gamut/2", inputs={"a": ONE}, frames={"body": "z up"}, results=results,
                          constants={"cg": {"value": values, "units": "m", "vector": along, "frame": "body"}}) as s:
            s.add_run({"a": 1.0, **{n: 1.0 for n in results}})
        return gamut.open(tmp_path / name)

    cm = {"cm": {"units": "1", "reference_values": {"moment_center": "cg"}}}
    whole, flat = study("a", XYZ, [1.0, 2, 3], {"cl": "1"}), study("b", ["x", "y"], [1.0, 2], cm)
    with pytest.raises(gamut.GamutError, match='quantity/cm names "cg", which is along x, y, z in the base and along x, y in the results') as e:
        whole.add_results(flat, 2, tmp_path / "c", assume_same_study=True)
    assert e.value.rule == "R3"
    whole.add_results(study("d", XYZ, [1.0, 2, 3], cm), 2, tmp_path / "e", assume_same_study=True)


def test_a_vector_is_not_called_same(tmp_path):
    with exchange.new_study() as study:
        study.set_rows(np.array([0]))
        study.add_frame("body", "z up")
        study.add_constant("one", "1", np.array(1.0))
        with pytest.raises(gamut.GamutError, match='a vector in a frame is not called "same"'):
            study.set_frame_component("one", "same", "body", "x")
    with pytest.raises(gamut.GamutError) as e:
        gamut.create(tmp_path / "s", format="gamut/2", results={"cl": {"units": "1", "colour": 2}})
    words = str(e.value).split("none of ")[1].replace(" and ", ", ").split(", ")
    assert len(words) == len(set(words)) and "frame" in words


def test_a_study_with_frames_is_one_of_version_3_1(tmp_path):
    h5py = pytest.importorskip("h5py")
    with gamut.create(tmp_path / "s", format="gamut/2", inputs={"a": ONE}, results={"cl": "1"}, frames={"body": "z up"}) as s:
        s.add_run({"a": 1.0, "cl": 0.5})
    exchange.repack(tmp_path / "s", tmp_path / "same", for_reader="3.1")
    for path in (tmp_path / "s", tmp_path / "same"):
        with h5py.File(path) as f:
            assert [a for a in f.attrs if a.startswith("NEEDS_GAMUT_")] == ["NEEDS_GAMUT_3.1_OR_LATER"]
        assert exchange.open_study(path).text("format_version") == "3.1"


def test_a_gamut1_model_has_no_frames(tmp_path):
    for word, value in (("frame", "body"), ("component", "z"), ("reference_values", {"area": "sref"})):
        # A program of 3.0 that has the word goes on, as with every other that gamut/1 does not know.
        with pytest.warns(UserWarning, match=f"cl: a scalar has no '{word}', so it has no effect; a study in the format gamut/2 has it"):
            gamut.create(tmp_path / word, writer="t", parameters={"a": "1"}, scalars={"cl": {"units": "1", word: value}}).close()


def test_by_column_nothing_takes_the_name_that_is_waited_for(tmp_path):
    with gamut.create(tmp_path / "s", format="gamut/2", n_rows=1, frames={"body": "z up", "wind": {"parent": "body", "axes": {"x": "ex"}}}) as s:
        with pytest.raises(gamut.GamutError, match='"ex", a vector, and "ex_x" is something of its own. Give "ex" as one'):
            s.add_quantity("ex_x", "1", [1.0])
        s.add_quantity("ex", "1", [[1.0, 0.0, 0.0]], vector=XYZ, frame="body")
        s.add_quantity("cl", "1", [0.3], role="result", reference_values={"length": "r"})
        for take in (lambda: s.add_label("r", ["one"], role="condition"), lambda: s.add_mesh("r", triangle([[0, 0, 0], [1, 0, 0], [0, 1, 0]]), units="m")):
            with pytest.raises(gamut.GamutError, match='is "r", which is the name of a mesh, a label'):
                take()
        s.add_quantity("r", "m", [2.0])
    assert gamut.validate(tmp_path / "s").ok


def late(tmp_path, base, results):
    """Whether results without an input of their own are taken, or why not."""
    out = tmp_path / f"out{len(list(tmp_path.iterdir()))}"
    try:
        base.add_results(results, 2, out, assume_same_study=True)
        return "taken"
    except gamut.GamutError as e:
        assert e.rule == "R5", e
        return str(e)


def test_everything_that_a_value_depends_on_is_of_its_run(tmp_path):
    """However many steps away: the place of its mesh, the axes of the point that a moment is about, what the value it describes has."""
    flat, axes = triangle([[0, 0, 0], [1, 0, 0], [0, 1, 0]]), {"ex": [1.0, 0, 0], "ez": [0, 0, 1.0]}
    n = [0]

    def study(run, **declared):
        n[0] += 1
        frames = {"body": "z up", "store": {"parent": "body", "origin": "pos", "axes": {"x": "ex", "z": "ez"}}}
        given = {k: run.get(k, "not observed") for k in ("pos", "ex", "ez", *declared.get("results", {}))}
        path = tmp_path / f"s{n[0]}"
        results = {"pos": {"units": "m", "vector": XYZ, "frame": "body"}, **declared.get("results", {})}
        with gamut.create(path, format="gamut/2", frames=frames, **{"inputs": {"a": ONE}, **declared, "results": results}) as s:
            s.add_run({"a": 1.0, **given, **{k: v for k, v in run.items() if k not in given}}, **({"mesh": flat} if "meshes" in declared else {}))
        return gamut.open(path)

    place = {"pos": [1.0, 2.0, 3.0], **axes}
    cases = {"a pressure on a mesh that moves": ({"meshes": {"skin": {"units": "m", "frame": "store", "coordinates": XYZ}},
                                                  "results": {"p": {"units": "Pa", "at": "node"}}}, {"p": np.ones(3)}),
             "a moment about a point in the store": ({"constants": {"c": {"value": [1.0, 0, 0], "units": "m", "vector": XYZ, "frame": "store"}},
                                                      "results": {"m": {"units": "N m", "component": "x", "frame": "body", "reference_values": {"moment_center": "c"}}}}, {"m": 5.0}),
             "a standard deviation without its value": ({"results": {"f": {"units": "N", "component": "x", "frame": "store"}, "f_std": {"units": "N", "of": "f", "statistic": "std"}}},
                                                        {"f_std": 0.1})}
    for what, (declared, value) in cases.items():
        name = next(iter(value))
        assert late(tmp_path, study(value, **declared), study(place, **declared)).count(f'"{name}" depends on "') == 1, what
        assert late(tmp_path, study(place, **declared), study(value, **declared)).count(f'"{name}" depends on "') == 1, what
        assert late(tmp_path, study(place, **declared), study({**place, **value}, **declared)) == "taken", what
        assert late(tmp_path, study(value, **declared), study({**place, **value}, **declared)) == "taken", what
    # An input is along them too.
    wind = {"inputs": {"a": ONE, "v": {"units": "m/s", "role": "condition", "component": "x", "frame": "store"}}}
    assert late(tmp_path, study({"v": 3.0}, **wind), study({**place, "v": 3.0}, **wind)) == "taken"


def test_a_moment_without_its_point_is_told(tmp_path, capfd):
    def study(name, row, **words):
        with gamut.create(tmp_path / name, format="gamut/2", inputs={"a": ONE}, frames={"body": "z up", "wind": {"parent": "body", "axes": {"x": "drag"}}},
                          constants={"c": {"value": [0.0, 0, 0], "units": "m", "vector": XYZ, "frame": "body"}},
                          results={"m": {"units": "N m", "component": "x", "frame": "wind", **words}}) as s:
            s.add_run({"a": 1.0, "m": 2.0, "drag": [1.0, 0, 0]}, row_id=row)
        capfd.readouterr()
        return gamut.open(tmp_path / name)

    study("a", 0).create_revision(study("b", 1), 2, tmp_path / "c")
    assert 'neither file gives reference values for "m", such as an area or the point that a moment is about, so' in capfd.readouterr().err
    point = {"reference_values": {"moment_center": "c"}}
    study("d", 0, **point).create_revision(study("e", 1, **point), 2, tmp_path / "f")
    assert "neither" not in capfd.readouterr().err       # an axis is made with nothing


@pytest.mark.parametrize("center", [False, True])
def test_an_area_does_not_say_where_a_moment_is_taken(tmp_path, center):
    refs = {"area": "S"}
    if center:
        refs["moment_center"] = "c"
    for row in (0, 1):
        with gamut.create(tmp_path / str(row), frames={"body": "z up"}, inputs={"a": ONE},
                          constants={"S": (2.0, "m2"), "c": {"value": [0.0, 0, 0], "units": "m", "vector": XYZ, "frame": "body"}},
                          results={"k": {"units": "1", "component": "y", "frame": "body", "reference_values": refs}}) as s:
            s.add_run({"a": 1.0, "k": 2.0}, row_id=row)
    remarks = []
    with gamut.open(tmp_path / "0") as base, gamut.open(tmp_path / "1") as batch:
        base.create_revision(batch, 2, tmp_path / "out", strict=True, remarks=remarks)
    if center:
        assert remarks == []
    else:
        assert len(remarks) == 1 and '"k"' in remarks[0] and "moment_center" in remarks[0] and "if " in remarks[0].lower()


def test_a_model_computes_what_the_input_was_made_with(tmp_path, capfd):
    """The query's moment was divided by another pressure, about another point, than the model computes."""
    def declared(s, rows, q=1.0, at=0.0):
        s.set_rows(np.arange(rows)) if rows else None
        s.add_frame("body", "z up"), s.add_frame("store", parent="body", origin="pos")
        s.add_quantity("a", "1", np.ones(rows)), s.declare_input("a", "condition", (0.0, 2.0))
        s.add_quantity("q", "Pa", np.full(rows, q))
        for axis in XYZ:
            s.add_quantity(f"pos_{axis}", "m", np.full(rows, at)), s.set_frame_component(f"pos_{axis}", "pos", "body", axis)
        s.add_quantity("cm", "1", np.ones(rows)), s.set_frame_component("cm", None, "store", "y"), s.set_reference_values("cm", {"dynamic_pressure": "q"})
        s.add_quantity("cl", "1", np.ones(rows))

    m = exchange.new_study()
    declared(m, 0), m.declare_input("cm", "condition", (0.0, 2.0))
    outputs = {k: k for k in ("q", "pos_x", "pos_y", "pos_z", "cl")}
    m.create_contract("m", 1, [exchange.Operation("o", "t", ["a", "cm"], outputs, {})], tmp_path / "m")
    m = exchange.open_contract(tmp_path / "m")

    def asked(name, strict=False, **values):
        q = exchange.new_study()
        declared(q, 2, **values), q.set_text("file_id", name), q.set_revision(1), q.create(tmp_path / name)
        with m.prepare_request(exchange.open_study(tmp_path / name), np.arange(2), "r", 1, strict=strict) as request:
            capfd.readouterr()
            answers = {"q": 1.0, "pos_x": 0.0, "pos_y": 0.0, "pos_z": 0.0, "cl": 1.0}
            request.publish(request.rows(), [exchange.Answer(e.result, e.units, e.dimensions, None, np.full(2, answers[e.result])) for e in request.expected()],
                            tmp_path / f"{name}-r")
        return capfd.readouterr().err

    assert "states" not in asked("same", strict=True) and "states" not in asked("close", q=1.0 + 1e-9, strict=True)
    notice = asked("both", q=2.0, at=0.5)
    assert notice.count("2 rows differ") == 2
    assert '"pos_x" 0.5 and 0, "pos_y" 0.5 and 0, "pos_z" 0.5 and 0 in row ID 0' in notice
    assert '"q" 2 and 1 in row ID 0' in notice
    for name, values in (("q", {"q": 1.001}), ("pos", {"at": 1e-3})):
        with pytest.raises(gamut.GamutError, match=f'"{name}') as e:
            asked(name, strict=True, **values)
        assert e.value.rule == "P2" and not (tmp_path / f"{name}-r").exists()


def test_what_both_files_name_is_the_same_in_both(tmp_path):
    """The components of a point, and the long name of a frame."""
    def study(name, along, cm, row=0, **frame):
        with gamut.create(tmp_path / name, format="gamut/2", inputs={"a": ONE}, frames={"body": {"description": "z up", **frame}},
                          results={"cg": {"units": "m", "vector": along, "frame": "body"},
                                   "cm": {"units": "1", "reference_values": {"moment_center": "cg"}}}) as s:
            s.add_run({"a": 1.0, "cm": cm, "cg": np.arange(1.0, 1 + len(along))}, row_id=row)
        return gamut.open(tmp_path / name)

    base = study("a", XYZ, "not observed")
    with pytest.raises(gamut.GamutError, match='names "cg", which is along x, y, z in the base and along x, y in the results') as e:
        base.add_results(study("b", ["x", "y"], 0.1), 2, tmp_path / "no", assume_same_study=True)
    assert e.value.rule == "R3"
    named = study("c", XYZ, "not observed", long_name="stability axes")
    for call in (lambda: named.create_revision(study("d", XYZ, 0.1, 1, long_name="body axes"), 2, tmp_path / "no"),
                 lambda: named.add_results(study("e", XYZ, 0.1, long_name="body axes"), 2, tmp_path / "no", assume_same_study=True),
                 lambda: named.add_results(study("f", XYZ, 0.1), 2, tmp_path / "no", assume_same_study=True)):
        with pytest.raises(gamut.GamutError, match="frame/body: its long name is"):
            call()


def test_late_axes_may_differ_by_rounding(tmp_path, capfd):
    """Another order of the same operations is not another direction."""
    def study(name, axis, cl="not observed"):
        with gamut.create(tmp_path / name, format="gamut/2", inputs={"a": ONE}, frames={"body": "z up", "wind": {"parent": "body", "axes": {"x": "drag"}}},
                          results={"cl": {"units": "1", "component": "x", "frame": "wind", "description": "Drag."}}) as s:
            for k, one in enumerate(axis):
                s.add_run({"a": float(k), "drag": one, "cl": cl})
        return gamut.open(tmp_path / name)

    angles = [7.0, 23.0, 90.0]
    mine = [[np.cos(np.radians(a)), 0.0, np.sin(np.radians(a))] for a in angles]
    mine[-1][0] = 0.0
    theirs = [[np.cos(a / 180 * np.pi), -0.0, np.sin(a / 180 * np.pi)] for a in angles]
    assert mine != theirs
    base = study("a", mine)
    capfd.readouterr()
    base.add_results(study("b", theirs, 0.3), 2, tmp_path / "c", assume_same_study=True)
    assert 'the axes "drag" differ from the base\'s by rounding alone' in capfd.readouterr().err
    with gamut.open(tmp_path / "c") as s:
        assert s.values("drag").tolist() == mine and s.values("cl").tolist() == [0.3] * 3
        assert not s.describe().added_version_ids
    base.add_results(study("six", np.round(mine, 6), 0.3), 2, tmp_path / "d", assume_same_study=True)
    turned = [[np.cos(np.radians(a + 0.01)), 0.0, np.sin(np.radians(a + 0.01))] for a in angles]
    with pytest.raises(gamut.GamutError, match="results fill in what is missing and replace nothing") as e:
        base.add_results(study("e", turned, 0.3), 2, tmp_path / "f", assume_same_study=True)
    assert e.value.rule == "R6"


def test_a_shape_and_its_place_are_of_one_run(tmp_path, capfd):
    """Also where nothing is given on the shape; and positions that arrive under values are told."""
    frames = {"body": "z up", "store": {"parent": "body", "origin": "pos"}}
    place = {"pos": {"units": "m", "vector": XYZ, "frame": "body"}}

    def study(name, pos, mesh):
        shape = {"meshes": {"skin": {"units": "m", "varies": "mesh", "frame": "store", "coordinates": XYZ}}} if mesh else {}
        with gamut.create(tmp_path / name, format="gamut/2", inputs={"a": ONE}, frames=frames, results=place, **shape) as s:
            s.add_run({"a": 1.0, "pos": pos}, **({"mesh": triangle([[0, 0, 0], [1, 0, 0], [0, 1, 0]])} if mesh else {}))
        return gamut.open(tmp_path / name)

    for k, (base, results) in enumerate(((study("a", "not observed", True), study("b", [1.0, 2, 3], False)),
                                         (study("c", [1.0, 2, 3], False), study("d", "not observed", True)))):
        with pytest.raises(gamut.GamutError, match='"pos_[xyz]" says where "skin" is. Give both') as e:
            base.add_results(results, 2, tmp_path / f"no{k}", assume_same_study=True)
        assert e.value.rule == "R5"
    study("e", "not observed", True).add_results(study("f", [1.0, 2, 3], True), 2, tmp_path / "g", assume_same_study=True)


def test_which_results_are_asked_for_reference_values(tmp_path, capfd):
    """A coefficient, and what can be a moment."""
    units = {"force": "N", "cl": "1", "m1": "N m", "m2": "N*m", "m3": "kg m2 s-2", "speed": "m s-1", "rate": "m/s", "flux": "W/m2", "density": "kg m^-3"}

    def study(name, row):
        with gamut.create(tmp_path / name, format="gamut/2", inputs={"a": ONE}, frames={"body": "z up"},
                          results={k: {"units": u, "component": "x", "frame": "body"} for k, u in units.items()}) as s:
            s.add_run({"a": 1.0, **{k: 1.0 for k in units}}, row_id=row)
        capfd.readouterr()
        return gamut.open(tmp_path / name)

    study("a", 0).create_revision(study("b", 1), 2, tmp_path / "c")
    assert 'neither file gives reference values for "cl", "m1", "m2", "m3", such as' in capfd.readouterr().err


def test_what_a_model_is_asked_compares_each_step(tmp_path):
    """What the inputs depend on, as each file states it, and each row by itself."""
    def declared(s, rows, rho=(1.2, 1e-7), q_of="rho", words=None, area="wing", axis=((1.0, 0.0, 0.0),) * 2):
        s.set_rows(np.arange(rows)) if rows else None
        s.add_frame("body", "z up"), s.add_frame("wind", parent="body", axes={"x": "ex"})
        for name in ("a", "rho", "other"):
            s.add_quantity(name, "1", np.array(rho[:rows] if name == "rho" else np.ones(rows), float))
        s.declare_input("a", "condition", (0.0, 2.0))
        for k, along in enumerate(XYZ):
            s.add_quantity(f"ex_{along}", "1", np.array([v[k] for v in axis][:rows], float)), s.set_frame_component(f"ex_{along}", "ex", "body", along)
        s.add_constant("wing", "m2", np.array(1.0)), s.add_constant("wetted", "m2", np.array(2.0))
        s.add_quantity("q", "Pa", np.ones(rows)), s.set_reference_values("q", {"density": q_of})
        s.add_quantity("cm", "1", np.ones(rows)), s.declare_input("cm", "condition", (0.0, 2.0)), s.set_reference_values("cm", {"dynamic_pressure": "q"})
        s.add_quantity("cl", "1", np.ones(rows)), s.set_reference_values("cl", {"area": area})
        if words:
            s.set_description("q", words)

    m = exchange.new_study()
    declared(m, 0)
    outputs = {k: k for k in ("rho", "other", "q", "cl", "ex_x", "ex_y", "ex_z")}
    m.create_contract("m", 1, [exchange.Operation("o", "t", ["a", "cm"], outputs, {})], tmp_path / "m")
    m = exchange.open_contract(tmp_path / "m")
    n = [0]

    def asked(strict=True, computed=((1.0, 0.0, 0.0),) * 2, **said):
        n[0] += 1
        q = exchange.new_study()
        declared(q, 2, **said), q.set_text("file_id", f"q{n[0]}"), q.set_revision(1), q.create(tmp_path / f"q{n[0]}")
        with m.prepare_request(exchange.open_study(tmp_path / f"q{n[0]}"), np.arange(2), "r", 1, strict=strict) as request:
            answers = {"rho": [1.2, 1e-7], **{f"ex_{a}": [v[k] for v in computed] for k, a in enumerate(XYZ)}}
            request.publish(request.rows(), [exchange.Answer(e.result, e.units, e.dimensions, None, np.array(answers.get(e.result, [1.0, 1.0]), float))
                                             for e in request.expected()], tmp_path / f"r{n[0]}")
            return " ".join(request.remarks())

    assert asked() == ""
    assert asked(axis=((0.0, 0, 1.0),) * 2, computed=((6e-17, 0.0, 1.0),) * 2) == ""        # an axis at 90 degrees
    for match, said in (('"rho" 2e-07 and 1e-07 in row ID 1', {"rho": (1.2, 2e-7)}),
                        ('depend on what the model computes .* "q" .made with density "other" and not density "rho"', {"q_of": "other"}),
                        ('only the query says in words what "q" is', {"words": "at the inlet"})):
        with pytest.raises(gamut.GamutError, match=match) as e:
            asked(**said)
        assert e.value.rule == "P2"
    assert '"cl" (made with area "wetted" and not area "wing")' in asked(area="wetted")


def test_words_that_cannot_be_right(tmp_path):
    with pytest.raises(gamut.GamutError, match='cl: a reference value has an empty word'):
        gamut.create(tmp_path / "a", format="gamut/2", constants={"sref": (1.0, "m2")}, results={"cl": {"units": "1", "reference_values": {"": "sref"}}})
    with pytest.raises(TypeError, match="a constant is one number; in gamut/2 several are a vector"):
        gamut.create(tmp_path / "b", results={"cl": "1"}, constants={"c": ([1.0, 2.0, 3.0], "m")})


def test_a_late_coefficient_comes_with_what_it_was_made_with(tmp_path):
    def study(name, cl, q):
        with gamut.create(tmp_path / name, format="gamut/2", inputs={"a": ONE},
                          results={"q": {"units": "Pa", "description": "in the tunnel"},
                                   "cl": {"units": "1", "reference_values": {"dynamic_pressure": "q"}}}) as s:
            s.add_run({"a": 1.0, "cl": cl, "q": q})
        return gamut.open(tmp_path / name)

    base = study("a", "failed", 500.0)
    with pytest.raises(gamut.GamutError, match="leave out values of quantity/q that the base has there. .* depends on") as e:
        base.add_results(study("b", 0.4, "not observed"), 2, tmp_path / "c", assume_same_study=True)
    assert e.value.rule == "R5"
    base.add_results(study("d", 0.4, 500.0), 2, tmp_path / "e", assume_same_study=True)
    assert gamut.open(tmp_path / "e").values("cl").tolist() == [0.4]


@pytest.mark.parametrize("column", (False, True))
@pytest.mark.parametrize("says", ({}, {"frame": "body"}))
def test_a_force_has_a_spread_that_is_a_vector_too(tmp_path, column, says):
    down = ["x", "y", "-z"]
    force, spread = {"units": "N", "vector": down, "frame": "body"}, {"units": "N", "vector": down, "of": "force", "statistic": "std", **says}
    slope = {"units": "N degree-1", "vector": down, "of": "force", "with_respect_to": "a", **says}
    drag = {"units": "1", "component": "x", "frame": "body"}
    along = {"units": "1", "of": "cd", "statistic": "std", **({"component": "x", "frame": "body"} if says else {})}
    values = {"force": [1.0, 2.0, 3.0], "force_std": [0.1, 0.2, 0.3], "slope": [0.0, 0.0, 5.0], "cd": 0.3, "cd_std": 0.01}
    declared = {"force": force, "force_std": spread, "slope": slope, "cd": drag, "cd_std": along}
    path = tmp_path / "s"
    if column:
        with gamut.create(path, format="gamut/2", n_rows=1, frames={"body": "x aft, z up"}) as s:
            s.add_quantity("a", "1", [1.0], role="design")
            for name, words in declared.items():
                words = dict(words)
                s.add_quantity(name, words.pop("units"), np.array([values[name]]), role="result", **words)
    else:
        with gamut.create(path, format="gamut/2", inputs={"a": ONE}, frames={"body": "x aft, z up"}, results=declared) as s:
            s.add_run({"a": 1.0, **values})
    assert gamut.validate(path).ok
    exchange.repack(path, tmp_path / "copy")
    with gamut.open(tmp_path / "copy") as s:
        assert sorted(s.names("vectors")) == ["force", "force_std", "slope"]
        for name in ("force", "force_std", "slope"):
            got = s.describe(name)
            assert got.frame == "body" and got.directions == down and s.values(name).tolist() == [values[name]]
        assert s.describe("force_std").relation.of == "force" and s.values("cd_std").tolist() == [0.01]
        assert s.describe("cd_std").frame == ("body" if says else None)
