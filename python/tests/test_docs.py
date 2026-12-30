"""The documentation holds together: every relative link and image points to
a file that exists, and the benchmark page's tables and figures are what
bench/results/ gives."""

from __future__ import annotations

import inspect
import re
import runpy
import subprocess
import sys
import textwrap

import pytest

import gamut

from _pages import ROOT, blocks, matches, sessions

PAGES = sorted([*ROOT.glob("*.md"), ROOT / "llms.txt", *(ROOT / "docs").rglob("*.md"),
                *(ROOT / "bench").glob("*.md")]) if (ROOT / "docs").is_dir() else []


@pytest.mark.skipif(not PAGES, reason="the documentation is not beside this test (an installed package)")
@pytest.mark.parametrize("page", PAGES, ids=lambda p: str(p.relative_to(ROOT)))
def test_relative_links_resolve(page):
    text = page.read_text(encoding="utf-8")
    text = re.sub(r"^```.*?^```", "", text, flags=re.M | re.S)       # not inside code
    targets = re.findall(r"\]\(([^)\s]+)\)", text) + re.findall(r'(?:src|srcset)="([^"]+)"', text)
    for target in targets:
        # This repository's own absolute links (the README is also PyPI's
        # page, where relative ones break) are checked as local paths.
        own = re.match(r"https://(?:github\.com/bijective-systems-org/gamut/(?:blob|tree)/main/|"
                       r"raw\.githubusercontent\.com/bijective-systems-org/gamut/main/)(.+)", target)
        if own:
            path = (ROOT / own.group(1).split("#")[0]).resolve()
            assert path.exists(), f"{page.relative_to(ROOT)} links to {target}, which does not exist"
            continue
        # A link to the documentation site names a page built from docs/.
        site = re.match(r"https://bijective-systems-org\.github\.io/gamut/([^#]*)", target)
        if site:
            name = site.group(1) or "index.html"
            name = name[:-len("index.html")] + "README" if name.endswith("index.html") else name[:-len(".html")]
            path = ROOT / "docs" / (name + ".md")
            assert path.exists(), f"{page.relative_to(ROOT)} links to {target}, which no page of docs/ makes"
            continue
        if re.match(r"[a-z]+:", target) or target.startswith("#"):
            continue
        path = (page.parent / target.split("#")[0]).resolve()
        assert path.exists(), f"{page.relative_to(ROOT)} links to {target}, which does not exist"


@pytest.mark.skipif(not (ROOT / "bench" / "results").is_dir(), reason="no benchmark results here")
def test_benchmark_page_matches_its_results():
    result = subprocess.run([sys.executable, str(ROOT / "bench" / "figures.py"), "--check"],
                            capture_output=True, text=True)
    assert result.returncode == 0, result.stdout + result.stderr


def _version(path: str) -> str:
    return re.search(r'^version = "(.+)"', (ROOT / path).read_text(), re.M)[1]


def _released() -> str:
    """The version the pages install: this one once released, the newest
    release the changelog records while this one is in development."""
    package = _version("pyproject.toml")
    changes = (ROOT / "CHANGELOG.md").read_text(encoding="utf-8")
    version, status = re.search(r"^## (\d+\.\d+\.\d+) \(([^)]+)\)$", changes, re.M).groups()
    assert version == package, f"the package is {package}, the changelog starts with {version}"
    assert status == "unreleased" or re.fullmatch(r"\d{4}-\d\d-\d\d", status)
    released = re.search(r"^## (\d+\.\d+\.\d+) \(\d{4}-\d\d-\d\d\)$", changes, re.M)[1]
    return released


@pytest.mark.skipif(not PAGES, reason="the documentation is not beside this test (an installed package)")
def test_julia_install_names_this_release():
    # The Julia package is added from a release's tag, so that its layer
    # matches the wheel's core; each release moves the tag the pages name.
    package, julia = _version("pyproject.toml"), _version("julia/Project.toml")
    assert julia == package, f"the Julia package is {julia}, the package {package}"
    released = _released()
    for page in (ROOT / "README.md", ROOT / "docs" / "install.md"):
        adds = set(re.findall(r'Pkg\.add\(url="https://github\.com/bijective-systems-org/gamut", subdir="julia", rev="v([^"]+)"\)',
                              page.read_text(encoding="utf-8")))
        assert adds == {released}, f"{page.name} adds Julia at {sorted(adds)}, not {released}"


