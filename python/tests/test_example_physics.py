"""The pressures examples/08_selecting_parts.py writes are those of potential
flow past a cylinder at each run's own speed and circulation.

The expected values come from the complex velocity in dimensional form,
evaluated at the stored points. They use nothing from examples/_cylinder.py."""

from __future__ import annotations

import os
import pathlib
import subprocess
import sys

import numpy as np
import pytest

import gamut
from _pages import EXAMPLES, GUIDE, PROGRAMS, outputs

SCRIPT = EXAMPLES / "08_selecting_parts.py"
PAGE = "08-reading-parts.md"
DENSITY = 1.225         # kg m-3
RADIUS = 1.0            # m

pytestmark = pytest.mark.skipif(not SCRIPT.is_file(),
                                reason="examples/ is not beside this test (an installed package)")


@pytest.fixture(scope="module")
def example(tmp_path_factory):
    """The study file the example writes, and what it prints."""
    folder = tmp_path_factory.mktemp("parts")
    env = dict(os.environ)
    package = pathlib.Path(__file__).resolve().parents[1]
    if pathlib.Path(gamut.__file__).resolve().is_relative_to(package):
        env["PYTHONPATH"] = os.pathsep.join(filter(None, [str(package), env.get("PYTHONPATH")]))
    result = subprocess.run([sys.executable, str(SCRIPT)], cwd=folder, env=env,
                            capture_output=True, text=True, timeout=300)
    assert result.returncode == 0, result.stdout + result.stderr
    return folder / "parts.gamut", result.stdout


def relative_pressure(points, speed, gamma):
    """Pressure less the free stream's, in Pa, by Bernoulli's equation.
    Circulation is positive counterclockwise."""
    z = points[:, 0] + 1j * points[:, 1]
    velocity = speed * (1 - RADIUS**2 / z**2) - 1j * gamma / (2 * np.pi * z)
    return 0.5 * DENSITY * (speed**2 - np.abs(velocity)**2)


def test_every_run_has_the_pressure_of_its_speed_and_circulation(example):
    path, _ = example
    with gamut.open(str(path)) as study:
        assert study.describe("gamma")["units"] == "m2 s-1"
        assert study.describe("speed")["units"] == "m s-1"
        assert study.describe("p")["units"] == "Pa"
        points = study.get_points()
        speeds, gammas = study.get_parameter("speed"), study.get_parameter("gamma")
        p = study.get_field("p")
    assert np.any((speeds != 1) & (gammas != 0)), "a run where the speed scales the circulation term"
    for speed, gamma, got in zip(speeds, gammas, p):
        np.testing.assert_allclose(got, relative_pressure(points, speed, gamma), rtol=0, atol=1e-3,
                                   err_msg=f"speed {speed} m s-1, gamma {gamma} m2 s-1")


def test_the_lowest_wall_pressure_shown_is_the_analytic_one(example):
    # The wall speed is greatest at the bottom of the cylinder, where the
    # circulation adds to the flow, and in the run at 40 m s-1 and 4 m2 s-1.
    fastest = 2 * 40.0 + 4.0 / (2 * np.pi * RADIUS)
    lowest = 0.5 * DENSITY * (40.0**2 - fastest**2) / 1000
    assert lowest == pytest.approx(-3.00264, abs=1e-5)
    line = f"lowest {lowest:.3f} kPa"
    _, printed = example
    assert line in printed
    text = (GUIDE / PAGE).read_text(encoding="utf-8")
    for language in ("python", *PROGRAMS[f"guide/{PAGE}"]):
        assert any(line in block for block in outputs(text, language)), f"{PAGE} shows {language} printing {line}"
