"""VTK in and out of gamut/1 files, on PyVista and pandas (the `vtk` extra:
`pip install "bijective-gamut[vtk]"`).

    gamut-vtk import RUNS_DIR [-o study.gamut] [--parameters CSV]
                      [--fields CSV] [--skip a,b] [--round-bits N] [--json]
    gamut-vtk export study.gamut OUT_DIR [--json]

(or `python -m gamut.vtk ...`). Opening a marked file prints its portion
marking on stderr, once per file; `gamut-vtk --no-marking-notice ...` turns
that off.

`import` turns a folder of VTK runs (one .vtu, .vtp or legacy .vtk file per
run) into one study file. A run that a parallel program wrote in pieces is
named by its .pvtu file, never by its pieces. The import needs two small
tables beside the runs; on the first call it writes them as templates and
stops:

  parameters.csv   one line per run: the file, then each parameter or label

      file,mach,alpha,config
      units,1,degree,
      role,condition,condition,categorical      (optional line)
      run_000.vtu,0.6,2.0,clean

  fields.csv       the units of every array, and of the coordinates

      name,units
      coordinates,m
      p,Pa
      U,m s-1

A number column is a parameter (float64), a text column a label; the role
line can say otherwise. A parameter with role `time` and one `group` label
make a set of transients; without a group, the steps of one run. Arrays of three components become vectors
(`U_x`, `U_y`, `U_z` with `vector = U`); integer arrays become mesh labels
(on one mesh, the same in every run). Runs with the same cells share one
mesh, its geometry stored once if it never moves and per run otherwise;
runs with different cells keep a mesh each (a changing mesh).

`export` writes one .vtu per run back, with parameters.csv and fields.csv,
which `import` reads again. Its report names what a VTK folder cannot carry
(scalar results, the names of zones and others).

Exit status: 0 done, 1 refused (every problem listed), 2 templates written
and waiting to be filled in. `--json` prints the same report as JSON.

The rest of the package never imports PyVista: `to_pyvista` and
`from_pyvista` here are the bridge, and this module is also a worked
example for anyone writing a converter for another format.
"""

from __future__ import annotations

import argparse
import contextlib
import csv
import errno
import io
import json
import os
import re
import shutil
import sys
import tempfile
import warnings
from typing import Any
from xml.etree import ElementTree

import numpy as np
import pandas as pd
import pyvista as pv
from vtkmodules.vtkCommonCore import vtkOutputWindow, vtkStringOutputWindow
from vtkmodules.vtkIOXML import vtkXMLUnstructuredGridWriter

import gamut
from gamut._notice import shown as _text
from gamut.cli import _csv_lines, _float, _mode, _repeated, _replace, _say

VTK_SUFFIXES = (".vtu", ".vtp", ".vtk")
# Parallel files, each naming the pieces of one run. PyVista reads the first three.
PARALLEL_READ = (".pvtu", ".pvtr", ".pvti")
NUMBER = r"[+-]?(\d+\.?\d*|\.\d+)([eE][+-]?\d+)?"
PARALLEL_SUFFIXES = PARALLEL_READ + (".pvts", ".pvtp")
PARAMETER_ROLES = {"design", "condition", "time"}
LABEL_ROLES = {"group", "categorical", "status", "split"}
AXES = ("x", "y", "z")
# Which cells and points VTK hides or takes as another piece's, by this name and in uint8 alone.
GHOSTS = "vtkGhostType"


class Problems(Exception):
    """What stops an import or export, every problem found at once."""

    def __init__(self, problems: list[str]) -> None:
        super().__init__("\n".join(problems))
        self.problems = problems

    def __reduce__(self) -> tuple[Any, ...]:      # for a worker process, as GamutError's
        return type(self), (self.problems,)


# --- the PyVista bridge -----------------------------------------------------------------


# VTK's axis-aligned cells, from image data and rectilinear grids, are a
# hexahedron and a quadrilateral with nodes in another order.
REORDER = {11: (12, (0, 1, 3, 2, 4, 5, 7, 6)),   # voxel -> hexahedron
           8: (9, (0, 1, 3, 2))}                  # pixel -> quadrilateral
SPEC_CELLS = {1, 3, 5, 7, 9, 10, 12, 13, 14, 21, 22, 23, 24, 25, 26, 27}


def from_pyvista(mesh: Any) -> dict[str, Any]:
    """A PyVista mesh as plain arrays: points, cells (types, offsets,
    connectivity) in the spec's cell types, and its point and cell arrays.
    Voxels and pixels become hexahedra and quadrilaterals."""
    if not isinstance(mesh, pv.DataSet):
        raise Problems([f"a {type(mesh).__name__} is not one mesh; give each block a file of its own"])
    grid = mesh if isinstance(mesh, pv.UnstructuredGrid) else mesh.cast_to_unstructured_grid()
    types = np.array(grid.celltypes, dtype=np.uint8)
    offsets = np.asarray(grid.cell_offsets if hasattr(grid, "cell_offsets") else grid.offset,
                         dtype=np.int64)
    connectivity = np.array(grid.cell_connectivity, dtype=np.int64)
    converted = []
    for vtk_type, (spec_type, order) in REORDER.items():
        cells = np.flatnonzero(types == vtk_type)
        if cells.size:
            starts = offsets[cells][:, None] + np.arange(len(order))
            connectivity[starts] = connectivity[starts][:, list(order)]
            types[cells] = spec_type
            converted.append(vtk_type)
    return {"points": np.asarray(grid.points), "converted": converted,
            "cells": (types, offsets, connectivity),
            "point_data": {k: np.asarray(grid.point_data[k]) for k in grid.point_data.keys()},
            "cell_data": {k: np.asarray(grid.cell_data[k]) for k in grid.cell_data.keys()}}


def _home(path: Any) -> Any:
    """A path with `~` for the home folder, as PyVista takes it."""
    return None if path is None else os.path.expanduser(path)


