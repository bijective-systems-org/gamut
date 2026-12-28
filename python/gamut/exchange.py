"""gamut/2 (formats/gamut2/SPEC.md): coupled studies, model contracts
and the predictions an application computes from them. A gamut/2 file
declares format = "gamut/2" at its root, where a gamut/1 file declares
"gamut/1": gamut.open reads gamut/1, this module reads gamut/2, and
identify says which a file is.

    import numpy as np
    from gamut import exchange

    with exchange.open_study("runs.nc") as runs, exchange.open_contract("model.nc") as model:
        request = model.prepare_request(runs, np.array([12, 7], dtype=np.int64), "duct-flux", 1)
    with request:
        inputs = request.inputs()            # the requested rows, in that order
        ...                                  # the application computes
        notice = request.publish(request.rows(), answers, "prediction.nc")
        if notice:
            print(exchange.safe(notice))

The library checks and publishes; it computes nothing. Arrays cross as
they are: plain, native-order, C-contiguous numpy.ndarray values of the
exact element type, never converted, reshaped or reordered.
"""

from __future__ import annotations

import os
from collections.abc import Mapping
from typing import Any

from . import _lib
from ._exchange import (AXES, CONTRACT, CORRESPONDENCES, FAILED, MESH_LABELS, NOT_OBSERVED,
                        PRESENT, QUANTITIES, REASON_NAMES, ROW_LABELS, STUDY, SUPPORTS,
                        UNSPECIFIED, V1_DATA, V1_MODEL, WITHHELD, Added, Answer, Attribution, Cells,
                        ChangingBlock, ChangingCells, Contract, Correspondence, ExchangeError,
                        Expected, Geometry, Library, MeshLabel, MovingSupport, Operation,
                        PositionFieldSupport, Request, Study,
                        safe)
from ._runs import Runs


def _bind(dll, path: str) -> Library:
    """The gamut/2 interface of the core the package loaded, with its own
    function objects, so the package's signatures stay as they are."""
    try:
        return Library._loaded(dll, path)
    except ValueError as e:
        raise ImportError(f"{e} {_lib._fix()}") from None


_library = _bind(_lib._lib, _lib.path)

# "gamut/2", the format attribute of the files this module writes.
FORMAT = _library.format


def new_study(path: str | os.PathLike[str] | None = None, *, compression: int | None = None,
              shuffle: bool | None = None) -> Study:
    """An empty study to build: no rows, supports, quantities or metadata.

    With `path` it is built straight into that new file, so it can be larger
    than memory: values go to the disk as they are supplied, and
    Study.create(path) finishes and publishes it. `compression` (0 to 9) and
    `shuffle` are then given here."""
    return _library.new_study(path, compression=compression, shuffle=shuffle)


def new_runs(*, inputs: Mapping[str, Any], results: Mapping[str, Any],
             supports: Mapping[str, Any] | None = None, first_row: int = 0) -> Runs:
    """A short way to a study of a few runs: declare what each run has, add
    the runs one at a time, then write them.

        runs = exchange.new_runs(inputs={"angle": "degree"}, results={"cl": "1"})
        runs.add_run({"angle": 2.0, "cl": 0.22})
        runs.create("sweep.gamut")

    - `inputs`: what sets a run apart, by its units, or as a mapping with
      "units", "role" ("design" unless given, "condition" or "time") and both or
      neither of "lower" and "upper".
    - `results`: one number per run, by its units. For one number per point of a
      mesh, a mapping with "units", "support" and "at", "site" (the default) or
      "cell".
    - `supports`: point sets and meshes that are the same in every run, each a
      mapping with "units", "points" (sites x dimensions) and optional "cells",
      three arrays as `gamut.Study.set_mesh` takes them: a VTK type per cell;
      where each cell starts in the third array, and last that array's length;
      and the sites that each cell joins, counted from 0. For two triangles,
      `([5, 5], [0, 3, 6], [0, 1, 2, 1, 3, 2])`.

    Sites and cells get the IDs 0, 1, 2 and so on, and rows the IDs from
    `first_row` on. To append the runs to a study with Study.create_revision,
    start after its last row. Values are stored as float64, or float32 where
    every run gave that. An input or a result with "dtype", "float32" or
    "float64", is stored as that, and numbers given in another type are rounded
    to it. Give it when the runs go into a study of float32 fields: a run whose
    field failed has no type of its own. The runs are kept in memory until
    `create`. Runs.study gives the study behind them, for what is not
    covered here."""
    return Runs(_library, inputs, results, supports or {}, first_row)


def open_study(path: str | os.PathLike[str], *, check: str = "as_read",
               memory: int | None = None) -> Study:
    """A gamut/2 study or prediction file as a study the builders refuse.

    The values stay in the file, which is open until the study is released,
    and each is checked before it is returned; Study.validate checks the
    rest. check="all" checks the whole file first and brings it into memory,
    as is always done for a file of version 3.0. `memory` bounds the bytes
    that values may take together, half of the computer's memory unless
    given."""
    return _library.open_study(path, check=check, memory=memory)


def open_contract(path: str | os.PathLike[str], *, memory: int | None = None) -> Contract:
    """A gamut/2 model contract file, checked. Opening it runs nothing."""
    return _library.open_contract(path, memory=memory)


def set_for_reader(version: str) -> None:
    """The version of gamut/2 that this process writes from now on where a
    call does not say: "3.1", or "3.0" for receivers that have Gamut 3.0.
    Each writing call also takes for_reader for its own file."""
    _library.set_for_reader(version)


def repack(source: str | os.PathLike[str], path: str | os.PathLike[str], *,
           complete: tuple[str, ...] = (), memory: int | None = None,
           for_reader: str | None = None, compression: int | None = None,
           shuffle: bool | None = None) -> str:
    """Writes the study or model at `source` again to a new file at `path` as
    Gamut stores it, every value checked: a file that netCDF, xarray, h5py or
    h5repack saved, one of version 3.0 to compress, or one for a reader that
    has Gamut 3.0 (for_reader="3.0").

    `complete` names arrays that you know to be wholly written where the file
    does not show it; a refusal lists them. Returns the library's notice after
    publication ("" when it has none)."""
    return _library.repack(source, path, complete=complete, memory=memory, for_reader=for_reader,
                           compression=compression, shuffle=shuffle)


def identify(path: str | os.PathLike[str]) -> int:
    """The reader a file declares, from its root alone: V1_DATA or V1_MODEL
    (gamut.open), STUDY (open_study) or CONTRACT (open_contract). Nothing
    else is checked: open the file before using it."""
    return _library.identify(path)


__all__ = ["AXES", "CONTRACT", "CORRESPONDENCES", "FAILED", "FORMAT", "MESH_LABELS",
           "NOT_OBSERVED", "PRESENT", "QUANTITIES", "REASON_NAMES", "ROW_LABELS", "STUDY",
           "SUPPORTS", "UNSPECIFIED", "V1_DATA", "V1_MODEL", "WITHHELD", "Added", "Answer", "Attribution",
           "Cells", "ChangingBlock", "ChangingCells", "Contract", "Correspondence",
           "ExchangeError", "Expected", "Geometry", "MeshLabel", "MovingSupport", "Operation",
           "PositionFieldSupport", "Request",
           "Runs", "Study", "identify", "new_runs", "new_study", "open_contract", "open_study", "repack", "safe",
           "set_for_reader"]
