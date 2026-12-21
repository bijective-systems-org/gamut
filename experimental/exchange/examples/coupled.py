"""Two coupled supports end to end: write a study and an affine model contract
fitted to it, append rows as a new revision, evaluate the model with the C
example program, and check the prediction against exact values.

    python3 coupled.py LIBRARY EVALUATE_MODEL [--out NEW_DIR]

The temperatures are a manufactured operator check, not a physical model.
On each support T = A + B y + (H + J y) (1 - x) / k in K, with x and y in m,
k = 2 on the left support and k = 5 on the right.
"""

from __future__ import annotations

import argparse
import contextlib
import os
import struct
import subprocess
import tempfile

import numpy as np

from exchange_ctypes import QUANTITIES, SUPPORTS, Attribution, Library, Operation, safe

OPERATOR = "example.affine/1"
MARKING = "EXAMPLE DATA - manufactured values"
STUDY_ID, MODEL_ID = "coupled-demo", "coupled-demo-model"
RESULT_ID, CELSIUS_ID = "coupled-demo-prediction", "coupled-demo-celsius"

# One row of (A, B, H, J) per case, and the cases' row IDs.
COEFFICIENTS = np.array([
    (300, 0, 0, 0), (302, 0, 0, 0), (300, 3, 0, 0), (300, 0, 2, 0), (300, 0, 0, 3),
    (298, -2, 0, 1), (301, 0, -1, -2), (301, 1, 2, -1), (299, -1, 1, 2), (300.25, 2, -2, -1),
], dtype=np.float64)
ROW_IDS = np.array([2**53, 2**53 + 1, 150, 6, 222, 90, 110, 42, 11, 85], dtype=np.int64)
CASE = {int(row_id): k for k, row_id in enumerate(ROW_IDS)}
FIT, NEW = np.arange(0, 7), np.arange(7, 10)
SITE_IDS = np.arange(10, 127, dtype=np.int64)  # the same numbers on both supports, local to each


def grid(x0: float, nx: int, ny: int) -> np.ndarray:
    """Sites on [x0, x0 + 1] x [0, 1] as (x, y) rows, x varying fastest."""
    x, y = np.meshgrid(np.linspace(x0, x0 + 1.0, nx), np.linspace(0.0, 1.0, ny))
    return np.column_stack([x.ravel(), y.ravel()])


LEFT, RIGHT = grid(0.0, 9, 13), grid(1.0, 13, 9)


def temperature(cases: np.ndarray, points: np.ndarray, k: float) -> np.ndarray:
    """T in K, [case, site], for the given rows of COEFFICIENTS."""
    a, b, h, j = (COEFFICIENTS[cases][:, [c]] for c in range(4))
    x, y = points[:, 0], points[:, 1]
    return np.ascontiguousarray(a + b * y + (h + j * y) * (1.0 - x) / k)


@contextlib.contextmanager
def output_dir(path: str | None):
    """A new directory at `path` that is kept, or a temporary one removed
    afterwards. An existing path is refused, never reused."""
    if path is None:
        with tempfile.TemporaryDirectory(prefix="gamut-draft-") as tmp:
            yield tmp
    else:
        os.mkdir(path)
        yield path


def check(ok: bool, what: str) -> None:
    if not ok:
        raise SystemExit(f"coupled: check failed: {what}")
    print(f"  ok: {what}")


def notify(notice: str) -> None:
    """Prints what the library reports after a successful publication: what
    it could not tidy away. The file is published either way."""
    if notice:
        print(f"  library notice: {safe(notice)}")


def build(lib: Library, cases: np.ndarray, left: np.ndarray, right: np.ndarray):
    """A study of the given cases, without identity, listing each support's
    sites in the given order."""
    study = lib.new_study()
    try:
        study.set_text("marking", MARKING)
        study.set_rows(ROW_IDS[cases])
        study.add_support("left", "m", SITE_IDS[left], LEFT[left])
        study.add_support("right", "m", SITE_IDS[right], RIGHT[right])
        study.add_quantity("T_left", "K", temperature(cases, LEFT[left], 2.0), "left")
        study.add_quantity("T_right", "K", temperature(cases, RIGHT[right], 5.0), "right")
    except BaseException:
        study.release()
        raise
    return study


def contract(lib: Library, path: str, model_id: str, operator: str, coefficients: np.ndarray,
             *, take: str = "T_left", supply: str = "T_right", units: str = "K",
             key: str = "temperature") -> str:
    """Publishes a model contract: both fields declared on their grids with
    no rows, and one operation taking `take` and supplying `supply`, its
    coefficients the application's bytes."""
    with lib.new_study() as layout:
        layout.set_text("marking", MARKING)
        layout.add_support("left", "m", SITE_IDS, LEFT)
        layout.add_support("right", "m", SITE_IDS, RIGHT)
        layout.add_quantity("T_left", "K", np.empty((0, SITE_IDS.size)), "left")
        layout.add_quantity("T_right", units, np.empty((0, SITE_IDS.size)), "right")
        op = Operation("affine", operator, [take], {supply: key},
                       {"coefficients": coefficients})
        return layout.create_contract(model_id, 1, [op], path)