def _written(path: str, data: bytes) -> None:
    """Writes one file of an export whole, or leaves what was there and names it."""
    target, part = os.path.realpath(path), ""     # a link stays one
    try:
        if os.path.exists(target) and not os.path.isfile(target):       # a device, say
            with open(target, "wb") as file:
                file.write(data)
            return
        if os.path.exists(target) and not os.access(target, os.W_OK):
            raise PermissionError(errno.EACCES, os.strerror(errno.EACCES))
        try:
            fd, part = tempfile.mkstemp(dir=os.path.dirname(target), prefix=f".{os.path.basename(target)[:40]}.",
                                        suffix=".part")
            with open(fd, "wb") as file:
                file.write(data)
            if os.name != "nt":                   # mkstemp's own mode shuts out every other user
                with contextlib.suppress(OSError):
                    os.chmod(part, _mode(target))
            _replace(part, target, path)
        except OSError as e:
            if os.name == "nt" or not os.path.exists(target) or \
                    e.errno not in (errno.EACCES, errno.EPERM, errno.EROFS, errno.EBUSY):
                raise
            # A folder that takes no new file, or lets no other user's go, can
            # hold a file that may be written, as can one mounted by itself.
            with open(target, "wb") as file:
                file.write(data)
    except OSError as e:                          # a full disk names no file
        e.filename, e.filename2 = path, None
        raise
    finally:
        if part and os.path.exists(part):
            os.remove(part)


def _table_text(rows: list[list[str]]) -> bytes:
    text = io.StringIO(newline="")
    csv.writer(text).writerows(rows)
    return text.getvalue().encode("utf-8")


def _vtu(grid: Any, name: str) -> bytes:
    """A grid as the .vtu file `save` writes. Made in memory: on a full disk
    VTK's own writer reports success or ends the process."""
    writer = vtkXMLUnstructuredGridWriter()
    writer.SetInputDataObject(grid)
    writer.SetDataModeToBinary()
    writer.SetCompressorTypeToZLib()
    writer.SetWriteToOutputString(True)
    if not writer.Write():
        raise Problems([f"{name}: VTK could not write this run"])
    return writer.GetOutputString().encode("utf-8")


def _read(folder: str, file: str, notes: list[str] | None = None) -> Any:
    """One VTK file, whole: VTK reports a file cut short beside the grid it
    returns, whose missing values are then whatever memory held."""
    path = os.path.join(folder, file)
    before, said = vtkOutputWindow.GetInstance(), vtkStringOutputWindow()
    vtkOutputWindow.SetInstance(said)
    try:
        with tempfile.TemporaryDirectory() as scratch:
            whole = path
            if _cut_in_a_line(path):
                # VTK takes a number the file ends in as its last, and says
                # nothing of those that are missing, unless a line end follows.
                whole = os.path.join(scratch, "ended.vtk")
                shutil.copyfile(path, whole)
                with open(whole, "ab") as fh:
                    fh.write(b"\n")
                if notes is not None:
                    notes.append(f"{file} ends without a line end; if its copy was cut short, its "
                                 "last number is wrong")
            with warnings.catch_warnings():
                # An error of the reader itself, such as a piece that is missing, which PyVista
                # keeps from VTK's output.
                warnings.filterwarnings("error", r"(?s)The VTK reader .* raised an error")
                mesh = pv.read(whole)
    except UserWarning as e:
        raise Problems([f"{file}: VTK could not read it whole ({_last(str(e))}); copy or write the "
                        "file again"]) from None
    except Exception as e:                        # a file PyVista cannot read, whatever it raises
        raise Problems([f"{file}: cannot be read ({_first(said.GetOutput()) or e})"]) from None
    finally:
        vtkOutputWindow.SetInstance(before)
    text = said.GetOutput()
    if "error" in text.lower():
        raise Problems([f"{file}: VTK could not read it whole ({_first(text)}); copy or write the "
                        "file again"])
    if text.strip() and notes is not None:
        notes.append(f"{file}: VTK says: {_first(text)}")
    if not isinstance(mesh, pv.DataSet):
        raise Problems([f"{file}: holds a {type(mesh).__name__}, not one mesh; give each block a "
                        "file of its own"])
    return from_pyvista(mesh)


def _cut_in_a_line(path: str) -> bool:
    """Whether a legacy ASCII file ends in the middle of a line."""
    if not path.lower().endswith(".vtk"):
        return False
    with open(path, "rb") as fh:
        head = [fh.readline(1024) for _ in range(3)]
        if head[2].strip().upper() != b"ASCII":
            return False
        fh.seek(-1, os.SEEK_END)
        return not fh.read(1).isspace()


def _first(text: str) -> str:
    """The first message in VTK's output, without the object and line it comes from."""
    lines = [line.strip() for line in text.splitlines() if line.strip()]
    return re.sub(r"^\w+ \([0-9A-Fa-fx]+\): ", "", lines[1] if len(lines) > 1 else "".join(lines))


def _last(text: str) -> str:
    """The last line of a message, without the quotes around it."""
    return text.strip().splitlines()[-1].strip().strip('"')


def _parallel(folder: str, files: list[str]) -> dict[str, list[str]]:
    """The parallel files in `folder` and beside `files`, each with the pieces it names;
    all as paths from `folder`."""
    out = {}
    for inner in sorted({""} | {os.path.dirname(f) for f in files}):
        if not os.path.isdir(os.path.join(folder, inner)):
            continue                              # a file that does not exist is reported by its name
        for name in sorted(os.listdir(os.path.join(folder, inner))):
            if not name.lower().endswith(PARALLEL_SUFFIXES) or name.startswith("."):
                continue
            whole = os.path.join(inner, name)
            try:
                pieces = [p.get("Source") for p in ElementTree.parse(os.path.join(folder, whole)).iter("Piece")]
            except (ElementTree.ParseError, OSError, ValueError, LookupError):
                continue                          # damaged; VTK says so where it is named as a run
            out[whole] = [os.path.normpath(os.path.join(inner, p)) for p in pieces if p]
    return out


