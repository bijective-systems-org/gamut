"""Copies between files, done by the core: each validates its source and
checks everything before the first row is written."""

from __future__ import annotations

import ctypes
import os
from typing import Any

from ._lib import Selection, call, file_path


def append(dst: str, src: Any, marking: str | None = None, *, marking_from: str | None = None,
           fill_missing_results: bool = False, strict: bool = False, remarks: list[str] | None = None) -> int:
    """Adds the rows of `src` to `dst` and returns how many. All files use
    the same format. Give one source or a list or tuple of sources in order.
    The destination gets every source's rows or none.

    In `gamut/2`, one new revision replaces `dst`. Every source must have
    runs, with IDs distinct across all files. The files must agree on
    their declarations. When markings differ, give the output `marking`
    or take it from a marked file with `marking_from="destination"`,
    `"source"` for one source, or `"source:2"` for the second of several.

    With `fill_missing_results=True`, a declared floating-point result
    missing from one file gets NaN and the reason "unspecified" on its
    rows. Inputs, supports and axes must still match.
    Pass a list as `remarks` to receive this join's comparisons and
    choices. `strict=True` refuses unresolved comparisons before replacement.

    In `gamut/1`, the rows get
    new ids continuing dst's; category tables merge by name. Both files
    need the same declarations and mesh, with one geometry for a group
    member found in both. The model file IDs in `evaluated_from` must
    match. An empty reference and a missing one both mean no model.
    Bounds and rounding may differ. Appended rows
    use the rounding settings of `dst`. They do not carry over the
    settings of `src`. A marked `src` whose
    portion marking is not dst's is refused (E27); `marking` states the
    marking the result carries, which dst then carries, whatever the two
    files did.

    Python raises an interrupt (Ctrl-C) once the call has finished, so a
    note on that KeyboardInterrupt says when the rows were added."""
    n = ctypes.c_int64()
    try:
        _append(n, dst, src, marking, marking_from, fill_missing_results, strict, remarks)
    except KeyboardInterrupt as e:
        if n.value:
            e.add_note(f"{n.value} rows were already added to {os.fspath(dst)}; do not append them again")
        raise
    return n.value


def _append(n: ctypes.c_int64, dst: str, src: Any, marking: str | None, marking_from: str | None,
            fill_missing_results: bool, strict: bool, remarks: list[str] | None) -> None:
    from ._exchange import _Options, _remarks
    from .exchange import _library

    if remarks is not None and remarks is src:
        raise ValueError("use separate lists for source paths and remarks")
    with _remarks(_library, remarks) as report, _Options(
        _library, marking=marking, marking_from=marking_from,
        fill_missing_results=fill_missing_results, strict=strict,
    ) as options:
        sources = src if isinstance(src, (list, tuple)) else [src]
        paths = (ctypes.c_char_p * max(len(sources), 1))(*[file_path(p) for p in sources])
        call("gamut_append_files_with", file_path(dst), paths, len(sources), options, ctypes.byref(n), report)


def extract(src: str, dst: str, rows: Any) -> None:
    """For gamut/1 only. Writes the selected rows of `src` to a new file
    `dst`. Give positions in strictly increasing order or a slice. The copy keeps
    the row IDs and whole category tables. For a changing mesh it keeps
    the instances those rows use. Extraction refuses a file whose private
    records it cannot copy whole.

    To read selected values from either format, use `study.values(name, rows=...)`.
    Saving a subset of rows as a new gamut/2 study is not supported."""
    sel = Selection(rows, "rows")
    if isinstance(rows, slice):
        from ._study import open as _open
        with _open(os.fspath(src)) as f:
            sel.resolve(f.n_rows)
    call("gamut_extract", file_path(src), file_path(dst), sel.pointer())


def write_copy(src: str, dst: str) -> None:
    """For gamut/1 only. Rewrites `src` as `dst` with the default layout (chunks and
    compression), as for a file another writer chunked finely; the copy
    keeps the file's identity (file_id, created). The destination must not exist.
    A source holding anything the copy would leave out (spec section 17)
    is refused before `dst` is created. The error message names the first
    such object."""
    call("gamut_write_copy", file_path(src), file_path(dst))
