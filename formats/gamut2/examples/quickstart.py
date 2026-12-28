"""Write three observations without a mesh, and read the row IDs, values and
units back unchanged."""

import numpy as np

from example import expect, folder, gamut

# Row IDs are whole numbers and stay exact: 2**53 + 1 is not a float64.
rows = [7, 2**53 + 1, 12]
pressure = [101.3, 99.8, 100.4]

with folder() as here:
    path = here / "observations.nc"
    with gamut.create(path, format="gamut/2", row_ids=rows) as study:
        study.add_quantity("inlet_pressure", "kPa", pressure, role="result")

    with gamut.open(path) as study:
        print(study)
        values = study.values("inlet_pressure")
        for row_id, value in zip(study.row_ids, values):
            print(f"  row {row_id}: inlet_pressure {value} {study.describe('inlet_pressure').units}")
        expect(study.row_ids.tolist() == rows and np.array_equal(values, pressure), "read back exactly")
print("read back exactly")
