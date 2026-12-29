"""Run the document benchmark against existing files and retain verified samples."""
import argparse
import csv
import hashlib
import io
import json
import statistics
import subprocess
import tempfile
from pathlib import Path


def sample(executable, source, scratch):
    # Each run gets fresh destinations. Cleanup is outside the timers.
    with tempfile.TemporaryDirectory(dir=scratch) as temp:
        paths = [Path(temp) / name for name in ("sparse.csv", "projected.csv")]
        result = subprocess.run([executable, source, *paths], text=True,
                                stdout=subprocess.PIPE, check=True)
        row, = csv.DictReader(io.StringIO(result.stdout))
        return {k: int(v) if k == "rows" else float(v) for k, v in row.items()}


def measure(args, source):
    with source.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    for _ in range(args.warmups):
        sample(args.executable, source, args.scratch)
    runs = [sample(args.executable, source, args.scratch) for _ in range(args.runs)]
    counts = {run.pop("rows") for run in runs}
    if len(counts) != 1:
        raise ValueError("Row count changed between runs")
    rows, = counts
    medians = {k: statistics.median(run[k] for run in runs) for k in runs[0]}
    print(source.name, rows, medians, flush=True)
    return dict(file=source.name, bytes=source.stat().st_size, sha256=digest, rows=rows,
                median=medians, samples=runs)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("inputs", type=Path, nargs="+")
    parser.add_argument("--scratch", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--runs", type=int, default=3)
    parser.add_argument("--warmups", type=int, default=1)
    args = parser.parse_args()
    if args.runs < 1 or args.warmups < 0:
        parser.error("Expected positive runs and nonnegative warmups")
    if args.output.exists() and any(args.output.samefile(p) for p in args.inputs):
        parser.error("Output must differ from the input files")
    args.scratch.mkdir(parents=True, exist_ok=True)
    results = [measure(args, source) for source in args.inputs]
    args.output.parent.mkdir(parents=True, exist_ok=True)
    report = dict(warmups=args.warmups, runs=args.runs, inputs=results)
    args.output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
