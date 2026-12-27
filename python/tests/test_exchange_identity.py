"""What a saved file says of itself (formats/gamut2/SPEC.md 2.4), input
fields, and studies that go on after a write."""

import os
import re

import numpy as np
import pytest

from gamut import exchange
from gamut.exchange import ExchangeError

I64 = np.int64


def small(rows=(1, 2), identity=None, **more):
    s = exchange.new_study()
    s.set_rows(np.array(rows, I64))
    if identity:
        s.set_text("file_id", identity)
        s.set_revision(1)
    s.add_quantity("mach", "1", np.array(rows) / 10)
    s.declare_input("mach", "condition")
    s.add_quantity("cl", "1", np.array(rows, float))
    for name, values in more.items():
        s.add_quantity(name, "1", np.asarray(values, float))
    return s


def saved(study, path, **options):
    study.create(path, **options)
    return exchange.open_study(path)


def refused(f, *a, **k):
    with pytest.raises(ExchangeError) as e:
        f(*a, **k)
    return e.value.rule


def test_a_saved_study_has_an_identity(tmp_path):
    for reader in ("3.1", "3.0"):
        a = saved(small(), tmp_path / f"{reader}.gamut", for_reader=reader)
        if reader == "3.1":
            assert re.fullmatch(r"[0-9a-f]{8}(-[0-9a-f]{4}){3}-[0-9a-f]{12}", a.text("file_id"))
            assert a.revision() == (1, None)
        else:   # Gamut 3.0 takes no batch or layout that has one
            assert a.text("file_id") is None and a.revision() == (None, None)
        # Either can be extended at once.
        a.create_revision(small((3,)), 2, tmp_path / f"{reader}-2.gamut")
        b = exchange.open_study(tmp_path / f"{reader}-2.gamut")
        assert b.text("file_id") == (a.text("file_id") or b.text("file_id")) and b.revision() == (2, 1)
        assert b.rows().tolist() == [1, 2, 3]
    s = small()
    s.set_text("file_id", "mine")
    assert saved(s, tmp_path / "mine.gamut").revision() == (1, None)
    # Results for another study's rows have none.
    r = small()
    r.set_text("computed_from_version_id", a.text("version_id") or "1f0e8f8e-3c1d-4b7e-9a51-2f6c0d9b7a10")
    assert saved(r, tmp_path / "r.gamut").text("file_id") is None


def test_an_unnamed_study_can_be_continued(tmp_path):
    base, batch = small(), small((7,), identity="elsewhere")
    assert refused(base.create_revision, batch, 1, tmp_path / "early.gamut") == "R1"
    base.create_revision(batch, 2, tmp_path / "next.gamut")
    b = exchange.open_study(tmp_path / "next.gamut")
    assert b.revision() == (2, 1) and b.text("file_id") not in (None, "elsewhere")


def test_when_and_by_what(tmp_path):
    a = saved(small(), tmp_path / "a.gamut")
    assert re.fullmatch(r"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ", a.text("created"))
    assert re.fullmatch(r"Gamut \d+\.\d+\.\d+", a.text("writer"))
    old = saved(small(), tmp_path / "old.gamut", for_reader="3.0")
    assert old.text("created") is None and old.text("writer") is None
    s = small()
    for key in ("created", "writer", "version_id"):
        with pytest.raises(ExchangeError):
            s.set_text(key, "x")


