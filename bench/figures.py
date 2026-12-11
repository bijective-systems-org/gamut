"""The benchmark page's figures and tables, from the results.

    python bench/figures.py            # rewrite docs/assets/bench-*.svg and the tables
    python bench/figures.py --check    # exit 1 if the page is not what the results give

Tables and the machine lines go into docs/benchmarks.md between
`<!-- results: NAME -->` and `<!-- end -->`; nothing else on the page is
touched. The figures are drawn in the house style's colors and type, with
the departures each figure's docstring gives.
"""

from __future__ import annotations

import argparse
import base64
import json
import math
import os
import statistics
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
RESULTS = os.path.join(HERE, "results")
PAGE = os.path.join(ROOT, "docs", "benchmarks.md")
ASSETS = os.path.join(ROOT, "docs", "assets")
with open(os.path.join(ASSETS, "fonts", "inter-variable.woff2"), "rb") as font:
    INTER_FONT = base64.b64encode(font.read()).decode("ascii")
# The figures also appear as images on GitHub, where they cannot load the site's fonts.
FONT_FACE = ('@font-face { font-family: Inter; font-weight: 100 900; '
             f'src: url(data:font/woff2;base64,{INTER_FONT}) format("woff2"); }}')

# A result file holds no date. Each was measured on the day of the source
# commit it records, the day its numbers were committed.
MEASURED = {"airfrans": "17 October 2026", "capsule_incidence": "18 October 2026",
            "capsule_native": "20 October 2026", "capsule_tri_native": "20 October 2026",
            "xfoil_native": "20 October 2026"}

NAMES = {"gamut": "Gamut", "gamut_threads": "Gamut, 4 threads", "vtk_folder": "VTK folder", "vtk_zip": "VTK folder, zipped",
         "hdf5_per_run": "HDF5, a group per run", "netcdf": "netCDF-4 (xarray)",
         "zarr": "Zarr (xarray)", "parquet": "Parquet, run table only", "vtkhdf": "VTKHDF, a step per run",
         "npz_per_run": "NumPy, a file per run", "npy": "NumPy arrays, uncompressed"}
NAMES.update({"exodus": "Exodus II, native defaults", "exodus_gzip": "Exodus II, gzip 1 + shuffle",
              "cgns": "CGNS, native defaults", "pmsh": "PhysicsNeMo-Mesh (PMSH)",
              "h5py": "Storage baseline: same file via h5py"})
READS = {"open": "Open", "one_run": "One run", "one_node": "One node, every run",
         "region": "A region, every run", "query": "Runs by condition"}

# The house colors, copied from its tokens, since a product does not import
# the house style's package: ink and ink-2 for text, the grid token, the
# company blue for Gamut (and the first dataset) with its light partner for
# the second, and the categorical gray one step toward white for every bar
# that is not Gamut's.
LIGHT = {"page": "#ffffff", "ink": "#1d1d1f", "soft": "#67696c", "grid": "#e2e2e6",
         "blue": "#0070dc", "partner": "#74bff8", "bar": "#949496"}
# The tokens are for light pages; GitHub and the site also show these images
# on dark ones, so each figure carries a dark variant: the ground, text, rule
# and accent of the site's dark scheme (docs/assets/site.css), where the light
# blue is the accent, and a darker gray for the bars that are not Gamut's.
DARK = {"page": "#0d1117", "ink": "#e6edf3", "soft": "#9aa3b0", "grid": "#30363d",
        "blue": "#74bff8", "partner": "#0070dc", "bar": "#6e7681"}


def style(rules: str) -> str:
    """The figure's style: Inter, embedded, and the colors above by class."""
    def colors(c):
        return (f".page {{ fill: {c['page']}; }} .ink {{ fill: {c['ink']}; }} .soft {{ fill: {c['soft']}; }} "
                f".grid {{ stroke: {c['grid']}; }} .base {{ stroke: {c['ink']}; }} .cut {{ stroke: {c['page']}; }}\n"
                f"    .ours, .capsule {{ fill: {c['blue']}; }} .xfoil {{ fill: {c['partner']}; }} "
                f".bar {{ fill: {c['bar']}; }}")
    return ("<style>\n    " + FONT_FACE + "\n    " + colors(LIGHT) + "\n"
            "    @media (prefers-color-scheme: dark) {\n    " + colors(DARK) + "\n    }\n"
            "    text { font-family: Inter, sans-serif; font-size: 12px; }\n" + rules + "  </style>")