def _pieces(folder: str, files: list[str], parallel: dict[str, list[str]]) -> dict[str, list[str]]:
    """Which of `files` are pieces, by the parallel file that names them. The
    only piece of its run is the run."""
    named = {p.casefold(): (whole, p) for whole, pieces in parallel.items() if len(pieces) > 1
             for p in pieces}
    out: dict[str, list[str]] = {}
    for f in files:
        whole, piece = named.get(os.path.normpath(f).casefold(), ("", ""))
        # Letters of another case name the same file only where the disk says so.
        given, held = os.path.join(folder, f), os.path.join(folder, piece)
        if whole and os.path.exists(given) and os.path.exists(held) and os.path.samefile(given, held):
            out.setdefault(whole, []).append(f)
    return out


def _piece_problem(whole: str, pieces: list[str], parameters: str) -> str:
    some = ", ".join(pieces[:3]) + (f" and {len(pieces) - 3} more" if len(pieces) > 3 else "")
    held = f"{some} is a piece" if len(pieces) == 1 else f"{some} are pieces"
    what_to_do = f"name that file in {parameters} instead, or move it away if its pieces are runs of their own" \
        if whole.lower().endswith(PARALLEL_READ) else \
        "gamut-vtk does not read that file, so write the run as one file"
    return f"{held} of one run, {whole}; {what_to_do}"


def _vector_arrays(study: gamut.Study) -> dict[tuple[str, str], str]:
    """The array each vector is written as, by location and name: its own
    name, unless a field, a mesh label or another vector has it."""
    taken = {n for where in ("node", "cell") for kind in ("fields", "labels")
             for n in study.names(f"{where}_{kind}")} | {"coordinates"}
    out: dict[tuple[str, str], str] = {}
    for where in ("node", "cell"):
        for name in study.names(f"{where}_fields"):
            d = study.describe(name)
            key = (where, d.get("vector", ""))
            if not key[1] or d.get("axis") not in AXES or key in out:
                continue
            array = key[1]
            while array in taken:
                array += "_vector"
            taken.add(array)
            out[key] = array
    return out


def to_pyvista(study: gamut.Study, row: int) -> pv.UnstructuredGrid:
    """One row of a study file as a PyVista grid: its geometry, every field
    (vector components joined back into one array, with zeros for an axis
    the file has no component on) and the mesh labels. A vector named as
    another array is gets `_vector` after its name. The mesh label
    `vtkGhostType` keeps the name and type by which VTK hides cells."""
    fixed = study.describe("coordinates").get("per", "fixed") == "fixed"
    points = study.get_points() if fixed else study.get_points(row=row)
    types, offsets, connectivity = study.get_cells(row=row) if study.type == "changing" \
        else study.get_cells()
    counts = np.diff(offsets)
    legacy = np.insert(connectivity, offsets[:-1], counts)
    grid = pv.UnstructuredGrid(legacy, types, np.asarray(points, dtype=np.float64)
                               if points.shape[1] == 3 else _pad3(points))
    arrays = _vector_arrays(study)
    for where, data in (("node", grid.point_data), ("cell", grid.cell_data)):
        vectors: dict[str, dict[str, np.ndarray]] = {}
        for name in study.names(f"{where}_fields"):
            d = study.describe(name)
            values = study.get_field(name, rows=row)
            if d.get("vector") and d.get("axis") in AXES:
                vectors.setdefault(d["vector"], {})[d["axis"]] = values
            else:
                data[name] = values
        for vector, parts in vectors.items():
            # Two components are x and y, so any other pair needs its place among three.
            axes = AXES[:2] if set(parts) == set(AXES[:2]) else AXES
            zero = np.zeros_like(next(iter(parts.values())))
            data[arrays[where, vector]] = np.stack([parts.get(a, zero) for a in axes], axis=1)
        for name in study.names(f"{where}_labels"):
            values = study.get_mesh_label(name, row=row if study.type == "changing" else None)
            ghosts = name == GHOSTS or (where, name) == ("cell", f"{GHOSTS}_cell")
            if ghosts and not ((values < 0) | (values > 255)).any():
                name, values = GHOSTS, values.astype(np.uint8)
            data[name] = values
    return grid


def _pad3(points: np.ndarray) -> np.ndarray:
    out = np.zeros((points.shape[0], 3))
    out[:, :points.shape[1]] = points
    return out


# --- the two tables ---------------------------------------------------------------------


def read_parameters(path: str) -> tuple[pd.DataFrame, dict[str, str], dict[str, str], list[str]]:
    """The parameters CSV: its runs, each column's units and role, and the
    problems found (all of them, each naming its line and column)."""
    lines, problems = _table(path)
    if problems:
        return pd.DataFrame(), {}, {}, problems
    if len(lines) < 2 or lines[0][1][0] != "file" or lines[1][1][0].strip() != "units":
        return pd.DataFrame(), {}, {}, [f"{path}: line 1 starts with `file` and line 2 with "
                                        "`units`"]
    columns = lines[0][1]
    units = {c: v.strip() for c, v in zip(columns, lines[1][1])}
    first = 2
    roles: dict[str, str] = {}
    if len(lines) > 2 and lines[2][1][0].strip() == "role":
        roles = {c: v.strip() for c, v in zip(columns, lines[2][1]) if v.strip()}
        first = 3
    runs = pd.DataFrame([cells for _, cells in lines[first:]], columns=columns, dtype=object)
    runs.attrs["lines"] = [n for n, _ in lines[first:]]
    for c in columns:
        for n, v in zip(runs.attrs["lines"], runs[c]):
            if v.strip() == "":
                problems.append(f"{path}: line {n}, column {c}: blank")
    return runs, units, roles, problems


def _table(path: str) -> tuple[list[tuple[int, list[str]]], list[str]]:
    """A CSV's lines with their numbers, each as long as the first, whose names
    are stripped and stand once; and the problems that keep it from being read."""
    try:
        lines = [(n, cells) for n, cells in _csv_lines(path) if len(cells) > 1 or cells[0].strip()]
    except (csv.Error, UnicodeDecodeError) as e:
        return [], [f"{path}: not a readable CSV table in UTF-8 ({e})"]
    if not lines:
        return [], [f"{path}: is empty"]
    columns = [c.strip() for c in lines[0][1]]
    problems = [f"{path}: the column {c!r} is given twice" for c in _repeated(columns)]
    problems += [f"{path}: line {n} has {len(cells)} cells, and the header {len(columns)}"
                 for n, cells in lines[1:] if any(c.strip() for c in cells[len(columns):])]
    width = len(columns)
    return [(lines[0][0], columns)] + [(n, (cells + [""] * width)[:width]) for n, cells in lines[1:]], \
        problems


