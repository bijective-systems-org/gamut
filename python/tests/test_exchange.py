"""gamut/2 through the installed package: one core for both formats, told
apart by their format attribute; a contract applied to rows of a study
after both are closed, answers checked by the core before publication,
views that end with their owner, correspondences read back pair by pair,
and the gamut/1 layer left as it was. A core of an earlier commit, and a
file of the earlier draft, are refused."""

from __future__ import annotations

import copy
import ctypes
import importlib
import platform
import subprocess
import sys
from pathlib import Path

import h5py
import numpy as np
import pytest

import gamut
from gamut import _lib, _models, exchange

EXAMPLES = Path(__file__).resolve().parents[2] / "formats" / "gamut2" / "examples"
MARKING = "Example data for the design team"
LARGE = 2**53 + 1   # not a float64
ROWS = np.array([7, LARGE, 12], dtype=np.int64)
SPEED = np.array([2.5, 4.0, 3.0])
WALL = np.array([[310.0, 312.0, 315.0], [305.0, 306.0, 308.0], [320.0, 318.0, 316.0]])
OUTLET = np.array([5, 9, 4], dtype=np.int64)
CONDUCTANCE = np.array([2.0, 1.5, 1.0])
TABLE = np.frombuffer(b"\x00\xff\x7fG\x00", dtype=np.uint8)
REPR = "velocity = speed x (1, 2, 3)"
COOLING = ("cooling", "example.duct/1", ["speed", "wall"], {"heat_flux": "flux", "cycles": "count"})
OUTFLOW = ("outlet", "example.outlet/1", ["speed"], {"outflow": "velocity"})


def gamut1_round_trip(folder: Path) -> Path:
    path = folder / "polar.gamut"
    with gamut.create(str(path), writer="tests", parameters={"alpha": "degree"},
                      scalars={"cl": "1"}) as s:
        s.add_run({"alpha": 2.0, "cl": 0.25})
    with gamut.open(str(path)) as f:
        assert f.get_scalar("cl").tolist() == [0.25]
    assert gamut.validate(str(path)).ok
    return path


def root_text(path: Path, key: str) -> str | None:
    with h5py.File(path, "r") as f:
        value = f.attrs.get(key)
    return value.decode("utf-8") if isinstance(value, bytes) else value


class _Earlier:
    """A loaded core of an earlier commit: it lacks the named functions, or
    its gamut_exchange_format names another format."""

    def __init__(self, dll, *missing: str, format: bytes | None = None):
        self._dll, self._missing, self._format = dll, missing, format

    def __getitem__(self, name: str):
        if name in self._missing:
            raise AttributeError(name)
        if name == "gamut_exchange_format" and self._format is not None:
            return _Returns(self._format)
        return self._dll[name]


class _Returns:
    def __init__(self, value: bytes):
        self._value = value

    def __call__(self) -> bytes:
        return self._value


def test_one_core_serves_both_formats():
    assert gamut.exchange is exchange
    assert exchange._library.path == gamut.library_path()
    assert gamut.FORMAT == "gamut/1" and exchange.FORMAT == "gamut/2"


def test_a_core_of_an_earlier_commit_is_refused():
    for core, shown in ((_Earlier(_lib._lib, "gamut_exchange_format"), "lacks gamut_exchange_format"),
                        (_Earlier(_lib._lib, "gamut_exchange_publish_prediction_with"),
                         "lacks gamut_exchange_publish_prediction_with"),
                        (_Earlier(_lib._lib, format=b"gamut-draft/2"),
                         "writes gamut-draft/2, not gamut/2")):
        with pytest.raises(ImportError, match="GAMUT_LIBRARY") as refused:
            exchange._bind(core, _lib.path)
        assert shown in str(refused.value) and "same release" in str(refused.value)