def load(name: str) -> dict:
    with open(os.path.join(RESULTS, name + ".json")) as fh:
        return json.load(fh)


def seconds(s: float) -> str:
    if s == 0:
        return "0"
    if s < 1e-3:
        return f"{s * 1e6:.0f} µs"
    if s < 1:
        return f"{s * 1e3:.3g} ms"
    return f"{s:.3g} s"


def megabytes(b: int) -> str:
    return f"{b / 1e9:.3g} GB" if b >= 1e9 else f"{b / 1e6:.3g} MB"


def built(machine: dict) -> str:
    """The Gamut a result measured, as a figure says it: a development
    version in words, since a figure's label carries no identifiers."""
    version = machine["packages"]["gamut"]
    release, dev, _ = version.partition(".dev")
    return f"before release {release}" if dev else f"(version {version})"


def bars(label: str, items: list[tuple[str, float | None, str, bool]], time_axis: bool) -> str:
    """A horizontal bar chart: (label, value, value text, Gamut's) per bar; a
    value of None makes the label a group heading. Times spanning more than
    thirty-fold are drawn on a logarithmic axis. No title: the page's caption
    says what the figure shows."""
    width, left, right, row = 680, 190, 90, 26
    top = 10
    height = top + row * len(items) + (30 if time_axis else 8)
    span = width - left - right
    values = [v for _, v, _, _ in items if v is not None]
    log = time_axis and max(values) / min(values) > 30
    if log:
        lo = 10 ** math.floor(math.log10(min(values)))
        hi = 10 ** math.ceil(math.log10(max(values)))
        scale = lambda v: span * (math.log10(v) - math.log10(lo)) / (math.log10(hi) - math.log10(lo))
        ticks = [lo * 10 ** k for k in range(round(math.log10(hi / lo)) + 1)]
    else:
        hi = max(values) * 1.05
        scale = lambda v: span * v / hi
        step = 10 ** math.floor(math.log10(hi)) if time_axis else 0
        if step and hi / step < 3:
            step /= 2
        ticks = [k * step for k in range(int(hi / step) + 1)] if step else []
    out = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {height}" width="{width}" '
           f'height="{height}" role="img" aria-label="{label}">',
           style("    .h { font-size: 13px; font-weight: 600; }\n    .grid { stroke-width: 1; }\n"),
           '<rect class="page" width="100%" height="100%"/>']
    for t in ticks:
        x = left + scale(t)
        out.append(f'<line class="grid" x1="{x:.1f}" y1="{top - 6}" x2="{x:.1f}" '
                   f'y2="{top + row * len(items)}"/>')
        out.append(f'<text class="soft" x="{x:.1f}" y="{top + row * len(items) + 18}" '
                   f'text-anchor="middle">{seconds(t)}</text>')
    for i, (name, value, text, ours) in enumerate(items):
        y = top + i * row
        if value is None:
            out.append(f'<text class="ink h" x="0" y="{y + 16}">{name}</text>')
            continue
        w = max(scale(value), 2)
        out.append(f'<text class="ink" x="{left - 10}" y="{y + 15}" text-anchor="end">{name}</text>')
        out.append(f'<rect class="{"ours" if ours else "bar"}" x="{left}" y="{y + 4}" '
                   f'width="{w:.1f}" height="16" rx="2"/>')
        out.append(f'<text class="soft" x="{left + w + 6:.1f}" y="{y + 16}">{text}</text>')
    out.append("</svg>")
    return "\n".join(out) + "\n"


def size_figure(cases: list[tuple[str, dict]]) -> str:
    items: list[tuple[str, float | None, str, bool]] = []
    for label, r in cases:
        base = r["formats"]["vtk_folder"]["bytes"]
        items.append((label, None, "", False))
        for fmt in ("gamut", "vtk_folder", "vtk_zip", "vtkhdf", "hdf5_per_run", "netcdf", "zarr",
                    "npz_per_run", "npy"):
            if fmt in r["formats"]:
                f = r["formats"][fmt]
                items.append((NAMES[fmt], f["bytes"] / base, megabytes(f["bytes"]),
                              fmt == "gamut"))
    return bars("Size on disk of each format, relative to the folder of VTK files", items, time_axis=False)


