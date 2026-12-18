"""The size of a file appended one row at a time, closed and reopened for
each append.

    python bench/append_space.py WORK_DIR RESULT.json [--rows 3000] [--seeds 9]

A run table of 20 float64 columns (one parameter, 19 scalars) gets ROWS
appends of one row each, of random values uniform in [0, 1), which gzip
and shuffle shrink little. Gamut writes it first, each append in a session
of its own, and then the same rows in one session, the size they take
written at once. The size of an appended file depends on the values (how
much each rewritten chunk shrinks), so the appended Gamut file is made again
for each of SEEDS sets of values, seeds 0 to SEEDS - 1, and every size is
kept; the other files use seed 0. Then h5py makes the same appends to datasets with the
layout read from Gamut's file: every dataset that grows with the rows (the
columns and the row ids), with its chunk shape, filters and fill time. The
h5py files differ only in free-space handling: HDF5's default, which
forgets the space a rewritten chunk leaves when the file closes, and
persistent tracking, the setting Gamut creates files with (SPEC.md section
11.4). Both use Gamut's library version bounds, earliest to 1.10. The h5py
appends run again with chunks of 32768 entries, the chunk section 11.4
gives an 8-byte column without its cap of 512. Every file is read back and
compared with the values written. The result holds each file's size, the
bytes its chunks take, the free space it tracks for reuse, and its
free-space settings as the file states them. The files are written in a
folder of their own inside WORK_DIR, removed at the end.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import sys
import tempfile
import time

import h5py
import numpy as np

import gamut

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from common import machine  # noqa: E402

COLUMNS = [f"c{k:02d}" for k in range(20)]
UNCAPPED = 262144 // 8      # section 11.4's T / b for 8-byte entries, without the cap of 512
STRATEGIES = {h5py.h5f.FSPACE_STRATEGY_FSM_AGGR: "FSM_AGGR", h5py.h5f.FSPACE_STRATEGY_PAGE: "PAGE",
              h5py.h5f.FSPACE_STRATEGY_AGGR: "AGGR", h5py.h5f.FSPACE_STRATEGY_NONE: "NONE"}
FILL_TIMES = {h5py.h5d.FILL_TIME_ALLOC: "alloc", h5py.h5d.FILL_TIME_NEVER: "never",
              h5py.h5d.FILL_TIME_IFSET: "ifset"}
FILL_VALUES = {h5py.h5d.FILL_VALUE_UNDEFINED: "undefined", h5py.h5d.FILL_VALUE_DEFAULT: "default",
               h5py.h5d.FILL_VALUE_USER_DEFINED: "user-defined"}
ALLOC_TIMES = {h5py.h5d.ALLOC_TIME_EARLY: "early", h5py.h5d.ALLOC_TIME_LATE: "late",
               h5py.h5d.ALLOC_TIME_INCR: "incremental"}


def core_hdf5() -> str | None:
    """The HDF5 linked into the core, from the version string every HDF5
    build carries for `strings` to find; None for a core that links a
    shared HDF5."""
    with open(gamut.library_path(), "rb") as fh:
        found = re.search(rb"HDF5 library version: ([0-9]+\.[0-9]+\.[0-9]+[^\x00\s]*)", fh.read())
    return found.group(1).decode() if found else None


def hardware(info: dict) -> dict:
    """machine() reads the processor and memory on macOS only; on Linux the
    same keys come from /proc and sysconf."""
    if sys.platform.startswith("linux") and "cpu" not in info:
        with open("/proc/cpuinfo") as fh:
            names = re.findall(r"^model name\s*:\s*(.+)$", fh.read(), re.M)
        info["cpu"] = names[0].strip() if names else ""
        info["memory_bytes"] = str(os.sysconf("SC_PAGE_SIZE") * os.sysconf("SC_PHYS_PAGES"))
        info["cores"] = str(os.cpu_count())
    return info


def growing(f: h5py.File) -> dict[str, h5py.Dataset]:
    """The datasets whose first axis is unlimited: those an append extends."""
    found = {}

    def visit(name: str, obj) -> None:
        if isinstance(obj, h5py.Dataset) and obj.maxshape[:1] == (None,):
            found[name] = obj
    f.visititems(visit)
    return found


def layout_of(d: h5py.Dataset) -> dict:
    plist = d.id.get_create_plist()
    filters = [plist.get_filter(i) for i in range(plist.get_nfilters())]
    return {"dtype": d.dtype.str, "maxshape": list(d.maxshape), "chunks": list(d.chunks),
            "filters": [[code, flags, list(values), name.decode()]
                        for code, flags, values, name in filters],
            "fill_time": FILL_TIMES[plist.get_fill_time()],
            "fill_value": FILL_VALUES[plist.fill_value_defined()],
            "alloc_time": ALLOC_TIMES[plist.get_alloc_time()]}


def describe(path: str, seconds: float) -> dict:
    with h5py.File(path, "r") as f:
        plist = f.id.get_create_plist()
        strategy, persist, threshold = plist.get_file_space_strategy()
        sets = growing(f).values()
        return {"bytes": os.path.getsize(path),
                "chunk_bytes": sum(d.id.get_storage_size() for d in sets),
                "free_bytes": f.id.get_freespace(),
                "chunk_entries": sorted({d.chunks[0] for d in sets}),
                "free_space": {"strategy": STRATEGIES[strategy], "persist": bool(persist),
                               "threshold": int(threshold)},
                "superblock": plist.get_version()[0], "seconds": round(seconds, 1)}


def write_gamut(path: str, values: np.ndarray, reopen: bool) -> float:
    start = time.perf_counter()
    declared = {"writer": "bench/append_space.py", "parameters": {COLUMNS[0]: "1"},
                "scalars": {name: "1" for name in COLUMNS[1:]}}
    if reopen:
        with gamut.create(path, **declared):
            pass
        for row in values:
            with gamut.open(path, "a") as study:
                study.add_run(dict(zip(COLUMNS, row.tolist())))
    else:
        with gamut.create(path, **declared) as study:
            study.add_runs({name: values[:, k] for k, name in enumerate(COLUMNS)})
    seconds = time.perf_counter() - start
    with gamut.open(path) as study:
        assert np.array_equal(study.get_row_ids(), np.arange(len(values)))
        table = study.table(COLUMNS)
    assert all(np.array_equal(table[name], values[:, k]) for k, name in enumerate(COLUMNS))
    assert gamut.validate(path).ok
    return seconds


def write_h5py(path: str, values: np.ndarray, layout: dict, chunk: int | None,
               persist: bool) -> float:
    start = time.perf_counter()
    space = {"fs_strategy": "fsm", "fs_persist": True, "fs_threshold": 1} if persist else {}
    with h5py.File(path, "w", libver=("earliest", "v110"), **space) as f:
        for name, d in layout.items():
            (_, _, _, first), (_, _, (level,), second) = d["filters"]
            assert (first, second) == ("shuffle", "deflate"), d["filters"]
            made = f.create_dataset(name, shape=(0,), maxshape=(None,), dtype=d["dtype"],
                                    chunks=(chunk or d["chunks"][0],), shuffle=True,
                                    compression="gzip", compression_opts=level,
                                    fill_time=d["fill_time"], track_times=False)
            # The same layout as Gamut's dataset, but for the chunk asked for.
            assert layout_of(made) == {**d, "chunks": [chunk or d["chunks"][0]]}, name
    columns = {name: values[:, k] for k, name in enumerate(COLUMNS)}
    columns["row"] = np.arange(len(values), dtype=np.int64)
    assert set(columns) == set(layout), sorted(layout)
    for i in range(len(values)):
        with h5py.File(path, "r+") as f:
            for name in layout:
                f[name].resize((i + 1,))
                f[name][i] = columns[name][i]
    seconds = time.perf_counter() - start
    with h5py.File(path, "r") as f:
        assert all(np.array_equal(f[name][:], columns[name]) for name in layout)
    return seconds


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("work")
    ap.add_argument("result")
    ap.add_argument("--rows", type=int, default=3000)
    ap.add_argument("--seeds", type=int, default=9,
                    help="sets of random values for the appended Gamut file (seeds 0 to SEEDS - 1)")
    args = ap.parse_args()
    values = np.random.default_rng(0).random((args.rows, len(COLUMNS)))
    result: dict = {"case": "append_space", "machine": hardware(machine()),
                    "hdf5": {"core": core_hdf5(), "h5py": h5py.version.hdf5_version},
                    "shape": {"appends": args.rows, "rows_per_append": 1,
                              "columns": len(COLUMNS), "dtype": "float64",
                              "values": "uniform random in [0, 1), numpy default_rng(seed); seed 0 "
                                        "but for gamut_by_seed",
                              "reopened": "for each append"}}
    files: dict = {}
    os.makedirs(args.work, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="gamut-append-space-", dir=args.work) as d:
        path = os.path.join(d, "gamut.gamut")
        files["gamut"] = describe(path, write_gamut(path, values, reopen=True))
        print("gamut", json.dumps(files["gamut"]), flush=True)
        once = os.path.join(d, "gamut_one_session.gamut")
        files["gamut_one_session"] = describe(once, write_gamut(once, values, reopen=False))
        print("gamut_one_session", json.dumps(files["gamut_one_session"]), flush=True)
        by_seed = [{"seed": 0, **files["gamut"]}]
        for seed in range(1, args.seeds):
            other = np.random.default_rng(seed).random((args.rows, len(COLUMNS)))
            again = os.path.join(d, f"gamut_seed{seed}.gamut")
            by_seed.append({"seed": seed, **describe(again, write_gamut(again, other, reopen=True))})
            print("gamut seed", seed, json.dumps(by_seed[-1]), flush=True)
            os.remove(again)
        result["gamut_by_seed"] = by_seed
        with h5py.File(path, "r") as f:
            layout = {name: layout_of(ds) for name, ds in growing(f).items()}
        shared: dict = {}
        for name, one in layout.items():
            shared.setdefault(json.dumps(one, sort_keys=True), []).append(name)
        result["layout"] = [{"datasets": names, **json.loads(key)} for key, names in shared.items()]
        result["raw_bytes"] = sum(args.rows * np.dtype(one["dtype"]).itemsize
                                  for one in layout.values())
        for chunk in (None, UNCAPPED):
            for persist in (False, True):
                name = "h5py_" + ("persistent" if persist else "default") + \
                       (f"_{chunk}" if chunk else "")
                path = os.path.join(d, name + ".h5")
                files[name] = describe(path, write_h5py(path, values, layout, chunk, persist))
                print(name, json.dumps(files[name]), flush=True)
    result["files"] = files
    with open(args.result, "w") as fh:
        json.dump(result, fh, indent=1)


if __name__ == "__main__":
    main()
