# Read-ahead experiment

Read-ahead reduced peak working set by roughly one third on the 25-million-row
quoted fixture, but throughput gains depended on the workload and worker
count. The regular row reader slowed down on that fixture, and some multiline
cases slowed down by more than 7%. The vehicle tuner also showed consistently
slower chunk and bound reads. The experiment was retired because the smaller
batches and extra scheduling did not yield a repeatable throughput gain across
workloads.

## Measured cases

Times and peak working sets are medians. Each case ran in a fresh process after
one warmup. The quoted fixture used five shuffled rounds, and the clean and
multiline fixtures used three. The host was a Windows 11 Core i5-12400 with
32 GiB RAM and the Balanced power scheme. The x64 Release build used MSVC
19.51.36260, C++20, /O2, AVX2, and Google Benchmark 1.8.5. Peaks include
resident mapped pages and other process memory in addition to parser buffers.

| Fixture | Checksum and read path | Parser workers | Seconds off → on | Peak MiB off → on |
|---|---|---:|---:|---:|
| Quoted, 25M | File order, row reader | 4 | 6.962 → 7.060 | 190.4 → 128.2 |
| Quoted, 25M | File order, row reader | 12 | 5.839 → 6.085 | 512.3 → 326.8 |
| Quoted, 25M | File order, direct chunk | 4 | 8.719 → 8.407 | 197.2 → 129.6 |
| Quoted, 25M | File order, direct chunk | 12 | 7.728 → 7.646 | 519.6 → 328.8 |
| Quoted, 25M | Per-column hashes, chunk | 12 | 4.927 → 5.008 | 514.3 → 329.1 |
| Clean, 2.5M | Per-column hashes, chunk | 12 | 0.427 → 0.379 | 408.2 → 274.8 |
| Multiline, 2.5M | File order, direct chunk | 4 | 0.928 → 0.850 | 184.9 → 119.7 |
| Multiline, 2.5M | File order, direct chunk | 8 | 0.814 → 0.912 | 332.4 → 216.5 |
| Multiline, 2.5M | Per-column hashes, chunk | 12 | 0.539 → 0.579 | 433.2 → 311.4 |

The Rust oracle verified row counts and the FNV-1a digests for both file-order
and independent per-column hashes. The full JSON includes the remaining
configurations, exact fixture sizes, per-pass times and peaks, and paired
round counts. [Quoted samples](../checksum/results/chunk_apply_checksum_quoted_25m.json) ·
[Clean samples](../checksum/results/chunk_apply_checksum_clean_2_5m.json) ·
[Multiline samples](../checksum/results/chunk_apply_checksum_multiline_2_5m.json)

The vehicle tuner measured 426,880 rows and 1,447,955,215 bytes over three
interleaved MSVC Release runs on the same CPU. Both settings used the same
persistent coordinator and an explicit 10,000,000-byte total input budget.
Chunk reads returned up to 50,000 rows per call, and bound reads assigned the
first physical column to a string.

| Tuner workflow | Parser workers | Median seconds off → on |
|---|---:|---:|
| Chunk | 4 | 0.882 → 1.024 |
| Chunk | 12 | 0.867 → 1.296 |
| Bound | 4 | 0.727 → 0.800 |
| Bound | 12 | 0.667 → 0.944 |

At 12 workers the tuner reported 3,480 speculative slices with read-ahead
enabled and 1,738 with demand-only scheduling.

## Implementation

- `CSVFormat::read_ahead(bool)` defaulted to off. Runtime threading enabled
  the opt-in mode for ordinary and bound reads. The checksum benchmark disabled
  threading for its one-worker baseline.
- Both modes shared the reader coordinator and parser worker pool. The source
  window used the existing input budget of 10,000,000 bytes per worker unless
  an explicit chunk size fixed the total for the reader.
- On demand, the driver tried to publish a leading batch from half the
  physical window budget, with a four-byte minimum. It retained the suffix
  at the last complete record boundary. If the first slice had no complete
  record, the same demand pass retried with the whole window.