@pytest.mark.skipif(not PAGES, reason="the documentation is not beside this test (an installed package)")
def test_julia_package_carries_the_licence():
    # The registry takes julia/ as the package, so it holds its own copy.
    assert (ROOT / "julia" / "LICENSE").read_bytes() == (ROOT / "LICENSE").read_bytes()


@pytest.mark.skipif(not PAGES, reason="the documentation is not beside this test (an installed package)")
def test_rust_install_names_this_release():
    # Only the C binding follows the core version. Both crates use the release tag.
    package, binding = _version("pyproject.toml"), _version("rust/gamut-sys/Cargo.toml")
    assert binding == package, f"the Rust C binding is {binding}, the package {package}"
    api = _version("rust/gamut/Cargo.toml")
    rust = ROOT / "docs" / "reference" / "rust.md"
    assert f"`bijective-gamut` {api}" in rust.read_text(encoding="utf-8")
    released = _released()
    for page in (ROOT / "README.md", ROOT / "docs" / "install.md", rust):
        tags = set(re.findall(r'gamut", tag = "v([^"]+)"', page.read_text(encoding="utf-8")))
        assert tags == {released}, f"{page.name} adds the Rust crate at {sorted(tags)}, not v{released}"


# Each engineer starts with only the files from the previous step.
@pytest.mark.skipif(not PAGES, reason="the documentation is not beside this test (an installed package)")
def test_comparison_from_the_files_alone(tmp_path, monkeypatch, capsys):
    text = (ROOT / "docs/guide/compare.md").read_text(encoding="utf-8")
    monkeypatch.chdir(tmp_path)
    experiment, fit, predict, compare = blocks(text, "python")
    for program in (experiment, fit, predict):
        exec(program, {})
    (tmp_path / "model.gamut").unlink()
    exec(compare, {})
    assert capsys.readouterr().out == "".join(blocks(text, "text"))


# Pages whose Python blocks are one program, and the output blocks what it prints.
PROGRAMS = ["guide/exchange.md", "guide/large-studies.md", "reference/earlier-calls.md"]


@pytest.mark.skipif(not PAGES, reason="the documentation is not beside this test (an installed package)")
@pytest.mark.parametrize("page", PROGRAMS)
def test_a_page_that_is_one_program(page, tmp_path, monkeypatch, capsys):
    text = (ROOT / "docs" / page).read_text(encoding="utf-8")
    monkeypatch.chdir(tmp_path)
    names = {}
    shown = blocks(text, "python")
    assert shown
    for block in shown:
        exec(block, names)
    assert capsys.readouterr().out == "".join(blocks(text, "text"))
    written = sorted(tmp_path.glob("*.gamut"))
    assert written and all(gamut.validate(path).ok for path in written)


@pytest.mark.skipif(not PAGES, reason="the documentation is not beside this test (an installed package)")
def test_inspect_page(tmp_path, monkeypatch, capsys):
    """Its two files are those of First file and of the guide's several meshes."""
    from gamut import cli
    monkeypatch.chdir(tmp_path)
    for script in ("00_readme.py", "11_several_meshes.py"):
        runpy.run_path(str(ROOT / "examples" / script))
    capsys.readouterr()
    text = (ROOT / "docs/inspect.md").read_text(encoding="utf-8")
    steps = sessions(text)
    assert len(steps) == 5
    for command, lines in steps:
        assert cli.main(command.split()[1:]) == 0
        actual = capsys.readouterr().out.splitlines()
        assert len(actual) == len(lines) and all(map(matches, lines, actual)), "\n".join(actual)
    program, = blocks(text, "python")
    exec(program, {})
    assert (tmp_path / "lift.csv").read_text().splitlines() == ["row,cl", "0,0.0", "1,0.22", "2,0.44"]
    assert (tmp_path / "lift-python.csv").read_bytes() == (tmp_path / "lift.csv").read_bytes()


@pytest.mark.skipif(not PAGES, reason="the documentation is not beside this test (an installed package)")
def test_first_file_with_a_fourth_run(tmp_path, monkeypatch, capsys):
    """The change that First file asks for, made to its Python program."""
    text = (ROOT / "docs/first-file.md").read_text(encoding="utf-8")
    monkeypatch.chdir(tmp_path)
    line = re.search(r"^`(print\(f\"\{study\.values.*)`$", text, re.M)[1]
    program = blocks(text, "python")[0].replace("(4.0, 0.44))", "(4.0, 0.44), (6.0, 0.66))")
    program = program.replace("    print(study)\n", f"    print(study)\n    {line}\n")
    exec(program.replace("first.gamut", "four-runs.gamut"), {})
    assert capsys.readouterr().out.endswith("6 degree\ncl: 0.00 0.22 0.44 0.66\n")


