"""Find the last measurement in the held-out run."""

import numpy as np

from example import expect, folder, gamut, safe

with folder() as here:
    path = here / "runs.nc"
    with gamut.create(path, format="gamut/2",
                      labels={"run": {"role": "group", "categories": ["A", "B"]},
                              "fold": {"role": "split", "categories": ["test", "train"]}},
                      generalisation_group="run",
                      inputs={"elapsed": {"units": "s", "role": "time", "run_group": "run"}},
                      results={"pressure": {"units": "Pa", "dtype": "float32"}},
                      title="Example study") as study:
        for row, run, fold, elapsed, pressure in ((21, "A", "train", 0.0, 101), (8, "B", "test", 1.5, 94),
                                                  (17, "A", "train", 1.0, 98), (31, "B", "test", 0.0, 106)):
            study.add_run({"run": run, "fold": fold, "elapsed": elapsed, "pressure": pressure}, row_id=row)

    with gamut.open(path) as study:
        print(safe(study.describe().title))
        elapsed = study.describe("elapsed")
        split, = (name for name in study.names("labels") if study.describe(name).role == "split")
        expect(elapsed.role == "time" and elapsed.run_group == study.describe().generalisation_group,
               "the split is by whole run")
        run, fold = study.values(elapsed.run_group), study.values(split)
        for name in np.unique(run):                          # a run belongs to one partition
            expect(np.unique(fold[run == name]).size == 1, f"run {name} is in one partition")

        test = np.flatnonzero(fold == "test")
        expect(np.unique(run[test]).size == 1, "one run is held out")
        times = study.values("elapsed")
        last = test[np.argmax(times[test])]                  # a position, not an ID
        value = study.values("pressure", rows=last)
        print(f"Run {safe(run[last])}, row {study.row_ids[last]}, {times[last]:g} {safe(elapsed.units)}")
        print(f"Pressure {value:g} {safe(study.describe('pressure').units)} ({value.dtype})")
        expect(study.row_ids[last] == 8 and value == 94, "the last test observation is row 8")