def test_an_unchanged_copy_is_the_same_version(tmp_path):
    a = saved(small(identity="s"), tmp_path / "a.gamut")
    names = ("version_id", "created", "file_id")
    copy = saved(a, tmp_path / "copy.gamut", compression=9)
    exchange.repack(tmp_path / "copy.gamut", tmp_path / "again.gamut", compression=0)
    again = exchange.open_study(tmp_path / "again.gamut")
    for key in names:
        assert a.text(key) == copy.text(key) == again.text(key)
    # Results computed from the copy belong to the original.
    r = exchange.new_study()
    r.set_text("computed_from_version_id", again.text("version_id"))
    r.set_rows(np.array([1, 2], I64))
    r.add_quantity("cd", "1", np.array([0.1, 0.2]))
    assert a.add_results(r, 2, tmp_path / "a2.gamut").values == 2
    # A revision, and what another program saved, are other versions.
    assert exchange.open_study(tmp_path / "a2.gamut").text("version_id") != a.text("version_id")
    netCDF4 = pytest.importorskip("netCDF4")
    del netCDF4
    xarray = pytest.importorskip("xarray")
    with xarray.open_dataset(tmp_path / "a.gamut", mask_and_scale=False) as ds:
        ds.load().to_netcdf(tmp_path / "x.nc", format="NETCDF4",
                            encoding={v: {"_FillValue": None} for v in ds.variables})
    try:
        exchange.repack(tmp_path / "x.nc", tmp_path / "x.gamut", complete=("row", "mach", "cl"))
    except ExchangeError as e:   # what xarray adds is not this test's matter
        pytest.skip(str(e))
    assert exchange.open_study(tmp_path / "x.gamut").text("version_id") != a.text("version_id")


def model(tmp_path, name="model", field_role=None, trained=None):
    s = exchange.new_study()
    s.add_support("wall", "m", np.arange(4, dtype=I64), np.arange(12.0).reshape(4, 3))
    s.add_quantity("flux", "W m-2", np.empty((0, 4)), "wall")
    if field_role:
        s.declare_input("flux", field_role, (0.0, 10.0))
    s.add_quantity("t", "K", np.empty((0, 4)), "wall")
    if trained:
        s.set_text("trained_on_version_ids", trained)
    op = exchange.Operation("conduct", "example.linear/1", ["flux"], {"t": "t"}, {})
    s.create_contract(name, 1, [op], tmp_path / f"{name}.gamut")
    return exchange.open_contract(tmp_path / f"{name}.gamut")


def fields(rows=(1, 2), role="condition"):
    s = exchange.new_study()
    s.set_rows(np.array(rows, I64))
    s.add_support("wall", "m", np.arange(4, dtype=I64), np.arange(12.0).reshape(4, 3))
    s.add_quantity("flux", "W m-2", np.arange(4.0 * len(rows)).reshape(-1, 4), "wall")
    if role:
        s.declare_input("flux", role, (0.0, 10.0))
    return s


def test_a_model_names_what_trained_it(tmp_path):
    study = saved(fields(), tmp_path / "s.gamut")
    m = model(tmp_path, trained=study.text("version_id"))
    assert m.layout().text("trained_on_version_ids") == study.text("version_id")
    exchange.repack(tmp_path / "model.gamut", tmp_path / "m2.gamut")
    again = exchange.open_contract(tmp_path / "m2.gamut").layout()
    assert again.text("trained_on_version_ids") == study.text("version_id")
    assert again.text("version_id") == m.layout().text("version_id")
    s = small()
    assert refused(s.set_text, "trained_on_version_ids", "nonsense") == "X10"
    s.set_text("trained_on_version_ids", study.text("version_id"))
    assert refused(s.create, tmp_path / "no.gamut") == "X2"


def test_an_input_field(tmp_path):
    s = fields()
    assert refused(s.declare_input, "flux", "time") == "X2"
    a = saved(s, tmp_path / "s.gamut")
    assert a.input("flux") == ("condition", (0.0, 10.0))
    a.validate()
    assert refused(s.create, tmp_path / "old.gamut", for_reader="3.0") == "X2"
    # A model that says nothing of the role takes it, as does one that agrees.
    for k, role in enumerate((None, "condition")):
        m = model(tmp_path, f"m{k}", role)
        q = m.prepare_request(a, a.rows(), "p", 1)
        want = q.expected()[0]
        q.publish(q.rows(), [exchange.Answer("t", "K", want.dimensions, want.entities, np.ones((2, 4)))],
                  tmp_path / f"p{k}.gamut")
    other = model(tmp_path, "m2", "design")
    assert refused(other.prepare_request, a, a.rows(), "p", 1) == "P2"
    # Inputs miss no value, and results never replace one.
    t = exchange.new_study()
    t.set_rows(np.array([1], I64))
    t.add_support("wall", "m", np.arange(4, dtype=I64), np.arange(12.0).reshape(4, 3))
    t.add_typed_quantity("flux", "W m-2", np.array([[0.0, 1.0, np.nan, 3.0]]), (), "wall",
                   np.array([[0, 0, exchange.FAILED, 0]], np.uint8))
    assert refused(t.declare_input, "flux", "condition") == "X12"


