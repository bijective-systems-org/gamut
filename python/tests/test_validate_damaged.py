"""The validator past a damaged object: values it cannot read are reported
under their object's path (E23, spec section 9.6), once however often they
are read, and the other objects are still checked."""

from __future__ import annotations

import struct
import subprocess
import sys
import textwrap
import time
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


def table(path, rows=4):
    with gamut.create(path, writer="t", parameters={"mach": "1"}, scalars={"cl": "1"},
                      labels={"wing": {"role": "categorical", "categories": ["a", "b"]}}) as s:
        for i in range(rows):
            s.add_run({"mach": i / 8, "cl": i / 4, "wing": "ab"[i % 2]})


def changing(path):
    with gamut.create(path, writer="t", mesh="changing", per="run", coordinates={"units": "m", "axes": 2},
                      parameters={"r": "m"}, fields={"T": "K", "q": {"units": "1", "at": "cell"}}) as s:
        for i in range(3):
            s.add_run({"r": 1.0 + i}, points=np.arange(8.0).reshape(4, 2) + i,
                      cells=([5, 5], [0, 3, 6], [0, 1, 2, 1, 3, 2]), fields={"T": np.arange(4.0), "q": np.zeros(2)})


def stored_again(f, name, **storage):
    """The dataset with the same values, attributes and scales, and another storage."""
    d = f[name]
    kept = {k: (d.attrs[k], d.attrs.get_id(k).dtype) for k in d.attrs if k != "DIMENSION_LIST"}
    values, scales = d[()], [axis[0].name for axis in d.dims]
    for a, scale in enumerate(scales):
        d.dims[a].detach_scale(f[scale])
    del f[name]
    d = f.create_dataset(name, data=values, **storage)
    for k, (value, dtype) in kept.items():
        d.attrs.create(k, value, dtype=dtype)
    for a, scale in enumerate(scales):
        d.dims[a].attach_scale(f[scale])
    return d


@pytest.mark.parametrize("name, what", [("cl", "CLASS"), ("row", "CLASS"), ("row", "REFERENCE_LIST")])
def test_a_scale_attribute_hdf5_would_misread_is_e19_not_a_crash(tmp_path, name, what):
    p, q, good = (str(tmp_path / f"{n}.gamut") for n in ("s", "q", "good"))
    table(good)
    table(p)
    with h5py.File(p, "r+") as f:
        if what in f[name].attrs:
            del f[name].attrs[what]
        f[name].attrs[what] = np.full(3000, b"A" * 15) if what == "CLASS" else np.arange(3000)
    raw = (tmp_path / "s.gamut").read_bytes()
    assert "E19" in {x.rule for x in gamut.validate(p).errors}
    with gamut.open(p) as f:
        assert f.get_scalar("cl").tolist() == [0.0, 0.25, 0.5, 0.75]
    if name == "row":
        with pytest.raises(gamut.GamutError, match="E19"):
            gamut.open(p, mode="a")
    with pytest.raises(gamut.GamutError):
        gamut.append(good, p)
    with pytest.raises(gamut.GamutError):
        gamut.write_copy(p, q)
    assert (tmp_path / "s.gamut").read_bytes() == raw


def test_a_link_to_another_file_is_never_followed(tmp_path):
    """The validator opened the file that mesh/instance_cells led to."""
    p, other = str(tmp_path / "s.gamut"), str(tmp_path / "other.gamut")
    changing(p)
    changing(other)
    with h5py.File(p, "r+") as f:
        del f["mesh/instance_cells"]
        f["mesh/instance_cells"] = h5py.ExternalLink(other, "/mesh/instance_cells")
    found = {(x.rule, x.path) for x in gamut.validate(p).errors}
    assert {("E22", "/mesh/instance_cells"), ("E2", "mesh/instance_cells")} <= found, found
    with pytest.raises(gamut.GamutError):
        gamut.open(p, mode="a")
    with pytest.raises(gamut.GamutError, match="E22"):
        gamut.open(p)


