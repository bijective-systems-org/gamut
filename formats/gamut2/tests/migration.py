"""Inspect, lift and restore gamut/1 studies and models with exchange_migrate.

python3 migration.py /abs/path/exchange_migrate /abs/path/libgamut3.dylib [tables|points|cells|models]
"""

import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import h5py
import numpy as np

EXE, LIB = sys.argv[1], sys.argv[2]
os.environ["GAMUT_LIBRARY"] = LIB
sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "python"))
import gamut  # noqa: E402

ROWS = np.array([2**63 - 1, 17], dtype="<i8")    # no larger ID fits, even with gaps
LIFT, DRAG = [-0.0, 1.5], [0.0, -2.25]
WRITER = "tést 100%"
MARKING = "Exämple — équipe A  "                  # trailing spaces are content
NEW_ID = "target-1"
STATUSES = {"preserved", "mapped", "source", "blocked"}
# The version of the targets. A target of version 3.1 has no REFERENCE_LIST,
# which detach_scale needs, so the cases that move a scale run for 3.0.
FOR_READER = os.environ.get("GAMUT_TEST_FOR_READER", "3.1")
RECEIPT = {"source_bytes", "legacy", "target_id", "target_bytes", "copy_bytes"}
FIELD = re.compile(rb"(?:[\x20-\x24\x26-\x7e]|%[0-9A-F]{2})*")


def check(ok, what):
    if not ok:
        raise AssertionError(what)


def make(path, marking=MARKING, drag=DRAG, mutate=None, **options):
    with gamut.create(str(path), writer=WRITER, scalars={"lift": "N", "drag": "N"},
                      portion_marking=marking, **options) as f:
        for lift, d in zip(LIFT, drag):
            f.add_run(dict(lift=lift, drag=d))
    with h5py.File(path, "r+") as f:
        f["row"][...] = ROWS
        if mutate:
            mutate(f)


def stamp(path):
    data = Path(path).read_bytes()
    return [str(len(data)), hashlib.sha256(data).hexdigest()]


def text(value):
    if isinstance(value, np.ndarray):
        check(value.shape == (), f"text attribute of shape {value.shape}")
        value = value[()]
    return bytes(value).decode("utf-8") if isinstance(value, (bytes, np.bytes_)) else str(value)


def bits(dataset):
    return np.asarray(dataset[()], dtype="<f8").view("<u8")


def unescape(field):
    return re.sub(rb"%([0-9A-F]{2})", lambda m: bytes([int(m[1], 16)]), field)


def run(*args):
    # Restoring finds the target's version in the target.
    version = [] if args[0] == "restore" else ["--for-reader", FOR_READER]
    p = subprocess.run([EXE, *version, *map(str, args)], capture_output=True, timeout=30)
    shown = f"{args[0]} exited {p.returncode}; stderr: {p.stderr.decode(errors='replace')}"
    check(p.stdout == b"" or p.stdout.endswith(b"\n"), f"{shown}; unterminated stdout")
    items, receipt = [], {}
    for line in p.stdout.splitlines():
        fields = line.split(b"\t")
        check(all(FIELD.fullmatch(x) for x in fields), f"{shown}; unescaped byte in {line!r}")
        kind = fields[0].decode()
        if kind in STATUSES:
            check(len(fields) == 4, f"{shown}; item {line!r} has {len(fields)} fields")
            items.append((kind, unescape(fields[1]), unescape(fields[2]), unescape(fields[3])))
        else:
            check(kind in RECEIPT and kind not in receipt, f"{shown}; unexpected record {line!r}")
            receipt[kind] = [unescape(x).decode("utf-8") for x in fields[1:]]
    return p.returncode, items, receipt, shown


def succeeds(*args, records):
    rc, items, receipt, shown = run(*args)
    check(rc == 0, shown)
    check(set(receipt) == records, f"{shown}; receipt records {sorted(receipt)}")
    check(not any(s == "blocked" for s, _, _, _ in items), f"{shown}; blocked items {items}")
    return {(p, a): s for s, p, a, _ in items}, receipt


def refused(*args, target=None, code=1, message=None):
    before = stamp(target) if target and target.exists() else None
    rc, items, receipt, shown = run(*args)
    check(rc == code, f"expected exit {code}: {shown}")
    if message is not None:
        check(message in shown, shown)
    check(code != 2 or not receipt, f"{shown}; blocked source printed {sorted(receipt)}")
    if code == 2:   # said on standard error too, since the list often goes to a file
        blocked = sum(s == "blocked" for s, *_ in items)
        check(f": {blocked} item{' is' if blocked == 1 else 's are'} blocked; each line marked "
              "blocked says why" in shown, shown)
    if target:
        check((stamp(target) if target.exists() else None) == before, f"{shown}; {target} touched")
    return {p for s, p, _, _ in items if s == "blocked"}


def inspected(path):
    """The statuses of a blocked source, each item listed once."""
    check(gamut.validate(str(path)).ok, f"{path.name} must pass legacy validation")
    rc, items, receipt, shown = run("inspect", path)
    check(rc == 2 and not receipt, f"expected a blocked source: {shown}")
    keys = [(p, a) for _, p, a, _ in items]
    check(len(keys) == len(set(keys)), f"{shown}; an item is listed twice")
    status = {(p, a): s for s, p, a, _ in items}
    return status, {p for (p, _), s in status.items() if s == "blocked"}


def details(path):
    """Each object's inventory detail, from the inspect command."""
    _, items, _, _ = run("inspect", path)
    return {p: d.decode("utf-8", "replace") for _, p, a, d in items if a == b""}


def warns(detail, rule):
    """The detail reports the gamut/1 warning `rule` exactly once."""
    return detail.count(rule) == 1 and "gamut/1 validation warns" in detail


def public_notes(root):
    original, target, copy = (root / n for n in ("original.gamut", "lifted.nc", "restored.gamut"))
    values = {"marking": "paint  ", "note": "", "serial": 2**53 + 1, "offset": -0.0, "row": 5}
    with gamut.create(str(original), writer=WRITER, portion_marking=MARKING,
                      scalars={"p": "Pa"}) as f:
        for key, value in values.items():
            f.notes[key] = value
        f.add_run({"p": 30.0})
    before = stamp(original)
    status, receipt = succeeds("lift", original, target, NEW_ID,
                               records={"source_bytes", "legacy", "target_bytes", "target_id"})
    check(all(status[(b"/notes", k.encode())] in {"preserved", "mapped"} for k in values),
          "missing note in the inventory")
    with h5py.File(target) as f:
        check(text(f.attrs["marking"]) == MARKING, "the note changed the file marking")
        check(text(f.attrs["gamut_note_marking"]) == "paint  ", "the note lost spaces")
        check("note" not in f.attrs and text(f.attrs["gamut_note_note"]) == "", "empty text")
        check(f.attrs["gamut_note_serial"] == 2**53 + 1, "wide integer lost precision")
        check(np.signbit(f.attrs["gamut_note_offset"]), "zero lost its sign")
    succeeds("restore", original, target, copy, before[1], receipt["target_bytes"][1],
             records={"source_bytes", "legacy", "target_bytes", "target_id", "copy_bytes"})
    with gamut.open(str(copy)) as f:
        check(f.notes == values and np.signbit(f.notes["offset"]), "public notes changed")

    # Even with new receipts, changing either the sign or the kind invalidates the copy.
    for name, new in (("offset", 0.0), ("row", 5.0)):
        changed = root / (name + ".nc")
        shutil.copyfile(target, changed)
        with h5py.File(changed, "r+") as f:
            f.attrs["gamut_note_" + name] = new
        out = root / "mismatch.gamut"
        refused("restore", original, changed, out, before[1], stamp(changed)[1], target=out)
    check(stamp(original) == before, "the source changed")

    # A convenience reader might skip these entries or report a converted scalar.
    for i, value in enumerate((None, "text", np.uint64(7), np.float32(2), np.int32(7),
                               np.array([7, 8], "<i8"), np.array([7], "<i8"),
                               np.asarray(7, ">i8"), np.nan, np.int64(-9223372036854775806))):
        src, out = root / f"source{i}.gamut", root / f"other{i}.nc"
        make(src)
        with h5py.File(src, "r+") as f:
            attrs = f.create_group("notes").attrs
            if value is not None:
                attrs["sample"] = value
        blocked = refused("lift", src, out, NEW_ID, code=2, target=out)
        check(b"/notes" in blocked, f"no refusal at /notes for {value!r}")


def column_checks(d):
    # A warning reaches its own object, even one named like a mesh part.
    # W3 carries a NaN, never an infinity: the column is refused directly
    # and keeps its warning beside the refusal.
    cells = d / "blocked_cells.nc"
    with gamut.create(str(cells), writer=WRITER, scalars={"cells": "N"}) as f:
        f.add_run(dict(cells=float("nan")))
        f.add_run(dict(cells=float("inf")))
    status, blocked = inspected(cells)
    check(blocked == {b"/cells"}, f"cells: blocked {sorted(blocked)}")
    check(not any(p.startswith(b"/mesh") for p, _ in status), "cells: an invented /mesh")
    check(status[(b"/row", b"")] == "preserved", "cells: rows not checked")
    detail = details(cells)[b"/cells"]
    check(warns(detail, "W3") and "X8" in detail, f"cells: detail {detail!r}")

    # Each column is checked whatever else blocks the file, and each
    # refusal names its column.
    def values(f):
        f["row"][1] = -5
        f["drag"][1] = float.fromhex("0x1.ep+122")    # finite netCDF default fill

    for tag, also in (("values", set()), ("attributed", {b"/"})):
        path = d / f"blocked_{tag}.nc"
        make(path, mutate=values)
        if tag == "attributed":
            with h5py.File(path, "r+") as f:
                f.attrs.create("evaluated_from", b"parent", dtype=h5py.string_dtype("utf-8", 6))
        status, blocked = inspected(path)
        check(blocked == {b"/row", b"/drag"} | also, f"{tag}: blocked {sorted(blocked)}")
        check(status[(b"/lift", b"")] == "preserved", f"{tag}: /lift not checked")

    return {"blocked_cells.nc", "blocked_values.nc", "blocked_attributed.nc"}


def external_table(path, old, size, *, custom=False):
    # Dense attributes can exceed the legacy writer's compact header.
    # Use an empty column so no numeric conversion can hide a type mismatch.
    with h5py.File(path, "x", track_order=True) as f:
        def put(obj, name, value):
            data = value.encode("utf-8")
            obj.attrs.create(name, data, dtype=h5py.string_dtype("utf-8", len(data)))

        for key, value in dict(old, portion_marking="X" * size).items():
            put(f, key, value)
        row = f.create_dataset("row", (0,), maxshape=(None,), dtype="<i8", track_order=True)
        row.make_scale("row")
        dtype = h5py.h5t.IEEE_F64LE.copy()
        if custom:
            dtype.set_ebias(1022)
        space = h5py.h5s.create_simple((0,), (h5py.h5s.UNLIMITED,))
        layout = h5py.h5p.create(h5py.h5p.DATASET_CREATE)
        layout.set_chunk((512,))
        lift = h5py.Dataset(h5py.h5d.create(f.id, b"lift", dtype, space, dcpl=layout))
        lift.dims[0].attach_scale(row)
        put(lift, "role", "scalar")
        put(lift, "units", "N")


def storage_limits(old):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        source, target, copy = root / "dense.nc", root / "target.nc", root / "copy.nc"
        external_table(source, old, 65488)
        succeeds("lift", source, target, NEW_ID, records=RECEIPT - {"copy_bytes"})
        succeeds("restore", source, target, copy, stamp(source)[1], stamp(target)[1], records=RECEIPT)
        with h5py.File(copy) as f:
            check(text(f.attrs["portion_marking"]) == "X" * 65488, "truncated marking")
            check(f["lift"].shape == (0,), "empty column changed")
        # The column of the second is of no standard type, so not gamut/1's either.
        for name, size, custom, where in [("large", 65489, False, b"/"),
                                          ("bias", 12, True, b"/lift")]:
            path = root / (name + ".nc")
            external_table(path, old, size, custom=custom)
            check(gamut.validate(str(path)).ok != custom, f"legacy validation of {name}")
            check(where in refused("inspect", path, code=2), name)