def test_the_layout_of_a_saved_study(tmp_path):
    s = exchange.new_study()
    s.add_quantity("mach", "1", np.empty(0))
    s.declare_input("mach", "condition", (0.0, 1.0))
    s.add_quantity("cl", "1", np.empty(0))
    layout = saved(s, tmp_path / "layout.gamut")
    op = exchange.Operation("lift", "example.poly/1", ["mach"], {"cl": "cl"}, {})
    layout.create_contract("model", 1, [op], tmp_path / "m.gamut")
    m = exchange.open_contract(tmp_path / "m.gamut")
    assert m.identity() == ("model", 1)
    assert m.layout().text("version_id") != layout.text("version_id")


def test_an_invalid_query_gives_no_prediction(tmp_path):
    h5py = pytest.importorskip("h5py")
    s = fields()
    s.add_quantity("other", "1", np.array([1.0, 2.0]))
    s.create(tmp_path / "q.gamut", compression=0)
    with h5py.File(tmp_path / "q.gamut", "r+") as f:
        f["other"][0] = np.inf
    q = exchange.open_study(tmp_path / "q.gamut")
    m = model(tmp_path)
    for _ in range(2):
        assert refused(m.prepare_request, q, q.rows(), "p", 1) == "X8"


BIG = 1 << 18   # float64 values that go straight to the disk


def begun(path, rows=1):
    s = exchange.new_study(path)
    s.set_rows(np.arange(rows, dtype=I64))
    s.add_index_axis("k", BIG)
    parts = (np.full(BIG, float(r)) for r in range(rows))
    s.add_quantity_in_parts("a", "1", np.float64, parts, ("k",))
    return s


def test_a_builder_goes_on_after_its_file(tmp_path):
    s = begun(tmp_path / "a.gamut", 3)
    s.create(tmp_path / "a.gamut")
    s.add_quantity_in_parts("b", "1", np.float64, (np.full(BIG, 7.0 + r) for r in range(3)), ("k",))
    s.create(tmp_path / "b.gamut")
    b = exchange.open_study(tmp_path / "b.gamut")
    b.validate()
    values = b.block("b", b.rows(), {"k": (5, 1)})[0]
    assert values.ravel().tolist() == [7.0, 8.0, 9.0]
    # What it reads is its own, whatever is at the path by now.
    if os.name == "nt":   # the file cannot go while it is open
        with pytest.raises(PermissionError):
            (tmp_path / "a.gamut").unlink()
    else:
        (tmp_path / "a.gamut").unlink()
        begun(tmp_path / "a.gamut", 1).create(tmp_path / "a.gamut")
    assert s.block("a", s.rows(), {"k": (0, 1)})[0].ravel().tolist() == [0.0, 1.0, 2.0]
    s.release()
    assert sorted(p.name for p in tmp_path.iterdir()) == ["a.gamut", "b.gamut"]


def test_a_taken_path_costs_nothing(tmp_path):
    s = begun(tmp_path / "a.gamut", 2)
    (tmp_path / "a.gamut").write_bytes(b"mine")
    with pytest.raises(ExchangeError, match="never replaced"):
        s.create(tmp_path / "a.gamut")
    s.create(tmp_path / "b.gamut")
    (tmp_path / "a.gamut").unlink()
    s.create(tmp_path / "a.gamut")
    for name in ("a.gamut", "b.gamut"):
        read = exchange.open_study(tmp_path / name)
        read.validate()
        assert read.block("a", read.rows(), {"k": (9, 1)})[0].ravel().tolist() == [0.0, 1.0]
    s.release()
    assert sorted(p.name for p in tmp_path.iterdir()) == ["a.gamut", "b.gamut"]


