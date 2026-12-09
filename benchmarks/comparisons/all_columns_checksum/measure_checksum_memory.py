"""Measure elapsed time and whole-process peak resident memory for isolated checksum benchmarks."""

import argparse
import json
from pathlib import Path
import platform
import random
import re
import statistics
import subprocess
import sys


# Both checksum runners use the same peak-memory accounting and sample validation.
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "shared"))
from checksum_measurement import MEASUREMENT_METHODS, ORDER_SEED, check_result, read_sample, run_case_report


def select_cases(binary, fixture, exact_cases, case_filter):
    command = [str(binary), "--benchmark_list_tests=true", "--benchmark_filter=checksum_all_8col",
               str(fixture)]
    listing = subprocess.run(command, capture_output=True, text=True)
    if listing.returncode:
        raise RuntimeError(
            f"Benchmark discovery exited with status {listing.returncode}: {listing.stderr.strip()}"
        )
    available = [line.strip() for line in listing.stdout.splitlines() if line.strip()]
    if any("checksum_all_8col" not in case for case in available):
        raise ValueError("Benchmark discovery returned an unexpected case name")
    cases = list(dict.fromkeys(case for case in (exact_cases or available) if case_filter.search(case)))
    if not cases:
        raise ValueError("No benchmark cases selected")
    unknown = [case for case in cases if case not in available]
    if unknown:
        raise ValueError(f"Benchmark cases unavailable in {binary}: {', '.join(unknown)}")
    return cases


def run_case(binary, fixture, case):
    report, peak = run_case_report(binary, fixture, case)
    rows, checksum, elapsed = read_sample(report)
    return rows, checksum, elapsed, peak


def parse_args(argv):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path, help="Google Benchmark executable")
    parser.add_argument("fixture", type=Path, help="Input CSV")
    parser.add_argument("output", type=Path, help="Output JSON file")
    parser.add_argument("--runs", type=int, default=3, help="Shuffled rounds with one fresh process per case (default: 3)")
    parser.add_argument("--case", action="append", help="Exact case name. Repeat to select multiple.")
    parser.add_argument("--case-filter", help=(
        "Regex applied to the selected names. For multiline CSV, exclude fast-cpp-csv-parser "
        "with '^(?!BM_strasser_)'."
    ))
    parser.add_argument("--expected-rows", type=int)
    parser.add_argument("--expected-checksum", type=lambda value: int(value, 0), metavar="0xHEX")
    args = parser.parse_args(argv)

    if sys.platform not in MEASUREMENT_METHODS:
        parser.error(f"Peak resident size accounting is unavailable on {sys.platform}")
    if args.runs < 1:
        parser.error("--runs must be positive")
    if (args.expected_rows is None) != (args.expected_checksum is None):
        parser.error("--expected-rows and --expected-checksum must be specified together")
    try:
        args.case_filter = re.compile(args.case_filter or "")
    except re.error as error:
        parser.error(f"Invalid --case-filter: {error}")
    return args


def measure_cases(binary, fixture, cases, runs, expected):
    if not cases or type(runs) is not int or runs < 1:
        raise ValueError("Measurement requires at least one case and a positive run count")
    results = {case: {"elapsed_seconds": [], "peak_resident_bytes": []} for case in cases}
    rng = random.Random(ORDER_SEED)
    for _ in range(runs):
        order = list(cases)
        rng.shuffle(order)
        for case in order:
            rows, checksum, elapsed, peak = run_case(binary, fixture, case)
            expected = check_result(case, (rows, checksum), expected)
            results[case]["elapsed_seconds"].append(elapsed)
            results[case]["peak_resident_bytes"].append(peak)

    for result in results.values():
        result["median_elapsed_seconds"] = statistics.median(result["elapsed_seconds"])
        result["median_peak_resident_bytes"] = statistics.median(result["peak_resident_bytes"])
    return results, expected


def main(argv=None):
    args = parse_args(argv)
    binary = args.binary.resolve()
    fixture = args.fixture.resolve()
    cases = select_cases(binary, fixture, args.case, args.case_filter)
    expected = (args.expected_rows, args.expected_checksum) if args.expected_rows is not None else None
    results, expected = measure_cases(binary, fixture, cases, args.runs, expected)

    report = {
        "system": platform.platform(),
        "measurement": MEASUREMENT_METHODS[sys.platform],
        "order_seed": ORDER_SEED,
        "binary": args.binary.as_posix(),
        "fixture": args.fixture.as_posix(),
        "fixture_bytes": fixture.stat().st_size,
        "rows": expected[0],
        "checksum": f"{expected[1]:#018x}",
        "benchmarks": results,
    }
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8", newline="\n")


if __name__ == "__main__":
    try:
        main()
    except (KeyError, OSError, RuntimeError, ValueError) as error:
        sys.exit(str(error))