def test_more_chunks_than_bytes_is_part_never_written(tmp_path):
    """A read took minutes and gigabytes for a file of some kilobytes."""
    p = str(tmp_path / "s.gamut")
    every_number(p)
    with h5py.File(p, "r+") as f:
        stored_again(f, "mach", chunks=(1,), maxshape=(None,)).resize((2**30,))
        stored_again(f, "mesh/node_fields/p", chunks=(1, 4), maxshape=(None, 4)).resize((2**30, 4))
        stored_again(f, "categories/wing", chunks=(1,), maxshape=(None,)).resize((2**20,))
        f["row"].resize((2**30,))
    found = {(x.rule, x.path) for x in gamut.validate(p).errors}
    assert {("E20", "mach"), ("E20", "node_fields/p")} <= found, found
    with pytest.raises(gamut.GamutError, match="E20.*more chunks by its shape than the file has bytes"):
        gamut.open(p)
    with pytest.raises(gamut.GamutError, match="E20"):
        gamut.open(p, mode="a")


def test_many_small_chunks_are_read_in_little_memory(tmp_path):
    """HDF5 takes some kilobytes for every chunk of one read: 300 MB here."""
    pytest.importorskip("resource")
    p, n = str(tmp_path / "s.gamut"), 1 << 17
    with gamut.create(p, writer="t", parameters={"a": "1"}) as s:
        s.add_runs({"a": np.arange(n) / 8})
    with h5py.File(p, "r+") as f:
        stored_again(f, "a", chunks=(1,), maxshape=(None,))
    child = subprocess.run([sys.executable, "-c", textwrap.dedent(f"""
        import resource, sys, numpy as np, gamut
        with gamut.open({p!r}) as f:
            before = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
            assert np.array_equal(f.get_parameter("a"), np.arange({n}) / 8)
            more = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss - before
            print(more / (2**20 if sys.platform == "darwin" else 2**10))
        """)], capture_output=True, text=True)
    assert float(child.stdout) < 100, child.stderr   # MB


def lookup3(data):
    """The checksum of HDF5's metadata (Bob Jenkins' lookup3)."""
    def turn(x, k):
        return (x << k | x >> 32 - k) & 0xffffffff
    a = b = c = 0xdeadbeef + len(data) & 0xffffffff
    words = struct.unpack(f"<{-(-len(data) // 12) * 3}I", data + bytes(-len(data) % 12))
    for i in range(0, len(words), 3):
        a, b, c = (x + y & 0xffffffff for x, y in zip((a, b, c), words[i:]))
        if i + 3 < len(words):
            for k in (4, 6, 8, 16, 19, 4):
                a = (a - c & 0xffffffff) ^ turn(c, k)
                a, b, c = b, c + b & 0xffffffff, a
            # six turns bring the names back to where they were
        else:
            for k in (14, 11, 25, 16, 4, 14, 24):
                c = (c ^ b) - turn(b, k) & 0xffffffff
                a, b, c = b, c, a
            c = b
    return struct.pack("<I", c)


def test_a_chunk_index_longer_than_its_dataset_is_read_as_far_as_the_dataset(tmp_path):
    """HDF5 walks an index of this kind to the length the index itself states."""
    p = str(tmp_path / "s.gamut")
    table(p)
    with h5py.File(p, "r+", libver="latest") as f:
        stored_again(f, "cl", chunks=(1,), maxshape=(None,))
    raw = bytearray((tmp_path / "s.gamut").read_bytes())
    at = raw.index(b"EAHD")   # its header, 68 bytes and their checksum
    assert raw[at + 68:at + 72] == lookup3(bytes(raw[at:at + 68]))
    assert raw[at + 44:at + 52] == struct.pack("<Q", 4)
    raw[at + 44:at + 52] = struct.pack("<Q", 2**29)
    raw[at + 68:at + 72] = lookup3(bytes(raw[at:at + 68]))
    (tmp_path / "s.gamut").write_bytes(raw)
    start = time.monotonic()
    gamut.validate(p)
    with gamut.open(p) as f:
        assert f.get_scalar("cl").tolist() == [0.0, 0.25, 0.5, 0.75]
    assert time.monotonic() - start < 5


def test_a_chunk_larger_than_numbers_go_is_refused(tmp_path):
    """The size of a row wrapped to 0, which was then divided by."""
    p = str(tmp_path / "s.gamut")
    table(p)
    with h5py.File(p, "r+") as f:
        f["cl"].dims[0].detach_scale(f["row"])
        del f["cl"]
        f.create_dataset("cl", (4, 2**32, 2**32), "<f8", chunks=(4, 4, 4), maxshape=(None, 2**32, 2**32))
        for key, value in (("role", b"scalar"), ("units", b"1")):
            f["cl"].attrs[key] = np.bytes_(value)
    assert not gamut.validate(p).ok
    with pytest.raises(gamut.GamutError):
        with gamut.open(p) as f:
            f.get_scalar("cl")