def test_equal_checksums_are_not_equal_values(tmp_path):
    """Two ids whose bytes have the same CRC-32."""
    def on(site, path=None):
        s = small(identity="q")
        s.add_support("probe", "m", np.array([site], I64), np.zeros((1, 3)))
        s.add_quantity("p", "Pa", np.array([[1.0], [2.0]]), "probe")
        return s
    base = saved(on(0), tmp_path / "a.gamut")
    base.create(tmp_path / "copy.gamut")
    batch = exchange.new_study()
    batch.set_rows(np.array([5], I64))
    batch.add_quantity("mach", "1", np.array([0.5]))
    batch.declare_input("mach", "condition")
    batch.add_quantity("cl", "1", np.array([5.0]))
    batch.add_support("probe", "m", np.array([7976584769], I64), np.zeros((1, 3)))
    batch.add_quantity("p", "Pa", np.array([[3.0]]), "probe")
    assert refused(base.create_revision, batch, 2, tmp_path / "r.gamut") == "R3"


def test_an_old_study_grows_past_its_limits(tmp_path):
    def labelled(rows, names):
        s = exchange.new_study()
        s.set_rows(np.array(rows, I64))
        s.add_row_label("shape", "group", names, np.zeros(len(rows), np.int32))
        s.add_quantity("cl", "1", np.ones(len(rows)))
        return s
    names = [f"g{k}" for k in range(256)]
    old = saved(labelled([1], names), tmp_path / "old.gamut", for_reader="3.0")
    old.create_revision(labelled([2], [*names, "one more"]), 2, tmp_path / "new.gamut")
    assert len(exchange.open_study(tmp_path / "new.gamut").row_label("shape")[1]) == 257


def test_results_change_no_declaration(tmp_path):
    base = small(identity="s")
    base.add_row_label("status", "status", ["ok"], np.zeros(2, np.int32))
    base = saved(base, tmp_path / "s.gamut")
    def results(**constants):
        r = exchange.new_study()
        r.set_text("computed_from_version_id", base.text("version_id"))
        r.set_rows(np.array([1, 2], I64))
        r.add_row_label("status", "status", ["ok"], np.zeros(2, np.int32))
        r.add_quantity("cd", "1", np.array([0.1, 0.2]))
        for k, v in constants.items():
            r.add_constant(k, "m2", np.array(v))
        return r
    assert refused(base.add_results, results(area=2.0), 2, tmp_path / "no.gamut") == "R5"
    r = results()
    r.set_display_name("status", "State of the run")
    base.add_results(r, 2, tmp_path / "s2.gamut")
    two = exchange.open_study(tmp_path / "s2.gamut")
    assert two.display_name("status") == "State of the run"
    r = exchange.new_study()
    r.set_text("computed_from_version_id", two.text("version_id"))
    r.set_rows(np.array([1, 2], I64))
    r.add_row_label("status", "status", ["ok"], np.zeros(2, np.int32))
    r.set_display_name("status", "Other")
    r.add_quantity("cm", "1", np.array([0.1, 0.2]))
    assert refused(two.add_results, r, 3, tmp_path / "s3.gamut") == "R3"


def test_files_of_one_builder(tmp_path):
    """The same study until it is changed, then another version of it."""
    s = small()
    a, b = saved(s, tmp_path / "a.gamut"), saved(s, tmp_path / "b.gamut", compression=0)
    assert s.text("file_id") == a.text("file_id") and s.text("version_id") == a.text("version_id")
    for key in ("file_id", "version_id", "created"):
        assert a.text(key) == b.text(key)
    r = exchange.new_study()
    r.set_text("computed_from_version_id", a.text("version_id"))
    r.set_rows(np.array([1], I64))
    r.add_quantity("cd", "1", np.array([0.1]))
    s.add_results(r, 2, tmp_path / "s2.gamut", missing="not observed")
    s.set_text("note", "changed")
    c = saved(s, tmp_path / "c.gamut")
    assert c.text("file_id") == a.text("file_id") and c.text("version_id") != a.text("version_id")


