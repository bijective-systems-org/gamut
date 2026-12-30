"""Every script in examples/ runs from a clean directory and exits cleanly,
and the guide page with its number quotes it exactly: each code block is
lines of the script, each output block lines of what it prints, and each
`$ gamut` line, run in the folder the script wrote, prints what is shown."""

from __future__ import annotations

import os
import pathlib
import re
import runpy
import shlex
import subprocess
import sys

import pytest

from _pages import DOCS, EXAMPLES, GUIDE, blocks, contiguous, matches, outputs, sessions
from gamut import cli

SCRIPTS = sorted(p for p in EXAMPLES.glob("[0-9][0-9]_*.py")) if EXAMPLES.is_dir() else []
NEEDS = {"10_vtk.py": "pyvista"}
# A second program that a page shows whole, which reads the file its first one writes.
ALSO = {"02_one_mesh.py": "plot_one_run.py"}


@pytest.mark.skipif(not SCRIPTS, reason="examples/ is not beside this test")
@pytest.mark.parametrize("folder", ["runs", "back", "view"])
def test_vtk_example_preserves_existing_folders(folder, tmp_path, monkeypatch):
    pytest.importorskip("pyvista")
    monkeypatch.chdir(tmp_path)
    monkeypatch.syspath_prepend(str(EXAMPLES))
    existing = tmp_path / folder
    existing.mkdir()
    table = existing / "parameters.csv"
    table.write_bytes(b"original")
    with pytest.raises(FileExistsError):
        runpy.run_path(str(EXAMPLES / "10_vtk.py"))
    assert list(existing.iterdir()) == [table]
    assert table.read_bytes() == b"original"


@pytest.mark.skipif(not SCRIPTS, reason="examples/ is not beside this test")
def test_the_plot_of_one_run(tmp_path, monkeypatch):
    """What plot_one_run.py asks PyVista to show, without a window."""
    pv = pytest.importorskip("pyvista")
    monkeypatch.chdir(tmp_path)
    runpy.run_path(str(EXAMPLES / "02_one_mesh.py"))
    shown = []
    monkeypatch.setattr(pv.UnstructuredGrid, "plot", lambda mesh, **kw: shown.append((mesh, kw)))
    runpy.run_path(str(EXAMPLES / "plot_one_run.py"))
    (ring, how), = shown
    assert how["scalars"] == "cp" and (ring.n_points, ring.n_cells) == (576, 528)
    assert ring.point_data["cp"].min() == pytest.approx(-4.37, abs=0.005)       # the fifth run on the page


@pytest.mark.skipif(not SCRIPTS, reason="examples/ is not beside this test (an installed package)")
@pytest.mark.parametrize("script", SCRIPTS, ids=lambda p: p.stem)
def test_example_runs(script, tmp_path, capsys, monkeypatch):
    if script.name in NEEDS:
        pytest.importorskip(NEEDS[script.name])
    env = dict(os.environ)
    package = pathlib.Path(__file__).resolve().parents[1]
    import gamut
    if pathlib.Path(gamut.__file__).resolve().is_relative_to(package):
        env["PYTHONPATH"] = os.pathsep.join(filter(None, [str(package), env.get("PYTHONPATH")]))
    result = subprocess.run([sys.executable, str(script)], cwd=tmp_path, env=env,
                            capture_output=True, text=True, timeout=300)
    assert result.returncode == 0, result.stdout + result.stderr
    assert result.stdout.strip(), "an example says what it did"

    pages = [DOCS / "first-file.md"] if script.name == "00_readme.py" else GUIDE.glob(script.name[:2] + "-*.md")
    for page in pages:
        text = page.read_text(encoding="utf-8")
        sources = [script.read_text(encoding="utf-8")]
        if script.name in ALSO:
            sources.append((EXAMPLES / ALSO[script.name]).read_text(encoding="utf-8"))
            assert sources[1].split('"""\n', 1)[1] in text, f"{page.name} shows {ALSO[script.name]} whole"
        assert f"examples/{script.name}" in text, f"{page.name} names its script"
        for block in blocks(text, "python"):
            assert any(contiguous(block, source) for source in sources), \
                f"{page.name} quotes code not in {script.name}:\n{block}"
        for block in outputs(text, "python"):
            assert contiguous(block, result.stdout), \
                f"{page.name} shows output {script.name} does not print:\n{block}"
        monkeypatch.chdir(tmp_path)
        for command, expected in sessions(text):
            argv = shlex.split(command)
            assert argv[0] == "gamut", command
            cli.main(argv[1:])
            got = capsys.readouterr().out.rstrip("\n").split("\n")
            assert len(got) == len(expected) and all(map(matches, expected, got)), \
                f"{page.name}: $ {command}\nshown:\n" + "\n".join(expected) + "\ngot:\n" + "\n".join(got)


EXCHANGE = pathlib.Path(__file__).resolve().parents[2] / "formats" / "gamut2"


@pytest.mark.skipif(not EXCHANGE.is_dir(), reason="formats/gamut2 is not beside this test (an installed package)")
def test_the_gamut2_page_shows_what_its_examples_print(tmp_path, monkeypatch):
    """Each short example whose command stands alone on the page, and the output below it."""
    import gamut
    page = (EXCHANGE / "README.md").read_text(encoding="utf-8")
    shown = re.findall(r"^```bash\npython formats/gamut2/examples/(\w+\.py)\n```\n(.*?)^```text\n(.*?)^```", page, re.M | re.S)
    assert len(shown) == 13
    for name, between, output in shown:
        assert "```" not in between, name
        result = subprocess.run([sys.executable, str(EXCHANGE / "examples" / name), gamut.library_path()], cwd=tmp_path,
                                capture_output=True, text=True, timeout=300)
        assert result.returncode == 0, result.stdout + result.stderr
        assert contiguous(output, result.stdout), f"the page shows output {name} does not print:\n{output}"
