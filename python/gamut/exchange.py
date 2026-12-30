"""Studies, model contracts and predictions in gamut/2.

gamut.open reads studies in either gamut/1 or gamut/2. Use this module
for the gamut/2 exchange operations defined in formats/gamut2/SPEC.md.
An application evaluates a model for the requested rows. Gamut checks
the inputs and answers against the contract and writes the prediction.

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

Supply plain, native-order, C-contiguous numpy.ndarray values of the
exact element type. The interface preserves their shape and order.
"""

from __future__ import annotations

import os
from collections.abc import Mapping
from typing import Any

from . import _lib
from ._exchange import (AXES, CONTRACT, CORRESPONDENCES, FAILED, FRAMES, MESH_LABELS, NOT_APPLICABLE,
                        NOT_OBSERVED, PRESENT, QUANTITIES, REASON_NAMES, ROW_LABELS, STUDY, SUPPORTS,
                        UNSPECIFIED, V1_DATA, V1_MODEL, WITHHELD, Added, Answer, Attribution, Cells,
                        ChangingBlock, ChangingCells, Contract, Correspondence, ExchangeError,
                        Expected, Library, MeshLabel, MovingSupport, Operation,
                        Request, Study,
                        safe)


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


def new_study() -> Study:
    """An empty study to build: no rows, supports, quantities or metadata. One larger
    than memory is written by column, from `gamut.create` with n_rows."""
    return _library.new_study()


def open_study(path: str | os.PathLike[str], *, check: str = "as_read",
               memory: int | None = None) -> Study:
    """A gamut/2 study or prediction file as a study the builders refuse.

    The values stay in the file, which is open until the study is released,
    and each is checked before it is returned; Study.validate checks the
    rest. check="all" checks the whole file first and brings it into memory,
    as is always done for a file of version 3.0. For a marked file,
    `memory` sets the core's budget for values in bytes. The default is
    half the computer's memory or 3 GiB, whichever is greater. Output
    arrays are outside this budget."""
    return _library.open_study(path, check=check, memory=memory)


def open_contract(path: str | os.PathLike[str], *, memory: int | None = None) -> Contract:
    """A gamut/2 model contract file, checked. Opening it runs nothing."""
    return _library.open_contract(path, memory=memory)


def repack(source: str | os.PathLike[str], path: str | os.PathLike[str], *,
           complete: tuple[str, ...] = (), memory: int | None = None,
           for_reader: str | None = None, compression: int | None = None) -> str:
    """Writes the study or model at `source` again to a new file at `path` as
    Gamut stores it, every value checked: a file that netCDF, xarray, h5py or
    h5repack saved, one of version 3.0 to compress, or one for a reader that
    has Gamut 3.0 (for_reader="3.0").

    `complete` names arrays that you know to be wholly written where the file
    does not show it; a refusal lists them. Returns the library's notice after
    publication ("" when it has none)."""
    return _library.repack(source, path, complete=complete, memory=memory, for_reader=for_reader,
                           compression=compression)


def identify(path: str | os.PathLike[str]) -> int:
    """The reader a file declares, from its root alone: V1_DATA or V1_MODEL
    (gamut.open), STUDY (open_study) or CONTRACT (open_contract). Nothing
    else is checked: open the file before using it."""
    return _library.identify(path)


__all__ = ["AXES", "CONTRACT", "CORRESPONDENCES", "FAILED", "FORMAT", "FRAMES", "MESH_LABELS",
           "NOT_APPLICABLE", "NOT_OBSERVED", "PRESENT", "QUANTITIES", "REASON_NAMES", "ROW_LABELS", "STUDY",
           "SUPPORTS", "UNSPECIFIED", "V1_DATA", "V1_MODEL", "WITHHELD", "Added", "Answer", "Attribution",
           "Cells", "ChangingBlock", "ChangingCells", "Contract", "Correspondence",
           "ExchangeError", "Expected", "MeshLabel", "MovingSupport", "Operation",
           "Request",
           "Study", "identify", "new_study", "open_contract", "open_study", "repack", "safe"]
