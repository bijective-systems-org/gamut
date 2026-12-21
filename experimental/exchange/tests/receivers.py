"""Run the C++ and Python duct receivers, each into a new directory, and read
what they deliver as a separate client.

    python3 receivers.py /abs/path/libgamut3.dylib /abs/path/exchange_receiver [DIR ...]

Each DIR holds runs.nc, model.nc and prediction.nc delivered by another
receiver (Rust, Julia, MATLAB); it is checked like the two run here and
never written. examples/received.py then reports the Python receiver's
files and refuses two it cannot inspect. Checks raise SystemExit, so they
also hold under python -O.
"""

from __future__ import annotations

import os
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np

LIB, RECEIVER, DELIVERED = sys.argv[1], sys.argv[2], sys.argv[3:]
SOURCE = str(Path(__file__).resolve().parents[3] / "python")
os.environ["GAMUT_LIBRARY"] = LIB
os.environ["PYTHONPATH"] = os.pathsep.join(filter(None, [SOURCE, os.environ.get("PYTHONPATH")]))
sys.path.insert(0, SOURCE)
import gamut  # noqa: E402
from gamut import exchange  # noqa: E402

PY_RECEIVER = Path(__file__).resolve().parents[1] / "examples" / "receiver.py"
RECEIVED = PY_RECEIVER.with_name("received.py")
FILES = ("runs.nc", "model.nc", "prediction.nc")

MARKING = "Example data for the design team"
LARGE_ROW = 2**53 + 1                               # not a float64
ROWS = np.array([7, LARGE_ROW, 12], dtype=np.int64)
SPEED = np.array([2.5, 4.0, 3.0])                   # m/s
WALL = np.array([[310.0, 312.0, 315.0],             # K, [row, station]
                 [305.0, 306.0, 308.0],
                 [320.0, 318.0, 316.0]])
CONDUCTANCE = np.array([2.0, 1.5, 1.0])
PREDICTED = np.array([12, LARGE_ROW], dtype=np.int64)   # the receivers' choice and order
BINDING = ("cooling", "example.duct/1", ["speed", "wall"], {"heat_flux": "flux"})


def check(ok: bool, what: str) -> None:
    if not ok:
        raise SystemExit(f"receivers: check failed: {what}")


def same(got: np.ndarray, want: np.ndarray) -> bool:
    return got.dtype == want.dtype and got.shape == want.shape and got.tobytes() == want.tobytes()


def flux(rows: np.ndarray) -> np.ndarray:
    """heat_flux = speed x sum over stations of conductance x (wall - 300 K)."""
    at = [ROWS.tolist().index(r) for r in rows.tolist()]
    return SPEED[at] * ((WALL[at] - 300.0) * CONDUCTANCE).sum(axis=1)


def refused(call) -> exchange.ExchangeError | None:
    try:
        call()
    except exchange.ExchangeError as e:
        return e
    return None


def snapshot(folder: Path) -> dict[str, bytes]:
    return {p.name: p.read_bytes() for p in folder.iterdir()}


def check_study(study: exchange.Study, file_id: str, rows: np.ndarray, where: str) -> None:
    check(study.text("file_id") == file_id and study.revision() == (1, None)
          and study.text("marking") == MARKING, f"{where}: identity and marking")
    check(same(study.rows(), rows), f"{where}: exact int64 row IDs")


def check_prediction(path: Path, result_id: str, rows: np.ndarray) -> None:
    where = str(path)
    with exchange.open_study(path) as result:
        check_study(result, result_id, rows, where)
        claim = result.attribution()
        check(claim is not None and claim.model == ("duct-model", 1)
              and claim.query == ("duct-runs", 1)
              and [tuple(op[:4]) for op in claim.operations] == [BINDING],
              f"{where}: attribution names both sources and the cooling binding")
        check(result.describe("heat_flux") == ("W m-2", None, [("row", "row", rows.size)]),
              f"{where}: heat_flux in W m-2 per row")
        values, reasons = result.block("heat_flux", rows)
        check(same(values, flux(rows)) and not reasons.any(), f"{where}: heat_flux values")


