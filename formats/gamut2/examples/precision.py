"""Compare two results with equal values and different precision declarations."""

import argparse
from pathlib import Path

import numpy as np

from exchange_ctypes import Library, safe
from quickstart import output_dir


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library")
    parser.add_argument("--out", help="a new directory for the study")
    args = parser.parse_args()
    lib = Library(args.library)

    with output_dir(args.out) as folder:
        path = Path(folder) / "pressure.nc"
        pressure = np.array([1.25, 1.5])
        with lib.new_study() as study:
            study.set_rows(np.array([8, 12], dtype=np.int64))
            study.add_quantity("inlet", "kPa", pressure)
            study.add_quantity("outlet", "kPa", pressure)
            # Only the inlet solver reported using BitRound.
            study.set_round_bits("inlet", 2)
            notice = study.create(path)
            if notice:
                print(safe(notice))

        with lib.open_study(path) as study:
            for name, expected in (("inlet", 2), ("outlet", None)):
                units, _, values = study.quantity(name)
                count = study.round_bits(name)
                np.testing.assert_equal(count, expected)
                np.testing.assert_equal(values.tobytes(), pressure.tobytes())
                detail = "no declaration" if count is None else f"{count} fraction bits declared"
                print(f"{name} ({safe(units)}), {values.dtype}, {detail}")


if __name__ == "__main__":
    main()
