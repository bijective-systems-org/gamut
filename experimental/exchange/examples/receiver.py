"""Receive a study and a model contract, decide whether this application
evaluates the contract, and apply it to rows of the study.

    python3 receiver.py NEW_DIR

It uses the installed gamut package with a core built with
-DGAMUT_EXPERIMENTAL_EXCHANGE=ON (set GAMUT_LIBRARY to it). The program
first plays the producer and writes runs.nc and model.nc in NEW_DIR, a new
directory it creates. As the receiver it reads the study back exactly,
inspects the contract without running anything, asks for two rows in its
own order, computes example.duct/1 and publishes prediction.nc. The
library checks the declarations and publishes; this program alone
computes.

Exit codes are 0 for a verified prediction, 1 for no prediction published,
2 for a usage error and 3 for a published prediction that failed readback.
"""

from __future__ import annotations

import os
import sys

import numpy as np

from gamut import exchange

MARKING = "Example data for the design team"
# Row IDs are int64 and stay exact: 2^53 + 1 is not a float64.
LARGE_ROW = 2**53 + 1
ROWS = np.array([7, LARGE_ROW, 12], dtype=np.int64)
SPEED = np.array([2.5, 4.0, 3.0])                      # m/s
WALL = np.array([[310.0, 312.0, 315.0],                # K, [row, station]
                 [305.0, 306.0, 308.0],
                 [320.0, 318.0, 316.0]])


class Declined(Exception):
    """This application does not evaluate what it received."""


def notice(text: str) -> None:
    if text:
        print(f"  library notice: {exchange.safe(text)}")


# --- the producer ---------------------------------------------------------------

def write_runs(path: str) -> None:
    with exchange.new_study() as runs:
        runs.set_text("file_id", "duct-runs")
        runs.set_revision(1)
        runs.set_text("marking", MARKING)
        runs.set_rows(ROWS)
        runs.add_index_axis("station", 3)
        runs.add_typed_quantity("speed", "m/s", SPEED)
        runs.add_typed_quantity("wall", "K", WALL, ("station",))
        notice(runs.create(path))


def write_model(path: str) -> None:
    """A layout of no rows declares what the operation takes, in order, and
    supplies. The conductances are data only this application interprets."""
    with exchange.new_study() as layout:
        layout.set_text("marking", MARKING)
        layout.add_index_axis("station", 3)
        layout.add_typed_quantity("speed", "m/s", np.empty(0))
        layout.declare_input("speed", "condition", (0.5, 50.0))
        layout.add_typed_quantity("wall", "K", np.empty((0, 3)), ("station",))
        layout.declare_input("wall", "condition", (280.0, 500.0))
        layout.add_typed_quantity("heat_flux", "W m-2", np.empty(0))
        cooling = exchange.Operation("cooling", "example.duct/1", ["speed", "wall"],
                                     {"heat_flux": "flux"},
                                     {"conductance": np.array([2.0, 1.5, 1.0])})
        notice(layout.create_contract("duct-model", 1, [cooling], path))


# --- the receiver ---------------------------------------------------------------

def read_runs(runs: exchange.Study) -> bool:
    """The study as written: row IDs, values and units, bit for bit."""
    file_id = runs.text("file_id") or ""
    marking = runs.text("marking")
    rows = runs.rows()
    units, _, speed = runs.quantity("speed")
    print(f"study {exchange.safe(file_id)} revision {runs.revision()[0]}, {rows.size} rows")
    if marking is not None:
        print(f"  marking: {exchange.safe(marking)}")
    for row, value in zip(rows, speed):
        print(f"  row {row}: speed {value:g} {exchange.safe(units)}")
    wall, _ = runs.block("wall", rows)
    return (file_id == "duct-runs" and runs.revision()[0] == 1 and marking == MARKING
            and np.array_equal(rows, ROWS) and units == "m/s"
            and speed.shape == SPEED.shape and speed.tobytes() == SPEED.tobytes()
            and runs.describe("wall")[0] == "K" and wall.shape == WALL.shape
            and wall.tobytes() == WALL.tobytes())


