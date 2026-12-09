"""Build and compare the same mmap row-count workload across csv-parser source versions."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import random
import statistics
import subprocess
import tarfile
import tempfile


HARNESS = Path(__file__).resolve().parent
REPO = HARNESS.parents[2]


def git(*args, **kwargs):
    return subprocess.run(["git", "-C", str(REPO), *args], check=True, **kwargs)


def revision(ref, cache):
    sha = git("rev-parse", "--verify", "--end-of-options", f"{ref}^{{commit}}",
              stdout=subprocess.PIPE, text=True).stdout.strip()
    source = cache / "sources" / sha
    if not source.is_dir():
        source.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=source.parent) as temporary:
            staging = Path(temporary)
            archive = staging / "source.tar"
            git("archive", "--format=tar", f"--output={archive}", sha)
            with tarfile.open(archive) as tar:
                tar.extractall(staging / "source", filter="data")
            try:
                (staging / "source").rename(source)
            except OSError:
                # Another invocation can publish this exact commit first.
                if not source.is_dir():
                    raise
    return sha, source


def build(directory, source):
    subprocess.run(["cmake", "-S", str(HARNESS), "-B", str(directory),
                    f"-DCSV_COMPARE_SOURCE={source}", "-DCMAKE_BUILD_TYPE=Release"], check=True)
    subprocess.run(["cmake", "--build", str(directory), "--config", "Release",
                    "--target", "csv_version_count"], check=True)


def positive_int(value):
    number = int(value)
    if number < 1:
        raise argparse.ArgumentTypeError("expected a positive integer")
    return number


def named_source(value):
    label, separator, directory = value.partition("=")
    if not separator or not label or not directory:
        raise argparse.ArgumentTypeError("expected LABEL=DIR")
    source = Path(directory).resolve()
    if not (source / "include/csv.hpp").is_file() or not (source / "CMakeLists.txt").is_file():
        raise argparse.ArgumentTypeError(f"{label}: expected a csv-parser source directory")
    return label, source


def content_digest(root, files, normalize_lf=False):
    digest = hashlib.sha256()
    for path in sorted(files, key=lambda item: item.relative_to(root).as_posix()):
        digest.update(path.relative_to(root).as_posix().encode("utf-8"))
        digest.update(b"\0")
        data = path.read_bytes()
        if normalize_lf:
            data = data.replace(b"\r\n", b"\n")
        digest.update(hashlib.sha256(data).digest())
    return digest.hexdigest()


def parse_args():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("file", type=Path, help="comma-delimited CSV with a header")
    parser.add_argument("refs", nargs="*", help="local Git tags, branches, or commits to build")
    parser.add_argument("--source", action="append", type=named_source, default=[], metavar="LABEL=DIR",
                        help="build the current contents of a csv-parser source tree")
    parser.add_argument("--workers", type=positive_int, nargs="+", default=[1, 8])
    parser.add_argument("--rounds", type=positive_int, default=7)
    parser.add_argument("--seed", type=int, default=359)
    parser.add_argument("--expected-rows", type=int)
    parser.add_argument("--expected-fields", type=int)
    parser.add_argument("--require-speculation", action="store_true",
                        help="require speculative chunks in every sample with more than one worker")
    parser.add_argument("--output", type=Path, help="write raw and summary measurements as JSON")
    parser.add_argument("--cache", type=Path, default=REPO / "build/version-compare")
    build_mode = parser.add_mutually_exclusive_group()
    build_mode.add_argument("--build-only", action="store_true")
    build_mode.add_argument("--skip-build", action="store_true", help="use already built executables in the cache")
    args = parser.parse_args()
    labels = args.refs + [label for label, _ in args.source]
    if not labels:
        parser.error("supply at least one Git ref or --source LABEL=DIR")
    if len(set(labels)) != len(labels) or len(set(args.workers)) != len(args.workers):
        parser.error("Git refs, source labels, and worker counts must be unique")
    return args


def prepare_revisions(refs, sources, cache, skip_build):
    executables = {}
    commits = {}
    source_info = {}
    versions = []
    exe_name = "csv_version_count.exe" if os.name == "nt" else "csv_version_count"
    for ref in refs:
        sha, source = revision(ref, cache)
        commits[ref] = sha
        versions.append((ref, sha, source, cache / sha))
    for label, source in sources:
        include_files = [path for path in (source / "include").rglob("*") if path.is_file()]
        include_digest = content_digest(source, include_files)
        cmake_files = [source / "CMakeLists.txt", *(source / "cmake").rglob("*.cmake")]
        cmake_digest = content_digest(source, cmake_files)
        # CMake caches absolute source paths, so identical trees at different paths need separate builds.
        build_key = hashlib.sha256(f"{include_digest}:{cmake_digest}:{source}".encode("utf-8")).hexdigest()
        source_info[label] = dict(directory=source.name, include_sha256=include_digest,
                                  include_lf_sha256=content_digest(source, include_files, normalize_lf=True))
        versions.append((label, include_digest, source, cache / "local" / build_key))
    for label, version, source, directory in versions:
        # Previous CMake caches recorded the old harness source path. Reuse their
        # binaries for --skip-build, but give fresh configurations their own tree.
        build_dir = cache / "builds" / directory.relative_to(cache)
        executable = build_dir / "bin" / exe_name
        if not skip_build:
            build(build_dir, source)
        elif not executable.is_file():
            executable = directory / "bin" / exe_name
        if not executable.is_file():
            raise FileNotFoundError(f"{label}: no executable in the benchmark cache for {version}")
        executables[label] = executable
        print(f"{label} {version}", flush=True)
    return commits, source_info, executables


def collect_samples(fixture, executables, cases, args):
    with fixture.open("rb") as stream:
        while stream.read(8 << 20):
            pass

    rng = random.Random(args.seed)
    expected = [args.expected_rows, args.expected_fields]
    samples = []
    for round_number in range(args.rounds + 1):
        order = cases.copy()
        rng.shuffle(order)
        for ref, workers in order:
            command = [str(executables[ref]), str(fixture), str(workers)]
            sample = json.loads(subprocess.check_output(command, text=True))
            counts = [sample["rows"], sample["fields"]]
            expected = [observed if target is None else target for observed, target in zip(counts, expected)]
            if counts != expected or sample["workers"] != workers or sample["ms"] <= 0:
                raise RuntimeError(f"{ref} with {workers} workers: expected counts {expected}, got {sample}")
            if workers == 1 and sample["speculative_chunks"] != 0:
                raise RuntimeError(f"{ref}: serial mode reported speculative chunks")
            if args.require_speculation and workers > 1 and sample["speculative_chunks"] <= 0:
                raise RuntimeError(f"{ref} with {workers} workers: no speculative chunks")
            if round_number:
                samples.append(dict(sample, ref=ref, round=round_number))
            label = f"round {round_number}" if round_number else "warmup"
            print(f"{label} {ref} {workers} workers: {sample['ms']:.3f} ms, "
                  f"{sample['speculative_chunks']} speculative chunks", flush=True)
    return expected, samples


def summarize(cases, samples, input_bytes):
    summary = []
    for ref, workers in cases:
        group = [sample for sample in samples if sample["ref"] == ref and sample["workers"] == workers]
        median = statistics.median(sample["ms"] for sample in group)
        gb_per_second = input_bytes / (median * 1e6)
        summary.append(dict(ref=ref, workers=workers, median_ms=median, gb_per_s=gb_per_second,
                            min_ms=min(sample["ms"] for sample in group),
                            max_ms=max(sample["ms"] for sample in group)))
        print(f"{ref} {workers} workers: {median:.3f} ms median, {gb_per_second:.3f} GB/s")
    return summary


def main():
    args = parse_args()
    fixture = args.file.resolve(strict=True)
    commits, sources, executables = prepare_revisions(args.refs, args.source, args.cache.resolve(), args.skip_build)
    if args.build_only:
        return

    input_bytes = fixture.stat().st_size
    cases = [(ref, workers) for ref in executables for workers in args.workers]
    expected, samples = collect_samples(fixture, executables, cases, args)
    summary = summarize(cases, samples, input_bytes)
    if args.output:
        report = dict(file=str(fixture), input_bytes=input_bytes, commits=commits, rounds=args.rounds,
                      rows=expected[0], fields=expected[1], seed=args.seed, summary=summary, samples=samples)
        if sources:
            report["sources"] = sources
        args.output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
