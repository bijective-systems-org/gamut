"""Find the hottest probe in space and the pressure along a duct in one run."""

import argparse
from pathlib import Path

import numpy as np

from exchange_ctypes import Library, safe
from quickstart import output_dir


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library")
    parser.add_argument("--out", help="a new directory to keep the study in")
    args = parser.parse_args()
    lib = Library(args.library)

    with output_dir(args.out) as folder:
        path = Path(folder) / "duct.nc"
        with lib.new_study() as study:
            study.set_rows(np.array([17], dtype=np.int64))
            # Each tap has one distance along the duct, each probe an (x, y, z).
            ids = np.array([4, 8], dtype=np.int64)
            study.add_support("taps", "m", ids, np.array([[0.15], [0.50]]))
            study.add_support("probes", "m", ids, np.array([[0., 0., 0.], [0., 0., 1.]]))
            study.add_quantity("pressure", "Pa", np.array([[105., 90.]]), "taps")
            study.add_quantity("temperature", "K", np.array([[310., 324.]]), "probes")
            notice = study.create(path)
            if notice:
                print(safe(notice))

        with lib.open_study(path) as study:
            unit, support, temperature = study.quantity("temperature")
            length, probes, xyz = study.support(support)
            hot = int(temperature[0].argmax())
            print(f"Probe {probes[hot]} at {xyz[hot].tolist()} {safe(length)}"
                  f" measured {temperature[0, hot]:g} {safe(unit)}")
            unit, support, pressure = study.quantity("pressure")
            length, taps, distance = study.support(support)
            for site, x, value in zip(taps, distance[:, 0], pressure[0], strict=True):
                print(f"Tap {site} at {x:g} {safe(length)} measured {value:g} {safe(unit)}")

            np.testing.assert_equal(xyz[hot], [0., 0., 1.])
            np.testing.assert_equal(distance, [[0.15], [0.50]])
            np.testing.assert_equal(pressure, [[105., 90.]])


if __name__ == "__main__":
    main()
