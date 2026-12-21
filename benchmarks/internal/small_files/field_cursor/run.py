"""Run from the repository root in an x64 MSVC developer shell with Ninja."""
import csv
from pathlib import Path
import runpy
from statistics import median
import subprocess
import sys

HERE = Path(__file__).resolve().parent
OUT = Path("build/field-cursor").resolve()
DATA = OUT / "inputs"
PROFILES = ("clean", "quoted", "multiline")
WORKERS = (1, 4, 12)


def prepare():
    DATA.mkdir(parents=True)
    for name in (*PROFILES, "large"):
        profile, rows = ("quoted", 25000000) if name == "large" else (name, 500000)
        subprocess.run([sys.executable, "benchmarks/scripts/generate_8col_dataset.py",
                        DATA / f"{name}.csv", "--profile", profile, "--rows", str(rows)], check=True)
    runpy.run_path(str(HERE.parent / "run.py"))["mixed_fixture"](1177)
    fixture = runpy.run_path(str(HERE.parent / "run.py"))["mixed_fixture"](500000)
    data = fixture.read_bytes()
    (DATA / "mixed.csv").write_bytes(data)
    header, rows = data.split(b"\n", 1)
    with (DATA / "dense.csv").open("wb") as stream:
        stream.write(header + b"\n")
        for _ in range(50):
            stream.write(rows)


def build(key, revision):
    src = OUT / ("src" + key)
    src.mkdir()
    archive = OUT / "tree.tar"
    subprocess.run(["git", "archive", "-o", archive, revision], check=True)
    subprocess.run(["tar", "-xf", archive, "-C", src], check=True)
    if key == "P":
        # Instrument only the disposable checkout. Record accepted advances
        # by physical index, including speculative retries and repairs.
        header = src / "include/internal/parser/bound_row.hpp"
        code = header.read_text().replace("#pragma once", "#pragma once\n#include <atomic>")
        code = code.replace("            /** Synchronous",
                            "            inline std::atomic<size_t> counts[12]{};\n            /** Synchronous")
        marker = "                        ++slot_;"
        assert code.count(marker) == 1
        header.write_text(code.replace(marker, "                        counts[column].fetch_add("
                                       "1, std::memory_order_relaxed);\n" + marker))
        binding = src / "include/internal/csv_binding.hpp"
        code = binding.read_text()
        marker = "return static_cast<size_t>(cursor.pos - bytes.data()) + 1;"
        assert code.count(marker) == 1
        binding.write_text(code.replace(marker, "internals::parser::counts[11].fetch_add("
                                        "1, std::memory_order_relaxed);\n                " + marker))
    target = OUT / key
    subprocess.run(["cmake", "-G", "Ninja", "-S", HERE, "-B", target, f"-DSOURCE={src.as_posix()}",
                    f"-DFIELD={int(key not in ('A', 'R'))}", f"-DPROBE={int(key == 'P')}", "-DCMAKE_BUILD_TYPE=Release",
                    "-DCMAKE_CXX_FLAGS_RELEASE=/MD /O2 /Ob2 /DNDEBUG /EHsc /arch:AVX2"], check=True)
    subprocess.run(["cmake", "--build", target, "--target", "measure", "tiny"], check=True)


def measure(key, mode, name, workers):
    if mode == "tiny":
        path = (HERE.parents[2] / "comparisons/small_files/mixed30.csv" if name == "30" else
                Path("build/small/data/mixed1177.csv"))
        result = subprocess.check_output([OUT / key / "tiny.exe", path, name], text=True)
        seconds, rows, *counts = result.split()
        assert rows == name
        if key == "P":
            assert int(counts[11]) == 260 * int(rows)
        return float(seconds), (rows, 0, 0), counts
    output = subprocess.check_output([OUT / key / "measure.exe", mode, DATA / f"{name}.csv", str(workers)],
                                     text=True)
    seconds, rows, checksum, chunks, *counts = output.split()
    assert int(rows) == (25000000 if name in ("dense", "large") else 500000)
    assert int(checksum) and (int(chunks) > 0) == (workers > 1)
    if name == "large":
        assert int(checksum) == 2409521572366396405 and int(chunks) == (219 if workers > 1 else 0)
    if key == "P":
        selected = (0, 1, 2, 3, 4, 5, 6, 7, 9) if mode == "mixed" else (4, 5)
        records = int(counts[11])
        if mode == "mixed":
            assert records >= 0.99 * int(rows)
        else:
            assert records == 0
        assert all(int(counts[i]) + records >= int(rows) for i in selected)
    return float(seconds), (rows, checksum, chunks), counts


