"""Read a distribution statement separately from the producer's notes."""

from example import expect, folder, gamut, safe

marking = "Example data for the design team"
notes = {"serial": 2**53 + 1, "marking": "blue stripe", "gain": 0.125}

with folder() as here:
    path = here / "temperature.nc"
    with gamut.create(path, format="gamut/2", results={"temperature": "K"}, portion_marking=marking,
                      notes=notes) as study:
        study.add_run({"temperature": 293.15}, row_id=7)

    with gamut.open(path) as study:
        probe, distribution = study.notes, study.describe().portion_marking
        print(f"Distribution: {safe(distribution)}")
        print(f"Probe {probe['serial']} ({safe(probe['marking'])}), gain {probe['gain']}")
        expect(probe == notes and distribution == marking, "both are as written")
