"""Run from the repository root. Each binary stays alive across paired reads."""
import argparse
import csv
import hashlib
import itertools
import json
from pathlib import Path
import random
import statistics
import subprocess
import sys

BUILD = Path("build/small")
DATA = BUILD / "data"
RESULTS = Path(__file__).parent / "results"


def numeric_fixture(rows, cols, reverse=False):
    path = DATA / f"{rows}x{cols}{'_reversed' if reverse else ''}.csv"
    order = list(range(cols))
    if reverse:
        order.reverse()
    with path.open("w", newline="") as f:
        writer = csv.writer(f)
        writer.writerow([f"c{i}" for i in order])
        for start in range(1, cols * rows, cols):
            writer.writerow([start + i for i in order])
    return path


def mixed_fixture(rows):
    DATA.mkdir(parents=True, exist_ok=True)
    path = DATA / f"mixed{rows}.csv"
    with path.open("w", newline="") as f:
        writer = csv.writer(f)
        writer.writerow("id units rate price total active at day note balance".split())
        for i in range(1, rows + 1):
            writer.writerow([i, i + 10, f"{i}.25", f"-{i}.125", f"{i}e2",
                             "true" if i % 2 else "false", f"1970-01-01T00:00:{i % 60:02}.123Z",
                             f"1970-01-{i % 28 + 1:02}", f"row{i}", -i])
    return path


def fixtures(vector, mixed, large):
    DATA.mkdir(parents=True, exist_ok=True)
    if mixed:
        for rows in ((500000,) if large else (30, 3000, 9000)):
            yield mixed_fixture(rows)
        return
    yield numeric_fixture(100, 3)
    if vector:
        for rows in (1000, 20000, 40000):
            yield numeric_fixture(rows, 3)
        yield numeric_fixture(20000, 3, reverse=True)
        return
    yield numeric_fixture(10, 30)
    for profile, rows in [("quoted", 750), ("multiline", 3000), ("clean", 8400), ("quoted", 10800)]:
        path = DATA / f"{profile}{rows}.csv"
        subprocess.run([sys.executable, "benchmarks/scripts/generate_8col_dataset.py",
                        path, "--profile", profile, "--rows", str(rows), "--force"], check=True)
        yield path


def reference(path, bound, vector):
    raw = path.read_bytes()
    h = 14695981039346656037
    with path.open(newline="") as f:
        reader = csv.reader(f)
        header = next(reader)
        cols = len(header)
        if vector:
            order = [header.index(f"c{i}") for i in range(3)]
        for rows, row in enumerate(reader, 1):
            assert len(row) == cols
            if vector:
                row = [row[i] for i in order]
            for field in row[:3] if bound else row:
                for byte in field.encode() + b"\xff":
                    h = (h ^ byte) * 1099511628211 & ((1 << 64) - 1)
    return dict(rows=rows, fields=rows * (3 if bound else cols), hash=h, bytes=len(raw),
                sha256=hashlib.sha256(raw).hexdigest())


def request(proc, path, case, repeats):
    _, source, dialect, mode = case
    if any(c.isspace() for c in str(path)):
        raise ValueError("The benchmark protocol needs paths without whitespace.")
    print(path, source, dialect, mode, repeats, file=proc.stdin, flush=True)
    return list(map(int, proc.stdout.readline().split()))


def run(args, processes):
    paths = {p.stem: p for p in (args.input or fixtures(args.vector, args.mixed, args.large))}
    files = {name: reference(p, args.bound, args.vector) for name, p in paths.items()}
    large = args.input or args.large
    if not large:
        assert all(f["bytes"] < 1_000_000 for f in files.values())
    rng = random.Random(args.seed)
    modes = ["sync", "default"] if args.input else ["sync", "default", "four"]
    if args.bound:
        modes = ["bound"]
    inputs = ["vector", "vector_stream"] if args.vector else ["file", "stream"]
    if args.mixed:
        inputs = ["mixed", "mixed_stream"]
    if args.large:
        modes = ["sync", "four_large"]
    cases = list(itertools.product(files, inputs, ["known", "guess"], modes))
    samples = {}
    for case in cases:
        f = files[case[0]]
        checks = {}
        for label, proc in processes.items():
            rows, fields, digest, workers, chunks = request(proc, paths[case[0]], case, 0)
            assert (rows, fields, digest) == (f["rows"], f["fields"], f["hash"]), case
            checks[label] = [workers, chunks]
        samples[case] = dict(case=case, verified=checks, repeats=0, ns=[])
    order = {case: rng.randrange(2) for case in cases}
    for i in range(args.rounds + 1):
        rng.shuffle(cases)
        for case in cases:
            f = files[case[0]]
            record = samples[case]
            n = record["repeats"] or (1 if large else 12 if f["bytes"] < 10000 else 3)
            times = {}
            labels = list(processes)
            if (order[case] + i) % 2:
                labels.reverse()
            for label in labels:
                ns, rows, fields = request(processes[label], paths[case[0]], case, n)
                assert (rows, fields) == (n * f["rows"], n * f["fields"]), case
                times[label] = ns
            if i == 0:
                record["repeats"] = 1 if large else max(
                    2, min(500, round(args.ms * 1e6 * n / max(times.values()))))
            else:
                record["ns"].append(times)
    RESULTS.mkdir(exist_ok=True)
    out = dict(seed=args.seed, target_ms=args.ms, baseline=args.baseline,
               files=files, samples=list(samples.values()))
    (RESULTS / (args.name + ".json")).write_text(json.dumps(out, indent=2) + "\n", newline="\n")
    for case, record in samples.items():
        us = [statistics.median(t[label] for t in record["ns"]) / record["repeats"] / 1000
              for label in processes]
        print(*case, record["verified"]["base"], *(round(v, 1) for v in us))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("name")
    parser.add_argument("--baseline", default="base")
    output = parser.add_mutually_exclusive_group()
    output.add_argument("--bound", action="store_true", help="Bind the first three fields as string views")
    output.add_argument("--vector", action="store_true", help="Collect named integer triples into a vector")
    output.add_argument("--mixed", action="store_true", help="Collect records covering all scalar types")
    parser.add_argument("--large", action="store_true", help="Run the 500K-row mixed regression")
    parser.add_argument("candidates", nargs="*")
    parser.add_argument("--input", type=Path, nargs="+", help="Large files for default and synchronous reads")
    parser.add_argument("--rounds", type=int, default=10)
    parser.add_argument("--ms", type=float, default=8)
    parser.add_argument("--seed", type=int, default=376)
    args = parser.parse_args()
    if args.large and (not args.mixed or args.input):
        parser.error("--large requires --mixed and generates its own input")
    processes = {}
    try:
        for label in ["base", *args.candidates]:
            binary = args.baseline if label == "base" else label
            processes[label] = subprocess.Popen([BUILD / (binary + ".exe")], text=True,
                                               stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        run(args, processes)
    finally:
        for proc in processes.values():
            proc.stdin.close()
            proc.wait()
