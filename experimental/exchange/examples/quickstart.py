"""Three scalar observations, no supports: write a gamut-draft/2 study,
reopen it, and read the row IDs, values and units back unchanged.

    python3 quickstart.py LIBRARY [--out NEW_DIR]
"""

from __future__ import annotations

import argparse
import contextlib
import os
import tempfile

import numpy as np

from exchange_ctypes import QUANTITIES, Library, safe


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


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("library", help="the built library, e.g. build/libgamut3.dylib")
    parser.add_argument("--out", help="a new directory to keep the file in")
    args = parser.parse_args()
    lib = Library(args.library)

    # Row IDs are int64 and stay exact: 2**53 + 1 is not a float64.
    rows = np.array([7, 2**53 + 1, 12], dtype=np.int64)
    pressure = np.array([101.3, 99.8, 100.4], dtype=np.float64)

    with output_dir(args.out) as folder:
        path = os.path.join(folder, "observations.nc")
        with lib.new_study() as study:
            study.set_text("file_id", "quickstart")
            study.set_revision(1)
            study.set_rows(rows)
            study.add_quantity("inlet_pressure", "kPa", pressure)
            notice = study.create(path)
        print(f"wrote observations.nc ({lib.format})")
        if notice:
            print(f"  library notice: {safe(notice)}")

        with lib.open_study(path) as study:
            file_id, (revision, _) = study.text("file_id"), study.revision()
            ids = study.rows()
            names = study.names(QUANTITIES)
            units, support, values = study.quantity("inlet_pressure")
            print(f"study {safe(file_id)} revision {revision}, {ids.size} rows")
            for row_id, value in zip(ids, values):
                print(f"  row {int(row_id)}: inlet_pressure {float(value)} {safe(units)}")

        same = (file_id == "quickstart" and revision == 1
                and names == ["inlet_pressure"] and support is None and units == "kPa"
                and np.array_equal(ids, rows) and np.array_equal(values, pressure))
        if not same:
            raise SystemExit("quickstart: the file did not read back as written")
        print("read back exactly")
        if args.out is not None:
            print(f"kept in {safe(os.path.abspath(folder))}")


if __name__ == "__main__":
    main()