def read_fields(path: str) -> dict[str, str]:
    lines, problems = _table(path)
    if not problems and lines[0][1][:2] != ["name", "units"]:
        problems = [f"{path}: the header is `name,units`"]
    names = [cells[0].strip() for _, cells in lines[1:]]
    problems += [f"{path}: {name} is given twice" for name in _repeated(names)]
    if problems:
        raise Problems(problems)
    return {name: cells[1].strip() for name, (_, cells) in zip(names, lines[1:])}


def write_templates(folder: str, files: list[str], arrays: list[str],
                    parameters: str | None = None, fields: str | None = None) -> list[str]:
    """Writes the tables that do not exist, those beside the runs unless named."""
    written = []
    for path, rows in ((parameters or os.path.join(folder, "parameters.csv"),
                        [["file"], ["units"]] + [[f] for f in files]),
                       (fields or os.path.join(folder, "fields.csv"),
                        [["name", "units"], ["coordinates", ""]] + [[a, ""] for a in arrays])):
        if not os.path.exists(path):
            with open(path, "w", newline="", encoding="utf-8") as fh:
                csv.writer(fh, lineterminator=os.linesep).writerows(rows)
            written.append(path)
    return written


# --- import -------------------------------------------------------------------------------


def _in_folder(folder: str, parameters: str, files: list[str]) -> tuple[list[str], list[str]]:
    """The files a parameters CSV names, as paths from `folder`, and the
    problems. One beside the CSV but outside `folder` is another campaign's."""
    out, problems = [], []
    for f in files:
        here, beside = os.path.join(folder, f), os.path.join(os.path.dirname(parameters), f)
        inner = _below(folder, beside) if os.path.isfile(beside) else None
        if f.strip() and not os.path.exists(here) and inner is None:
            problems.append(f"{parameters}: {f} does not exist in {folder}")
        elif inner is not None and os.path.exists(here) and not os.path.samefile(here, beside):
            problems.append(f"{parameters}: {f} is both {here} and {beside}; name it by one path")
        elif inner is not None and not os.path.exists(here):
            f = inner
        out.append(f)
    return out, problems


def _below(folder: str, path: str) -> str | None:
    """`path` as a path from `folder`, or None outside it. The folders are
    compared, not their names, and a link in `folder` stays one."""
    path = os.path.abspath(path)
    parent = os.path.dirname(path)
    while not os.path.samefile(parent, folder):
        if parent == os.path.dirname(parent):
            return None
        parent = os.path.dirname(parent)
    return os.path.relpath(path, parent)


def _refusal(**declared: Any) -> gamut.GamutError | None:
    """The library's refusal of a declaration, tried in a file of its own,
    since `gamut.create` stops at the first."""
    with tempfile.TemporaryDirectory() as scratch:
        try:
            gamut.create(os.path.join(scratch, "trial.gamut"), writer="gamut-vtk", **declared) \
                ._abandon(remove=True)
        except gamut.GamutError as e:
            return e
    return None


def _illegal_names(arrays: dict[tuple[str, str], np.ndarray]) -> list[str]:
    """Every array whose name cannot be a name in the study."""
    out: dict[str, str] = {}
    for (_, name), v in sorted(arrays.items()):
        refused = _refusal(labels={name if v.ndim == 1 else f"{name}_x": "categorical"})
        if refused is not None:
            # A comma separates the names that --skip takes.
            out[name] = f"array {name}: {refused}; rename it in the VTK files" + \
                ("" if "," in name else ", or --skip it")
    return list(out.values())