def write_sources(folder: Path) -> tuple[Path, Path]:
    runs_path, model_path = folder / "runs.nc", folder / "model.nc"
    with exchange.new_study() as runs:
        runs.set_text("file_id", "duct-runs")
        runs.set_revision(1)
        runs.set_text("marking", MARKING)
        runs.set_rows(ROWS)
        runs.add_index_axis("station", 3)
        runs.add_typed_quantity("speed", "m/s", SPEED)
        runs.add_typed_quantity("wall", "K", WALL, ("station",))
        runs.create(runs_path)
    with exchange.new_study() as layout:
        layout.set_text("marking", MARKING)
        layout.add_index_axis("station", 3)
        layout.add_support("outlet", "m", OUTLET, np.array([[0.0, 0.0], [1.0, 0.0], [2.0, 0.0]]))
        layout.add_typed_quantity("speed", "m/s", np.empty(0))
        layout.declare_input("speed", "condition", (0.5, 50.0))
        layout.add_typed_quantity("wall", "K", np.empty((0, 3)), ("station",))
        layout.declare_input("wall", "condition", (280.0, 500.0))
        layout.add_typed_quantity("heat_flux", "W m-2", np.empty(0))
        layout.add_typed_quantity("cycles", "1", np.empty(0, dtype=np.int64))
        layout.add_typed_quantity("outflow", "m/s", np.empty((0, 3), dtype=np.float32),
                                  support="outlet")
        operations = [exchange.Operation(*COOLING, {"conductance": CONDUCTANCE, "table": TABLE}),
                      exchange.Operation(*OUTFLOW, repr=REPR)]
        layout.create_contract("duct-model", 1, operations, model_path)
    return runs_path, model_path


def test_both_formats_declare_themselves_in_one_attribute(tmp_path):
    runs_path, model_path = write_sources(tmp_path)
    legacy = gamut1_round_trip(tmp_path)
    assert root_text(legacy, "format") == "gamut/1"
    assert root_text(runs_path, "format") == root_text(model_path, "format") == "gamut/2"
    with gamut.open(str(runs_path)) as runs, gamut.open(legacy) as earlier:
        assert (runs.format, earlier.format) == ("gamut/2", "gamut/1")
    with pytest.raises(gamut.GamutError, match="model of gamut/2"):
        gamut.open(str(model_path))


def test_a_contract_has_no_rows_to_extract(tmp_path):
    _, model = write_sources(tmp_path)
    dst = tmp_path / "subset.gamut"
    before = model.read_bytes()
    for rows in ([0], slice(0, 1)):
        with pytest.raises(gamut.GamutError, match="model contract has no study rows") as error:
            gamut.extract(model, dst, rows)
        assert "gamut get" not in str(error.value)
        assert not dst.exists() and model.read_bytes() == before


def test_a_mask_and_a_key_read_as_a_path_are_refused(tmp_path):
    with exchange.new_study() as layout:
        layout.set_rows(ROWS)
        with pytest.raises(TypeError, match=r"speed: .*\(a mask would be dropped"):
            layout.add_typed_quantity("speed", "m/s", np.ma.masked_array(SPEED, mask=SPEED == SPEED[0]))
    with exchange.new_study() as layout:
        layout.add_typed_quantity("speed", "m/s", np.empty(0))
        layout.declare_input("speed", "condition", (0.5, 50.0))
        layout.add_typed_quantity("heat_flux", "W m-2", np.empty(0))
        numbers = {"dense/kernel": np.ones(2), "dense": np.zeros(1)}
        with pytest.raises(ValueError, match="numbers dense/kernel: a key holds no '/'"):
            layout.create_contract("m", 1, [exchange.Operation("m", "t", ["speed"], {"heat_flux": "flux"}, numbers)],
                                   tmp_path / "m.nc")
    assert not (tmp_path / "m.nc").exists()


def test_every_public_method_has_a_docstring():
    for cls in (exchange.Study, exchange.Contract, exchange.Request, exchange.Expected):
        for name, member in vars(cls).items():
            assert name.startswith("_") or member.__doc__, f"{cls.__name__}.{name}"
    # The docstrings that list what a call takes list what it accepts.
    texts = ("file_id", "title", "license", "source", "references", "note", "marking")
    with exchange.new_study() as study:
        for key in texts:
            assert study.text(key) is None
            study.set_text(key, "some text")
            assert study.text(key) == "some text"
            assert f'"{key}"' in exchange.Study.set_text.__doc__ and f'"{key}"' in exchange.Study.text.__doc__
        study.set_rows(ROWS)
        study.add_typed_quantity("speed", "m/s", SPEED)
        for role in ("design", "condition", "time"):
            study.declare_input("speed", role)
            assert study.input("speed") == (role, None) and f'"{role}"' in exchange.Study.declare_input.__doc__
        for role in ("group", "categorical", "split", "status"):
            study.add_row_label(role, role, ["a"], np.zeros(3, np.int64))
            assert study.row_label(role)[0] == role and f'"{role}"' in exchange.Study.add_row_label.__doc__


