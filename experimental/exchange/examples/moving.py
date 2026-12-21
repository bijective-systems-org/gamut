"""Two changing supports: each row selects its own wall and probe sites.
Write the study, ask which samples belong to rows 42 and 11, then add a
row whose batch brings a new wall instance and a reordered probe catalog.

    python3 moving.py LIBRARY [--out NEW_DIR]

The numbers are manufactured for the example, not measurements. Checks
raise SystemExit, so they also run under python -O.
"""

from __future__ import annotations

import argparse
import contextlib
import os
import tempfile

import numpy as np

from exchange_ctypes import PRESENT, QUANTITIES, SUPPORTS, Library, safe

MARKING = "EXAMPLE DATA - manufactured values"
STUDY_ID = "moving-wall"
ROWS = np.array([11, 42, 85], dtype=np.int64)

# wall: instance 7 has sites 1 and 2, instance 3 has sites 1, 2 and 3.
# Rows 11, 42 and 85 select catalog positions 0, 1 and 0.
WALL = dict(
    instance_ids=np.array([7, 3], dtype=np.int64),
    geometry=np.array([0, 2, 5], dtype=np.int64),
    site_ids=np.array([1, 2, 1, 2, 3], dtype=np.int64),
    points=np.array([[0.0, 0.0], [1.0, 0.0],
                     [0.0, 0.0], [0.5, 0.0], [1.0, 0.0]]),
    selectors=np.array([0, 1, 0], dtype=np.int64))
# T_wall in K, one value per sample: row 11, then row 42, then row 85.
T_WALL = np.array([300.0, 301.0, 310.0, 310.5, 311.0, 320.0, 321.0])

# probes: instance 4 has sites 10, 11 and 12, instance 9 has site 20.
PROBES = dict(
    instance_ids=np.array([4, 9], dtype=np.int64),
    geometry=np.array([0, 3, 4], dtype=np.int64),
    site_ids=np.array([10, 11, 12, 20], dtype=np.int64),
    points=np.array([[0.2, 0.5], [0.5, 0.5], [0.8, 0.5], [0.5, 0.8]]),
    selectors=np.array([0, 1, 0], dtype=np.int64))
# p_probes in kPa, one value per sample.
P_PROBES = np.array([101.0, 101.5, 102.0, 99.5, 100.0, 100.25, 100.5])

# Revision 2 adds row 97. Its batch lists wall instances 5 (new) and 3, and
# the probe instances in the other order, instance 4's sites as 12, 10, 11.
BATCH_ROWS = np.array([97], dtype=np.int64)
BATCH_WALL = dict(
    instance_ids=np.array([5, 3], dtype=np.int64),
    geometry=np.array([0, 4, 7], dtype=np.int64),
    site_ids=np.array([1, 2, 3, 4, 1, 2, 3], dtype=np.int64),
    points=np.array([[0.0, 0.0], [0.25, 0.0], [0.75, 0.0], [1.0, 0.0],
                     [0.0, 0.0], [0.5, 0.0], [1.0, 0.0]]),
    selectors=np.array([0], dtype=np.int64))
BATCH_T_WALL = np.array([330.0, 330.25, 330.75, 331.0])
BATCH_PROBES = dict(
    instance_ids=np.array([9, 4], dtype=np.int64),
    geometry=np.array([0, 1, 4], dtype=np.int64),
    site_ids=np.array([20, 12, 10, 11], dtype=np.int64),
    points=np.array([[0.5, 0.8], [0.8, 0.5], [0.2, 0.5], [0.5, 0.5]]),
    selectors=np.array([1], dtype=np.int64))
BATCH_P_PROBES = np.array([98.0, 97.0, 97.5])  # sites 12, 10, 11

FIELDS = {"wall": ("T_wall", "K"), "probes": ("p_probes", "kPa")}


@contextlib.contextmanager
def output_dir(path: str | None):
    """A new directory at `path` that is kept, or a temporary one removed
    afterwards. An existing path is refused, never reused."""
    if path is None:
        with tempfile.TemporaryDirectory(prefix="gamut-draft-") as tmp:
            yield tmp
    else:
        os.mkdir(path)
        yield path


def check(ok: bool, what: str) -> None:
    if not ok:
        raise SystemExit(f"moving: check failed: {what}")
    print(f"  ok: {what}")


def build(study, rows, wall, t_wall, probes, p_probes) -> None:
    study.set_text("marking", MARKING)
    study.set_rows(rows)
    study.add_changing_support("wall", "m", **wall)
    study.add_changing_support("probes", "m", **probes)
    study.add_quantity("T_wall", "K", t_wall, "wall")
    study.add_quantity("p_probes", "kPa", p_probes, "probes")