def check_delivered(folder: Path) -> None:
    """The three files of one receiver: declarations, numbers and answer."""
    runs, model, prediction = (folder / name for name in FILES)
    check([exchange.identify(p) for p in (runs, model, prediction)]
          == [exchange.STUDY, exchange.CONTRACT, exchange.STUDY], f"{folder}: file kinds")

    with exchange.open_study(runs) as study:
        check_study(study, "duct-runs", ROWS, str(runs))
        check(study.axis("station")[0] == "index"
              and study.describe("speed") == ("m/s", None, [("row", "row", 3)])
              and study.describe("wall") == ("K", None, [("row", "row", 3), ("axis", "station", 3)]),
              f"{runs}: declarations")
        check(study.attribution() is None, f"{runs}: no prediction declared")
        check(same(study.block("speed", ROWS)[0], SPEED)
              and same(study.block("wall", ROWS)[0], WALL), f"{runs}: values")

    with exchange.open_contract(model) as contract:
        check(contract.identity() == ("duct-model", 1)
              and [tuple(op[:4]) for op in contract.operations()] == [BINDING],
              f"{model}: identity and binding")
        layout = contract.layout()
        check(layout.text("marking") == MARKING and layout.row_count() == 0, f"{model}: layout")
        check(layout.axis("station")[0] == "index"
              and layout.describe("speed") == ("m/s", None, [("row", "row", 0)])
              and layout.input("speed") == ("condition", (0.5, 50.0))
              and layout.describe("wall") == ("K", None, [("row", "row", 0), ("axis", "station", 3)])
              and layout.input("wall") == ("condition", (280.0, 500.0))
              and layout.describe("heat_flux") == ("W m-2", None, [("row", "row", 0)])
              and layout.input("heat_flux") is None
              and all(layout.dtype(q) == np.float64 for q in ("speed", "wall", "heat_flux")),
              f"{model}: declarations")
        numbers = contract.numbers("cooling")
        check(list(numbers) == ["conductance"] and isinstance(numbers["conductance"], np.ndarray)
              and same(numbers["conductance"], CONDUCTANCE), f"{model}: conductances")

    check_prediction(prediction, "duct-flux", PREDICTED)


def receive(command: list[str], path: Path, status: int) -> subprocess.CompletedProcess[bytes]:
    p = subprocess.run([*command, str(path)], capture_output=True, timeout=300)
    check(p.returncode == status, f"{command[-1]} {path.name} exited {p.returncode}, not "
          f"{status}; stderr: {p.stderr.decode(errors='replace')}")
    return p


def check_received(python: str, folder: Path, work: Path) -> None:
    """examples/received.py reports each delivered file and stops at a file
    it cannot inspect, changing none of them."""
    command, kept = [python, str(RECEIVED)], snapshot(folder)
    runs, model, prediction = ({line.strip() for line in
                                receive(command, folder / name, 0).stdout.decode().splitlines()}
                               for name in FILES)
    check(all(f"Marking: {MARKING}" in lines for lines in (runs, model, prediction)),
          "received.py: marking")
    check({"gamut-draft/2 study duct-runs revision 1", "no prediction claimed",
           "speed in m/s, float64 [rows 3]", "wall in K, float64 [rows 3, axis station 3]"} <= runs,
          "received.py: runs.nc")
    check({"gamut-draft/2 model contract duct-model revision 1",
           "cooling of type example.duct/1 takes speed, wall", "supplies heat_flux as output flux",
           "wall in K, float64 [rows 0, axis station 3]", "input condition from 280.0 to 500.0",
           "heat_flux in W m-2, float64 [rows 0]"} <= model, "received.py: model.nc")
    check({"gamut-draft/2 study duct-flux revision 1",
           "prediction claimed from model duct-model revision 1, query duct-runs revision 1",
           "heat_flux in W m-2, float64 [rows 2]"} <= prediction, "received.py: prediction.nc")

    check("310" not in "\n".join(runs) and "conductance" not in "\n".join(model)
          and "249" not in "\n".join(prediction), "received.py omits readings and operator data")

    others = work / "received"
    others.mkdir()
    legacy, text = others / "legacy.gamut", others / "notes.txt"
    with gamut.create(str(legacy), writer="receivers check", parameters={"x": "1"},
                      scalars={"cl": "1"}) as study:
        study.add_run({"x": 0.0, "cl": 0.0})
    text.write_text("not a study\n")
    unread = snapshot(others)
    for path, says in ((legacy, "Open it with gamut.open."), (text, "Stopped.")):
        p = receive(command, path, 1)
        check(not p.stdout and says in p.stderr.decode(errors="replace"),
              f"received.py refuses {path.name}")
    check(snapshot(folder) == kept and snapshot(others) == unread,
          "received.py leaves every file it reads unchanged")


