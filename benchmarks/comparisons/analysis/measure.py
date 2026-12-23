"""Measure import profiling and two-column frequencies against a Python reference."""
import argparse
from collections import Counter
import csv
import hashlib
import json
from pathlib import Path
import subprocess


def reference(path, dataset):
    # A one-to-one Latin-1 mapping counts bytes even for non-UTF-8 inputs.
    with path.open(encoding="latin1", newline="") as stream:
        reader = csv.reader(stream, strict=True)
        header = next(reader)
        first, second = (("Entity Name", "Position") if dataset == "payroll"
                         else ("state", "quantity"))
        left, right = header.index(first), header.index(second)
        text, other = Counter(), Counter()
        columns = [[0, 0, 0] for _ in header]
        rows = longest = 0
        for row in reader:
            if len(row) != len(header):
                raise ValueError(f"Record {rows + 1} has the wrong width")
            rows += 1
            length = 0
            for stats, value in zip(columns, row):
                size = len(value)
                stats[0] += size == 0
                if size > stats[1]:
                    stats[1] = size
                stats[2] += size
                length += size
            longest = max(longest, length)
            text[row[left]] += 1
            other[int(row[right]) if dataset == "quoted" else row[right]] += 1
    profile = [f"{rows}\t{len(header)}\t{longest}"]
    profile.extend("\t".join(map(str, c)) for c in columns)
    counts = [f"{rows}\t0\t0"]
    for label, table in (("a", text), ("b" if dataset == "payroll" else "n", other)):
        for key, value in sorted(table.items()):
            encoded = key.encode("latin1").hex() if isinstance(key, str) else str(key)
            counts.append(f"{label}\t{encoded}\t{value}")
    return ({"rows": rows, "columns": header, "stats": columns, "max_record_bytes": longest,
             "distinct_keys": [len(text), len(other)]}, {"profile": profile, dataset: counts})


def supports(engine, task):
    # Strasser requires a fixed width. Only profiles use the row callback.
    if task == "profile":
        return engine != "strasser"
    return not engine.startswith("callback")


def run(exe, engine, task, path, expected):
    result = subprocess.run([exe, "--analyze", engine, task, path], check=True,
                            stdout=subprocess.PIPE, text=True, encoding="ascii")
    timing, *lines = result.stdout.splitlines()
    if lines != expected:
        raise ValueError(f"{engine} {task} disagrees with the reference")
    seconds, chunks = timing.split("\t")
    if (int(chunks) > 0) != (engine in ("cpp4", "cpp12", "callback4", "callback12")):
        raise ValueError(f"Unexpected speculation for {engine}")
    return {"engine": engine, "seconds": float(seconds), "chunks": int(chunks)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path)
    parser.add_argument("dataset", choices=["quoted", "payroll"])
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--engines", nargs="+", default=[
        "cpp1", "rust", "cpp4", "callback1", "cpp12", "glaze", "callback4", "zsv", "callback12", "strasser"])
    args = parser.parse_args()
    report, expected = reference(args.input, args.dataset)
    with args.input.open("rb") as stream:
        report["sha256"] = hashlib.file_digest(stream, "sha256").hexdigest()
    report.update(dataset=args.dataset, input_bytes=args.input.stat().st_size, samples=[])
    for task, lines in expected.items():
        report[task + "_sha256"] = hashlib.sha256(("\n".join(lines) + "\n").encode()).hexdigest()
        engines = [e for e in args.engines if supports(e, task)]
        for index, offset in enumerate([0, 0, 0, len(engines) // 2, len(engines) // 2]):
            order = engines[offset:] + engines[:offset]
            for engine in (reversed(order) if index in (2, 4) else order):
                sample = run(args.exe, engine, task, args.input, lines)
                print(task, index, engine, round(sample["seconds"], 4), flush=True)
                report["samples"].append({"task": task, "round": index, **sample})
                args.output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
