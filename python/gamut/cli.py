"""gamut: inspect, check, build and extract study files.

    gamut info FILE [--json]
    gamut validate FILE [--json]
    gamut build DOC.json -o FILE [--json]       gamut build --example
    gamut append FILE SOURCE... [--marking TEXT] [--json]
    gamut get FILE NAME... [--rows SEL | --row-ids IDS] [--reasons]
              [--where EXPR] [--zone LABEL=NAME] -o OUT [--json]
    gamut repack FILE -o OUT [--complete NAME]... [--for-reader 3.0] [--compression N] [--json]

Readable text by default; `--json` prints one document of the shape given
in each command's docstring, kept stable across versions for scripts and
agents, and every failure as {"problems": [{"rule", "path", "message"}]};
`validate` always prints its findings, a file it cannot open among them.
Big data goes to files. Exit status: 0 success, 1 the file or document has errors,
2 a usage error, appending to a valid read-only file (E25) or rows marked
otherwise (E27) among them.

`info` and `validate` also read gamut/2 studies, predictions and model
contracts. `repack` writes one again. `append` joins studies of the same
format. `get` writes values from a study of either format or a prediction.
Documents, `build`, `get --where`, `get --zone` and smaller study files take gamut/1 only.
`validate` and `repack` check the whole gamut/2 file and stop at
its first error. For a study or prediction of version 3.1, `info` checks
the declarations and reads what the summary needs, including group codes.
It checks other gamut/2 files in full. None runs a model.

Opening a marked gamut/1 file prints its portion marking on stderr, once per
file; `gamut --no-marking-notice COMMAND ...` turns that off. `gamut info`
shows the marking in its text output instead, and `gamut info --json` still
prints the notice on stderr. A gamut/2 file gives the same notice when it is
opened.
"""

from __future__ import annotations

import argparse
import codecs
import contextlib
import ctypes
import csv
import errno
import functools
import glob
import io
import json
import math
import os
import re
import signal
import sys
import tempfile
import threading
import time
from collections import Counter
from collections.abc import Callable, Iterator
from typing import Any

import numpy as np

from . import _lib, exchange
from ._lib import GamutError
from ._open import OpenStudy
from ._study import _MEANT, _WORDS, create, open_one as open_file
from ._files import append as gamut_append, extract as gamut_extract
from ._exchange import safe_message
from . import _notice
from ._notice import set_marking_notice, shown as _text
from ._validate import Finding, validate


def _counted(n: int, one: str, many: str | None = None) -> str:
    """"1 run", "3 runs": a count with its noun agreeing."""
    return f"{n} {one if n == 1 else many or one + 's'}"


EXAMPLE = {
    "writer": "my sweep script",
    "title": "Wing A sweep",
    "license": "CC-BY-4.0",
    "mesh": {"kind": "shared", "per": "fixed", "units": "m", "axes": 3,
             "file": "mesh.npz"},
    "parameters": {"mach": {"units": "1", "role": "condition"},
                   "alpha": {"units": "degree", "role": "condition"}},
    "labels": {"status": {"role": "status", "categories": ["converged", "failed"]}},
    "scalars": {"cl": "1", "cd": "1"},
    "fields": {"p": {"units": "Pa", "at": "node"}},
    "mesh_labels": {"zone": {"at": "cell", "categories": ["inlet", "wall"]}},
    "constants": {"s_ref": [12.5, "m2"]},
    "runs": "runs.csv",
}

EXAMPLE_NOTES = """\
# mesh.npz holds the mesh as NumPy arrays: points (nodes x axes); cells as
#   types (uint8 VTK codes), offsets, connectivity; and each mesh label by
#   name (one value per node or cell).
# runs.csv has a header of column names and one line per run: a value for
#   each parameter and scalar, a name for each label, and for each field the
#   path (relative to the CSV) of a .npy file holding that run's values.
#   An "arrays" section declares inputs with a fixed number of values per
#   run ({"wall_temperature": {"units": "K", "length": 200}}); each has a
#   column naming a .npy of that run's values, as a field does.
#   When the geometry changes per run (or per group member), a column
#   "points" names a .npy of that run's points, and for a changing mesh a
#   column "cells" names a .npz of its types, offsets and connectivity.
#   For a shared mesh whose geometry changes, mesh.npz holds n_nodes (one
#   integer) in place of points.
"""


class Problems(Exception):
    """Every problem found in a document, each with its key."""

    def __init__(self, problems: list[tuple[str, str]]) -> None:
        super().__init__("; ".join(f"{k}: {m}" for k, m in problems))
        self.problems = problems

    def __reduce__(self) -> tuple[Any, ...]:      # for a worker process, as GamutError's
        return type(self), (self.problems,)


def _emit(args: argparse.Namespace, doc: dict, text: str) -> None:
    said = _say(json.dumps(doc, indent=1, default=_jsonable) if args.json else text, raw=args.json)
    if not said and args.command in ("info", "validate"):
        raise SystemExit(1)                       # the report was all there was to do


def _say(text: str, raw: bool = False) -> bool:
    """Prints what a command did or found; `raw` leaves JSON as it is. False when the
    output could not take it: reporting a completed write must not turn success into
    a failure, after which a script would add the runs again."""
    # A redirected Windows stream may not represent the file's name.
    encoding = getattr(sys.stdout, "encoding", None) or "utf-8"
    try:
        print(text if raw else _text(text).encode(encoding, "backslashreplace").decode(encoding))
        getattr(sys.stdout, "flush", lambda: None)()     # a caller's own object may only write
        return True
    except OSError as e:
        with contextlib.suppress(OSError, ValueError, AttributeError):   # what is still buffered goes nowhere
            nowhere = os.open(os.devnull, os.O_WRONLY)
            os.dup2(nowhere, sys.stdout.fileno())
            os.close(nowhere)
        if e.errno in (errno.EPIPE, errno.EINVAL):       # the reader has gone, as `head` does
            return True
        print(f"cannot write to the standard output: {e.strerror}", file=sys.stderr)
        return False


def _jsonable(x: Any) -> Any:
    if isinstance(x, np.generic):
        return x.item()
    if isinstance(x, np.ndarray):
        return x.tolist()
    raise TypeError(type(x))


# --- gamut/2 files --------------------------------------------------------------------


def _exchange_opener(path: str) -> Any:
    """Return the exchange opener, or None for original files and their diagnostics."""
    try:
        reader = exchange.identify(path)
    except ValueError:  # A path the binding cannot represent.
        return None
    except exchange.ExchangeError as e:
        # Preserve original findings for an invalid gamut/1 kind and a missing path.
        # Never retry an unrecognized root as gamut/1. A draft may also declare format.
        if e.rule.startswith("E") or (e.rule == "X1" and not os.path.exists(path)):
            return None
        raise
    # A 3.1 study stays in its file. Validation checks every value.
    return {exchange.STUDY: exchange.open_study,
            exchange.CONTRACT: exchange.open_contract}.get(reader)


def _refusal(e: exchange.ExchangeError | Finding) -> str:
    """A gamut/2 refusal on one line: its rule, what it concerns and why."""
    where = exchange.safe(e.path) or "(file)"
    return f"{exchange.safe(e.rule)} {where}: {safe_message(e.message)}".lstrip()


def _exchange_operations(operations: list) -> list[dict]:
    return [{"name": op.name, "type": op.type, "inputs": op.inputs, "results": op.results,
             **({} if op.repr is None else {"repr": op.repr})} for op in operations]


def _exchange_summary(path: str, opened: Any) -> dict:
    """Summarize declarations, counts, constants and group membership.
    Leave out observation arrays and the numbers of an operation."""
    if isinstance(opened, exchange.Contract):
        layout, claim, kind = opened.layout(), None, "model contract"
        (file_id, revision), parent = opened.identity(), opened.parent_revision()
    else:
        layout, claim = opened, opened.attribution()
        kind = "study" if claim is None else "prediction"
        file_id, (revision, parent) = opened.text("file_id"), opened.revision()
    metadata = {k: layout.text(k) for k in ("marking", "title", "license", "references", "source", "note")}
    metadata["generalisation_group"] = layout.generalisation_group()
    doc: dict[str, Any] = {
        "file": path, "format": exchange.FORMAT, "format_version": layout.text("format_version"),
        "kind": kind, "validated": layout is not opened or opened.checked, "file_id": file_id,
        "revision": revision, "parent_revision": parent, "version_id": layout.text("version_id"),
        "created": layout.text("created"), "written_with": layout.text("written_with"),
        "row_count": layout.row_count(),
        "file_bytes": os.path.getsize(path),
        "metadata": {k: v for k, v in metadata.items() if v is not None},
        "supports": [], "axes": [], "frames": [], "quantities": [], "row_labels": [], "mesh_labels": [],
        "correspondences": [], "notes": layout.notes(),
    }
    facts = OpenStudy(layout)
    about = facts.describe()
    for key in ("ancestor_version_ids", "ancestor_row_counts", "added_version_ids",
                "computed_from_version_id", "derived_from_version_ids"):
        if key in about:
            doc[key] = about[key]
    if claim is not None:
        doc["attribution"] = {
            "model": {k: v for k, v in about.model.items() if v is not None},
            "query": {k: v for k, v in about.query.items() if v is not None},
            "operations": _exchange_operations(claim.operations)}
    elif layout is not opened:
        doc["operations"] = _exchange_operations(opened.operations())
        trained = layout.text("trained_on_version_ids")
        if trained is not None:
            doc["trained_on_version_ids"] = trained.split("/")
    for i, name in enumerate(layout.names(exchange.SUPPORTS)):
        kind, units, instances, sites, _ = layout.support_info(name)
        cells = layout._changing_counts(name)[1] if kind == "changing" else layout._cell_counts(i)[0]
        entry = {"name": name, "kind": kind, "units": units,
                 "dimensions": layout._site_dimensions(i), "sites": sites, "cells": cells}
        if kind == "position_fields":
            held = facts.describe(name)
            entry["position_vector"], entry["reference"] = held.positions, held.has_reference
        elif kind != "fixed":
            entry.update(instances=instances, group=layout.support_group(name))
        if placed := layout.support_frame(name):
            entry["frame"], entry["coordinates"] = placed
        doc["supports"].append(entry)
    for i, name in enumerate(layout.names(exchange.AXES)):
        kind, units, length = layout._axis_info(i)
        doc["axes"].append({"name": name, "kind": kind, "units": units or None, "length": length})
    for name in facts.names("frames"):
        doc["frames"].append({"name": name, **layout.frame(name)})
    for name in layout.names(exchange.QUANTITIES):
        units, support, dims = layout.describe(name)
        entry = {"name": name, "units": units, "dtype": str(layout.dtype(name)), "support": support,
                 "dimensions": [{"role": r, "name": n, "extent": x} for r, n, x in dims]}
        if not dims:
            entry["value"] = layout.constant(name).item()
        if declared := layout.input(name):
            entry["role"], bounds = declared
            if bounds:
                entry["lower"], entry["upper"] = bounds
        elif facts.describe(name).role == "result":
            entry["role"] = "result"
        for key, value in (("run_group", layout.run_group(name)),
                           ("relation", layout.relation(name)),
                           ("component", layout.frame_component(name)),
                           ("reference_values", layout.reference_values(name) or None),
                           ("round_bits", layout.round_bits(name))):
            if value is not None:
                entry[key] = {k: v for k, v in zip(("vector", "frame", "axis"), value) if v} if key == "component" else value
        doc["quantities"].append(entry)
    for i, name in enumerate(layout.names(exchange.ROW_LABELS)):
        role, categories, *_ = layout._row_label_info(i)
        doc["row_labels"].append({"name": name, "role": role, "categories": categories})
    for i, name in enumerate(layout.names(exchange.MESH_LABELS)):
        support, dimension, categories, *_ = layout._mesh_label_info(i)
        doc["mesh_labels"].append({"name": name, "support": support, "dimension": dimension,
                                   "categories": categories})
    for i, name in enumerate(layout.names(exchange.CORRESPONDENCES)):
        start, end, pairs = layout._correspondence_info(i)
        doc["correspondences"].append({"name": name, "from_support": start, "to_support": end,
                                       "pairs": pairs})
    for entries in ("supports", "axes", "frames", "quantities", "row_labels", "mesh_labels", "correspondences"):
        for entry in doc[entries]:
            shown = facts.describe(entry["name"])
            entry.update({key: shown[key] for key in ("long_name", "description", "without_rows") if key in shown})
    return doc