def projection_limits(root):
    # All are readable as gamut/1. A scale can hold more than positions.
    for case in ("positions", "categories", "fill"):
        source, target = root / (case + ".gamut"), root / (case + ".nc")
        with gamut.create(str(source), writer=WRITER,
                          parameters={"x": {"units": "m", "lower": 0., "upper": 1.}},
                          arrays={"wall": {"length": 2, "units": "K"}},
                          labels={"run": {"role": "group", "categories": ["a", "b"]}},
                          scalars={"p": "Pa", "low": {"units": "Pa", "statistic": "quantile",
                                                       "of": "p", "q": 0.1}}) as f:
            f.add_run({"x": 0.5, "wall": [290., 295.], "run": "a", "p": 2., "low": 1.})

        with h5py.File(source, "r+") as f:
            if case == "positions":
                f["gamut_wall_d1"][:] = [10., 20.]
                expected = {(b"/gamut_wall_d1", b"")}
            elif case == "categories":
                f["category_run"][:] = [10., 20.]
                expected = {(b"/category_run", b"")}
            else:
                key = "gamut_wall_d1"
                dim = f["wall"].dims[1]
                dim.detach_scale(f[key])
                del f[key]
                scale = f.create_dataset(key, (2,), dtype=">f4", fillvalue=-1., track_order=True)
                scale.make_scale(key)
                dim.attach_scale(scale)
                expected = {(b"/gamut_wall_d1", b"")}

        before = stamp(source)
        status, _ = inspected(source)
        check(all(status.get(k) == "blocked" for k in expected), f"{case}: {status}")
        refused("lift", source, target, NEW_ID, code=2, target=target)
        check(stamp(source) == before, f"{case}: source changed")


def input_table(root, empty):
    src, target, copy = (root / n for n in ("inputs.gamut", "inputs.nc", "copy.gamut"))
    # A source named index_1 takes no axis name from an array.
    # Same-length arrays have no declared relationship to each other.
    with gamut.create(str(src), writer=WRITER, portion_marking=MARKING,
                      title="Essai — deux ", source="station 1", license="Example terms",
                      references="Report 3", parameters={"mach": {"role": "condition", "lower": -0.0,
                                           "upper": 1.0, "units": "1"},
                                  "cycles": {"units": "1", "dtype": "int64"}},
                      arrays={"wall": {"units": "K", "length": 2, "role": "condition",
                                       "lower": 200.0, "upper": 400.0},
                              "plies": {"units": "1", "length": 2, "dtype": "int64"},
                              "single": {"units": "m", "length": 1}},
                      constants={"reference": (12.5, "m2"), "zero": (np.float32(-0.), "m"),
                                 "serial": (2**53 + 1, "1")},
                      scalars={"index_1": "N",
                               "spread": {"units": "N", "statistic": "std", "of": "index_1",
                                          "method": "three repeats"},
                               "low": {"units": "N", "statistic": "quantile", "q": 0.05,
                                       "of": "index_1"},
                               "gradient": {"units": "N", "of": "index_1",
                                            "with_respect_to": "mach"}}) as f:
        if not empty:
            for i in range(2):
                f.add_run(dict(mach=0.4, cycles=2**53 + i, plies=[2**53 + i, 7], single=[-0.0],
                               wall=[280.0, 310.0], index_1=0.125, spread=0.25,
                               low=-0.25, gradient=0.075))
    before = stamp(src)
    _, receipt = succeeds("lift", src, target, NEW_ID,
                          records={"source_bytes", "legacy", "target_bytes", "target_id"})
    with h5py.File(src) as a, h5py.File(target) as b:
        for key in ("title", "source", "license", "references"):
            check(a.attrs[key] == b.attrs[key], f"lost {key}")
        seen = set()
        for name in ("wall", "plies", "single"):
            axis = text(b[name].attrs["gamut_axes"])
            check(axis == name + "_d1" and axis not in seen and axis not in a,
                  "each array names its own axis")
            seen.add(axis)
            check(text(b[axis].attrs["gamut_kind"]) == "index", "invented coordinates")
            check(np.array_equal(b[axis][:], np.arange(a[name].shape[1])), "index order changed")
            check(b[name].dims[1][0].name == "/" + axis, "wrong array dimension")
        for k in ("reference", "zero", "serial"):
            check(b[k].shape == () and text(b[k].attrs["gamut_kind"]) == "constant",
                  "a constant must not gain a row dimension")
            check(a[k].dtype == b[k].dtype and a[k][...].tobytes() == b[k][...].tobytes(),
                  f"changed constant {k}")
        for k, key in [("low", "q"), ("gradient", "with_respect_to"), ("spread", "method"),
                       ("spread", "statistic"), ("spread", "of")]:
            check(a[k].attrs[key] == b[k].attrs["gamut_" + key], f"changed relation {k}")
        check(np.signbit(b["mach"].attrs["gamut_lower"]), "lost negative zero bound")
        check(b["wall"].attrs["gamut_upper"] == 400, "lost upper bound")
        check(text(b["wall"].attrs["gamut_role"]) == "condition", "wrong input role")
        for k in ("cycles", "mach", "wall", "plies", "single", "index_1"):
            check(a[k].shape == b[k].shape and a[k].dtype == b[k].dtype and
                  a[k][:].tobytes() == b[k][:].tobytes(), f"changed {k}")
    succeeds("restore", src, target, copy, before[1], receipt["target_bytes"][1],
             records={"source_bytes", "legacy", "target_bytes", "target_id", "copy_bytes"})
    with gamut.open(str(src)) as a, gamut.open(str(copy)) as b:
        check(a.describe() == b.describe(), "changed file description")
        check(a.related("index_1") == b.related("index_1"), "result relationships changed")
        for k in ("reference", "zero", "serial"):
            check(a.describe(k) == b.describe(k) and a.get_constant(k) == b.get_constant(k),
                  f"changed {k} on restore")
        for k in ("cycles", "mach", "wall", "plies", "single", "index_1"):
            check(a.describe(k) == b.describe(k), f"changed declaration of {k}")
        check(a.get_parameter("cycles").tobytes() == b.get_parameter("cycles").tobytes(),
              "integer parameter changed")
        check(a.get_array("plies").tobytes() == b.get_array("plies").tobytes(),
              "integer array changed")
    for key in ("reference", "low"):
        altered = root / f"different_{key}.nc"
        shutil.copyfile(target, altered)
        with h5py.File(altered, "r+") as f:
            if key == "reference":
                f[key][()] = 12.0
            else:
                f[key].attrs.modify("gamut_q", np.float64(0.1))
        out = root / f"different_{key}.gamut"
        refused("restore", src, altered, out, before[1], stamp(altered)[1], target=out)
    with h5py.File(target, "r+") as f:
        f["mach"].attrs.modify("gamut_lower", np.float64(0.0))
    changed = root / "changed.gamut"
    refused("restore", src, target, changed, before[1], stamp(target)[1], target=changed)
    check(stamp(src) == before, "input table changed")
    if not empty:
        with h5py.File(src, "r+") as f:
            f["index_1"].attrs.modify("coordinates", b"mach cycles")
        status, _ = inspected(src)
        check(status[(b"/index_1", b"coordinates")] == "blocked", "replaced a producer's list")


def grouped_runs(root):
    src, target, copy = (root / n for n in ("runs.gamut", "runs.nc", "copy.gamut"))
    # The two runs are interleaved. Code zero is the test split, not train.
    categories = {"run": ("group", ["b", "a"]), "fold": ("split", ["test", "train"]),
                  "solver": ("categorical", ["slow", "fast", "unused"]),
                  "status": ("status", ["converged", "failed"])}
    with gamut.create(str(src), writer=WRITER, portion_marking=MARKING,
                      labels={name: {"role": role, "categories": table}
                              for name, (role, table) in categories.items()},
                      parameters={"time": {"units": "s", "role": "time", "run_group": "run"}},
                      generalisation_group="run", scalars={"p": "Pa"}) as f:
        f.add_runs({"time": [0., 0., 0.5, 0.4], "run": ["a", "b", "a", "b"],
                    "solver": ["fast", "slow", "fast", "slow"], "status": ["converged"] * 4,
                    "fold": ["train", "test", "train", "test"], "p": [5., 10., 6., 9.]})
    before = stamp(src)
    _, receipt = succeeds("lift", src, target, NEW_ID,
                          records={"source_bytes", "legacy", "target_bytes", "target_id"})
    with h5py.File(src) as a, h5py.File(target) as b:
        check(text(b.attrs["generalisation_group"]) == "run", "lost holdout group")
        check(text(b["time"].attrs["gamut_run_group"]) == "run", "lost time group")
        for name, (role, table) in categories.items():
            v = b[name]
            check(text(v.attrs["gamut_kind"]) == "label", "a code is a label")
            check(text(v.attrs["gamut_role"]) == role, f"wrong role for {name}")
            check(text(v.attrs["gamut_labels"]).split("/") == table, "reordered categories")
            check(v.dtype == a[name].dtype and np.array_equal(v[:], a[name][:]), "changed codes")
    succeeds("restore", src, target, copy, before[1], receipt["target_bytes"][1],
             records={"source_bytes", "legacy", "target_bytes", "target_id", "copy_bytes"})
    with gamut.open(str(src)) as a, gamut.open(str(copy)) as b:
        check(a.describe() == b.describe() and a.describe("time") == b.describe("time"),
              "changed root or time declaration")
        for name in categories:
            check(a.describe(name) == b.describe(name), "changed label declaration")
            check(np.array_equal(a.get_label(name), b.get_label(name)), "changed meaning of a code")
    with h5py.File(target, "r+") as f:
        f["fold"].attrs.modify("gamut_labels", b"train/test")
    changed = root / "changed.gamut"
    refused("restore", src, target, changed, before[1], stamp(target)[1], target=changed)
    check(stamp(src) == before, "grouped source changed")
    unsupported = root / "unsupported.gamut"
    with gamut.create(str(unsupported), writer=WRITER, labels={"kind": "categorical"}) as f:
        f.add_run({"kind": "a/b"})
    if FOR_READER != "3.0":   # a category table holds any name
        kept, back = root / "kept.nc", root / "kept-back.gamut"
        _, receipt = succeeds("lift", unsupported, kept, NEW_ID, records=RECEIPT - {"copy_bytes"})
        succeeds("restore", unsupported, kept, back, stamp(unsupported)[1],
                 receipt["target_bytes"][1], records=RECEIPT)
        with h5py.File(kept, "r") as f, gamut.open(str(back)) as b:
            check(f["gamut_table_kind"][:].tolist() == [b"a/b"], "category table")
            check(b.categories("kind") == ["a/b"], "category restored")
        return
    check(b"/categories/kind" in refused("inspect", unsupported, code=2),
          "slash in one name cannot become two categories")
    detail = details(unsupported)[b"/categories/kind"]
    check("a/b" in detail and "(gamut/2 rule X" in detail, f"no reason given: {detail}")


def observation_warnings(root):
    # One run crosses a split and repeats a time. A value lies outside
    # its declared domain. No selection, repair or clipping on migration.
    src, target, copy = (root / n for n in ("raw.gamut", "raw.nc", "back.gamut"))
    with gamut.create(str(src), writer=WRITER, generalisation_group="run",
                      labels={"run": {"role": "group", "categories": ["a"]},
                              "fold": {"role": "split", "categories": ["train", "test"]}},
                      parameters={"t": {"units": "s", "role": "time", "run_group": "run"},
                                  "x": {"units": "m", "lower": 0., "upper": 1.}},
                      arrays={"counts": {"units": "1", "length": 2, "dtype": "int64",
                                         "lower": 0., "upper": 2**53}},
                      scalars={"response": "N"}) as f:
        f.add_runs({"t": [0., 0.], "x": [0., 2.], "run": ["a", "a"],
                    "counts": [[0, 2**53], [1, 2**53 + 1]],
                    "fold": ["train", "test"], "response": [1., 2.]})

    def warnings(path):
        return sorted((w.rule, w.path, w.message) for w in gamut.validate(str(path)).warnings)

    before = warnings(src)
    check({r for r, _, _ in before} == {"W1", "W4", "W9"}, f"source warnings {before}")
    check({p for r, p, _ in before if r == "W4"} == {"x", "counts"},
          f"missing out-of-domain warning {before}")
    report = details(src)
    for rule, path, _ in before:
        check(warns(report[b"/" + path.encode()], rule), f"missing warning {rule} on {path}")
    _, receipt = succeeds("lift", src, target, NEW_ID, records=RECEIPT - {"copy_bytes"})
    with h5py.File(target) as f:
        check(f["x"][:].tolist() == [0., 2.] and f["t"][:].tolist() == [0., 0.],
              "observations changed")
    succeeds("restore", src, target, copy, stamp(src)[1], receipt["target_bytes"][1], records=RECEIPT)
    check(warnings(copy) == before, "observation warnings changed on restore")
    for path in (target, copy):
        with h5py.File(path) as f:
            check(f["counts"].dtype == np.dtype("int64") and
                  f["counts"][:].tolist() == [[0, 2**53], [1, 2**53 + 1]],
                  "an integer outside the domain was rounded")


