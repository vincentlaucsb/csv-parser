"""Render the README benchmark chart from Google Benchmark JSON."""

import argparse
import json
import math
import statistics
import subprocess
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
CASES = (
    "BM_rust_csv_collect_trade_8col/real_time",
    *(f"BM_csv_parser_collect_trade_8col/{workers}/real_time" for workers in (1, 4, 12)),
    "BM_glaze_collect_trade_8col/real_time",
    "BM_strasser_collect_trade_8col/real_time",
)
SECONDS_PER_UNIT = {"ns": 1e-9, "us": 1e-6, "ms": 1e-3, "s": 1}


def wall_seconds(result):
    time = result.get("real_time")
    scale = SECONDS_PER_UNIT.get(result.get("time_unit"))
    if type(time) not in (int, float) or scale is None or not math.isfinite(time) or time <= 0:
        raise ValueError(f"Invalid Google Benchmark wall time for {result['run_name']}")
    return time * scale


def case_throughput(name, results, fixture_rows, input_bytes):
    samples = {}
    median_seconds = None
    for result in results:
        if result.get("error_occurred"):
            raise ValueError(f"{name} failed: {result.get('error_message', '')}")
        median = result.get("aggregate_name") == "median"
        iteration = result.get("run_type") == "iteration"
        if not (median or iteration):
            continue
        if result.get("rows") != fixture_rows:
            raise ValueError(f"{name}: expected {fixture_rows} rows, got {result.get('rows')!r}")
        seconds = wall_seconds(result)
        if iteration:
            index = result.get("repetition_index")
            if type(index) is not int or index in samples:
                raise ValueError(f"{name}: missing or duplicate repetition index")
            samples[index] = seconds
            rate = result.get("bytes_per_second")
            if type(rate) not in (int, float) or not math.isclose(rate * seconds, input_bytes, rel_tol=1e-9):
                raise ValueError(f"{name}: measured byte count disagrees with context.input_bytes")
        elif median_seconds is None:
            median_seconds = seconds
            repetitions = result["repetitions"]
        else:
            raise ValueError(f"{name}: duplicate median")

    if median_seconds is None or samples.keys() != set(range(repetitions)):
        raise ValueError(f"{name}: missing median or incomplete repetition set")
    if not samples or not math.isclose(statistics.median(samples.values()), median_seconds, rel_tol=1e-9):
        raise ValueError(f"{name}: reported median disagrees with recorded repetitions")
    return input_bytes / 1e9 / median_seconds


def read_throughputs(path):
    report = json.loads(path.read_text(encoding="utf-8"))
    context = report["context"]
    if context.get("profile") != "quoted":
        raise ValueError(f"{path}: expected quoted profile, got {context.get('profile')!r}")
    rows, size = int(context["fixture_rows"]), int(context["input_bytes"])
    if rows <= 0 or size <= 0:
        raise ValueError(f"{path}: expected positive fixture_rows and input_bytes")
    return [
        case_throughput(name, (r for r in report["benchmarks"] if r.get("run_name") == name), rows, size)
        for name in CASES
    ]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("renderer", type=Path, help="Compiled render_native_structs_chart.cpp")
    parser.add_argument("--results", type=Path,
                        default=ROOT / "benchmarks/results/25000000_rows/quoted/native_structs.json",
                        help="Google Benchmark JSON for the quoted fixture with input_bytes and fixture_rows context")
    parser.add_argument("--output", type=Path, default=ROOT / "docs/assets/file-to-native-structs.svg")
    args = parser.parse_args()

    try:
        data = " ".join(map(str, read_throughputs(args.results))) + "\n"
        svg = subprocess.run([str(args.renderer.resolve())], input=data.encode("ascii"),
                             stdout=subprocess.PIPE, check=True).stdout
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_bytes(svg.replace(b"\r\n", b"\n"))
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
