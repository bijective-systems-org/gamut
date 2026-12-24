"""The validator past a damaged object: values it cannot read are reported
under their object's path (E23, spec section 9.6), once however often they
are read, and the other objects are still checked."""

from __future__ import annotations

import zlib

import numpy as np
import pytest

import gamut

h5py = pytest.importorskip("h5py")


def short_inflate(d):
    # The first chunk stored again as gzip of half as many zero bytes as it
    # holds, its filters marked applied, as corpus case E23_short_inflate.
    whole = d.dtype.itemsize * int(np.prod(d.chunks))
    d.id.write_direct_chunk((0,) * d.ndim, zlib.compress(bytes(whole // 2), 1))


def test_validation_goes_on_past_a_damaged_object(tmp_path):
    p = str(tmp_path / "damaged.gamut")
    with gamut.create(p, writer="t",
                      parameters={"mach": {"units": "1", "role": "condition", "lower": 0.1, "upper": 0.9}},
                      labels={"status": {"role": "status", "categories": ["converged", "failed"]}},
                      scalars={"cl": "1", "cl_std": {"units": "1", "of": "cl", "statistic": "std"}}) as s:
        s.add_runs({"mach": [0.3, 0.4, 0.5, 0.6], "status": ["converged", "failed", "converged", "converged"],
                    "cl": [0.1, 0.2, 0.3, 0.4], "cl_std": [0.01, 0.01, 0.01, 0.01]})
    with h5py.File(p, "r+") as f:
        f["mach"][0] = 2.0
        f["cl_std"][0] = -1.0
        short_inflate(f["cl"])
        short_inflate(f["status"])
    findings = gamut.validate(p).findings
    # status is read for its codes and again for W2.
    assert [(x.rule, x.path) for x in findings] == [
        ("E23", "status"), ("E23", "cl"), ("W10", "cl_std"), ("W4", "mach")], findings
    # The bounds as the fewest digits that read back as them.
    assert findings[-1].message == "row 0 (counting from 0) is outside the bounds [0.1, 0.9]"
    with gamut.open(p) as f, pytest.raises(gamut.GamutError) as e:
        f.get_scalar("cl")
    assert (e.value.rule, e.value.path) == ("E23", "cl")