CELLS = {
    "a node past the mesh": ("cell_connectivity", 1, 10**9, "names node 1000000000", "connectivity"),
    "a node below 0": ("cell_connectivity", 1, -1, "names node -1", "connectivity"),
    "a cell with too many nodes": ("cell_offsets", 1, 4, "has 4 nodes", "offsets"),
    "a decrease": ("cell_offsets", 1, -5, "decreases", "offsets"),
    "an end past the connectivity": ("cell_offsets", 2, 2**40, "nodes, which its type|ends at", "offsets"),
    "a start other than 0": ("cell_offsets", 0, 1, "start at 0", "offsets"),
    "an unknown type": ("cell_types", 1, 42, "has type 42", "types"),
}


@pytest.mark.parametrize("dataset, at, value, says, part", CELLS.values(), ids=CELLS)
def test_cells_are_checked_on_every_read(tmp_path, dataset, at, value, says, part):
    """Whoever draws the mesh indexes with them."""
    for name, make in (("fixed", None), ("changing", changing)):
        p = str(tmp_path / f"{name}.gamut")
        if make:
            make(p)
        else:
            with gamut.create(p, writer="t", mesh="shared", per="fixed", coordinates={"units": "m", "axes": 2},
                              parameters={"r": "m"}) as s:
                s.set_mesh(np.arange(8.0).reshape(4, 2), ([5, 5], [0, 3, 6], [0, 1, 2, 1, 3, 2]))
                s.add_run({"r": 1.0})
        row = 0 if make else None
        with gamut.open(p) as f:
            assert [x.tolist() for x in f.get_cells(row)] == [[5, 5], [0, 3, 6], [0, 1, 2, 1, 3, 2]]
        with h5py.File(p, "r+") as f:
            f["mesh"][dataset][at] = value
        if make and "start" in says:
            continue   # an instance's part starts where the one before it ends
        with gamut.open(p) as f, pytest.raises(gamut.GamutError, match=says) as e:
            f._get(f"cells/{part}", None if row is None else [row])
        assert e.value.rule == ("E6" if part == "types" else "E10")
        with gamut.open(p) as f, pytest.raises(gamut.GamutError):
            f.get_cells(row)


def test_runs_are_not_added_to_columns_of_other_lengths(tmp_path):
    """New rows went after what each dataset held, so against other runs."""
    p = str(tmp_path / "s.gamut")
    for name in ("mach", "wing", "cl"):
        table(p)
        with h5py.File(p, "r+") as f:
            f[name].resize((3,))
        with pytest.raises(gamut.GamutError, match=f'E5.*"/{name}" does not hold the file\'s 4 rows'):
            gamut.open(p, mode="a")
        (tmp_path / "s.gamut").unlink()


@pytest.mark.parametrize("name, length, rule", [
    ("mesh/instance_cells", 1, "E21"), ("mesh/node", 9, "E19"),
    ("mesh/node_value", 5, "E19"), ("mesh/cell_value", 9, "E19"), ("mesh/instance_plus_one", 2, "E19"),
    ("mesh/row_node_start", 1, "E5")])
def test_runs_are_not_added_to_a_mesh_whose_counts_disagree(tmp_path, name, length, rule):
    p = str(tmp_path / "s.gamut")
    changing(p)
    with gamut.open(p, mode="a"):
        pass
    with h5py.File(p, "r+") as f:
        f[name].resize((length,))
    with pytest.raises(gamut.GamutError) as e:
        gamut.open(p, mode="a")
    assert e.value.rule == rule, str(e.value)


@pytest.mark.parametrize("make, name", [(changing, "mesh/node"), (net, "models/m/gamut_w_d0")])
def test_a_scale_whose_attributes_cannot_be_read_is_reported(tmp_path, make, name):
    """The file was valid, and its copy went without them."""
    p = str(tmp_path / "s.gamut")
    make(p)
    with h5py.File(p, "r+") as f:
        for i in range(20):   # so many are kept in a heap of their own
            f[name].attrs[f"remark {i}"] = np.int32(i)
    assert not gamut.validate(p).errors
    raw = (tmp_path / "s.gamut").read_bytes()
    assert raw.count(b"FRHP") == 1
    (tmp_path / "s.gamut").write_bytes(raw.replace(b"FRHP", bytes(4)))
    assert ("E23", name) in {(x.rule, x.path) for x in gamut.validate(p).errors}