def recognize(model: exchange.Contract) -> np.ndarray:
    """Whether this application evaluates the contract, decided from its
    declarations alone; if so, the conductances."""
    file_id, revision = model.identity()
    operations = model.operations()
    print(f"model {exchange.safe(file_id)} revision {revision}")
    for op in operations:
        print(f"  operation {exchange.safe(op.name)}, type {exchange.safe(op.type)}")
    if not (len(operations) == 1 and operations[0].type == "example.duct/1"
            and operations[0].inputs == ["speed", "wall"]
            and operations[0].results == {"heat_flux": "flux"}):
        raise Declined("unsupported operation; example.duct/1 takes speed and wall")

    layout = model.layout()
    units, support, dimensions = layout.describe("wall")
    declared = layout.input("wall")
    if (layout.dtype("wall") != np.float64 or units != "K" or support is not None
            or [(role, extent) for role, _, extent in dimensions] != [("row", 0), ("axis", 3)]
            or declared is None or declared[1] is None):
        raise Declined("unsupported declaration of wall")
    lower, upper = declared[1]
    print(f"  wall takes 3 temperatures per run, each from {lower:g} to {upper:g} K")

    conductance = model.numbers(operations[0].name).get("conductance")
    if (not isinstance(conductance, np.ndarray) or conductance.dtype != np.float64
            or conductance.shape != (3,)):
        raise Declined("invalid conductance data")
    return conductance


def evaluate(request: exchange.Request, conductance: np.ndarray) -> np.ndarray:
    """heat_flux = speed x sum over stations of conductance x (wall - 300 K),
    for the request's rows in its order."""
    inputs, rows = request.inputs(), request.rows()
    speed, _ = inputs.block("speed", rows)
    wall, _ = inputs.block("wall", rows)
    if speed.shape != (rows.size,) or wall.shape != (rows.size, 3):
        raise Declined("the request does not match the recognized model")
    return speed * ((wall - 300.0) @ conductance)


def main() -> int:
    if len(sys.argv) != 2:
        print("usage: python3 receiver.py NEW_DIR", file=sys.stderr)
        return 2
    folder = sys.argv[1]
    try:
        os.mkdir(folder)
    except FileExistsError:
        print("receiver: choose a new directory; an existing one is never reused",
              file=sys.stderr)
        return 2
    except OSError as e:
        print(f"receiver: {exchange.safe(str(e))}", file=sys.stderr)
        return 2
    runs_path, model_path, result_path = (os.path.join(folder, name)
                                          for name in ("runs.nc", "model.nc", "prediction.nc"))

    published = False
    try:
        write_runs(runs_path)
        write_model(model_path)

        with exchange.open_study(runs_path) as runs, exchange.open_contract(model_path) as model:
            if not read_runs(runs):
                raise Declined("the study did not read back as written")
            print("read back exactly")
            conductance = recognize(model)
            # The rows and their order are this program's choice.
            request = model.prepare_request(runs, np.array([12, LARGE_ROW], dtype=np.int64),
                                            "duct-flux", 1)
        # The request holds what it needs after the study and the contract close.
        with request:
            rows = request.rows()
            flux = evaluate(request, conductance)
            # The answer states its own shape and units; the library compares
            # them with the contract before it reads a value.
            answer = exchange.Answer("heat_flux", "W m-2", [("row", "row", rows.size)], None, flux)
            said = request.publish(rows, [answer], result_path)
        published = True
        notice(said)

        with exchange.open_study(result_path) as result:
            claim = result.attribution()
            stored, _ = result.block("heat_flux", rows)
            if (claim is None or claim.model != ("duct-model", 1) or claim.query != ("duct-runs", 1)
                    or result.text("file_id") != "duct-flux" or result.revision() != (1, None)
                    or result.text("marking") != MARKING
                    or not np.array_equal(result.rows(), rows)
                    or result.describe("heat_flux")[0] != "W m-2"
                    or stored.shape != flux.shape or stored.tobytes() != flux.tobytes()):
                raise Declined("the prediction did not read back as written")
            print("prediction duct-flux revision 1, rows in the requested order")
            for row, value in zip(rows, stored):
                print(f"  row {row}: heat_flux {value:g} W m-2")
            # The attribution is this program's claim; no reader verifies it.
            (model_id, model_revision), (query_id, query_revision) = claim.model, claim.query
            print(f"  claims model {exchange.safe(model_id)} revision {model_revision}, "
                  f"query {exchange.safe(query_id)} revision {query_revision}")
    except (Declined, exchange.ExchangeError, OSError, TypeError, ValueError) as e:
        print(f"receiver: {'prediction published, but ' if published else 'no prediction published: '}"
              f"{exchange.safe(str(e))}", file=sys.stderr)
        return 3 if published else 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