def missing_results(root):
    """A gamut/1 result NaN is missing with no cause given: reason code 4.

    A status says nothing about values: a failed row may miss none and a
    converged row may miss one. The status label is carried unchanged; its
    W2 and each result's W3 are noted on their own items, and both come back
    on the restored file with every value byte.
    """
    nan = float("nan")
    labels = {"status": {"role": "status", "categories": ["converged", "failed"]}}
    tables = {"failed": {"status": ["failed", "converged"], "lift": [1.5, -0.0],
                         "drag": [0.25, -0.0]},
              "mixed": {"status": ["converged", "failed", "failed"], "lift": [nan, 1.5, -0.0],
                        "drag": [-0.0, 0.25, nan]}}
    for tag, runs in tables.items():
        src, target, copy = (root / f"{tag}{s}" for s in (".gamut", ".nc", "_copy.gamut"))
        with gamut.create(str(src), writer=WRITER, labels=labels, precision={"drag": "float32"},
                          scalars={"lift": "N", "drag": "N"}) as f:
            f.add_runs(runs)
        masked = {k for k in ("lift", "drag") if np.isnan(runs[k]).any()}
        want = {("W2", "status")} | {("W3", k) for k in masked}
        found = {(w.rule, w.path) for w in gamut.validate(str(src)).warnings}
        check(want <= found, f"{tag}: source warnings {found}")
        status, _ = succeeds("inspect", src, records={"source_bytes", "legacy"})
        detail = details(src)
        for k in ("status", "lift", "drag"):
            check(status[(b"/" + k.encode(), b"")] == "preserved", f"{tag}: {k} not preserved")
        check(warns(detail[b"/status"], "W2"), f"{tag}: status detail {detail[b'/status']!r}")
        for k in ("lift", "drag"):
            d = detail[b"/" + k.encode()]
            check(warns(d, "W3") if k in masked else "W3" not in d, f"{tag}: {k} detail {d!r}")
        before = stamp(src)
        _, receipt = succeeds("lift", src, target, NEW_ID, records=RECEIPT - {"copy_bytes"})
        with h5py.File(src) as a, h5py.File(target) as b:
            check(text(b["status"].attrs["gamut_role"]) == "status" and
                  a["status"].dtype == b["status"].dtype and
                  np.array_equal(a["status"][:], b["status"][:]), f"{tag}: status changed")
            for k in ("lift", "drag"):
                check(a[k].dtype == b[k].dtype and a[k][:].tobytes() == b[k][:].tobytes(),
                      f"{tag}: {k} bytes changed")
                plane = "gamut_reason_" + k
                check((plane in b) == (k in masked), f"{tag}: {plane} presence")
                if k in masked:
                    codes = np.where(np.isnan(a[k][:]), 4, 0).astype("u1")
                    check(np.array_equal(b[plane][:], codes), f"{tag}: {plane} codes")
        succeeds("restore", src, target, copy, before[1], receipt["target_bytes"][1], records=RECEIPT)
        with h5py.File(src) as a, h5py.File(copy) as b:
            for k in ("status", "lift", "drag"):
                check(a[k].dtype == b[k].dtype and a[k][:].tobytes() == b[k][:].tobytes(),
                      f"{tag}: restored {k} changed")
        found = {(w.rule, w.path) for w in gamut.validate(str(copy)).warnings}
        check(want <= found, f"{tag}: restored warnings {found}")
        check(stamp(src) == before, f"{tag}: source changed")

    # Changing only the NaN payload leaves the cause and the missing
    # positions intact. It still changes the source's numeric bytes.
    payload = np.array(0x7ff8000000000123, dtype="u8").view("f8")[()]
    for name, edit in (("payload", lambda f: f["lift"].__setitem__(0, payload)),
                       ("reason", lambda f: f["gamut_reason_lift"].__setitem__(0, 2)),
                       ("code", lambda f: f["gamut_reason_lift"].__setitem__(0, 5)),
                       ("value", lambda f: f["lift"].__setitem__(0, 1.0))):
        tampered = root / f"tampered_{name}.nc"
        shutil.copyfile(target, tampered)
        with h5py.File(tampered, "r+") as f:
            edit(f)
        out = root / f"from_{name}.gamut"
        refused("restore", src, tampered, out, before[1], stamp(tampered)[1], target=out)

    # An input is never missing: gamut/1 validation itself refuses it.
    source = root / "input.gamut"
    with gamut.create(str(source), writer=WRITER, parameters={"mach": {"units": "1"}},
                      scalars={"lift": "N"}) as f:
        f.add_runs({"mach": [0.5, 0.6], "lift": [1.0, nan]})
    with h5py.File(source, "r+") as f:
        f["mach"][1] = nan
    check(b"/mach" in refused("inspect", source, code=2), "a missing input was not refused")


def point_sets(root):
    def write(path, width, n, rows, *, labels=False):
        tags = {"surface": {"at": "node", "categories": ["left", "right", "top"]}} if labels else {}
        with gamut.create(str(path), writer=WRITER, portion_marking=MARKING, mesh="shared",
                          per="fixed", coordinates={"units": "mm", "axes": width},
                          parameters={"alpha": "degree"}, mesh_labels=tags,
                          fields={"cp": {"units": "1", "at": "node"},
                                  "pressure": {"units": "Pa", "at": "node"},
                                  "scatter": {"units": "Pa", "at": "node", "of": "pressure",
                                              "statistic": "std"}},
                          precision={"cp": "float32"}) as s:
            points = np.arange(n * width, dtype="<f8").reshape(n, width)
            points[0, 0] = -0.
            s.set_mesh(points, labels={"surface": np.arange(n) % 2} if labels else {})
            if rows:
                pressure = np.arange(rows * n, dtype="<f8").reshape(rows, n)
                cp = pressure.astype("<f4") / 3
                cp[0, 0] = -0.
                if width == 3:
                    cp[-1, -1] = np.nan
                s.add_runs({"alpha": np.arange(rows, dtype="<f8")},
                           fields={"cp": cp, "pressure": pressure, "scatter": pressure / 4})

    for width, nodes, rows in [(1, 1, 2), (2, 3, 0), (3, 2, 2)]:
        src, target, copy = [root / f"{name}{width}.nc" for name in ("input", "target", "copy")]
        write(src, width, nodes, rows)
        before = stamp(src)
        status, receipt = succeeds("lift", src, target, NEW_ID, records=RECEIPT - {"copy_bytes"})
        check(status[b"/mesh/coordinates", b""] == "preserved", "coordinates")
        check(status[b"/mesh/node_fields/cp", b""] == "preserved", "node field")
        if width == 3:
            check(warns(details(src)[b"/mesh/node_fields/cp"], "W3"), "missing field warning")
        succeeds("restore", src, target, copy, before[1], receipt["target_bytes"][1], records=RECEIPT)
        check(stamp(src) == before, "point set source changed")
        with h5py.File(src) as a, h5py.File(target) as b, h5py.File(copy) as c:
            check(a["mesh"].attrs["support_id"] == c["mesh"].attrs["support_id"], "support ID")
            check(b["mesh"].dtype == "<i8", "site ID type")
            np.testing.assert_equal(b["mesh"][:], np.arange(nodes))
            for field, name in [("coordinates", "gamut_points_mesh"),
                                ("node_fields/cp", "cp"), ("node_fields/pressure", "pressure"),
                                ("node_fields/scatter", "scatter")]:
                original = a["mesh/" + field]
                for mapped in [b[name], c["mesh/" + field]]:
                    check(mapped.shape == original.shape and mapped.dtype == original.dtype, name)
                    check(mapped[...].tobytes() == original[...].tobytes(), name + " bytes")
                    check(mapped.attrs["units"] == original.attrs["units"], name + " units")
                if field != "coordinates":
                    check(b[name].attrs["gamut_support"] == b"mesh", name + " support")
            for attr in ("of", "statistic"):
                old = a["mesh/node_fields/scatter"].attrs[attr]
                check(b["scatter"].attrs["gamut_" + attr] == old, "target relation")
                check(c["mesh/node_fields/scatter"].attrs[attr] == old, "restored relation")
            if width == 3:
                np.testing.assert_equal(b["gamut_reason_cp"][:], [[0, 0], [0, 4]])
        with gamut.open(str(copy)) as f:
            check(f.get_points().shape == (nodes, width), "point shape")
            check(f.get_field("cp").shape == (rows, nodes), "node field shape")

    # A sign change at zero compares equal numerically but changes the
    # stored points. Even a fresh receipt cannot authorize a different study.
    for column, index, value in (("gamut_points_mesh", (0, 0), 0.),
                                 ("gamut_points_mesh", (1, 2), 13.),
                                 ("mesh", 1, 13), ("cp", (0, 1), 13.)):
        altered, out = root / "altered.nc", root / "wrong.gamut"
        shutil.copyfile(target, altered)
        with h5py.File(altered, "r+") as f:
            f[column][index] = value
        refused("restore", src, altered, out, before[1], stamp(altered)[1], target=out)

    # Axis 1 of the points must be a fixed one-dimensional scale. The
    # legacy validator refuses a scalar scale itself (E19), and takes the
    # length of one with more axes from the first.
    for shape, maximum in [((3, 1), None), ((), None), ((3,), (None,))]:
        other, out = root / "scale.nc", root / "unused.nc"
        shutil.copyfile(src, other)
        with h5py.File(other, "r+") as f:
            mesh = f["mesh"]
            dim, axis = mesh["coordinates"].dims[1], mesh["axis"]
            dim.detach_scale(axis)
            del mesh["axis"]
            new = mesh.create_dataset("axis", shape, dtype=">f4", maxshape=maximum,
                                      track_order=True)
            new.make_scale(axis.attrs["NAME"])
            dim.attach_scale(new)
        before = stamp(other)
        if shape:
            check(b"/mesh/axis" in inspected(other)[1], "coordinate dimension changed")
        else:
            errors = gamut.validate(str(other)).errors
            check([(e.rule, e.path) for e in errors] == [("E19", "coordinates")], f"scalar scale: {errors}")
            check(refused("inspect", other, code=2) == {b"/mesh/coordinates"}, "scalar scale inspected")
            check("mesh/axis, which is a scalar" in details(other)[b"/mesh/coordinates"], "scalar scale named")
        refused("lift", other, out, NEW_ID, code=2, target=out)
        check(stamp(other) == before, "dimension changed on refusal")

    for field in ("notes", "coordinates", "category_misc"):
        other, out = root / "name.nc", root / "unused.nc"
        shutil.copyfile(src, other)
        path = "/mesh/node_fields/" + field
        with h5py.File(other, "r+") as f:
            f.move("/mesh/node_fields/cp", path)
        before = stamp(other)
        # gamut/1 itself refuses a field called coordinates (E8).
        blocked = refused("inspect", other, code=2) if field == "coordinates" else inspected(other)[1]
        check(path.encode() in blocked, "unwritable field name " + field)
        refused("lift", other, out, NEW_ID, code=2, target=out)
        check(stamp(other) == before, "field was renamed")

    for part in ("axis", "node", "node_fields/cp", "coordinates"):
        other, out = root / "extra.nc", root / "unused.nc"
        shutil.copyfile(src, other)
        with h5py.File(other, "r+") as f:
            obj = f["mesh/" + part]
            if part in ("axis", "node"):
                obj[:] = np.arange(obj.size)
            else:
                obj.attrs["calibration"] = np.bytes_("unspecified")
        path = b"/mesh/" + part.encode()
        check(path in inspected(other)[1], f"{part} content dropped")
        refused("lift", other, out, NEW_ID, code=2, target=out)
    out = root / "unused.nc"
    for per, dtype, expected in [("fixed", "float32", b"/mesh/coordinates"),
                                 ("run", "float32", b"/mesh/coordinates")]:
        other = root / (per + ".gamut")
        points = np.array([[0., 0.], [1., 1.]], dtype=dtype)
        with gamut.create(str(other), writer=WRITER, mesh="shared", per=per,
                          coordinates={"units": "m", "axes": 2, "precision": dtype},
                          fields={"cp": {"at": "node", "units": "1"}}) as f:
            if per == "fixed":
                f.set_mesh(points)
                f.add_run({}, fields={"cp": [0.5, 1.]})
            else:
                f.set_mesh(n_nodes=len(points))
                for shift in (0., 0.25):
                    f.add_run({}, points=points + shift, fields={"cp": [0.5, 1.]})
        with h5py.File(other) as f:
            check(f["mesh/coordinates"].dtype == np.dtype(dtype), "fixture precision")
        before = stamp(other)
        check(expected in inspected(other)[1], "coordinate precision or motion lost")
        refused("lift", other, out, NEW_ID, code=2, target=out)
        check(stamp(other) == before, "source points changed")

    # A point set with no observations still holds a code at each site.
    other, target, copy = [root / n for n in ("labels.nc", "tags.nc", "back.nc")]
    write(other, 2, 3, 0, labels=True)
    before = stamp(other)
    _, receipt = succeeds("lift", other, target, NEW_ID, records=RECEIPT - {"copy_bytes"})
    succeeds("restore", other, target, copy, before[1], receipt["target_bytes"][1], records=RECEIPT)
    check(stamp(other) == before, "labelled point set changed")
    with h5py.File(target) as f:
        tag = f["surface"]
        check(tag.dims[0][0] == f["mesh"], "label scale")
        check(tag.attrs["gamut_kind"] == b"node_label", "site label association")
        check(tag.attrs["gamut_labels"] == b"left/right/top", "dictionary order")
        np.testing.assert_equal(tag[:], [0, 1, 0])
    with gamut.open(str(other)) as a, gamut.open(str(copy)) as b:
        check(a.describe("surface") == b.describe("surface"), "surface declaration")
        check(a.categories("surface") == b.categories("surface") == ["left", "right", "top"],
              "the table includes unused categories")
        np.testing.assert_equal(b.get_mesh_label("surface"), [0, 1, 0])
    with h5py.File(other, "r+") as f:
        f["mesh/node_labels/surface"].attrs["origin"] = np.bytes_("instrument")
    check(b"/mesh/node_labels/surface" in inspected(other)[1], "label attribute lost")
    refused("lift", other, out, NEW_ID, code=2, target=out)


