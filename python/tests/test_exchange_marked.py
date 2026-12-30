"""What a file of version 3.1 must be (formats/gamut2/SPEC.md 1.2, 2.1.1,
2.4.1, 2.5.7 and 3.2): one change to a valid file, one rule that refuses it."""

import shutil

import h5py
import numpy as np
import pytest

from gamut import exchange, validate
from gamut.exchange import ExchangeError
from test_exchange_stored import study

MARKER = "NEEDS_GAMUT_3.1_OR_LATER"
REFS = h5py.vlen_dtype(h5py.ref_dtype)


@pytest.fixture(scope="module")
def good(tmp_path_factory):
    s, _ = study(2)
    path = tmp_path_factory.mktemp("marked") / "good.gamut"
    s.create(path)
    return path


def text(obj, name, value):
    """A text attribute as this format stores it."""
    raw = value if isinstance(value, bytes) else value.encode()
    if name in obj.attrs:
        del obj.attrs[name]
    obj.attrs.create(name, raw, dtype=h5py.string_dtype("utf-8", max(1, len(raw))))


def stored_again(f, name, *, data=None, edit=None, chunks=True, dtype=None):
    """The dataset `name` created anew with its own properties after `edit`."""
    old = f[name]
    data = old[()] if data is None else data
    plist = old.id.get_create_plist()
    if edit is not None:
        plist = edit(plist) or plist
    kind = old.id.get_type() if dtype is None else dtype
    space = h5py.h5s.create_simple(data.shape) if old.shape else h5py.h5s.create(h5py.h5s.SCALAR)
    new = h5py.Dataset(h5py.h5d.create(f.id, b"new", kind, space, dcpl=plist))
    if data.size:
        new[()] = data
    for k in old.attrs:
        if k == "DIMENSION_LIST":
            new.attrs.create(k, old.attrs[k], dtype=REFS)
        else:
            new.attrs.create(k, old.attrs[k], dtype=old.attrs.get_id(k).dtype)
    if old.is_scale:
        pytest.fail("a scale would lose its references")
    del old, f[name]
    f.move("new", name)
    return f[name]


def filters(*wanted):
    """A chunked creation list with netCDF's fill value and these filters."""
    def edit(old):
        p = h5py.h5p.create(h5py.h5p.DATASET_CREATE)
        p.set_chunk(old.get_chunk())
        p.set_fill_value(np.array(9.969209968386869e36, np.float32))
        for w in wanted:
            {"shuffle": p.set_shuffle, "gzip": lambda: p.set_deflate(4),
             "sum": p.set_fletcher32}[w]()
        return p
    return edit


def contiguous(old):
    p = h5py.h5p.create(h5py.h5p.DATASET_CREATE)
    p.set_fill_value(np.array(9.969209968386869e36, np.float32))
    return p


def fill(value):
    def edit(p):
        p.set_fill_value(np.array(value, np.float32))
    return edit


def never(p):
    p.set_fill_time(h5py.h5d.FILL_TIME_NEVER)


def renamed(f, old, new):
    text(f, new, f.attrs[old])
    del f.attrs[old]


def rows_dimension(f):
    return f["mach"].dims[0][0]


