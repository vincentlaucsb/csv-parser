"""Measure elapsed time and whole-process peak resident memory for isolated checksum benchmarks."""

import argparse
import json
import math
import os
from pathlib import Path
import platform
import random
import re
import statistics
import subprocess
import sys
import tempfile


MEASUREMENT_METHODS = {
    "win32": "PeakWorkingSetSize",
    "linux": "wait4.ru_maxrss",
    "darwin": "wait4.ru_maxrss",
}
SECONDS_PER_UNIT = {"ns": 1e-9, "us": 1e-6, "ms": 1e-3, "s": 1}
ORDER_SEED = 1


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


def windows_peak_working_set(child):
    import ctypes
    from ctypes import wintypes

    class MemoryCounters(ctypes.Structure):
        _fields_ = [
            ("cb", wintypes.DWORD),
            ("PageFaultCount", wintypes.DWORD),
            ("PeakWorkingSetSize", ctypes.c_size_t),
            ("WorkingSetSize", ctypes.c_size_t),
            ("QuotaPeakPagedPoolUsage", ctypes.c_size_t),
            ("QuotaPagedPoolUsage", ctypes.c_size_t),
            ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t),
            ("QuotaNonPagedPoolUsage", ctypes.c_size_t),
            ("PagefileUsage", ctypes.c_size_t),
            ("PeakPagefileUsage", ctypes.c_size_t),
        ]

    query = ctypes.WinDLL("psapi", use_last_error=True).GetProcessMemoryInfo
    query.argtypes = (wintypes.HANDLE, ctypes.POINTER(MemoryCounters), wintypes.DWORD)
    query.restype = wintypes.BOOL
    counters = MemoryCounters()
    counters.cb = ctypes.sizeof(counters)
    # Popen retains its original process handle until it is destroyed.
    if not query(int(child._handle), ctypes.byref(counters), counters.cb):
        raise ctypes.WinError(ctypes.get_last_error())
    return counters.PeakWorkingSetSize


def run_case_report(binary, fixture, case):
    command = [
        str(binary),
        f"--benchmark_filter=^{re.escape(case)}$",
        "--benchmark_min_time=1x",
        "--benchmark_min_warmup_time=0",
        "--benchmark_repetitions=1",
        "--benchmark_format=json",
        str(fixture),
    ]
    with tempfile.TemporaryFile() as stdout, tempfile.TemporaryFile() as stderr:
        with subprocess.Popen(command, stdout=stdout, stderr=stderr) as child:
            try:
                if sys.platform == "win32":
                    child.wait()
                    peak = windows_peak_working_set(child) if child.returncode == 0 else 0
                else:
                    _, status, usage = os.wait4(child.pid, 0)
                    child.returncode = os.waitstatus_to_exitcode(status)
                    # macOS returns bytes and Linux returns KiB.
                    peak = usage.ru_maxrss * (1 if sys.platform == "darwin" else 1024)
            except KeyboardInterrupt:
                child.kill()
                raise
        stderr.seek(0)
        diagnostics = stderr.read().decode("utf-8", errors="replace").strip()
        if child.returncode != 0:
            raise RuntimeError(f"{case} exited with status {child.returncode}: {diagnostics}")
        stdout.seek(0)
        reports = read_reports(stdout)

    if len(reports) != 1 or reports[0].get("name") != case:
        raise ValueError(f"Expected exactly one result for {case}: {diagnostics}")
    if peak <= 0:
        raise ValueError(f"{case}: expected a positive peak resident size")
    return reports[0], peak


def run_case(binary, fixture, case):
    report, peak = run_case_report(binary, fixture, case)
    rows, checksum, elapsed = read_sample(report)
    return rows, checksum, elapsed, peak


def read_reports(source):
    payload = json.load(source)
    reports = payload.get("benchmarks") if isinstance(payload, dict) else None
    if not isinstance(reports, list) or any(not isinstance(report, dict) for report in reports):
        raise ValueError("Expected a Google Benchmark JSON benchmarks array")
    return reports


def read_sample(report):
    case = report["name"]
    if report.get("error_occurred"):
        raise ValueError(f"{case}: {report.get('error_message', 'benchmark reported an error')}")
    iterations = report.get("iterations")
    if report.get("run_type", "iteration") != "iteration" or type(iterations) is not int or iterations != 1:
        raise ValueError(f"{case}: expected an iteration sample with exactly one iteration")
    rows = read_counter(report, "rows", 2**53 - 1)
    high = read_counter(report, "checksum_hi", 2**32 - 1)
    low = read_counter(report, "checksum_lo", 2**32 - 1)
    elapsed = report.get("real_time")
    unit = report.get("time_unit")
    if type(elapsed) not in (int, float) or not 0 < elapsed <= sys.float_info.max:
        raise ValueError(f"{case}: invalid real_time {elapsed!r}")
    if not isinstance(unit, str) or unit not in SECONDS_PER_UNIT:
        raise ValueError(f"{case}: invalid time_unit {unit!r}")
    seconds = elapsed * SECONDS_PER_UNIT[unit]
    if not math.isfinite(seconds) or seconds <= 0:
        raise ValueError(f"{case}: invalid elapsed seconds {seconds!r}")
    return rows, (high << 32) | low, seconds


def read_counter(report, key, maximum):
    value = report.get(key)
    if type(value) not in (int, float) or not 0 <= value <= maximum or value != int(value):
        raise ValueError(f"{report['name']}: invalid {key} counter {value!r}")
    return int(value)


def check_result(case, observed, expected):
    if expected is not None and observed != expected:
        raise ValueError(
            f"{case}: observed {observed[0]} rows and {observed[1]:#018x}, "
            f"expected {expected[0]} rows and {expected[1]:#018x}"
        )
    return observed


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
