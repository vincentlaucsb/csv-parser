"""Draw the 5.0.0 and 5.10.0 import comparisons using the archived paired runs."""
import csv
from pathlib import Path
from statistics import median
from zipfile import ZipFile

HERE = Path(__file__).resolve().parent
ASSETS = HERE.parents[2] / "docs/assets"
VERSIONS = ("base", "packed")


def compare(dataset, size):
    with ZipFile(HERE / "results/import-5.0-5.10.zip") as archive:
        rows = list(csv.DictReader(archive.read(dataset + "-paired.csv").decode().splitlines()))
    if len(rows) != 54:
        raise ValueError("Expected one warmup and eight measured pairs per worker count")
    for workers in (1, 4, 12):
        times = {v: [] for v in VERSIONS}
        peaks = {v: [] for v in VERSIONS}
        gains = []
        orders = []
        for n in range(9):
            pair = [r for r in rows if int(r["workers"]) == workers and int(r["round"]) == n]
            pair.sort(key=lambda r: r["version"])
            if ([r["version"] for r in pair] != list(VERSIONS)
                    or sorted(r["position"] for r in pair) != ["0", "1"]
                    or pair[0]["chunks"] != pair[1]["chunks"]
                    or (int(pair[0]["chunks"]) > 0) != (workers > 1)):
                raise ValueError(f"Invalid pair for {workers} workers in round {n}")
            if not n:
                continue
            for r in pair:
                times[r["version"]].append(float(r["seconds"]))
                peaks[r["version"]].append(float(r["peak_MiB"]))
            gains.append(100 * (times["base"][-1] / times["packed"][-1] - 1))
            orders.append(pair[0]["position"])
        if orders.count("0") != 4:
            raise ValueError("Unbalanced execution order")
        yield (workers, [median(size / 1e6 / t for t in times[v]) for v in VERSIONS],
               [median(peaks[v]) for v in VERSIONS], median(gains), sum(g > 0 for g in gains))


def render(dataset, title, detail, size):
    rows = list(compare(dataset, size))
    best = max(rows, key=lambda r: r[3])
    wins = sum(r[4] for r in rows)
    label = f"{title} · CSV Parser 5.0.0 vs 5.10.0"
    desc = " ".join(f"{n} worker(s), {a:.1f} to {b:.1f} MB/s, paired gain {g:.1f}%, "
                    f"peak working set {c:.1f} to {d:.1f} MiB."
                    for n, (a, b), (c, d), g, _ in rows)
    svg = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1000 530" width="1000" height="530" '
           f'role="img" aria-labelledby="title desc"><title id="title">{label}</title><desc id="desc">{desc}</desc>',
           """<style>
text {font-family:"Segoe UI",Arial,sans-serif; fill:#12263e; font-variant-numeric:tabular-nums}
.bold {font-weight:700} .muted {fill:#49607a} .accent {fill:#006552;font-weight:700}
.paper {fill:#fff} .rule {stroke:#dbe4ed} .old {fill:#8a9db2} .new {fill:#007b68}
@media (prefers-color-scheme:dark) {
  text {fill:#eff6ff} .muted {fill:#bdd0e2} .accent {fill:#66e3c2}
  .paper {fill:#0f1b2a} .rule {stroke:#344559} .old {fill:#8396b0} .new {fill:#33c5a5}
}
</style>
<rect class="paper" width="1000" height="530" rx="14"/>"""]

    def text(x, y, value, size=17, css="", anchor="start"):
        svg.append(f'<text x="{x}" y="{y}" font-size="{size}" class="{css}" text-anchor="{anchor}">{value}</text>')

    def bar(x, y, width, css):
        svg.append(f'<rect x="{x}" y="{y}" width="{width:.2f}" height="17" rx="3" class="{css}"/>')

    text(30, 32, "CSV PARSER    /    IMPORT PROFILING", 15, "accent")
    text(30, 74, title, 34, "bold")
    text(30, 103, detail, 18, "muted")
    text(970, 60, f"{best[3]:+.1f}%", 42, "accent", "end")
    text(970, 98, f"throughput with {best[0]} worker" + ("s" if best[0] != 1 else ""), 18, "muted", "end")
    bar(30, 128, 23, "old")
    text(62, 143, "v5.0.0", 18, "bold")
    bar(152, 128, 23, "new")
    text(184, 143, "v5.10.0", 18, "bold")
    text(970, 143, f"v5.10.0 won {wins} of 24 paired runs", 17, "bold", "end")

    for y in (164, 284, 367, 450):
        svg.append(f'<path d="M30 {y}H970" class="rule"/>')
    text(31, 197, "Workers", 18, "bold")
    text(140, 197, "Throughput", 19, "bold")
    text(259, 197, "MB/s · higher is better", 16, "muted")
    text(565, 197, "Gain", 18, "bold", "end")
    text(613, 197, "Peak working set", 19, "bold")
    text(970, 197, "MiB · lower is better", 16, "muted", "end")
    svg.append('<path d="M589 182V435" class="rule"/>')
    for i, (workers, rates, peaks, gain, _) in enumerate(rows):
        y = 221 + 83 * i
        text(67, y + 28, workers, 24, "bold", "middle")
        text(565, y + 27, f"{gain:+.1f}%", 20, "accent", "end")
        for x, values, key, width in ((140, rates, 1, 252), (613, peaks, 2, 280)):
            limit = max(max(r[key]) for r in rows)
            for j, (value, css) in enumerate(zip(values, ("old", "new"))):
                length = width * value / limit
                bar(x, y + 26 * j, length, css)
                text(round(x + length + 10), y + 14 + 26 * j, f"{value:,.1f}", 17, "muted" if not j else "bold")

    text(30, 481, "Medians of 8 runs per version and worker count. Gain is the median of paired throughput changes.", 16, "muted")
    text(30, 508, "Windows 11  ·  Core i5-12400  ·  MSVC 19.51  ·  C++23 Release  ·  AVX2  ·  mmap  ·  warm cache", 16, "muted")
    svg.append("</svg>")
    (ASSETS / f"import-{dataset}-5.0-5.10.svg").write_text("\n".join(svg) + "\n", encoding="utf-8", newline="\n")


if __name__ == "__main__":
    render("quoted", "Quoted CSV", "5 million rows  ·  8 columns  ·  431.8 MB  ·  generated data", 431_812_901)
    render("payroll", "California payroll", "246,497 rows  ·  28 columns  ·  73.6 MB  ·  2015 state payroll", 73_564_712)