def read_figure(r: dict, read: str, label: str) -> str:
    items = [(NAMES[fmt], f[read]["median_s"], seconds(f[read]["median_s"]), fmt.startswith("gamut"))
             for fmt, f in r["formats"].items() if read in f]
    items.sort(key=lambda x: x[1])
    return bars(label, items, time_axis=True)


WORDS = {5: "five", 6: "six", 7: "seven", 8: "eight", 9: "nine"}


def summary_figure(r: dict) -> str:
    """The figure of the README of releases 1.0.0 and 1.1.0, whose PyPI pages
    load it from main; no page of this version shows it. One study, four
    measures, the same formats in the same order in every panel, each panel
    on its own linear scale. Those pages show it with no caption, so its
    title, the line under it and the line saying when it was measured stay
    inside the figure."""
    formats = [f for f in ("gamut", "hdf5_per_run", "netcdf", "vtkhdf", "zarr", "npz_per_run", "npy",
                           "vtk_folder") if f in r["formats"]]
    labels = {"gamut": "Gamut", "hdf5_per_run": "HDF5, a group per run", "netcdf": "netCDF-4",
              "vtkhdf": "VTKHDF", "zarr": "Zarr", "npz_per_run": "NumPy, a file per run",
              "npy": "NumPy, uncompressed", "vtk_folder": "VTK files"}
    panels = [[("Size on disk", lambda f: f["bytes"], lambda f: megabytes(f["bytes"])),
               ("Read one run", lambda f: f["one_run"]["median_s"], lambda f: seconds(f["one_run"]["median_s"]))],
              [("Choose runs by condition, read a result of each", lambda f: f["query"]["median_s"],
                lambda f: seconds(f["query"]["median_s"])),
               ("Read one node in every run", lambda f: f["one_node"]["median_s"],
                lambda f: seconds(f["one_node"]["median_s"]))]]
    width, left, gap, row, label_room = 760, 150, 28, 22, 64
    panel = (width - left - gap) / 2
    band = 30 + row * len(formats) + 18
    top = 54
    height = top + band * len(panels) + 18
    shape = r["shape"]
    machine = r["machine"]
    out = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {height}" width="{width}" '
           f'height="{height}" role="img" aria-label="Size and read times of one study in eight formats">',
           style("    .h { font-size: 13px; font-weight: 600; }\n    .small { font-size: 11px; }\n"),
           '<rect class="page" width="100%" height="100%"/>',
           f'<text class="ink h" x="0" y="18">One study in {WORDS[len(formats)]} formats</text>',
           f'<text class="soft" x="0" y="36">{shape["runs"]} runs of a capsule family on one '
           f'{shape["nodes"]}-node mesh; shorter is better</text>']
    for b, pair in enumerate(panels):
        y0 = top + b * band
        for i, fmt in enumerate(formats):
            out.append(f'<text class="ink" x="{left - 10}" y="{y0 + 30 + i * row + 14}" '
                       f'text-anchor="end">{labels[fmt]}</text>')
        for c, (title, value, text) in enumerate(pair):
            x0 = left + c * (panel + gap)
            out.append(f'<text class="ink h" x="{x0:.1f}" y="{y0 + 18}">{title}</text>')
            hi = max(value(r["formats"][fmt]) for fmt in formats)
            for i, fmt in enumerate(formats):
                f = r["formats"][fmt]
                w = (panel - label_room) * value(f) / hi
                y = y0 + 30 + i * row
                out.append(f'<rect class="{"ours" if fmt == "gamut" else "bar"}" x="{x0:.1f}" y="{y + 3}" '
                           f'width="{w:.1f}" height="15" rx="2"/>')
                out.append(f'<text class="soft" x="{x0 + w + 6:.1f}" y="{y + 15}">{text(f)}</text>')
    out += [f'<text class="soft small" x="0" y="{height - 8}">Measured on {MEASURED["capsule_incidence"]} '
            f'on an {machine["cpu"]}, with Gamut built from source {built(machine)}; '
            'medians of five reads, each opening the file</text>',
            "</svg>"]
    return "\n".join(out) + "\n"


