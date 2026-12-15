"""Run matched import profiles and collection checks. Each sample gets a new process."""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import subprocess


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def run(directory, mode, case, workers, path, expected):
    if case in ("quoted", "payroll"):
        exe = directory / "csv_parser_multi_pass_bench.exe"
        engine = "zsv" if mode == "Z" else f"cpp{workers}"
        result = subprocess.check_output([exe, "--analyze", engine, "profile", path], text=True)
        time, *lines = result.splitlines()
        seconds, chunks = time.split()
        digest = hashlib.sha256(("\n".join(lines) + "\n").encode()).hexdigest()
        if digest != expected["profile_sha256"]:
            raise ValueError((case, mode, lines))
        info = dict(seconds=float(seconds), chunks=int(chunks), rows=expected["rows"], checksum=digest)
    else:
        exe = directory / ("collect.exe" if case in ("frame", "vector")
                           else "csv_parser_collection_bench.exe")
        info = json.loads(subprocess.check_output([exe, case, path, str(workers)]))
        if case == "id":
            stats = [info[key] for key in ("rows", "min", "max", "sum")]
            if stats != [426880, 7207408119, 7317101084, 3121127414417683]:
                raise ValueError(info)
            info["checksum"] = "/".join(map(str, stats))
        else:
            digest = 11008166335649604377 if case == "collect-vector" else 15971149069144593331
            if info["rows"] != 5000000 or info["checksum"] != digest:
                raise ValueError(info)
    if info["seconds"] <= 0 or (info["chunks"] > 0) != (workers > 1):
        raise ValueError(info)
    return info


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    for name in ("master", "packed", "quoted", "payroll", "vehicles", "output"):
        cli.add_argument(name, type=Path)
    cli.add_argument("--cases", nargs="+", default=["quoted", "payroll", "id", "collect-vector", "vector", "frame"])
    cli.add_argument("--rounds", type=int)
    args = cli.parse_args()
    inputs = {"quoted": args.quoted, "payroll": args.payroll, "id": args.vehicles}
    references = {"id": {"sha256": "54c60e20aa494a73f7f9170bff1e38b4800472b767cab8f9dab7da5dcc261a5c"}}
    for name in ("quoted", "payroll"):
        file = Path(__file__).resolve().parents[1] / "results" / (name + ".json")
        references[name] = json.loads(file.read_text())
    for name, path in inputs.items():
        if sha256(path) != references[name]["sha256"]:
            raise ValueError(path)

    with args.output.open("x", newline="") as stream:
        writer = csv.writer(stream, lineterminator="\n")
        writer.writerow("case workers round position mode seconds MBps rows chunks checksum".split())
        for case in args.cases:
            profile = case in ("quoted", "payroll")
            path = inputs.get(case, args.quoted)
            rounds = args.rounds or (8 if profile else 4)
            for index in range(rounds + 1):
                # Reverse each pair on alternate rounds and rotate worker counts.
                order = [1, 4, 12]
                shift = (index // 2) % 3
                order = order[shift:] + order[:shift]
                jobs = [(mode, w) for w in order for mode in "MP"]
                if profile:
                    jobs.insert(2, ("Z", 0))
                if index % 2 == 0:
                    jobs.reverse()
                for position, (mode, workers) in enumerate(jobs, 1):
                    directory = args.packed if mode == "P" else args.master
                    info = run(directory.resolve(), mode, case, workers, path, references.get(case))
                    seconds = info["seconds"]
                    rate = path.stat().st_size / 1e6 / seconds
                    writer.writerow([case, workers, index, position, mode, seconds, rate,
                                     info["rows"], info["chunks"], info["checksum"]])
                    stream.flush()
                print(case, index, "verified", flush=True)


if __name__ == "__main__":
    main()
