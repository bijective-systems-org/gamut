"""Transient runs: every saved step is a row.

Two transient runs, each saved at many time steps. Time is an input with
the role `time`, and a group label says which run each step belongs to, so
tools keep a run's steps together. The MATLAB, Julia, C++ and Rust examples
transient are the same program and print the same lines, but for the last
part, which adds a whole history at once.
"""
import numpy as np

import gamut

steps = np.linspace(0.0, 10.0, 101)


def lift(speed):
    """Stands for the solver: the lift coefficient at every step."""
    frequency = 0.2 * speed / 10.0                           # shedding, Strouhal 0.2
    return 0.8 * np.sin(2 * np.pi * frequency * steps) * (1 - np.exp(-steps))


with gamut.create("transient.gamut", source="example transient",
                  labels={"run": "group"},
                  inputs={"t": {"units": "s", "role": "time", "run_group": "run"},
                          "speed": {"units": "m s-1", "role": "condition"}},
                  results={"cl": "1"}) as study:
    for name, speed in (("slow", 20.0), ("fast", 35.0)):
        for t, cl in zip(steps, lift(speed)):
            study.add_run({"run": name, "t": t, "speed": speed, "cl": cl})

with gamut.open("transient.gamut") as study:
    run = study.values("run")
    print(f"{study.n_rows} rows, {len(set(run))} runs")
    fast = run == "fast"
    t, cl = study.values("t", rows=fast), study.values("cl", rows=fast)
    peak = np.abs(cl).argmax()
    print(f"fast run: {len(t)} steps, peak |cl| {abs(cl[peak]):.2f} at t = {t[peak]:.1f} s")

with gamut.create("histories.gamut", writer="example transient",
                  labels={"run": "group"},
                  parameters={"t": {"units": "s", "role": "time", "run_group": "run"},
                              "speed": {"units": "m s-1", "role": "condition"}},
                  scalars={"cl": "1"}) as study:
    for name, speed in (("slow", 20.0), ("fast", 35.0)):
        study.add_runs({"run": [name] * len(steps), "t": steps,
                        "speed": np.full(len(steps), speed), "cl": lift(speed)})

with gamut.open("histories.gamut") as study:
    print("added at once:", study.n_rows, "rows")
