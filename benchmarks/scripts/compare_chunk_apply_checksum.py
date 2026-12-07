"""Compare CSV checksum read paths in shuffled rounds with isolated process peaks."""

import argparse
import json
import os
from pathlib import Path
import platform
import random
import statistics
import subprocess
import sys

from measure_checksum_memory import (
    MEASUREMENT_METHODS, ORDER_SEED, check_result, read_counter, read_sample, run_case_report,
)


CASES = {
    "row": "BM_csv_parser_checksum_row_ahead_8col",
    "chunk_row_major": "BM_csv_parser_checksum_chunk_row_major_8col",
    "chunk_direct": "BM_csv_parser_checksum_chunk_direct_8col",
    "chunk_columns": "BM_csv_parser_checksum_chunk_columns_8col",
    "chunk_columns_default": "BM_csv_parser_checksum_chunk_columns_default_8col",
}


def configurations(worker_counts, ordered_chunks):
    for workers in worker_counts:
        methods = ["row", *ordered_chunks]
        if workers > 1:
            methods.append("chunk_columns")
        if workers == 12:
            methods.append("chunk_columns_default")
        for method in methods:
            for ahead in range(1 if workers == 1 else 2):
                yield method, workers, ahead


def parse_args():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path, help="Google Benchmark executable")
    parser.add_argument("oracle", type=Path, help="Independent rust-csv-bench executable")
    parser.add_argument("fixture", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--expected-rows", required=True, type=int)
    parser.add_argument("--expected-row-checksum", type=lambda value: int(value, 0))
    parser.add_argument("--runs", type=int, default=5)
    parser.add_argument("--workers", type=int, nargs="+", choices=[1, 4, 8, 12], default=[1, 4, 12])
    parser.add_argument("--ordered-chunk", choices=["direct", "row_major", "both"], default="both")
    parser.add_argument("--machine", help="Hardware and power scheme description")
    parser.add_argument("--build", help="Compiler and build flags description")
    args = parser.parse_args()
    if args.runs < 1 or args.expected_rows < 0:
        parser.error("Expected a positive run count and a nonnegative row count")
    if sys.platform not in MEASUREMENT_METHODS:
        parser.error(f"Peak resident size accounting is unavailable on {sys.platform}")
    return args


def run_configuration(binary, fixture, config, expected):
    method, workers, ahead = config
    case = f"{CASES[method]}/{workers}/{ahead}/real_time"
    report, peak = run_case_report(binary, fixture, case)
    rows, checksum, elapsed = read_sample(report)
    check_result(case, (rows, checksum), expected[method])

    counters = {
        name: read_counter(report, name, 2**32 - 1)
        for name in (
            "checksum_hi", "checksum_lo", "parser_workers", "executor_workers_configured",
            "executor_workers_effective", "executor_background_threads",
            "read_ahead_requested", "read_ahead_effective",
        )
    }
    if (counters["parser_workers"], counters["read_ahead_requested"],
            counters["read_ahead_effective"]) != (workers, ahead, int(ahead and workers > 1)):
        raise ValueError(f"{case}: unexpected parser workers or read-ahead settings")
    return {
        "case": case, "method": method, "rows": rows, "elapsed_seconds": elapsed,
        "peak_resident_bytes": peak, **counters,
    }


def measurement_summary(rounds, fixture_bytes):
    by_case = {}
    by_config = {}
    for samples in rounds:
        for sample in samples:
            case = sample["case"]
            by_case.setdefault(case, []).append(sample)
            by_config[sample["method"], sample["parser_workers"], sample["read_ahead_requested"]] = case

    def elapsed(case):
        return [sample["elapsed_seconds"] for sample in by_case[case]]

    summaries = {}
    for (method, workers, ahead), case in by_config.items():
        times = elapsed(case)
        peaks = [sample["peak_resident_bytes"] for sample in by_case[case]]
        median_seconds = statistics.median(times)
        summaries[case] = {
            "median_seconds": median_seconds,
            "min_seconds": min(times),
            "max_seconds": max(times),
            "median_input_gb_per_second": fixture_bytes / median_seconds / 1e9,
            "median_peak_mib": statistics.median(peaks) / 2**20,
            "min_peak_mib": min(peaks) / 2**20,
            "max_peak_mib": max(peaks) / 2**20,
        }
        if ahead:
            baseline = elapsed(by_config[method, workers, 0])
            summaries[case]["faster_rounds_than_read_ahead_off"] = sum(
                enabled < disabled for enabled, disabled in zip(times, baseline)
            )
    return dict(sorted(summaries.items()))


def measure_rounds(binary, fixture, configs, expected, runs):
    rng = random.Random(ORDER_SEED)
    round_samples = []
    for number in range(runs + 1):
        order = configs.copy()
        rng.shuffle(order)
        stage = f"Round {number}/{runs}" if number else "Warmup"
        samples = []
        for config in order:
            sample = run_configuration(binary, fixture, config, expected)
            samples.append(sample)
            print(f"{stage} {sample['case']}: {sample['elapsed_seconds']:.3f} s", flush=True)
        round_samples.append(samples)
    return round_samples[0], round_samples[1:]


def main():
    args = parse_args()
    binary = args.binary.resolve()
    oracle = args.oracle.resolve()
    fixture = args.fixture.resolve()
    fixture_bytes = fixture.stat().st_size
    os.environ["CSV_BENCH_CHUNK_CHECKSUM"] = "1"

    independent = subprocess.check_output([str(oracle), "checksum-fields", str(fixture), "1"])
    oracle_result = json.loads(independent)
    rows = oracle_result["rows"]
    row_checksum = int(oracle_result["row_checksum"], 0)
    column_checksum = int(oracle_result["column_checksum"], 0)
    check_result("rust-csv oracle", (rows, row_checksum), (
        args.expected_rows,
        row_checksum if args.expected_row_checksum is None else args.expected_row_checksum,
    ))
    expected = {
        method: (rows, column_checksum if "columns" in method else row_checksum)
        for method in CASES
    }
    print(f"Verified oracle for {fixture.name}: {oracle_result}", flush=True)

    ordered_chunks = (
        ["chunk_row_major", "chunk_direct"] if args.ordered_chunk == "both" else
        [f"chunk_{args.ordered_chunk}"]
    )
    configs = list(configurations(sorted(set(args.workers)), ordered_chunks))
    warmup, rounds = measure_rounds(binary, fixture, configs, expected, args.runs)

    payload = {
        "system": platform.platform(),
        "machine": args.machine,
        "build": args.build,
        "timing": "Google Benchmark real time, one complete iteration per fresh process",
        "measurement": MEASUREMENT_METHODS[sys.platform],
        "counter_notes": {
            "read_ahead_effective": "Eligibility from the setting and worker count",
            "executor_workers_effective": "Callback concurrency limit for eight column tasks",
        },
        "order_seed": ORDER_SEED,
        "binary": args.binary.as_posix(),
        "oracle": args.oracle.as_posix(),
        "oracle_result": oracle_result,
        "fixture": args.fixture.as_posix(),
        "fixture_bytes": fixture_bytes,
        "warmup": warmup,
        "rounds": rounds,
        "summary": measurement_summary(rounds, fixture_bytes),
    }
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8", newline="\n")


if __name__ == "__main__":
    try:
        main()
    except (KeyError, OSError, RuntimeError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(str(error))
