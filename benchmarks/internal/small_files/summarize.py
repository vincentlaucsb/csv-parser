"""Summarize paired small-file runs, including any changes of direction."""
import json
from pathlib import Path
from statistics import median
import sys

RESULTS = Path(__file__).parent / "results"


def summarize(label):
    rerun = "repeat" if label == "combined" else label + "_repeat"
    paths = [RESULTS / (name + ".json") for name in (label, rerun)]
    runs = [json.loads(path.read_text()) for path in paths if path.exists()]
    label, = set(runs[0]["samples"][0]["verified"]) - {"base"}
    assert runs and all(r["files"] == runs[0]["files"] for r in runs)
    for group in zip(*(r["samples"] for r in runs), strict=True):
        case = group[0]["case"]
        assert all(record["case"] == case for record in group)
        samples = [(t, record["repeats"]) for record in group for t in record["ns"]]

        def latency(key):
            return median(t[key] / n / 1000 for t, n in samples)

        def change(t):
            return 100 * (t["base"] / t[label] - 1)

        by_order = [median(change(t) for t in record["ns"] if next(iter(t)) == first)
                    for record in group for first in ("base", label)]
        uncertain = min(by_order) <= 0 <= max(by_order)
        yield (*case, latency("base"), latency(label),
               median(change(t) for t, n in samples), uncertain)


if __name__ == "__main__":
    for label in sys.argv[1:]:
        print(label, "fixture source dialect mode base_us candidate_us gain%")
        for row in summarize(label):
            print(*row[:4], *(f"{v:.1f}" for v in row[4:7]), "*" if row[7] else "")
