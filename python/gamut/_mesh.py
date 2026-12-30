"""A mesh in Python: its points, its cells and the values on them, under the
names PyVista uses, and the way to a PyVista mesh and back."""

from __future__ import annotations

import copy
import warnings
from collections.abc import Iterator, Mapping, MutableMapping
from typing import Any, Callable

import numpy as np

from . import _lib
from ._lib import GamutError

# VTK's axis-aligned cells, from image data and rectilinear grids, are a
# hexahedron and a quadrilateral with their points in another order.
REORDER = {11: (12, (0, 1, 3, 2, 4, 5, 7, 6)),   # voxel -> hexahedron
           8: (9, (0, 1, 3, 2))}                  # pixel -> quadrilateral


def _unmasked(what: str, value: Any, format: str = "") -> None:
    if isinstance(value, np.ma.MaskedArray) and np.ma.count_masked(value):
        if format == "gamut/1":
            raise GamutError("", f"{what} holds masked values. gamut/1 has a missing value as NaN; give "
                                 "values.filled(np.nan)", what)
        raise GamutError("", f"{what} holds masked values. A missing value is NaN: give values.filled(np.nan), and why "
                             "they are missing in reasons", what)


def _numbers(what: str, value: Any, format: str = "") -> np.ndarray:
    """`value` as float64, float32 or int64, exactly as given. Anything but real
    numbers is refused."""
    if isinstance(value, (list, tuple)):
        # Each on its own: in one array a boolean or a large whole number beside a
        # fraction would become another number before it could be seen.
        whole = [a for a in (_numbers(what, part) for part in value if not isinstance(part, float)) if a.dtype == np.int64]
        try:
            kind = np.asarray(value).dtype.kind
        except ValueError:
            raise GamutError("", f"{what}: its lists differ in length, so they are no array", what) from None
        if kind == "f" and \
                any(np.any(a.astype(np.float64).astype(object) != a.astype(object)) for a in whole):
            raise GamutError("", f"{what}: a whole number too large for float64 stands beside a fraction", what)
    elif not isinstance(value, (int, float)) and not (hasattr(value, "dtype") and hasattr(value, "__array__")):
        raise TypeError(f"{what}: numbers are needed, as a number, a list or a NumPy array, not "
                        f"{type(value).__name__}")
    _unmasked(what, value, format)
    a = np.asarray(value)
    if a.dtype.kind not in "fiu":
        raise TypeError(f"{what}: numbers are needed, not {a.dtype}")
    if a.dtype.kind == "f":
        if a.dtype.itemsize > 8:
            raise TypeError(f"{what}: {a.dtype} does not fit float64; convert it first")
        a = a.astype(np.float32 if a.dtype.itemsize <= 4 else np.float64)
    else:
        a = _lib.int64_exactly(a, what)
    return np.array(a, order="C", ndmin=0)


