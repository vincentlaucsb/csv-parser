#!/usr/bin/env python3
"""Isolate the pinned fast_float headers for use alongside a host's headers."""

import argparse
from pathlib import Path
import re
import subprocess


REVISION = "7b546290044a3ad1f44ca7a36f42356048cc4f57"
DESTINATION = Path(__file__).resolve().parents[1] / "third_party/fast_float"
HEADERS = (
    "ascii_number.h",
    "bigint.h",
    "constexpr_feature_detect.h",
    "decimal_to_binary.h",
    "digit_comparison.h",
    "fast_float.h",
    "fast_table.h",
    "float_common.h",
    "parse_number.h",
)
TOKEN = re.compile(
    rb"\b(?:FASTFLOAT_[A-Z0-9_]+|fastfloat_[a-z0-9_]+|(?<!github\.com/fastfloat/)fast_float)\b"
)


def isolate(match):
    token = match.group()
    if token == b"fast_float":
        return b"csv_fast_float_v9"
    if token.startswith(b"FASTFLOAT_"):
        return token.replace(b"FASTFLOAT_", b"CSV_FAST_FLOAT_V9_", 1)
    return token.replace(b"fastfloat_", b"csv_fast_float_v9_", 1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("checkout", type=Path, help="Local Git checkout of fast_float")
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()

    def upstream(path):
        return subprocess.check_output(
            ["git", "-C", str(args.checkout), "show", f"{REVISION}:{path}"]
        )

    files = {
        DESTINATION / "csv_fast_float_v9" / header:
        TOKEN.sub(isolate, upstream(f"include/fast_float/{header}"))
        for header in HEADERS
    }
    for license_file in ("LICENSE-MIT", "LICENSE-APACHE", "LICENSE-BOOST"):
        files[DESTINATION / license_file] = upstream(license_file)

    for path, expected in files.items():
        if args.check:
            if not path.is_file() or path.read_bytes() != expected:
                parser.exit(1, f"Pinned fast_float file differs: {path}\n")
        else:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(expected)


if __name__ == "__main__":
    main()
