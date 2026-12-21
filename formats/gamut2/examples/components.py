"""Find the y component of velocity in two studies that use different field names."""

import argparse
from pathlib import Path

import numpy as np

from exchange_ctypes import Library, QUANTITIES, safe
from quickstart import output_dir


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library")
    parser.add_argument("--out", help="a new directory for both studies")
    args = parser.parse_args()
    lib = Library(args.library)

    with output_dir(args.out) as folder:
        for source, components in (("probe", [("channel7", "y")]),
                                   ("solver", [("u", "x"), ("v", "y")])):
            path = Path(folder) / (source + ".nc")
            with lib.new_study() as study:
                study.set_rows(np.array([17], dtype=np.int64))
                study.add_support("outlet", "m", np.array([31, 21], dtype=np.int64),
                                  np.array([[0., 0.], [1., 0.]]))
                readings = {"x": [[4., 5.]], "y": [[-1., 3.]]}
                for name, axis in components:
                    study.add_quantity(name, "m/s", np.array(readings[axis]), "outlet")
                    study.set_component(name, "velocity", axis)
                notice = study.create(path)
                if notice:
                    print(safe(notice))

            with lib.open_study(path) as study:
                names = {}
                for name in study.names(QUANTITIES):
                    part = study.component(name)
                    if part and part[0] == "velocity":
                        names[part[1]] = name
                field = names["y"]
                units, support, values = study.quantity(field)
                np.testing.assert_equal((units, support), ("m/s", "outlet"))
                np.testing.assert_equal(values, [[-1., 3.]])
                print(f"{source}: {safe(field)} = {values[0].tolist()} {safe(units)}")
                if "x" not in names:
                    print(f"The {source} did not report the x component.")


if __name__ == "__main__":
    main()