def moving_mesh(root):
    # Two rows of member C share a geometry. The group codes, catalog
    # positions and row IDs are intentionally different.
    for per in ("run", "group:member"):
        for count in (4, 0):
            base = root / (per.split(":")[0] + str(count))
            src, target, copy = (base.with_suffix(x) for x in (".gamut", ".nc", ".copy"))
            grouped = per.startswith("group:")
            labels = {"member": {"role": "group", "categories": ["A", "B", "C", "unused"]}}
            with gamut.create(str(src), writer=WRITER, mesh="shared", per=per, labels=labels,
                              coordinates={"units": "m", "axes": 2, "precision": "float64"},
                              mesh_labels={"region": {"at": "cell"}},
                              fields={"force": {"at": "cell", "units": "N"},
                                      "temp": {"at": "node", "units": "K"}}) as f:
                f.set_mesh(n_nodes=2, cells=([3], [0, 2], [1, 0]), labels={"region": [7]})
                for row, member in enumerate(["C", "C", "A", "B"][:count]):
                    x = float("ABC".index(member) if grouped else row)
                    f.add_run({"member": member}, points=np.array([[-0., x], [1., x]]),
                              fields={"force": [row + .5], "temp": [300. + row, 320.]})
            row_ids = [2**53 + 1, 4, 8, 99][:count]
            with h5py.File(src, "r+") as f:
                f["row"][:] = row_ids
            check(gamut.validate(str(src)).ok, "invalid shared mesh fixture")
            before = stamp(src)
            status, receipt = succeeds("lift", src, target, NEW_ID, records=RECEIPT - {"copy_bytes"})
            if grouped:
                check(status[b"/mesh/row_instance", b""] == "mapped", "group selectors")
            succeeds("restore", src, target, copy, before[1], receipt["target_bytes"][1], records=RECEIPT)
            check(stamp(src) == before and gamut.validate(str(copy)).ok, "shared mesh restore")
            with h5py.File(src) as a, h5py.File(target) as b, h5py.File(copy) as c:
                check(b["mesh"].attrs["gamut_kind"] == b"moving", "support kind")
                group = b["mesh"].attrs.get("gamut_group")
                check(group == (b"member" if grouped else None), "link to member")
                expected = [2, 0, 1][:count] if grouped else row_ids
                np.testing.assert_equal(b["gamut_instances_mesh"][:], expected)
                selectors = [0, 0, 1, 2][:count] if grouped else list(range(count))
                np.testing.assert_equal(b["gamut_selector_mesh"][:], selectors)
                for key in ("per", "support_id"):
                    check(a["mesh"].attrs[key] == c["mesh"].attrs[key], key)
                for data in (b["gamut_points_mesh"], c["mesh/coordinates"]):
                    original = a["mesh/coordinates"]
                    check(original.shape == data.shape and original.dtype == data.dtype and
                          original[:].tobytes() == data[:].tobytes(), "positions changed")
            with gamut.open(str(src)) as a, gamut.open(str(copy)) as c:
                check(a.describe() == c.describe(), "study description")
                np.testing.assert_equal(c.get_mesh_label("region"), [7])
                for row in range(count):
                    np.testing.assert_equal(a.get_points(row=row), c.get_points(row=row))
                for field in ("force", "temp"):
                    np.testing.assert_equal(a.get_field(field), c.get_field(field))
            if not count:
                continue
            # Node and axis have the same length. Exchanging them would
            # transpose positions without changing the shape.
            other, out = root / "swapped.gamut", root / "unused.gamut"
            shutil.copyfile(src, other)
            with h5py.File(other, "r+") as f:
                dims = f["mesh/coordinates"].dims
                node, axis = f["mesh/node"], f["mesh/axis"]
                dims[1].detach_scale(node)
                dims[2].detach_scale(axis)
                dims[1].attach_scale(axis)
                dims[2].attach_scale(node)
            refused("lift", other, out, NEW_ID, code=2, target=out)
            # A new byte receipt cannot authorize a different target.
            for part in ("position", "selector", "id", "orientation", "link"):
                if part == "link" and not grouped:
                    continue
                altered, out = root / "different.nc", root / "unused.gamut"
                shutil.copyfile(target, altered)
                with h5py.File(altered, "r+") as f:
                    if part == "position":
                        f["gamut_points_mesh"][0, 0, 0] = 0.  # sign only
                    elif part == "selector":
                        f["gamut_selector_mesh"][0] = 1
                    elif part == "id":
                        f["gamut_instances_mesh"][0] = 3
                    elif part == "orientation":
                        f["gamut_cell_nodes_mesh"][:] = [0, 1]
                    else:
                        del f["mesh"].attrs["gamut_group"]
                refused("restore", src, altered, out, before[1], stamp(altered)[1], target=out)


def changing_mesh(root):
    # With a group, rows 0 and 2 use the same first mesh but have distinct
    # observations. Without one, their identical sites belong to different runs.
    for grouped in (False, True):
        for count in (3, 0):
            base = root / f"changing-{grouped}-{count}"
            src, target, copy = (base.with_suffix(x) for x in (".gamut", ".nc", ".copy"))
            fields = {"temp": {"at": "node", "units": "K"}}
            labels = {"station": {"at": "node"}}
            if grouped:
                fields["force"] = {"at": "cell", "units": "N"}
                labels["part"] = {"at": "cell", "categories": ["A", "B", "unused"]}
            with gamut.create(str(src), writer=WRITER, mesh="changing",
                              per="group:member" if grouped else "run",
                              labels={"member": {"role": "group", "categories": ["A", "B"]}},
                              coordinates={"units": "m", "axes": 1, "precision": "float64"},
                              mesh_labels=labels, fields=fields) as f:
                for row, member in enumerate(["B", "A", "B"][:count]):
                    n = 2 if member == "B" else 3
                    values = {"temp": np.arange(n) + 300. + row}
                    codes = {"station": np.arange(n) - 1}
                    lines = None
                    if grouped:
                        lines = ([3] * (n - 1), np.arange(n) * 2, [1, 0, 2, 1][:2 * (n - 1)])
                        codes["part"] = [1, 0][:n - 1]
                        values["force"] = np.arange(n - 1) + 10 * row + .5
                    f.add_run({"member": member}, points=np.array([[-0.], [1.], [3.]])[:n],
                              fields=values, cells=lines, mesh_labels=codes)
            rows = [2**63 - 1, 17, 2**53 + 1][:count]
            with h5py.File(src, "r+") as f:
                f["row"][:] = rows
            check(gamut.validate(str(src)).ok, "invalid changing mesh fixture")
            before = stamp(src)
            _, receipt = succeeds("lift", src, target, NEW_ID, records=RECEIPT - {"copy_bytes"})
            succeeds("restore", src, target, copy, before[1], receipt["target_bytes"][1], records=RECEIPT)
            check(stamp(src) == before and gamut.validate(str(copy)).ok, "changing mesh restore")
            with h5py.File(src) as a, h5py.File(target) as b, h5py.File(copy) as c:
                check(b["mesh"].attrs["gamut_kind"] == b"changing", "support kind")
                np.testing.assert_equal(b["mesh"][:], [1, 0][:count] if grouped else rows)
                np.testing.assert_equal(b["gamut_selector_mesh"][:],
                                        [0, 1, 0][:count] if grouped else list(range(count)))
                np.testing.assert_equal(b["gamut_offsets_mesh"][:], [0, 2, 5, 7][:count + 1])
                ids = [0, 1, 0, 1, 2] + ([] if grouped else [0, 1])
                np.testing.assert_equal(b["gamut_ids_mesh"][:], ids if count else [])
                if grouped:
                    np.testing.assert_equal(b["gamut_cells_mesh"][:], [0, 0, 1] if count else [])
                    np.testing.assert_equal(b["gamut_cell_starts_mesh"][:], [0, 1, 3, 4][:count + 1])
                    np.testing.assert_equal(b["force"][:], [.5, 10.5, 11.5, 20.5] if count else [])
                for dataset in (b["gamut_points_mesh"], c["mesh/coordinates"]):
                    np.testing.assert_equal(bits(a["mesh/coordinates"]), bits(dataset))
            with gamut.open(str(src)) as a, gamut.open(str(copy)) as c:
                check(a.describe() == c.describe(), "changing study description")
                for row in range(count):
                    for name in fields:
                        np.testing.assert_equal(a.get_field(name, rows=row), c.get_field(name, rows=row))
                    for name in labels:
                        np.testing.assert_equal(a.get_mesh_label(name, row=row),
                                                c.get_mesh_label(name, row=row))
                    if grouped:
                        for u, v in zip(a.get_cells(row=row), c.get_cells(row=row), strict=True):
                            np.testing.assert_equal(u, v)
            if not count:
                continue
            if not grouped:
                # Per run, the stored sites and observed samples have the
                # same count. A result must still use the sample dimension.
                swapped, out = root / "wrong-scale.gamut", root / "unused.gamut"
                shutil.copyfile(src, swapped)
                with h5py.File(swapped, "r+") as f:
                    axis = f["mesh/node_fields/temp"].dims[0]
                    axis.detach_scale(f["mesh/node_value"])
                    axis.attach_scale(f["mesh/node"])
                refused("lift", swapped, out, NEW_ID, code=2, target=out)
                continue
            # Starts can increase strictly yet put a measurement in the wrong row.
            other, out = root / "changed.gamut", root / "unused.gamut"
            for name in ("row_node_start", "row_cell_start"):
                shutil.copyfile(src, other)
                with h5py.File(other, "r+") as f:
                    f["mesh"][name][1] += 1
                refused("lift", other, out, NEW_ID, code=2, target=out)
            # The original reader accepts a shared support ID here, but
            # the original writer cannot restore it on a changing mesh.
            shutil.copyfile(src, other)
            with h5py.File(other, "r+") as f:
                f["mesh"].attrs.create("support_id", b"a" * 64, dtype=h5py.string_dtype("utf-8", 64))
            status, _ = inspected(other)
            check(status[b"/mesh", b"support_id"] == "blocked", "changing support ID")
            refused("lift", other, out, NEW_ID, code=2, target=out)
            # Changing only one instance or one use of a repeated instance
            # must fail the comparison, even with a matching byte receipt.
            for name, index, value in (("gamut_points_mesh", (0, 0), 0.),
                                       ("gamut_cell_nodes_mesh", slice(0, 2), [0, 1]),
                                       ("part", 1, 0), ("force", 3, .5)):
                altered, out = root / "altered.nc", root / "unused.gamut"
                shutil.copyfile(target, altered)
                with h5py.File(altered, "r+") as f:
                    f[name][index] = value
                refused("restore", src, altered, out, before[1], stamp(altered)[1], target=out)