def test_a_wrong_argument_says_what_was_given_and_what_to_give(tmp_path):
    makes = r"numpy\.asarray\(x, numpy\.{}\) makes one"
    with exchange.new_study() as study:
        for call, says in (
                (lambda: study.set_rows([1, 2]), "row IDs: .*int64 is required, not a list .*" + makes.format("int64")),
                (lambda: study.set_rows(range(2)), "not a range"),
                (lambda: study.add_typed_quantity("p", "Pa", [1.0]),
                 "p: .*float32, int64 or float64 is required, not a list .*" + makes.format("float64")),
                (lambda: study.add_typed_quantity("p", "Pa", np.ones(1, np.int32)),
                 "not an array of int32 .*" + makes.format("int64")),
                (lambda: study.add_row_label("m", "group", ["a"], np.zeros(1, np.int8)),
                 "m: .*int32 or int64 is required, not an array of int8 .*" + makes.format("int64"))):
            with pytest.raises(TypeError, match=says) as e:
                call()
            assert "mask" not in str(e.value)
        with pytest.raises(ValueError, match=r"p: shape \(1,\) given.*no rows: call set_rows first"):
            study.add_quantity("p", "Pa", np.ones(1))
        study.set_rows(ROWS)
        with pytest.raises(ValueError, match=r"p: shape \(1,\) given, \(3,\) required for row \(nothing is reshaped\)"):
            study.add_quantity("p", "Pa", np.ones(1))
        study.add_quantity("p", "Pa", np.ones(3))
        for bounds in ((1, None), (1,), 5, ("0", "1")):
            with pytest.raises(TypeError, match="p: bounds are two numbers"):
                study.declare_input("p", "design", bounds)
        study.declare_input("p", "design", (np.float32(0), 1))
        assert study.input("p") == ("design", (0.0, 1.0))
        with pytest.raises(ValueError, match="QUANTITIES.*not 'quantities'"):
            study.names("quantities")

    runs_path, model_path = write_sources(tmp_path)
    gamut1 = gamut1_round_trip(tmp_path)
    with exchange.open_study(runs_path) as runs, exchange.open_contract(model_path) as model, \
            gamut.open(str(gamut1)) as polar:
        for wrong in (model, polar):
            with pytest.raises(TypeError, match="query: a study of gamut.exchange is required"):
                model.prepare_request(wrong, ROWS, "r", 1)
            with pytest.raises(TypeError, match="batch: a study of gamut.exchange is required"):
                runs.create_revision(wrong, 2, tmp_path / "r2.nc")
    assert not (tmp_path / "r2.nc").exists()


def test_a_cell_field_read_as_a_node_field_names_the_call_that_reads_it():
    with exchange.new_study() as study:
        study.set_rows(ROWS)
        study.add_support("plate", "m", np.arange(3), np.array([[0.0, 0], [1, 0], [0, 1]]))
        study.set_cells("plate", np.array([0]), np.array([5], "u1"), np.array([0, 3]), np.arange(3))
        study.add_cell_quantity("heat", "W", np.ones((3, 1)), "plate")
        with pytest.raises(exchange.ExchangeError, match=r"heat is a cell field; read it with cell_block \("):
            study.block("heat", ROWS)
        assert study.cell_block("heat", "plate", ROWS)[0].shape == (3, 1)


def test_a_file_of_the_earlier_draft_is_refused(tmp_path):
    runs_path, _ = write_sources(tmp_path)
    with h5py.File(runs_path, "r+") as f:     # the draft's root marker in place of format
        del f.attrs["format"]
        f.attrs["gamut_draft"] = np.bytes_(b"gamut-draft/2")
    for read in (exchange.identify, exchange.open_study):
        with pytest.raises(exchange.ExchangeError):
            read(runs_path)


