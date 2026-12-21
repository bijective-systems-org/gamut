"""The opt-in coupled-study draft, gamut-draft/2 (experimental/exchange/SPEC.md):
studies, model contracts and the predictions an application computes from
them. It needs a core built with -DGAMUT_EXPERIMENTAL_EXCHANGE=ON; the rest
of the package, and gamut/1 files, work without it. The draft and this
module may change without notice.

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

from . import _lib
from ._exchange import (AXES, CONTRACT, CORRESPONDENCES, FAILED, MESH_LABELS, NOT_OBSERVED,
                        PRESENT, QUANTITIES, REASON_NAMES, ROW_LABELS, STUDY, SUPPORTS,
                        UNSPECIFIED, V1_DATA, V1_MODEL, WITHHELD, Answer, Attribution, Cells,
                        ChangingBlock, ChangingCells, Contract, Correspondence, ExchangeError,
                        Expected, Library, MeshLabel, MovingSupport, Operation, Request, Study,
                        safe)


def _bind(dll, path: str) -> Library:
    """The draft of the core the package loaded, with its own function
    objects, so the package's signatures stay as they are."""
    try:
        dll["gamut_exchange_format"]
    except AttributeError:
        raise ImportError(
            f"gamut.exchange needs the core's opt-in exchange component, and {path} was built "
            "without it. The rest of gamut works without it. Build the core with "
            "-DGAMUT_EXPERIMENTAL_EXCHANGE=ON and set GAMUT_LIBRARY to that library.") from None
    try:
        return Library._loaded(dll, path)
    except ValueError as e:
        raise ImportError(f"{e} {_lib._fix()}") from None


_library = _bind(_lib._lib, _lib.path)

# The draft's wire marker, "gamut-draft/2".
FORMAT = _library.format


def new_study() -> Study:
    """An empty study to build: no rows, supports, quantities or metadata."""
    return _library.new_study()


def open_study(path: str | os.PathLike[str]) -> Study:
    """A study or prediction file, checked against the draft, as a study
    the builders refuse."""
    return _library.open_study(path)


def open_contract(path: str | os.PathLike[str]) -> Contract:
    """A model contract file, checked against the draft. Opening it runs
    nothing."""
    return _library.open_contract(path)


def identify(path: str | os.PathLike[str]) -> int:
    """The reader a file declares, from its root alone: V1_DATA or V1_MODEL
    (gamut.open), STUDY (open_study) or CONTRACT (open_contract). Nothing
    else is checked: open the file before using it."""
    return _library.identify(path)


__all__ = ["AXES", "CONTRACT", "CORRESPONDENCES", "FAILED", "FORMAT", "MESH_LABELS",
           "NOT_OBSERVED", "PRESENT", "QUANTITIES", "REASON_NAMES", "ROW_LABELS", "STUDY",
           "SUPPORTS", "UNSPECIFIED", "V1_DATA", "V1_MODEL", "WITHHELD", "Answer", "Attribution",
           "Cells", "ChangingBlock", "ChangingCells", "Contract", "Correspondence",
           "ExchangeError", "Expected", "MeshLabel", "MovingSupport", "Operation", "Request",
           "Study", "identify", "new_study", "open_contract", "open_study", "safe"]