def declared_precision(root):
    # Another writer may have preserved extra fraction bits. The source
    # supplies the attribute width again when the study is restored.
    key = "_QuantizeBitRoundNumberOfSignificantBits"
    src, target, copy = (root / ("rounded" + ext) for ext in (".gamut", ".nc", ".copy.gamut"))
    make(src, precision={"lift": "float32", "drag": "float64"})
    with h5py.File(src, "r+") as f:
        for name, count in (("lift", np.int32(2)), ("drag", np.int64(1))):
            f[name][0] = 1.3125
            f[name].attrs[key] = count
    before = stamp(src)
    status, receipt = succeeds("lift", src, target, NEW_ID, records=RECEIPT - {"copy_bytes"})
    succeeds("restore", src, target, copy, before[1], receipt["target_bytes"][1], records=RECEIPT)
    check(stamp(src) == before, "source rounding changed")
    with h5py.File(src) as a, h5py.File(target) as b, h5py.File(copy) as c:
        for name in ("lift", "drag"):
            check(status[b"/" + name.encode(), key.encode()] == "mapped", "rounding inventory")
            x, y, z = a[name], b[name], c[name]
            check(x.attrs[key] == y.attrs["gamut_round_bits"] == z.attrs[key], "bit count")
            check(key not in y.attrs and y.attrs.get_id("gamut_round_bits").dtype == "<i8",
                  "target precision encoding")
            check(x.attrs.get_id(key).dtype == z.attrs.get_id(key).dtype, "original count width")
            check(x.dtype == y.dtype == z.dtype, "declared precision changed storage type")
            check(x[:].tobytes() == y[:].tobytes() == z[:].tobytes(), "stored values rounded")
    with h5py.File(target, "r+") as f:
        f["lift"].attrs.modify("gamut_round_bits", np.int64(3))
    out = root / "rejected.gamut"
    refused("restore", src, target, out, before[1], stamp(target)[1], target=out)
    for count in (0, -1, 23, 2**32 + 2):
        with h5py.File(src, "r+") as f:
            f["lift"].attrs[key] = np.int64(count)
        status, _ = inspected(src)
        check(status[b"/lift", key.encode()] == "blocked", "unsupported count")
        refused("lift", src, out, NEW_ID, target=out, code=2)


def fixed_mesh(root):
    # A shared edge appears once in each direction.
    def write(path, *, labels=False, vector=False):
        tags = {"zone": {"at": "cell"}} if labels else {}
        quantities = {"p": {"at": "node", "units": "Pa"},
                      "force": {"at": "cell", "units": "N"},
                      "sigma": {"at": "cell", "units": "N", "of": "force", "statistic": "std"}}
        if vector:
            for axis in ("x", "y"):
                quantities["v" + axis] = {"at": "node", "units": "m/s",
                                          "vector": "velocity", "axis": axis}
        with gamut.create(str(path), writer=WRITER, mesh="shared", per="fixed",
                          coordinates={"units": "m", "axes": 2}, fields=quantities,
                          precision={"p": "float32", "sigma": "float32"}, mesh_labels=tags) as s:
            points = np.array([[0., 0.], [1., 0.], [1., 1.], [0., 1.], [2., 0.]])
            s.set_mesh(points, ([5, 9], [0, 3, 7], [1, 4, 2, 0, 1, 2, 3]),
                       labels={"zone": [0, 1]} if labels else {})
            data = {"p": np.array([90., 93., 94., 95., 101.], dtype="f4"),
                    "force": [11., -0.], "sigma": np.array([np.nan, 0.25], dtype="f4")}
            if vector:
                data.update(vx=np.arange(5.), vy=np.ones(5))
            s.add_run({}, fields=data)

    src, target, copy = [root / name for name in ("mesh.gamut", "target.nc", "copy.gamut")]
    write(src)
    key = "_QuantizeBitRoundNumberOfSignificantBits"
    with h5py.File(src, "r+") as f:
        f["mesh/node_fields/p"].attrs[key] = np.int32(1)
        f["mesh/cell_fields/force"].attrs[key] = np.int64(2)
    before = stamp(src)
    status, receipt = succeeds("lift", src, target, NEW_ID, records=RECEIPT - {"copy_bytes"})
    succeeds("restore", src, target, copy, before[1], receipt["target_bytes"][1], records=RECEIPT)
    check(stamp(src) == before, "source mesh changed")
    with h5py.File(src) as a, h5py.File(target) as b, h5py.File(copy) as c:
        check(a["mesh"].attrs["support_id"] == c["mesh"].attrs["support_id"], "mesh identity")
        np.testing.assert_equal(b["gamut_cells_mesh"][:], [0, 1])
        np.testing.assert_equal(b["mesh"][:], np.arange(5))
        for part, name in (("coordinates", "gamut_points_mesh"), ("node_fields/p", "p"),
                           ("cell_fields/force", "force"), ("cell_fields/sigma", "sigma")):
            x, y = a["mesh/" + part], b[name]
            if key in x.attrs:
                z = c["mesh/" + part]
                check(x.attrs[key] == y.attrs["gamut_round_bits"] == z.attrs[key], name + " bits")
                check(x.attrs.get_id(key).dtype == z.attrs.get_id(key).dtype, name + " count type")
                check(x[:].tobytes() == z[:].tobytes(), name + " rounded again")
            check(y.shape == x.shape and y.dtype == x.dtype, name + " shape or type")
            check(y[:].tobytes() == x[:].tobytes(), name + " values")
            check(y.attrs["units"] == x.attrs["units"], name + " units")
        for name in ("force", "sigma"):
            path = "/mesh/cell_fields/" + name
            check(status[path.encode(), b""] == "preserved", path)
            check(b[name].attrs["gamut_kind"] == b"cell", name + " association")
            check(b[name].attrs["gamut_support"] == b"mesh", name + " support")
            check(b[name].dims[0][0] == b["row"] and b[name].dims[1][0] == b["gamut_cells_mesh"],
                  name + " cell axes")
            check(c[path].dims[1][0] == c["mesh/cell"], path)
            check(c[path][:].tobytes() == a[path][:].tobytes(), name + " restored values")
        for key in ("of", "statistic"):
            value = a["mesh/cell_fields/sigma"].attrs[key]
            check(b["sigma"].attrs["gamut_" + key] == value, key + " in target")
            check(c["mesh/cell_fields/sigma"].attrs[key] == value, key + " in restored study")
        np.testing.assert_equal(b["gamut_reason_sigma"][:], [[4, 0]])
        check(b["gamut_reason_sigma"].dims[1][0] == b["gamut_cells_mesh"], "reason scale")
        check(b["p"].attrs["gamut_support"] == b"mesh", "node support")
        check(b["p"].dims[0][0] == b["row"] and b["p"].dims[1][0] == b["mesh"], "node axes")
        check(b["gamut_points_mesh"].dims[0][0] == b["mesh"], "point axis")
        for part, mapped in [("cell_types", "cell_types"), ("cell_offsets", "cell_offsets"),
                             ("cell_connectivity", "cell_nodes")]:
            name = "/mesh/" + part
            check(status[name.encode(), b""] == "preserved", name)
            for v in (b["gamut_" + mapped + "_mesh"], c[name]):
                check(v.dtype == a[name].dtype and v[:].tobytes() == a[name][:].tobytes(), name)
    with gamut.open(str(src)) as a, gamut.open(str(copy)) as c:
        np.testing.assert_equal(a.get_points(), c.get_points())
        for expected, result in zip(a.get_cells(), c.get_cells(), strict=True):
            np.testing.assert_equal(result, expected)
        for name in ("p", "force", "sigma"):
            np.testing.assert_equal(a.get_field(name), c.get_field(name))
            check(a.describe(name) == c.describe(name), name + " declaration")

    # Each change still describes a valid mesh. None describes the original.
    out = root / "unused.nc"
    for key, values in (("cells", [1, 0]), ("cell_types", [5, 7]),
                        ("cell_nodes", [1, 2, 4, 0, 1, 2, 3])):
        altered = root / "altered.nc"
        shutil.copyfile(target, altered)
        with h5py.File(altered, "r+") as f:
            f["gamut_" + key + "_mesh"][:] = values
        refused("restore", src, altered, out, before[1], stamp(altered)[1], target=out)

    for part in ("cell", "cell_plus_one", "index", "cell_types", "cell_offsets",
                 "cell_connectivity", "cell_fields", "cell_fields/force"):
        other = root / "extra.gamut"
        shutil.copyfile(src, other)
        path = "/mesh/" + part
        with h5py.File(other, "r+") as f:
            if part in ("cell", "cell_plus_one", "index"):
                f[path][:] = np.arange(f[path].size)
            else:
                f[path].attrs["origin"] = np.bytes_("instrument")
        check(path.encode() in inspected(other)[1], f"{part} content dropped")
        refused("lift", other, out, NEW_ID, code=2, target=out)

    # A field group without fields is valid in gamut/1. Its writer would
    # omit that group on restore. Each mesh has one node and one cell.
    for at, empty in (("cell", "node"), ("node", "cell")):
        other = root / (at + "-only.gamut")
        with gamut.create(str(other), writer=WRITER, mesh="shared", per="fixed",
                          coordinates={"units": "m", "axes": 2},
                          fields={"p": {"at": at, "units": "Pa"}}) as study:
            study.set_mesh(np.array([[1., 2.]]), ([1], [0, 1], [0]))
            study.add_run({}, fields={"p": [80.]})
        succeeds("inspect", other, records={"source_bytes", "legacy"})
        path = "/mesh/" + empty + "_fields"
        with h5py.File(other, "r+") as f:
            f.create_group(path)
        check(path.encode() in inspected(other)[1], path + " would be lost")
        refused("lift", other, out, NEW_ID, code=2, target=out)

    # The legacy writer omits all six datasets for a point cloud. Exercise
    # other declarations that an independent netCDF producer might emit.
    for kind in ("partial", "empty"):
        other = root / (kind + "-cells.gamut")
        with gamut.create(str(other), writer=WRITER, mesh="shared", per="fixed",
                          coordinates={"units": "m", "axes": 2},
                          fields={"p": {"at": "node", "units": "Pa"}}) as study:
            study.set_mesh(np.array([[0., 0.], [1., 0.]]))
            study.add_run({}, fields={"p": [1., 2.]})
        with h5py.File(other, "r+") as f:
            mesh = f["mesh"]
            for dim, field, data in (("cell", "cell_types", np.empty(0, dtype="u1")),
                                     ("cell_plus_one", "cell_offsets", np.zeros(1, dtype="<i8")),
                                     ("index", "cell_connectivity", np.empty(0, dtype="<i8"))):
                axis = mesh.create_dataset(dim, (len(data),), dtype=">f4", track_order=True)
                axis.make_scale(mesh["axis"].attrs["NAME"])
                if kind == "partial":
                    break
                v = mesh.create_dataset(field, data=data, track_order=True)
                v.dims[0].attach_scale(axis)
            if kind == "empty":
                # Two nodes and one zero offset (gamut/1 section 14).
                digest = hashlib.sha256(np.array([2, 0], dtype="<i8").tobytes()).hexdigest()
                mesh.attrs.modify("support_id", np.bytes_(digest))
        before = stamp(other)
        check(b"/mesh" in inspected(other)[1], kind + " cell declaration")
        refused("lift", other, out, NEW_ID, code=2, target=out)
        check(stamp(other) == before, kind + " cell declaration changed")

    other = root / "vector.gamut"
    write(other, vector=True)
    before = stamp(other)
    target, copy = root / "velocity.nc", root / "velocity.gamut"
    _, receipt = succeeds("lift", other, target, NEW_ID, records=RECEIPT - {"copy_bytes"})
    succeeds("restore", other, target, copy, before[1], receipt["target_bytes"][1], records=RECEIPT)
    check(stamp(other) == before, "source vector changed")
    with gamut.open(str(other)) as a, gamut.open(str(copy)) as b, h5py.File(target) as f:
        for axis in ("x", "y"):
            name = "v" + axis
            check(f[name].attrs["gamut_vector"] == b"velocity", "vector name")
            check(f[name].attrs["gamut_component"] == axis.encode(), "component axis")
            check(a.describe(name) == b.describe(name), "component declaration")
            check(set(b.related(name)["vector"]) == {"vx", "vy"}, "other components")
            np.testing.assert_equal(a.get_field(name), b.get_field(name))
    # Another valid declaration, with identical arrays and a new byte receipt.
    with h5py.File(target, "r+") as f:
        f["vx"].attrs.modify("gamut_component", b"y")
        f["vy"].attrs.modify("gamut_component", b"x")
    refused("restore", other, target, out, before[1], stamp(target)[1], target=out)

    # Some original readers accept a vector without an axis on a 3D support.
    # Its direction cannot be recovered from the field name.
    other = root / "no-axis.gamut"
    fields = {"vz": {"at": "node", "units": "m/s", "vector": "velocity", "axis": "y"}}
    with gamut.create(str(other), writer=WRITER, mesh="shared", per="fixed",
                      coordinates={"units": "m", "axes": 3}, fields=fields) as s:
        s.set_mesh(np.array([[0., 1., 2.]]))
        s.add_run({}, fields={"vz": [4.]})
    with h5py.File(other, "r+") as f:
        del f["mesh/node_fields/vz"].attrs["axis"]
    blocked = refused("lift", other, out, NEW_ID, code=2, target=out)
    check(b"/mesh/node_fields/vz" in blocked, "missing direction not reported")

    # A derivative of a scalar with respect to node position uses the
    # same attribute name. Neither an axis alone nor an added vector
    # makes a position derivative representable by the target.
    derivative = root / "position.gamut"
    fields = {"dp": {"at": "node", "units": "Pa m-1", "of": "p",
                     "with_respect_to": "coordinates", "axis": "x"}}
    with gamut.create(str(derivative), writer=WRITER, mesh="shared", per="fixed",
                      coordinates={"units": "m", "axes": 2}, scalars={"p": "Pa"},
                      fields=fields) as s:
        s.set_mesh(np.array([[0., 1.]]))
        s.add_run({"p": 2.0}, fields={"dp": [4.]})
    path = "/mesh/node_fields/dp"
    for vector in (False, True):
        if vector:
            with h5py.File(derivative, "r+") as f:
                f[path].attrs.create("vector", b"gradient", dtype=h5py.string_dtype("utf-8", 8))
        check(gamut.validate(str(derivative)).ok, "invalid coordinate derivative fixture")
        blocked = refused("lift", derivative, out, NEW_ID, code=2, target=out)
        check(path.encode() in blocked, "coordinate derivative not refused at its field")

    # A legal raw code in the legacy file can mean "missing" to netCDF.
    # The target reserves that value. It must never be silently masked.
    for case in ("fill", "name", "empty"):
        other = root / (case + "-labels.gamut")
        write(other, labels=True)
        path = "/mesh/cell_labels/zone"
        with h5py.File(other, "r+") as f:
            if case == "fill":
                f[path][0] = -2147483647
            elif case == "name":
                renamed = "/mesh/cell_labels/notes"
                f.move(path, renamed)
                path = renamed
            else:
                path = "/mesh/node_labels"
                f.create_group(path)
        check(path.encode() in inspected(other)[1], case + " label was not reported")
        refused("lift", other, out, NEW_ID, code=2, target=out)

    # Vary the width independently of the codes. int64 is significant
    # even where every code happens to fit in int32.
    for width, codes in (("i4", [-7, 42]), ("i8", [-7, 42]), ("i8", [2**53 + 1, -7])):
        stem = width + str(codes[0])
        other = root / ("zones-" + stem + ".gamut")
        write(other, labels=True)
        expected = np.array(codes, dtype=width)
        with h5py.File(other, "r+") as f:
            group = f["mesh/cell_labels"]
            group["zone"].dims[0].detach_scale(f["mesh/cell"])
            del group["zone"]
            zone = group.create_dataset("zone", data=expected, track_order=True)
            zone.dims[0].attach_scale(f["mesh/cell"])
        check(gamut.validate(str(other)).ok, "independent legacy identifiers")
        before = stamp(other)
        target, copy = root / (stem + ".nc"), root / (stem + ".gamut")
        _, receipt = succeeds("lift", other, target, NEW_ID, records=RECEIPT - {"copy_bytes"})
        succeeds("restore", other, target, copy, before[1], receipt["target_bytes"][1],
                 records=RECEIPT)
        check(stamp(other) == before, "source label changed")
        with h5py.File(target) as f, h5py.File(copy) as b:
            zone = f["zone"]
            check(zone.attrs["gamut_kind"] == b"cell_label", "label location")
            check(zone.attrs["gamut_support"] == b"mesh", "label support")
            check("gamut_labels" not in zone.attrs, "invented dictionary")
            check(zone.dims[0][0] == f["gamut_cells_mesh"], "cell dimension")
            restored = b["mesh/cell_labels/zone"]
            check(restored.dims[0][0] == b["mesh/cell"], "restored cell dimension")
            for column in (zone, restored):
                check(column.dtype == expected.dtype, "label width changed")
                check(column[:].tobytes() == expected.tobytes(), "label codes changed")
        with gamut.open(str(copy)) as f:
            np.testing.assert_equal(f.get_mesh_label("zone"), expected)
        # Alter only a label. The geometry and its support_id stay identical.
        with h5py.File(target, "r+") as f:
            f["zone"][1] = 17
        refused("restore", other, target, out, before[1], stamp(target)[1], target=out)


