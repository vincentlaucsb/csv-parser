"""Capture peak process memory and validate one Google Benchmark checksum sample."""

import json
import math
import os
import re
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
