"""Time loading and the full round trip together. Validate every saved byte outside timing."""
import argparse
import csv
import hashlib
import io
import itertools
import json
import math
import os
from pathlib import Path
import subprocess
import tempfile

CASES = [
    "csv_parser_dataframe_load_and_csvwriter_save/1",
    "csv_parser_dataframe_load_and_csvwriter_save/12",
    "rapidcsv_document_load_and_save",
]
ROWS = 5_000_000
SOURCE = "3918971be12ab3bfc67a1b18529b653eeb8067fa8b5f11d982817566c46eb051"


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def expected_output(path):
    # Both writers preserve this fixture's canonical quoting and CRLF on Windows.
    # Rewrite exactly the first data record using Python's independent CSV codec.
    with path.open("rb") as stream:
        header = stream.readline()
        names = next(csv.reader([header.decode()]))
        row = next(csv.reader([stream.readline().decode()]))
        row[names.index("city")] = "Newark"
        row[names.index("note")] = 'edited, "quoted"'
        text = io.StringIO(newline="")
        csv.writer(text).writerow(row)
        expected = hashlib.sha256(header + text.getvalue().encode())
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            expected.update(block)
    return expected.hexdigest()


def measure(args, case, expected):
    with tempfile.TemporaryDirectory(dir=args.output.parent) as directory:
        env = dict(os.environ, TEMP=directory, TMP=directory, TMPDIR=directory)
        cmd = [args.exe, f"--benchmark_filter=^BM_{case}/manual_time$", "--benchmark_min_time=1x",
               "--benchmark_repetitions=1", "--benchmark_format=json", args.input]
        process = subprocess.run(cmd, env=env, check=True, stdout=subprocess.PIPE)
        result, = json.loads(process.stdout)["benchmarks"]
        if result["iterations"] != 1 or result["rows"] != ROWS or result["time_unit"] != "ms":
            raise ValueError(result)
        load, rest = result["load_ms"], result["edit_save_teardown_ms"]
        if not (0 < load < result["real_time"] and rest > 0 and math.isclose(load + rest, result["real_time"])):
            raise ValueError("Inconsistent round-trip timings")
        if (result.get("speculative_chunks", 0) > 0) != case.endswith("/12"):
            raise ValueError("Unexpected speculative parsing mode")
        saved, = Path(directory).glob("*.csv")
        result["saved_sha256"] = digest(saved)
        result["saved_bytes"] = saved.stat().st_size
        if result["saved_sha256"] != expected:
            with saved.open("rb") as stream:
                raise ValueError((case, result["saved_sha256"], expected, stream.read(240)))
        return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("exe", type=Path)
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    if digest(args.input) != SOURCE:
        raise ValueError("Expected the five-million-row standard quoted fixture")
    expected = expected_output(args.input)
    report = {"input_sha256": SOURCE, "input_bytes": args.input.stat().st_size,
              "rows": ROWS, "expected_sha256": expected, "samples": []}
    # Exclude round zero and run each possible order once.
    for index, cases in enumerate(itertools.chain([CASES], itertools.permutations(CASES))):
        for case in cases:
            result = measure(args, case, expected)
            print(index, case, round(result["load_ms"], 2), round(result["real_time"], 2), flush=True)
            report["samples"].append({"round": index, **result})
            args.output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