def test_a_changed_file_is_not_read(tmp_path):
    """Another file's bytes under an open study, at the same places."""
    small(identity="a").create(tmp_path / "a.gamut", compression=0)
    other = small(identity="a")
    other.set_text("note", None)
    s = exchange.new_study()
    s.set_rows(np.array([1, 2], I64))
    s.set_text("file_id", "a")
    s.set_revision(1)
    s.add_quantity("mach", "1", np.array([0.1, 0.2]))
    s.declare_input("mach", "condition")
    s.add_quantity("cl", "1", np.array([7.0, 8.0]))
    s.create(tmp_path / "b.gamut", compression=0)
    a = exchange.open_study(tmp_path / "a.gamut")
    if os.name == "nt":   # nor can it be changed
        with pytest.raises(PermissionError), open(tmp_path / "a.gamut", "r+b") as f:
            f.write((tmp_path / "b.gamut").read_bytes())
        return
    with open(tmp_path / "a.gamut", "r+b") as f:
        f.write((tmp_path / "b.gamut").read_bytes())
    for read in (lambda: a.block("cl", a.rows()), a.validate, lambda: a.create(tmp_path / "c.gamut")):
        with pytest.raises(ExchangeError, match="changed after the study was opened"):
            read()
    assert not (tmp_path / "c.gamut").exists()


@pytest.mark.skipif(os.name == "nt", reason="Windows does not say when a file was touched")
def test_a_file_changed_under_its_old_time(tmp_path):
    path = tmp_path / "a.gamut"
    small((1, 2), "s").create(path, compression=0)
    small((3, 4), "s").create(tmp_path / "b.gamut", compression=0)
    a, before = exchange.open_study(path), path.stat()
    # Another name and another permission change nothing in it.
    os.link(path, tmp_path / "link")
    path.chmod(0o600)
    assert a.block("cl", a.rows())[0].tolist() == [1.0, 2.0]
    with open(path, "r+b") as f:
        f.write((tmp_path / "b.gamut").read_bytes())
    os.utime(path, ns=(before.st_atime_ns, before.st_mtime_ns))
    assert path.stat().st_size == before.st_size
    with pytest.raises(ExchangeError, match="changed after the study was opened"):
        a.block("cl", a.rows())


def test_copies_and_heirs_of_a_model(tmp_path):
    study = saved(fields(), tmp_path / "s.gamut")
    m = model(tmp_path, trained=study.text("version_id"))
    m.copy(tmp_path / "copy.gamut")
    copy = exchange.open_contract(tmp_path / "copy.gamut").layout()
    for key in ("version_id", "created", "trained_on_version_ids"):
        assert copy.text(key) == m.layout().text(key)
    op = exchange.Operation("conduct", "example.linear/1", ["flux"], {"t": "t"}, {})
    m.layout().create_contract("other", 1, [op], tmp_path / "other.gamut")
    other = exchange.open_contract(tmp_path / "other.gamut").layout()
    assert other.text("trained_on_version_ids") is None
    assert other.text("version_id") != m.layout().text("version_id")


def test_mesh_label_names_wait_for_their_codes(tmp_path):
    h5py = pytest.importorskip("h5py")
    s = fields()
    s.add_mesh_label("zone", "wall", "sites", np.array([0, 1, 0, 1], np.int32), ["a", "b"])
    s.create(tmp_path / "s.gamut", compression=0)
    with h5py.File(tmp_path / "s.gamut", "r+") as f:
        f["zone"][1] = 9
    s = exchange.open_study(tmp_path / "s.gamut")
    for _ in range(2):
        assert refused(s.mesh_label, "zone") == "X7"