class _Data(MutableMapping):
    """The arrays on the points or the cells of a mesh, by name, as a
    dictionary. Those of a study are read when they are first asked for, and an array
    put here changes this mesh alone."""

    def __init__(self, given: Mapping[str, Any] | None = None, *, mesh: Mesh, what: str, names: list[str] = [],
                 read: Callable[[str], np.ndarray] | None = None) -> None:
        self._held: dict[str, Any] = {name: None for name in names}
        self._read, self._mesh, self._what = read, mesh, what
        self.update(given or {})

    def __setitem__(self, name: str, values: Any) -> None:
        if not isinstance(name, str):
            raise TypeError(f"the name of an array is text, not {name!r}")
        _unmasked(name, values)
        a = np.asarray(values)
        if isinstance(values, (list, tuple)) and a.dtype.kind in "fiu":
            a = _numbers(name, values)            # no whole number was rounded, no boolean made one
        n = self._mesh.n_points if self._what == "point" else self._mesh.n_cells
        if a.ndim == 0 or len(a) != n:
            raise GamutError("", f"{name} needs one value per {self._what}, {n}, not an array of shape {a.shape}")
        self._held[name] = a
        self._mesh._units.pop(name, None)         # those that it had in the study it came from
        self._mesh._along.pop(name, None)
        self._mesh._from.pop(name, None)

    def __getstate__(self) -> dict[str, Any]:     # a copy, or a pickle, has the arrays and no study
        return {**self.__dict__, "_held": dict(self), "_read": None}

    def __delitem__(self, name: str) -> None:
        del self._held[name]

    def __getitem__(self, name: str) -> np.ndarray:
        if name not in self._held:
            other = self._mesh._cell_data if self._what == "point" else self._mesh._point_data
            raise KeyError(f"no {name!r} on the {self._what}s of the mesh; " +
                           (f"it is in {'cell' if self._what == 'point' else 'point'}_data" if name in other._held else
                            f"there are {', '.join(self._held)}" if self._held else "there is no array on them"))
        if self._held[name] is None and self._read is not None:
            self._held[name] = self._read(name)
        return self._held[name]

    def __iter__(self) -> Iterator[str]:
        return iter(self._held)

    def __len__(self) -> int:
        return len(self._held)

    def __repr__(self) -> str:
        return f"{{{', '.join(self._held)}}}"


def _whole(what: str) -> property:
    """An array of a mesh that is one list of whole numbers, checked when it is set."""
    held = "_" + what

    def get(mesh: Mesh) -> np.ndarray:
        return getattr(mesh, held)

    def put(mesh: Mesh, given: Any) -> None:
        a = np.array(_lib.int64_exactly(given, what))
        if a.ndim != 1:
            raise GamutError("", f"{what} are one list of whole numbers, not an array of shape {a.shape}")
        if what == "celltypes":
            if a.size and not 0 <= a.min() <= a.max() <= 255:
                raise GamutError("", "a cell type is a VTK type from 0 to 255")
            a = a.astype(np.uint8)
        setattr(mesh, held, a)
    return property(get, put)


def _own_ids(what: str, count: str) -> property:
    """The numbers of the points or cells: counted unless they are given."""
    held = "_" + what

    def get(mesh: Mesh) -> np.ndarray:
        own = getattr(mesh, held)
        return np.arange(getattr(mesh, count), dtype=np.int64) if own is None else own

    def put(mesh: Mesh, given: Any) -> None:
        if given is not None:
            given = np.array(_lib.int64_exactly(given, what))
            if given.shape != (getattr(mesh, count),):
                raise GamutError("", f"{what}: {given.size} given for {getattr(mesh, count)}")
        setattr(mesh, held, given)
    return property(get, put)