def import_folder(folder: str, out: str, parameters: str | None = None,
                  fields: str | None = None, skip: tuple[str, ...] = (),
                  round_bits: int | None = None) -> dict[str, Any]:
    """Imports a folder of VTK runs; returns a report. Raises Problems
    with every problem found before anything is written. The parameters CSV
    names each file by its path from `folder` or, for one inside `folder`,
    from the CSV."""
    folder, out, parameters, fields = map(_home, (folder, out, parameters, fields))
    # Hidden files are not runs: macOS writes "._name.vtu" beside each file
    # on drives it cannot keep its metadata on.
    found = sorted(f for f in os.listdir(folder)
                   if f.lower().endswith(VTK_SUFFIXES) and not f.startswith("."))
    # A run in pieces is offered as the file that names them, never as its pieces.
    parallel = _parallel(folder, [])
    pieces = _pieces(folder, found, parallel)
    whole = {w for w, held in parallel.items() if w.lower().endswith(".pvtu") and held and held[0] not in found}
    found = sorted((set(found) - {f for held in pieces.values() for f in held}) | set(pieces) | whole)
    named = [f"{p}: does not exist" for p in (parameters, fields) if p and not os.path.exists(p)]
    if named:
        raise Problems(named)
    parameters = parameters or os.path.join(folder, "parameters.csv")
    fields = fields or os.path.join(folder, "fields.csv")
    if not os.path.exists(parameters) or not os.path.exists(fields):
        if not found:
            raise Problems([f"{folder}: no .vtu, .vtp, .vtk or .pvtu files"])
        unread = [_piece_problem(w, held, parameters) for w, held in pieces.items()
                  if not w.lower().endswith(PARALLEL_READ)]
        if unread:
            raise Problems(unread)
        first = _read(folder, found[0])
        data = {**first["point_data"], **first["cell_data"]}
        # Float arrays need units; integer arrays become mesh labels.
        arrays = sorted(k for k, v in data.items() if v.dtype.kind == "f" and k not in skip)
        written = write_templates(folder, found, arrays, parameters, fields)
        kept = {(where, k): v for where in ("node", "cell")
                for k, v in first["point_data" if where == "node" else "cell_data"].items() if k not in skip}
        return {"ok": False, "templates": written, "problems": _illegal_names(kept),
                "next": "fill in the units (and parameter values), then run import again"}

    runs, units, roles, problems = read_parameters(parameters)
    files = list(runs["file"]) if "file" in runs else []
    if problems and not files:
        raise Problems(problems)
    files, missed = _in_folder(folder, parameters, files)
    problems += missed
    problems += [_piece_problem(w, held, parameters)
                 for w, held in _pieces(folder, files, _parallel(folder, files)).items()]
    # A name given in other letters is a file's own where the disk ignores case.
    imported = {os.path.basename(f) for f in files}
    respelled = {f.casefold() for f in imported - set(found) if os.path.exists(os.path.join(folder, f))}
    left_out = [f for f in found if f not in imported and f.casefold() not in respelled]
    field_units = read_fields(fields)

    # Columns: parameters (numbers) and labels (text), unless a role says.
    param_cols, label_cols = {}, {}
    for c in runs.columns[1:] if len(runs.columns) else []:
        role = roles.get(c, "")
        given = runs[c][runs[c].str.strip() != ""]          # blanks are reported above
        missing = given.str.strip().str.lower().isin(["nan", "+nan", "-nan"])
        # pandas before 3 calls a number text that float64 cannot hold.
        text = pd.to_numeric(given, errors="coerce").isna() & ~given.str.strip().str.fullmatch(NUMBER)
        if missing.any() and (text == missing).all() and role not in LABEL_ROLES:
            # A result of a run that failed, most often: never a name.
            problems.append(f"{parameters}: line {runs.attrs['lines'][missing.idxmax()]}, column {c}: nan; "
                            "an input is never missing. A result per run, such as a coefficient, is not "
                            "imported: leave its column out")
            continue
        numeric = len(given) > 0 and not text.any()
        # The first cell that makes the column text, which may be a slip in a number.
        slip = "" if numeric or not len(given) else \
            f" (line {runs.attrs['lines'][text.idxmax()]} holds \"{given[text.idxmax()]}\")"
        if role in LABEL_ROLES or (not role and not numeric):
            if units.get(c):
                problems.append(f"{parameters}: column {c} is a label and takes no units" +
                                ("" if role else slip))
            label_cols[c] = role or "categorical"
        elif role in PARAMETER_ROLES or (not role and numeric):
            if not numeric:
                problems.append(f"{parameters}: column {c} has role {role} but holds text{slip}")
            for n, v in zip(runs.attrs["lines"], runs[c]) if numeric else ():
                try:
                    _float(v.strip() or "0")                     # a blank is reported above
                except ValueError as e:
                    problems.append(f"{parameters}: line {n}, column {c}: {e}")
            if not units.get(c):
                problems.append(f"{parameters}: column {c} needs units (`1` when dimensionless)")
            param_cols[c] = role or "design"
        else:
            problems.append(f"{parameters}: column {c}: role {role!r} is none of "
                            f"{sorted(PARAMETER_ROLES | LABEL_ROLES)}")
        refused = _refusal(labels={c: "categorical"})
        if refused is not None:
            problems.append(f"{parameters}: column {c}: {refused}")
    groups = [c for c, r in label_cols.items() if r == "group"]
    times = [c for c, r in param_cols.items() if r == "time"]
    if times and len(groups) > 1:
        problems.append(f"{parameters}: a time column needs exactly one group column (the run each step "
                        f"belongs to); found {', '.join(groups)}. Give the others the role categorical")
    elif times and not groups and pd.to_numeric(runs[times[0]], errors="coerce").dropna().duplicated().any():
        problems.append(f"{parameters}: the column {times[0]} gives one time twice, so its rows are steps of "
                        "several runs; add a column with the role group that names each step's run")
    if problems:
        raise Problems(problems)

    # First pass: the same arrays everywhere; one mesh or a mesh per run;
    # is the geometry fixed?
    silent = [c for c in param_cols if not roles.get(c)]
    notes: list[str] = [] if not silent else [
        f"{', '.join(silent)}: {parameters} gives no role, so it is design, for what is built. A line that starts with role, under the "
        "units, says condition for what is set for the run otherwise"]
    first = _read(folder, files[0], notes)
    types0, offsets0, conn0 = first["cells"]
    if (types0 == 42).any():
        problems.append(f"{files[0]}: polyhedra (VTK 42) are not in version 1; export "
                        "decomposed cells (foamToVTK -poly-decomp)")
    other = sorted(set(int(t) for t in np.unique(types0)) - SPEC_CELLS - {42})
    if other:
        problems.append(f"{files[0]}: VTK cell types {other} are not in version 1 (spec section "
                        "15); triangulate strips and split poly-lines first (PyVista "
                        "triangulate())")
    arrays = {("node", k): v for k, v in first["point_data"].items() if k not in skip}
    arrays.update({("cell", k): v for k, v in first["cell_data"].items() if k not in skip})
    labels_fixed = {key: True for key, v in arrays.items() if v.dtype.kind in "iu"}
    beyond: dict[tuple[str, str], str] = {}      # integer arrays past int32, and the first file with one

    hidden: list[str] = []                       # the files whose ghost marks say anything

    def note_beyond(run: dict, file: str) -> None:
        if GHOSTS not in skip and any(run[d][GHOSTS].any() for d in ("point_data", "cell_data") if GHOSTS in run[d]):
            hidden.append(file)
        for where in ("node", "cell"):
            for k, v in run["point_data" if where == "node" else "cell_data"].items():
                if v.dtype.kind in "iu" and v.size and (v.max() > 2**31 - 1 or v.min() < -2**31):
                    beyond.setdefault((where, k), file)
    note_beyond(first, files[0])

    def in_float64(run: dict, held: dict) -> set[Any]:
        return {key for key, v in held.items() if v.dtype == np.float64} | \
            ({"coordinates"} if run["points"].dtype == np.float64 else set())
    double = {files[0]: in_float64(first, arrays)}         # what each file holds in float64
    fixed_geometry = True
    one_mesh = True          # the same cells in every run; otherwise a mesh per run
    for f in files[1:]:
        try:
            run = _read(folder, f, notes)
        except Problems as e:
            problems += e.problems
            continue
        note_beyond(run, f)
        t, o, c = run["cells"]
        other = sorted(set(int(x) for x in np.unique(t)) - SPEC_CELLS)
        if other:
            problems.append(f"{f}: VTK cell types {other} are not in version 1")
        # Point clouds have no cells to tell them apart, only their size.
        if one_mesh and not (len(run["points"]) == len(first["points"]) and np.array_equal(t, types0)
                             and np.array_equal(o, offsets0) and np.array_equal(c, conn0)):
            one_mesh = False
        if one_mesh and not np.array_equal(run["points"], first["points"]):
            fixed_geometry = False
        here = {("node", k): v for k, v in run["point_data"].items() if k not in skip}
        here.update({("cell", k): v for k, v in run["cell_data"].items() if k not in skip})
        if set(here) != set(arrays):
            problems.append(f"{f}: its arrays {sorted(k for _, k in here)} differ from "
                            f"{files[0]}'s {sorted(k for _, k in arrays)}")
            continue
        double[f] = in_float64(run, here)
        for key, v in here.items():
            if v.shape[1:] != arrays[key].shape[1:] or v.dtype.kind != arrays[key].dtype.kind:
                problems.append(f"{f}: array {key[1]} has other components or another type")
            elif one_mesh and v.shape != arrays[key].shape:
                problems.append(f"{f}: array {key[1]} has another length")
            elif key in labels_fixed and not (v.shape == arrays[key].shape
                                              and np.array_equal(v, arrays[key])):
                labels_fixed[key] = False
    if not one_mesh:
        # Each run keeps its own mesh, and its integer arrays as its own mesh
        # labels; nothing claims node k of one run is node k of another.
        fixed_geometry = False
        labels_fixed = {key: True for key in labels_fixed}
    # The first run decides what each result is stored in, and float32 cannot hold a later float64.
    needed = set().union(*double.values()) - ({"coordinates"} if fixed_geometry else set())
    widest = next((f for f, held in double.items() if needed <= held), None)
    for key in sorted(needed - double[files[0]], key=str):
        what, held0 = ("coordinates are", first["points"]) if key == "coordinates" else \
            (f"{key[0]} array {key[1]} is", arrays[key])
        problems.append(f"{next(f for f, held in double.items() if key in held)}: its {what} float64, and "
                        f"{held0.dtype} in {files[0]}, the first run, which decides what is stored; " +
                        (f"name {widest} first in {parameters}, and every run is stored as float64" if widest
                         else "write the files again in one precision"))
    problems += _illegal_names(arrays)
    # Declarations from the first run's arrays.
    field_decl: dict[str, dict] = {}
    mesh_labels: dict[str, dict] = {}
    label_source: dict[str, tuple[str, str]] = {}
    split: dict[tuple[str, str], list[str]] = {}
    origin: dict[str, str] = {}          # stored name -> the VTK array it comes from

    def claim(stored: str, where: str, name: str) -> None:
        # Names are unique in a file: two arrays giving one name is refused.
        what = f"the {where} array {name}"
        if stored in origin:
            problems.append(f"{what} and {origin[stored]} both give the name {stored}; rename "
                            "one, or --skip it")
        origin[stored] = what
    for vtk_type, word in ((11, "voxels stored as hexahedra"), (8, "pixels stored as "
                                                                   "quadrilaterals")):
        if vtk_type in first["converted"]:
            notes.append(word)
    if hidden:
        notes.append(f"{hidden[0]}: {GHOSTS} marks cells or points as hidden or as copies of another piece's; "
                     f"they are imported as all others are, and the mesh label {GHOSTS} keeps the marks")
    for (where, name), v in sorted(arrays.items()):
        # A cell array named like a point array (foamToVTK writes both) is
        # kept as <name>_cell.
        stored = name
        if where == "cell" and ("node", name) in arrays:
            stored = f"{name}_cell"
            notes.append(f"the cell array {name} is stored as {stored} beside the point array "
                         f"{name}")
        if v.dtype.kind in "iu":
            if v.ndim != 1:
                problems.append(f"array {name}: {v.shape[1]} integers per {where}, and a mesh label "
                                "is one (spec section 4.3); give them as floats, or --skip it")
                continue
            if not labels_fixed[(where, name)]:
                problems.append(f"array {name}: integers that change between runs; give them as "
                                "floats, or --skip it")
            claim(stored, where, name)
            mesh_labels[stored] = {"at": where}
            label_source[stored] = (where, name)
            if (where, name) in beyond:
                problems.append(f"array {name}: holds an integer outside -2147483648 to 2147483647 "
                                f"({beyond[(where, name)]}), which no mesh label's code can be; --skip it")
            continue
        if v.dtype.kind != "f":
            problems.append(f"array {name}: {v.dtype} arrays are not imported; --skip it")
            continue
        u = field_units.get(name, "")
        if not u:
            problems.append(f"array {name}: no units in {fields} (`1` when dimensionless), or "
                            "--skip it")
            continue
        components = 1 if v.ndim == 1 else v.shape[1]
        spec: dict[str, Any] = {"units": u, "at": where}
        if round_bits is not None:
            spec["round_bits"] = round_bits
        if components == 1:
            claim(stored, where, name)
            field_decl[stored] = spec
            split[(where, name)] = [stored]
        elif components in (2, 3):
            parts = [f"{stored}_{a}" for a in AXES[:components]]
            for part, axis in zip(parts, AXES):
                claim(part, where, name)
                field_decl[part] = dict(spec, vector=stored, axis=axis)
            split[(where, name)] = parts
        else:
            parts = [f"{stored}_{i}" for i in range(components)]
            for part in parts:
                claim(part, where, name)
                field_decl[part] = dict(spec)
            split[(where, name)] = parts
            notes.append(f"array {name}: {components} components, stored as {', '.join(parts)} "
                         "(tensors are not declared in version 1)")
    taken = set(param_cols) | set(label_cols) | {"file"} | set(mesh_labels)
    for name in field_decl:
        if name in taken:
            problems.append(f"the name {name} is used twice (a column and an array)")
    coordinate_units = field_units.get("coordinates", "")
    if not coordinate_units:
        problems.append(f"{fields}: give the units of the coordinates (a `coordinates` line)")
    trials = [(parameters, _refusal(parameters={c: units[c]})) for c in param_cols]
    trials += [(fields, _refusal(mesh="shared", per="fixed", coordinates={"units": coordinate_units or "1"}))]
    trials += [(fields, _refusal(scalars={parts[0]: field_decl[parts[0]]["units"]})) for parts in split.values()]
    refused_units = [f"{table}: {e}" for table, e in trials if e is not None and e.rule == "E7"]
    # One alone is left to `create` below, whose error carries its rule and name.
    if problems or len(refused_units) > 1:
        raise Problems(problems + refused_units)

    # Second pass: write, one run at a time.
    label_spec = {c: {"role": r} for c, r in label_cols.items()}
    label_spec["file"] = {"role": "categorical"}
    param_spec = {c: {"units": units[c], "role": r} for c, r in param_cols.items()}
    if times and groups:                         # the steps of one run need no group
        for t in times:
            param_spec[t]["run_group"] = groups[0]
    # Outside the try: a refused create (an existing output) must not remove that file.
    study = gamut.create(out, writer="gamut-vtk", parameters=param_spec, labels=label_spec,
                         fields=field_decl, mesh_labels=mesh_labels,
                         mesh="shared" if one_mesh else "changing",
                         per="fixed" if fixed_geometry else "run",
                         coordinates={"units": coordinate_units, "axes": 3})
    try:
        if one_mesh:
            study.set_mesh(first["points"] if fixed_geometry else None, first["cells"],
                           labels={k: arrays[label_source[k]] for k in mesh_labels},
                           n_nodes=None if fixed_geometry else len(first["points"]))
        for i, f in enumerate(files):
            run = first if i == 0 else _read(folder, f)
            values: dict[str, Any] = {"file": f}
            for c in param_cols:
                values[c] = _float(runs[c][i])
            for c in label_cols:
                values[c] = runs[c][i]
            data: dict[str, np.ndarray] = {}
            for (where, name), parts in split.items():
                v = run["point_data" if where == "node" else "cell_data"][name]
                if len(parts) == 1:
                    data[parts[0]] = v
                else:
                    for k, part in enumerate(parts):
                        data[part] = np.ascontiguousarray(v[:, k])
            if one_mesh:
                study.add_run(values, fields=data,
                              points=None if fixed_geometry else run["points"])
            else:
                own = {k: run["point_data" if label_source[k][0] == "node" else "cell_data"]
                       [label_source[k][1]] for k in mesh_labels}
                study.add_run(values, fields=data, points=run["points"], cells=run["cells"],
                              mesh_labels=own)
        study.close()
    except BaseException:
        study._abandon(remove=True)   # a failed import leaves no partial file behind
        raise
    report = gamut.validate(out)
    return {"ok": not report.errors, "file": out, "rows": len(files),
            "geometry": "fixed" if fixed_geometry else "per run" if one_mesh else "a mesh per run",
            "fields": sorted(field_decl), "mesh_labels": sorted(mesh_labels),
            "left_out": left_out, "notes": notes,
            "findings": [f"{x.rule} {x.path}: {x.message}" for x in report.findings]}