def on_grid(study, quantity: str, support: str, points: np.ndarray) -> np.ndarray:
    """The values of `quantity` after checking that it is in K on `support`,
    whose units, site IDs in order and points are those of the intended grid.
    Only then do its columns line up with `points`."""
    units, on, values = study.quantity(quantity)
    ok = units == "K" and on == support
    if ok:
        s_units, ids, xy = study.support(support)
        ok = s_units == "m" and np.array_equal(ids, SITE_IDS) and np.array_equal(xy, points)
    check(ok, f"{quantity} in K on {support}, sites 10 to 126 in order at the grid's points")
    return values


def evaluate(program: str, folder: str, *args: str) -> subprocess.CompletedProcess[str]:
    """Runs the C example in `folder`, without a shell."""
    return subprocess.run([program, *args], cwd=folder, stdin=subprocess.DEVNULL,
                          capture_output=True, text=True, encoding="utf-8", errors="replace",
                          timeout=300, check=False)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("library", help="the built library, e.g. build/libgamut3.dylib")
    parser.add_argument("evaluate_model", help="the built C example, build/exchange_evaluate_model")
    parser.add_argument("--out", help="a new directory to keep the files in")
    args = parser.parse_args()
    lib = Library(args.library)
    program = os.path.abspath(args.evaluate_model)
    every_site = np.arange(SITE_IDS.size)
    rng = np.random.default_rng(2026)

    with output_dir(args.out) as folder:
        def at(name: str) -> str:
            return os.path.join(folder, name)

        print("1. study-r1.nc: revision 1, seven cases on two supports")
        with build(lib, FIT, every_site, every_site) as study:
            study.set_text("file_id", STUDY_ID)
            study.set_revision(1)
            notify(study.create(at("study-r1.nc")))

        with lib.open_study(at("study-r1.nc")) as base:
            print("2. model.nc: affine T_left -> T_right, fitted to those seven cases")
            _, _, t_left = base.quantity("T_left")
            _, _, t_right = base.quantity("T_right")
            # Centered on 300 K: T_right - 300 = (T_left - 300) @ m, m [input, output].
            m, _, rank, _ = np.linalg.lstsq(t_left - 300.0, t_right - 300.0, rcond=1e-7)
            weights = np.ascontiguousarray(m.T)  # stored [output site, input site]
            bias = 300.0 - weights @ np.full(SITE_IDS.size, 300.0)
            # Only this program and evaluate_model.c share this encoding.
            # Two little-endian uint64 extents, then the matrix and bias in binary64.
            coefficients = np.frombuffer(struct.pack("<QQ", *weights.shape)
                                         + weights.astype("<f8").tobytes()
                                         + bias.astype("<f8").tobytes(), dtype=np.uint8)
            notice = contract(lib, at("model.nc"), MODEL_ID, OPERATOR, coefficients)
            check(rank == 4, f"{weights.shape[0]} x {weights.shape[1]} weights, centered input rank 4")
            notify(notice)

            print("3. study-r2.nc: three new cases, each support's sites reordered")
            left, right = rng.permutation(SITE_IDS.size), rng.permutation(SITE_IDS.size)
            with build(lib, NEW, left, right) as batch:
                appended, notice = base.create_revision(batch, 2, at("study-r2.nc"))
        check(appended == 3, "revision 2 published, 3 rows added")
        notify(notice)

        print("4. revision 2 read back")
        with lib.open_study(at("study-r2.nc")) as study:
            check(study.text("file_id") == STUDY_ID and study.revision() == (2, 1)
                  and study.text("marking") == MARKING, "file_id, revision 2, parent 1, marking")
            check(np.array_equal(study.rows(), ROW_IDS), "ten row IDs in order, exact")
            check(study.names(SUPPORTS) == ["left", "right"]
                  and study.names(QUANTITIES) == ["T_left", "T_right"], "supports, quantities")
            same = True
            for name, points, k in (("left", LEFT, 2.0), ("right", RIGHT, 5.0)):
                units, ids, xy = study.support(name)
                q_units, on, values = study.quantity(f"T_{name}")
                same &= (units == "m" and np.array_equal(ids, SITE_IDS)
                         and np.array_equal(xy, points) and q_units == "K" and on == name
                         and np.array_equal(values, temperature(np.arange(10), points, k)))
            check(same, "site IDs, points and both fields unchanged, by site ID")

        # study-r2.nc also holds T_right. Evaluation ignores it, and nothing
        # compares it with the prediction.
        query = ["85", "42", "11"]
        print(f"5. exchange_evaluate_model for rows {', '.join(query)}")
        run = evaluate(program, folder, "model.nc", "study-r2.nc", "prediction.nc", RESULT_ID,
                       "1", *query)
        for line in run.stdout.splitlines():
            print(f"  | {line}")
        if run.returncode != 0:
            raise SystemExit(f"coupled: exchange_evaluate_model exited {run.returncode}\n"
                             f"{run.stderr}")

        if run.stderr:
            print(run.stderr.rstrip())

        cases = np.array([CASE[int(r)] for r in query])
        with lib.open_study(at("prediction.nc")) as result:
            print("6. prediction.nc inspected, what it declares")
            check(np.array_equal(result.rows(), ROW_IDS[cases]), "rows in the requested order")
            check(result.text("file_id") == RESULT_ID and result.revision() == (1, None)
                  and result.text("marking") == MARKING, "own identity, no parent, marking")
            binding = Operation("affine", OPERATOR, ["T_left"], {"T_right": "temperature"})
            check(result.attribution() == Attribution((MODEL_ID, 1), (STUDY_ID, 2), [binding]),
                  "attribution, as claimed: both sources and the binding")

            # Both supports have 117 sites, so matching dimensions prove nothing.
            print("7. prediction.nc assessed against the intended grids and the formula")
            given = on_grid(result, "T_left", "left", LEFT)
            values = on_grid(result, "T_right", "right", RIGHT)
            check(np.array_equal(given, temperature(cases, LEFT, 2.0)), "input values copied")
            exact = temperature(cases, RIGHT, 5.0)
            check(values.shape == exact.shape
                  and np.allclose(values, exact, rtol=0.0, atol=1e-7),
                  f"all {values.size} values within 1e-7 K of the exact field")

        print("8. a query in degC is refused, not converted")
        with lib.new_study() as celsius:
            celsius.set_text("file_id", CELSIUS_ID)
            celsius.set_revision(1)
            celsius.set_text("marking", MARKING)
            celsius.set_rows(ROW_IDS[[9]])
            celsius.add_support("left", "m", SITE_IDS, LEFT)
            celsius.add_quantity("T_left", "degC", temperature(np.array([9]), LEFT, 2.0) - 273.15,
                                 "left")
            notify(celsius.create(at("query-degC.nc")))
        run = evaluate(program, folder, "model.nc", "query-degC.nc", "refused.nc", RESULT_ID,
                       "1", "85")
        reason = (run.stderr.strip().splitlines() or [""])[-1]
        print(f"  | {reason}")
        check(run.returncode == 1 and "not published [P2] at quantity/T_left" in reason
              and not os.path.exists(at("refused.nc")), "refused by rule P2, nothing written")
        run = evaluate(program, folder, "model.nc", "study-r2.nc", "unused.nc", RESULT_ID, "1")
        check(run.returncode == 2 and "no ROW_ID given" in run.stderr
              and not os.path.exists(at("unused.nc")), "no ROW_ID is a usage error")

        # Each is a valid contract. Only this example's application declines
        # it: an unfamiliar operator, its own malformed coefficients, or a
        # binding or units it was not fitted for.
        print("9. models the application declines")
        invalid_shape = coefficients.copy()
        invalid_shape[:8] = 0  # same length, wrong output extent
        short = np.array([0, 255, 0], dtype=np.uint8)
        for stem, operator, data, options, message in (
            ("unknown", "other.solver/7", coefficients, {}, "unsupported operator"),
            ("short", OPERATOR, short, {}, "invalid coefficient data"),
            ("shape", OPERATOR, invalid_shape, {}, "invalid coefficient data for these ports"),
            ("swapped", OPERATOR, coefficients, {"take": "T_right", "supply": "T_left"},
             "unsupported binding"),
            ("key", OPERATOR, coefficients, {"key": "residual"}, "unsupported binding"),
            ("units", OPERATOR, coefficients, {"units": "degC"}, "unsupported declaration"),
        ):
            model = stem + ".nc"
            answer = stem + "-answer.nc"
            notify(contract(lib, at(model), stem, operator, data, **options))
            run = evaluate(program, folder, model, "study-r2.nc", answer, RESULT_ID, "1", "85")
            check(run.returncode == 1 and message in run.stderr and not os.path.exists(at(answer)),
                  f"{stem}: the application declined the model without publishing")

        print("all checks passed")
        if args.out is not None:
            print(f"kept in {safe(os.path.abspath(folder))}")


if __name__ == "__main__":
    main()
