"""Read a distribution statement separately from the producer's annotations."""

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

    marking = "Example data for the design team"
    notes = {"serial": 2**53 + 1, "marking": "blue stripe", "gain": 0.125}
    with output_dir(args.out) as folder:
        path = Path(folder) / "temperature.nc"
        with lib.new_study() as study:
            study.set_text("marking", marking)
            study.set_text("note", "Probe replaced before the run.")
            study.set_notes(notes)
            study.set_rows(np.array([7], dtype=np.int64))
            study.add_quantity("temperature", "K", np.array([293.15]))
            notice = study.create(path)
            if notice:
                print(safe(notice))

        with lib.open_study(path) as study:
            probe = study.notes()
            np.testing.assert_equal(probe, notes)
            np.testing.assert_equal(study.text("marking"), marking)
            print(f"Distribution: {safe(study.text('marking'))}")
            print(safe(study.text("note")))
            print(f"Probe {probe['serial']} ({safe(probe['marking'])}), gain {probe['gain']}")


if __name__ == "__main__":
    main()
