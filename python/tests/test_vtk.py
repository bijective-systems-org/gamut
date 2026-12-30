"""The VTK utility end to end: a folder of runs written with PyVista,
imported, read back with the library, exported and imported again."""

from __future__ import annotations

import errno
import json
import os
import shutil

import numpy as np
import pytest

pv = pytest.importorskip("pyvista")
import gamut  # noqa: E402
from gamut import vtk as gamut_vtk  # noqa: E402


def plate(scale=1.0):
    grid = pv.ImageData(dimensions=(4, 3, 2)).cast_to_unstructured_grid()
    grid.points = grid.points * scale
    return grid


def test_export_points_to_the_mesh_of_a_gamut2_study(tmp_path, capsys):
    path, folder = tmp_path / "plate.gamut", tmp_path / "out"
    with gamut.create(path, format="gamut/2", meshes={"plate": "m"}, results={"lift": "N"}) as study:
        study.add_run({"lift": 1.0}, mesh=plate())
    before = path.read_bytes()
    assert gamut_vtk.main(["export", str(path), str(folder), "--json"]) == 1
    message, = json.loads(capsys.readouterr().out)["problems"]
    assert "gamut/1" in message and "to_pyvista().save" in message
    assert not folder.exists() and path.read_bytes() == before
    with gamut.open(path) as study:
        study.mesh(row=0).to_pyvista().save(tmp_path / "plate.vtu")
    np.testing.assert_array_equal(pv.read(tmp_path / "plate.vtu").points, plate().points)


def test_export_of_a_table_does_not_suggest_reading_a_mesh(tmp_path, capsys):
    path, folder = tmp_path / "table.gamut", tmp_path / "out"
    with gamut.create(path, format="gamut/2", results={"lift": "N"}) as study:
        study.add_run({"lift": 1.0})
    before = path.read_bytes()
    assert gamut_vtk.main(["export", str(path), str(folder), "--json"]) == 1
    message, = json.loads(capsys.readouterr().out)["problems"]
    assert "no mesh" in message and "gamut get" in message and "to_pyvista" not in message
    assert not folder.exists() and path.read_bytes() == before