UNITS = {"bytes": (("GB", 1e9), ("MB", 1e6), ("kB", 1e3)),
         "seconds": (("s", 1.0), ("ms", 1e-3), ("µs", 1e-6))}


def column(values: list[float | None], kind: str) -> tuple[str, float, int]:
    """One unit and one number of decimals for a column: the largest unit in
    which the column's median is at least 1, and the fewest decimals, up to
    three, that give the median three significant digits and keep every value
    within 2% of what was measured (repeated runs differ by more than that)."""
    shown = [v for v in values if v is not None]
    middle = statistics.median(shown)
    unit, scale = next(((u, s) for u, s in UNITS[kind] if middle >= s), UNITS[kind][-1])
    decimals = max(0, 2 - math.floor(math.log10(middle / scale)))
    while decimals < 3 and any(abs(float(f"{v / scale:.{decimals}f}") * scale - v) > 0.02 * v for v in shown):
        decimals += 1
    return unit, scale, min(decimals, 3)


def table(r: dict, reads: list[str]) -> str:
    columns = [("Size", "bytes", lambda f: f["bytes"]), ("Write", "seconds", lambda f: f.get("write_s"))]
    columns += [(READS[x], "seconds", lambda f, x=x: f[x]["median_s"] if x in f else None) for x in reads]
    rows = {fmt: [f"**{NAMES[fmt]}**" if fmt.startswith("gamut") else NAMES[fmt]] for fmt in r["formats"]}
    head = ["Format"]
    for title, kind, value in columns:
        values = [value(f) for f in r["formats"].values()]
        unit, scale, decimals = column(values, kind)
        head.append(f"{title} ({unit})")
        for cells, v in zip(rows.values(), values):
            cells.append("—" if v is None else f"{v / scale:.{decimals}f}")
    lines = ["| " + " | ".join(head) + " |", "|---|" + "---:|" * len(columns)]
    return "\n".join(lines + ["| " + " | ".join(cells) + " |" for cells in rows.values()])