class Mesh:
    """Points, the cells that join them, and values on either.

        mesh = gamut.Mesh(points, (celltypes, cell_offsets, cell_connectivity))
        mesh = gamut.Mesh(pyvista_mesh)

    `cells` is left out for points alone. `celltypes` holds a VTK type per
    cell, `cell_offsets` where each cell starts in `cell_connectivity` and last
    its length, and `cell_connectivity` the points of the cells one after the
    other, as positions from 0. For two triangles that is
    `([5, 5], [0, 3, 6], [0, 1, 2, 1, 3, 2])`.

    `point_data` and `cell_data` hold arrays by name, a value per point or
    cell first. `point_ids` and `cell_ids` are your own numbers for them, and
    count them unless given. A mesh from a study also has the `units` of its
    points, its `name` there, and the `shape_id` of the stored shape it is, where
    the study gives one; and the `frame` that its points are in, with `coordinates`, the names of
    theirs in that frame, where the study says so."""

    def __init__(self, points: Any, cells: Any = None, *, point_data: Mapping[str, Any] | None = None,
                 cell_data: Mapping[str, Any] | None = None, point_ids: Any = None, cell_ids: Any = None) -> None:
        if hasattr(points, "cast_to_unstructured_grid"):
            if cells is not None:
                raise GamutError("", "a PyVista mesh brings its own cells; leave cells out")
            points, cells, points_in, cells_in = _from_pyvista(points)
            point_ids = _taken("point_ids", points_in) if point_ids is None else point_ids
            cell_ids = _taken("cell_ids", cells_in) if cell_ids is None else cell_ids
            point_data, cell_data = {**points_in, **(point_data or {})}, {**cells_in, **(cell_data or {})}
        self.points = points
        if cells is None:
            cells = ([], [0], [])
        if not isinstance(cells, (tuple, list)) or len(cells) != 3:
            raise GamutError("", "cells are three arrays, (celltypes, cell_offsets, cell_connectivity): a VTK type per "
                                 "cell; where each cell starts, with the total last; and the points of the cells")
        self.celltypes, self.cell_offsets, self.cell_connectivity = cells
        self._units: dict[str, str] = {}          # of its values, where they came from a study
        # For each framed vector: frame, directions, component names and whether it describes another quantity.
        self._along: dict[str, tuple[str, list[str], list[str], bool]] = {}
        self._from: dict[str, tuple[str | None, list[str]]] = {}     # the frame and directions of any of its values
        self._point_data = _Data(point_data, mesh=self, what="point")
        self._cell_data = _Data(cell_data, mesh=self, what="cell")
        self.point_ids, self.cell_ids = point_ids, cell_ids
        self.units: str | None = None
        self.name: str | None = None
        self.shape_id: int | None = None
        self.frame: str | None = None
        self.coordinates: list[str] | None = None
        self.cylindrical_axis: str | None = None

    celltypes = _whole("celltypes")
    cell_offsets = _whole("cell_offsets")
    cell_connectivity = _whole("cell_connectivity")
    point_ids = _own_ids("point_ids", "n_points")
    cell_ids = _own_ids("cell_ids", "n_cells")

    @property
    def points(self) -> np.ndarray:
        """One row of 1 to 3 coordinates per point."""
        return self._points

    @points.setter
    def points(self, given: Any) -> None:
        a = _numbers("points", given)
        if a.ndim != 2 or not 1 <= a.shape[1] <= 3:
            raise GamutError("", f"points are one row of 1 to 3 coordinates per point, not an array of shape {a.shape}")
        if a.dtype == np.int64:
            if np.any(a.astype(np.float64).astype(object) != a.astype(object)):
                raise GamutError("", "points: a whole number is too large for float64")
            a = a.astype(np.float64)
        self._points = a

    @property
    def point_data(self) -> MutableMapping[str, np.ndarray]:
        """The arrays on the points, by name: `mesh.point_data["p"] = values`."""
        return self._point_data

    @point_data.setter
    def point_data(self, given: Mapping[str, Any]) -> None:
        self._point_data = given if isinstance(given, _Data) else _Data(given, mesh=self, what="point")

    @property
    def cell_data(self) -> MutableMapping[str, np.ndarray]:
        """The arrays on the cells, by name."""
        return self._cell_data

    @cell_data.setter
    def cell_data(self, given: Mapping[str, Any]) -> None:
        self._cell_data = given if isinstance(given, _Data) else _Data(given, mesh=self, what="cell")

    def outline(self) -> Mesh:
        """Its points and cells as they are now, without the values on them."""
        out = Mesh(self.points.copy(), [a.copy() for a in (self.celltypes, self.cell_offsets, self.cell_connectivity)],
                   point_ids=None if self._point_ids is None else self._point_ids.copy(),
                   cell_ids=None if self._cell_ids is None else self._cell_ids.copy())
        out.units, out.frame, out.coordinates = self.units, self.frame, self.coordinates
        out.cylindrical_axis = self.cylindrical_axis
        return out

    def copy(self) -> Mesh:
        """A mesh of its own with the same points, cells and values."""
        return copy.deepcopy(self)

    @property
    def n_points(self) -> int:
        return len(self.points)

    @property
    def n_cells(self) -> int:
        return len(self.celltypes)

    def __repr__(self) -> str:
        name = f" {self.name!r}" if self.name else ""
        units = f" in {self.units}" if self.units else ""
        if self.frame:
            units += f", {', '.join(self.coordinates or [])} of {self.frame}"
        return "\n".join([f"Mesh{name}", f"  points      {self.n_points}, {self.points.shape[1]} coordinates each{units}",
                          f"  cells       {self.n_cells}",
                          f"  point data  {', '.join(self.point_data) or 'none'}",
                          f"  cell data   {', '.join(self.cell_data) or 'none'}"])

    def to_pyvista(self) -> Any:
        """This mesh as a PyVista one: an UnstructuredGrid, or a PolyData where
        there are no cells. It needs PyVista, which `pip install
        "bijective-gamut[vtk]"` brings.

        The arrays of `point_data` and `cell_data` come with it. `point_ids` and `cell_ids` are arrays too,
        and `gamut.Mesh` takes them back as the IDs. A filter that makes new points, such as a slice, gives them IDs that
        mean nothing. The units are
        text in `field_data["units"]`. A missing value is NaN there, and `study.reasons` says why. A field with two or more axes of its own is
        left out with a warning, since VTK has no place for it.

        A mesh in a frame has each of its coordinates x, y and z in that column, so an outline in x and z stands
        upright. Where r is one, the points lie in the half-plane where theta is 0: about x, r is y. A
        vector in that frame becomes an arrow if its directions follow the mesh coordinates or their opposites.
        Framed statistics and derivatives stay in separate arrays, one per component, as do vectors in other
        frames or with other directions. A vector without a frame keeps its original columns."""
        try:
            import pyvista as pv
        except ImportError:
            raise ImportError("to_pyvista needs PyVista: pip install \"bijective-gamut[vtk]\"") from None
        at = _columns(self.coordinates, self.points.shape[1], self.cylindrical_axis)
        points = np.zeros((self.n_points, 3))
        points[:, at] = self.points
        if self.n_cells:
            legacy = np.insert(self.cell_connectivity, self.cell_offsets[:-1], np.diff(self.cell_offsets))
            out = pv.UnstructuredGrid(legacy, self.celltypes, points)
        else:
            out = pv.PolyData(points)
        left = []
        for ours, theirs in ((self.point_data, out.point_data), (self.cell_data, out.cell_data)):
            for name, values in self._arrows(ours, at, left):
                try:
                    theirs[name] = values
                except ValueError as e:           # VTK has ASCII text alone
                    text = np.asarray(values).dtype.kind in "UO"
                    warnings.warn(f"{name} is left out of the PyVista mesh, " +
                                  ("which holds no text beyond ASCII" if text else f"which does not take it: {e}"), stacklevel=2)
        if left:
            warnings.warn(f"left out of the PyVista mesh, which holds at most one axis beside the points or cells: "
                          f"{', '.join(left)}", stacklevel=2)
        for name, ids, data in (("point_ids", self.point_ids, out.point_data), ("cell_ids", self.cell_ids, out.cell_data)):
            if name in data:                      # a field of that name is what the study holds
                warnings.warn(f"the mesh has a field called {name}, so the IDs themselves are left out of the PyVista "
                              "mesh", stacklevel=2)
            elif len(ids) == len(self.point_ids if name == "point_ids" else self.celltypes) and len(ids):
                data[name] = ids
        units = {"points": self.units} if self.units else {}
        for name, u in self._units.items():
            whole = name not in self._along or self._is_arrow(name)
            units.update(dict.fromkeys([name] if whole else self._along[name][2], u))
        if units:
            out.field_data["units"] = [f"{name} {u}" for name, u in units.items()]
        out.set_active_scalars(None)
        return out

    def _is_arrow(self, name: str) -> bool:
        """A component statistic such as a standard deviation has no arrow to reverse."""
        frame, directions, _, related = self._along[name]
        return not related and frame == self.frame and {d.lstrip("-") for d in directions} <= set(self.coordinates or ())

    def _arrows(self, data: MutableMapping[str, np.ndarray], at: list[int], left: list[str]) -> Iterator[tuple[str, np.ndarray]]:
        """The arrays that VTK has a place for, a vector in a frame along the columns `at` of the points or as its
        components; the names of the others go to `left`."""
        for name in data:
            values = data[name]
            if np.ndim(values) > 2:
                left.append(name)
            elif name not in self._along:
                yield name, values
            elif self._is_arrow(name):
                arrow, directions = np.zeros((len(values), 3), values.dtype), self._along[name][1]
                for direction, column in zip(directions, values.T, strict=True):
                    if direction.startswith("-"):
                        if column.dtype == np.int64 and np.any(column == np.iinfo(np.int64).min):
                            raise GamutError("", f"{name}: reversing {direction} for PyVista would exceed int64. "
                                                 "Read the components directly from point_data or cell_data.")
                        column = -column
                    arrow[:, at[self.coordinates.index(direction.lstrip("-"))]] = column
                yield name, arrow
            else:
                yield from zip(self._along[name][2], np.moveaxis(values, -1, 0))