def study(writer, cases, blocks, baseline="A"):
    samples = {}
    for case in cases:
        _, signature, counts = measure("P", *case)
        samples[case] = (signature, counts, [])

    for block in range(-1, blocks):
        order = "AB" if block == -1 else "ABBA" if block % 2 == 0 else "BAAB"
        for case in cases[::-1] if order == "BAAB" else cases:
            signature, _, readings = samples[case]
            for key in order:
                seconds, actual, _ = measure(baseline if key == "A" else "B", *case)
                assert actual == signature
                readings.append(seconds)
    for case, (signature, counts, readings) in samples.items():
        writer.writerow([*case, *signature, counts[11], " ".join(counts[:10]),
                         *readings, *([""] * (18 - len(readings)))])
        gains = []
        for i in range(2, len(readings), 4):
            group = readings[i:i + 4]
            if i % 8 == 2:
                first_base, first_trial, second_trial, second_base = group
            else:
                first_trial, first_base, second_base, second_trial = group
            gains.extend([100 * (first_base / first_trial - 1), 100 * (second_base / second_trial - 1)])
        print(*case, f"{median(gains):+.2f}%")


def table(stream):
    writer = csv.writer(stream, lineterminator="\n")
    writer.writerow(["mode", "fixture", "workers", "rows", "checksum", "chunks",
                     "whole_records", "field_counts", "warmA", "warmB"] +
                    [key + str(i) for i, key in enumerate("ABBABAAB" * 2)])
    return writer


if __name__ == "__main__":
    prepare()
    for key, rev in (("P", "8a015ad9"), ("A", "6b9364e0"), ("B", "8a015ad9"), ("F", "b21c1ea4")):
        build(key, rev)
    build("R", "5749e7bc")
    small = [("scan", name, 0) for name in PROFILES]
    small += [(mode, name, workers) for name in PROFILES for mode in ("vector", "guess") for workers in WORKERS]
    small += [("mixed", "mixed", workers) for workers in WORKERS]
    tiny = [("tiny", row_count, 1) for row_count in ("30", "1177")]
    with (OUT / "release.csv").open("w", newline="") as stream:
        study(table(stream), tiny + small, 4, "R")
    with (OUT / "release_repeat.csv").open("w", newline="") as stream:
        study(table(stream), tiny + [(mode, name, 12) for mode in ("vector", "guess")
                                    for name in PROFILES], 4, "R")
    with (OUT / "tinymaster.csv").open("w", newline="") as stream:
        study(table(stream), tiny, 4)
    with (OUT / "control.csv").open("w", newline="") as stream:
        control = [(mode, name, workers) for mode, name in (("mixed", "mixed"), ("vector", "quoted"))
                   for workers in WORKERS]
        study(table(stream), control, 2, "F")
    with (OUT / "times.csv").open("w", newline="") as stream:
        writer = table(stream)
        study(writer, small, 4)
        study(writer, [("vector", "large", workers) for workers in WORKERS], 2)
        study(writer, [("mixed", "dense", workers) for workers in WORKERS], 2)
    with (OUT / "repeat.csv").open("w", newline="") as stream:
        study(table(stream), [(mode, name, 12) for mode in ("vector", "guess")
                              for name in ("clean", "quoted")], 4)