def _described(study: Any, details: dict[str, str] = {}) -> list[str]:
    """What a study holds, as printing it shows, each line with what `details` adds about
    its name; of a label, in place of its categories."""
    lines = str(study).split("\n")
    column, after = re.match(r"  rows +", lines[1]).end(), 2
    for kind in ("inputs", "results", "other", "labels", "constants", "axes", "meshes", "mesh_labels", "correspondences"):
        for name in study.names(kind):
            # The components of a vector in a frame are one line, under its name.
            k = next((k for k in range(after, len(lines)) if lines[k][column:].startswith(name + " ")), None)
            if k is None:
                continue
            after = k + 1
            if name in details:
                lines[k] = (lines[k].split(": ", 1)[0] if "label" in kind else lines[k]) + details[name]
    return lines


def _lines(described: list[str], more: list[tuple[str, str]]) -> str:
    """`described`, and further lines in its first column."""
    width = re.match(r"  rows +", described[1]).end()
    wide = max([width - 2, *(len(what) + 2 for what, _ in more)])
    pad = " " * (wide - width + 2)
    return "\n".join([described[0], *(line[:width] + pad + line[width:] for line in described[1:])] +
                     [f"  {what:<{wide}}{text}" for what, text in more])


def _exchange_human(doc: dict, opened: Any) -> str:
    """`gamut info` of a gamut/2 study or model."""
    safe, contract = exchange.safe, doc["kind"] == "model contract"
    lines = _described(OpenStudy(opened.layout() if contract else opened, doc["file"]))
    lines[0] = lines[0].replace("Study", "Model" if contract else "Study", 1).replace("(gamut/2)", f"(gamut/2, version {doc['format_version']})")
    if contract:
        lines[1] = re.match(r"  rows +", lines[1])[0] + "none; a model takes and gives values for the rows of a request"
    more: list[tuple[str, str]] = []
    metadata, claim = doc["metadata"], doc.get("attribution")
    for op in (claim or doc).get("operations", []):
        results = ", ".join(f"{safe(r)} from output {safe(k)}" for r, k in op["results"].items())
        more.append(("operation", f"{safe(op['name'])} of type {safe(op['type'])} takes "
                                  f"{', '.join(map(safe, op['inputs']))} and gives {results}"))
    if (group := metadata.get("generalisation_group")) is not None:
        more.append(("grouping", f"by {safe(group)} for generalisation tests"))
    if trained := doc.get("trained_on_version_ids"):
        more.append(("training", f"declared study version {safe(trained[0])}" if len(trained) == 1 else
                     f"{len(trained)} study versions declared (see --json)"))
    if source := doc.get("computed_from_version_id"):
        more.append(("from", f"study version {safe(source)}"))
    identity = "no file_id declared" if doc["file_id"] is None else safe(doc["file_id"])
    if doc["file_id"] is not None:
        identity += " revision " + str(doc["revision"]) if doc["revision"] is not None \
            else ", no revision declared"
    if doc["parent_revision"] is not None:
        identity += f", parent revision {doc['parent_revision']}"
    if not any(line.startswith("  identity ") for line in lines):
        more.append(("identity", identity))
    more += [(key, safe(metadata[key])) for key in ("license", "references") if key in metadata]
    if doc["created"] is not None:
        more.append(("made", safe(doc["created"]) + (f" with {safe(doc['written_with'])}" if doc["written_with"] else "")))
    if "marking" not in metadata:
        more.append(("marking", "none declared"))
    for entries in ("supports", "axes", "quantities", "row_labels", "mesh_labels", "correspondences"):
        for entry in doc[entries]:
            for key in ("long_name", "description"):
                if key in entry:
                    more.append((key.replace("_", " "), f"{safe(entry['name'])}: {safe(entry[key])}"))
            if method := entry.get("relation", {}).get("method"):
                more.append(("method", f"{safe(entry['name'])}: {safe(method)}"))
    for frame in doc["frames"]:          # their lines have the description, or its start, or the long name
        if "description" in frame and "long_name" in frame:
            more.append(("long name", f"{safe(frame['name'])}: {safe(frame['long_name'])}"))
        if len(frame.get("description", "")) > 100:
            more.append(("description", f"{safe(frame['name'])}: {safe(frame['description'])}"))
    if not doc["validated"]:
        more.append(("checked", "what the file declares; gamut validate checks every value"))
    return _lines(lines, more)


def _exchange_validated(args: argparse.Namespace, finding: Finding | None,
                        *, identified: bool = True) -> int:
    """Recognition alone does not validate a file or establish a model can run."""
    ok = finding is None or finding.severity != "error"
    doc = {"file": args.file, "ok": ok, "errors": int(not ok),
           "warnings": int(ok and finding is not None), "findings": [] if finding is None else [finding.__dict__]}
    if identified:
        doc["format"] = exchange.FORMAT
    head = exchange.FORMAT if identified else "cannot identify file"
    # A later version or a budget says nothing about the file.
    decided = finding is None or finding.rule not in ("V1", "V2")
    if not decided:
        doc["decided"] = False
    status = "no errors" if ok else ("stopped at the first error" if decided else "not decided")
    if finding is not None:
        status += (", 1 warning" if ok else "") + f"\n  {_refusal(finding)}"
    _emit(args, doc, f"{head}: {status}")
    return 0 if ok else 1


# --- info ---------------------------------------------------------------------------


