"""The present calls under the arguments that the older tests of gamut.exchange
give."""

import os
import types

import numpy as np

import gamut
from gamut import exchange


def for_3_0(write, *args, **words):
    """What `write` writes at its last argument, for a receiver with Gamut 3.0."""
    *others, path = args
    write(*others, f"{path}.31", **words)
    try:
        exchange.repack(f"{path}.31", path, for_reader="3.0")
    finally:
        os.unlink(f"{path}.31")


def shape(study, name, *, row=None, instance=None):
    """The mesh of the row with the ID `row`, or the stored shape `instance`."""
    m = gamut.OpenStudy(study).mesh(name, row_id=row, shape_id=instance)
    cells = None if not m.n_cells else types.SimpleNamespace(
        ids=m.cell_ids, types=m.celltypes, offsets=m.cell_offsets, node_ids=m.point_ids[m.cell_connectivity])
    return types.SimpleNamespace(instance=m.shape_id, site_ids=m.point_ids, points=m.points, cells=cells)


def shown(study, name):
    """The long_name and description of a name."""
    return gamut.OpenStudy(study).describe(name)


def is_result(study, name):
    return gamut.OpenStudy(study).describe(name).role == "result"


def add_position_mesh(study, name, units, ids, vector, *, dimensions=None, reference=None):
    """A mesh whose points are the fields of `vector`, without cells yet."""
    points = np.zeros((len(ids), dimensions)) if reference is None else reference
    study.add_mesh(name, gamut.Mesh(points, point_ids=ids), units=units, positions=vector,
                   reference=reference is not None)


def reference(study, name):
    """The shape that a mesh whose points are a quantity is compared with."""
    given = gamut.OpenStudy(study)
    return given.mesh(name, reference=True).points if given.describe(name).has_reference else None