@pytest.mark.skipif(not hasattr(__import__("signal"), "SIGXFSZ"), reason="needs a limit on file sizes")
def test_after_a_full_disk(tmp_path):
    """The failed quantity is supplied again; what was there before it stays."""
    import resource
    import signal
    s = exchange.new_study(tmp_path / "a.gamut", compression=0)
    s.set_rows(np.arange(1))
    s.add_index_axis("k", BIG)
    s.add_quantity_in_parts("a", "1", np.float64, [np.zeros(BIG)], ("k",))
    rng = np.random.default_rng(1)
    parts = [rng.random(BIG) for _ in range(1)]
    held = signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
    limits = resource.getrlimit(resource.RLIMIT_FSIZE)
    try:
        resource.setrlimit(resource.RLIMIT_FSIZE, (8 * BIG + 200_000, limits[1]))
        with pytest.raises(ExchangeError):
            s.add_quantity_in_parts("b", "1", np.float64, iter(parts), ("k",))
    finally:
        resource.setrlimit(resource.RLIMIT_FSIZE, limits)
        signal.signal(signal.SIGXFSZ, held)
    s.add_quantity_in_parts("b", "1", np.float64, iter(parts), ("k",))
    s.create(tmp_path / "a.gamut")
    assert (tmp_path / "a.gamut").stat().st_size > 16 * BIG   # compression=0 still
    a = exchange.open_study(tmp_path / "a.gamut")
    a.validate()
    np.testing.assert_array_equal(a.block("b", a.rows())[0], [parts[0]])
    assert a.block("a", a.rows())[0].max() == 0.0
    s.release()
    a.release()
    assert [p.name for p in tmp_path.iterdir()] == ["a.gamut"]


def test_a_part_keeps_its_shape(tmp_path):
    """[rows, 4 sites, 3 components]: transposed parts are refused."""
    truth = np.arange(24.0).reshape(2, 4, 3)
    def given(parts):
        s = exchange.new_study()
        s.set_rows(np.arange(2))
        s.add_support("wall", "m", np.arange(4), np.arange(12.0).reshape(4, 3))
        s.add_label_axis("component", ["x", "y", "z"])
        s.add_quantity_in_parts("u", "m/s", np.float64, parts, ("component",), "wall")
        return s.block("u", s.rows())[0]
    for parts in (list(truth), [truth], [truth[:1], truth[1]], [truth.ravel()[:5], truth.ravel()[5:]]):
        np.testing.assert_array_equal(given(parts), truth)
    for wrong in (truth[0].T.copy(), truth.transpose(1, 0, 2).copy(), truth[0][None, None]):
        with pytest.raises(ValueError, match="nothing is reshaped"):
            given([wrong])
    flat = truth.ravel()
    np.testing.assert_array_equal(given([flat[:5], flat[5:12], truth[1]]), truth)
    with pytest.raises(ValueError, match="part of a row"):
        given([flat[:5], truth[1], flat[17:]])


def test_threads_with_a_builder_that_goes_on(tmp_path):
    """HDF5 is entered by one thread at a time, also for a further file."""
    import threading
    s = begun(tmp_path / "a.gamut", 1)
    s.create(tmp_path / "a.gamut")
    begun(tmp_path / "b.gamut", 2).create(tmp_path / "b.gamut")
    other, stop, failed = exchange.open_study(tmp_path / "b.gamut"), threading.Event(), []

    def read():
        try:
            while not stop.is_set():
                assert other.block("a", other.rows())[0][1].min() == 1.0
        except BaseException as e:   # shown by the main thread
            failed.append(e)
    thread = threading.Thread(target=read)
    thread.start()
    try:
        for k in range(12):
            s.add_quantity_in_parts(f"q{k}", "1", np.float64, [np.full(BIG, float(k))], ("k",))
    finally:
        stop.set()
        thread.join()
    assert not failed
    s.create(tmp_path / "c.gamut")
    c = exchange.open_study(tmp_path / "c.gamut")
    c.validate()
    assert [c.block(f"q{k}", c.rows())[0].max() for k in range(12)] == list(range(12))


def test_a_refusal_changes_no_version(tmp_path):
    s = small()
    a = saved(s, tmp_path / "a.gamut")
    assert s.revision() == a.revision() == (1, None)
    with pytest.raises((ExchangeError, ValueError)):
        s.add_quantity("cl", "1", np.ones(2))
    assert s.text("version_id") == a.text("version_id")


def test_a_failed_save_gives_no_version(tmp_path):
    (tmp_path / "taken").write_bytes(b"")
    s = small()
    with pytest.raises(ExchangeError):
        s.create(tmp_path / "taken")
    assert s.text("file_id") is None and s.text("version_id") is None
    a = saved(s, tmp_path / "a.gamut")
    s.set_text("note", "changed")
    with pytest.raises(ExchangeError):
        s.create(tmp_path / "taken")
    s.set_text("note", None)
    assert s.text("version_id") == a.text("version_id")