def test_a_prediction_records_the_versions_it_was_made_from(tmp_path):
    runs_path, model_path = write_sources(tmp_path)
    with exchange.open_study(runs_path, check="as_read") as runs, exchange.open_contract(model_path) as model:
        request = model.prepare_request(runs, ROWS, "duct-out", 1, strict=True)
        assert request.remarks() == []
        answers = []
        for e in request.expected():
            shape = tuple(d[2] for d in e.dimensions)
            answers.append(exchange.Answer(e.result, e.units, e.dimensions, e.entities,
                                           np.ones(shape, e.dtype)))
        request.publish(ROWS, answers, tmp_path / "out.nc")
        exchange.repack(tmp_path / "out.nc", tmp_path / "out30.nc", for_reader="3.0")
        versions = model.layout().text("version_id"), runs.text("version_id")
    with exchange.open_study(tmp_path / "out.nc") as out:
        assert (out.text("model_version_id"), out.text("query_version_id")) == versions
        assert None not in versions and len({*versions, out.text("version_id")}) == 3
        assert out.attribution().query == ("duct-runs", 1)
    with exchange.open_study(tmp_path / "out30.nc") as out:
        assert out.text("model_version_id") is None and out.text("query_version_id") is None


def test_a_request_says_what_it_does_not_use(tmp_path, capsys):
    with exchange.new_study() as layout:
        layout.add_support("wall", "m", np.array([1, 2]), np.array([[0.0], [1.0]]))
        layout.add_coordinate_axis("freq", "Hz", np.array([1.0, 2.0]))
        layout.add_constant("area", "m2", np.array(2.5))
        layout.add_typed_quantity("speed", "m/s", np.empty(0))
        layout.declare_input("speed", "condition", (0.5, 50.0))
        layout.add_typed_quantity("p", "Pa", np.empty((0, 2, 2)), ("freq",), "wall")
        layout.create_contract("m", 1, [exchange.Operation("m", "t", ["speed"], {"p": "p"}, {})],
                               tmp_path / "m.gamut")

    def query(area=2.5, move=0.0, freq=2.0):
        s = exchange.new_study()
        s.set_text("file_id", "q")
        s.set_revision(1)
        s.set_rows(ROWS)
        s.add_support("wall", "m", np.array([1, 2]), np.array([[0.0], [1.0 + move]]))
        s.add_coordinate_axis("freq", "Hz", np.array([1.0, freq]))
        s.add_constant("area", "m2", np.array(area))
        s.add_typed_quantity("speed", "m/s", np.array([1.0, 2.0, 3.0]))
        s.add_row_label("status", "status", ["converged", "failed"], np.array([0, 1, 0]))
        return s

    with exchange.open_contract(tmp_path / "m.gamut") as model:
        same = model.prepare_request(query(), ROWS, "r", 1, strict=True)
        assert same.remarks() == ['label/status of the requested rows is "converged" in 2, "failed" in 1']
        other = query(area=3.0, move=0.5, freq=4.0)
        capsys.readouterr()
        remarks = model.prepare_request(other, ROWS[1:2], "r", 1, use_model_constants=True, strict=True).remarks()
        assert len(remarks) == 4
        assert remarks[0] == "quantity/area is 3 m2 in the query and 2.5 m2 in the model; the prediction has the model's"
        # Shown without being asked, all but the status.
        shown = capsys.readouterr().err
        assert all(r in shown for r in remarks[:3]) and "status" not in shown
        assert "site ID 2 is at another point" in remarks[1] and remarks[1].startswith("support/wall")
        assert remarks[2].startswith("axis/freq has other positions")
        assert remarks[3] == 'label/status of the requested rows is "failed" in 1'
        with pytest.raises(exchange.ExchangeError, match="area is 3 m2.*first of 3 differences") as e:
            model.prepare_request(other, ROWS, "r", 1)
        assert e.value.rule == "P2"


