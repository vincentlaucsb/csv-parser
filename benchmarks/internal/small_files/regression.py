"""Pair the repository's row-count and ordered-checksum benchmarks on Windows."""
import hashlib
import json
import os
from pathlib import Path
import random
from statistics import median
import subprocess
import sys

RESULTS = Path(__file__).parent / "results"


def measure(build, path, workload, rows):
    count = workload == "count"
    exe = "csv_parser_read_bench" if count else "csv_parser_multi_pass_bench"
    pattern = "mmap_count_rows_workers" if count else "checksum_row_8col"
    output = subprocess.check_output([
        Path("build") / ("reg-" + build) / "Release" / (exe + ".exe"),
        f"--benchmark_filter=^BM_csv_parser_{pattern}/(1|4|12)/",
        "--benchmark_min_time=1x", "--benchmark_format=json", path,
    ], env={**os.environ, "CSV_BENCH_CHUNK_CHECKSUM": "1"})
    samples = {}
    for result in json.loads(output)["benchmarks"]:
        w = int(result["name"].split("/")[1])
        assert result["iterations"] == 1 and result["time_unit"] == "ms"
        assert result["rows"] == rows
        sample = dict(ms=result["real_time"], rows=rows)
        if count:
            assert result["fields"] == rows * 8 and result["workers"] == w
            sample.update(fields=int(result["fields"]), chunks=int(result["speculative_chunks"]))
            assert (sample["chunks"] > 0) == (w > 1)
        else:
            assert result["parser_workers"] == w
            sample["digest"] = int(result["checksum_hi"]) << 32 | int(result["checksum_lo"])
        samples[str(w)] = sample
    assert set(samples) == {"1", "4", "12"}
    return samples


def summarize(*runs):
    print("case workers base_MB/s head_MB/s gain% base-first% head-first% (per run)")
    for key, case in runs[0].items():
        assert all(r[key]["sha256"] == case["sha256"] for r in runs)
        groups = [r[key]["pairs"] for r in runs]
        pairs = [pair for group in groups for pair in group]
        for w in ["1", "4", "12"]:
            def gain(pair):
                return 100 * (pair["base"][w]["ms"] / pair["head"][w]["ms"] - 1)

            rates = [case["bytes"] / 1e3 / median(p[label][w]["ms"] for p in pairs)
                     for label in ("base", "head")]
            by_order = [median(gain(p) for p in group if next(iter(p)) == label)
                        for group in groups for label in ("base", "head")]
            print(key, w, *(round(x, 1) for x in [*rates, median(map(gain, pairs)), *by_order]),
                  "*" if min(by_order) <= 0 <= max(by_order) else "")


def run(folder, output, seed, baseline="base", candidate="head", count_control=False):
    rng = random.Random(seed)
    cases = {}
    for profile in ["clean", "quoted", "multiline"]:
        for rows in ([500000] if count_control else [500000, 5000000]):
            path = folder / f"bench_8col_{profile}_{rows}_rows_standard.csv"
            with path.open("rb") as f:
                digest = hashlib.file_digest(f, "sha256").hexdigest()
            for workload in (["count", "checksum"] if rows == 500000 and not count_control else ["count"]):
                cases[(path, workload, rows)] = dict(bytes=path.stat().st_size, sha256=digest,
                                                    warmup={}, pairs=[])
    order = {key: rng.randrange(2) for key in cases}
    keys = list(cases)
    for i in range(21 if count_control else 7):
        rng.shuffle(keys)
        for key in keys:
            path, workload, rows = key
            case = cases[key]
            labels = ("head", "base") if (i + order[key]) % 2 else ("base", "head")
            pair = {label: measure(baseline if label == "base" else candidate, *key) for label in labels}
            if i == 0:
                case["warmup"] = pair
            else:
                case["pairs"].append(pair)
            for sample in pair.values():
                for w, result in sample.items():
                    ref = case["warmup"]["base"][w if workload == "count" else "1"]
                    metric = "chunks" if workload == "count" else "digest"
                    assert result[metric] == ref[metric]
            if workload == "checksum" and "quoted" in path.name:
                assert pair["base"]["1"]["digest"] == 3670573715619797626
        data = {f"{p.stem}_{work}": case for (p, work, _), case in cases.items()}
        output.write_text(json.dumps(data, indent=2) + "\n", newline="\n")
        print("Completed round", i, flush=True)
    summarize(data)


if __name__ == "__main__":
    control = "--count-control" in sys.argv
    if control:
        sys.argv.remove("--count-control")
    out = RESULTS / (sys.argv[1] + ".json")
    if len(sys.argv) <= 3:
        summarize(*(json.loads((RESULTS / (name + ".json")).read_text()) for name in sys.argv[1:]))
    else:
        run(Path(sys.argv[2]), out, int(sys.argv[3]), *sys.argv[4:], count_control=control)
