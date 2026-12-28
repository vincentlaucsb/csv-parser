"""Compare two builds of csv_parser_iterators on the same warmed file."""
import argparse
import csv
import hashlib
from pathlib import Path
from statistics import median
import subprocess
from tempfile import TemporaryDirectory


def fixture(path):
    with path.open("w", encoding="ascii", newline="\n") as out:
        out.write("id,name,qty,location,empty,price,code,other\n")
        for i in range(500001):
            location = "Tempe"
            if i % 11 == 0:
                location = '"Phoenix, AZ"'
            elif i % 13 == 0:
                location = '"salt""river\nvalley"'
            out.write(f"{i},person_{i},{3*i+11},{location},,{7*i+89}.25,code_{i%51},{5*i+13}\n")
    print(path.stat().st_size, "bytes, SHA-256", hashlib.sha256(path.read_bytes()).hexdigest())


def compare(args, path):
    fixture(path)
    expected = {}
    samples = {}
    timings = {}
    columns = ["case", "checksum"]
    for pair in range(args.pairs + 1):
        order = ["master", "branch"] if pair % 2 else ["branch", "master"]
        runs = {}
        for side in order:
            command = [getattr(args, side).resolve(), path]
            lines = subprocess.check_output(command, text=True).splitlines()
            runs[side] = {}
            for name, ns, checksum in csv.reader(lines):
                if name in runs[side] or expected.setdefault(name, checksum) != checksum:
                    raise ValueError(f"Inconsistent result for {name}")
                runs[side][name] = int(ns)
        if not expected or any(row.keys() != expected.keys() for row in runs.values()):
            raise ValueError("Missing benchmark case")
        columns.extend(f"{side}_{pair}" for side in order)
        for name, checksum in expected.items():
            timings.setdefault(name, [name, checksum]).extend(runs[side][name] for side in order)
            before, after = runs["master"][name], runs["branch"][name]
            if pair:
                samples.setdefault(name, []).append(100 * (before / after - 1))
        print("Finished", f"pair {pair}" if pair else "warm-up", flush=True)
    with args.output.open("w", newline="") as out:
        writer = csv.writer(out, lineterminator="\n")
        writer.writerow(columns)
        writer.writerows(timings.values())
    print("Paired throughput change, overall / master first / branch first")
    for name, values in samples.items():
        print(f"{name:22} {median(values):+6.1f}% {median(values[::2]):+6.1f}% "
              f"{median(values[1::2]):+6.1f}%")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("master", type=Path)
    parser.add_argument("branch", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--pairs", type=int, default=16)
    options = parser.parse_args()
    if options.pairs < 2 or options.pairs % 2:
        parser.error("Specify a positive even pair count for balanced ordering")
    with TemporaryDirectory() as directory:
        compare(options, Path(directory) / "mixed.csv")