@pytest.mark.skipif(not PAGES, reason="the documentation is not beside this test (an installed package)")
def test_llms_txt_programs_run(tmp_path, monkeypatch, capsys):
    monkeypatch.chdir(tmp_path)
    shown = blocks((ROOT / "llms.txt").read_text(encoding="utf-8"), "python")
    assert len(shown) == 3
    for block in shown:
        exec(block, {})
    assert "False" not in capsys.readouterr().out
    for path, fmt in (("sweep.gamut", "gamut/2"), ("polar.gamut", "gamut/1")):
        with gamut.open(tmp_path / path) as study:
            assert study.format == fmt


def test_the_package_overview_runs(tmp_path, monkeypatch):
    # help(gamut) opens on the whole pattern; it runs as shown.
    code = re.search(r"The whole pattern:\n\n(.*?)\n\n\S", gamut.__doc__, re.S)[1]
    monkeypatch.chdir(tmp_path)
    exec(textwrap.dedent(code), {})
    assert gamut.validate(str(tmp_path / "sweep.gamut")).ok


@pytest.mark.skipif(not PAGES, reason="the documentation is not beside this test (an installed package)")
def test_llms_txt_shows_the_package_overview():
    # llms.txt, for coding agents, shows the pattern of help(gamut) as it is there.
    shown = [block.strip() for block in blocks((ROOT / "llms.txt").read_text(encoding="utf-8"), "python")]
    overview = re.search(r"The whole pattern:\n\n(.*?)\n\n\S", gamut.__doc__, re.S)[1]
    assert textwrap.dedent(overview).strip() in shown


@pytest.mark.skipif(not (ROOT / ".github").is_dir() or not PAGES, reason="the workflows are not beside this test")
def test_the_site_is_built_when_a_file_it_includes_changes():
    included = {name for page in (ROOT / "docs").rglob("*.md")
                for name in re.findall(r'^--8<-- "(.+)"$', page.read_text(encoding="utf-8"), re.M)}
    lists = re.findall(r"^    paths: \[(.+)\]$", (ROOT / ".github/workflows/docs.yml").read_text(encoding="utf-8"), re.M)
    assert included and len(lists) == 2
    for paths in lists:
        assert included <= set(paths.split(", ")), "docs.yml leaves out a file the site includes"


def _model_pattern() -> str:
    doc = inspect.getdoc(gamut.create_model)
    return textwrap.dedent(re.search(r"The whole pattern, with a model type of one's own:\n\n(.*)",
                                     doc, re.S)[1]).strip()


def test_the_model_pattern_runs(tmp_path, monkeypatch, capsys):
    # help(gamut.create_model) ends on the whole model pattern; it runs as
    # shown, and the model file and the answer it gives are valid.
    monkeypatch.chdir(tmp_path)
    exec(_model_pattern(), {})
    assert capsys.readouterr().out.strip() == "[0.11 0.55]"
    assert gamut.validate(str(tmp_path / "lift.gamut")).ok


@pytest.mark.skipif(not PAGES, reason="the documentation is not beside this test (an installed package)")
def test_llms_txt_shows_the_model_pattern():
    shown = re.findall(r"```python\n(.*?)```", (ROOT / "llms.txt").read_text(encoding="utf-8"), re.S)
    assert any(block.strip() == _model_pattern() for block in shown), \
        "llms.txt shows the model pattern of help(gamut.create_model)"


@pytest.mark.skipif(not PAGES, reason="the documentation is not beside this test (an installed package)")
def test_the_python_reference_covers_the_package():
    # The reference is generated from the docstrings of what it names; a
    # name the package exports and the page leaves out would go undocumented.
    page = (ROOT / "docs" / "reference" / "python.md").read_text(encoding="utf-8")
    shown = set(re.findall(r"^::: gamut\.(\w+)$", page, re.M))
    exported = set(gamut.__all__) - {"FORMAT"}          # a constant, named in the page's text
    assert shown == exported, f"missing {sorted(exported - shown)}, not exported {sorted(shown - exported)}"
    shown = re.findall(r"^::: gamut\.exchange\.(\w+)$", page, re.M)
    exported = {name for name in gamut.exchange.__all__ if callable(getattr(gamut.exchange, name))}
    assert sorted(shown) == sorted(exported), f"missing {sorted(exported - set(shown))}, gone {sorted(set(shown) - exported)}"
