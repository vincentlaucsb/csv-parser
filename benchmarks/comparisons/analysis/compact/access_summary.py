"""Summarize validated access.py runs in milliseconds and paired throughput ratios."""
import csv
from statistics import median
import sys


def samples(file):
    groups = {}
    for sample in csv.DictReader(file):
        index = int(sample["round"])
        if not index:
            continue
        key = sample["case"], int(sample["workers"]), sample["task"]
        group = groups.setdefault(key, {}).setdefault(index, {})
        mode = sample["mode"]
        if mode in group:
            raise ValueError("Duplicate run")
        group[mode] = sample
    return groups


def times(run):
    build = float(run["build"])
    first = float(run["t1"])
    if run["task"] == "single":
        return {"Build + column": build + first, "Column only": first}
    full = sum(float(run[f"t{i}"]) for i in range(1, 6))
    return {"Build": build, "Build + full": build + first, "Build + five": build + full,
            "Full only": first, "Five only": full}


def compare(groups, baseline, candidate):
    print(f"### {candidate} vs {baseline}\n")
    print(f"| Data | Workers | Work | {baseline} ms | {candidate} ms | Gain | Wins | {baseline} first | {candidate} first |")
    print("|---|---:|---|---:|---:|---:|---:|---:|---:|")
    for case in ("quoted", "payroll"):
        for workers in (1, 4, 12):
            results = {}
            for task in ("all", "single"):
                rounds = groups[case, workers, task]
                if set(rounds) != set(range(1, 7)):
                    raise ValueError("Incomplete rounds")
                for group in rounds.values():
                    a, b = group[baseline], group[candidate]
                    after = int(a["position"]) > int(b["position"])
                    for name, t in times(a).items():
                        u = times(b)[name]
                        results.setdefault(name, []).append((t, u, after, 100 * (t / u - 1)))
            for name in ("Build", "Build + column", "Build + full", "Build + five",
                         "Column only", "Full only", "Five only"):
                data = results[name]
                first = [r for t, u, after, r in data if not after]
                second = [r for t, u, after, r in data if after]
                if len(first) != len(second):
                    raise ValueError("Unequal orders")
                a, b, _, gains = zip(*data)
                wins = sum(g > 0 for g in gains)
                print(f"| {case} | {workers} | {name} | {median(a)*1000:.1f} | {median(b)*1000:.1f} "
                      f"| {median(gains):+.1f}% | {wins}/6 | {median(first):+.1f}% | {median(second):+.1f}% |")
    print()


if __name__ == "__main__":
    with open(sys.argv[1], newline="") as stream:
        groups = samples(stream)
    compare(groups, "M", "P")
    if "Q" in groups["quoted", 1, "all"][1]:
        compare(groups, "P", "Q")