def test_a_contract_reads_back_without_running_anything(tmp_path):
    runs_path, model_path = write_sources(tmp_path)
    assert exchange.identify(runs_path) == exchange.STUDY
    assert exchange.identify(model_path) == exchange.CONTRACT
    assert exchange.identify(gamut1_round_trip(tmp_path)) == exchange.V1_DATA
    with exchange.open_contract(model_path) as model:
        assert model.identity() == ("duct-model", 1) and model.parent_revision() is None
        layout = model.layout()
        assert layout.text("marking") == MARKING and layout.row_count() == 0
        assert layout.input("speed") == ("condition", (0.5, 50.0))
        assert layout.describe("outflow") == ("m/s", "outlet",
                                              [("row", "row", 0), ("sites", "outlet", 3)])
        assert layout.dtype("outflow") == np.float32 and layout.dtype("cycles") == np.int64
        assert model.operations() == [exchange.Operation(*COOLING), exchange.Operation(*OUTFLOW,
                                                                                    repr=REPR)]
        numbers = model.numbers("cooling")
        assert sorted(numbers) == ["conductance", "table"]
        assert numbers["table"].dtype == np.uint8 and numbers["table"].tobytes() == TABLE.tobytes()
        assert numbers["conductance"].dtype == np.float64
        assert numbers["conductance"].tobytes() == CONDUCTANCE.tobytes()
        assert model.numbers("outlet") == {}
        with pytest.raises(ValueError, match="no operation heating"):
            model.numbers("heating")
        model.copy(tmp_path / "copy.nc")
    with exchange.open_contract(tmp_path / "copy.nc") as copy:
        assert copy.identity() == ("duct-model", 1)
        assert copy.numbers("cooling")["table"].tobytes() == TABLE.tobytes()


def test_answers_are_checked_against_the_request_before_publication(tmp_path):
    runs_path, model_path = write_sources(tmp_path)
    with exchange.open_study(runs_path) as runs, exchange.open_contract(model_path) as model:
        request = model.prepare_request(runs, np.array([12, LARGE], dtype=np.int64),
                                        "duct-flux", 1)
    # Both sources are released: the request is a snapshot.
    path = tmp_path / "prediction.nc"
    with request:
        assert request.model() == ("duct-model", 1) and request.query() == ("duct-runs", 1)
        assert request.result() == ("duct-flux", 1)
        rows = request.rows()
        assert rows.dtype == np.int64 and rows.tolist() == [12, LARGE]
        inputs = request.inputs()
        assert inputs.text("file_id") is None and inputs.rows().tolist() == [12, LARGE]
        speed, _ = inputs.block("speed", rows)
        wall, _ = inputs.block("wall", rows)
        assert speed.tolist() == [3.0, 4.0] and wall.tolist() == [WALL[2].tolist(), WALL[1].tolist()]

        expected = {e.result: e for e in request.expected()}
        assert sorted(expected) == ["cycles", "heat_flux", "outflow"]
        outflow = expected["outflow"]
        assert outflow.units == "m/s" and outflow.dtype == np.float32 and outflow.shape == (2, 3)
        assert outflow.dimensions == [("row", "row", 2), ("sites", "outlet", 3)]
        assert outflow.entities.tolist() == OUTLET.tolist()
        assert expected["cycles"].dtype == np.int64 and expected["cycles"].entities is None
        assert expected["heat_flux"].dimensions == [("row", "row", 2)]

        # The application computes; the library never does.
        values = {"heat_flux": speed * ((wall - 300.0) @ CONDUCTANCE),
                  "cycles": np.array([3, 1], dtype=np.int64),
                  "outflow": (speed[:, None] * np.array([1.0, 2.0, 3.0])).astype(np.float32)}
        answers = {name: exchange.Answer(e.result, e.units, e.dimensions, e.entities, values[name])
                   for name, e in expected.items()}

        def refused(changes: dict, given_rows=rows) -> Exception:
            given = [answers[name]._replace(**changes.get(name, {})) for name in answers]
            with pytest.raises((exchange.ExchangeError, ValueError, TypeError)) as e:
                request.publish(given_rows, given, path)
            assert not path.exists()
            return e.value

        def rule(e: Exception) -> str:
            return e.rule if isinstance(e, exchange.ExchangeError) else ""

        assert rule(refused({"heat_flux": {"units": "kW m-2"}})) == "P9"
        assert rule(refused({"outflow": {"entities": OUTLET[[1, 0, 2]]}})) == "P9"
        assert rule(refused({}, rows[::-1].copy())) == "P9"
        assert rule(refused({"outflow": {"values": values["outflow"].astype(np.float64)}})) == "P9"
        # The same count transposed: refused here when it contradicts the
        # declared extents, and by the core when the declaration follows it.
        transposed = np.ascontiguousarray(values["outflow"].T)
        e = refused({"outflow": {"values": transposed}})
        assert isinstance(e, ValueError) and "(3, 2)" in str(e) and "(2, 3)" in str(e)
        swapped = [outflow.dimensions[1], outflow.dimensions[0]]
        assert rule(refused({"outflow": {"values": transposed, "dimensions": swapped}})) == "P9"
        e = refused({"outflow": {"values": np.asfortranarray(np.ones((2, 3), np.float32))}})
        assert isinstance(e, ValueError)
        e = refused({"cycles": {"values": values["cycles"].astype(np.int32)}})
        assert isinstance(e, TypeError)
        with pytest.raises(exchange.ExchangeError) as missing:
            request.publish(rows, [answers["heat_flux"], answers["outflow"]], path)
        assert missing.value.rule == "P9" and not path.exists()

        # The request is unchanged by every refusal.
        assert request.publish(rows, list(answers.values()), path) == ""
        with pytest.raises(exchange.ExchangeError):
            request.publish(rows, list(answers.values()), path)   # never replaced

    assert exchange.identify(path) == exchange.STUDY
    with exchange.open_study(path) as result:
        assert result.text("file_id") == "duct-flux" and result.revision() == (1, None)
        assert result.text("marking") == MARKING
        assert result.rows().tolist() == [12, LARGE]
        for name, given in values.items():
            stored, reasons = result.block(name, rows)
            assert stored.dtype == given.dtype and stored.tobytes() == given.tobytes()
            assert not reasons.any()
        assert result.support("outlet")[1].tolist() == OUTLET.tolist()
        assert result.attribution() == exchange.Attribution(
            ("duct-model", 1), ("duct-runs", 1),
            [exchange.Operation(*COOLING), exchange.Operation(*OUTFLOW)])