def tables():
    # A folder's name in letters that a Windows code page lacks.
    with tempfile.TemporaryDirectory(prefix="Zürich 東京 ") as tmp:
        d = Path(tmp)
        src, src2, target, copy = d / "source.nc", d / "other.nc", d / "target.nc", d / "copy.nc"
        make(src)
        make(src2, marking=MARKING.rstrip())
        source = stamp(src)
        with h5py.File(src, "r") as f:
            old = {k: text(v) for k, v in f.attrs.items() if k != "_NCProperties"}
        check(old["portion_marking"] == MARKING and old["writer"] == WRITER, f"source {old}")
        storage_limits(old)
        legacy = [old["file_id"], WRITER, old["created"]]

        status, r = succeeds("inspect", src, records={"source_bytes", "legacy"})
        for key, want in {(b"/row", b""): "preserved", (b"/lift", b""): "preserved",
                          (b"/drag", b""): "preserved", (b"/", b"file_id"): "source",
                          (b"/", b"portion_marking"): "preserved", (b"/", b"writer"): "source",
                          (b"/", b"created"): "source"}.items():
            check(status.get(key) == want, f"inspect: {key} is {status.get(key)}, not {want}")
        check(r["source_bytes"] == source and r["legacy"] == legacy, f"inspect receipt {r}")

        _, r = succeeds("lift", src, target, NEW_ID,
                        records={"source_bytes", "legacy", "target_id", "target_bytes"})
        lifted = stamp(target)
        check(r["source_bytes"] == source and r["legacy"] == legacy, f"lift receipt {r}")
        check(r["target_id"] == [NEW_ID] and r["target_bytes"] == lifted, f"lift receipt {r}")
        with h5py.File(target, "r") as f:
            attrs = {k: text(v) for k, v in f.attrs.items()}
            if FOR_READER == "3.1":
                check(attrs.pop("NEEDS_GAMUT_3.1_OR_LATER") and len(attrs.pop("version_id")) == 36,
                      "marker or version id")
                check(attrs.pop("written_with").startswith("Gamut ") and len(attrs.pop("created")) == 20,
                      "writer or time")
            check(attrs == {"format": "gamut/2", "file_id": NEW_ID, "revision": "1",
                            "marking": MARKING},
                  f"target root attributes {attrs}")    # no parent or old ID
            check(set(f) == {"row", "lift", "drag"}, f"target members {sorted(f)}")
            check(f["row"].dtype == "<i8" and np.array_equal(f["row"][()], ROWS), "target rows")
            for name, values in (("lift", LIFT), ("drag", DRAG)):
                check(np.array_equal(bits(f[name]), np.array(values, "<f8").view("<u8")),
                      f"target {name} bits")
                check(text(f[name].attrs["units"]) == "N" and
                      text(f[name].attrs["gamut_kind"]) == "scalar", f"target {name} attributes")

        _, r = succeeds("restore", src, target, copy, source[1], lifted[1],
                        records={"source_bytes", "legacy", "target_id", "target_bytes", "copy_bytes"})
        check(r["copy_bytes"] == stamp(copy) and r["target_bytes"] == lifted, f"restore receipt {r}")
        check(r["target_id"] == [NEW_ID] and r["legacy"] == legacy, f"restore receipt {r}")
        with h5py.File(src, "r") as a, h5py.File(copy, "r") as b:
            back = {k: text(v) for k, v in b.attrs.items() if k != "_NCProperties"}
            check(back == old, f"restored root attributes {back} != {old}")
            check(np.array_equal(b["row"][()], ROWS) and b["row"].dtype == "<i8", "restored rows")
            for name in ("lift", "drag"):
                check(np.array_equal(bits(a[name]), bits(b[name])), f"restored {name} bits")
                check(text(a[name].attrs["units"]) == text(b[name].attrs["units"]), name)
        _, r = succeeds("inspect", copy, records={"source_bytes", "legacy"})
        check(r["legacy"] == legacy, f"restored copy inspects as {r}")

        # Refusals: each leaves its target absent, or an occupied one unchanged.
        occupied = d / "occupied.nc"
        occupied.write_bytes(b"occupied\n")
        refused("lift", src, occupied, "another-id", target=occupied)
        refused("restore", src, target, occupied, source[1], lifted[1], target=occupied)
        refused("lift", src, d / "same.nc", old["file_id"], target=d / "same.nc")
        refused("lift", src, d / "empty.nc", "", target=d / "empty.nc")
        refused("restore", src, target, d / "r1.nc", lifted[1], lifted[1], target=d / "r1.nc")
        refused("restore", src, target, d / "r2.nc", source[1], source[1], target=d / "r2.nc")
        refused("restore", src2, target, d / "r3.nc", stamp(src2)[1], lifted[1], target=d / "r3.nc")
        for tag, edit in (("sign", lambda f: f["lift"].__setitem__(0, 0.0)),
                          ("row", lambda f: f["row"].__setitem__(0, 2**63 - 2))):
            tampered = d / f"tampered_{tag}.nc"
            shutil.copyfile(target, tampered)
            with h5py.File(tampered, "r+") as f:
                edit(f)
            out = d / f"from_{tag}.nc"   # receipt recomputed for the tampered target
            refused("restore", src, tampered, out, source[1], stamp(tampered)[1], target=out)

        def private(f):
            f.create_group(b"private/n%\t\xff/deep").attrs["x"] = 1

        def attribute(f):
            f["lift"].attrs["comment"] = "x"

        cases = [("private", dict(mutate=private), b"/private/n%\t\xff/deep"),
                 ("attribute", dict(mutate=attribute), b"/lift"),
                 ("fill32", dict(precision={"drag": "float32"},
                                 drag=[0.0, float.fromhex("0x1.ep+122")]), b"/drag"),
                 ("infinite", dict(drag=[0.0, float("-inf")]), b"/drag")]
        for tag, options, where in cases:
            path, out = d / f"blocked_{tag}.nc", d / f"lifted_{tag}.nc"
            make(path, **options)
            kept = stamp(path)
            _, blocked = inspected(path)
            # A private object prevents checking even the familiar columns.
            if tag == "private":
                check({b"/row", b"/lift", b"/drag"} <= blocked, f"private: blocked {sorted(blocked)}")
            check(where in blocked, f"{tag}: {where!r} not among blocked {sorted(blocked)}")
            refused("lift", path, out, NEW_ID, target=out, code=2)
            check(stamp(path) == kept, f"{tag}: source changed")
        with tempfile.TemporaryDirectory(dir=d) as annotations:
            public_notes(Path(annotations))
        checked = column_checks(d)
        with tempfile.TemporaryDirectory(dir=d) as grouped:
            grouped_runs(Path(grouped))
        with tempfile.TemporaryDirectory(dir=d) as holes:
            missing_results(Path(holes))
            observation_warnings(Path(holes))
            projection_limits(Path(holes))
        for empty in (True, False):
            with tempfile.TemporaryDirectory(dir=d) as root:
                input_table(Path(root), empty)
        with tempfile.TemporaryDirectory(dir=d) as tmp32:
            root = Path(tmp32)
            mixed, lifted32, restored = (root / s for s in ("mixed.gamut", "mixed.nc", "copy.gamut"))
            make(mixed, precision={"drag": "float32"}, drag=[-0.0, 0.1])
            before = stamp(mixed)
            _, receipt = succeeds("lift", mixed, lifted32, NEW_ID,
                                  records={"source_bytes", "legacy", "target_bytes", "target_id"})
            succeeds("restore", mixed, lifted32, restored, before[1], receipt["target_bytes"][1],
                     records={"source_bytes", "legacy", "target_bytes", "target_id", "copy_bytes"})
            check(stamp(mixed) == before, "mixed input changed")
            for path in (mixed, lifted32, restored):
                with h5py.File(path) as f:
                    check(f["drag"].dtype == np.dtype("<f4"), "lost single precision")
                    check(f["lift"].dtype == np.dtype("<f8"), "lost double precision")
                    check(f["drag"][:].tobytes() == np.array([-0.0, 0.1], "<f4").tobytes(),
                          "float32 bits changed")

        check(stamp(src) == source and stamp(target) == lifted, "an input changed")
        names = {p.name for p in d.iterdir()}
        expected = {"source.nc", "other.nc", "target.nc", "copy.nc", "occupied.nc",
                    "tampered_sign.nc", "tampered_row.nc"} | {f"blocked_{c[0]}.nc" for c in cases}
        expected |= checked
        check(names == expected, f"left behind: {sorted(names - expected)}; "
                                 f"missing: {sorted(expected - names)}")
    print("table migration: ok")


