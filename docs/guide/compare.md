# Comparing a model with measurements

How far off is the predicted deflection of a beam at 20 N? The test
engineer sends a study to a modeler. A third engineer gets the study
and the fitted model. Only the files pass between engineers.

Run the Python blocks in order in an empty directory with Gamut 3.1
and NumPy. Each can run in a fresh session.
The measurements are illustrative. All three files use `gamut/2`.

## 1. Record the experiment

Keep the run numbers from the test log. Reserve run 42 for testing.

```python
import gamut

with gamut.create("beam.gamut", source="Example beam test",
                  inputs={"load": {"units": "N", "role": "condition",
                                   "description": "Downward load at the free end"}},
                  results={"deflection": {"units": "mm",
                                          "description": "Downward tip displacement from the unloaded position"}},
                  labels={"split": {"role": "split", "categories": ["train", "test"]}}) as study:
    study.add_run({"load": 30.0, "deflection": 3.0, "split": "train"}, row_id=81)
    study.add_run({"load": 20.0, "deflection": 2.2, "split": "test"}, row_id=42)
    study.add_run({"load": 10.0, "deflection": 1.0, "split": "train"}, row_id=14)
```

## 2. Fit the model

Use the training rows to fit a straight line through the origin. Its
slope is the compliance in millimeters per newton. The model type
`example/compliance/1` means that multiplying the load by this slope
gives the deflection. The example supplies that calculation below.

```python
import numpy as np
from gamut import exchange

with exchange.open_study("beam.gamut") as study:
    if study.describe("load")[0] != "N" or study.describe("deflection")[0] != "mm":
        raise ValueError("This fit expects load in N and deflection in mm")
    rows = study.rows()[study.values("split") == "train"]
    load = study.values("load", row_ids=rows)
    observed = study.values("deflection", row_ids=rows)
    version = study.text("version_id")

slope = float((load @ observed) / (load @ load))
with exchange.new_study() as layout:
    layout.add_quantity("load", "N", np.empty(0), role="condition",
                        lower=float(load.min()), upper=float(load.max()),
                        description="Downward load at the free end")
    layout.add_quantity("deflection", "mm", np.empty(0), role="result",
                        description="Downward tip displacement from the unloaded position")
    layout.set_text("trained_on_version_ids", version)
    layout.set_notes({"fit_rows": ", ".join(map(str, rows))})
    operation = exchange.Operation("bend", "example/compliance/1", ["load"],
                                   {"deflection": "deflection"}, {"compliance": slope})
    layout.create_contract("beam-fit", 1, [operation], "model.gamut")
```

Send `model.gamut` and the original `beam.gamut`. The study's `split`
label records the intended partition. The contract names the version of
the study. Neither says which rows the fit actually used. Here the
modeler records the selected IDs in a note called `fit_rows`. That name
is local to this example. Gamut preserves the statement. Checking it
against the fit requires a record from the fitting program.

## 3. Predict the test run

Check that the study is the one the model names. Read the fit note,
then ask for the test rows by ID. The evaluator for this example takes
only the load. The measured deflection stays in the original study.

```python
from gamut import exchange

with exchange.open_study("beam.gamut") as study, exchange.open_contract("model.gamut") as model:
    layout = model.layout()
    version = study.text("version_id")
    if not version or layout.text("trained_on_version_ids") != version:
        raise ValueError("Expected the single study version named by this model")
    print("Reported fit rows:", layout.notes().get("fit_rows", "unknown"))
    rows = study.rows()[study.values("split") == "test"]
    operation, = model.operations()
    if operation.type != "example/compliance/1":
        raise ValueError("This evaluator needs example/compliance/1")
    if layout.describe("load")[0] != "N":
        raise ValueError("This evaluator expects load in N")
    compliance = model.numbers(operation.name)["compliance"]
    request = model.prepare_request(study, rows, "beam-prediction", 1)

with request:
    predicted = compliance * request.inputs().values("load")
    result, = request.expected()
    answer = exchange.Answer("deflection", "mm", result.dimensions, result.entities, predicted)
    request.publish(rows, [answer], "prediction.gamut")
```

```text
Reported fit rows: 81, 14
```

The modeler reports fitting runs 81 and 14. If the fit actually used
run 42, its error would be a training error even though the study marks
it for testing. Without the fit note, the comparison is still possible,
but the files leave open whether the fit used run 42.

## Compare the prediction with the measurement

This step needs only `beam.gamut` and `prediction.gamut`. Another
engineer can repeat it without the model or its evaluator. Both files
describe downward movement at the tip relative to the unloaded beam.
Millimeters alone would leave the direction and starting point open.

```python
import gamut

with gamut.open("beam.gamut") as study, gamut.open("prediction.gamut") as prediction:
    version = study.describe().get("version_id")
    if not version or prediction.describe().query.get("version_id") != version:
        raise ValueError("The prediction names another study version")
    observed = study.describe("deflection")
    computed = prediction.describe("deflection")
    if not observed.get("description") or observed.description != computed.get("description"):
        raise ValueError("Check the measurement point, direction and reference position")
    units = observed.units
    if units != computed.units:
        raise ValueError("The deflection units differ")
    rows = prediction.row_ids
    measured = study.values("deflection", row_ids=rows)
    predicted = prediction.values("deflection")
    for row, actual, estimate in zip(rows, measured, predicted):
        print(f"Run {row}: measured {actual:.1f} {units}, predicted {estimate:.1f} {units}, "
              f"error {estimate - actual:+.1f} {units}")
```

```text
Run 42: measured 2.2 mm, predicted 2.0 mm, error -0.2 mm
```

The model underpredicts deflection by 0.2 mm on this run. The comparison
uses the row ID because the prediction contains just one row and the
measurement is in the middle of the study. Matching by position would
compare the prediction for run 42 with the measurement from run 81.

The example stops if the descriptions differ so the engineer can check
their meaning. Gamut itself cannot decide whether two descriptions
refer to the same physical measurement.