def test_views_end_with_their_owner(tmp_path):
    runs_path, model_path = write_sources(tmp_path)
    runs = exchange.open_study(runs_path)
    model = exchange.open_contract(model_path)
    with model.layout() as layout:    # releasing a view releases nothing
        assert "outflow" in layout.names(exchange.QUANTITIES)
    layout = model.layout()
    request = model.prepare_request(runs, np.array([7], dtype=np.int64), "duct-flux", 1)
    for handle in (runs, model, layout, request, request.inputs()):
        for duplicate in (copy.copy, copy.deepcopy):
            with pytest.raises(TypeError, match="handle cannot be copied"):
                duplicate(handle)
    assert runs.rows().tolist() == ROWS.tolist()
    assert model.identity() == ("duct-model", 1)
    assert "wall" in layout.names(exchange.QUANTITIES)
    model.release()
    model.release()
    with pytest.raises(ValueError, match="contract has been released"):
        layout.names(exchange.QUANTITIES)
    with pytest.raises(ValueError, match="contract has been released"):
        model.operations()
    with pytest.raises(ValueError, match="contract has been released"):
        model.layout()

    inputs = request.inputs()
    assert inputs.rows().tolist() == [7]
    request.release()
    request.release()
    for use in (inputs.rows, request.rows, request.expected,
                lambda: request.publish(np.array([7], dtype=np.int64), [], tmp_path / "x.nc")):
        with pytest.raises(ValueError, match="request has been released"):
            use()
    assert not (tmp_path / "x.nc").exists()

    runs.release()
    runs.release()
    with pytest.raises(ValueError, match="study has been released"):
        runs.rows()