def by_row(study, support: str, rows: np.ndarray) -> list[tuple]:
    """For each requested row, in the requested order: (row ID, instance ID,
    site IDs, points, values, reason codes) of the support's field."""
    field, expected_units = FIELDS[support]
    if study.describe(field)[0] != expected_units:
        raise ValueError(f"{field} must be in {expected_units}")
    block = study.changing_block(field, support, rows)
    _, instance_ids, geometry, site_ids, points = study.catalog(support)
    position = {int(ident): i for i, ident in enumerate(instance_ids)}
    out = []
    for k, (row_id, instance) in enumerate(zip(rows, block.instance_ids, strict=True)):
        at = position[int(instance)]
        sites = slice(geometry[at], geometry[at + 1])
        samples = slice(block.row_offsets[k], block.row_offsets[k + 1])
        out.append((int(row_id), int(instance), site_ids[sites], points[sites],
                    block.values[samples], block.reasons[samples]))
    return out


def show(support: str, rows_read: list[tuple]) -> None:
    field, units = FIELDS[support]
    for row_id, instance, sites, _, values, _ in rows_read:
        print(f"  {support} row {row_id}: instance {instance}, sites "
              f"{' '.join(str(int(s)) for s in sites)}, {field} "
              f"{' '.join(f'{v:.2f}' for v in values)} {units}")


def site_value(rows_read: list[tuple], row_id: int, site_id: int):
    """(instance ID, point, value, code) at one site of one row, found by ID."""
    for got_row, instance, sites, points, values, reasons in rows_read:
        if got_row == row_id:
            at = np.flatnonzero(sites == site_id)
            if at.size != 1:
                return None
            j = int(at[0])
            point = (float(points[j, 0]), float(points[j, 1]))
            return instance, point, float(values[j]), int(reasons[j])
    return None


def write(lib: Library, path: str) -> None:
    with lib.new_study() as study:
        study.set_text("file_id", STUDY_ID)
        study.set_revision(1)
        build(study, ROWS, WALL, T_WALL, PROBES, P_PROBES)
        notice = study.create(path)
    print(f"  published moving-r1.nc ({lib.format})")
    if notice:
        print(f"  library notice: {safe(notice)}")


def read_back(study) -> None:
    file_id, (revision, _) = study.text("file_id"), study.revision()
    print(f"  study {safe(file_id)} revision {revision}, rows "
          f"{', '.join(str(int(r)) for r in study.rows())}")
    info = {}
    for name in study.names(SUPPORTS):
        info[name] = study.support_info(name)
        kind, units, instances, sites, samples = info[name]
        print(f"  support {safe(name)}: {kind}, {instances} instances, {sites} stored sites, "
              f"{samples} samples, points in {safe(units)}")
    shapes = {}
    for name in study.names(QUANTITIES):
        units, support, dims = study.describe(name)
        shapes[name] = (units, support, dims)
        print(f"  quantity {safe(name)} in {safe(units)}: "
              f"{', '.join(f'{role} of {safe(d)} {n}' for role, d, n in dims)}")
    catalogs = {name: study.catalog(name) for name in ("wall", "probes")}
    check(file_id == STUDY_ID and revision == 1 and study.text("marking") == MARKING
          and np.array_equal(study.rows(), ROWS)
          and info == {"probes": ("changing", "m", 2, 4, 7), "wall": ("changing", "m", 2, 5, 7)}
          and all(np.array_equal(catalogs[n][k + 1], spec[key])
                  for n, spec in (("wall", WALL), ("probes", PROBES))
                  for k, key in enumerate(("instance_ids", "geometry", "site_ids", "points")))
          and shapes == {"T_wall": ("K", "wall", [("samples", "wall", 7)]),
                         "p_probes": ("kPa", "probes", [("samples", "probes", 7)])},
          "supports, catalogs and quantities as written")

    # The row at each sample position, from the row offsets the library holds.
    rows = study.rows()
    for support, want_offsets, want_ids in (("wall", [0, 2, 5, 7], [7, 3, 7]),
                                            ("probes", [0, 3, 4, 7], [4, 9, 4])):
        field, _ = FIELDS[support]
        block = study.changing_block(field, support, rows)
        chosen, offsets = block.instance_ids, block.row_offsets
        labels = np.repeat(rows, np.diff(offsets))
        print(f"  {support} samples by row: {' '.join(str(int(r)) for r in labels)}")
        check(np.array_equal(offsets, want_offsets) and np.array_equal(chosen, want_ids),
              f"{support} row offsets {' '.join(str(int(o)) for o in offsets)}, "
              f"instances {' '.join(str(int(i)) for i in chosen)}")
        expected = T_WALL if support == "wall" else P_PROBES
        check(np.array_equal(block.values, expected) and not block.reasons.any(),
              f"every {support} value read back exactly")