def test_one_place_by_two_names(tmp_path, monkeypatch):
    monkeypatch.chdir(tmp_path)
    s = exchange.new_study("a.gamut", compression=0)
    s.set_rows(np.arange(1))
    s.add_index_axis("k", BIG)
    s.add_quantity_in_parts("a", "1", np.float64, [np.zeros(BIG)], ("k",))
    s.create("./a.gamut")
    assert [p.name for p in tmp_path.iterdir()] == ["a.gamut"]
    assert (tmp_path / "a.gamut").stat().st_size > 8 * BIG


def test_rows_in_any_order_and_reasons_alone(tmp_path):
    rng = np.random.default_rng(4)
    values = rng.random((50, 300))
    values[rng.random(values.shape) < 0.1] = np.nan
    codes = np.where(np.isnan(values), exchange.FAILED, 0).astype(np.uint8)
    s = exchange.new_study()
    s.set_rows(np.arange(50))
    s.add_index_axis("k", 300)
    s.add_typed_quantity("p", "Pa", values, ("k",), reasons=codes)
    s.create(tmp_path / "s.gamut")
    r = exchange.open_study(tmp_path / "s.gamut")
    for _ in range(20):
        rows = rng.permutation(50)[: rng.integers(1, 51)]
        first, n = rng.integers(0, 100), rng.integers(1, 200)
        got, why = r.block("p", rows, {"k": (int(first), int(n))})
        np.testing.assert_array_equal(got, values[rows, first:first + n])
        np.testing.assert_array_equal(why, codes[rows, first:first + n])


def test_blocks_of_many_batches(tmp_path):
    """Shuffled rows, and rows that are each more than a batch."""
    for rows, wide in ((5, 3 << 20), (2, 5 << 21)):
        s = exchange.new_study(tmp_path / f"{rows}.gamut", compression=1)
        s.set_rows(np.arange(rows))
        s.add_index_axis("k", wide)
        base = np.arange(wide, dtype=np.float64)

        def part(r):
            values, codes = base + r * wide, np.zeros(wide, np.uint8)
            values[r::1000], codes[r::1000] = np.nan, exchange.FAILED
            return values, codes
        s.add_quantity_in_parts("p", "Pa", np.float64, (part(r) for r in range(rows)), ("k",))
        s.create(tmp_path / f"{rows}.gamut")
        s.release()
        s = exchange.open_study(tmp_path / f"{rows}.gamut")
        order = np.array([3, 0, 4, 2, 1] if rows == 5 else [1, 0])
        values, codes = s.block("p", order)
        for k, r in enumerate(order):
            want, why = part(r)
            np.testing.assert_array_equal(values[k], want)
            np.testing.assert_array_equal(codes[k], why)
        s.release()


def test_a_large_row_of_several_axes(tmp_path):
    """Its pieces lie along the second and third axis, not the first."""
    shape = (2, 1, 3, 5_000_000)
    s = exchange.new_study(tmp_path / "s.gamut", compression=1)
    s.set_rows(np.arange(2))
    for name, n in zip("abc", shape[1:]):
        s.add_index_axis(name, n)

    def row(r):
        return np.arange(15_000_000, dtype=np.float64).reshape(shape[1:]) + 1e8 * r
    s.add_quantity_in_parts("p", "Pa", np.float64, (row(r) for r in range(2)), tuple("abc"))
    s.create(tmp_path / "s.gamut")
    s.release()
    s = exchange.open_study(tmp_path / "s.gamut")
    values = s.block("p", np.array([1]), {"b": (1, 2)})[0]
    np.testing.assert_array_equal(values[0], row(1)[:, 1:])
    s.release()


def test_one_identity_through_a_results_file(tmp_path):
    s = small()
    a = saved(s, tmp_path / "a.gamut")
    s.set_text("computed_from_version_id", a.text("version_id"))
    s.create(tmp_path / "results.gamut")
    s.set_text("computed_from_version_id", None)
    assert saved(s, tmp_path / "b.gamut").text("file_id") == a.text("file_id")
