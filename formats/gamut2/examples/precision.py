"""Read a solver's precision declaration separately from the storage type."""

import numpy as np

from example import expect, folder, gamut, safe
from gamut import exchange

pressure = np.array([1.25, 1.5])

with folder() as here:
    path = here / "pressure.nc"
    with exchange.new_study() as study:           # which can declare how a producer rounded
        study.set_rows(np.array([8, 12]))
        for name in ("inlet", "outlet"):
            study.add_quantity(name, "kPa", pressure, role="result")
        study.set_round_bits("inlet", 2)
        study.create(path)

    with exchange.open_study(path) as study:
        for name in ("inlet", "outlet"):
            bits = study.round_bits(name)
            declared = "no declaration" if bits is None else f"{bits} fraction bits declared"
            print(f"{name} ({safe(study.describe(name)[0])}), {study.dtype(name)}, {declared}")
        expect(study.round_bits("inlet") == 2 and study.round_bits("outlet") is None, "one solver declared its rounding")