def write_runs(folder, n=3, morph=False, time=False):
    os.makedirs(folder, exist_ok=True)
    files = []
    for i in range(n):
        g = plate(1.0 + 0.1 * i if morph else 1.0)
        g.point_data["p"] = np.arange(g.n_points, dtype=np.float64) + 100 * i
        g.cell_data["U"] = (np.arange(g.n_cells * 3, dtype=np.float32).reshape(-1, 3) + i)
        g.cell_data["zone"] = np.array([0, 1] * (g.n_cells // 2) + [0] * (g.n_cells % 2),
                                       dtype=np.int32)
        name = f"run_{i:03d}.vtu"
        g.save(os.path.join(folder, name))
        files.append(name)
    return files


def fill_tables(folder, files, time=False):
    with open(os.path.join(folder, "parameters.csv"), "w") as fh:
        if time:
            fh.write("file,t,case\nunits,s,\nrole,time,group\n")
            for i, f in enumerate(files):
                fh.write(f"{f},{0.5 * i},{'a' if i < 2 else 'b'}\n")
        else:
            fh.write("file,mach,config\nunits,1,\n")
            for i, f in enumerate(files):
                fh.write(f"{f},{0.6 + 0.1 * i},{'clean' if i else 'flap'}\n")
    with open(os.path.join(folder, "fields.csv"), "w") as fh:
        fh.write("name,units\ncoordinates,m\np,Pa\nU,m s-1\n")


def test_first_call_writes_templates(tmp_path):
    folder = str(tmp_path / "runs")
    files = write_runs(folder)
    with open(os.path.join(folder, "._run_000.vtu"), "wb") as fh:     # macOS metadata
        fh.write(b"\0\5\26\7")
    report = gamut_vtk.import_folder(folder, str(tmp_path / "s.gamut"))
    assert not report["ok"] and len(report["templates"]) == 2
    lines = open(os.path.join(folder, "parameters.csv")).read().splitlines()
    assert lines[:2] == ["file", "units"] and lines[2:] == files
    fields = open(os.path.join(folder, "fields.csv")).read().splitlines()
    assert fields == ["name,units", "coordinates,", "U,", "p,"]    # zone: a mesh label
    assert not os.path.exists(tmp_path / "s.gamut")


def test_import_reads_back_and_round_trips(tmp_path):
    folder = str(tmp_path / "runs")
    files = write_runs(folder)
    fill_tables(folder, files)
    out = str(tmp_path / "s.gamut")
    report = gamut_vtk.import_folder(folder, out)
    assert report["ok"], report
    assert report["geometry"] == "fixed" and report["mesh_labels"] == ["zone"]
    assert report["fields"] == ["U_x", "U_y", "U_z", "p"]
    role, *more = report["notes"]
    assert more == ["voxels stored as hexahedra"] and role.startswith("mach: ") and "gives no role, so it is design" in role
    with gamut.open(out) as s:
        assert s.row_count == 3 and s.type == "shared"
        assert s.get_label("file").tolist() == files
        assert s.get_label("config").tolist() == ["flap", "clean", "clean"]
        np.testing.assert_allclose(s.get_parameter("mach"), [0.6, 0.7, 0.8])
        assert s.describe("U_y")["vector"] == "U" and s.describe("U_y")["axis"] == "y"
        assert s.get_field("U_x").dtype == np.float32      # precision kept
        first = gamut_vtk.from_pyvista(pv.read(os.path.join(folder, files[1])))
        np.testing.assert_array_equal(s.get_field("p", rows=1), first["point_data"]["p"])
        np.testing.assert_array_equal(s.get_field("U_z", rows=1), first["cell_data"]["U"][:, 2])
        grid = gamut_vtk.to_pyvista(s, 2)
        original = pv.read(os.path.join(folder, files[2]))
        np.testing.assert_array_equal(grid.points, original.points)
        np.testing.assert_array_equal(grid.cell_data["U"], original.cell_data["U"])
        np.testing.assert_array_equal(grid.cell_data["zone"], original.cell_data["zone"])
    # Export and import again: the same study.
    back = str(tmp_path / "back")
    assert gamut_vtk.export_study(out, back)["ok"]
    again = str(tmp_path / "again.gamut")
    assert gamut_vtk.import_folder(back, again)["ok"]
    with gamut.open(out) as a, gamut.open(again) as b:
        for name in ("p", "U_x", "U_y", "U_z"):
            np.testing.assert_array_equal(a.get_field(name), b.get_field(name))
        np.testing.assert_array_equal(a.get_parameter("mach"), b.get_parameter("mach"))
        assert a.get_label("config").tolist() == b.get_label("config").tolist()
        assert a.describe("mach")["units"] == b.describe("mach")["units"] == "1"
        for x, y in zip(a.get_cells(), b.get_cells()):
            np.testing.assert_array_equal(x, y)


def test_rerun_refuses_and_keeps_the_existing_output(tmp_path):
    folder = str(tmp_path / "runs")
    fill_tables(folder, write_runs(folder))
    out = tmp_path / "s.gamut"
    assert gamut_vtk.import_folder(folder, str(out))["ok"]
    before = out.read_bytes()
    with pytest.raises(gamut.GamutError):
        gamut_vtk.import_folder(folder, str(out))
    assert out.read_bytes() == before


def test_morphing_geometry_is_stored_per_run(tmp_path):
    folder = str(tmp_path / "runs")
    files = write_runs(folder, morph=True)
    fill_tables(folder, files)
    out = str(tmp_path / "s.gamut")
    assert gamut_vtk.import_folder(folder, out)["geometry"] == "per run"
    with gamut.open(out) as s:
        np.testing.assert_array_equal(s.get_points(row=2),
                                      pv.read(os.path.join(folder, files[2])).points)


def test_runs_on_different_meshes_are_a_changing_mesh(tmp_path):
    folder = str(tmp_path / "runs")
    os.makedirs(folder)
    files = []
    for i, nx in enumerate((4, 5, 7)):                  # each run meshed on its own
        g = pv.ImageData(dimensions=(nx, 3, 2)).cast_to_unstructured_grid()
        g.point_data["p"] = np.arange(g.n_points, dtype=np.float64) + 100 * i
        g.cell_data["U"] = np.ones((g.n_cells, 3), dtype=np.float32) * i
        g.cell_data["zone"] = (np.arange(g.n_cells) % 2).astype(np.int32)
        files.append(f"run_{i:03d}.vtu")
        g.save(os.path.join(folder, files[-1]))
    fill_tables(folder, files)
    out = str(tmp_path / "s.gamut")
    report = gamut_vtk.import_folder(folder, out)
    assert report["ok"] and report["geometry"] == "a mesh per run", report
    with gamut.open(out) as s:
        assert s.type == "changing"
        for row, f in enumerate(files):
            g = pv.read(os.path.join(folder, f))
            np.testing.assert_array_equal(s.get_points(row=row), g.points)
            np.testing.assert_array_equal(s.get_field("p", rows=row), g.point_data["p"])
            np.testing.assert_array_equal(s.get_mesh_label("zone", row=row), g.cell_data["zone"])
            assert len(s.get_cells(row=row)[0]) == g.n_cells
    back = str(tmp_path / "back")
    gamut_vtk.export_study(out, back)
    assert pv.read(os.path.join(back, files[2])).n_points == pv.read(os.path.join(folder, files[2])).n_points


def test_transients_get_their_run_group(tmp_path):
    folder = str(tmp_path / "runs")
    files = write_runs(folder)
    fill_tables(folder, files, time=True)
    out = str(tmp_path / "s.gamut")
    assert gamut_vtk.import_folder(folder, out)["ok"]
    with gamut.open(out) as s:
        assert s.describe("t")["run_group"] == "case" and s.addons == ["time"]


def test_problems_are_reported_together(tmp_path):
    folder = str(tmp_path / "runs")
    files = write_runs(folder)
    other = plate()
    other = other.extract_cells([0, 1])                 # fewer cells: another mesh
    other.point_data["p"] = np.zeros(other.n_points)
    other.save(os.path.join(folder, files[1]))
    with open(os.path.join(folder, "parameters.csv"), "w") as fh:
        fh.write("file,mach,config\nunits,,\n")
        fh.write(f"{files[0]},0.6,a\n{files[1]},,b\n{files[2]},0.8,c\n")
    with open(os.path.join(folder, "fields.csv"), "w") as fh:
        fh.write("name,units\ncoordinates,m\np,Pa\n")
    with pytest.raises(gamut_vtk.Problems) as e:
        gamut_vtk.import_folder(folder, str(tmp_path / "s.gamut"))
    text = "\n".join(e.value.problems)
    assert "line 4, column mach: blank" in text
    assert "column mach needs units" in text
    # The CSV problems stop the import before any VTK file is compared.
    with open(os.path.join(folder, "parameters.csv"), "w") as fh:
        fh.write("file,mach\nunits,1\n" + "".join(f"{f},0.5\n" for f in files))
    with pytest.raises(gamut_vtk.Problems) as e:
        gamut_vtk.import_folder(folder, str(tmp_path / "s.gamut"))
    text = "\n".join(e.value.problems)
    assert f"{files[1]}: its arrays" in text
    assert not os.path.exists(tmp_path / "s.gamut")


def test_bad_units_are_the_librarys_refusal(tmp_path):
    folder = str(tmp_path / "runs")
    files = write_runs(folder, n=2)
    fill_tables(folder, files)
    with open(os.path.join(folder, "fields.csv"), "w") as fh:
        fh.write("name,units\ncoordinates,m\np,Pa//s\nU,m s-1\n")
    out = str(tmp_path / "s.gamut")
    with pytest.raises(gamut.GamutError) as e:
        gamut_vtk.import_folder(folder, out)
    assert e.value.rule == "E7" and "p" in e.value.path
    assert not os.path.exists(out)


def test_command_line_json(tmp_path, capsys):
    folder = str(tmp_path / "runs")
    files = write_runs(folder, n=2)
    assert gamut_vtk.main(["import", folder, "--json"]) == 2     # templates to fill in
    assert len(json.loads(capsys.readouterr().out)["templates"]) == 2
    fill_tables(folder, files)
    out = str(tmp_path / "s.gamut")
    assert gamut_vtk.main(["import", folder, "-o", out, "--json"]) == 0
    report = json.loads(capsys.readouterr().out)
    assert report["ok"] and report["rows"] == 2
    assert gamut_vtk.main(["export", out, str(tmp_path / "out"), "--json"]) == 0
    assert json.loads(capsys.readouterr().out)["files"] == ["run_000.vtu", "run_001.vtu"]


def test_point_and_cell_arrays_sharing_a_name_are_both_kept(tmp_path):
    folder = str(tmp_path / "runs")
    files = write_runs(folder, n=2)
    for f in files:                                       # foamToVTK's habit
        g = pv.read(os.path.join(folder, f))
        g.cell_data["p"] = np.arange(g.n_cells, dtype=np.float64) + 0.5
        g.save(os.path.join(folder, f))
    fill_tables(folder, files)
    out = str(tmp_path / "s.gamut")
    report = gamut_vtk.import_folder(folder, out)
    assert "p" in report["fields"] and "p_cell" in report["fields"]
    assert any("p_cell" in n for n in report["notes"])
    with gamut.open(out) as s:
        assert s.describe("p_cell")["location"] == "cell"
        np.testing.assert_array_equal(s.get_field("p_cell", rows=0), np.arange(6) + 0.5)


def test_a_name_two_arrays_give_is_refused(tmp_path):
    folder = str(tmp_path / "runs")
    files = write_runs(folder, n=2)
    for f in files:
        g = pv.read(os.path.join(folder, f))
        g.cell_data["U_x"] = np.zeros(g.n_cells)          # collides with U's x part
        g.save(os.path.join(folder, f))
    fill_tables(folder, files)
    with open(os.path.join(folder, "fields.csv"), "a") as fh:
        fh.write("U_x,m s-1\n")
    with pytest.raises(gamut_vtk.Problems) as e:
        gamut_vtk.import_folder(folder, str(tmp_path / "s.gamut"))
    assert "both give the name U_x" in "\n".join(e.value.problems)


def test_export_names_stay_apart_and_csv_is_quoted(tmp_path):
    a, b = str(tmp_path / "a"), str(tmp_path / "b")
    for folder in (a, b):
        files = write_runs(folder, n=2)
        fill_tables(folder, files)
    with open(os.path.join(a, "parameters.csv"), "w") as fh:
        fh.write('file,mach,config\nunits,1,\nrun_000.vtu,0.6,"flaps, down"\nrun_001.vtu,0.7,clean\n')
    sa, sb = str(tmp_path / "a.gamut"), str(tmp_path / "b.gamut")
    assert gamut_vtk.import_folder(a, sa)["ok"] and gamut_vtk.import_folder(b, sb)["ok"]
    gamut.append(sa, sb)
    back = str(tmp_path / "back")
    files = gamut_vtk.export_study(sa, back)["files"]
    assert len(set(files)) == 4                            # none written twice
    again = str(tmp_path / "again.gamut")
    assert gamut_vtk.import_folder(back, again)["ok"]
    with gamut.open(sa) as x, gamut.open(again) as y:
        assert x.get_label("config").tolist() == y.get_label("config").tolist()
        assert y.get_label("config")[0] == "flaps, down"
        np.testing.assert_array_equal(x.get_field("p"), y.get_field("p"))


def test_export_shows_a_marking_unless_told_not_to(tmp_path, capsys):
    """Exporting opens the study: a marked one shows its notice on stderr,
    and --no-marking-notice turns it off for the command's run."""
    path = str(tmp_path / "m.gamut")
    points = np.array([[0.0, 0, 0], [1, 0, 0], [1, 1, 0], [0, 1, 0]])
    cells = (np.array([5, 5], np.uint8), np.array([0, 3, 6]), np.array([0, 1, 2, 0, 2, 3]))
    with gamut.create(path, writer="t", mesh="shared", per="fixed", parameters={"x": "1"},
                      coordinates={"units": "m", "axes": 3}, fields={"p": {"units": "Pa", "at": "node"}},
                      portion_marking="Example marking: for the study team only") as s:
        s.set_mesh(points, cells)
        s.add_runs({"x": [1.0]}, fields={"p": np.zeros((1, 4))})
    gamut.set_marking_notice(True)
    assert gamut_vtk.main(["--no-marking-notice", "export", path, str(tmp_path / "a")]) == 0
    assert "portion marking" not in capsys.readouterr().err
    assert gamut_vtk.main(["export", path, str(tmp_path / "b")]) == 0
    assert "Example marking: for the study team only" in capsys.readouterr().err


def square(**arrays):
    """One cell of four nodes, with these point arrays."""
    grid = pv.UnstructuredGrid(np.array([4, 0, 1, 2, 3]), np.array([9], np.uint8),
                               np.array([[0.0, 0, 0], [1, 0, 0], [1, 1, 0], [0, 1, 0]]))
    for name, values in arrays.items():
        grid.point_data[name] = values
    return grid


def write_folder(folder, grids, runs="a\n1\n1\n2\n", fields="p,Pa\n", ext=".vtu"):
    """A folder ready to import: `runs` holds the columns beside `file`: header, units, a line a run."""
    os.makedirs(folder)
    first = ["file", "units"] + [f"run_{i}{ext}" for i in range(len(grids))]
    for name, grid in zip(first[2:], grids):
        grid.save(os.path.join(folder, name))
    with open(os.path.join(folder, "parameters.csv"), "w", encoding="utf-8") as fh:
        fh.writelines(f"{a},{b}\n" for a, b in zip(first, runs.splitlines()))
    with open(os.path.join(folder, "fields.csv"), "w", encoding="utf-8") as fh:
        fh.write("name,units\ncoordinates,m\n" + fields)
    return str(folder)


def refused(folder, out, **options):
    with pytest.raises(gamut_vtk.Problems) as e:
        gamut_vtk.import_folder(str(folder), str(out), **options)
    assert not os.path.exists(out)
    return e.value.problems


def square_study(path, fields, files=None, n=1, mesh_labels=None, **declared):
    """n runs on one square; run k's field j is 10 k + j at every node."""
    with gamut.create(str(path), writer="t", mesh="shared", per="fixed", parameters={"a": "1"},
                      labels={"file": "categorical"} if files else None, fields=fields,
                      mesh_labels={k: v[0] for k, v in (mesh_labels or {}).items()},
                      coordinates={"units": "m", "axes": 3}, **declared) as s:
        s.set_mesh(np.array([[0.0, 0, 0], [1, 0, 0], [1, 1, 0], [0, 1, 0]]),
                   (np.array([9], np.uint8), [0, 4], [0, 1, 2, 3]),
                   {k: v[1] for k, v in (mesh_labels or {}).items()})
        for i in range(n):
            values = {"a": float(i), **({"file": files[i]} if files else {}),
                      **{k: 1.0 for k in declared.get("scalars", {})}}
            s.add_run(values, fields={f: np.full(4 if spec.get("at") != "cell" else 1, 10.0 * i + j)
                                      for j, (f, spec) in enumerate(fields.items())})
    return str(path)


def component(axis, vector="U"):
    return {"units": "m s-1", "vector": vector, "axis": axis}


def test_an_integer_array_of_several_components_is_no_mesh_label(tmp_path):
    colors = np.arange(12, dtype=np.uint8).reshape(4, 3)
    folder = write_folder(tmp_path / "r", [square(p=np.zeros(4), colors=colors)] * 2)
    problems = refused(folder, tmp_path / "s.gamut")
    assert len(problems) == 1 and "array colors: 3 integers per node" in problems[0]
    assert gamut_vtk.import_folder(folder, str(tmp_path / "s.gamut"), skip=("colors",))["ok"]


def test_no_exported_file_is_written_twice(tmp_path):
    """The id that keeps two names apart can make a third's, and A.vtu is a.vtu on some disks."""
    files = ["a.vtu", "sub/a.vtu", "a_1.vtu", "B.vtu", "b.vtu"]
    path = square_study(tmp_path / "s.gamut", {"p": {"units": "Pa"}}, files, n=5)
    back = str(tmp_path / "back")
    names = gamut_vtk.export_study(path, back)["files"]
    assert len({n.casefold() for n in names}) == 5 and names[2] == "a_1.vtu"
    again = str(tmp_path / "again.gamut")
    assert gamut_vtk.import_folder(back, again)["ok"]
    with gamut.open(again) as s:
        assert s.get_field("p")[:, 0].tolist() == [0, 10, 20, 30, 40]


def test_a_table_of_another_folder_reads_the_runs_of_the_folder_given(tmp_path):
    for name, value in (("one", 1.0), ("two", 2.0)):
        write_folder(tmp_path / name, [square(p=np.full(4, value))] * 2)
    table, out = str(tmp_path / "one" / "parameters.csv"), str(tmp_path / "s.gamut")
    assert gamut_vtk.import_folder(str(tmp_path / "two"), out, parameters=table)["ok"]
    with gamut.open(out) as s:
        assert s.get_field("p")[:, 0].tolist() == [2.0, 2.0]
    os.remove(tmp_path / "two" / "run_1.vtu")
    problems = refused(tmp_path / "two", tmp_path / "t.gamut", parameters=table)
    assert problems == [f"{table}: run_1.vtu does not exist in {tmp_path / 'two'}"]


@pytest.mark.skipif(os.name == "nt", reason="links need a privilege on Windows")
def test_a_table_beside_the_folder_names_files_by_its_own_paths(tmp_path):
    folder, out = tmp_path / "runs", str(tmp_path / "s.gamut")
    write_folder(folder, [square(p=np.full(4, v)) for v in (1.0, 2.0)])
    table = tmp_path / "design.csv"
    table.write_text((folder / "parameters.csv").read_text().replace("run_", "runs/run_"))
    os.remove(folder / "parameters.csv")
    assert gamut_vtk.import_folder(str(folder), out, parameters=str(table))["ok"]
    with gamut.open(out) as s:
        assert s.get_field("p")[:, 0].tolist() == [1.0, 2.0]
    # The runs may be links to files kept elsewhere.
    os.makedirs(tmp_path / "store")
    for name in ("run_0.vtu", "run_1.vtu"):
        os.rename(folder / name, tmp_path / "store" / name)
        os.symlink(tmp_path / "store" / name, folder / name)
    linked = gamut_vtk.import_folder(str(folder), str(tmp_path / "l.gamut"), parameters=str(table))
    assert linked["ok"] and linked["rows"] == 2
    # runs/run_0.vtu from the table and from the folder are now two files.
    os.makedirs(folder / "runs")
    shutil.copy(folder / "run_1.vtu", folder / "runs" / "run_0.vtu")
    problems = refused(folder, tmp_path / "t.gamut", parameters=str(table))
    assert len(problems) == 1 and "runs/run_0.vtu is both" in problems[0]


def test_a_name_given_twice_in_a_table_is_refused(tmp_path, capsys):
    grids, out = [square(p=np.zeros(4))], tmp_path / "s.gamut"
    folder = write_folder(tmp_path / "f", grids, fields="p,Pa\np,kPa\n")
    assert refused(folder, out) == [f"{os.path.join(folder, 'fields.csv')}: p is given twice"]
    for name, column in (("a", "a"), ("b", "file")):
        folder = write_folder(tmp_path / name, grids, runs=f"a,{column}\n1,1\n1,2\n")
        assert gamut_vtk.main(["import", folder, "-o", str(out), "--json"]) == 1
        problems = json.loads(capsys.readouterr().out)["problems"]
        assert problems == [f"{os.path.join(folder, 'parameters.csv')}: the column '{column}' is given twice"]


def test_an_integer_no_float64_equals_is_refused_with_its_line(tmp_path):
    big = 2**53 + 1
    folder = write_folder(tmp_path / "r", [square(p=np.zeros(4))] * 2, runs=f"a\n1\n1\n{big}\n")
    problems = refused(folder, tmp_path / "s.gamut")
    assert len(problems) == 1 and f"line 4, column a: E4: {big} is not exact" in problems[0]


def test_a_number_float64_cannot_hold_is_refused_with_its_line(tmp_path):
    folder = write_folder(tmp_path / "r", [square(p=np.zeros(4))] * 2, runs="a\n1\n1\n-1e400\n")
    problems = refused(folder, tmp_path / "s.gamut")
    assert len(problems) == 1 and "line 4, column a: E4: -1e400 is outside float64's range" in problems[0]
    folder = write_folder(tmp_path / "i", [square(p=np.zeros(4))] * 2, runs="a\n1\n1\ninf\n")
    gamut_vtk.import_folder(str(folder), str(tmp_path / "i.gamut"))
    with gamut.open(str(tmp_path / "i.gamut")) as f:
        assert f.get_parameter("a").tolist() == [1.0, np.inf]


def test_vector_components_keep_their_axes(tmp_path):
    out, back = str(tmp_path / "again.gamut"), str(tmp_path / "b")
    path = square_study(tmp_path / "s.gamut", {"ux": component("x"), "uz": component("z")})
    report = gamut_vtk.export_study(path, back)
    assert "the vector U has no component along y: zeros" in report["notes"][0]
    assert pv.read(os.path.join(back, "run_000000.vtu")).point_data["U"][0].tolist() == [0, 0, 1]
    gamut_vtk.import_folder(back, out)
    with gamut.open(out) as s:
        assert s.describe("U_z")["axis"] == "z" and s.get_field("U_z", rows=0).tolist() == [1] * 4
    # A plane's x and y stay two components, and nothing is invented.
    path = square_study(tmp_path / "p.gamut", {"ux": component("x"), "uy": component("y")})
    report = gamut_vtk.export_study(path, str(tmp_path / "c"))
    assert report["notes"] == []
    assert pv.read(str(tmp_path / "c" / "run_000000.vtu")).point_data["U"].shape == (4, 2)


def test_a_vector_named_as_another_array_replaces_none(tmp_path):
    fields = {"U": {"units": "1"}, "ux": component("x"), "uy": component("y"), "uz": component("z"),
              "vx": {**component("x", "zone"), "at": "cell"}}
    path = square_study(tmp_path / "s.gamut", fields, mesh_labels={"zone": ({"at": "node"}, [1, 2, 3, 4])})
    back, out = str(tmp_path / "b"), str(tmp_path / "again.gamut")
    notes = gamut_vtk.export_study(path, back)["notes"]
    assert any("the vector U is written as U_vector" in n for n in notes)
    grid = pv.read(os.path.join(back, "run_000000.vtu"))
    assert grid.point_data["U"].tolist() == [0] * 4 and grid.point_data["U_vector"][0].tolist() == [1, 2, 3]
    assert grid.point_data["zone"].tolist() == [1, 2, 3, 4] and "zone_vector" in grid.cell_data
    assert gamut_vtk.import_folder(back, out)["ok"]
    with gamut.open(out) as s:                           # each array with its own units
        assert s.describe("U")["units"] == "1" and s.describe("U_vector_x")["units"] == "m s-1"


@pytest.mark.parametrize("ext, binary, cut", [(".vtk", True, 200), (".vtk", False, 200), (".vtu", True, 200)])
def test_a_file_cut_short_is_refused(tmp_path, ext, binary, cut):
    """VTK returns a grid all the same, with whatever memory held for the missing values."""
    grid = plate()
    grid.point_data["p"] = 1 + np.arange(grid.n_points) / 7
    folder = write_folder(tmp_path / "r", [grid, grid], ext=ext)
    path = os.path.join(folder, f"run_1{ext}")
    grid.save(path, binary=binary)
    left = open(path, "rb").read()[:-cut]
    with open(path, "wb") as fh:
        fh.write(left if binary else left.rstrip())      # ending in a number, where VTK says nothing
    problems = refused(folder, tmp_path / "s.gamut")
    assert len(problems) == 1 and "run_1" in problems[0] and "VTK could not read it whole" in problems[0]


def test_an_ascii_file_without_a_last_line_end_is_read(tmp_path):
    grid = square(p=np.arange(4.0) + 0.5)
    folder = write_folder(tmp_path / "r", [grid, grid], ext=".vtk")
    path = os.path.join(folder, "run_1.vtk")
    grid.save(path, binary=False)
    text = open(path, "rb").read().rstrip()
    with open(path, "wb") as fh:
        fh.write(text)
    report = gamut_vtk.import_folder(folder, str(tmp_path / "s.gamut"))
    assert report["ok"] and any("run_1.vtk ends without a line end" in n for n in report["notes"])
    with gamut.open(str(tmp_path / "s.gamut")) as s:
        assert s.get_field("p", rows=1).tolist() == [0.5, 1.5, 2.5, 3.5]


def test_what_cannot_be_read_or_written_is_a_problem_not_a_traceback(tmp_path, capsys):
    path = square_study(tmp_path / "s.gamut", {"p": {"units": "Pa"}})
    (tmp_path / "taken").write_text("a file")
    blocks = write_folder(tmp_path / "blocks", [square(p=np.zeros(4))], ext=".vtu")
    pv.MultiBlock([square()]).save(os.path.join(blocks, "m.vtm"))
    with open(os.path.join(blocks, "parameters.csv"), "w") as fh:
        fh.write("file,a\nunits,1\nm.vtm,1\n")
    short = write_folder(tmp_path / "short", [square(p=np.zeros(4))])
    with open(os.path.join(short, "parameters.csv"), "w") as fh:
        fh.write("file,a,b\n\nunits,1,1\nrun_0.vtu,1\n")
    missing = str(tmp_path / "none.csv")
    for argv, says in ((["import", str(tmp_path / "none")], "none"),
                       (["export", path, str(tmp_path / "taken")], "taken"),
                       (["import", blocks], "not one mesh"),
                       (["import", short], "line 4, column b: blank"),
                       (["import", blocks, "--fields", missing], "none.csv: does not exist")):
        out = [] if argv[0] == "export" else ["-o", str(tmp_path / "x.gamut")]
        assert gamut_vtk.main([*argv, *out, "--json"]) == 1, argv
        assert says in "".join(json.loads(capsys.readouterr().out)["problems"]), argv


def test_a_template_quotes_a_name_with_a_comma(tmp_path):
    folder = tmp_path / "r"
    folder.mkdir()
    square(**{"Stress, von Mises": np.zeros(4)}).save(folder / "case 1, coarse.vtu")
    assert not gamut_vtk.import_folder(str(folder), str(tmp_path / "s.gamut"))["ok"]
    assert "Stress, von Mises" in gamut_vtk.read_fields(str(folder / "fields.csv"))
    runs, *_ = gamut_vtk.read_parameters(str(folder / "parameters.csv"))
    assert runs["file"].tolist() == ["case 1, coarse.vtu"]


def test_an_export_says_what_it_leaves_out(tmp_path, capsys):
    path = square_study(tmp_path / "s.gamut", {"p": {"units": "Pa"}}, scalars={"cl": "1"},
                        constants={"area": (2.5, "m2")},
                        mesh_labels={"zone": ({"at": "node", "categories": ["inlet", "wall"]}, [0, 1, 1, 0])})
    assert gamut_vtk.main(["export", path, str(tmp_path / "b")]) == 0
    out = capsys.readouterr().out
    assert "the mesh label zone is written as its codes, without their names: 0 inlet, 1 wall" in out
    assert "not in the VTK files: the scalars cl; the constants area" in out


def test_a_folder_named_by_a_dot_gives_the_file_its_name(tmp_path, monkeypatch, capsys):
    folder = tmp_path / "campaign"
    write_folder(folder, [square(p=np.zeros(4))])
    monkeypatch.chdir(folder)
    assert gamut_vtk.main(["import", "."]) == 0
    assert (tmp_path / "campaign.gamut").is_file() and not (folder / "..gamut").exists()


def test_a_missing_result_in_the_runs_table_is_not_taken_for_a_name(tmp_path, capsys):
    folder = tmp_path / "campaign"
    write_folder(folder, [square(p=np.zeros(4)), square(p=np.ones(4))])
    rows = (folder / "parameters.csv").read_text().splitlines()
    more = ["cl", "1"] + ["0.5", "nan"]
    (folder / "parameters.csv").write_text("\n".join(f"{r},{m}" for r, m in zip(rows, more)) + "\n")
    assert gamut_vtk.main(["import", str(folder)]) == 1
    err = capsys.readouterr().err
    assert "column cl: nan" in err and "leave its column out" in err and "label" not in err


def test_the_steps_of_one_run_come_back_without_a_group(tmp_path):
    p, folder = str(tmp_path / "s.gamut"), str(tmp_path / "out")
    with gamut.create(p, writer="t", parameters={"t": {"units": "s", "role": "time"}}, fields={"T": "K"},
                      mesh="shared", per="fixed", coordinates={"units": "m"}) as s:
        s.set_mesh(np.eye(3), ([5], [0, 3], [0, 1, 2]))
        for i in range(3):
            s.add_run({"t": 0.1 * i}, fields={"T": np.arange(3.0) + i})
    gamut_vtk.export_study(p, folder)
    assert gamut_vtk.import_folder(folder, str(tmp_path / "back.gamut"))["ok"]
    with gamut.open(str(tmp_path / "back.gamut")) as r:
        assert r.get_parameter("t").tolist() == [0.0, 0.1, 0.2] and "run_group" not in r.describe("t")


def test_an_integer_array_past_the_label_codes_names_its_file(tmp_path, capsys):
    folder = tmp_path / "campaign"
    write_folder(folder, [square(p=np.zeros(4), id=np.array([1, 2, 3, 2**31], dtype=np.int64))])
    assert gamut_vtk.main(["import", str(folder)]) == 1
    err = capsys.readouterr().err
    assert "array id: holds an integer outside -2147483648 to 2147483647 (run_0.vtu)" in err


def test_point_clouds_of_different_size_are_a_changing_mesh(tmp_path):
    """They have the same cells, none, and passed for one mesh."""
    folder = tmp_path / "clouds"
    clouds = [pv.UnstructuredGrid(np.array([], np.int64), np.array([], np.uint8), np.eye(n)[:, :3]) for n in (4, 8)]
    for cloud in clouds:
        cloud.point_data["p"] = np.arange(cloud.n_points, dtype=float)
    write_folder(folder, clouds)
    out = str(tmp_path / "s.gamut")
    assert gamut_vtk.import_folder(str(folder), out)["geometry"] == "a mesh per run"
    with gamut.open(out) as r:
        assert [r.get_field("p", rows=i).tolist() for i in (0, 1)] == [list(range(4)), list(range(8))]


def test_one_time_written_two_ways_is_given_twice(tmp_path):
    folder = tmp_path / "steps"
    write_folder(folder, [square(p=np.zeros(4)), square(p=np.ones(4))], runs="t\ns\n0\n0.0\n")
    table = folder / "parameters.csv"
    table.write_text(table.read_text().replace("units,s\n", "units,s\nrole,time\n"))
    assert "gives one time twice" in refused(folder, tmp_path / "s.gamut")[0]


@pytest.mark.skipif(not os.path.exists("/dev/full"), reason="needs /dev/full")
@pytest.mark.parametrize("name", ["run_000001.vtu", "parameters.csv", "fields.csv"])
def test_an_export_that_cannot_write_a_file_whole_fails_and_names_it(tmp_path, capsys, name):
    """VTK's writer reported success, or ended the process."""
    path, folder = square_study(tmp_path / "s.gamut", {"p": {"units": "Pa"}}, n=3), tmp_path / "out"
    folder.mkdir()
    (folder / name).symlink_to("/dev/full")
    assert gamut_vtk.main(["export", path, str(folder)]) == 1
    assert f"{folder / name}: No space left on device" in capsys.readouterr().err


def test_an_export_replaces_a_file_whole_or_leaves_it(tmp_path, capsys, monkeypatch):
    path, folder = square_study(tmp_path / "s.gamut", {"p": {"units": "Pa"}}, n=1), tmp_path / "out"
    folder.mkdir()
    kept = tmp_path / "elsewhere.csv"
    kept.write_text("as it was")
    (folder / "fields.csv.part").write_text("someone else's")

    def full(*_):
        raise OSError(errno.ENOSPC, os.strerror(errno.ENOSPC))
    links = os.name != "nt"                       # where a link needs no right of its own
    if links:
        kept.chmod(0o664)
        (folder / "fields.csv").symlink_to(kept)
    else:
        kept = folder / "fields.csv"
        kept.write_text("as it was")
    with monkeypatch.context() as m:
        m.setattr(gamut_vtk, "_replace", full)
        assert gamut_vtk.main(["export", path, str(folder)]) == 1
    assert "No space left" in capsys.readouterr().err or not links
    assert kept.read_text() == "as it was"
    assert sorted(os.listdir(folder)) == ["fields.csv", "fields.csv.part"]
    assert gamut_vtk.main(["export", path, str(folder)]) == 0
    assert kept.read_text().startswith("name,units")
    assert (folder / "fields.csv.part").read_text() == "someone else's"
    if links:
        assert (folder / "fields.csv").is_symlink() and kept.stat().st_mode & 0o777 == 0o664


@pytest.mark.skipif(os.name == "nt", reason="Windows refuses such a file, which another program has open")
def test_an_export_writes_a_file_whose_folder_lets_no_other_take_its_place(tmp_path, monkeypatch):
    # A folder without write permission, or a sticky one with another user's file.
    path, folder = square_study(tmp_path / "s.gamut", {"p": {"units": "Pa"}}, n=1), tmp_path / "out"
    assert gamut_vtk.main(["export", path, str(folder)]) == 0
    for name in os.listdir(folder):
        (folder / name).write_text("as it was")

    def refused(*_, **__):
        raise PermissionError(errno.EPERM, os.strerror(errno.EPERM))
    for step in ("_replace", "tempfile.mkstemp"):
        with monkeypatch.context() as m:
            m.setattr(gamut_vtk if step == "_replace" else gamut_vtk.tempfile, step.split(".")[-1], refused)
            assert gamut_vtk.main(["export", path, str(folder)]) == 0
        assert (folder / "fields.csv").read_text().startswith("name,units")
        assert not [x for x in os.listdir(folder) if x.endswith(".part")]


def test_a_vtu_reads_as_the_file_pyvista_saves(tmp_path):
    path = square_study(tmp_path / "s.gamut", {"p": {"units": "Pa"}})
    gamut_vtk.export_study(path, str(tmp_path / "out"))
    with gamut.open(path) as s:
        gamut_vtk.to_pyvista(s, 0).save(tmp_path / "saved.vtu")
    ours, saved = pv.read(tmp_path / "out" / "run_000000.vtu"), pv.read(tmp_path / "saved.vtu")
    assert ours == saved and ours.points.dtype == saved.points.dtype      # the bytes differ by VTK's version
    assert {k: v.dtype for k, v in ours.point_data.items()} == {k: v.dtype for k, v in saved.point_data.items()}


def test_a_run_vtk_cannot_write_is_named(tmp_path, monkeypatch):
    path = square_study(tmp_path / "s.gamut", {"p": {"units": "Pa"}})

    class Fails(gamut_vtk.vtkXMLUnstructuredGridWriter):
        def Write(self):
            return 0

    monkeypatch.setattr(gamut_vtk, "vtkXMLUnstructuredGridWriter", Fails)
    with pytest.raises(gamut_vtk.Problems, match="run_000000.vtu: VTK could not write this run"):
        gamut_vtk.export_study(path, str(tmp_path / "out"))
    assert os.listdir(tmp_path / "out") == []


def test_an_export_on_windows_makes_every_file_it_reports(tmp_path, monkeypatch):
    """Windows keeps "M0.8:a2.vtu" out of sight in an empty file "M0.8"."""
    files = ["M0.8:a2.vtu", "M0.8:a4.vtu", "what?.vtu", "ends in a dot..vtu"]
    path = square_study(tmp_path / "s.gamut", {"p": {"units": "Pa"}}, files=files, n=4)
    out = tmp_path / "out"
    monkeypatch.setattr(os, "name", "nt")
    report = gamut_vtk.export_study(path, str(out))
    assert report["files"] == ["M0.8_a2.vtu", "M0.8_a4.vtu", "what_.vtu", "ends in a dot..vtu"]
    assert sorted(os.listdir(out)) == sorted([*report["files"], "parameters.csv", "fields.csv"])


def test_a_table_that_spells_a_file_in_other_letters(tmp_path):
    folder = tmp_path / "runs"
    fill_tables(str(folder), write_runs(str(folder), 3))
    apart = not os.path.exists(folder / "RUN_001.vtu")
    if apart:                                     # where letters count it is another file
        shutil.copy(folder / "run_001.vtu", folder / "RUN_001.vtu")
    table = folder / "parameters.csv"
    table.write_text(table.read_text().replace("run_001", "RUN_001").replace("run_002.vtu,0.8,clean\n", ""))
    left = gamut_vtk.import_folder(str(folder), str(tmp_path / "s.gamut"))["left_out"]
    assert left == ["run_001.vtu"] * apart + ["run_002.vtu"]


def test_a_home_folder_path_is_one_place_for_every_file(tmp_path, monkeypatch):
    """The tables went to a folder called `~` and the grids to the home folder."""
    home, here = tmp_path / "home", tmp_path / "here"
    home.mkdir()
    here.mkdir()
    monkeypatch.setenv("HOME", str(home))
    monkeypatch.setenv("USERPROFILE", str(home))
    monkeypatch.chdir(here)
    square_study(home / "s.gamut", {"p": {"units": "Pa"}})
    gamut_vtk.export_study("~/s.gamut", "~/out")
    assert sorted(os.listdir(home / "out")) == ["fields.csv", "parameters.csv", "run_000000.vtu"]
    assert gamut_vtk.import_folder("~/out", "~/back.gamut", "~/out/parameters.csv", "~/out/fields.csv")["ok"]
    assert (home / "back.gamut").is_file() and os.listdir(here) == []


def test_a_mesh_whose_cells_name_nodes_it_lacks_is_not_exported(tmp_path):
    """The file written crashed the programs that drew it."""
    h5py = pytest.importorskip("h5py")
    p = square_study(tmp_path / "s.gamut", {"T": {"units": "K"}})
    with h5py.File(p, "r+") as f:
        f["mesh/cell_connectivity"][2] = 10**9
    with pytest.raises(gamut.GamutError, match="E10.*names node 1000000000"):
        gamut_vtk.export_study(p, str(tmp_path / "out"))
    assert not list(tmp_path.glob("out/*.vtu"))


def write_in_pieces(folder, name, pieces, inside="", ghost_level=0):
    """One run as a parallel writer leaves it: a file per piece, and the .pvtu that names them."""
    os.makedirs(os.path.join(folder, inside), exist_ok=True)
    sources = [f"{inside}{name}_{i}.vtu" for i in range(len(pieces))]
    for source, grid in zip(sources, pieces):
        grid.save(os.path.join(folder, source))
    arrays = {where: "".join(f'<PDataArray type="{t}" Name="{k}"/>' for k, v in data.items()
                             for t in ["UInt8" if v.dtype == np.uint8 else "Float64"])
              for where, data in (("Point", pieces[0].point_data), ("Cell", pieces[0].cell_data))}
    with open(os.path.join(folder, f"{name}.pvtu"), "w") as fh:
        fh.write('<VTKFile type="PUnstructuredGrid" version="1.0" byte_order="LittleEndian" header_type="UInt32">'
                 f'<PUnstructuredGrid GhostLevel="{ghost_level}"><PPointData>{arrays["Point"]}</PPointData>'
                 f'<PCellData>{arrays["Cell"]}</PCellData>'
                 '<PPoints><PDataArray type="Float64" Name="Points" NumberOfComponents="3"/></PPoints>' +
                 "".join(f'<Piece Source="{s}"/>' for s in sources) + "</PUnstructuredGrid></VTKFile>")
    return sources


def halves(run):
    right = square(p=np.arange(4.0) + 10 * run + 4)
    right.points[:, 0] += 1
    return [square(p=np.arange(4.0) + 10 * run), right]


@pytest.mark.parametrize("inside", ["", "parts/"])
def test_the_pieces_of_a_parallel_file_are_not_runs(tmp_path, inside):
    folder = tmp_path / "r"
    pieces = [write_in_pieces(folder, f"run_{k}", halves(k), inside) for k in range(2)]
    square(p=np.zeros(4)).save(folder / "whole.vtu")
    out, table = tmp_path / "s.gamut", folder / "parameters.csv"
    assert not gamut_vtk.import_folder(str(folder), str(out))["ok"]
    assert table.read_text().split() == ["file", "units", "run_0.pvtu", "run_1.pvtu", "whole.vtu"]
    (folder / "fields.csv").write_text("name,units\ncoordinates,m\np,Pa\n")
    table.write_text("file,a\nunits,1\n" + "".join(f"{f},1\n" for f in pieces[0] + pieces[1][:1]))
    assert refused(folder, out) == [
        f"{', '.join(pieces[0])} are pieces of one run, run_0.pvtu; name that file in {table} instead, "
        "or move it away if its pieces are runs of their own",
        f"{pieces[1][0]} is a piece of one run, run_1.pvtu; name that file in {table} instead, "
        "or move it away if its pieces are runs of their own"]
    table.write_text("file,a\nunits,1\nrun_0.pvtu,1\nrun_1.pvtu,2\n")
    assert gamut_vtk.import_folder(str(folder), str(out))["left_out"] == ["whole.vtu"]
    with gamut.open(str(out)) as s:
        assert s.get_field("p").tolist() == [[10.0 * k + i for i in range(8)] for k in range(2)]
    os.remove(folder / pieces[1][1])                      # read as a run without a node
    out.unlink()
    assert "run_1.pvtu: VTK could not read it whole" in refused(folder, out)[0]


def test_the_only_piece_of_a_parallel_file_is_a_run(tmp_path):
    folder = tmp_path / "r"
    for k in range(2):
        write_in_pieces(folder, f"run_{k}", halves(k)[:1])
    fill_tables(str(folder), ["run_0_0.vtu", "run_1_0.vtu"])
    report = gamut_vtk.import_folder(str(folder), str(tmp_path / "s.gamut"))
    assert report["ok"] and report["left_out"] == []


def test_pieces_whose_parallel_file_is_not_read_are_refused(tmp_path):
    folder = tmp_path / "r"
    folder.mkdir()
    for i in range(2):
        pv.Plane(center=(i, 0, 0)).save(folder / f"run_{i}.vtp")
    (folder / "run.pvtp").write_text('<VTKFile type="PPolyData"><PPolyData><Piece Source="run_0.vtp"/>'
                                     '<Piece Source="run_1.vtp"/></PPolyData></VTKFile>')
    says = "run_0.vtp, run_1.vtp are pieces of one run, run.pvtp; gamut-vtk does not read that file, so " \
           "write the run as one file"
    assert refused(folder, tmp_path / "s.gamut") == [says] and len(os.listdir(folder)) == 3
    fill_tables(str(folder), ["run_0.vtp", "run_1.vtp"])
    assert refused(folder, tmp_path / "s.gamut") == [says]


def test_a_later_run_of_higher_precision_names_the_file_and_the_order(tmp_path):
    def run(k, points, p, q):
        grid = square(p=np.full(4, k / 3, p), q=np.full(4, k / 7, q))
        grid.points = (np.asarray(grid.points) + k / 3).astype(points)
        return grid
    f4, f8 = np.float32, np.float64
    folder = write_folder(tmp_path / "a", [run(1, f4, f4, f4), run(2, f4, f8, f4), run(3, f8, f8, f4)],
                          runs="a\n1\n1\n2\n3\n", fields="p,Pa\nq,Pa\n")
    table = os.path.join(folder, "parameters.csv")
    says = f"name run_2.vtu first in {table}, and every run is stored as float64"
    first = "float64, and float32 in run_0.vtu, the first run, which decides what is stored; "
    assert refused(folder, tmp_path / "a.gamut") == [f"run_1.vtu: its node array p is {first}{says}",
                                                    f"run_2.vtu: its coordinates are {first}{says}"]
    with open(table, "w") as fh:                          # what the message says to do
        fh.write("file,a\nunits,1\nrun_2.vtu,3\nrun_0.vtu,1\nrun_1.vtu,2\n")
    assert gamut_vtk.import_folder(folder, str(tmp_path / "a.gamut"))["ok"]
    with gamut.open(str(tmp_path / "a.gamut")) as s:
        assert s.get_field("p")[:, 0].tolist() == [3 / 3, float(f4(1 / 3)), 2 / 3]
        assert s.get_field("q").dtype == f4
    # No one file is float64 throughout, so no order would do.
    folder = write_folder(tmp_path / "b", [run(1, f4, f4, f8), run(1, f4, f8, f4)], fields="p,Pa\nq,Pa\n")
    assert refused(folder, tmp_path / "b.gamut") == [f"run_1.vtu: its node array p is {first}write the files "
                                                    "again in one precision"]


def test_every_name_that_is_not_legal_is_listed_at_once(tmp_path, capsys):
    folder = tmp_path / "r"
    folder.mkdir()
    grid = square(**{"Static Pressure": np.zeros(4), "T, K": np.zeros(4), "row": np.zeros(4, np.int32),
                     "Wall Shear": np.zeros((4, 3)), "p": np.zeros(4)})
    grid.cell_data["Static Pressure"] = np.zeros(1)
    grid.save(folder / "a.vtu")

    def listed(problems):
        return [p.partition(": ")[0] for p in problems]
    names = ["array Static Pressure", "array T, K", "array Wall Shear", "array row"]
    assert gamut_vtk.main(["import", str(folder), "--json"]) == 2      # before the tables are filled in
    assert listed(json.loads(capsys.readouterr().out)["problems"]) == names
    (folder / "fields.csv").unlink()
    assert gamut_vtk.main(["import", str(folder), "--skip", "Wall Shear,row"]) == 2
    says = capsys.readouterr().out
    assert says.count("is not a legal name") == 2 and says.count("rename it in the VTK files, or --skip it") == 1
    (folder / "fields.csv").write_text("name,units\ncoordinates,m\nStatic Pressure,Pa\n\"T, K\",K\n"
                                       "Wall Shear,Pa\np,Pa\n")
    (folder / "parameters.csv").write_text("file,a\nunits,1\na.vtu,1\n")
    assert listed(refused(folder, tmp_path / "s.gamut")) == names
    (folder / "parameters.csv").write_text("file,Mach number,b c\nunits,1,\na.vtu,1,x\n")
    assert [p.split('"')[1] for p in refused(folder, tmp_path / "s.gamut")] == ["Mach number", "b c"]


def test_every_unit_that_does_not_parse_is_listed_at_once(tmp_path):
    folder = write_folder(tmp_path / "r", [square(p=np.zeros(4), U=np.zeros((4, 3)))], runs="a\nm//s\n1\n",
                          fields="p,Pa//s\nU,m s-1\n")
    a, f = os.path.join(folder, "parameters.csv"), os.path.join(folder, "fields.csv")
    assert [p.split(": the units")[0] for p in refused(folder, tmp_path / "s.gamut")] == \
        [f"{a}: E7: a", f"{f}: E7: p"]


@pytest.mark.parametrize("points_too", [False, True])
def test_hidden_cells_are_hidden_again_in_the_export(tmp_path, points_too):
    grid = plate()
    grid.point_data["p"] = np.zeros(grid.n_points)
    grid.cell_data["vtkGhostType"] = np.array([0, 0, 0, 0, 0, 32], np.uint8)      # HIDDENCELL
    if points_too:                                        # the cell array becomes vtkGhostType_cell
        grid.point_data["vtkGhostType"] = np.zeros(grid.n_points, np.uint8)
    folder = write_folder(tmp_path / "r", [grid, grid])
    report = gamut_vtk.import_folder(folder, str(tmp_path / "s.gamut"))
    assert report["fields"] == ["p"]
    assert [n.split(" marks")[0] for n in report["notes"] if "marks" in n] == ["run_0.vtu: vtkGhostType"]
    gamut_vtk.export_study(str(tmp_path / "s.gamut"), str(tmp_path / "back"))
    back = pv.read(tmp_path / "back" / "run_1.vtu")
    for data in (back.cell_data, *([back.point_data] if points_too else [])):
        assert data["vtkGhostType"].dtype == np.uint8
    assert back.cell_data["vtkGhostType"].tolist() == [0, 0, 0, 0, 0, 32]
    assert "vtkGhostType_cell" not in back.cell_data