def widened(d, extent):
    """The dataset again with a second axis, or a longer last one."""
    f, name = d.file, d.name
    shape = (*d.shape[:-1], extent) if d.ndim > 1 else (*d.shape, extent)
    attributes = [(k, d.attrs[k], d.attrs.get_id(k).dtype) for k in d.attrs
                  if k not in ("DIMENSION_LIST", "CLASS", "NAME", "REFERENCE_LIST")]
    scales = [f[axis[0].name] for axis in d.dims if len(axis)] if not d.is_scale else []
    for axis, scale in enumerate(scales):
        d.dims[axis].detach_scale(scale)
    kind = d.dtype
    del f[name]
    d = f.create_dataset(name, shape, kind, maxshape=(None, *shape[1:]), chunks=(1, *shape[1:]))
    for key, value, dtype in attributes:
        d.attrs.create(key, value, dtype=dtype)
    for axis, scale in enumerate(scales):
        d.dims[axis].attach_scale(scale)


@pytest.mark.parametrize("name", ["cl", "mach", "wing", "row", "mesh/coordinates", "mesh/node_fields/T",
                                  "mesh/row_node_start", "mesh/instance_nodes", "mesh/cell_types"])
def test_runs_are_not_added_to_a_dataset_of_another_shape(tmp_path, name):
    """A run's part of it is as long as the format says."""
    p = str(tmp_path / "s.gamut")
    (changing if name.startswith("mesh/") else table)(p)
    with h5py.File(p, "r+") as f:
        widened(f[name], 4096)
    assert not gamut.validate(p).ok
    before = (tmp_path / "s.gamut").read_bytes()
    with pytest.raises(gamut.GamutError):
        with gamut.open(p, mode="a") as s:   # the coordinates' second axis says how many a point has
            assert name == "mesh/coordinates"
            s.add_run({"r": 9.0}, points=np.zeros((3, 2)), cells=([5], [0, 3], [0, 1, 2]),
                      fields={"T": np.zeros(3), "q": np.zeros(1)})
    assert name == "mesh/coordinates" or (tmp_path / "s.gamut").read_bytes() == before


def test_runs_are_not_added_to_a_shared_field_or_an_array_of_another_length(tmp_path):
    p = str(tmp_path / "s.gamut")
    for name in ("mesh/node_fields/p", "prof"):
        with gamut.create(p, writer="t", mesh="shared", per="fixed", coordinates={"units": "m", "axes": 2},
                          parameters={"r": "m"}, arrays={"prof": {"units": "m", "length": 3}},
                          fields={"p": "Pa"}) as s:
            s.set_mesh(np.arange(8.0).reshape(4, 2))
            s.add_run({"r": 1.0, "prof": [1.0, 2.0, 3.0]}, fields={"p": np.arange(4.0)})
        with h5py.File(p, "r+") as f:
            for axis in range(2):
                f[name].dims[axis].detach_scale(f[name].dims[axis][0])
            widened(f[name], 4096)
        with pytest.raises(gamut.GamutError):
            with gamut.open(p, mode="a") as s:   # an array's own second axis says how long it is
                assert name == "prof"
                s.add_run({"r": 2.0, "prof": [1.0, 2.0, 3.0]}, fields={"p": np.arange(4.0)})
        (tmp_path / "s.gamut").unlink()


@pytest.mark.parametrize("name", ["category_wing", "categories/wing"])
def test_runs_are_not_added_to_a_scale_or_a_table_of_names_with_two_axes(tmp_path, name):
    p = str(tmp_path / "s.gamut")
    table(p)
    with h5py.File(p, "r+") as f:
        scale, names = f["category_wing"], f["categories/wing"]
        names.dims[0].detach_scale(scale)
        if name == "categories/wing":
            text, kind = names[()], names.dtype
            del f[name]
            names = f.create_dataset(name, (len(text), 2), kind, maxshape=(None, 2), chunks=(1, 2))
            names[:, 0] = text
        else:
            length = len(scale)
            del f[name]
            scale = f.create_dataset(name, (length, 2), "i4", maxshape=(None, 2), chunks=(1, 2),
                                     track_order=True)
            scale.make_scale(name)
        names.dims[0].attach_scale(scale)
    with pytest.raises(gamut.GamutError):
        with gamut.open(p, mode="a") as s:
            s.add_run({"mach": 1.0, "wing": "a name longer than the others", "cl": 1.0})