def model_declarations(root):
    def chunked_table(group):
        table = group["table"]
        values = table[:]
        scales = [axis[0] for axis in table.dims]
        for dim, scale in zip(table.dims, scales):
            dim.detach_scale(scale)
        del group["table"]
        copy = group.create_dataset("table", data=values, chunks=values.shape)
        for dim, scale in zip(copy.dims, scales):
            dim.attach_scale(scale)

    def as_bytes(group):
        # Raw bytes 0 and 255 in place of the int32 counts, on the same
        # scale: valid target data with no gamut/1 form.
        counts = group["counts"]
        scale = counts.dims[0][0]
        counts.dims[0].detach_scale(scale)
        del group["counts"]
        group.create_dataset("counts", data=np.array([0, 255], dtype="u1")).dims[0].attach_scale(scale)

    def swap_dimensions(table):
        x, y = table.dims[0][0], table.dims[1][0]
        table.dims[0].detach_scale(x)
        table.dims[1].detach_scale(y)
        table.dims[1].attach_scale(x)
        table.dims[0].attach_scale(y)

    class Stored:
        type = "example.surface/1"

        def save(self):
            return {"column": ["wall", "coating"], "scale": -0., "description": None,
                    "counts": np.array([1, -2147483647], dtype="<i4"),
                    "empty": np.empty((0, 2), dtype="<f8"),
                    "lookup": {"active": True, "code": 2**53 + 1,
                               "table": np.array([[1., -0.], [3., 4.]])}}

    class NoParameters:
        type = "example.scalar/2"

        def save(self):
            return {}

    src, target, restored = (root / name for name in ("source.gamut", "model.nc", "restored.gamut"))
    with gamut.create_model(
            str(src), writer=WRITER, title="Surface response", portion_marking=MARKING,
            parameters={"plies": {"units": "1", "dtype": "int64", "lower": 1, "upper": 10}},
            arrays={"wall": {"units": "K", "role": "condition", "length": 1,
                             "lower": 250., "upper": 400.}},
            labels={"coating": {"role": "categorical", "categories": ["white", "grey", "black"]}},
            scalars={"force": {"units": "N", "model": "first", "output": "normal"},
                     "flux": {"units": "W m-2", "model": "second", "output": "heat"}}) as f:
        f.add_model("first", NoParameters(), ["plies"])
        f.add_model("second", Stored(), ["coating", "wall"], repr="coated plate")
    check(gamut.validate(str(src)).ok, "invalid original model fixture")
    before = stamp(src)
    _, receipt = succeeds("lift", src, target, NEW_ID, records=RECEIPT - {"copy_bytes"})
    succeeds("restore", src, target, restored, before[1], receipt["target_bytes"][1], records=RECEIPT)
    check(before == stamp(src) and gamut.validate(str(restored)).ok, "model restore")
    with h5py.File(target) as d:
        check(d.attrs["gamut_content"] == b"model" and d.attrs["revision"] == 1, "identity")
        check(d.attrs["marking"] == MARKING.encode(), "model marking")
        check(d["wall"].shape == (0, 1) and d["plies"].shape == (0,), "array or scalar")
        check(d["plies"].dtype == np.dtype("<i8"), "input type")
        check(d["coating"].attrs["gamut_labels"] == b"white/grey/black", "category order")
        first, second = (d["gamut_operators"][k] for k in ("first", "second"))
        check(not len(first["data"]) and not len(first["data"].attrs), "empty dictionary")
        check(second.attrs["inputs"] == b"coating/wall", "public input order")
        check(second.attrs["results"] == b"flux" and second.attrs["outputs"] == b"heat", "binding")
        np.testing.assert_equal(second["data/column"][:], [b"wall", b"coating"])
    with gamut.open(str(src)) as a, gamut.open(str(restored)) as b:
        for name in (None, "models/first", "models/second", "wall", "plies", "coating", "flux", "force"):
            check(a.describe(name) == b.describe(name), f"changed declaration {name}")
        check(a.categories("coating") == b.categories("coating"), "label table")
        check(b.model_numbers("first") == {}, "unexpected model data")
        nums = b.model_numbers("second")
        for key in ("counts", "empty"):
            actual, expected = nums[key], Stored().save()[key]
            check((actual.dtype, actual.shape, actual.tobytes()) ==
                  (expected.dtype, expected.shape, expected.tobytes()), key)
        check(nums["description"] is None and np.signbit(nums["scale"]), "null and signed zero")
        check(nums["lookup"]["active"] is True and nums["lookup"]["code"] == 2**53 + 1,
              "boolean or integer")
        check(nums["lookup"]["table"].tobytes() == Stored().save()["lookup"]["table"].tobytes(),
              "typed data")
    # Each altered target has its own valid receipt. Its declarations or
    # stored numbers no longer agree with the original.
    for key in ("inputs", "outputs", "type", "value", "marking", "bound",
                "columns", "dimensions", "missing_data", "extra_attribute", "bytes"):
        if FOR_READER != "3.0" and key in ("bytes", "dimensions"):
            continue
        altered, out = root / "altered.nc", root / "unused.gamut"
        shutil.copyfile(target, altered)
        with h5py.File(altered, "r+") as d:
            op = d["gamut_operators/second"]
            if key == "value":
                op["data/lookup/table"][0, 1] = 0.
            elif key == "bytes":
                as_bytes(op["data"])
            elif key == "columns":
                op["data/column"][:] = [b"coating", b"wall"]
            elif key == "dimensions":
                table = op["data/lookup/table"]
                swap_dimensions(table)
            elif key == "missing_data":
                del d["gamut_operators/first/data"]
            elif key == "extra_attribute":
                op["data/column"].attrs["comment"] = "order"
            elif key == "marking":
                d.attrs.modify("marking", MARKING.rstrip().encode())
            elif key == "bound":
                d["wall"].attrs.modify("gamut_lower", 251.)
            else:
                op.attrs.modify(key, {"inputs": b"wall/coating", "outputs": b"loss",
                                      "type": b"example.surface/2"}[key])
        prior = stamp(altered)
        message = "target differs from source model" if key in (
            "inputs", "outputs", "type", "value", "columns", "marking", "bound", "bytes") else None
        refused("restore", src, altered, out, before[1], prior[1], target=out, message=message)
        check(before == stamp(src) and prior == stamp(altered), f"{key}: changed an input")

    # Repacking an original array is allowed. The target writer and reader
    # agree that a nonempty array is contiguous, even inside a dictionary.
    chunked = root / "chunked.gamut"
    shutil.copyfile(src, chunked)
    with h5py.File(chunked, "r+") as f:
        chunked_table(f["models/second/lookup"])
    contiguous = root / "contiguous.nc"
    succeeds("lift", chunked, contiguous, NEW_ID, records=RECEIPT - {"copy_bytes"})
    if FOR_READER == "3.0":
        with h5py.File(contiguous, "r+") as f:
            group = f["gamut_operators/second/data/lookup"]
            check(group["table"].chunks is None, "nonempty target array is chunked")
            chunked_table(group)
        refused("restore", chunked, contiguous, out, stamp(chunked)[1], stamp(contiguous)[1],
                target=out)

    # A model can be valid for the original reader yet not representable
    # in full; one holding bytes is not valid at all. Preserve the original
    # even when the output path is occupied.
    blocked_model = root / "blocked.gamut"
    for key in ("trained_on", "annotation", "empty_description", "axes", "bytes"):
        shutil.copyfile(src, blocked_model)
        with h5py.File(blocked_model, "r+") as f:
            op = f["models/second"]
            if key == "bytes":
                as_bytes(op)
            elif key == "trained_on":
                f.attrs.create(key, b"parent", dtype=h5py.string_dtype("utf-8", 6))
            elif key == "annotation":
                op["column"].attrs["comment"] = np.bytes_("important")
            elif key == "empty_description":
                op.attrs.modify("repr", b"")
            else:
                table = op["lookup/table"]
                swap_dimensions(table)
        prior = stamp(blocked_model)
        if key == "trained_on":
            statuses, blocked = inspected(blocked_model)
            check(b"/" in blocked and statuses[(b"/", b"trained_on")] == "blocked",
                  "training reference dropped")
        refused("lift", blocked_model, out, NEW_ID, target=out, code=2)
        refused("lift", blocked_model, target, NEW_ID, target=target, code=2)
        check(stamp(blocked_model) == prior, f"changed {key} input")