def study_summary(capsule: dict, xfoil: dict) -> str:
    """The README's figure; the PyPI pages of releases from 1.2.0 load it from
    main too. Paired dataset bars, each a format's size or time divided by
    Gamut's on one thread on the same dataset, so both datasets share one
    linear axis with Gamut as the line at 1x. Rows run best first by the
    capsule result; a bar past the axis is cut and carries its ratio; the
    right-hand column gives the measured values.

    No title: the README's paragraph under it, and the caption on the
    benchmark page, say what it shows. The README gives no caption, so the
    line on how to read the bars and the footer (when, on what and how it was
    measured) stay inside the figure. The two datasets take the company blue
    and its light partner rather than the categorical set: they are two cases
    of one comparison, and the row labels tell the formats apart."""
    width, gap, pad, limit, span = 760, 20, 14, 3, 246
    panel_width = (width - gap) // 2
    row, bar, bar_gap = 42, 9, 2
    datasets = [("Capsule family · triangulated", capsule, "capsule"), ("XFOIL airfoil sweep", xfoil, "xfoil")]
    formats = ("gamut", "gamut_threads", "exodus", "exodus_gzip", "cgns", "pmsh")
    panels = [("File size", "bytes"), ("Read one run", "one_run"),
              ("Read one node across every run", "one_node"), ("Select runs and read a result", "query")]

    def measured(r, fmt, metric):
        record = r["formats"][fmt]
        return record["bytes"] if metric == "bytes" else record[metric]["median_s"]

    rows = []
    for _, metric in panels:
        shown = [fmt for fmt in formats if all(fmt in r["formats"] for _, r, _ in datasets)
                 and not (metric == "bytes" and fmt == "gamut_threads")]    # the same file as one thread
        rows.append(sorted(shown, key=lambda fmt: measured(capsule, fmt, metric)))
    band = [44 + max(len(rows[2 * b]), len(rows[2 * b + 1])) * row + 26 for b in (0, 1)]
    top = 62
    height = top + band[0] + band[1] + 58
    machine = capsule["machine"]
    days = {MEASURED[name] for name in ("capsule_tri_native", "xfoil_native")}
    out = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {height}" '
           f'width="{width}" height="{height}" role="img" aria-label="Study size and read time relative to Gamut">',
           '<title>Size and read time against Gamut</title>',
           '<desc>Four horizontal bar charts compare formats on two datasets. In each pair of bars the first is the '
           'triangulated capsule family and the second the XFOIL sweep. Within each dataset every format uses the '
           'same mesh. Each bar is the format\'s size or time divided by Gamut\'s on one thread on the same dataset, '
           f'on a linear axis from 0 to {limit} times; longer bars are cut and labeled with their ratio. Measured '
           'values are labeled. The benchmark page has the tables and the method.</desc>',
           style("    .heading { font-size: 13px; font-weight: 600; } .strong { font-weight: 600; }\n"
                 "    .small { font-size: 11px; } .value { font-size: 11px; font-variant-numeric: tabular-nums; }\n"
                 "    .grid { stroke-width: 1; } .base { stroke-width: 1.5; } .cut { stroke-width: 2; fill: none; }\n"),
           '<rect class="page" width="100%" height="100%"/>']
    for x, (name, result, kind) in zip((0, panel_width + gap), datasets):
        shape = result["shape"]
        out += [f'<rect class="{kind}" x="{x}" y="9" width="12" height="8" rx="1"/>',
                f'<text class="ink small" x="{x+20}" y="17">{name} · {shape["runs"]} runs · {shape["nodes"]} nodes</text>']
    out.append('<text class="soft small" x="0" y="40">Bars are relative to Gamut on one thread (the line at 1×) on the '
               'same dataset; labels are measured values. Shorter is smaller or faster.</text>')
    for panel, ((title, metric), shown) in enumerate(zip(panels, rows)):
        x = (panel % 2) * (panel_width + gap) + pad
        y = top + (band[0] if panel // 2 else 0)
        right = x - pad + panel_width - pad
        bottom = y + 30 + len(shown) * row
        out.append(f'<text class="ink heading" x="{x}" y="{y+16}">{title}</text>')
        for k in range(limit + 1):
            tx = x + span * k / limit
            for i in range(len(shown)):
                gy = y + 30 + i * row + 17
                out.append(f'<path class="{"base" if k == 1 else "grid"}" d="M{tx:.1f} {gy} V{gy + 2 * bar + bar_gap + 6}"/>')
            out.append(f'<text class="soft small" x="{tx:.1f}" y="{bottom+15}" text-anchor="middle">{k}{"×" if k else ""}</text>')
        for i, fmt in enumerate(shown):
            ty = y + 30 + i * row
            out.append(f'<text class="ink{" strong" if fmt.startswith("gamut") else ""}" x="{x}" y="{ty+14}">{NAMES[fmt]}</text>')
            for j, (_, result, kind) in enumerate(datasets):
                value = measured(result, fmt, metric)
                ratio = value / measured(result, "gamut", metric)
                length = max(span * min(ratio, limit) / limit, 1.5)
                by = ty + 20 + j * (bar + bar_gap)
                text = megabytes(value) if metric == "bytes" else seconds(value)
                out.append(f'<rect class="{kind}" x="{x}" y="{by}" width="{length:.1f}" height="{bar}" rx="1"/>')
                if ratio > limit:
                    cx = x + length - 10
                    out.append(f'<path class="cut" d="M{cx-2:.1f} {by+bar+1} L{cx+2:.1f} {by-1} M{cx+3:.1f} {by+bar+1} L{cx+7:.1f} {by-1}"/>')
                    text += f" · {ratio:.0f}×"
                out.append(f'<text class="ink value" x="{right}" y="{by+bar-1}" text-anchor="end">{text}</text>')
    out += [f'<text class="soft small" x="0" y="{height-44}">Measured on {" and ".join(sorted(days))} on an '
            f'{machine["cpu"]}, with Gamut built from source {built(machine)}; medians of five warm-cache '
            'reads.</text>',
            f'<text class="soft small" x="0" y="{height-26}">Each read opens and closes the file. Sizes include the '
            'run-table files kept beside Exodus II, CGNS and PhysicsNeMo-Mesh.</text>',
            f'<text class="soft small" x="0" y="{height-8}">PhysicsNeMo-Mesh stores triangles, not quadrilaterals, '
            'so every capsule bar is of the capsule split into triangles.</text>',
            '</svg>']
    return "\n".join(out) + "\n"


def machine_line(cases: list[tuple[str, str]]) -> str:
    """The machine and versions behind one section's results, which they
    share, and the commit and day each result was measured at."""
    results = [(name, label, load(name)["machine"]) for name, label in cases]

    def shared(m):
        return {k: v for k, v in m.items() if k not in ("source", "host_observation")}
    m = results[0][2]
    if any(shared(other) != shared(m) for _, _, other in results):
        raise SystemExit(f"{', '.join(name for name, _ in cases)} differ in machine or versions; "
                         "give each its own line")
    memory = f"{int(m['memory_bytes']) / 2**30:.0f} GB" if m.get("memory_bytes") else ""
    versions = ", ".join(f"{k} {v}" for k, v in m.get("packages", {}).items())
    one_day = len({MEASURED[name] for name, _ in cases}) == 1
    sources = [f"{other.get('source', 'an unrecorded commit')} ({label}"
               + ("" if one_day else f", {MEASURED[name]}") + ")" for name, label, other in results]
    built = ", ".join(sources[:-1]) + " and " + sources[-1] if len(sources) > 1 else sources[0]
    line = (f"{m.get('cpu', '')}, {memory}, {m.get('system', '')}; Python {m['python']}; {versions}; "
            f"Gamut built from {built}" + (f", all measured on {MEASURED[cases[0][0]]}." if one_day else "."))
    for _, label, other in results:
        if other.get("host_observation"):
            line += (f" For {label}, the processor, memory and core count were read on the same machine "
                     "after the run.")
    return line


def generated() -> tuple[dict[str, str], dict[str, str]]:
    capsule = load("capsule_incidence")
    airfrans = load("airfrans")
    native = load("capsule_native")
    triangulated = load("capsule_tri_native")
    xfoil = load("xfoil_native")
    figures = {
        "bench-study.svg": study_summary(triangulated, xfoil),
        "bench-summary.svg": summary_figure(capsule),
        "bench-size.svg": size_figure([("The capsule family", capsule), ("AirfRANS", airfrans)]),
        "bench-one-node.svg": read_figure(
            capsule, "one_node", "Time to read one node across every run of the capsule family, by format"),
        "bench-one-run.svg": read_figure(
            airfrans, "one_run", "Time to read one run's points and pressure from AirfRANS, by format"),
    }
    tables = {
        "capsule_native": table(native, ["one_run", "one_node", "region", "query"]),
        "capsule_tri_native": table(triangulated, ["one_run", "one_node", "region", "query"]),
        "xfoil_native": table(xfoil, ["one_run", "one_node", "region", "query"]),
        "machine_native": machine_line([("capsule_native", "the capsule family"),
                                        ("capsule_tri_native", "the triangulated capsule"),
                                        ("xfoil_native", "the airfoil sweep")]),
        "capsule": table(capsule, ["open", "one_run", "one_node", "region", "query"]),
        "airfrans": table(airfrans, ["open", "one_run", "query"]),
        "machine": machine_line([("capsule_incidence", "the capsule family"), ("airfrans", "AirfRANS")]),
    }
    return figures, tables


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()
    figures, tables = generated()
    with open(PAGE, encoding="utf-8") as fh:
        page = fh.read()
    new = page
    for name, text in tables.items():
        start = new.find(f"<!-- results: {name} -->\n")
        if start < 0:
            print(f"the page has no `<!-- results: {name} -->` marker")
            return 1
        start += len(f"<!-- results: {name} -->\n")
        end = new.find("<!-- end -->", start)        # this block's own end
        new = new[:start] + text + "\n" + new[end:]
    stale = [n for n, svg in figures.items()
             if not os.path.exists(os.path.join(ASSETS, n))
             or open(os.path.join(ASSETS, n), encoding="utf-8").read() != svg]
    if args.check:
        if new != page or stale:
            print("the benchmark page or figures differ from the results:", "page" if new != page
                  else "", *stale)
            return 1
        return 0
    with open(PAGE, "w", encoding="utf-8") as fh:
        fh.write(new)
    for name, svg in figures.items():
        with open(os.path.join(ASSETS, name), "w", encoding="utf-8") as fh:
            fh.write(svg)
    return 0


if __name__ == "__main__":
    sys.exit(main())