# --- export -------------------------------------------------------------------------------


def export_study(path: str, folder: str) -> dict[str, Any]:
    """From gamut/1, one .vtu per row with parameters.csv and fields.csv, so `import`
    reads the folder back. The report's notes say what changed or was left out."""
    path, folder = _home(path), _home(folder)
    with gamut.open(path) as study:
        if not isinstance(study, gamut.Study):
            if not study.names("meshes"):
                raise Problems([f"{path} is a gamut/2 study with no mesh. Use gamut get to export values."])
            if not study.n_rows:
                raise Problems([f"{path} has no runs to export."])
            raise Problems([f"{path} is gamut/2. gamut-vtk export takes a gamut/1 study. "
                            "To save one mesh in Python, choose a row with geometry and use "
                            "study.mesh(row=...).to_pyvista().save(...). "
                            "If a run has several meshes, give the mesh name too."])
        if study.type == "table":
            raise Problems([f"{path} has no mesh; there is nothing to write as VTK"])
        os.makedirs(folder, exist_ok=True)
        params = study.names("parameters")
        labels = [n for n in study.names("labels") if n != "file"]
        has_file = "file" in study.names("labels")
        table = study.table(params + labels + (["file"] if has_file else []))
        ids = study.get_row_ids()
        stems = [os.path.splitext(os.path.basename(str(table["file"][row])))[0]
                 if has_file and str(table["file"][row]) else f"run_{ids[row]:06d}"
                 for row in range(study.row_count)]
        if os.name == "nt":                       # which refuses these, or keeps "a:b" out of sight in "a"
            stems = [re.sub(r'[<>:"/\\|?*\x00-\x1f]', "_", stem) for stem in stems]
        names = _file_names(stems, ids)
        for row, name in enumerate(names):
            _written(os.path.join(folder, name), _vtu(to_pyvista(study, row), name))
        cols = params + labels
        _written(os.path.join(folder, "parameters.csv"), _table_text([
            ["file"] + cols,
            ["units"] + [study.describe(c).get("units", "") if c in params else "" for c in cols],
            ["role"] + [study.describe(c).get("role", "") for c in cols],
            *([names[row]] + [_cell(table[c][row]) for c in cols] for row in range(study.row_count))]))
        units = {"coordinates": study.describe("coordinates").get("units", "")}
        vectors = _vector_arrays(study)
        for where in ("node", "cell"):
            for name in study.names(f"{where}_fields"):
                d = study.describe(name)
                array = vectors.get((where, d.get("vector", "")), name) \
                    if d.get("axis") in AXES else name
                units[array] = d.get("units", "")
        _written(os.path.join(folder, "fields.csv"), _table_text([["name", "units"], *units.items()]))
        notes = _export_notes(study, vectors)
    return {"ok": True, "folder": folder, "files": names, "notes": notes}


