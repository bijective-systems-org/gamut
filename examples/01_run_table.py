"""A study with no mesh: a table of runs, each with its inputs and results.

A sweep of a wing over Mach number and angle of attack. Each run records
its inputs, whether the solver converged (a label), and its force
coefficients, every one with its units. The MATLAB, Julia, C++ and Rust
examples run_table are the same program and print the same lines.
"""
import numpy as np

import gamut

with gamut.create("polar.gamut", source="example sweep",
                  inputs={"mach": {"units": "1", "role": "condition"},
                          "alpha": {"units": "degree", "role": "condition"}},
                  labels={"status": {"role": "status", "categories": ["converged", "failed"]}},
                  results={"cl": "1", "cd": "1"},
                  constants={"reference_area": (12.5, "m2")},
                  title="Wing A polar") as study:
    for mach in (0.6, 0.7, 0.8):
        for alpha in range(-2, 9, 2):
            cl = 0.11 * alpha / np.sqrt(1 - mach**2)        # stand-in for a solver
            cd = 0.008 + 0.04 * cl**2
            if mach == 0.8 and alpha == 8:
                study.add_run({"mach": mach, "alpha": alpha, "status": "failed", "cl": "failed", "cd": "failed"})
            else:
                study.add_run({"mach": mach, "alpha": alpha, "status": "converged", "cl": cl, "cd": cd})

with gamut.open("polar.gamut") as study:
    print(f"{study.n_rows} runs; {study.describe().title}")
    mach, alpha = study.values("mach"), study.values("alpha")
    cl = study.values("cl", rows=mach == 0.7)
    print("lift at Mach 0.7:", " ".join(f"{v:.3f}" for v in cl))
    failed = study.values("status") == "failed"
    print(f"failed: Mach {mach[failed][0]:.1f}, alpha {alpha[failed][0]:g} degree")
    area = study.values("reference_area")
    print(f"reference area: {area:g} {study.describe('reference_area').units}")
