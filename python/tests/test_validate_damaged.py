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
            f["notes"].attrs[f"as_{kind[-2:]}_{len(f['notes'].attrs)}"] = np.array(7, dtype=kind)
    assert not gamut.validate(p).findings
    with gamut.open(p) as f:
        assert list(f.notes.values()).count(7) == len(kinds)


def headers(path, *names):
    """Where each object's header is in the file."""
    with h5py.File(path) as f:
        return {name: h5py.h5o.get_info(f[name].id).addr for name in names}


def test_a_damaged_object_is_named_and_not_left_out(tmp_path):
    """It was gone without a word from a file that validated, and from its extract."""
    p, q, out = (str(tmp_path / f"{n}.gamut") for n in ("s", "q", "out"))
    every_number(p)
    with gamut.open(p, "a") as s:
        s.set_private("deck", b"restart data")
    raw = (tmp_path / "s.gamut").read_bytes()
    for name, at in headers(p, "cl", "mesh/node_fields", "mesh/node_fields/p", "private/deck").items():
        (tmp_path / "q.gamut").write_bytes(raw[:at] + bytes(16) + raw[at + 16:])
        assert ("E23", name.replace("mesh/node_fields/", "node_fields/")) in {(x.rule, x.path) for x in gamut.validate(q).errors}
        with pytest.raises(gamut.GamutError, match=f'E23.*"/{name}"'):
            gamut.extract(q, out, [0])
    # The others are still checked.
    with h5py.File(p, "r+") as f:
        f["mach"][0] = 2.0
    raw, at = (tmp_path / "s.gamut").read_bytes(), headers(p, "cl")["cl"]
    (tmp_path / "q.gamut").write_bytes(raw[:at] + bytes(16) + raw[at + 16:])
    assert [(x.rule, x.path) for x in gamut.validate(q).findings] == [("E23", "cl"), ("W4", "mach")]


class Net:
    type = "acme/net"

    def save(self):
        return {"w": np.arange(6.0), "on": np.array([True, False]), "layer": {"k": np.arange(4)}}


def net(path):
    with gamut.create_model(path, writer="t", parameters={"x": {"units": "1", "lower": 0.0, "upper": 1.0}},
                            scalars={"y": {"units": "1", "model": "m", "output": "y"}}) as s:
        s.add_model("m", Net(), inputs=["x"])


def test_a_damaged_part_of_a_models_numbers_is_not_left_out(tmp_path):
    """The model could be evaluated without it."""
    p, q = str(tmp_path / "m.gamut"), str(tmp_path / "q.gamut")
    net(p)
    raw = (tmp_path / "m.gamut").read_bytes()
    for name, at in headers(p, "models/m/w", "models/m/layer").items():
        (tmp_path / "q.gamut").write_bytes(raw[:at] + bytes(16) + raw[at + 16:])
        assert ("E23", name) in {(x.rule, x.path) for x in gamut.validate(q).errors}
        with gamut.open(q) as f, pytest.raises(gamut.GamutError, match=f'"/{name}"'):
            f.model_numbers("m")


def test_a_models_boolean_array_holding_other_numbers_is_refused(tmp_path):
    """It read as true, and 3.0.0's C interface could write it."""
    p = str(tmp_path / "m.gamut")
    net(p)
    assert not gamut.validate(p).findings
    with h5py.File(p, "r+") as f:
        f["models/m/on"][1] = 3
    assert [x.rule for x in gamut.validate(p).errors] == ["E18"]
    with gamut.open(p) as f, pytest.raises(gamut.GamutError, match='E18.*"on".*the value 3'):
        f.model_numbers("m")


def test_a_note_whose_text_cannot_be_read_is_not_an_empty_one(tmp_path):
    p = str(tmp_path / "s.gamut")
    every_number(p)
    with h5py.File(p, "r+") as f:
        f["notes"].attrs["solver"] = "v2406, mesh 3, run by night"   # variable-length, in a heap of its own
    raw = bytearray((tmp_path / "s.gamut").read_bytes())
    at = raw.rfind(b"GCOL")
    raw[at:at + 4] = bytes(4)
    (tmp_path / "s.gamut").write_bytes(raw)
    with gamut.open(p) as f:
        assert "solver" not in f.notes
    assert [(x.rule, x.path) for x in gamut.validate(p).findings] == [("W5", "notes/solver")]


def test_chunks_no_reader_takes_are_found(tmp_path):
    """Every read of them is refused (E26); validate read none of the values and said nothing."""
    p = str(tmp_path / "s.gamut")
    with gamut.create(p, writer="t", parameters={"a": "1"}, scalars={"y": "1"}):
        pass
    with h5py.File(p, "r+") as f:
        scale, kept = f["row"], dict(f["y"].attrs)
        f["y"].dims[0].detach_scale(scale)
        del f["y"]
        d = f.create_dataset("y", (0,), "<f8", maxshape=(None,), chunks=((1 << 27) + 1,))
        d.dims[0].attach_scale(scale)
        for key in ("role", "units"):
            d.attrs[key] = np.bytes_(kept[key])
    assert ("E26", "y") in {(x.rule, x.path) for x in gamut.validate(p).errors}


@pytest.mark.parametrize("n", [4, 16])
def test_damage_to_an_exchange_file_is_a_rule_of_its_own_format(tmp_path, n):
    """gamut/2 has no E23."""
    p, q = tmp_path / "s.nc", tmp_path / "q.nc"
    with gamut.exchange.new_study() as s:
        s.set_rows(np.array([1, 2]))
        s.add_support("wall", "m", np.arange(3), np.arange(6.0).reshape(3, 2))
        s.add_quantity("p", "Pa", np.arange(6.0).reshape(2, 3), "wall")
        s.create(str(p))
    raw = p.read_bytes()
    with h5py.File(p) as f:
        names = list(f)
    damaged = [raw[:at] + bytes(n) + raw[at + n:] for at in headers(p, "/", *names).values()]
    at = raw.index(b"gamut_support\0")   # an attribute of p, and before it the kind of its message
    damaged.append(raw[:at - 8] + b"\x07" + raw[at - 7:])
    for data in damaged:
        q.write_bytes(data)
        with pytest.raises(gamut.exchange.ExchangeError) as e:
            gamut.exchange.open_study(str(q))
        assert e.value.rule.startswith("X"), str(e.value)
        try:
            gamut.exchange.identify(str(q))   # reads no dataset, so not every damage
        except gamut.exchange.ExchangeError as e:
            assert e.rule.startswith("X"), str(e)