CASES = {
    # 1.2
    "a later version": ("V1", lambda f: renamed(f, MARKER, "NEEDS_GAMUT_3.2_OR_LATER")),
    "a much later version": ("V1", lambda f: renamed(f, MARKER, "NEEDS_GAMUT_3.10_OR_LATER")),
    "another major": ("V1", lambda f: renamed(f, MARKER, "NEEDS_GAMUT_4.0_OR_LATER")),
    "unreleased work": ("V1", lambda f: renamed(f, MARKER, "NEEDS_GAMUT_UNRELEASED")),
    "a leading zero": ("V1", lambda f: renamed(f, MARKER, "NEEDS_GAMUT_3.01_OR_LATER")),
    "two markers": ("V1", lambda f: text(f, "NEEDS_GAMUT_3.0_OR_LATER", "x")),
    "marked 3.0": ("X2", lambda f: renamed(f, MARKER, "NEEDS_GAMUT_3.0_OR_LATER")),
    "marked 2.9": ("X2", lambda f: renamed(f, MARKER, "NEEDS_GAMUT_2.9_OR_LATER")),
    "marker of a number": ("X4", lambda f: f.attrs.create(MARKER, 1)),
    "marker without a reason": ("X10", lambda f: text(f, MARKER, b"\0")),
    "marker removed": (None, lambda f: f.attrs.__delitem__(MARKER)),
    # 2.4.1
    "no version id": ("X2", lambda f: f.attrs.__delitem__("version_id")),
    "version id in capitals": ("X10", lambda f: text(
        f, "version_id", f.attrs["version_id"].decode().replace("-4", "-A").upper())),
    "a version id of zeros": ("X10", lambda f: text(f, "version_id", "00000000-0000-0000-0000-000000000000")),
    "ancestors without a parent": ("X10", lambda f: text(f, "ancestor_version_ids", "1" * 8 + "-1111" * 3 + "-" + "1" * 12)),
    "results with a file_id": ("X10", lambda f: text(f, "computed_from_version_id", "1" * 8 + "-1111" * 3 + "-" + "1" * 12)),
    "a prediction's version in a study": ("X2", lambda f: text(f, "gamut_model_version_id", "1" * 8 + "-1111" * 3 + "-" + "1" * 12)),
    # 2.1.1
    "a long name on the rows": ("X2", lambda f: text(rows_dimension(f), "long_name", "Run")),
    "a long name on a reason plane": ("X2", lambda f: text(f["gamut_reason_spectrum"], "long_name", "why")),
    "a long name with a line break": ("X3", lambda f: text(f["mach"], "long_name", "a\nb")),
    "a long name that is not UTF-8": ("X4", lambda f: text(f["mach"], "long_name", b"\xff\xfe")),
    "a long name too long": ("X3", lambda f: text(f["mach"], "long_name", "x" * 1025)),
    # 3.2
    "REFERENCE_LIST": ("X2", lambda f: f["row"].attrs.create("REFERENCE_LIST", 1)),
    "contiguous": ("X5", lambda f: stored_again(f, "speed", edit=contiguous)),
    "without a checksum": ("X5", lambda f: stored_again(f, "speed", edit=filters("shuffle", "gzip"))),
    "without gzip": ("X5", lambda f: stored_again(f, "speed", edit=filters("sum"))),
    "checksum before gzip": ("X5", lambda f: stored_again(f, "speed", edit=filters("shuffle", "sum", "gzip"))),
    "gzip before shuffle": ("X5", lambda f: stored_again(f, "speed", edit=filters("gzip", "shuffle", "sum"))),
    "without shuffle": (None, lambda f: stored_again(f, "speed", edit=filters("gzip", "sum"))),
    "fill value 0": ("X5", lambda f: stored_again(f, "speed", edit=fill(0))),
    "fill value NaN": ("X5", lambda f: stored_again(f, "speed", edit=fill(np.nan))),
    "never filled": ("X5", lambda f: stored_again(f, "speed", edit=never)),
    "_FillValue": ("X2", lambda f: f["speed"].attrs.create("_FillValue", np.float32(9.969209968386869e36))),
    "another attribute": ("X2", lambda f: text(f["speed"], "standard_name", "speed")),
    "a value never written": ("X8", lambda f: f["speed"].__setitem__((0, 0), 9.969209968386869e36)),
    "a reason never written": ("X12", lambda f: f["gamut_reason_spectrum"].__setitem__((0, 0, 0, 0), 255)),
    # 2.5.7
    "an empty entry": ("X7", lambda f: f["gamut_table_status"].__setitem__(1, b"")),
    "a repeated entry": ("X7", lambda f: f["gamut_table_status"].__setitem__(1, f["gamut_table_status"][0])),
    "an entry with a tab": ("X3", lambda f: f["gamut_table_status"].__setitem__(1, b"a\tb")),
    "an entry that is not UTF-8": ("X3", lambda f: f["gamut_table_status"].__setitem__(1, b"\xff")),
    "a table that nothing declares": ("X2", lambda f: f["status"].attrs.__delitem__("gamut_table")),
    "both forms": ("X2", lambda f: text(f["status"], "gamut_labels", "a/b/c")),
    "another form of table": ("X2", lambda f: text(f["status"], "gamut_table", "2")),
    "no table": ("X2", lambda f: f.__delitem__("gamut_table_status")),
}