def test_a_correspondence_keeps_its_pairs_by_id(tmp_path):
    # 5 and 9 are sites of both supports and are paired across, never with
    # themselves; inner's 2^53 + 1 is outlet's 4.
    inner = np.array([9, LARGE, 5], dtype=np.int64)
    start = np.array([LARGE, 5, 9], dtype=np.int64)
    end = np.array([4, 9, 5], dtype=np.int64)
    points = np.array([[0.0, 0.0], [1.0, 0.0], [2.0, 0.0]])
    path = tmp_path / "paired.nc"
    with exchange.new_study() as study:
        study.set_text("marking", MARKING)
        study.set_rows(ROWS)
        study.add_typed_quantity("speed", "m/s", SPEED)
        study.add_support("inner", "m", inner, points)
        study.add_support("outlet", "m", OUTLET, points)
        assert study.names(exchange.CORRESPONDENCES) == []
        empty = np.empty(0, dtype=np.int64)
        with pytest.raises(exchange.ExchangeError) as e:
            study.add_correspondence("seam", "inner", "outlet", empty, empty)
        assert e.value.rule == "X7"
        strided = np.array([LARGE, 0, 5, 0, 9], dtype=np.int64)[::2]
        for error, args in ((ValueError, ("se\0am", "inner", "outlet", start, end)),
                            (ValueError, ("seam", "inner", "out\0let", start, end)),
                            (ValueError, ("seam", "inner", "outlet", start, end[:2].copy())),
                            (ValueError, ("seam", "inner", "outlet", strided, end)),
                            (ValueError, ("seam", "inner", "outlet", start.reshape(1, 3), end)),
                            (TypeError, ("seam", "inner", "outlet", start.astype(np.int32), end))):
            with pytest.raises(error):
                study.add_correspondence(*args)
        assert study.names(exchange.CORRESPONDENCES) == []
        study.add_correspondence("seam", "inner", "outlet", start, end)
        study.create(path)
    with exchange.open_study(path) as study:
        assert study.names(exchange.CORRESPONDENCES) == ["seam"]
        seam = study.correspondence("seam")
        assert seam.from_support == "inner" and seam.to_support == "outlet"
        for stored, given in ((seam.from_sites, start), (seam.to_sites, end)):
            assert stored.dtype == np.int64 and stored.tolist() == given.tolist()
        with pytest.raises(exchange.ExchangeError, match="no correspondence"):
            study.correspondence("inner")


def gamut1_unchanged(folder: Path) -> None:
    tree_new = _lib._lib.gamut_tree_new
    assert tuple(tree_new.argtypes) == (ctypes.POINTER(ctypes.c_void_p), ctypes.POINTER(_lib._Error))
    tree = _models._to_tree({"w": np.arange(3.0), "n": 2})
    try:
        numbers = _models._from_tree(tree)
    finally:
        _lib._lib.gamut_tree_free(tree)
    assert numbers["n"] == 2 and numbers["w"].tolist() == [0.0, 1.0, 2.0]
    folder.mkdir()
    gamut1_round_trip(folder)


def test_gamut1_calls_are_unchanged_after_gamut2_calls(tmp_path, monkeypatch):
    runs_path, _ = write_sources(tmp_path)   # gamut/2 calls, numbers trees included
    gamut1_unchanged(tmp_path / "after-package")

    # The examples' glue loads the same layer from the source tree, with
    # function objects of its own.
    if not (EXAMPLES / "exchange_ctypes.py").is_file():
        pytest.skip("the examples are not in this tree")
    monkeypatch.syspath_prepend(str(EXAMPLES))
    sys.modules.pop("exchange_ctypes", None)
    try:
        glue = importlib.import_module("exchange_ctypes")
        layer = importlib.import_module("gamut._exchange")
        assert glue is not layer
        assert Path(glue.__file__).resolve() == EXAMPLES.parents[2] / "python/gamut/_exchange.py"
        with glue.Library(gamut.library_path()).open_study(runs_path) as study:
            assert study.rows().tolist() == ROWS.tolist()
    finally:
        sys.modules.pop("exchange_ctypes", None)
    with exchange.open_study(runs_path) as study:
        assert study.quantity("speed")[2].tolist() == SPEED.tolist()
    gamut1_unchanged(tmp_path / "after-glue")


@pytest.mark.skipif(platform.libc_ver()[0] != "glibc", reason="feenableexcept is glibc's own")
def test_a_missing_standard_deviation_in_a_program_that_traps_invalid_operations():
    code = """if True:
        import ctypes, numpy as np, gamut.exchange as x
        study = x.new_study()
        study.set_rows(np.array([0, 1]))
        for name in ("p", "p_std"):
            study.add_typed_quantity(name, "Pa", np.array([1.0, np.nan]), (), None, np.array([0, 1], "u1"))
        ctypes.CDLL("libm.so.6").feenableexcept(1)
        study.set_relation("p_std", "p", statistic="std")
        """
    assert subprocess.run([sys.executable, "-c", code]).returncode == 0