def _columns(coordinates: list[str] | None, n: int, cylindrical_axis: str | None) -> list[int]:
    """The column of x, y and z that each coordinate of a point has: its own, and for r that of the axis on which
    theta is 0, the next one after the cylindrical axis."""
    if not coordinates:
        return list(range(n))
    if "r" not in coordinates:
        return ["xyz".index(c) for c in coordinates]
    axis = coordinates[1] if len(coordinates) > 1 else cylindrical_axis
    if axis not in ("x", "y", "z"):
        raise GamutError("", "to_pyvista needs the cylindrical_axis (x, y or z) to place a radius")
    return [("xyz".index(axis) + 1) % 3 if c == "r" else "xyz".index(c) for c in coordinates]


def _taken(what: str, data: dict[str, Any]) -> Any:
    """The IDs that to_pyvista put among the arrays, unless a filter has made something
    else of them."""
    ids = data.get(what)
    if ids is None or ids.ndim != 1 or ids.dtype.kind not in "iu" or ids.size == 0:
        return None
    if ids.min() < 0 or np.unique(ids).size != ids.size:
        return None
    del data[what]
    return None if np.array_equal(ids, np.arange(ids.size)) else ids


def _from_pyvista(mesh: Any) -> tuple[np.ndarray, tuple[np.ndarray, ...], dict[str, Any], dict[str, Any]]:
    """The points, cells and data of a PyVista mesh, its voxels and pixels as
    hexahedra and quadrilaterals."""
    import pyvista as pv
    grid = mesh if isinstance(mesh, pv.UnstructuredGrid) else mesh.cast_to_unstructured_grid()
    types = np.array(grid.celltypes, dtype=np.uint8)
    offsets = np.array(grid.cell_offsets if hasattr(grid, "cell_offsets") else grid.offset, dtype=np.int64)
    connectivity = np.array(grid.cell_connectivity, dtype=np.int64)
    for vtk_type, (ours, order) in REORDER.items():
        found = np.flatnonzero(types == vtk_type)
        if found.size:
            at = offsets[found][:, None] + np.arange(len(order))
            connectivity[at] = connectivity[at][:, list(order)]
            types[found] = ours
    data = {k: np.array(grid.cell_data[k]) for k in grid.cell_data.keys()}
    # PyVista makes a vertex of each point where none was given a cell.
    points_alone = isinstance(mesh, pv.PolyData) and mesh.n_cells == mesh.n_points == mesh.n_verts and \
        np.array_equal(connectivity, np.arange(mesh.n_points)) and not data
    if mesh.n_cells == 0 or points_alone:
        types, offsets, connectivity, data = types[:0], np.zeros(1, np.int64), connectivity[:0], {}
    return (np.array(grid.points), (types, offsets, connectivity),
            {k: np.array(grid.point_data[k]) for k in grid.point_data.keys()}, data)