def model_fields(root):
    # The model stores a fixed mesh for its output fields and never reads it.
    class Panel:
        type = "example.panel/1"

        def save(self):
            return {"gain": np.array([0.5, -0.])}

    fields = {"p": {"at": "node", "units": "Pa", "model": "fit", "output": "pressure"},
              "load": {"at": "cell", "units": "N", "model": "fit", "output": "force"}}

    def write(path, inputs, results):
        with gamut.create_model(
                str(path), writer=WRITER, mesh="shared", per="fixed",
                coordinates={"units": "m", "axes": 2},
                parameters={"alpha": {"units": "degree", "lower": -5., "upper": 10.}},
                fields=results,
                scalars={"drag": {"units": "N", "model": "fit", "output": "drag"}}) as f:
            f.set_mesh(np.array([[-0., 0.], [1., 0.], [1., 1.], [0., 1.], [2., 0.]]),
                       ([5, 9], [0, 3, 7], [1, 4, 2, 0, 1, 2, 3]))
            f.add_model("fit", Panel(), inputs)

    src, target, copy = (root / n for n in ("panel.gamut", "panel.nc", "panel-copy.gamut"))
    write(src, ["alpha"], fields)
    before = stamp(src)
    status, receipt = succeeds("lift", src, target, NEW_ID, records=RECEIPT - {"copy_bytes"})
    for path in (b"/mesh/coordinates", b"/mesh/node_fields/p", b"/mesh/cell_fields/load"):
        check(status[path, b""] == "preserved", path.decode())
    succeeds("restore", src, target, copy, before[1], receipt["target_bytes"][1], records=RECEIPT)
    check(stamp(src) == before and gamut.validate(str(copy)).ok, "model mesh restore")
    geometry = {"coordinates": "points", "cell_types": "cell_types",
                "cell_offsets": "cell_offsets", "cell_connectivity": "cell_nodes"}
    with h5py.File(src) as a, h5py.File(target) as b, h5py.File(copy) as c:
        check(a["mesh"].attrs["support_id"] == c["mesh"].attrs["support_id"], "mesh identity")
        np.testing.assert_equal(b["mesh"][:], np.arange(5))
        np.testing.assert_equal(b["gamut_cells_mesh"][:], np.arange(2))
        for part, name in geometry.items():
            x = a["mesh/" + part]
            for y in (b[f"gamut_{name}_mesh"], c["mesh/" + part]):
                check(y.dtype == x.dtype and y[:].tobytes() == x[:].tobytes(), part)
        op = b["gamut_operators/fit"]
        binding = dict(zip(op.attrs["results"].split(b"/"), op.attrs["outputs"].split(b"/"),
                           strict=True))
        check(binding == {b"p": b"pressure", b"load": b"force", b"drag": b"drag"}, "binding")
        check(op.attrs["inputs"] == b"alpha", "no geometry input")
        for name, where, scale in (("p", "node", "mesh"), ("load", "cell", "gamut_cells_mesh")):
            x, y, z = a[f"mesh/{where}_fields/{name}"], b[name], c[f"mesh/{where}_fields/{name}"]
            check(y.attrs["gamut_kind"] == where.encode() and y.attrs["gamut_support"] == b"mesh",
                  name + " association")
            check(y.dims[1][0] == b[scale] and z.dims[1][0] == c["mesh/" + where], name + " scale")
            check(x.shape == y.shape == z.shape and x.dtype == y.dtype == z.dtype, name + " type")
            check(x.attrs["units"] == y.attrs["units"] == z.attrs["units"], name + " units")
            for key in ("model", "output"):
                check(x.attrs[key] == z.attrs[key], f"{name} {key}")
    with gamut.open(str(src)) as a, gamut.open(str(copy)) as c:
        for name in (None, "models/fit", "alpha", "p", "load", "drag"):
            check(a.describe(name) == c.describe(name), f"changed declaration {name}")
        np.testing.assert_equal(a.get_points(), c.get_points())
        for x, y in zip(a.get_cells(), c.get_cells(), strict=True):
            np.testing.assert_equal(x, y)

    # Each altered target is valid with its own receipt but no longer the source.
    out = root / "unused.gamut"
    for key in ("points", "cells", "binding"):
        altered = root / "altered.nc"
        shutil.copyfile(target, altered)
        with h5py.File(altered, "r+") as f:
            if key == "points":
                f["gamut_points_mesh"][0, 0] = 0.                 # sign only
            elif key == "cells":
                f["gamut_cell_nodes_mesh"][:3] = [4, 2, 1]        # cyclic shift
            else:
                op = f["gamut_operators/fit"]
                results = op.attrs["results"].split(b"/")
                outputs = dict(zip(results, op.attrs["outputs"].split(b"/"), strict=True))
                outputs[b"p"], outputs[b"load"] = outputs[b"load"], outputs[b"p"]
                op.attrs.modify("outputs", b"/".join(outputs[r] for r in results))
        refused("restore", src, altered, out, before[1], stamp(altered)[1], target=out,
                message="target differs from source model")
    check(stamp(src) == before, "model mesh source changed")

    # A model reading the stored coordinates takes geometry as an input.
    reads = root / "reads.gamut"
    write(reads, ["alpha", "coordinates"], fields)
    status, _ = inspected(reads)
    check(status[b"/models/fit", b"inputs"] == "blocked", "a model reading coordinates")
    refused("lift", reads, out, NEW_ID, code=2, target=out)

    # A contract cannot drop an unused mesh or its labels.
    bare = root / "bare.gamut"
    write(bare, ["alpha"], {})
    labelled = root / "labelled.gamut"
    shutil.copyfile(src, labelled)
    with h5py.File(labelled, "r+") as f:
        zone = f.create_group("mesh/cell_labels").create_dataset("zone", data=np.array([1, 0], "<i4"))
        zone.dims[0].attach_scale(f["mesh/cell"])
    for model in (bare, labelled):
        status, _ = inspected(model)
        check(status[b"/mesh", b""] == "blocked", model.name)
        refused("lift", model, out, NEW_ID, code=2, target=out)


def common_axes(root):
    """A lifted model and a study lifted apart name the same array's axis alike."""
    class Fixed:
        type = "example.wall/1"

        def save(self):
            return {"gain": np.array([0.5, -0.])}

    wall = {"units": "K", "role": "condition", "length": 2, "lower": 250., "upper": 400.}
    model, study = root / "wall.gamut", root / "loads.gamut"
    with gamut.create_model(str(model), writer=WRITER, portion_marking=MARKING,
                            arrays={"wall": wall},
                            scalars={"force": {"units": "N", "model": "fit",
                                               "output": "normal"}}) as f:
        f.add_model("fit", Fixed(), ["wall"])
    # Another array of the same length sorts ahead of wall, and a scalar
    # holds the first ordinal axis name. Neither moves wall's axis.
    with gamut.create(str(study), writer=WRITER, portion_marking=MARKING,
                      arrays={"spar": {"units": "m", "length": 2}, "wall": wall},
                      scalars={"index_1": "N", "force": "N"}) as f:
        for i in range(2):
            f.add_run(dict(spar=[0.1, 0.2 + i], wall=[280., 310. + i], index_1=0.5 + i,
                           force=1. + i))
    originals = {p: stamp(p) for p in (model, study)}
    lifted, receipts = {}, {}
    for src, new_id in ((model, "wall-model-1"), (study, "loads-query-1")):
        lifted[src] = root / (src.stem + ".nc")
        _, receipts[src] = succeeds("lift", src, lifted[src], new_id,
                                    records=RECEIPT - {"copy_bytes"})
    with h5py.File(lifted[model]) as m, h5py.File(lifted[study]) as q:
        for f, new_id in ((m, "wall-model-1"), (q, "loads-query-1")):
            check(text(f.attrs["file_id"]) == new_id and f.attrs["revision"] == 1 and
                  "parent_revision" not in f.attrs, "lifted identity")
        check(text(m["wall"].attrs["gamut_axes"]) == text(q["wall"].attrs["gamut_axes"]) ==
              "wall_d1", "wall's axis differs between the lifts")
        check(m["wall_d1"].shape == q["wall_d1"].shape == (2,), "wall's axis length")
        check(text(q["spar"].attrs["gamut_axes"]) == "spar_d1", "spar's axis")
        check(text(q["spar_d1"].attrs["gamut_kind"]) == "index", "spar's axis kind")
        check(text(q["index_1"].attrs["gamut_kind"]) == "scalar" and
              "gamut_axes" not in q["index_1"].attrs, "index_1 stays a scalar")
        check({k for k in q if k.endswith("_d1")} == {"spar_d1", "wall_d1"}, "invented axes")

    def restore(src, target, out, **kw):
        source_hash = kw.pop("source_hash", originals[src][1])
        target_hash = kw.pop("target_hash", stamp(target)[1])
        args = ("restore", src, target, out, source_hash, target_hash)
        if kw.get("ok"):
            succeeds(*args, records=RECEIPT)
            with gamut.open(str(src)) as a, gamut.open(str(out)) as b:
                check(a.describe() == b.describe(), "study description")
                for name in ("wall", "force") + (("spar", "index_1") if src == study else ()):
                    check(a.describe(name) == b.describe(name), f"changed declaration {name}")
                if src == study:
                    for name in ("spar", "wall"):
                        check(a.get_array(name).tobytes() == b.get_array(name).tobytes(), name)
        else:
            refused(*args, target=out, message=kw.get("message"))

    for src in (model, study):
        restore(src, lifted[src], root / (src.stem + "-copy.gamut"), ok=True,
                target_hash=receipts[src]["target_bytes"][1])
    out = root / "unused.gamut"
    # Receipts of the other transfer.
    restore(study, lifted[study], out, target_hash=receipts[model]["target_bytes"][1],
            message="target differs from receipt")
    restore(study, lifted[study], out, source_hash=originals[model][1],
            message="source differs from receipt")

    def altered(src, edit):
        path = root / "altered.nc"
        shutil.copyfile(lifted[src], path)
        with h5py.File(path, "r+") as f:
            edit(f)
        return path

    def rename(names, revision=False):
        # Each pair has the same length, so every text keeps its stored width.
        def edit(f):
            for old, new in names.items():
                f.move(old, new)
                f[new].attrs.modify("NAME", np.bytes_(new))
            for name in ("spar", "wall"):
                if name in f:
                    axis = text(f[name].attrs["gamut_axes"])
                    f[name].attrs.modify("gamut_axes", np.bytes_(names.get(axis, axis)))
            if not revision and "revision" in f.attrs:
                del f.attrs["revision"]
        return edit

    def parent(f):
        f.attrs.modify("revision", np.int64(2))
        f.attrs.create("parent_revision", np.int64(1), dtype="<i8")

    def source_id(f):
        with h5py.File(study) as s:
            old = s.attrs["file_id"]
        del f.attrs["file_id"]
        f.attrs.create("file_id", old, dtype=h5py.string_dtype("utf-8", len(old)))

    differs = "target differs from source study"
    for edit, message in ((parent, differs), (lambda f: f.attrs.__delitem__("revision"), differs),
                          (rename({"wall_d1": "index_3"}), differs),
                          (rename({"spar_d1": "index_3", "wall_d1": "index_2"}), differs),
                          (rename({"spar_d1": "index_2", "wall_d1": "index_3"}, True), differs),
                          (source_id, "the target needs its own file ID")):
        restore(study, altered(study, edit), out, message=message)
    # A different mapping is not the content described by this lift.
    restore(study, altered(study, rename({"spar_d1": "index_2", "wall_d1": "index_3"})),
            out, message=differs)
    restore(model, altered(model, rename({"wall_d1": "index_1"}, True)),
            out, message="target differs from source model")
    for src in (model, study):
        check(stamp(src) == originals[src], f"{src.name} changed")

    # A name the file already uses is reported at the array, never renumbered.
    taken = root / "taken.gamut"
    with gamut.create(str(taken), writer=WRITER, arrays={"wall": wall},
                      scalars={"wall_d1": "N"}) as f:
        f.add_run(dict(wall=[280., 310.], wall_d1=1.))
    status, blocked = inspected(taken)
    check(blocked == {b"/wall"}, f"taken axis name: blocked {sorted(blocked)}")
    refused("lift", taken, out, NEW_ID, code=2, target=out)

    # The last three bytes of the axis name are the dimension suffix.
    for length in (125, 126):
        name = "w" * length
        path = root / f"array-{length}.gamut"
        with gamut.create(str(path), writer=WRITER, arrays={name: wall}, scalars={"load": "N"}) as f:
            f.add_run({name: [280., 310.], "load": 1.})
        if length == 125:
            target = root / "long-axis.nc"
            copy = root / "long-axis.gamut"
            _, receipt = succeeds("lift", path, target, NEW_ID, records=RECEIPT - {"copy_bytes"})
            with h5py.File(target) as f:
                check(text(f[name].attrs["gamut_axes"]) == name + "_d1", "axis name truncated")
            succeeds("restore", path, target, copy, receipt["source_bytes"][1],
                     receipt["target_bytes"][1], records=RECEIPT)
            with gamut.open(str(copy)) as f:
                check(np.array_equal(f.get_array(name), [[280., 310.]]), "long name round trip")
        else:
            _, blocked = inspected(path)
            check(blocked == {b"/" + name.encode()}, f"axis name limit: blocked {sorted(blocked)}")
            refused("lift", path, out, NEW_ID, code=2, target=out)


if __name__ == "__main__":
    groups = sys.argv[3:] or ["tables", "points", "cells", "models"]
    for group in groups:
        if group == "tables":
            tables()
        elif group == "points":
            with tempfile.TemporaryDirectory() as tmp:
                point_sets(Path(tmp))
            print("point migration: ok")
        elif group == "models":
            with tempfile.TemporaryDirectory() as tmp:
                model_declarations(Path(tmp))
                model_fields(Path(tmp))
                common_axes(Path(tmp))
            print("model migration: ok")
        elif group == "cells":
            with tempfile.TemporaryDirectory() as tmp:
                declared_precision(Path(tmp))
                fixed_mesh(Path(tmp))
                moving_mesh(Path(tmp))
                changing_mesh(Path(tmp))
            print("cell migration: ok")
        else:
            raise SystemExit(__doc__)
