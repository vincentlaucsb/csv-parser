"""Time one document operation per process. Validate every saved byte outside timing."""
import argparse
import csv
import hashlib
import io
import json
import os
from pathlib import Path
import subprocess
import tempfile

CASES = [
    "csv_parser_dataframe_load/1", "rapidcsv_document_load",
    "csv_parser_dataframe_load/12", "csv_parser_dataframe_load_and_csvwriter_save/1",
    "rapidcsv_document_load_and_save", "csv_parser_dataframe_load_and_csvwriter_save/12",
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
        cmd = [args.exe, f"--benchmark_filter=^BM_{case}/real_time$", "--benchmark_min_time=1x",
               "--benchmark_repetitions=1", "--benchmark_format=json", args.input]
        process = subprocess.run(cmd, env=env, check=True, stdout=subprocess.PIPE)
        result, = json.loads(process.stdout)["benchmarks"]
        if result["iterations"] != 1 or result["rows"] != ROWS or result["time_unit"] != "ms":
            raise ValueError(result)
        if (result.get("speculative_chunks", 0) > 0) != case.endswith("/12"):
            raise ValueError("Unexpected speculative parsing mode")
        if "save" in case:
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
    # One warmup per operation, then rotate the starting operation and reverse
    # alternate rounds so each case runs equally often early and late.
    for index, offset in enumerate([0, 0, 0, 2, 2]):
        cases = CASES[offset:] + CASES[:offset]
        for case in (reversed(cases) if index in (2, 4) else cases):
            result = measure(args, case, expected)
            print(index, case, round(result["real_time"], 2), flush=True)
            report["samples"].append({"round": index, **result})
            args.output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