def query(study, wanted: np.ndarray) -> dict[str, list[tuple]]:
    result = {support: by_row(study, support, wanted) for support in ("wall", "probes")}
    for support, rows_read in result.items():
        show(support, rows_read)
    return result


def check_query(result: dict[str, list[tuple]], when: str) -> None:
    wall, probes = result["wall"], result["probes"]
    check([r[:2] for r in wall] == [(42, 3), (11, 7)]
          and [r[:2] for r in probes] == [(42, 9), (11, 4)],
          f"{when}: rows 42 then 11, instances 3 7 and 9 4")
    check(site_value(wall, 42, 2) == (3, (0.5, 0.0), 310.5, PRESENT),
          f"{when}: row 42, wall site 2 at (0.5, 0) reads 310.50 K")


def revise(lib: Library, base, path: str) -> None:
    with lib.new_study() as batch:
        build(batch, BATCH_ROWS, BATCH_WALL, BATCH_T_WALL, BATCH_PROBES, BATCH_P_PROBES)
        added, notice = base.create_revision(batch, 2, path)
    print(f"  published moving-r2.nc, {added} row added")
    if notice:
        print(f"  library notice: {safe(notice)}")
    check(added == 1, "one row added")


def check_revision(study) -> None:
    revision, parent = study.revision()
    walls, probes = study.catalog("wall"), study.catalog("probes")
    check(study.text("file_id") == STUDY_ID and revision == 2 and parent == 1
          and study.text("marking") == MARKING
          and np.array_equal(study.rows(), [11, 42, 85, 97])
          and np.array_equal(walls[1], [7, 3, 5]) and np.array_equal(walls[2], [0, 2, 5, 9])
          and np.array_equal(probes[1], [4, 9])
          and np.array_equal(probes[3], PROBES["site_ids"]),
          "catalogs wall 7 3 5 and probes 4 9, the base's order kept")
    new = np.array([97], dtype=np.int64)
    wall97, probes97 = by_row(study, "wall", new), by_row(study, "probes", new)
    show("wall", wall97)
    show("probes", probes97)
    check(wall97[0][1] == 5 and probes97[0][1] == 4
          and np.array_equal(wall97[0][4], BATCH_T_WALL)
          and np.array_equal(probes97[0][2], [10, 11, 12])
          and np.array_equal(probes97[0][4], [97.0, 97.5, 98.0]),
          "row 97 selects wall instance 5 and probes instance 4, its values moved by site ID")
    check(site_value(probes97, 97, 12) == (4, (0.8, 0.5), 98.0, PRESENT),
          "row 97, probes site 12 at (0.8, 0.5) reads 98.00 kPa")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("library", help="the built library, e.g. build/libgamut3.dylib")
    parser.add_argument("--out", help="a new directory to keep the files in")
    args = parser.parse_args()
    lib = Library(args.library)
    wanted = np.array([42, 11], dtype=np.int64)

    with output_dir(args.out) as folder:
        first = os.path.join(folder, "moving-r1.nc")
        second = os.path.join(folder, "moving-r2.nc")
        print("1. moving-r1.nc: rows 11, 42 and 85 on changing supports wall and probes")
        write(lib, first)
        with lib.open_study(first) as study:
            print("2. reopened, what the file declares")
            read_back(study)
            print("3. the samples of rows 42 and 11, in that order")
            original = query(study, wanted)
            check_query(original, "revision 1")
            print("4. moving-r2.nc: row 97 with a new wall instance and reordered probes")
            revise(lib, study, second)
        with lib.open_study(second) as study:
            check_revision(study)
            print("5. rows 42 and 11 in revision 2")
            updated = query(study, wanted)
            check_query(updated, "revision 2")
            for name in original:
                pairs = zip(original[name], updated[name], strict=True)
                check(all(np.array_equal(a, b) for left, right in pairs
                          for a, b in zip(left, right, strict=True)),
                      f"{name} sites, points, values and reasons unchanged for both rows")
        print("all checks passed")
        if args.out is not None:
            print(f"kept in {safe(os.path.abspath(folder))}")


if __name__ == "__main__":
    main()
