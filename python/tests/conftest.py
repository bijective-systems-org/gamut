"""Shared test setup: each test sees the model types registered before it,
and no type it registers outlives it."""

from __future__ import annotations

import pytest

import gamut


@pytest.fixture(autouse=True)
def _model_registry():
    saved = dict(gamut._models._REGISTRY)
    yield
    gamut._models._REGISTRY.clear()
    gamut._models._REGISTRY.update(saved)
