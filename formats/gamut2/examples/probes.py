"""Find the hottest probe in space and the pressure along a duct in one run."""

from example import expect, folder, gamut, safe

# Each tap has one distance along the duct, each probe an (x, y, z). Both sets
# are numbered 4 and 8.
taps = gamut.Mesh([[0.15], [0.50]], point_ids=[4, 8])
probes = gamut.Mesh([[0.0, 0.0, 0.0], [0.0, 0.0, 1.0]], point_ids=[4, 8])

with folder() as here:
    path = here / "duct.nc"
    with gamut.create(path, format="gamut/2", meshes={"taps": "m", "probes": "m"},
                      results={"pressure": {"units": "Pa", "mesh": "taps"},
                               "temperature": {"units": "K", "mesh": "probes"}}) as study:
        study.add_run({"pressure": [105.0, 90.0], "temperature": [310.0, 324.0]},
                      meshes={"taps": taps, "probes": probes}, row_id=17)

    with gamut.open(path) as study:
        probes = study.mesh(study.describe("temperature").mesh, row_id=17)
        temperature = probes.point_data["temperature"]
        hot = temperature.argmax()
        print(f"Probe {probes.point_ids[hot]} at {probes.points[hot].tolist()} {safe(probes.units)}"
              f" measured {temperature[hot]:g} {safe(study.describe('temperature').units)}")
        taps = study.mesh(study.describe("pressure").mesh, row_id=17)
        for tap, (x,), value in zip(taps.point_ids, taps.points, taps.point_data["pressure"]):
            print(f"Tap {tap} at {x:g} {safe(taps.units)} measured {value:g} {safe(study.describe('pressure').units)}")
        expect(probes.points[hot].tolist() == [0, 0, 1] and taps.points.tolist() == [[0.15], [0.5]],
               "the points are as written")