- Consuming the last queued scalar record or detaching the last queued batch
  could trigger an ahead job. The consumer joined the producer before
  rechecking the queue, retained suffix, and failure state. It then reused the
  coordinator to parse buffered records while the caller consumed its batch.
- Ahead jobs processed only the held suffix. Demand alone could map more
  bytes, refill a live stream, or probe for EOF. Ahead carried an incomplete
  trailing record into the next demand refill. Launch failures were reported
  when the caller requested another batch.

## Reproduce

Use a disposable checkout of `94206ee0781cc464a9d220e962e3a0d3558f506a`
for the measured implementation. From a disposable checkout of `3e88dc8e`,
the archived patch restores the scheduler,
tuner, tests, and paired runner if the original commit is unavailable.
[Restoration patch](read_ahead.patch)

```powershell
git apply --check benchmarks/experiments/read_ahead.patch
git apply benchmarks/experiments/read_ahead.patch
```

Run the remaining commands from the checkout with the experiment enabled.
The Rust crate and runner use their historical paths.
They use the same fixture generator and checksum parameters as the archived
samples.

```powershell
cmake -S benchmarks -B build/ahead-bench -DCSV_ENABLE_THREADS=ON -DCSV_FORCE_AVX2=ON `
  -DCSV_BENCH_FETCH_GLAZE=OFF -DCSV_BENCH_FETCH_FAST_CPP_CSV_PARSER=OFF -DCSV_BENCH_FETCH_RAPIDCSV=OFF
cmake --build build/ahead-bench --config Release --target csv_parser_multi_pass_bench
cargo build --release --locked --manifest-path benchmarks/rust-csv/Cargo.toml --target-dir build/checksum-oracle
$exe = "build/ahead-bench/Release/csv_parser_multi_pass_bench.exe"
$oracle = "build/checksum-oracle/release/rust-csv-bench.exe"
$runner = "benchmarks/scripts/compare_chunk_apply_checksum.py"
$data = "build/rust-comparison-data"

$quoted = "$data/bench_8col_quoted_25000000_rows_standard.csv"
$clean = "$data/bench_8col_clean_2500000_rows_standard.csv"
$multiline = "$data/bench_8col_multiline_2500000_rows_standard.csv"
python benchmarks/scripts/generate_8col_dataset.py $quoted --rows 25000000 --profile quoted --row-shape standard
python benchmarks/scripts/generate_8col_dataset.py $clean --rows 2500000 --profile clean --row-shape standard
python benchmarks/scripts/generate_8col_dataset.py $multiline --rows 2500000 --profile multiline --row-shape standard

python $runner $exe $oracle $quoted build/ahead-quoted.json --expected-rows 25000000 --expected-row-checksum 0xaa191d605448819e --workers 1 4 12 --ordered-chunk direct --runs 5
python $runner $exe $oracle $clean build/ahead-clean.json --expected-rows 2500000 --expected-row-checksum 0x677031a15871fa60 --workers 1 4 12 --ordered-chunk direct --runs 3
python $runner $exe $oracle $multiline build/ahead-multiline.json --expected-rows 2500000 --expected-row-checksum 0xe9f3e72246502e78 --workers 1 4 8 12 --ordered-chunk both --runs 3
```

For the tuner, use version 7 of the
[Craigslist Used Cars data](https://www.kaggle.com/austinreese/craigslist-cartrucks-data/version/7)
and run the chunk and bound workflows separately.

```powershell
cmake -S . -B build/ahead-tuning -DCSV_DEVELOPER=ON -DCSV_BUILD_PROGRAMS=ON
cmake --build build/ahead-tuning --config Release --target csv_tuning
$tuner = "build/ahead-tuning/programs/Release/csv_tuning.exe"
& $tuner vehicles.csv --workflow chunk --batch-rows 50000 --read-ahead both --chunks 10000000 --threads 4,12 --passes 3
& $tuner vehicles.csv --workflow bound --read-ahead both --chunks 10000000 --threads 4,12 --passes 3
```
