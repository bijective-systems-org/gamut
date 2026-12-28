"""A mesh in Python: its points, its cells and the values on them, under the
names PyVista uses, and the way to a PyVista mesh and back."""

from __future__ import annotations

import warnings
from collections.abc import Iterator, Mapping
from typing import Any, Callable

import numpy as np

from . import _lib
from ._lib import GamutError

# VTK's axis-aligned cells, from image data and rectilinear grids, are a
# hexahedron and a quadrilateral with their points in another order.
REORDER = {11: (12, (0, 1, 3, 2, 4, 5, 7, 6)),   # voxel -> hexahedron
           8: (9, (0, 1, 3, 2))}                  # pixel -> quadrilateral


class _Data(Mapping):
    """The arrays on the points or the cells of a mesh, by name. Those of a
    study are read when they are first asked for."""

    def __init__(self, given: Mapping[str, Any] | None = None, *, names: list[str] = [],
                 read: Callable[[str], np.ndarray] | None = None) -> None:
        self._held: dict[str, Any] = {name: None for name in names}
        self._read = read
        for name, values in (given or {}).items():
            self._held[name] = np.asarray(values)

    def __getitem__(self, name: str) -> np.ndarray:
        if self._held[name] is None and self._read is not None:
            self._held[name] = self._read(name)
        return self._held[name]

    def __iter__(self) -> Iterator[str]:
        return iter(self._held)

    def __len__(self) -> int:
        return len(self._held)

    def __repr__(self) -> str:
        return f"{{{', '.join(self._held)}}}"


def _ids(given: Any, n: int, what: str) -> np.ndarray:
    if given is None:
        return np.arange(n, dtype=np.int64)
    ids = np.array(_lib.int64_exactly(given, what)).reshape(-1)
    if ids.size != n:
        raise GamutError("", f"{what}: {ids.size} given for {n}")
    return ids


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
    the study gives one."""

    def __init__(self, points: Any, cells: Any = None, *, point_data: Mapping[str, Any] | None = None,
                 cell_data: Mapping[str, Any] | None = None, point_ids: Any = None, cell_ids: Any = None) -> None:
        if hasattr(points, "cast_to_unstructured_grid"):
            if cells is not None:
                raise GamutError("", "a PyVista mesh brings its own cells; leave cells out")
            points, cells, points_in, cells_in = _from_pyvista(points)
            point_data, cell_data = {**points_in, **(point_data or {})}, {**cells_in, **(cell_data or {})}
        pts = _lib.as_array(points, "points")
        if pts.ndim != 2 or not 1 <= pts.shape[1] <= 3:
            raise GamutError("", f"points are one row of 1 to 3 coordinates per point, not an array of shape {pts.shape}")
        self.points = pts.astype(np.float32 if pts.dtype == np.float32 else np.float64)
        if cells is None:
            cells = ([], [0], [])
        if not isinstance(cells, (tuple, list)) or len(cells) != 3:
            raise GamutError("", "cells are three arrays, (celltypes, cell_offsets, cell_connectivity): a VTK type per "
                                 "cell; where each cell starts, with the total last; and the points of the cells")
        types, self.cell_offsets, self.cell_connectivity = (
            np.array(_lib.int64_exactly(a, what)).reshape(-1)
            for a, what in zip(cells, ("cell types", "cell offsets", "cell connectivity")))
        if types.size and not 0 <= types.min() <= types.max() <= 255:
            raise GamutError("", "a cell type is a VTK type from 0 to 255")
        self.celltypes = types.astype(np.uint8)
        self.point_data: Mapping[str, np.ndarray] = _Data(point_data)
        self.cell_data: Mapping[str, np.ndarray] = _Data(cell_data)
        self.point_ids = _ids(point_ids, self.n_points, "point_ids")
        self.cell_ids = _ids(cell_ids, self.n_cells, "cell_ids")
        self.units: str | None = None
        self.name: str | None = None
        self.shape_id: int | None = None
        self._units: Mapping[str, str] = {}      # of its data, for to_pyvista

    @property
    def n_points(self) -> int:
        return len(self.points)

    @property
    def n_cells(self) -> int:
        return len(self.celltypes)

    def __repr__(self) -> str:
        name = f" {self.name!r}" if self.name else ""
        units = f" in {self.units}" if self.units else ""
        return "\n".join([f"Mesh{name}", f"  points      {self.n_points}, {self.points.shape[1]} coordinates each{units}",
                          f"  cells       {self.n_cells}",
                          f"  point data  {', '.join(self.point_data) or 'none'}",
                          f"  cell data   {', '.join(self.cell_data) or 'none'}"])

    def to_pyvista(self) -> Any:
        """This mesh as a PyVista one: an UnstructuredGrid, or a PolyData where
        there are no cells. It needs PyVista, which `pip install
        "bijective-gamut[vtk]"` brings.

        The arrays of `point_data` and `cell_data` come with it, a vector as one
        array. `point_ids` and `cell_ids` are arrays too; a filter that makes new
        points, such as a slice, gives them IDs that mean nothing. The units are
        text in `field_data["units"]`. A field with two or more axes of its own is
        left out with a warning, since VTK has no place for it."""
        try:
            import pyvista as pv
        except ImportError:
            raise ImportError("to_pyvista needs PyVista: pip install \"bijective-gamut[vtk]\"") from None
        points = np.zeros((self.n_points, 3))
        points[:, :self.points.shape[1]] = self.points
        if self.n_cells:
            legacy = np.insert(self.cell_connectivity, self.cell_offsets[:-1], np.diff(self.cell_offsets))
            out = pv.UnstructuredGrid(legacy, self.celltypes, points)
        else:
            out = pv.PolyData(points)
        left = []
        for ours, theirs in ((self.point_data, out.point_data), (self.cell_data, out.cell_data)):
            for name in ours:
                values = ours[name]
                if np.ndim(values) > 2:
                    left.append(name)
                else:
                    theirs[name] = values
        if left:
            warnings.warn(f"left out of the PyVista mesh, which holds at most one axis beside the points or cells: "
                          f"{', '.join(left)}", stacklevel=2)
        out.point_data["point_ids"] = self.point_ids
        if self.n_cells:
            out.cell_data["cell_ids"] = self.cell_ids
        units = {**({"points": self.units} if self.units else {}), **self._units}
        if units:
            out.field_data["units"] = [f"{name} {u}" for name, u in units.items()]
        out.set_active_scalars(None)
        return out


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
    if mesh.n_cells == 0:                         # the cast makes a vertex of each point
        types, offsets, connectivity, data = types[:0], np.zeros(1, np.int64), connectivity[:0], {}
    return (np.array(grid.points), (types, offsets, connectivity),
            {k: np.array(grid.point_data[k]) for k in grid.point_data.keys()}, data)