@pytest.mark.parametrize("case", CASES)
def test_one_change_one_rule(good, tmp_path, case):
    rule, change = CASES[case]
    path = tmp_path / "changed.gamut"
    shutil.copyfile(good, path)
    with h5py.File(path, "r+", libver=("v110", "v110")) as f:
        change(f)
    if case == "marker removed":
        # Then a file of version 3.0, which has none of this.
        with pytest.raises(ExchangeError) as e:
            exchange.open_study(path)
        assert e.value.rule in ("X2", "X5")
        return
    if rule is None:
        exchange.open_study(path, check="all")
        exchange.open_study(path).validate()
        return
    with pytest.raises(ExchangeError) as whole:
        exchange.open_study(path, check="all")
    assert whole.value.rule == rule, whole.value
    with pytest.raises(ExchangeError) as read:
        exchange.open_study(path).validate()
    assert read.value.rule == rule, read.value


def test_a_later_file_says_what_it_needs(good, tmp_path):
    path = tmp_path / "later.gamut"
    shutil.copyfile(good, path)
    with h5py.File(path, "r+", libver=("v110", "v110")) as f:
        renamed(f, MARKER, "NEEDS_GAMUT_3.7_OR_LATER")
        text(f, "NEEDS_GAMUT_3.7_OR_LATER", "sparse\u0007 fields")
    for read in (exchange.open_study, exchange.open_contract, exchange.identify,
                 lambda p: exchange.repack(p, tmp_path / "x.gamut")):
        with pytest.raises(ExchangeError, match="3.7") as e:
            read(path)
        assert e.value.rule == "V1" and "sparse" in e.value.message and "\u0007" not in str(e.value)


def chunk(path, name, k=0):
    with h5py.File(path) as f:
        info = f[name].id.get_chunk_info(k)
        return info.byte_offset, info.size


