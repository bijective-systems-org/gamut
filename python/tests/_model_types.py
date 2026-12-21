"""Model data and model types for the tests, as an application supplies
them: Gamut stores and checks model data and computes no model."""

from __future__ import annotations

import numpy as np


class Stored:
    """Model data under a type name, ready to store; nothing evaluates it."""

    def __init__(self, type, numbers):
        self.type, self.numbers = type, numbers

    def save(self):
        return self.numbers


def legacy_nearest(columns=("x",), lower=(0.0,), upper=(1.0,), x=((0.1,), (0.9,)),
                   outputs=None, widths=None):
    """The stored data of a model of type "nearest" (spec section 7.5), as
    plain fixture data: what older files hold."""
    numbers = {"columns": list(columns), "lower": np.asarray(lower, dtype=np.float64),
               "upper": np.asarray(upper, dtype=np.float64), "x": np.asarray(x, dtype=np.float64),
               "outputs": {k: np.asarray(v, dtype=np.float64)
                           for k, v in (outputs or {"y": [1.0, 2.0]}).items()}}
    if widths is not None:
        numbers["widths"] = np.asarray(widths, dtype=np.int64)
    return Stored("nearest", numbers)


class Affine:
    """A caller's model type: each output is offset + slope * one input.
    `outputs` maps an output to (offset, slope), each a number or an array
    of what one row holds."""

    type = "tests.affine"

    def __init__(self, of, outputs):
        self.of = of
        self.outputs = {k: np.asarray(v, dtype=np.float64) for k, v in outputs.items()}

    @classmethod
    def load(cls, numbers):
        return cls(numbers["of"], numbers["outputs"])

    def save(self):
        return {"of": self.of, "outputs": dict(self.outputs)}

    def call(self, inputs, wanted):
        x = np.asarray(inputs[self.of], dtype=np.float64)
        out = {}
        for output, kind, *_ in wanted:
            offset, slope = self.outputs[output]
            per_row = x.reshape(x.shape[:1] + (1,) * offset.ndim)
            out.setdefault(output, {})["values"] = offset + slope * per_row
        return out
