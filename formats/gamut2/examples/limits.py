"""Which runs have a 95th percentile above the force limit?"""

from example import expect, folder, gamut, safe

QUANTILE = {"units": "N", "statistic": "quantile", "q": 0.95}

with folder() as here:
    path = here / "limits.nc"
    # The two channels came from separate instruments. Only one describes
    # force, even though both are measured in newtons.
    with gamut.create(path, format="gamut/2", constants={"limit": (120.0, "N")},
                      results={"force": "N", "load_cell": "N",
                               "force_p95": {**QUANTILE, "of": "load_cell"},
                               "channel_7": {**QUANTILE, "of": "force", "method": "sample percentile"}}) as study:
        for row, *values in ((17, 110.0, 105.0, 128.0, 120.0), (8, 115.0, 113.0, 118.0, 124.0),
                             (31, 101.0, 99.0, 108.0, 112.0)):
            study.add_run(dict(zip(("force", "load_cell", "force_p95", "channel_7"), values)), row_id=row)

    with gamut.open(path) as study:
        found = []
        for name in study.names("results"):
            relation = study.describe(name).relation
            if relation and (relation.of, relation.statistic, relation.q) == ("force", "quantile", 0.95):
                found.append(name)
        expect(len(found) == 1, "one 95th percentile describes force")
        name, = found
        units = study.describe(name).units
        expect(units == study.describe("limit").units, "the percentile and the limit have the same units")
        limit, values = study.values("limit"), study.values(name)
        expect(not any(study.reasons(name)), "every row has a value")
        above = values > limit
        for row, value in zip(study.row_ids[above], values[above]):
            print(f"Row {row}, {safe(name)} = {value:g} {safe(units)} exceeds {limit:g} {safe(units)}")
        expect(study.row_ids[above].tolist() == [8], "row 8 alone exceeds it")