def _summary(path: str) -> dict:
    """Everything an agent needs to plan, from metadata and the run table."""
    with open_file(path) as f:
        d = f._attributes()
        doc: dict[str, Any] = {
            "file": path, "format": d.get("format"), "kind": f.kind, "type": f.type,
            "addons": f.addons, "row_count": f.row_count,
            "file_bytes": os.path.getsize(path),
            "metadata": {k: d[k] for k in ("writer", "created", "file_id", "title", "license",
                                           "references", "source", "portion_marking",
                                           "generalisation_group", "trained_on",
                                           "evaluated_from") if k in d},
            "parameters": [], "arrays": [], "labels": [], "scalars": [], "constants": [],
        }
        for name in f.names("parameters"):
            p = f._attributes(name)
            entry = {"name": name, "role": p.get("role"), "units": p.get("units"),
                     "dtype": p.get("dtype")}
            for k in ("lower", "upper", "run_group"):
                if k in p:
                    entry[k] = float(p[k]) if k in ("lower", "upper") else p[k]
            if f.row_count:
                _add_range(entry, _blocks(f, f.get_parameter, name))
            doc["parameters"].append(entry)
        for name in f.names("arrays"):
            a = f._attributes(name)
            entry = {"name": name, "role": a.get("role"), "units": a.get("units"),
                     "dtype": a.get("dtype"), "length": int(a.get("length", 0))}
            for k in ("lower", "upper"):
                if k in a:
                    entry[k] = float(a[k])
            if f.row_count:
                _add_range(entry, _blocks(f, f.get_array, name,
                                          size=max(1, (1 << 20) // max(1, entry["length"]))))
            doc["arrays"].append(entry)
        # As the model reads them, which is not always the order of the groups.
        order = {name: k for k, name in enumerate(f.names("inputs"))}
        for group in ("parameters", "arrays"):
            doc[group].sort(key=lambda entry: order[entry["name"]])
        for name in f.names("labels"):
            l = f._attributes(name)
            entry = {"name": name, "role": l.get("role")}
            table = _lib.strings_out("gamut_table", f._handle(), _lib.b(l.get("category", name)))
            entry["categories"] = table
            if f.row_count:
                # Counted from the codes a block at a time: no string per row.
                counts = np.zeros(len(table), dtype=np.int64)
                with _unreadable(entry):
                    for codes in _blocks(f, f.get_label_codes, name):
                        counts += np.bincount(codes[(codes >= 0) & (codes < len(table))],
                                              minlength=len(table))
                    entry["counts"] = {c: int(counts[i]) for i, c in enumerate(table)}
            doc["labels"].append(entry)
        for name in f.names("scalars"):
            doc["scalars"].append({"name": name, **f._attributes(name)})
        for name in f.names("constants"):
            doc["constants"].append({"name": name, **f._attributes(name)})
        if f.type != "table":
            mesh: dict[str, Any] = {"kind": d.get("mesh"), "per": d.get("per")}
            c = f._attributes("coordinates")
            mesh.update({"coordinate_units": c.get("units"), "axes": int(c.get("axes", 0)),
                         "precision": c.get("dtype")})
            if f.type == "shared":
                if f._per == "fixed":
                    mesh["nodes"] = int(f.get_points().shape[0])
                elif f.row_count:
                    mesh["nodes"] = int(f.get_points(row=0).shape[0])
                types, _, _ = f.get_cells()
                mesh["cells"] = int(types.size)
                mesh["support_id"] = d.get("support_id")
            mesh["node_fields"] = [{"name": n, **f._attributes(n)} for n in f.names("node_fields")]
            mesh["cell_fields"] = [{"name": n, **f._attributes(n)} for n in f.names("cell_fields")]
            mesh["mesh_labels"] = []
            for n in f.names("node_labels") + f.names("cell_labels"):
                entry = {"name": n, **f._attributes(n)}
                if entry.get("category"):
                    entry["categories"] = f.categories(n)
                mesh["mesh_labels"].append(entry)
            doc["mesh"] = mesh
        doc["models"] = [{"id": m, **f._attributes(f"models/{m}")} for m in f.names("models")]
        doc["notes"], doc["private_records"] = f.notes, f.private_names()
    return doc


@contextlib.contextmanager
def _unreadable(entry: dict) -> Iterator[None]:
    """A column another program saved in a way that is not read: the rest of
    the file is reported all the same, and `gamut validate` says what is wrong."""
    try:
        yield
    except GamutError as e:
        if e.rule not in ("E4", "E20"):
            raise
        entry["unreadable"] = e.message


def _add_range(entry: dict, blocks: Any) -> None:
    lo, hi = np.inf, -np.inf
    with _unreadable(entry):
        for v in blocks:
            if v.size and not np.all(np.isnan(v)):
                lo, hi = min(lo, np.nanmin(v).item()), max(hi, np.nanmax(v).item())
        entry["range"] = [lo, hi]


def _digits(x: float) -> str:
    """A number with every digit a person gave it: 101325.6, and 0.3 where
    arithmetic left 0.30000000000000004."""
    return f"{x:.15g}"


def _range(entry: dict) -> str:
    """The least and greatest value of a parameter or an array, or its bounds
    where the file holds no rows."""
    if "unreadable" in entry:
        return " (cannot be read; gamut validate says why)"
    ends = entry.get("range") or ([entry["lower"], entry["upper"]] if "lower" in entry else [])
    texts = [str(int(x)) if entry["dtype"] == "int64" and float(x).is_integer() else _digits(x) for x in ends]
    return " " + " to ".join(dict.fromkeys(texts)) if texts else ""


def _label_words(entry: dict) -> str:
    """How many rows have each category of a label, or some of many."""
    counts = {c: n for c, n in (entry.get("counts") or {}).items() if n}
    names = list(counts) if counts else entry["categories"]
    if "unreadable" in entry:
        names = ["(cannot be read; gamut validate says why)"]
    if len(names) > 6:
        # Many names (a family's members): how many, and a few of them.
        spread = sorted(set(counts.values()))
        each = "" if not spread else f", {_counted(spread[0], 'row')} each" \
            if len(spread) == 1 else f", {spread[0]} to {spread[-1]} rows each"
        what = f"{len(names)} names{each}: {', '.join(names[:3])}, ..."
    elif counts:
        what = ", ".join(f"{n} {c}" for c, n in counts.items())
    else:
        what = ", ".join(names)
    if counts and len(counts) < len(entry["categories"]):    # in the file all the same
        idle = [c for c in entry["categories"] if c not in counts]
        what += "; without rows: " + ", ".join(idle[:6]) + \
            (f" and {len(idle) - 6} more" if len(idle) > 6 else "")
    return f": {what}" if what else ""


def _human(doc: dict, study: Any) -> str:
    """`gamut info` of a gamut/1 file."""
    details = {p["name"]: f"; values{_range(p)}" for p in doc["parameters"] + doc["arrays"] if _range(p) and doc["row_count"]}
    details.update({l["name"]: _label_words(l) for l in doc["labels"]})
    for entry in doc["parameters"] + doc["arrays"] + doc["scalars"] + doc["constants"]:
        entry["units"].strip()                    # a file that is damaged lacks them
    lines = _described(study, details)
    if doc["kind"] == "model":
        lines[1] = re.match(r"  rows +", lines[1])[0] + "none; evaluate computes the results for the inputs given"
    # Transient rows are saved steps; their runs are the run group's names.
    group = next((p["run_group"] for p in doc["parameters"] if p.get("run_group")), None)
    counts = next((l.get("counts") for l in doc["labels"] if l["name"] == group), None)
    if counts:
        lines[1] += f"; saved steps of {_counted(sum(1 for n in counts.values() if n), 'run')}"
    more = [("model", f"{m['id']}: {m.get('type')} reading {m.get('inputs')}" + (f" ({m['repr']})" if m.get("repr") else ""))
            for m in doc["models"]]
    metadata = doc["metadata"]
    if metadata.get("generalisation_group"):
        more.append(("grouping", f"by {metadata['generalisation_group']} for generalisation tests"))
    more += [(key, metadata[key]) for key in ("license", "references") if metadata.get(key)]
    if metadata.get("trained_on"):
        more.append(("trained on", metadata["trained_on"]))
    if doc["private_records"]:
        more.append(("private", ", ".join(doc["private_records"])))
    size = doc["file_bytes"]
    unit = "kB" if size < 1e6 else ("MB" if size < 1e9 else "GB")
    scale = 1e3 if unit == "kB" else (1e6 if unit == "MB" else 1e9)
    more.append(("file", f"{size / scale:.1f} {unit}"))
    return _lines(lines, more)


def _blocks(f: Any, read: Any, name: str, size: int = 1 << 20) -> Any:
    """A column of every row, a block of rows at a time."""
    for start in range(0, f.row_count, size):
        yield np.atleast_1d(read(name, rows=slice(start, min(f.row_count, start + size))))


def cmd_info(args: argparse.Namespace) -> int:
    """--json: {"file", "format", "kind", "type", "addons", "row_count", "file_bytes",
    "metadata": {...}, "parameters": [{name, role, units, dtype, lower?, upper?,
    run_group?, range?}], "arrays": [{name, role, units, dtype, length, lower?,
    upper?, range?}], "labels": [{name, role, categories, counts?}], each with
    "unreadable", the reason, in place of its range or counts where it cannot be read,
    "scalars": [{name, ...describe}], "constants": [...], "mesh"?: {kind, per,
    coordinate_units, axes, precision, nodes?, cells?, support_id?, node_fields,
    cell_fields, mesh_labels}, "models": [{id, type, inputs, repr?}],
    "notes": {key: value}, "private_records": [name]}

    For a gamut/2 file: {"file", "format", "format_version" ("3.0" or "3.1"),
    "kind" ("study", "prediction" or "model contract"), "validated" (false for a partial
    check of a version 3.1 study or prediction),
    "file_id", "revision", "parent_revision", "version_id", "row_count",
    "ancestor_version_ids"?, "ancestor_row_counts"?, "added_version_ids"?,
    "computed_from_version_id"?, "derived_from_version_ids"?, "trained_on_version_ids"?,
    "file_bytes", "metadata": {marking?, title?, license?, references?, source?, note?,
    generalisation_group?}, "supports": [{name, kind, units, dimensions, sites,
    cells, instances?, group?, frame?, coordinates?}], "axes": [{name, kind, units, length}],
    "frames": [{name, parent?, origin?, axes?: {x?, y?, z?}, cylindrical_axis?}],
    "quantities": [{name, units, dtype, support, dimensions: [{role, name,
    extent}], value?, role?, lower?, upper?, run_group?, relation?,
    component?: {vector?, frame?, axis}, reference_values?: {word: name}, round_bits?}],
    "row_labels": [{name, role, categories, without_rows?}],
    "mesh_labels": [{name, support, dimension, categories}], "correspondences": [{name,
    from_support, to_support, pairs}], "notes": {key: value}, "operations"?: [{name, type, inputs,
    results, repr?}], "attribution"?: {model, query, operations}}. An object
    with a long name has "long_name", one that is described "description". A null
    stands for something the file does not declare. `value` is a constant's.
    For a group, "without_rows" lists all categories that no row uses.
    A model contract has "operations", a prediction "attribution". Its model
    and query each have file_id, revision and, when recorded, version_id. This is a
    summary. It omits an operation's numbers, and gives counts or
    extents in place of axis positions and other stored arrays."""
    # Read with the notice caught, so the marking is shown in the output, as
    # the core composes it, and not again on stderr. --json carries it as data.
    # Identification opens a gamut/1 file too, and its notice comes only once.
    shown: list[str] = []
    if not args.json:
        set_marking_notice(lambda path, text: shown.append(text))
    opener = _exchange_opener(args.file)
    if opener is not None:
        with opener(args.file) as opened:
            doc = _exchange_summary(args.file, opened)
            text = "" if args.json else _exchange_human(doc, opened)
        _emit(args, doc, text)
        return 0
    try:
        doc = _summary(args.file)
        text = ""
        if not args.json:
            with open_file(args.file) as study:
                text = "\n".join([_human(doc, study)] + shown)
    except GamutError:
        raise
    except (KeyError, ValueError, TypeError, IndexError, AttributeError) as e:
        # A damaged file: an attribute info reads is absent or malformed. The file's fault.
        raise GamutError("", f"{args.file}: an attribute info reads is absent or malformed ({e!r}); "
                             "gamut validate says what the file breaks", args.file) from None
    _emit(args, doc, text)
    return 0


# --- validate -------------------------------------------------------------------------


def cmd_validate(args: argparse.Namespace) -> int:
    """--json: {"file", "ok", "errors", "warnings", "findings": [{rule, severity,
    path, message}]}. A file identified as gamut/2 adds "format" and has at most
    one finding: its reader checks the whole file and stops at the first error.
    "format" is absent when the file cannot be identified."""
    # Identification reads a gamut/1 file's marking, which validate never shows.
    set_marking_notice(False)
    try:
        opener = _exchange_opener(args.file)
    except exchange.ExchangeError as e:
        return _exchange_validated(args, Finding(e.rule, "error", e.path, e.message), identified=False)
    r = validate(args.file)
    if opener is not None:
        return _exchange_validated(args, next(iter(r.findings), None))
    doc = {"file": args.file, "ok": r.ok, "errors": len(r.errors), "warnings": len(r.warnings),
           "findings": [f.__dict__ for f in r.findings]}
    head = (f"{_counted(len(r.errors), 'error') if r.errors else 'no errors'}, "
            f"{_counted(len(r.warnings), 'warning') if r.warnings else 'no warnings'}")
    lines = [head] + [f"  {f.rule} {f.path or '(file)'}: {f.message}" for f in r.findings]
    _emit(args, doc, "\n".join(lines))
    return 0 if r.ok else 1


def cmd_repack(args: argparse.Namespace) -> int:
    """--json: {"file", "output", "bytes"}, the size of the new file."""
    try:
        note = exchange.repack(args.file, args.output, complete=tuple(args.complete),
                               for_reader=args.for_reader, compression=args.compression)
    except exchange.ExchangeError as e:
        if not args.json:
            print(f"gamut: {_refusal(e)}", file=sys.stderr)
        else:
            _emit(args, {"problems": [{"rule": exchange.safe(e.rule), "path": exchange.safe(e.path),
                                       "message": safe_message(e.message)}]}, "")
        return 1
    if note:
        print(f"gamut: {safe_message(note)}", file=sys.stderr)
    doc = {"file": args.file, "output": args.output, "bytes": os.path.getsize(args.output)}
    _emit(args, doc, f"wrote {_text(args.output)}, {doc['bytes']:,} bytes")
    return 0


# --- build and append ----------------------------------------------------------------------


_KNOWN_KEYS = {"writer", "title", "license", "references", "source", "portion_marking", "mesh",
               "parameters", "arrays", "labels", "scalars", "fields", "mesh_labels", "constants",
               "runs", "generalisation_group"}


# JSON has no form for Python's `bool` as a label's declaration.
_YES_NO = ("declare a true or false value as a label with two categories: "
           "{\"categories\": [\"false\", \"true\"]}")


def _json_kind(value: Any) -> str:
    return {dict: "an object", list: "a list", str: "text", bool: "true or false",
            type(None): "null"}.get(type(value), "a number")


def _check_document(doc: dict, base: str, appending: bool) -> list[tuple[str, str]]:
    """Every problem a document has, before anything is written."""
    problems: list[tuple[str, str]] = []
    for key in doc:
        if key not in _KNOWN_KEYS:
            problems.append((key, f"is not a key of a build document; keys are "
                                  f"{', '.join(sorted(_KNOWN_KEYS))}"))
    if not appending and not doc.get("writer"):
        problems.append(("writer", "name the program writing the file"))
    # Each section's JSON type first: the checks below read inside them.
    shapes = {"parameters": dict, "arrays": dict, "labels": dict, "scalars": dict, "fields": dict,
              "mesh_labels": dict, "constants": dict, "mesh": dict, "runs": str, "writer": str,
              "title": str, "license": str, "references": str, "source": str,
              "portion_marking": str, "generalisation_group": str}
    wrong = {k for k, kind in shapes.items() if doc.get(k) is not None and not isinstance(doc[k], kind)}
    for key in sorted(wrong):
        problems.append((key, f"is {_json_kind(doc[key])}; it is " +
                              ("an object of names" if shapes[key] is dict else "text")))
    for group in ("parameters", "arrays", "scalars", "fields"):
        if group in wrong:
            continue
        for name, spec in (doc.get(group) or {}).items():
            if not isinstance(spec, (str, dict)):
                problems.append((f"{group}.{name}", f"is {_json_kind(spec)}; give its units, "
                                                     "or an object with \"units\""))
                continue
            units = spec if isinstance(spec, str) else (spec or {}).get("units")
            if not units:
                problems.append((f"{group}.{name}.units", "units are required (e.g. Pa, m s-1, 1)"))
            elif not _lib.units_valid(units):
                problems.append((f"{group}.{name}.units",
                                 f"\"{units}\" does not parse; use UDUNITS form such as m s-1"))
            if isinstance(spec, dict):
                for key in ("dtype", "precision"):
                    if spec.get(key) in ("bool", "boolean"):
                        problems.append((f"{group}.{name}.{key}", f"is not a type of number; {_YES_NO}"))
            if group == "arrays":
                length = spec.get("length") if isinstance(spec, dict) else None
                if isinstance(length, bool) or not isinstance(length, int) or length < 1:
                    problems.append((f"arrays.{name}.length", "is the number of values per run, "
                                                              "a whole number of at least 1"))
    for group, kind in (("parameters", "parameter"), ("arrays", "array"), ("labels", "label"), ("scalars", "scalar"),
                        ("fields", "field"), ("mesh_labels", "mesh label")):
        for name, spec in (doc.get(group) or {}).items() if group not in wrong else ():
            for word in spec if isinstance(spec, dict) else ():
                if word not in _WORDS[kind]:
                    meant = _MEANT.get((kind, word))
                    # Gamut 3.0 left it out without a word, so a document that has one goes on.
                    print(f"warning: {group}.{name}.{word} is no word of a {kind}, so it has no effect; " + (
                        f"its type is its \"{meant}\"" if meant else f"it has {', '.join(_WORDS[kind])}"), file=sys.stderr)
    silent = [name for group in ("parameters", "arrays") if group not in wrong and not appending
              for name, spec in (doc.get(group) or {}).items() if not (isinstance(spec, dict) and "role" in spec)]
    if silent:
        print(_text(f"note: {', '.join(silent)}: no role is given, so it is \"design\", for what is built. Give \"role\": \"condition\" "
                    "to what is set for the run otherwise, such as a speed or a mesh size"), file=sys.stderr)
    for name, spec in (doc.get("labels") or {}).items() if "labels" not in wrong else ():
        role = spec.get("role") if isinstance(spec, dict) else spec
        if isinstance(role, bool) or role in ("bool", "boolean"):
            problems.append((f"labels.{name}", f"{json.dumps(role)} is not a role; {_YES_NO}"))
    if "constants" not in wrong:
        for name, value in (doc.get("constants") or {}).items():
            if not (isinstance(value, list) and len(value) == 2 and isinstance(value[1], str)):
                problems.append((f"constants.{name}", "is [number, units]"))
    mesh = doc.get("mesh") if "mesh" not in wrong else None
    if mesh:
        words = ("kind", "per", "units", "axes", "precision", "file")
        for k in mesh:
            if k not in words:
                print(f"warning: mesh.{k} is no word of the mesh, so it has no effect; it has {', '.join(words)}", file=sys.stderr)
        for k in ("kind", "per", "units", "file"):
            if mesh.get(k) is not None and not isinstance(mesh[k], str):
                problems.append((f"mesh.{k}", f"is {_json_kind(mesh[k])}; it is text"))
        axes = mesh.get("axes")
        if axes is not None and (isinstance(axes, bool) or not isinstance(axes, int)):
            problems.append(("mesh.axes", f"is {_json_kind(axes)}; it is 1, 2 or 3"))
        for k in ("kind", "per", "units"):
            if not appending and k not in mesh:
                problems.append((f"mesh.{k}", "is required"))
        if isinstance(mesh.get("file"), str) and mesh["file"] and \
                not os.path.exists(os.path.join(base, mesh["file"])):
            problems.append(("mesh.file", f"{mesh['file']} does not exist next to the document"))
    runs = doc.get("runs")
    if "runs" in wrong:
        pass
    elif not runs:
        problems.append(("runs", "name the CSV holding one line per run"))
    elif not os.path.exists(os.path.join(base, runs)):
        problems.append(("runs", f"{runs} does not exist next to the document"))
    return problems


def _checked(doc: dict, base: str, appending: bool) -> list[tuple[str, str]]:
    """_check_document, whose own reading of an odd document is the document's problem."""
    try:
        return _check_document(doc, base, appending)
    except Exception as e:
        return [("document", _what_failed(e))]


def _read_text(path: str) -> str:
    """The text of a document or a table: UTF-8, or UTF-16 with a byte order
    mark, as `>` in Windows PowerShell writes it."""
    with open(path, "rb") as fh:
        raw = fh.read()
    utf16 = raw.startswith((codecs.BOM_UTF16_LE, codecs.BOM_UTF16_BE))
    return raw.decode("utf-16" if utf16 else "utf-8-sig")


def _csv_lines(path: str) -> list[tuple[int, list[str]]]:
    """A CSV's lines but the blank ones, each with the number it has in an editor."""
    lines, number = [], 1
    reader = csv.reader(io.StringIO(_read_text(path), newline=""))
    for cells in reader:
        if cells:
            lines.append((number, cells))
        number = reader.line_num + 1
    return lines


def _repeated(names: list[str]) -> list[str]:
    return [name for name, n in Counter(names).items() if n > 1]


def _whole(text: str) -> bool:
    return re.fullmatch(r"\s*[+-]?[0-9]+\s*", text) is not None


def _beyond(text: str) -> bool:
    """Whether this number is one that float64 holds only as infinity, which
    `inf` itself gives on purpose."""
    try:
        return "inf" not in text.lower() and math.isinf(float(text))
    except ValueError:
        return False


def _shortened(text: str) -> str:
    text = text.strip()
    return text if len(text) <= 40 else f"{text[:20]}... ({len(text)} characters)"


def _float(text: str, rounded: bool = False) -> float:
    """A cell as a float64. An integer no float64 equals is refused, as the
    core refuses it from an array (E4), unless it is `rounded` anyway (float32)."""
    if _beyond(text):
        raise ValueError(f"E4: {_shortened(text)} is outside float64's range")
    try:
        value = float("_" if "_" in text else text)               # Python alone reads 1_000
        exact = rounded or not _whole(text) or (np.isfinite(value) and int(value) == int(text))
    except ValueError:
        raise ValueError(f"\"{text}\" is not a number") from None
    if not exact:
        raise ValueError(f"E4: {text.strip()} is not exact as a float64, which holds every integer "
                         "only to 2^53; give the rounded value with a decimal point if it is meant")
    return value


# What a column of the runs' CSV holds, by name: "node", "cell" or "array" (a
# .npy per run), "label", "int64", "float32" or "float64".
_Kinds = dict[str, str]


def _document_kinds(doc: dict) -> _Kinds:
    def given(spec: Any, key: str, default: str) -> str:
        return (spec.get(key) if isinstance(spec, dict) else None) or default

    kinds = {n: given(s, "dtype", "float64") for n, s in (doc.get("parameters") or {}).items()}
    kinds.update({n: "label" for n in doc.get("labels") or {}})
    kinds.update({n: "array" for n in doc.get("arrays") or {}})
    kinds.update({n: given(s, "precision", "float64") for n, s in (doc.get("scalars") or {}).items()})
    kinds.update({n: given(s, "at", "node") for n, s in (doc.get("fields") or {}).items()})
    return kinds


def _file_kinds(f: Any) -> _Kinds:
    kinds = {n: f._attributes(n).get("dtype", "float64") for g in ("parameters", "scalars")
             for n in f.names(g)}
    for group, kind in (("labels", "label"), ("arrays", "array"), ("node_fields", "node"),
                        ("cell_fields", "cell")):
        kinds.update({n: kind for n in f.names(group)})
    return kinds


def _read_runs(doc: dict, base: str, kinds: _Kinds,
               problems: list[tuple[str, str]], file: str | None) -> tuple[list[int], dict, dict, list, list]:
    path = os.path.join(base, doc["runs"])
    try:
        rows = _csv_lines(path)
    except UnicodeDecodeError:
        problems.append(("runs", f"{doc['runs']} is not UTF-8 text; save it as UTF-8"))
        return [], {}, {}, [], []
    (first, header), rows = (rows[0], rows[1:]) if rows else ((1, []), [])
    twice = _repeated(header)
    if twice:
        problems.extend((f"runs line {first}", f"the column \"{key}\" is given twice") for key in twice)
        return [], {}, {}, [], []
    unknown = {key for key in header if kinds.get(key) is None and key not in ("points", "cells")}
    csv_dir = os.path.dirname(path)
    columns: dict[str, list] = {}
    fields: dict[str, list] = {}
    points: list = []
    cells: list = []
    for i, row in rows:
        if len(row) != len(header):
            problems.append((f"runs line {i}", "has more cells than the header" if len(row) > len(header)
                                               else "has fewer cells than the header"))
            continue
        for key, value in zip(header, row):
            if key in unknown:
                continue
            where = f"runs line {i}, column {key}"
            kind = kinds.get(key)
            if kind in ("node", "cell", "array"):
                if not value:
                    problems.append((where, "names no file; a run without this result needs a file of NaN"
                                            if kind != "array" else "names no file"))
                    continue
                f = os.path.join(csv_dir, value)
                if not os.path.exists(f):
                    problems.append((where, f"{value} does not exist"))
                    continue
                fields.setdefault(key, []).append(np.load(f))
            elif kind is None and key == "points":
                points.append(np.load(os.path.join(csv_dir, value)) if value else None)
            elif kind is None and key == "cells":
                if value:
                    z = np.load(os.path.join(csv_dir, value))
                    cells.append((z["types"], z["offsets"], z["connectivity"]))
                else:
                    cells.append(None)
            elif kind == "label":
                columns.setdefault(key, []).append(value)
            elif kind == "int64":
                if not _whole(value):
                    problems.append((where, f"\"{value}\" is not a whole number, and {key} is int64 (E4)"))
                elif not -2**63 <= int(value) < 2**63:
                    problems.append((where, f"{value} is outside int64's range (E4)"))
                else:
                    columns.setdefault(key, []).append(int(value))
            else:
                try:
                    columns.setdefault(key, []).append(
                        np.nan if value == "" else _float(value, rounded=kind == "float32"))
                except ValueError as e:
                    problems.append((where, str(e)))
    for key in header:
        if key in unknown:
            problems.append((f"runs column {key}",
                             (f"{file} has no column of this name" if file else "the document does not declare it") +
                             ("; `gamut get` writes this column of row numbers; leave it out" if key == "row" else
                              "; leave it out" if file else "")))
    return [i for i, _ in rows], columns, fields, points, cells


def _check_sites(lines: list[int], columns: dict, fields: dict, points: list, cells: list,
                 kinds: _Kinds, group: str | None, stored: Any) -> list[tuple[str, str]]:
    """A changing mesh's fields go to the core end to end, which can check only
    their total: each run's are counted against its own mesh here. `stored`
    gives the counts of a member the file already has."""
    members = columns.get(group, []) if group else list(range(len(points)))
    sizes = {member: {"node": len(p), "cell": len(c[0]) if c else 0}
             for member, p, c in zip(members, points, cells or [None] * len(points)) if p is not None}
    problems = []
    for name, values in fields.items():
        at = kinds[name]
        for i, member, v in zip(lines, members, values):
            size = sizes.get(member) or stored(member)      # None: no geometry, which the core refuses
            if size and v.size != size[at]:
                problems.append((f"runs line {i}, column {name}",
                                 f"holds {_counted(v.size, 'value')}, and this run's mesh has "
                                 f"{_counted(size[at], at)}"))
    return problems


def _check_lengths(lines: list[int], given: dict) -> list[tuple[str, str]]:
    """Every run's file of an array, or of a field on a shared mesh, holds as
    many values; which one does not is said here."""
    problems = []
    for name, values in given.items():
        most = Counter(v.size for v in values).most_common(1)
        problems.extend((f"runs line {i}, column {name}",
                         f"holds {_counted(v.size, 'value')}, and the other runs' files hold {most[0][0]}")
                        for i, v in zip(lines, values) if v.size != most[0][0])
    return problems


def _rows(doc: dict, base: str, kinds: _Kinds, mesh_kind: str, per: str | None,
          stored: Any = lambda member: None, file: str | None = None) -> tuple:
    """A document's runs, read whole: (n, columns, fields, points, cells).
    An array's .npy files, one a run, are one column of runs x length. `file`
    names the study the runs are appended to."""
    problems: list[tuple[str, str]] = []
    lines, columns, field_values, points, cells = _read_runs(doc, base, kinds, problems, file)
    if problems:
        raise Problems(problems)
    problems = _check_lengths(lines, {k: v for k, v in field_values.items()
                                      if kinds[k] == "array" or mesh_kind != "changing"})
    if problems:
        raise Problems(problems)
    for k in [k for k in field_values if kinds[k] == "array"]:
        columns[k] = np.stack([np.ravel(v) for v in field_values.pop(k)])
    n = len(next(iter(columns.values()))) if columns else 0
    if mesh_kind == "changing":
        group = per[6:] if per and per.startswith("group:") else None
        problems = _check_sites(lines, columns, field_values, points, cells, kinds, group, stored)
        if problems:
            raise Problems(problems)
    stacked = {k: np.stack([np.ravel(a) for a in v]) if mesh_kind != "changing" else np.concatenate([a.ravel() for a in v])
               for k, v in field_values.items()}
    return n, columns, stacked, points or None, cells or None


def cmd_build(args: argparse.Namespace) -> int:
    """--json: {"wrote": FILE, "rows": n}"""
    if args.example:
        print(json.dumps(EXAMPLE, indent=1))
        print(EXAMPLE_NOTES, file=sys.stderr)
        return 0
    if not args.document or not args.output:
        raise _Usage("", "gamut build DOC.json -o FILE (or gamut build --example)")
    _usable_output(args.output)
    doc = _document(args.document)
    base = os.path.dirname(os.path.abspath(args.document))
    problems = _checked(doc, base, appending=False)
    if problems:
        return _report_problems(args, problems)
    mesh = doc.get("mesh") or {}
    study = None
    try:
        study = create(args.output, writer=doc["writer"], parameters=doc.get("parameters"),
                       arrays=doc.get("arrays"), labels=doc.get("labels"), scalars=doc.get("scalars"),
                       fields=doc.get("fields"), mesh_labels=doc.get("mesh_labels"),
                       constants={k: tuple(v) for k, v in (doc.get("constants") or {}).items()},
                       mesh=mesh.get("kind"), per=mesh.get("per"),
                       coordinates={"units": mesh["units"], "axes": int(mesh.get("axes", 3)),
                                    "precision": mesh.get("precision")}
                       if mesh else None,
                       title=doc.get("title"), license=doc.get("license"),
                       references=doc.get("references"), source=doc.get("source"),
                       portion_marking=doc.get("portion_marking"),
                       generalisation_group=doc.get("generalisation_group"))
        if mesh.get("kind") == "shared":
            z = np.load(os.path.join(base, mesh["file"]))
            cells = (z["types"], z["offsets"], z["connectivity"]) if "types" in z else None
            labels = {k: z[k] for k in (doc.get("mesh_labels") or {})}
            if mesh["per"] == "fixed":
                study.set_mesh(z["points"], cells, labels)
            else:
                if "n_nodes" not in z:
                    raise Problems([("mesh.file", f"{mesh['file']} holds no n_nodes, the number of nodes "
                                                  "of a mesh whose points come with the runs")])
                study.set_mesh(cells=cells, labels=labels, n_nodes=int(z["n_nodes"]))
        n, columns, stacked, points, cells = _rows(doc, base, _document_kinds(doc),
                                                   mesh.get("kind") or "", mesh.get("per"))
        study.add_runs(columns, fields=stacked, points=points, cells=cells)
        study.close()
    except Problems as e:
        return _report_problems(args, e.problems)
    except GamutError:
        raise
    except KeyboardInterrupt as e:                # also one raised with the file complete
        vars(e).pop("__notes__", None)            # the runs add_runs says were added go with the file
        if study is not None:
            study._abandon(remove=True)
            with contextlib.suppress(OSError):
                os.remove(args.output)
        raise
    except Exception as e:      # anything wrong in the document or a file it names: the document's
        return _report_problems(args, [("document", _what_failed(e))])
    finally:
        if study is not None:
            study._abandon(remove=True)
    _emit(args, {"wrote": args.output, "rows": n},
          f"wrote {args.output}: {_counted(n, 'run')}")
    return 0


def _differences(doc: dict, base: str, f: Any) -> list[tuple[str, str]]:
    """Every declaration an appended document gives that is not the file's. What
    may differ between appended files (bounds, rounding, the texts that
    describe a file) may differ here, and a label's table grows."""
    problems: list[tuple[str, str]] = []
    name_of = os.path.basename(f.path)

    def shown(x: Any) -> str:
        return f"\"{x}\"" if isinstance(x, str) else str(x)

    def differ(key: str, given: Any, stored: Any) -> None:
        has = f"has {shown(stored)}" if stored not in (None, "") else "declares none"
        units = key.endswith("units")
        problems.append((key, f"is {shown(given)}, and {name_of} {has}; " +
                         ("convert the values, which are stored in the file's units, or spell the same "
                          "units as the file does" if units else
                          "append adds runs under the file's own declarations")))

    def absent(key: str, what: str) -> None:
        problems.append((key, f"{name_of} has no {what} of this name; append adds runs, not "
                              "declarations"))

    results = ("units", "at", "precision", "of", "statistic", "q", "method", "with_respect_to",
               "axis", "vector")
    sections = {
        "parameters": ("parameter", ("parameters",), "units", ("units", "role", "dtype", "run_group")),
        "arrays": ("array", ("arrays",), "units", ("units", "role", "dtype", "length")),
        "labels": ("label", ("labels",), "role", ("role",)),
        "scalars": ("scalar", ("scalars",), "units", results),
        "fields": ("field", ("node_fields", "cell_fields"), "units", results),
        "mesh_labels": ("mesh label", ("node_labels", "cell_labels"), "at", ("at",)),
    }
    stored_as = {"at": "location", "precision": "dtype"}
    for section, (what, groups, plain, keys) in sections.items():
        names = {n for g in groups for n in f.names(g)}
        for name, spec in (doc.get(section) or {}).items():
            if name not in names:
                absent(f"{section}.{name}", what)
                continue
            spec, stored = spec if isinstance(spec, dict) else {plain: spec}, f._attributes(name)
            for key in keys:
                given, has = spec.get(key), stored.get(stored_as.get(key, key))
                if given is None:
                    continue
                same = float(has) == given if key in ("q", "length") and has is not None \
                    else (has or "") == given
                if not same:
                    differ(f"{section}.{name}.{key}", given, has)
    for name, (value, units) in (doc.get("constants") or {}).items():
        if name not in f.names("constants"):
            absent(f"constants.{name}", "constant")
            continue
        stored = f._attributes(name)
        if units != stored["units"]:
            differ(f"constants.{name}.units", units, stored["units"])
        has = f.get_constant(name)
        given = float(np.float32(value)) if stored.get("dtype") == "float32" else value
        if not (given == has or (given != given and has != has)):
            differ(f"constants.{name}", value, has)
    if doc.get("generalisation_group") is not None:
        has = f._attributes().get("generalisation_group")
        if doc["generalisation_group"] != has:
            differ("generalisation_group", doc["generalisation_group"], has)
    mesh = doc.get("mesh")
    if mesh:
        file, at = f._attributes(), f._attributes("coordinates") if f._mesh_kind else {}
        for key, has in (("kind", f._mesh_kind), ("per", file.get("per")), ("units", at.get("units")),
                         ("axes", int(at["axes"]) if "axes" in at else None)):
            if mesh.get(key) is not None and mesh[key] != has:
                differ(f"mesh.{key}", mesh[key], has)
    for name, spec in (doc.get("mesh_labels") or {}).items():
        entries = _lib.texts(spec.get("categories") or []) if isinstance(spec, dict) else None
        if entries and name in f.names("node_labels") + f.names("cell_labels"):
            table = f.categories(name) if f._attributes(name).get("category") else []
            only = [x for x in entries if x not in table]
            if only:                                       # a mesh label's table does not grow
                differ(f"mesh_labels.{name}.categories", ", ".join(map(str, only)), ", ".join(table))
    # The mesh itself, once what describes it agrees.
    if not problems and mesh and mesh.get("file") and f._mesh_kind == "shared":
        problems = _mesh_differences(doc, os.path.join(base, mesh["file"]), f)
    return problems


def _mesh_differences(doc: dict, path: str, f: Any) -> list[tuple[str, str]]:
    """How the mesh file of an appended document is not the file's one mesh."""
    file, z = doc["mesh"]["file"], np.load(path)
    other = []
    if f._per == "fixed":
        stored = f.get_points()
        if "points" not in z or not np.array_equal(z["points"].astype(stored.dtype), stored):
            other.append("points")
    elif "n_nodes" in z and f.row_count and int(z["n_nodes"]) != f.get_points(row=0).shape[0]:
        other.append("n_nodes")
    cells = f.get_cells()
    if "types" not in z:
        other += ["cells"] if cells[0].size else []
    elif not all(np.array_equal(z[k], has) for k, has in
                 zip(("types", "offsets", "connectivity"), cells)):
        other.append("cells")
    for name, spec in (doc.get("mesh_labels") or {}).items():
        stored = f.get_mesh_label(name)
        given = z[name] if name in z else None
        entries = _lib.texts(spec.get("categories") or []) if isinstance(spec, dict) else None
        if given is not None and entries:                  # codes compare by the names they stand for
            table = f.categories(name)
            codes = {code: table.index(entry) for code, entry in enumerate(entries)}
            given = np.array([codes.get(code, -1) for code in np.ravel(given).tolist()])
        if given is None or not np.array_equal(given, stored):
            other.append(name)
    return [("mesh.file", f"{file} is not the mesh of {os.path.basename(f.path)}: its "
                          f"{', '.join(other)} differ; runs on another mesh belong in another "
                          "study")] if other else []


@contextlib.contextmanager
def _interruptible(args: argparse.Namespace) -> Iterator[None]:
    """Lets Ctrl-C end the command at once, as SIGTERM does, while it appends:
    the file is then as it was. Python would raise the interrupt after the
    core had finished, from a command whose runs were added. A script's
    background job, which ignores Ctrl-C, still does. A program that calls
    `main` itself is not the command, and is interrupted as Python does it."""
    if not args.is_the_program or signal.getsignal(signal.SIGINT) is not signal.default_int_handler or \
            threading.current_thread() is not threading.main_thread():
        yield
        return
    signal.signal(signal.SIGINT, signal.SIG_DFL)
    try:
        yield
    finally:
        signal.signal(signal.SIGINT, signal.default_int_handler)


def _is_study(path: str) -> bool:
    """Whether a source of `append` is a study file rather than a document: by
    the bytes an HDF5 file starts with, whatever its name, or by its name when
    it does not start with them, so a damaged study is not called bad JSON."""
    if path.lower().endswith(".gamut"):
        return True
    if not os.path.isfile(path):                  # a pipe is read once, by _document
        return False
    try:
        with open(path, "rb") as fh:
            return fh.read(8) == b"\x89HDF\r\n\x1a\n"
    except OSError:                               # _document says why
        return False


def cmd_append(args: argparse.Namespace) -> int:
    """--json: {"appended": FILE, "rows": n}, with "remarks" for gamut/2"""
    sources = args.document
    if os.name == "nt":                           # whose shells leave wildcards to the program
        sources = [f for given in sources
                   for f in ([given] if os.path.exists(given) else sorted(glob.glob(given)) or [given])]
    if len(sources) > 1 and not all(map(_is_study, sources)):
        raise _Usage("", "several sources are study files; a JSON document is "
                         "appended on its own")
    args.document = sources[0]
    exchange_file = _exchange_opener(args.file) is not None
    if _is_study(args.document):
        def about(k: int) -> str:
            # With several sources, a message names the one it is about, as the core's do.
            return f'source {k + 1} of {len(sources)}, "{sources[k]}": ' if len(sources) > 1 else ""
        for k, source in enumerate(sources):
            if os.path.exists(source) and os.path.exists(args.file) and \
                    os.path.samefile(source, args.file):
                raise _Usage("", about(k) + "the source and the destination are one file")
        empty = 0
        if not exchange_file:
            with open_file(args.file) as f:
                _rows_kept(f, "appending")
            for k, source in enumerate(sources):
                try:
                    if _exchange_opener(source) is not None:
                        raise GamutError("E1", f"{source} is gamut/2. A gamut/1 study takes only gamut/1 files")
                    with open_file(source) as f:
                        _rows_kept(f, "appending")
                        empty += not f.row_count
                except GamutError as e:
                    if not about(k):
                        raise
                    error = _Usage if isinstance(e, _Usage) else GamutError
                    raise error(e.rule, about(k) + e.message, e.path) from None
        try:
            # Every row of the other files, in one session: all of them or none.
            with _interruptible(args):
                remarks = [] if args.json and exchange_file else None
                n = gamut_append(args.file, sources if len(sources) > 1 else args.document,
                                 marking=args.marking, marking_from=args.marking_from,
                                 fill_missing_results=args.fill_missing_results, strict=args.strict, remarks=remarks)
        except GamutError as e:
            # A refusal to combine valid studies is a usage error.
            if e.rule and e.rule not in ("R1", "R2", "R3", "R4", "R7", "P7"):
                raise
            message = e.message
            if e.rule == "R2" and e.path == "marking":
                selector = "source" if len(sources) == 1 else "source:N with N starting at 1"
                message += f" (--marking TEXT, --marking-from destination or --marking-from {selector})"
            elif e.rule == "R3" and message.endswith("choose to fill missing results"):
                message += " (--fill-missing-results)"
            raise _Usage(e.rule, message, e.path) from None
        origin = args.document if len(sources) == 1 else _counted(len(sources), "file") + (
            f" ({empty} without runs)" if empty else "")      # a job that stopped early leaves such a file
        result = {"appended": args.file, "rows": n}
        if remarks is not None:
            result["remarks"] = remarks
        _emit(args, result,
              f"appended {_counted(n, 'run')} from {origin} to {args.file}")
        return 0
    if exchange_file:
        raise _Usage("", "gamut/2 append takes study files. A JSON document is for gamut/1 only")
    if args.fill_missing_results:
        raise _Usage("", "--fill-missing-results takes gamut/2 studies")
    if args.strict:
        raise _Usage("", "--strict takes gamut/2 studies")
    if args.marking_from is not None:
        raise _Usage("", "--marking-from takes gamut/2 studies. For a JSON document use --marking")
    doc = _document(args.document)
    base = os.path.dirname(os.path.abspath(args.document))
    problems = _checked(doc, base, appending=True)
    if problems:
        return _report_problems(args, problems)
    # Everything is read and checked before the file is opened to add runs,
    # which changes its bytes: the runs whole, then the marking's checks,
    # made by the core on the file open to read (E27, or a stated marking's).
    before = None
    try:
        with open_file(args.file) as f:
            _rows_kept(f, "appending")
            problems = _differences(doc, base, f)
            if problems:
                raise Problems(problems)

            @functools.cache
            def stored(member: Any) -> dict[str, int] | None:
                """The sites of a group member the file's runs already have."""
                group = f._per[6:]
                table = f.categories(group) if group and f._per.startswith("group:") else []
                rows = np.flatnonzero(f.get_label_codes(group) == table.index(member)) \
                    if member in table and f.row_count else []
                return {"node": len(f.get_points(row=int(rows[0]))),
                        "cell": len(f.get_cells(row=int(rows[0]))[0])} if len(rows) else None

            n, columns, arrays, points, cells = _rows(doc, base, _file_kinds(f), f._mesh_kind,
                                                      f._per, stored, os.path.basename(args.file))
            before = f.row_count
            about = f.describe()
            left = [k for k in ("title", "license", "references", "source") if doc.get(k) and doc[k] != getattr(about, k)]
            unsaid = about.source if not doc.get("source") else None
            try:
                _lib.call("gamut_check_marking", f._handle(), _lib.b(doc.get("portion_marking")),
                          _lib.b(args.marking))
            except GamutError as e:     # a --marking the file cannot carry: the argument's
                if e.rule == "E27":
                    raise
                raise _Usage(e.rule, e.message, e.path) from None
        try:
            appending = open_file(args.file, mode="a")
        except GamutError as e:
            # A valid destination it cannot write (no rule): the command's, as an output is.
            if e.rule:
                raise
            raise _Usage("", e.message, e.path) from None
        with _interruptible(args), appending as study:
            study.add_runs(columns, fields=arrays, points=points, cells=cells)
            if args.marking is not None:            # re-marked last, once the runs are in
                _lib.call("gamut_set_attribute", study._handle(), b"portion_marking",
                          _lib.b(args.marking))
    except Problems as e:
        return _report_problems(args, e.problems)
    except GamutError:
        raise
    except KeyboardInterrupt as e:                # in a program that calls `main`, once the core has finished
        vars(e).pop("__notes__", None)            # add_runs's own, given before the file was closed
        with contextlib.suppress(GamutError), open_file(args.file) as f:
            if before is not None and f.row_count > before:
                e.add_note(f"{n} rows were already added to {args.file}; do not append them again")
        raise
    except Exception as e:      # as for build: the document's
        return _report_problems(args, [("document", _what_failed(e))])
    if left:
        print(_text(f"note: of the document these are not in {args.file}, which has its own or none: {', '.join(left)}"), file=sys.stderr)
    if unsaid:
        print(_text(f"note: the document has no source, and its runs now stand under that of {args.file}, \"{unsaid}\""), file=sys.stderr)
    _emit(args, {"appended": args.file, "rows": n},
          f"appended {_counted(n, 'run')} to {args.file}")
    return 0


def _problems_json(problems: list[tuple[str, str, str]]) -> str:
    """Every failure's one shape under --json: {"problems": [{"rule", "path", "message"}]}."""
    return json.dumps({"problems": [{"rule": r, "path": k, "message": m} for r, k, m in problems]},
                      indent=1)


def _what_failed(e: Exception) -> str:
    """An exception from reading a document or a file it names, as one line."""
    if isinstance(e, OSError) and e.filename:
        return f"{e.filename}: {e.strerror}"
    return f"{type(e).__name__}: {e}" if str(e) else type(e).__name__


def _report_problems(args: argparse.Namespace, problems: list[tuple[str, str]]) -> int:
    """A document's problems, each with its key: exit status 1."""
    if args.json:
        print(_problems_json([("", k, m) for k, m in problems]))
    else:
        print(_text(f"{_counted(len(problems), 'problem')}:\n" + "\n".join(f"  {k}: {m}" for k, m in problems)),
              file=sys.stderr)
    return 1


# --- get -------------------------------------------------------------------------------------


class _Usage(GamutError):
    """A command used wrongly: exit status 2."""


class _Beyond(str):
    """The text of a number in a document that float64 holds only as infinity."""


def _document(path: str) -> Any:
    """A build or append document, parsed; one that cannot be read or does not
    parse is a document with errors (exit 1), as a data file that cannot be is."""
    twice: list[str] = []
    beyond: list[str] = []

    def once(pairs: list[tuple[str, Any]]) -> dict:
        twice.extend(_repeated([k for k, _ in pairs]))
        beyond.extend(f"{k} is {_shortened(x)}" for k, v in pairs
                      for x in (v if isinstance(v, list) else [v]) if isinstance(x, _Beyond))
        return dict(pairs)

    def number(kind: type) -> Callable[[str], Any]:
        return lambda text: _Beyond(text) if _beyond(text) else kind(text)

    try:
        doc = json.loads(_read_text(path), object_pairs_hook=once, parse_float=number(float),
                         parse_int=number(int))
    except OSError as e:
        raise GamutError("", f"cannot read {path}: {e.strerror}", path) from None
    except RecursionError:
        raise GamutError("", f"{path} nests deeper than a document is read", path) from None
    except ValueError as e:                    # JSON and UTF-8 errors, and numbers too long
        if not isinstance(e, (json.JSONDecodeError, UnicodeDecodeError)):
            raise GamutError("", f"{path} is not a JSON document that can be read: {e}", path) from None
        where = f" at line {e.lineno}, column {e.colno}" if isinstance(e, json.JSONDecodeError) else ""
        raise GamutError("", f"{path} is not JSON{where}: {getattr(e, 'msg', e)}", path) from None
    if twice:                           # JSON keeps the last of two without a word
        raise GamutError("", f"{path} gives {', '.join(repr(k) for k in twice)} twice in one object; "
                              "keep one", path)
    if beyond:
        raise GamutError("E4", f"{path}: {', '.join(beyond)}, outside float64's range", path)
    if not isinstance(doc, dict):
        raise GamutError("", f"{path} holds {type(doc).__name__}, not a JSON object of keys "
                              "(gamut build --example shows one)", path)
    return doc


def _check_rows(f: Any, rows: Any) -> None:
    """--rows checked by the core as every read checks it, by the shape of the
    rows it names: nothing is read."""
    try:
        sel = _lib.Selection(rows, "rows")
        sel.resolve(f.row_count)
        shape, rank = (ctypes.c_int64 * 4)(), ctypes.c_int()
        _lib.call("gamut_shape", f._handle(), _lib.b("row"), sel.pointer(),
                  _lib.Selection(None, "sites").pointer(), ctypes.byref(rank), shape, len(shape))
    except GamutError as e:
        if e.rule:          # the file itself is at fault (exit 1), not the positions
            raise
        raise _Usage(e.rule, f"--rows: {e.message}") from None


def _positions(f: Any, rows: Any) -> np.ndarray:
    """The positions --rows names, checked, and sized by the selection, never by
    the file."""
    if rows is None:
        return np.arange(f.row_count)
    _check_rows(f, rows)
    if isinstance(rows, slice):
        return np.arange(*rows.indices(f.row_count))
    return np.asarray(rows, dtype=np.int64)


def _rows_arg(text: str | None) -> Any:
    if text is None:
        return None
    try:
        if ":" in text:
            a, b = text.split(":", 1)
            return slice(int(a) if a else None, int(b) if b else None)
        return [int(x) for x in text.split(",")]
    except ValueError:
        raise _Usage("", f"--rows takes positions (3 or 0,2,5) or a range (0:10), not "
                              f"{text!r}") from None


def _get_study(args: argparse.Namespace) -> int:
    """get -o NAME.gamut: the selected rows as a smaller study file, every name
    kept (gamut.extract). --json: {"wrote": OUT, "rows": n}"""
    if args.names or args.zone is not None:
        raise _Usage("", "a smaller study file keeps every name and every node; give no "
                          "names and no --zone")
    _usable_output(args.output)                     # the output first, before any reading
    with open_file(args.file) as f:
        _rows_kept(f, "a smaller study file")
        positions = _positions(f, _rows_arg(args.rows))
        if args.where is not None:
            positions = np.intersect1d(_select(f, args.where), positions)
    try:
        # Not there before: _usable_output saw to it.
        with _removed_if_stopped(args, args.output, at_once=True):
            _while_signals_come(args, lambda: gamut_extract(args.file, args.output,
                                                            np.asarray(positions, dtype=np.int64)))
    except KeyboardInterrupt:                     # it was not there before
        with contextlib.suppress(OSError):
            os.remove(args.output)
        raise
    _emit(args, {"wrote": args.output, "rows": int(len(positions))},
          f"wrote {_counted(len(positions), 'run')} to {args.output}")
    _note_if_empty(args, len(positions))
    return 0


def _note_if_empty(args: argparse.Namespace, rows: int) -> None:
    """Says why an output holds no runs; under --json its "rows" says so."""
    if args.where is not None and not rows and not args.json:
        among = "" if args.rows is None else f" among the rows {args.rows}"
        print(_text(f"note: no run{among} meets the condition {args.where}"), file=sys.stderr)


def _rows_kept(f: Any, what: str) -> None:
    """A model file holds a model, not rows: asking it for rows is the command's mistake."""
    if f.kind == "model":
        raise _Usage("", f"{f.path} is a model file, with no rows; {what} takes data files")


def _usable_output(path: str) -> None:
    """A .gamut output the command can create: a new name it may make, which is
    tried (and removed) so a folder, a permission or a name the system refuses
    is the argument's (exit 2) before any work."""
    if os.path.exists(path):
        raise _Usage("", f"{path} exists; a .gamut output is never replaced")
    try:
        os.close(os.open(path, os.O_CREAT | os.O_EXCL | os.O_WRONLY))
    except OSError as e:
        raise _Usage("", f"cannot create {path}: {e.strerror}") from None
    os.remove(path)


def _select(f: Any, where: str) -> np.ndarray:
    """--where, whose mistakes are the argument's (exit 2), a name its label's
    table lacks among them; another refusal with a rule is the file's (exit 1)."""
    try:
        return f.select(where)
    except GamutError as e:
        if e.rule and not (e.rule == "E9" and e.message.startswith("where:")):
            raise
        raise _Usage(e.rule, e.message, e.path) from None


def _savez(path: str, arrays: dict[str, np.ndarray]) -> None:
    """Write by name, even when a name is a keyword of np.savez."""
    import zipfile
    with zipfile.ZipFile(path, "w", zipfile.ZIP_STORED, allowZip64=True) as z:
        for name, value in arrays.items():
            with z.open(name + ".npy", "w", force_zip64=True) as fh:
                np.lib.format.write_array(fh, np.asanyarray(value), allow_pickle=False)


def _exchange_rows(f: OpenStudy, args: argparse.Namespace) -> tuple[Any, np.ndarray]:
    """Positions for the read and exact IDs for the output, in the same order."""
    if args.row_ids is not None:
        try:
            fields = args.row_ids.split(",")
            if not all(_whole(x) for x in fields):
                raise ValueError
            ids = np.array([int(x) for x in fields], dtype=np.int64)
        except (ValueError, OverflowError):
            raise _Usage("", f"--row-ids takes int64 IDs separated by commas, not {args.row_ids!r}") from None
        positions, _ = f._chosen_rows(None, ids)
        return positions, ids

    rows = _rows_arg(args.rows)
    ids = f.row_ids
    if rows is None:
        return None, ids
    if isinstance(rows, slice):
        rows = np.arange(*rows.indices(len(ids)), dtype=np.int64)
    elif rows[0] < 0 or any(a >= b for a, b in zip(rows, rows[1:])):
        raise _Usage("", "--rows takes increasing positions counted from 0")
    elif rows[-1] >= len(ids):
        raise _Usage("", f"--rows: no row at position {rows[-1]} among {len(ids)} rows")
    return rows, ids[rows]


def _gather_exchange(args: argparse.Namespace, ext: str) -> tuple[dict[str, np.ndarray], dict[str, str],
                                                                  np.ndarray, set[str]]:
    """Read named values of a gamut/2 study or prediction through the shared study reader."""
    if args.where is not None or args.zone is not None:
        raise _Usage("", "--where and --zone take gamut/1 files; choose gamut/2 runs with --rows or --row-ids")
    with exchange.open_study(args.file) as study, OpenStudy(study) as f:
        rows, ids = _exchange_rows(f, args)
        read = f.reasons if args.reasons else f.values
        meshes = set(f.names("meshes"))
        mesh_labels = set(f.names("mesh_labels")) if ext == ".csv" else set()
        data: dict[str, np.ndarray] = {}
        units: dict[str, str] = {}
        for name in args.names:
            if name == "row":
                if args.reasons:
                    raise _Usage("", "row IDs have no missing values; name what to read reasons for. "
                                     "CSV and .npz already include the row IDs")
                data[name], units[name] = ids, ""
                continue
            desc = f.describe(name)
            if name in meshes:
                if args.reasons and desc.get("positions"):
                    raise _Usage("", f"use the position vector {desc.positions} for the reasons of {name}")
                if not args.reasons or desc.get("varies") != "mesh":
                    raise _Usage("", f"{name} is a mesh. Give a field on it, or a changing mesh with --reasons")
            elif ext == ".csv" and (name in mesh_labels or not desc.get("at")):
                # An axis can have as many positions as there are runs.
                raise _Usage("", f"{name} has no row dimension; write it to .npy or .npz")
            data[name] = np.asarray(read(name, rows=rows))
            units[name] = "" if args.reasons else desc.get("units", "")
    return data, units, ids, set()


def _gather(args: argparse.Namespace) -> tuple[dict[str, np.ndarray], dict[str, str], np.ndarray,
                                               set[str]]:
    """The arrays `gamut get` writes, their units, the row ids and the names
    that belong to the mesh, all read before any output exists."""
    with open_file(args.file) as f:
        rows = _rows_arg(args.rows)
        if rows is not None:
            _check_rows(f, rows)
        if args.where is not None:
            chosen = _select(f, args.where)
            if rows is not None:
                chosen = np.intersect1d(chosen, _positions(f, rows))
            rows = chosen
        sites = None
        if args.zone is not None:
            label, eq, value = args.zone.partition("=")
            if not eq or not label or not value:
                raise _Usage("", f"--zone takes LABEL=NAME, not {args.zone!r}")
            d = f._attributes(label)
            if f.type == "changing":
                # Each row of a changing mesh has its own mesh labels.
                chosen_rows = _positions(f, rows)
                if len(np.atleast_1d(chosen_rows)) != 1:
                    raise GamutError("", "--zone on a changing mesh reads one row; give it "
                                          "with --rows N")
                codes = f.get_mesh_label(label, row=int(np.atleast_1d(chosen_rows)[0]))
            else:
                codes = f.get_mesh_label(label)
            table = _lib.strings_out("gamut_table", f._handle(), _lib.b(d["category"])) \
                if d.get("category") else None
            if table is not None and value not in table:
                raise _Usage("", f"--zone: {value!r} is not a name in {label}'s table "
                                 f"({', '.join(table)})")
            if table is not None:
                want = table.index(value)
            else:
                try:
                    want = int(value, 10)
                except ValueError:
                    raise _Usage("", f"--zone: {label} has no table, so give a code, not "
                                     f"{value!r}") from None
            sites = np.flatnonzero(codes == want)
        data: dict[str, np.ndarray] = {}
        units: dict[str, str] = {}
        fields = set(f.names("node_fields") + f.names("cell_fields"))
        labels = set(f.names("labels"))
        params = set(f.names("parameters"))
        arrays = set(f.names("arrays"))
        zone_at = f._attributes(args.zone.partition("=")[0]).get("location") if args.zone else None
        on_mesh = {n for n in args.names if n not in fields | labels | params | arrays | {"row"} and
                   f._attributes(n).get("kind") in ("coordinates", "mesh_label")}
        for name in args.names:
            at = "node" if name == "coordinates" else f._attributes(name).get("location") \
                if name in fields | on_mesh else None
            if zone_at and at and at != zone_at:
                raise GamutError("", f"the zone {args.zone} marks {zone_at}s and {name} is at "
                                      f"{at}s; choose a zone at {at}s")
            if name in fields:
                arr = f.get_field(name, rows=rows, **{f"{at}s": sites})
                # A changing mesh's one row comes back as its sites: one row of them.
                data[name] = arr.reshape(1, -1) if f.type == "changing" and arr.ndim == 1 else arr
            elif name in labels:
                data[name] = f.get_label(name, rows=rows)
            elif name in params:
                data[name] = f.get_parameter(name, rows=rows)
            elif name in arrays:
                if args.zone:
                    raise GamutError("", f"--zone selects nodes or cells, and {name} is an array, "
                                          "whose values have no place on the mesh")
                data[name] = np.atleast_2d(f.get_array(name, rows=rows))
            elif name == "row":
                data[name] = f.get_row_ids(rows)
            elif name in on_mesh:
                data[name] = f._get(name, rows, sites, dtype=f._result_dtype(name))
            elif f._attributes(name).get("dtype") == "int64":           # a constant, kept exactly
                data[name] = np.asarray(f.get_constant(name))
            else:
                data[name] = f.get_scalar(name, rows=rows)
            units[name] = f._attributes(name).get("units", "") if name != "row" else ""
        ids = f.get_row_ids(rows)
    return data, units, ids, on_mesh


def _write(path: str, ext: str, data: dict[str, np.ndarray], ids: np.ndarray) -> None:
    """One output: a CSV line per row, one array (.npy), or every array by name (.npz)."""
    if ext == ".csv":
        with open(path, "w", newline="", encoding="utf-8") as fh:
            w = csv.writer(fh)
            if any(v.ndim > 1 for v in data.values()):
                (name, arr), = data.items()
                w.writerow(["row"] + [f"{name}[{j}]" for j in range(arr.shape[1])])
                for i, r in enumerate(arr):
                    w.writerow([int(ids[i])] + [repr(float(x)) if arr.dtype.kind == "f" else str(x)
                                                for x in r])
            else:
                w.writerow(["row"] + list(data))
                for i in range(len(ids)):
                    w.writerow([int(ids[i])] + [str(v[i]) for v in data.values()])
    elif ext == ".npy":
        with open(path, "wb") as fh:              # given a path, NumPy would add .npy to it
            np.save(fh, next(iter(data.values())))
    else:
        _savez(path, {"row": ids, **data})


@contextlib.contextmanager
def _removed_if_stopped(args: argparse.Namespace, path: str, at_once: bool = False) -> Iterator[None]:
    """Removes an unfinished output when SIGTERM ends the command, as at a
    job's time limit; Python would end without tidying up. `at_once`: Ctrl-C
    does the same, for a thread of the core's (`_while_signals_come`) that an
    interrupt raised here would leave at work while Python ends around it."""
    if not args.is_the_program or signal.getsignal(signal.SIGTERM) is not signal.SIG_DFL or \
            threading.current_thread() is not threading.main_thread():
        yield
        return

    def stop(number: int, _frame: Any) -> None:
        with contextlib.suppress(OSError):
            os.remove(path)
        signal.signal(number, signal.SIG_DFL)     # ended by the signal, as whoever sent it expects
        os.kill(os.getpid(), number)

    def interrupted(_number: int, _frame: Any) -> None:
        try:
            print("interrupted", file=sys.stderr, flush=True)
        finally:                                  # last, for the thread may only now have made the file
            with contextlib.suppress(OSError):
                os.remove(path)
            os._exit(130)

    at_once = at_once and os.name != "nt" and signal.getsignal(signal.SIGINT) is signal.default_int_handler
    signal.signal(signal.SIGTERM, stop)
    if at_once:
        signal.signal(signal.SIGINT, interrupted)
    try:
        yield
    finally:
        if at_once:
            signal.signal(signal.SIGINT, signal.default_int_handler)
        signal.signal(signal.SIGTERM, signal.SIG_DFL)


def _while_signals_come(args: argparse.Namespace, work: Callable[[], None]) -> None:
    """Runs a long call of the core in a thread, inside `_removed_if_stopped`.
    Python acts on a signal only between its own steps, so a call made here
    would end first, and a job that is killed soon after SIGTERM would leave
    part of a file."""
    if not args.is_the_program or os.name == "nt" or threading.current_thread() is not threading.main_thread():
        work()
        return
    failed: list[BaseException] = []
    ended = threading.Event()

    def run() -> None:
        try:
            work()
        except BaseException as e:                # raised again below
            failed.append(e)
        finally:
            ended.set()

    threading.Thread(target=run, daemon=True).start()
    while not ended.wait(0.1):
        pass
    if failed:
        raise failed[0]


def _mode(path: str) -> int:
    """The permissions an output has: those of the file it replaces, or a new file's."""
    try:
        return os.stat(path).st_mode & 0o777
    except FileNotFoundError:
        mask = os.umask(0)
        os.umask(mask)
        return 0o666 & ~mask


def _replace(tmp: str, target: str, out: str) -> None:
    """Moves a finished output into place. Windows neither moves nor replaces a
    file another program has open: one that only looks at it, as a virus
    scanner does, is given a few seconds, as the core gives it."""
    for _ in range(50):
        try:
            return os.replace(tmp, target)
        except PermissionError:
            if os.name != "nt" or os.path.isdir(target) or \
                    os.path.exists(target) and not os.access(target, os.W_OK):
                raise
        time.sleep(0.1)
    raise _Usage("", f"{out} is open in another program, so it was not written; close it there and "
                     "try again", out)


def cmd_get(args: argparse.Namespace) -> int:
    """--json: {"wrote": OUT, "names": [...], "rows": n, "shape": {name: [...]},
    "units": {name: units}}. With --reasons the report adds "reasons": true."""
    out = args.output
    ext = os.path.splitext(out)[1].lower()
    opener = _exchange_opener(args.file)
    if opener is exchange.open_contract:
        raise _Usage("", f"{args.file} is a model contract, with no rows; give a study or prediction")
    if opener is None and (args.row_ids is not None or args.reasons):
        # None also defers to this reader for a missing file or an invalid gamut/1 header.
        with open_file(args.file):
            if args.row_ids is not None:
                raise _Usage("", "--row-ids takes gamut/2 files; choose gamut/1 runs with --rows")
            raise _Usage("", "--reasons takes gamut/2 files; gamut/1 stores no reasons")
    if ext == ".gamut":
        if opener is not None:
            raise _Usage("", "a smaller study file takes gamut/1 only; write gamut/2 values to .csv, .npy or .npz")
        return _get_study(args)
    if not args.names:
        if opener is not None:
            raise _Usage("", "name what to write; gamut info shows the names")
        raise _Usage("", "name what to write (or write a smaller study file: -o NAME.gamut)")
    try:
        data, units, ids, on_mesh = _gather(args) if opener is None else _gather_exchange(args, ext)
    except GamutError as e:
        # A refusal without a rule is the arguments' (exit 2); one with a rule the file's.
        if e.rule or isinstance(e, _Usage):
            raise
        raise _Usage("", e.message, e.path) from None
    if ext in (".npy", ".npz") and not out.endswith(ext):
        out += ext                                # the name NumPy writes, whatever case was given
    if ext in (".csv", ".npy", ".npz") and os.path.exists(out):
        if not args.force:
            raise _Usage("", f"{out} exists; give --force to replace it")   # as .gamut is never replaced
        if os.path.samefile(out, args.file):
            raise _Usage("", f"{out} is the input file; choose another output")
    # The output's shape is checked before it is created.
    if ext not in (".csv", ".npy", ".npz"):
        if opener is not None:
            raise _Usage("", f"for gamut/2, OUT ends in .csv, .npy or .npz (got {ext or 'nothing'})")
        raise _Usage("", "OUT ends in .csv, .npy or .npz, or in .gamut for a smaller study file "
                         f"(got {ext or 'nothing'})")
    # The first column of a CSV already carries the row IDs.
    write = data
    if opener is not None and ext == ".csv" and "row" in data:
        write = {k: v for k, v in data.items() if k != "row"}
    if ext == ".csv" and len(write) != 1 and any(v.ndim > 1 for v in write.values()):
        name = next(k for k, v in write.items() if v.ndim > 1)
        raise _Usage("", f"{name} has many values per row, a column each, so it goes to CSV alone; "
                         "write each name to a CSV of its own, or all to one .npz")
    if ext == ".csv" and any(v.ndim == 0 for v in data.values()):
        name = next(k for k, v in data.items() if v.ndim == 0)
        raise _Usage("", f"{name} is a constant, one value, and a CSV has a line per row; "
                         "write it to .npz or .npy")
    if ext == ".npy" and len(data) != 1:
        raise _Usage("", "a .npy holds one array; use .npz for several")
    if ext == ".npz":
        # Some NumPy readers look up the ZIP member before the array name.
        for name in ("row", *data):
            if name + ".npy" in data:
                raise _Usage("", f"NumPy can confuse {name}.npy with {name} in the same archive. "
                                 f"Write {name}.npy to a separate .npy file")
    for name, v in data.items():
        if ext == ".csv" and v.ndim > 2:
            raise _Usage("", f"{name} has {v.ndim} axes, more than a CSV's rows and columns; "
                             "write it to .npz or .npy")
        # Chosen rows of a mesh label come as rows x sites, each line a row's.
        if ext == ".csv" and name in on_mesh and not (name != "coordinates" and v.ndim == 2 and
                                                      len(v) == len(ids)):
            raise _Usage("", f"{name} belongs to the mesh, not one per row as a CSV line is; "
                             "write it to .npz or .npy")
    # Written beside the output and moved into place, so a failure leaves
    # the output as it was.
    target = os.path.realpath(out)                # a link stays one
    tmp = ""
    try:
        # A name no program that looks for *.csv takes, and a person knows.
        fd, tmp = tempfile.mkstemp(dir=os.path.dirname(target), prefix=f".{os.path.basename(target)[:40]}.",
                                   suffix=".part")
        with _removed_if_stopped(args, tmp):
            os.close(fd)
            _write(tmp, ext, write, ids)
            if os.name != "nt":                   # mkstemp's own mode shuts out every other user
                with contextlib.suppress(OSError):    # a mount that keeps no modes
                    os.chmod(tmp, _mode(target))
            _replace(tmp, target, out)
    except OSError as e:
        # NumPy says only how many values it could write where the disk is full.
        why = e.strerror or f"not written whole, no space left on the device? ({e})"
        raise OSError(e.errno, why, out) from None    # not the file beside it
    finally:
        if os.path.exists(tmp):
            os.remove(tmp)
    doc = {"wrote": out, "names": list(data), "rows": int(len(ids)),
           "shape": {k: list(v.shape) for k, v in data.items()}, "units": units}
    if args.reasons:
        doc["reasons"] = True
    _emit(args, doc, f"wrote {out}: " + ", ".join(
        f"{k} {'x'.join(map(str, v.shape))} [{'reasons' if args.reasons else units[k]}]" for k, v in data.items()))
    _note_if_empty(args, len(ids))
    return 0


# --- entry ------------------------------------------------------------------------------------


class _RowSelection(argparse.Action):
    def __call__(self, parser: Any, namespace: argparse.Namespace, values: Any, option_string: Any = None) -> None:
        if getattr(namespace, self.dest, None) is not None:
            raise _Usage("", f"give {option_string} once, with a comma-separated list")
        setattr(namespace, self.dest, values)


class _Parser(argparse.ArgumentParser):
    """argparse's mistakes reported as every failure is, JSON under --json."""

    wants_json = False

    def error(self, message: str) -> None:  # type: ignore[override]
        if _Parser.wants_json:
            raise _Usage("", message)
        super().error(message)

    def parse_args(self, args: Any = None, namespace: Any = None) -> Any:
        """argparse takes the names of a list only where they stand together,
        and before Python 3.13 none after an option; it leaves the others
        over. They are names all the same."""
        parsed, rest = self.parse_known_args(args, namespace)
        if rest and getattr(parsed, "command", "") == "get" and not any(x.startswith("-") for x in rest):
            parsed.names, rest = [*parsed.names, *rest], []
        if rest:
            self.error(f"unrecognized arguments: {' '.join(rest)}")
        return parsed


def main(argv: list[str] | None = None) -> int:
    given = sys.argv[1:] if argv is None else argv
    _Parser.wants_json = "--json" in given
    parser = _Parser(prog="gamut", description=__doc__.split("\n\n")[0])
    from . import __version__, FORMAT
    parser.add_argument("--version", action="version",
                        version=f"gamut {__version__} (reads and writes {FORMAT} and {exchange.FORMAT})")
    parser.add_argument("--no-marking-notice", action="store_true",
                        help="do not print a marked file's portion marking on stderr when it opens")
    sub = parser.add_subparsers(dest="command", required=True)
    as_json = "print one JSON document in place of the text"
    readable = "a gamut/1 data or model file, or a gamut/2 study, prediction or model contract"
    p = sub.add_parser("info", help="describe a file", description=(
        "Summarize a file without running a model. For a gamut/2 study or prediction of version 3.1, "
        "check declarations and the data needed for the summary, including group codes. "
        "Use gamut validate to check every value."))
    p.add_argument("file", help=readable)
    p.add_argument("--json", action="store_true", help=as_json)
    p.set_defaults(func=cmd_info)
    checks = "report gamut/1 findings or the first error in a gamut/2 file"
    p = sub.add_parser("validate", help=checks, description=f"Check a file and {checks}.")
    p.add_argument("file", help=readable)
    p.add_argument("--json", action="store_true", help=as_json)
    p.set_defaults(func=cmd_validate)
    p = sub.add_parser("build", help="build a gamut/1 file from a JSON document")
    p.add_argument("document", nargs="?",
                   help="the JSON document declaring the file and naming its runs' CSV")
    p.add_argument("-o", "--output", help="the study file to write (.gamut), which must not exist")
    p.add_argument("--example", action="store_true", help="print a filled-in document")
    p.add_argument("--json", action="store_true", help=as_json)
    p.set_defaults(func=cmd_build)
    p = sub.add_parser("append", help="add runs to a file, from a JSON document or every row "
                                      "of other study files, all of them or none")
    p.add_argument("file", help="the study to extend. A gamut/2 study keeps every row ID, "
                                "so give each job distinct IDs")
    p.add_argument("document", nargs="+", metavar="SOURCE",
                   help="one or more studies of the same format, or a JSON document for gamut/1")
    p.add_argument("--fill-missing-results", action="store_true",
                   help="fill absent gamut/2 floating-point result columns with NaN (unspecified)")
    p.add_argument("--strict", action="store_true",
                   help="stop before replacing a gamut/2 study if a comparison needs your attention")
    p.add_argument("--marking", help="the portion marking for the combined study")
    p.add_argument("--marking-from", help="take the gamut/2 marking from destination, source for "
                                          "one source, or source:N counting sources from 1")
    p.add_argument("--json", action="store_true", help=as_json)
    p.set_defaults(func=cmd_append)
    p = sub.add_parser("get", help="write selected data to a file", description=(
        "Write values from a study or prediction. A missing floating-point value is NaN. For gamut/2, "
        "use --reasons to see why. Read a field on a changing mesh one row at a time. "
        "Use gamut info to find names and gamut validate to check every value."))
    p.add_argument("file", help="a gamut/1 or gamut/2 study, or a gamut/2 prediction")
    p.add_argument("names", nargs="*", help="what to write; none for a smaller study file")
    p.add_argument("--where", help='gamut/1: the runs that meet a condition: "status == converged"')
    which = p.add_mutually_exclusive_group()
    which.add_argument("--rows", action=_RowSelection, help="positions from 0: a:b or increasing i,j,k")
    which.add_argument("--row-ids", action=_RowSelection, metavar="IDS",
                       help="gamut/2: row IDs in the given order, e.g. 31,7")
    p.add_argument("--reasons", action="store_true", help="gamut/2: write reasons in place of values, "
                   "empty where present; use a changing mesh's name for its reasons")
    p.add_argument("--zone", help="gamut/1: LABEL=NAME, the nodes or cells of one zone")
    p.add_argument("-o", "--output", required=True,
                   help="the file to write: .csv, .npy or .npz, or .gamut for a smaller gamut/1 study")
    p.add_argument("--force", action="store_true",
                   help="replace an existing .csv, .npy or .npz output (a .gamut one is never replaced)")
    p.add_argument("--json", action="store_true", help=as_json)
    p.set_defaults(func=cmd_get)
    p = sub.add_parser("repack", help="write a gamut/2 file again as Gamut stores it",
                       description="Check a gamut/2 file and write it again to a new file as Gamut "
                       "stores it: one that netCDF, xarray, h5py or h5repack saved, one of version "
                       "3.0 to compress, or one for a reader that has Gamut 3.0.")
    p.add_argument("file", help="the gamut/2 study or model to read")
    p.add_argument("-o", "--output", required=True, help="the file to write, which must not exist")
    p.add_argument("--complete", action="append", default=[], metavar="NAME",
                   help="an array you know to be wholly written, where the file does not show it")
    p.add_argument("--for-reader", choices=("3.0", "3.1"), help="the version of Gamut to write for")
    p.add_argument("--compression", type=int, choices=range(10), metavar="0-9",
                   help="the gzip level, 4 unless given; 0 for none")
    p.add_argument("--json", action="store_true", help=as_json)
    p.set_defaults(func=cmd_repack)
    shown = _notice._show
    try:
        args = parser.parse_args(given)
        args.is_the_program = argv is None
        if args.no_marking_notice:
            set_marking_notice(False)
        return args.func(args)
    except exchange.ExchangeError as e:      # a gamut/2 file its reader refuses
        if _Parser.wants_json:
            print(_problems_json([(e.rule, e.path, e.message)]))
        else:
            print(f"error: {_refusal(e)}", file=sys.stderr)
        return 1
    except GamutError as e:
        if _Parser.wants_json:
            print(_problems_json([(e.rule, e.path, e.message)]))
        else:
            print(_text(f"error: {e}"), file=sys.stderr)
        # E25 is a valid file this command cannot grow, and E27 rows it may not
        # add as they are: the command's, as a usage error is.
        return 2 if isinstance(e, _Usage) or e.rule in ("E25", "E27") else 1
    except OSError as e:            # a file named that cannot be read or written: which, and why
        where = str(e.filename or "")
        message = f"{where}: {e.strerror}" if where else str(e)
        if _Parser.wants_json:
            print(_problems_json([("", where, message)]))
        else:
            print(_text(f"error: {message}"), file=sys.stderr)
        return 2
    except MemoryError as e:
        message = f"not enough memory ({e})" + ("; choose fewer runs with --rows" if "get" in given[:2] else "")
        print(_problems_json([("", "", message)]) if _Parser.wants_json else f"error: {message}",
              file=sys.stdout if _Parser.wants_json else sys.stderr)
        return 1
    except KeyboardInterrupt as e:                # its notes say when rows were added all the same
        print("; ".join(["interrupted", *getattr(e, "__notes__", ())]), file=sys.stderr)
        return 130
    finally:
        if _notice._show is not shown:
            set_marking_notice(shown)


def vtk_main(argv: list[str] | None = None) -> int:
    """The gamut-vtk command. Without the vtk extra it says what to install."""
    try:
        from .vtk import main as vtk
    except ImportError as e:
        if e.name not in ("pandas", "pyvista", "vtk"):
            raise
        print(f'gamut-vtk needs the vtk extra, without which {e.name} is missing: '
              f'pip install "bijective-gamut[vtk]"', file=sys.stderr)
        return 2
    return vtk(argv)


if __name__ == "__main__":
    sys.exit(main())
