import argparse
import csv
import json
import math
import statistics
import struct
import subprocess
from pathlib import Path


PROFILES = ("clean", "quoted", "multiline")
FNV_OFFSET = 14695981039346656037
FNV_PRIME = 1099511628211
UINT64_MASK = (1 << 64) - 1
CPP_DEFAULT_CHUNK_BYTES = 10_000_000
SAMPLE_FIELDS = (
    "dataset", "workload", "engine", "workers", "run", "order", "bytes",
    "seconds", "gb_per_second", "rows", "min", "max", "sum", "checksum", "chunks",
)


def positive_int(value):
    number = int(value)
    if number <= 0:
        raise argparse.ArgumentTypeError("must be greater than zero")
    return number


def reference_results(path, generated_rows=None):
    """Compute expected results with Python's CSV reader before any timing."""
    rows = total = 0
    minimum = maximum = None
    checksum = FNV_OFFSET
    with path.open(encoding="utf-8-sig", newline="") as handle:
        for rows, row in enumerate(csv.DictReader(handle), 1):
            identifier = int(row["id"])
            total += identifier
            minimum = identifier if minimum is None else min(minimum, identifier)
            maximum = identifier if maximum is None else max(maximum, identifier)
            if generated_rows is None:
                continue

            if identifier != rows:
                raise ValueError(f"{path}: expected ID {rows}, got {identifier}")
            note = row["note"].encode("utf-8")
            payload = struct.pack("<Q", len(note)) + note
            payload += struct.pack("<qd", int(row["quantity"]), float(row["amount"]))
            for byte in payload:
                checksum = ((checksum ^ byte) * FNV_PRIME) & UINT64_MASK

    if not rows:
        raise ValueError(f"{path}: no data rows")
    if generated_rows is not None and rows != generated_rows:
        raise ValueError(f"{path}: expected {generated_rows} rows, got {rows}")
    return {"rows": rows, "min": minimum, "max": maximum, "sum": total}, {
        "rows": rows, "checksum": checksum,
    }


def run_sample(case, workload, path, size, expected):
    engine, executable, workers = case
    if engine in ("cpp", "rust"):
        mode = "collect-vector" if engine == "cpp" and workload == "collect" else workload
        command = [executable, mode, path, str(workers)]
    else:
        command = [executable, "--vehicle-id", f"arrow{workers}" if engine == "arrow" else engine, path]
    result = subprocess.run(command, capture_output=True, text=True)
    context = f"{engine} {workload} {path.name} ({workers} workers)"
    if result.returncode:
        raise ValueError(f"{context}: exited {result.returncode}: {result.stderr.strip()}")
    try:
        sample = json.loads(result.stdout)
    except ValueError as error:
        raise ValueError(f"{context}: invalid JSON: {result.stdout.strip()!r}") from error
    if not isinstance(sample, dict):
        raise ValueError(f"{context}: expected a JSON object")
    seconds = sample.get("seconds")
    if type(seconds) not in (int, float) or not math.isfinite(seconds) or seconds <= 0:
        raise ValueError(f"{context}: invalid elapsed seconds: {seconds!r}")
    for field, value in expected.items():
        actual = sample.get(field)
        if type(actual) is not int or actual != value:
            raise ValueError(f"{context}: expected {field}={value}, got {actual!r}")
    chunks = None
    if engine == "cpp":
        chunks = sample.get("chunks")
        if type(chunks) is not int or chunks < 0:
            raise ValueError(f"{context}: invalid speculative chunk count: {chunks!r}")
        if workers == 1 and chunks != 0:
            raise ValueError(f"{context}: expected zero speculative chunks, got {chunks}")
        if workers > 1 and size > CPP_DEFAULT_CHUNK_BYTES and chunks == 0:
            raise ValueError(f"{context}: expected at least one speculative chunk")
    return seconds, chunks