def _file_names(stems: list[str], ids: np.ndarray) -> list[str]:
    """A file name per row, no two alike even where case does not count: the
    stem, or with the row id when other rows (files appended from several
    folders) have it too."""
    folded = [stem.casefold() for stem in stems]
    shared = set(_repeated(folded))
    alone = [stem not in shared for stem in folded]
    used = {stem for stem, one in zip(folded, alone) if one}
    names = []
    for stem, one, row_id in zip(stems, alone, ids):
        if not one:
            stem = f"{stem}_{row_id}"
            while stem.casefold() in used:
                stem += "_"
            used.add(stem.casefold())
        names.append(f"{stem}.vtu")
    return names


def _export_notes(study: gamut.Study, vectors: dict[tuple[str, str], str]) -> list[str]:
    """What the VTK files hold otherwise than the study, or not at all."""
    def few(names: list[str]) -> str:
        return ", ".join(names[:8]) + (f" and {len(names) - 8} more" if len(names) > 8 else "")

    notes = []
    for (where, vector), array in vectors.items():
        if array != vector:
            notes.append(f"the vector {vector} is written as {array}, since another array is called "
                         f"{vector}")
        have = {study.describe(n).get("axis") for n in study.names(f"{where}_fields")
                if study.describe(n).get("vector") == vector}
        if have < set(AXES) and have != set(AXES[:2]):
            absent = [a for a in AXES if a not in have]
            notes.append(f"the vector {vector} has no component along {' or '.join(absent)}: zeros "
                         "are written there, and an import reads them as a component")
    for where in ("node", "cell"):
        for name in study.names(f"{where}_labels"):
            if study.describe(name).get("category"):
                table = [f"{code} {entry}" for code, entry in enumerate(study.categories(name))]
                notes.append(f"the mesh label {name} is written as its codes, without their names: "
                             f"{few(table)}")
    left = [f"the {group} {few(study.names(group))}" for group in ("scalars", "arrays", "constants")
            if study.names(group)]
    if study.describe().get("portion_marking"):
        left.append("the portion marking")
    if left:
        notes.append(f"not in the VTK files: {'; '.join(left)}")
    return notes


