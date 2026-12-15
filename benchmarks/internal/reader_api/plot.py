"""Render the streaming API guide from the archived Windows timings."""
import ast
import csv
from collections import defaultdict
from pathlib import Path
from statistics import median
from zipfile import ZipFile

HERE = Path(__file__).resolve().parent
ASSETS = HERE.parents[2] / "docs/assets"
INPUT_MB = 431.812901
APIS = {"locals": ("Bound locals", "#3576ce"),
        "record": ("Reused struct", "#098477"),
        "row": ("CSVRow", "#cc651a")}
WORKERS = (1, 4, 12)


def load_samples():
    samples = defaultdict(list)
    with ZipFile(HERE / "desktop.zip") as archive:
        for name, log in (("previous/runs.csv", "previous/run.log"),
                          ("runs.csv", "run.log"), ("repeat.csv", "repeat.log")):
            reference = ast.literal_eval(archive.read(log).decode().splitlines()[0])
            rows = csv.DictReader(archive.read(name).decode().splitlines())
            fields = rows.fieldnames[rows.fieldnames.index("rows"):]
            for row in rows:
                task = row["task"]
                workers = int(row["workers"])
                seconds = float(row["seconds"])
                totals = [int(row[field]) for field in fields]
                if (totals != reference[task] or totals[0] != 5_000_000
                        or (int(row["chunks"]) > 0) != (workers > 1) or seconds <= 0):
                    raise ValueError(f"Invalid sample in {name}: {row}")
                if row["round"] != "0" and task != "control":
                    key = (row.get("text", "") + task, workers, row["api"])
                    samples[key].append(seconds)
    return samples


def chart(samples, name, title, panels, limit):
    svg = [f"""<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 920 410" role="img" aria-labelledby="title desc">
<title id="title">{title}</title>
<desc id="desc">Median input MB/s by parser worker count. Higher is faster. Both panels start at zero and end at {limit} MB/s.</desc>
<style>
text {{ font: 16px 'Segoe UI', sans-serif; fill: #1b3048; font-variant-numeric: tabular-nums }}
.heading {{ font-size: 21px; font-weight: 650 }}
.label {{ font-weight: 600 }}
.note {{ font-size: 14px; fill: #506478 }}
.panel {{ fill: #f4f7fb }}
.track {{ fill: #dde6ef }}
@media (prefers-color-scheme: dark) {{
  text {{ fill: #ecf3fb }} .note {{ fill: #c1d0e0 }}
  .panel {{ fill: #172333 }} .track {{ fill: #303f52 }}
}}
</style>
<rect class="panel" width="920" height="410" rx="12"/>"""]

    def text(x, y, value, style="label", anchor="start"):
        svg.append(f'<text x="{x}" y="{y}" class="{style}" text-anchor="{anchor}">{value}</text>')

    text(22, 34, title, "heading")
    text(898, 33, "Input MB/s  ·  Higher is faster", "note", "end")
    text(22, 73, "Workers")
    text(107, 73, "Read API")
    for group, workers in enumerate(WORKERS):
        y = 106 + group * 94
        text(51, y + 27, workers, "heading", "middle")
        for i, (label, _) in enumerate(APIS.values()):
            text(107, y + i * 27, label, "api")

    for x, (task, heading) in zip((246, 586), panels):
        text(x, 73, heading)
        for group, workers in enumerate(WORKERS):
            for i, (api, (_, color)) in enumerate(APIS.items()):
                times = samples[task, workers, api]
                if len(times) != (12 if task.startswith("string") else 6):
                    raise ValueError(f"Unexpected sample count for {task}, {workers}, {api}")
                rate = INPUT_MB / median(times)
                if not 0 < rate <= limit:
                    raise ValueError(f"Rate outside chart scale: {rate}")
                y = 106 + group * 94 + i * 27
                svg.append(f'<rect class="track" x="{x}" y="{y-13}" width="237" height="15" rx="3"/>')
                svg.append(f'<rect fill="{color}" x="{x}" y="{y-13}" width="{237*rate/limit:.2f}" height="15" rx="3"/>')
                text(x + 310, y, f"{rate:,.1f}", anchor="end")

    text(22, 392, "5 million quoted records  ·  Warm cache  ·  Core i5-12400  ·  WD40EZAZ HDD  ·  Windows 11  ·  MSVC 19.51 AVX2", "note")
    svg.append("</svg>")
    (ASSETS / f"reader-{name}.svg").write_text("\n".join(svg) + "\n", encoding="utf-8", newline="\n")


if __name__ == "__main__":
    data = load_samples()
    chart(data, "numeric", "Reading selected columns",
          [("id", "Integer ID"), ("mixed", "Note, quantity and amount")], 1400)
    chart(data, "views", "Reading borrowed text",
          [("viewthree", "Three string views"), ("viewsix", "Six string views")], 1100)
    chart(data, "strings", "Copying text into owning strings",
          [("stringthree", "Three strings"), ("stringsix", "Six strings")], 1100)