def measure(dataset, workload, path, expected, cases, runs):
    size = path.stat().st_size
    for case in cases:
        run_sample(case, workload, path, size, expected)

    for run in range(runs):
        # Pair each rotated order with its reverse to balance early and late positions.
        offset = (run // 2) % len(cases)
        ordered_cases = cases[offset:] + cases[:offset]
        if run % 2:
            ordered_cases.reverse()
        for order, case in enumerate(ordered_cases, 1):
            engine, executable, workers = case
            seconds, chunks = run_sample(case, workload, path, size, expected)
            throughput = (size / 1_000_000_000) / seconds
            if not math.isfinite(throughput):
                raise ValueError(f"{executable.name}: invalid throughput for {path}")
            yield dict(
                dataset=dataset, workload=workload, engine=engine, workers=workers,
                run=run + 1, order=order, bytes=size, seconds=seconds,
                gb_per_second=throughput, chunks=chunks, **expected,
            )


def parse_args():
    parser = argparse.ArgumentParser(description="Compare CSV readers on ID aggregation and owned collections.")
    parser.add_argument("--cpp", required=True, type=Path, help="C++ benchmark executable")
    parser.add_argument("--rust", required=True, type=Path, help="Rust benchmark executable")
    parser.add_argument("--vehicles", required=True, type=Path, help="Path to vehicles.csv")
    parser.add_argument("--data-dir", type=Path, help="Generated datasets directory")
    parser.add_argument("--vehicles-only", action="store_true", help="Measure only ID aggregation on vehicles.csv")
    parser.add_argument("--vehicle-peers", type=Path, help="csv_parser_multi_pass_bench executable for additional readers")
    parser.add_argument("--vehicle-engines", nargs="+", choices=("glaze", "rapidcsv", "zsv", "strasser", "arrow"),
                        help="Additional readers built into --vehicle-peers")
    parser.add_argument("--rows", default=2_500_000, type=positive_int, help="Rows per generated fixture")
    parser.add_argument("--runs", default=8, type=positive_int, help="Measured runs per configuration")
    parser.add_argument("--workers", default=[1, 4, 12], nargs="+", type=positive_int,
                        help="C++ worker counts (Rust always uses one worker)")
    parser.add_argument("--output", required=True, type=Path, help="Raw samples CSV destination")
    args = parser.parse_args()
    if len(set(args.workers)) != len(args.workers):
        parser.error("--workers must contain distinct counts")
    if not args.vehicles_only and args.data_dir is None:
        parser.error("--data-dir is required unless --vehicles-only is set")
    if bool(args.vehicle_peers) != bool(args.vehicle_engines):
        parser.error("supply --vehicle-peers and --vehicle-engines together")
    if args.vehicle_engines and len(set(args.vehicle_engines)) != len(args.vehicle_engines):
        parser.error("--vehicle-engines must contain distinct names")
    return args


def print_summary(samples, cases):
    size_gb = samples[0]["bytes"] / 1_000_000_000
    for engine, _, workers in cases:
        seconds = statistics.median(
            sample["seconds"] for sample in samples
            if sample["engine"] == engine and sample["workers"] == workers
        )
        print(f"  {engine}, workers={workers}: {seconds:.6f} s median, {size_gb / seconds:.3f} GB/s")


def compare(args):
    cases = [("cpp", args.cpp.resolve(), workers) for workers in args.workers]
    cases.append(("rust", args.rust.resolve(), 1))
    vehicle_cases = cases + [
        (engine, args.vehicle_peers.resolve(), count)
        for engine in (args.vehicle_engines or ())
        for count in (args.workers if engine == "arrow" else [1])
    ]
    profiles = () if args.vehicles_only else PROFILES
    generated = [
        (profile, args.data_dir / f"bench_8col_{profile}_{args.rows}_rows_standard.csv")
        for profile in profiles
    ]
    inputs = {case[1] for case in vehicle_cases} | {args.vehicles} | {path for _, path in generated}
    for path in inputs:
        if not path.is_file():
            raise ValueError(f"file not found: {path}")
        if path.resolve() == args.output.resolve():
            raise ValueError(f"output would overwrite an input: {path}")

    vehicles_id, _ = reference_results(args.vehicles)
    workloads = [("vehicles", "id", args.vehicles, vehicles_id)]
    for profile, path in generated:
        id_result, collect_result = reference_results(path, args.rows)
        workloads.extend([(profile, "id", path, id_result), (profile, "collect", path, collect_result)])

    samples = []
    for dataset, workload, path, expected in workloads:
        print(f"Measuring {dataset} {workload}", flush=True)
        readers = vehicle_cases if dataset == "vehicles" else cases
        workload_samples = list(measure(dataset, workload, path, expected, readers, args.runs))
        print_summary(workload_samples, readers)
        samples.extend(workload_samples)

    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("w", encoding="utf-8", newline="") as handle:
        writer = csv.DictWriter(handle, SAMPLE_FIELDS, lineterminator="\n")
        writer.writeheader()
        writer.writerows(samples)
    print(f"Wrote {len(samples)} validated samples to {args.output}")


def main():
    try:
        compare(parse_args())
    except (OSError, ValueError, KeyError, TypeError, OverflowError, csv.Error, struct.error) as error:
        raise SystemExit(str(error)) from None


if __name__ == "__main__":
    main()