def _cell(v: Any) -> str:
    if isinstance(v, (float, np.floating)):
        return repr(float(v))
    return str(v)


# --- command line -------------------------------------------------------------------------


def _counted(n: int, noun: str) -> str:
    """"1 run", "3 runs": a count with its noun agreeing."""
    return f"{n} {noun if n == 1 else noun + 's'}"


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(prog="gamut-vtk", description=__doc__.split("\n\n")[0])
    ap.add_argument("--no-marking-notice", action="store_true",
                    help="do not print a marked file's portion marking on stderr when it opens")
    sub = ap.add_subparsers(dest="command", required=True)
    imp = sub.add_parser("import", help="a folder of VTK runs to one gamut/1 study")
    imp.add_argument("folder", help="the folder of runs, a .vtu, .vtp, .vtk or .pvtu file per run")
    imp.add_argument("-o", "--output", default=None,
                     help="the study file to write (default: the folder's name with .gamut)")
    imp.add_argument("--parameters", help="the runs' table (default: parameters.csv in the folder)")
    imp.add_argument("--fields", help="the units of the arrays and coordinates (default: "
                                      "fields.csv in the folder)")
    imp.add_argument("--skip", default="", help="arrays to leave out, comma separated")
    imp.add_argument("--round-bits", type=int,
                     help="the mantissa bits each field keeps (default: every bit)")
    imp.add_argument("--json", action="store_true", help="print the report as one JSON document")
    exp = sub.add_parser("export", help="a gamut/1 study to one .vtu per run",
                         description="For gamut/2, save one mesh at a time in Python with "
                                     "study.mesh(row=...).to_pyvista().save(...).")
    exp.add_argument("study", help="the gamut/1 study to write out")
    exp.add_argument("folder", help="where the .vtu files, parameters.csv and fields.csv go")
    exp.add_argument("--json", action="store_true", help="print the report as one JSON document")
    a = ap.parse_args(argv)
    shown = gamut._notice._show
    if a.no_marking_notice:
        gamut.set_marking_notice(False)
    try:
        if a.command == "import":
            name = a.folder.rstrip("/" + os.sep)
            if os.path.basename(name) in ("", ".", ".."):     # named for the folder it stands for
                name = os.path.abspath(a.folder)
            out = a.output or name + ".gamut"
            report = import_folder(a.folder, out, a.parameters, a.fields,
                                   tuple(s for s in a.skip.split(",") if s), a.round_bits)
        else:
            report = export_study(a.study, a.folder)
    except (Problems, gamut.GamutError, OSError) as exc:
        problems = exc.problems if isinstance(exc, Problems) else \
            [f"{exc.filename}: {exc.strerror}"] if isinstance(exc, OSError) and exc.filename else \
            [str(exc)]
        if a.json:
            print(json.dumps({"ok": False, "problems": problems}, indent=1))
        else:
            print(f"{_counted(len(problems), 'problem')}:", file=sys.stderr)
            for p in problems:
                print(_text(f"  {p}"), file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        print("interrupted", file=sys.stderr)
        return 130
    finally:
        if gamut._notice._show is not shown:
            gamut.set_marking_notice(shown)
    if a.json:
        _say(json.dumps(report, indent=1), raw=True)
    elif "templates" in report:
        _say("wrote " + " and ".join(report["templates"]) + "; " + report["next"])
        for line in report["problems"]:
            _say(f"  {line}")
    elif a.command == "import":
        geometry = {"fixed": "one fixed geometry", "per run": "a geometry per run"}.get(
            report["geometry"], report["geometry"])
        _say(f"{report['file']}: {_counted(report['rows'], 'run')}, {geometry}, "
             f"{_counted(len(report['fields']), 'field')}, "
             f"{_counted(len(report['mesh_labels']), 'mesh label')}")
        for line in report["notes"] + [f"left out (not in the CSV): {f}" for f in report["left_out"]]:
            _say(f"  {line}")
        for line in report["findings"]:
            _say(f"  {line}")
    else:
        _say(f"{report['folder']}: {_counted(len(report['files']), 'file')}, parameters.csv, fields.csv")
        for line in report["notes"]:
            _say(f"  {line}")
    if "templates" in report:
        return 2
    return 0 if report.get("ok") else 1


if __name__ == "__main__":
    sys.exit(main())
