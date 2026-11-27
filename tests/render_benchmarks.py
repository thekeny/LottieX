"""Render benchmark JSON to HTML charts and optionally capture PNGs with Chromium."""

import argparse
from html import escape
import json
import math
from pathlib import Path
from string import Template
import subprocess
import tempfile


SERVERS = ("lottiex", "nginx")
SCENARIOS = {"/asset.bin": "Static file", "/api/bench": "API proxy"}


def chart(template, title, subtitle, footer, groups, label, empty_max):
    max_value = max((value for _, _, values in groups for value in values if value is not None), default=0)
    quarter = (max_value * 1.12 or empty_max) / 4
    magnitude = 10 ** math.floor(math.log10(quarter))
    step = next(factor * magnitude for factor in (1, 2, 2.5, 5, 10) if factor * magnitude >= quarter)
    ceiling = 4 * step
    ticks = "\n".join(
        f'<div class="tick" style="--y:{index * 25}%">{escape(label(index * step))}</div>'
        for index in range(5)
    )

    columns = []
    for name, detail, values in groups:
        bars = []
        for server, value in zip(SERVERS, values, strict=True):
            height = (value or 0) * 100 / ceiling
            formatted = "—" if value is None else label(value)
            bars.append(
                f'<div class="bar {server}" style="--height:{height:.6f}%">'
                f'<span class="value">{escape(formatted)}</span></div>'
            )
        columns.append(
            f'<div class="group">{"".join(bars)}'
            f'<div class="label">{escape(name)}<span>{escape(detail)}</span></div></div>'
        )

    return template.substitute(
        title=escape(title), subtitle=escape(subtitle), footer=escape(footer), columns=len(groups),
        ticks=ticks, groups="\n".join(columns),
    )


def decimal(value, places):
    return f"{value:.{places}f}".rstrip("0").rstrip(".")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path)
    parser.add_argument("output", type=Path, help="directory for HTML charts")
    parser.add_argument("--chromium", help="path to Chromium or Chrome for PNG capture")
    parser.add_argument("--png-dir", type=Path, help="PNG directory (default: the HTML output directory)")
    args = parser.parse_args()
    if args.png_dir is not None and args.chromium is None:
        parser.error("--png-dir requires --chromium")

    report = json.loads(args.report.read_text(encoding="utf-8"))
    template = Template(Path(__file__).with_name("benchmark_chart.html").read_text(encoding="utf-8"))
    meta = report["metadata"]
    workload = meta["workload"]
    footer = f'{workload["http"]} · {workload["requests_per_client"]:,} requests per client per run'
    rows = {(row["path"], row["clients"], row["server"]): row for row in report["results"]}
    charts = (
        ("throughput", "Throughput", "Successful requests per second", "median_rps", lambda x: f"{x:,.0f}", 4),
        ("latency", "p95 latency", "Milliseconds per successful request", "median_p95_ms", lambda x: decimal(x, 3), 1),
        ("memory", "Memory", "Process tree PSS in MiB", "median_peak_pss_kib", lambda x: f"{x:.2f}", 4),
        ("errors", "Request errors", "Percentage of all requests", "error_rate_percent", lambda x: decimal(x, 5), 1),
    )

    args.output.mkdir(parents=True, exist_ok=True)
    png_dir = (args.png_dir or args.output).resolve()
    if args.chromium:
        png_dir.mkdir(parents=True, exist_ok=True)

    for filename, title, subtitle, metric, label, empty_max in charts:
        groups = []
        if filename == "memory":
            idle = [report["idle_pss"][server]["median_kib"] / 1024 for server in SERVERS]
            groups.append(("Idle", "", idle))

        for path, name in SCENARIOS.items():
            for clients in workload["clients"]:
                values = [rows[path, clients, server][metric] for server in SERVERS]
                if filename == "memory":
                    values = [value / 1024 if value is not None else None for value in values]
                detail = "1 client" if clients == 1 else f"{clients} clients"
                groups.append((name, detail, values))

        aggregation = "all runs" if filename == "errors" else f'median of {workload["runs"]} runs'
        html = chart(template, title, subtitle, f"{footer} · {aggregation}", groups, label, empty_max)
        path = args.output / f"{filename}.html"
        path.write_text(html, encoding="utf-8")

        if args.chromium:
            png = png_dir / f"{filename}.png"
            with tempfile.TemporaryDirectory() as profile:
                subprocess.run([
                    args.chromium, "--headless", "--hide-scrollbars", "--no-first-run",
                    "--disable-background-networking", "--force-device-scale-factor=2",
                    "--window-size=880,432", f"--user-data-dir={profile}",
                    f"--screenshot={png}", path.resolve().as_uri(),
                ], check=True, timeout=30, stdout=subprocess.DEVNULL)


if __name__ == "__main__":
    main()