def damaged(good, tmp_path, name):
    path = tmp_path / "damaged.gamut"
    data = bytearray(good.read_bytes())
    at, size = chunk(good, name)
    data[at + size // 2] ^= 4
    path.write_bytes(data)
    return path


def test_damage_in_one_field_leaves_the_others(good, tmp_path):
    path = damaged(good, tmp_path, "speed")
    finding, = validate(path).errors
    assert finding.rule == "V3" and "speed" in finding.path
    with pytest.raises(ExchangeError, match="V3.*speed"):
        exchange.open_study(path, check="all")
    s = exchange.open_study(path)
    rows = s.rows()
    for _ in range(2):   # refused again, not returned the second time
        with pytest.raises(ExchangeError, match="V3.*speed"):
            s.block("speed", rows)
    np.testing.assert_array_equal(s.block("profile", rows)[0],
                                  exchange.open_study(good).block("profile", rows)[0])
    with pytest.raises(ExchangeError, match="V3"):
        s.validate()
    assert not s.checked
    s.block("profile", rows)


def test_damaged_rows_stop_everything(good, tmp_path):
    s = exchange.open_study(damaged(good, tmp_path, "row"))
    for read in (s.rows, lambda: s.block("speed", np.array([1])), lambda: s.support("wall"),
                 lambda: s.row_label("status")):
        with pytest.raises(ExchangeError, match="V3.*row"):
            read()
    assert s.names(exchange.QUANTITIES)   # what opening checked still stands


def unwritten(f, name):
    """The dataset `name` created again with its properties and no chunk."""
    old = f[name]
    plist, kind, space = old.id.get_create_plist(), old.id.get_type(), old.id.get_space()
    new = h5py.Dataset(h5py.h5d.create(f.id, b"new", kind, space, dcpl=plist))
    for k in old.attrs:
        new.attrs.create(k, old.attrs[k],
                         dtype=REFS if k == "DIMENSION_LIST" else old.attrs.get_id(k).dtype)
    del old, f[name]
    f.move("new", name)
    return f[name]


def test_a_missing_chunk(good, tmp_path):
    path = tmp_path / "missing.gamut"
    shutil.copyfile(good, path)
    with h5py.File(path, "r+", libver=("v110", "v110")) as f:
        unwritten(f, "speed")
    with pytest.raises(ExchangeError, match="V3.*speed"):
        exchange.open_study(path, check="all")


def test_a_chunk_that_skipped_a_filter(good, tmp_path):
    path = tmp_path / "skipped.gamut"
    shutil.copyfile(good, path)
    with h5py.File(path, "r+", libver=("v110", "v110")) as f:
        _, raw = f["speed"].id.read_direct_chunk((0,) * 2)
        d = unwritten(f, "speed")
        d.id.write_direct_chunk((0,) * 2, raw, filter_mask=4)
        assert d.id.get_chunk_info(0).filter_mask == 4
    with pytest.raises(ExchangeError, match="V3.*speed"):
        exchange.open_study(path, check="all")


def test_the_budget(good):
    with pytest.raises(ExchangeError, match="V2"):
        exchange.open_study(good, check="all", memory=1000)
    # Parts can still be read, straight into the caller's arrays.
    s = exchange.open_study(good, memory=2000)
    np.testing.assert_array_equal(s.block("speed", s.rows())[0],
                                  exchange.open_study(good).block("speed", s.rows())[0])


def changed(good, tmp_path, name, at, value):
    path = tmp_path / "changed.gamut"
    shutil.copyfile(good, path)
    with h5py.File(path, "r+", libver=("v110", "v110")) as f:
        f[name][at] = value
    return path


def test_what_stands_on_a_bad_support(good, tmp_path):
    """Refused also when it was read before the fault was found."""
    s = exchange.open_study(changed(good, tmp_path, "gamut_points_wall", (1, 1), np.inf))
    on_wall = [n for n in s.names(exchange.QUANTITIES) if s.describe(n)[1] == "wall"
               and s.describe(n)[2][1][0] == "sites"]
    rows = s.rows()
    s.block(on_wall[0], rows)
    for read in (lambda: s.support("wall"), lambda: s.block(on_wall[0], rows), lambda: s.cells("wall")):
        with pytest.raises(ExchangeError, match="X8.*wall"):
            read()


def test_names_are_told_once_their_codes_are_checked(good, tmp_path):
    s = exchange.open_study(changed(good, tmp_path, "status", 0, 77))
    with pytest.raises(ExchangeError, match="X7.*status"):
        s._row_label_info(s.names(exchange.ROW_LABELS).index("status"))
    s.release()
    s = exchange.open_study(changed(good, tmp_path, "component", 0, 1))
    with pytest.raises(ExchangeError, match="X7.*component"):
        s.axis("component")


def test_chunks_too_tall_for_the_budget(tmp_path):
    """Valid, and reading them in order would hold the whole array."""
    shape = (100, 40000)
    s = exchange.new_study()
    s.set_rows(np.arange(shape[0]))
    s.add_index_axis("k", shape[1])
    s.add_typed_quantity("p", "Pa", np.ones(shape), ("k",))
    s.create(tmp_path / "s.gamut")
    with h5py.File(tmp_path / "s.gamut", "r+", libver=("v110", "v110")) as f:
        old = f["p"]
        plist = old.id.get_create_plist()
        plist.set_chunk((100, 400))
        new = h5py.Dataset(h5py.h5d.create(f.id, b"new", old.id.get_type(), old.id.get_space(), dcpl=plist))
        new[()] = 1.0
        for k in old.attrs:
            new.attrs.create(k, old.attrs[k], dtype=REFS if k == "DIMENSION_LIST" else old.attrs.get_id(k).dtype)
        del old, f["p"]
        f.move("new", "p")
    s = exchange.open_study(tmp_path / "s.gamut", memory=8_000_000)
    assert s.block("p", np.array([3]), {"k": (7, 2)})[0].tolist() == [[1.0, 1.0]]
    with pytest.raises(ExchangeError, match="V2.*shape of its chunks"):
        s.validate()
    exchange.open_study(tmp_path / "s.gamut").validate()