def answer(values: np.ndarray, units: str = "W m-2") -> exchange.Answer:
    return exchange.Answer("heat_flux", units, [("row", "row", values.size)], None, values)


def mixed(cpp: Path, py: Path, work: Path) -> None:
    """The C++ model applied to the Python study, rows chosen here."""
    rows = np.array([LARGE_ROW, 7], dtype=np.int64)
    with exchange.open_contract(cpp / "model.nc") as model, \
         exchange.open_study(py / "runs.nc") as runs:
        request = model.prepare_request(runs, rows, "mixed-flux", 1)
    # The sources are closed: the request answers from its own copy.
    with request:
        check(request.model() == ("duct-model", 1) and request.query() == ("duct-runs", 1)
              and request.result() == ("mixed-flux", 1) and same(request.rows(), rows),
              "mixed request: identities and row order")
        inputs = request.inputs()
        at = [1, 0]
        check(same(inputs.rows(), rows) and same(inputs.block("speed", rows)[0], SPEED[at])
              and same(inputs.block("wall", rows)[0], WALL[at]), "mixed request: selected inputs")
        expected = request.expected()
        check(len(expected) == 1 and expected[0].result == "heat_flux"
              and expected[0].units == "W m-2" and expected[0].dtype == np.float64
              and expected[0].dimensions == [("row", "row", 2)] and expected[0].entities is None,
              "mixed request: expected answer")
        values = flux(rows)

        target, before = work / "mixed.nc", sorted(os.listdir(work))
        e = refused(lambda: request.publish(rows, [answer(values / 1000, "kW m-2")], target))
        check(e is not None and e.rule == "P9", "an answer in the wrong units is refused (P9)")
        check(sorted(os.listdir(work)) == before, "a refused answer leaves no file")

        taken, kept = cpp / "prediction.nc", snapshot(cpp)
        check(refused(lambda: request.publish(rows, [answer(values)], taken)) is not None
              and snapshot(cpp) == kept, "an existing prediction is never replaced")

        check(isinstance(request.publish(rows, [answer(values)], target), str),
              "the corrected answer is published")
    check_prediction(target, "mixed-flux", rows)


def main() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        cpp, py = work / "cpp", work / "python"
        python = os.environ.get("GAMUT_TEST_PYTHON", sys.executable)
        cpp_command, py_command = [RECEIVER], [python, str(PY_RECEIVER)]
        receive(cpp_command, cpp, 0)
        receive(py_command, py, 0)
        # Neither receiver reuses a directory, its own or the other's.
        kept = {d: snapshot(d) for d in (cpp, py)}
        for command in (cpp_command, py_command):
            for folder in (cpp, py):
                receive(command, folder, 2)
        check(all(snapshot(d) == kept[d] for d in kept), "an existing directory is left as it was")

        for folder in (cpp, py, *map(Path, DELIVERED)):
            check_delivered(folder)
        check_received(python, py, work)
        mixed(cpp, py, work)


if __name__ == "__main__":
    main()
