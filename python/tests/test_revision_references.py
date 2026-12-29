"""New rows can have measurements without all of their declared references."""

import gamut
import numpy as np
import pytest


def test_count_rows_once_per_missing_reference(tmp_path, capfd):
    results = {"cg": {"units": "m", "vector": ["x", "y", "z"], "frame": "body"},
               "cm": {"units": "1", "reference_values": {"moment_center": "cg"}},
               "torque": {"units": "N m", "reference_values": {"moment_center": "cg"}}}

    def write(name, rows):
        with gamut.create(tmp_path / name, frames={"body": "z up"}, results=results) as study:
            for row, center, cm, torque in rows:
                study.add_run({"cg": center, "cm": cm, "torque": torque}, row_id=row)
        return gamut.open(tmp_path / name)

    rows = [(77, [1., np.nan, 0.], "failed", 2.), (42, "failed", "failed", "failed"),
            (12, "failed", .2, 4.), (3, [1., 0., 0.], .4, 2.)]
    with write("base", [(2, [0., 0., 0.], .3, 4.)]) as base, write("batch", rows) as batch:
        capfd.readouterr()
        base.create_revision(batch, 2, tmp_path / "out")
        notice = capfd.readouterr().err
        assert notice.count('"cg" is incomplete') == 1
        assert "2 rows of the batch" in notice and "row ID 77" in notice and '"torque"' in notice
    with gamut.open(tmp_path / "out") as out:
        assert out.row_ids.tolist() == [2, 77, 42, 12, 3]
        np.testing.assert_equal(out.values("cm"), [.3, np.nan, np.nan, .2, .4])


@pytest.mark.parametrize("observed", [True, False])
def test_a_field_on_a_changing_mesh_needs_its_declared_area(tmp_path, capfd, observed):
    results = {"s": "m2", "load": {"units": "N m", "at": "node", "reference_values": {"area": "s"}}}
    for name, rows in (("base", [6]), ("batch", [3, 8])):
        with gamut.create(tmp_path / name, results=results, meshes={"wing": {"units": "m", "varies": "mesh"}}) as study:
            for row in rows:
                values = np.full(row, np.nan)
                if observed and row == 8:
                    values[-1] = 5.
                study.add_run({"s": 1. if row == 6 else "failed", "load": values}, row_id=row,
                              mesh=gamut.Mesh(np.arange(row * 3, dtype=float).reshape(row, 3)))
    capfd.readouterr()
    gamut.append(tmp_path / "base", tmp_path / "batch")
    notice = capfd.readouterr().err
    assert notice.count('"s" is incomplete') == int(observed)
    assert ("row ID 8" in notice) == observed
    assert "moment_center" not in notice and "moment center" not in notice


def test_a_frame_depends_on_the_axes_of_its_parent(tmp_path, capfd):
    frames = {"body": "x aft", "wind": {"parent": "body", "axes": {"x": "drag"}},
              "sensor": {"parent": "wind", "axes": {"x": "same"}}}
    results = {"drag": {"units": "1", "vector": ["x", "y", "z"], "frame": "body"},
               "force": {"units": "N", "component": "x", "frame": "sensor"}}
    for row, direction in ((8, [1., 0., 0.]), (13, "not observed")):
        with gamut.create(tmp_path / str(row), frames=frames, results=results) as study:
            study.add_run({"drag": direction, "force": 2.}, row_id=row)
    capfd.readouterr()
    gamut.append(tmp_path / "8", tmp_path / "13")
    notice = capfd.readouterr().err
    assert '"drag" is incomplete in 1 row of the batch' in notice
    assert 'row ID 13' in notice and '"force"' in notice


@pytest.mark.parametrize("present", [True, False])
def test_a_shape_without_fields_still_needs_its_origin(tmp_path, capfd, present):
    xyz = ["x", "y", "z"]
    frames = {"body": "z up", "store": {"parent": "body", "origin": "pos"}}
    meshes = {"skin": {"units": "m", "varies": "mesh", "frame": "store", "coordinates": xyz}}
    results = {"pos": {"units": "m", "vector": xyz, "frame": "body"}}
    for row, origin in ((8, [1., 0., 0.]), (13, "not observed")):
        with gamut.create(tmp_path / str(row), frames=frames, meshes=meshes, results=results) as study:
            mesh = gamut.Mesh(np.eye(3)) if row == 8 or present else "failed"
            study.add_run({"pos": origin}, mesh=mesh, row_id=row)
    capfd.readouterr()
    assert gamut.append(tmp_path / "8", tmp_path / "13") == 1
    notice = capfd.readouterr().err
    assert notice.count('"pos" is incomplete') == int(present)
    if present:
        assert 'row ID 13' in notice and '"skin"' in notice
