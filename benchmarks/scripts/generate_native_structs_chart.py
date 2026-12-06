"""Render the README benchmark chart from Google Benchmark JSON."""

import argparse
import json
import math
import subprocess
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
PROFILES = ("clean", "quoted", "multiline")
COMMON_CASES = (
    "BM_rust_csv_collect_trade_8col/real_time",
    *(f"BM_csv_parser_collect_trade_8col/{workers}/real_time" for workers in (1, 4, 12)),
    "BM_glaze_collect_trade_8col/real_time",
)
STRASSER_CASE = "BM_strasser_collect_trade_8col/real_time"
SECONDS_PER_UNIT = {"ns": 1e-9, "us": 1e-6, "ms": 1e-3, "s": 1}


def read_throughputs(path, profile):
    report = json.loads(path.read_text(encoding="utf-8"))
    context = report["context"]
    if context.get("profile") != profile:
        raise ValueError(f"{path}: expected context.profile={profile!r}, got {context.get('profile')!r}")
    fixture_rows = str(context.get("fixture_rows", ""))
    if not fixture_rows.isdecimal() or int(fixture_rows) <= 0:
        raise ValueError(f"{path}: context.fixture_rows must be a positive row count")
    fixture_rows = int(fixture_rows)
    input_bytes = str(context.get("input_bytes", ""))
    if not input_bytes.isdecimal() or int(input_bytes) <= 0:
        raise ValueError(f"{path}: context.input_bytes must be a positive byte count")
    input_gigabytes = int(input_bytes) / 1e9
    cases = COMMON_CASES if profile == "multiline" else (*COMMON_CASES, STRASSER_CASE)

    throughputs = {}
    for result in report["benchmarks"]:
        name = result.get("run_name")
        if name not in cases:
            continue
        if result.get("error_occurred"):
            raise ValueError(f"{path}: {name} failed: {result.get('error_message', '')}")
        median = result.get("aggregate_name") == "median"
        if median or result.get("run_type") == "iteration":
            if result.get("rows") != fixture_rows:
                raise ValueError(f"{path}: expected {fixture_rows} rows for {name}, got {result.get('rows')!r}")
        if not median:
            continue
        if name in throughputs:
            raise ValueError(f"{path}: duplicate median for {name}")
        time = result.get("real_time")
        scale = SECONDS_PER_UNIT.get(result.get("time_unit"))
        if type(time) not in (int, float) or scale is None:
            raise ValueError(f"{path}: missing or invalid real_time or time_unit for {name}")
        seconds = time * scale
        if seconds <= 0 or not math.isfinite(seconds):
            raise ValueError(f"{path}: invalid wall time for {name}")
        throughput = input_gigabytes / seconds
        if throughput <= 0 or not math.isfinite(throughput):
            raise ValueError(f"{path}: invalid throughput for {name}")
        throughputs[name] = throughput

    missing = [name for name in cases if name not in throughputs]
    if missing:
        raise ValueError(f"{path}: missing medians for {', '.join(missing)}")
    return fixture_rows, [throughputs[name] for name in cases]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("renderer", type=Path, help="Compiled render_native_structs_chart.cpp")
    parser.add_argument("--results", type=Path, default=ROOT / "benchmarks/results/2500000_rows",
                        help="Directory containing each profile's native_structs.json "
                             "with profile, input_bytes and fixture_rows context")
    parser.add_argument("--output", type=Path, default=ROOT / "docs/assets/file-to-native-structs.svg")
    args = parser.parse_args()

    try:
        throughputs = [read_throughputs(args.results / profile / "native_structs.json", profile)
                       for profile in PROFILES]
        if len({rows for rows, _ in throughputs}) != 1:
            raise ValueError(f"{args.results}: row counts differ across profiles")
        data = "\n".join(" ".join(map(str, values)) for _, values in throughputs) + "\n"
        svg = subprocess.run([str(args.renderer.resolve())], input=data.encode("ascii"),
                             stdout=subprocess.PIPE, check=True).stdout
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_bytes(svg.replace(b"\r\n", b"\n"))
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
