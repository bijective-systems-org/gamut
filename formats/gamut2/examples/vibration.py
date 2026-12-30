"""A bench vibration study without a mesh: a displacement over frequency and
direction, with one withheld value. The numbers are made up for the example."""

import numpy as np

from example import expect, folder, gamut, safe

frequency = [50.0, 20.0, 80.0]                    # Hz, in this order, not sorted
# In mm, per row, frequency and direction. The lateral response of row 11 at
# 20 Hz is withheld. That of row 42 is a recorded zero.
response = np.array([[[0.42, 0.18], [1.36, np.nan], [0.21, 0.07]],
                     [[0.51, 0.22], [1.64, 0.00], [0.26, 0.09]]])

with folder() as here:
    path = here / "vibration.nc"
    with gamut.create(path, format="gamut/2", row_ids=[11, 42],
                      axes={"frequency": (frequency, "Hz"), "direction": ["axial", "lateral"]}) as study:
        study.add_quantity("drive", "N", [[12.50, 4.00], [15.00, 6.25]], axes=["direction"], role="condition")
        try:                                      # without the 80 Hz plane it has the wrong shape
            study.add_quantity("response", "mm", response[:, :2], axes=["frequency", "direction"])
        except gamut.GamutError as e:
            print("refused:", e)
        study.add_quantity("response", "mm", response, axes=["frequency", "direction"], role="result",
                           reasons=np.where(np.isnan(response), "withheld", ""))

    with gamut.open(path) as study:
        print(study)
        # Positions follow the producer's order, so 20 Hz is found by its value.
        at_20, = np.flatnonzero(study.values("frequency") == 20.0)
        lateral, = np.flatnonzero(study.values("direction") == "lateral")
        values = study.values("response", row_ids=[42, 11])[:, at_20, lateral]
        reasons = study.reasons("response", row_ids=[42, 11])[:, at_20, lateral]
        for row, value, reason in zip((42, 11), values, reasons):
            print(f"row {row}: " + (f"no value, {reason}" if reason else
                                    f"{value:.2f} {safe(study.describe('response').units)}"))
        expect(values[0] == 0 and np.isnan(values[1]) and reasons.tolist() == ["", "withheld"],
               "a zero is a value, and what is withheld is not")
        expect(np.array_equal(study.values("response"), response, equal_nan=True), "every value read back exactly")