@pytest.mark.parametrize("key", ["CLASS", "REFERENCE_LIST"])
def test_an_attribute_of_a_scale_has_at_most_one_dimension(tmp_path, key):
    """HDF5 allows for no more where it reads them."""
    p = str(tmp_path / "s.gamut")
    table(p)
    with h5py.File(p, "r+") as f:
        scale = f["category_wing"]
        was = scale.attrs.get_id(key)
        kind, value = was.get_type(), scale.attrs[key]
        del scale.attrs[key]
        a = h5py.h5a.create(scale.id, key.encode(), kind, h5py.h5s.create_simple((1,) * 32))
        if key == "CLASS":                        # its value is the right one, so only its shape is wrong
            a.write(np.full((1,) * 32, value, dtype=was.dtype))
        # References are left unwritten: h5py's own HDF5 has the fault too, and writing them meets it.
    assert "E19" in {x.rule for x in gamut.validate(p).errors}
    with pytest.raises(gamut.GamutError, match="E19"):
        gamut.open(p, mode="a")


def by_group(path, mesh):
    cells = ([5], [0, 3], [0, 1, 2])
    with gamut.create(path, writer="t", mesh=mesh, per="group:wing", coordinates={"units": "m", "axes": 2},
                      parameters={"r": "m"}, labels={"wing": {"role": "group", "categories": ["a", "b"]}},
                      fields={"T": "K"}) as s:
        if mesh == "shared":
            s.set_mesh(cells=cells, n_nodes=3)
        for k, wing in enumerate("abab"):
            new = {"points": np.zeros((3, 2)) + k, **({"cells": cells} if mesh == "changing" else {})}
            s.add_run({"r": float(k), "wing": wing}, fields={"T": np.zeros(3)}, **(new if k < 2 else {}))


@pytest.mark.parametrize("mesh", ["shared", "changing"])
@pytest.mark.parametrize("instance", [-5, 2, 2**40])
def test_runs_are_not_added_where_a_run_names_an_instance_the_mesh_does_not_have(tmp_path, mesh, instance):
    p = str(tmp_path / "s.gamut")
    by_group(p, mesh)
    with h5py.File(p, "r+") as f:
        f["mesh/row_instance"][0] = instance
    with pytest.raises(gamut.GamutError, match="E21"):
        with gamut.open(p, mode="a") as s:
            s.add_run({"r": 9.0, "wing": "a"}, fields={"T": np.zeros(3)})


@pytest.mark.parametrize("mesh", ["shared", "changing"])
@pytest.mark.parametrize("key, value", [("per", "group:r"), ("kind", "other")])
def test_runs_are_not_added_to_a_mesh_of_no_kind_the_format_has(tmp_path, mesh, key, value):
    p = str(tmp_path / "s.gamut")
    by_group(p, mesh)
    with h5py.File(p, "r+") as f:
        f["mesh"].attrs[key] = np.bytes_(value)
    with pytest.raises(gamut.GamutError, match="E6"):
        with gamut.open(p, mode="a") as s:
            s.add_run({"r": 9.0, "wing": "a"}, fields={"T": np.zeros(3)}, points=np.zeros((3, 2)))


@pytest.mark.parametrize("end", [-5, 2**40])
def test_geometry_given_again_is_not_compared_past_the_stored_cells(tmp_path, end):
    p = str(tmp_path / "s.gamut")
    by_group(p, "changing")
    with h5py.File(p, "r+") as f:
        f["mesh/cell_offsets"][1] = end
    with pytest.raises(gamut.GamutError, match="E10"):
        with gamut.open(p, mode="a") as s:
            s.add_run({"r": 9.0, "wing": "a"}, fields={"T": np.zeros(3)}, points=np.zeros((3, 2)),
                      cells=([5], [0, 3], [0, 1, 2]))


@pytest.mark.parametrize("more", [-1, 1])
def test_runs_are_not_added_to_a_changing_field_of_another_length(tmp_path, more):
    """The new run's values would be read back at other nodes."""
    p = str(tmp_path / "s.gamut")
    changing(p)
    with h5py.File(p, "r+") as f:
        field = f["mesh/node_fields/T"]
        field.resize(field.shape[0] + more, axis=0)
    with pytest.raises(gamut.GamutError, match="E19"):
        gamut.open(p, mode="a")
