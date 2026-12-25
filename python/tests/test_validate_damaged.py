"""The validator past a damaged object: values it cannot read are reported
under their object's path (E23, spec section 9.6), once however often they
are read, and the other objects are still checked."""

from __future__ import annotations

import zlib

import numpy as np
import pytest

import gamut

h5py = pytest.importorskip("h5py")


def short_inflate(d):
    # The first chunk stored again as gzip of half as many zero bytes as it
    # holds, its filters marked applied, as corpus case E23_short_inflate.
    whole = d.dtype.itemsize * int(np.prod(d.chunks))
    d.id.write_direct_chunk((0,) * d.ndim, zlib.compress(bytes(whole // 2), 1))


def test_validation_goes_on_past_a_damaged_object(tmp_path):
    p = str(tmp_path / "damaged.gamut")
    with gamut.create(p, writer="t",
                      parameters={"mach": {"units": "1", "role": "condition", "lower": 0.1, "upper": 0.9}},
                      labels={"status": {"role": "status", "categories": ["converged", "failed"]}},
                      scalars={"cl": "1", "cl_std": {"units": "1", "of": "cl", "statistic": "std"}}) as s:
        s.add_runs({"mach": [0.3, 0.4, 0.5, 0.6], "status": ["converged", "failed", "converged", "converged"],
                    "cl": [0.1, 0.2, 0.3, 0.4], "cl_std": [0.01, 0.01, 0.01, 0.01]})
    with h5py.File(p, "r+") as f:
        f["mach"][0] = 2.0
        f["cl_std"][0] = -1.0
        short_inflate(f["cl"])
        short_inflate(f["status"])
    findings = gamut.validate(p).findings
    # status is read for its codes and again for W2.
    assert [(x.rule, x.path) for x in findings] == [
        ("E23", "status"), ("E23", "cl"), ("W10", "cl_std"), ("W4", "mach")], findings
    # The bounds as the fewest digits that read back as them.
    assert findings[-1].message == "row 0 (counting from 0) is outside the bounds [0.1, 0.9]"
    with gamut.open(p) as f, pytest.raises(gamut.GamutError) as e:
        f.get_scalar("cl")
    assert (e.value.rule, e.value.path) == ("E23", "cl")


# How HDF5 stores the types of the numbers, and types of the same size and
# byte order that place their bits otherwise.
FLOAT64 = bytes.fromhex("11203f0008000000 00004000340b0034ff030000")
INT64 = bytes.fromhex("1008000008000000 00004000")
FLOATS = {"mach", "cl", "chord", "coordinates", "node_fields/p"}
ODD = {
    "a precision past its bytes": (FLOAT64, bytes.fromhex("11203f0008000000 00004800340b0034ff030000"), FLOATS),
    "another exponent bias": (FLOAT64, bytes.fromhex("11203f0008000000 00004000340b0034fe030000"), FLOATS),
    "a shorter mantissa": (FLOAT64, bytes.fromhex("11203f0008000000 00004000340b0430ff030000"), FLOATS),
    "40 bits of 64": (INT64, bytes.fromhex("1008000008000000 00002800"), {"blades"}),
    "40 bits from the ninth": (INT64, bytes.fromhex("1008000008000000 08002800"), {"blades"}),
}


def every_number(path):
    with gamut.create(path, writer="t", parameters={"mach": {"units": "1", "lower": 0.0, "upper": 1.0}},
                      labels={"wing": {"role": "categorical", "categories": ["a", "b"]}},
                      constants={"chord": (1.5, "m"), "blades": (3, "1")}, scalars={"cl": "1"},
                      fields={"p": "Pa"}, mesh="shared", per="fixed",
                      coordinates={"units": "m", "axes": 2}) as s:
        s.set_mesh(np.arange(8.0).reshape(4, 2), cells=([9], [0, 4], [0, 1, 3, 2]))
        s.add_run({"mach": 0.5, "wing": "a", "cl": 0.25}, fields={"p": np.arange(4.0)})
        s.add_run({"mach": 0.6, "wing": "b", "cl": 0.5}, fields={"p": np.arange(4.0)})
        s.notes["count"], s.notes["factor"] = 3, 0.5


@pytest.mark.parametrize("standard, odd, paths", ODD.values(), ids=ODD)
def test_a_number_of_a_type_that_is_not_standard_is_refused(tmp_path, standard, odd, paths):
    """Its size and byte order alone passed for float64 or int64."""
    p, q = str(tmp_path / "s.gamut"), str(tmp_path / "q.gamut")
    every_number(p)
    raw = (tmp_path / "s.gamut").read_bytes()
    assert not gamut.validate(p).findings
    places = [i for i in range(len(raw)) if raw.startswith(standard, i)]
    assert len(places) > 3
    refused = set()
    for i in places:
        changed = raw[:i] + odd + raw[i + len(odd):]
        (tmp_path / "q.gamut").write_bytes(changed)
        report = gamut.validate(q)
        if report.ok:   # a note, which is left out and said to be
            assert [(x.rule, x.path.split("/")[0]) for x in report.findings] == [("W5", "notes")]
        for x in report.errors:
            if x.rule == "E4" and not x.path.startswith("cells/"):   # an append leaves the cells as they are
                refused.add(x.path)
                with pytest.raises(gamut.GamutError, match="E4"):
                    gamut.append(q, p)
                assert (tmp_path / "q.gamut").read_bytes() == changed
    assert refused == paths


def test_a_number_in_either_byte_order_is_read(tmp_path):
    """A note may be of any standard type, and the scale of a dimension too."""
    p = str(tmp_path / "s.gamut")
    every_number(p)
    kinds = [">f8", "<f8", ">f4", "<f2", ">i8", "<i8", ">i4", "<i2", ">u2", "i1", "u1"]
    with h5py.File(p, "r+") as f:
        for kind in kinds:
            f["notes"].attrs[f"as {kind[-2:]} {len(f['notes'].attrs)}"] = np.array(7, dtype=kind)
    assert not gamut.validate(p).findings
    with gamut.open(p) as f:
        assert list(f.notes.values()).count(7) == len(kinds)
