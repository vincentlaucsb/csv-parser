"""Run all six orders of master, production and a short-copy trial."""
import argparse
import csv
import itertools
import json
from pathlib import Path
import subprocess

from paired import sha256


def measure(exe, path, task, workers, reference):
    info = json.loads(subprocess.check_output([exe, task, path, str(workers)]))
    stats = reference["stats"]
    subset = stats[1:2] if task == "single" else stats
    expected = [sum(s[i] for s in subset) for i in (2, 0)]
    passes = info["passes"]
    if (info["rows"] != reference["rows"] or info["seconds"] <= 0
            or (info["chunks"] > 0) != (workers > 1)
            or len(passes) != (1 if task == "single" else 5)
            or any(t <= 0 or counts != expected for t, *counts in passes)):
        raise ValueError(info)
    return [info["seconds"], info["rows"], info["chunks"], *expected, *[p[0] for p in passes]]


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    for name in ("master", "packed", "quoted", "payroll", "output"):
        cli.add_argument(name, type=Path)
    cli.add_argument("--short", type=Path)
    args = cli.parse_args()
    bins = {"M": args.master, "P": args.packed}
    if args.short:
        bins["Q"] = args.short
    orders = list(itertools.permutations(bins))
    with args.output.open("x", newline="") as stream:
        writer = csv.writer(stream, lineterminator="\n")
        writer.writerow("case task workers round position mode build rows chunks bytes empty t1 t2 t3 t4 t5".split())
        for case, path in (("quoted", args.quoted), ("payroll", args.payroll)):
            file = Path(__file__).resolve().parents[1] / "results" / (case + ".json")
            reference = json.loads(file.read_text())
            if sha256(path) != reference["sha256"]:
                raise ValueError(path)
            for i in range(7):
                counts = [1, 4, 12]
                shift = i % 3
                for w in counts[shift:] + counts[:shift]:
                    for task in (("single", "all") if i % 2 else ("all", "single")):
                        for pos, mode in enumerate(orders[(i - 1) % len(orders)], 1):
                            data = measure(bins[mode] / "access.exe", path, task, w, reference)
                            writer.writerow([case, task, w, i, pos, mode, *data, *([""] * (10 - len(data)))])
                            stream.flush()
                print(case, i, "verified", flush=True)


if __name__ == "__main__":
    main()
