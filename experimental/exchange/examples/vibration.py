"""A bench vibration study without a mesh: write fixed frequency and
direction axes with one withheld value, reopen the file, and read a
selected block by row ID, coordinate and label.

    python3 vibration.py LIBRARY [--out NEW_DIR]

The numbers are manufactured for the example, not measurements. Checks
raise SystemExit, so they also run under python -O.
"""

from __future__ import annotations

import argparse
import contextlib
import os
import tempfile

import numpy as np

from exchange_ctypes import AXES, PRESENT, QUANTITIES, REASON_NAMES, WITHHELD, Library, safe

MARKING = "EXAMPLE DATA - manufactured values"
STUDY_ID = "vibration-bench"

ROWS = np.array([11, 42], dtype=np.int64)
FREQUENCY = np.array([50.0, 20.0, 80.0])  # Hz, in this order, not sorted
DIRECTION = ["axial", "lateral"]
# drive in N, [row, direction].
DRIVE = np.array([[12.50, 4.00],
                  [15.00, 6.25]])
# response in mm, [row, frequency, direction]. Row 11 at 20 Hz lateral is
# withheld. Row 42 at 20 Hz lateral is a measured zero.
RESPONSE = np.array([[[0.42, 0.18], [1.36, np.nan], [0.21, 0.07]],
                     [[0.51, 0.22], [1.64, 0.00], [0.26, 0.09]]])
REASONS = np.zeros(RESPONSE.shape, dtype=np.uint8)
REASONS[0, 1, 1] = WITHHELD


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
        raise SystemExit(f"vibration: check failed: {what}")
    print(f"  ok: {what}")


def write(lib: Library, path: str) -> None:
    with lib.new_study() as study:
        study.set_text("file_id", STUDY_ID)
        study.set_revision(1)
        study.set_text("marking", MARKING)
        study.set_rows(ROWS)
        study.add_coordinate_axis("frequency", "Hz", FREQUENCY)
        study.add_label_axis("direction", DIRECTION)
        study.add_quantity_on_axes("drive", "N", DRIVE, ["direction"])

        # A response missing the 80 Hz plane has the wrong shape. It is
        # refused before the library reads it.
        short = np.ascontiguousarray(RESPONSE[:, :2, :])
        try:
            study.add_quantity_on_axes("response", "mm", short, ["frequency", "direction"],
                                       reasons=np.ascontiguousarray(REASONS[:, :2, :]))
        except ValueError as e:
            print(f"  refused: {safe(str(e))}")
            refused = True
        else:
            refused = False
        check(refused and study.names(QUANTITIES) == ["drive"],
              "a short response is refused, nothing added")

        study.add_quantity_on_axes("response", "mm", RESPONSE, ["frequency", "direction"],
                                   reasons=REASONS)
        notice = study.create(path)
    print(f"  published vibration.nc ({lib.format})")
    if notice:
        print(f"  library notice: {safe(notice)}")


def read_back(study) -> None:
    file_id, (revision, _) = study.text("file_id"), study.revision()
    rows = study.rows()
    print(f"  study {safe(file_id)} revision {revision}, rows "
          f"{', '.join(str(int(r)) for r in rows)}")
    print(f"  marking (authored): {safe(study.text('marking') or '')}")
    axes = {}
    for name in study.names(AXES):
        kind, units, positions = study.axis(name)
        axes[name] = (kind, units, positions)
        shown = ", ".join(f"{p:g}" if kind == "coordinates" else safe(p) for p in positions)
        print(f"  axis {safe(name)}: {kind} {shown}" + (f" in {safe(units)}" if units else ""))
    shapes = {}
    for name in study.names(QUANTITIES):
        units, support, dims = study.describe(name)
        shapes[name] = (units, support, dims)
        print(f"  quantity {safe(name)} in {safe(units)}: "
              f"{', '.join(f'{safe(d)} {n}' for _, d, n in dims)}")

    check(file_id == STUDY_ID and revision == 1 and np.array_equal(rows, ROWS)
          and axes["frequency"][:2] == ("coordinates", "Hz")
          and np.array_equal(axes["frequency"][2], FREQUENCY)
          and axes["direction"] == ("labels", "", DIRECTION)
          and shapes == {
              "drive": ("N", None, [("row", "row", 2), ("axis", "direction", 2)]),
              "response": ("mm", None, [("row", "row", 2), ("axis", "frequency", 3),
                                        ("axis", "direction", 2)])},
          "rows, axes and quantities as written")

    drive, drive_reasons = study.block("drive", ROWS)
    response, reasons = study.block("response", ROWS)
    check(np.array_equal(drive, DRIVE) and not drive_reasons.any()
          and np.array_equal(reasons, REASONS)
          and np.array_equal(response, RESPONSE, equal_nan=True),
          "every value and reason code read back exactly")


def select(study) -> None:
    # Positions follow the producer's order, so 20 Hz is found by value.
    _, hz, frequency = study.axis("frequency")
    _, _, direction = study.axis("direction")
    at_20 = np.flatnonzero(frequency == 20.0)
    lateral = [k for k, label in enumerate(direction) if label == "lateral"]
    check(hz == "Hz" and at_20.size == 1 and len(lateral) == 1,
          "20 Hz and lateral each name one position")
    f, d = int(at_20[0]), lateral[0]
    print(f"  20 Hz is frequency position {f}, lateral is direction position {d}")

    wanted = np.array([42, 11], dtype=np.int64)
    values, reasons = study.block("response", wanted, {"frequency": (f, 1), "direction": (d, 1)})
    check(values.shape == (2, 1, 1) and reasons.shape == (2, 1, 1),
          f"block shape {values.shape}, rows in the requested order")
    units = study.describe("response")[0]
    for row_id, value, code in zip(wanted, values[:, 0, 0], reasons[:, 0, 0]):
        if code == PRESENT:
            print(f"  row {int(row_id)}: {value:.2f} {safe(units)}, present")
        else:
            print(f"  row {int(row_id)}: no value, {REASON_NAMES[int(code)]} (code {int(code)})")
    check(values[0, 0, 0] == 0.0 and reasons[0, 0, 0] == PRESENT
          and np.isnan(values[1, 0, 0]) and reasons[1, 0, 0] == WITHHELD,
          "row 42 is a measured 0.00 mm, row 11 is withheld")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("library", help="the built library, e.g. build/libgamut.dylib")
    parser.add_argument("--out", help="a new directory to keep the file in")
    args = parser.parse_args()
    lib = Library(args.library)

    with output_dir(args.out) as folder:
        path = os.path.join(folder, "vibration.nc")
        print("1. vibration.nc: rows 11 and 42, frequency and direction axes")
        write(lib, path)
        with lib.open_study(path) as study:
            print("2. reopened, what the file declares")
            read_back(study)
            print("3. response at 20 Hz lateral for rows 42 and 11")
            select(study)
        print("all checks passed")
        if args.out is not None:
            print(f"kept in {safe(os.path.abspath(folder))}")


if __name__ == "__main__":
    main()
