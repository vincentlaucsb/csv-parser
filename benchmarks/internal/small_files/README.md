# Small CSV reads on Windows

See the [hybrid scanner measurements](field_cursor/README.md),
the [ordered vector comparison](ordered.md),
the [current preview design](preview.md) and the
[first coordinator optimization](coordinator.md). The study below
records the earlier experiments against the unmodified library.

**For 300 values, most of the gain came from avoiding a background thread.**
With unmodified csv-parser, `CSVFormat::guess_csv().threading(false)`
took 50–56 µs per filename read on the two smallest fixtures. Setting
`CSVFormat().delimiter(',').header_row(0).threading(false)` took 38–39 µs
when the format was known. Both figures include opening and closing the file.

## Combined experiment

All three patches together, with default scheduling and guessed format.
Times are median µs per read across two runs of 12 pairs each. The throughput
change is the median of `100 × (baseline time / candidate time − 1)` for
each equal-work pair. It can differ from the ratio of the displayed medians.

| Data rows × columns | Bytes | Filename µs, base → combined | Throughput | Stream µs, base → combined | Throughput |
|---|---:|---:|---:|---:|---:|
| 100 × 3 numeric | 1,202 | 217 → 50 | +337% | 217 → 50 | +339% |
| 10 × 30 numeric | 1,213 | 170 → 46 | +271% | 190 → 49 | +271% |
| 750 × 8 quoted | 59,377 | 730 → 332 | +125% | 741 → 319 | +134% |
| 3,000 × 8 multiline | 252,969 | 2,462 → 1,191 | +105% | 2,523 → 1,243 | +103% |
| 8,400 × 8 clean | 445,029 | 4,186 → 2,347 | +76% | 4,449 → 2,451 | +90% |
| 10,800 × 8 quoted | 884,990 | 6,826 → 4,022 | +58% | 6,327 → 4,093 | +59% |

## What helped

Each patch was also measured separately against the same library revision
in two runs of 10 pairs each. The table shows default filename throughput
changes with format guessing. Asterisks indicate inconclusive results
where the direction depended on the run or which binary went first.

| Bytes | [Local queue](local.patch) | [Delimiter scoring](guess.patch) | [Queue batching](batch.patch) |
|---:|---:|---:|---:|
| 1,202 | +266% | +9%* | +8% |
| 1,213 | +272% | +2%* | −4%* |
| 59,377 | +62% | +15% | +19% |
| 252,969 | +44% | +29% | +30% |
| 445,029 | +47% | +5%* | +32% |
| 884,990 | −2%* | +12% | +31% |

1. **Local queue** runs ordinary reads on the caller when the initial
   preview contains the whole input and there is one parser worker.
   This avoids thread startup and synchronized row handoff. It also
   changes when the first row is available, since the caller parses
   the buffered data before returning. The preview cap is 500,000 bytes.
2. **Delimiter scoring** scores just the first absent delimiter. Other
   absent candidates see the same data and cannot win a tie. Validation
   still runs for each candidate. These fixtures lack all four alternate
   delimiters, a favorable case. Inputs containing all candidates still
   need full scoring and incur extra searches.
3. **Queue batching** groups up to 64 consecutive pushes under the existing
   queue lock, reserving space for 64 entries per new batch. Each push
   still takes the lock. The consumer can take multiple rows at once.
   This trades more space for short batches against fewer allocations
   and consumer lock acquisitions. With the local queue enabled, this
   change mainly helps inputs larger than the preview.

For tiny inputs, prioritize the local queue. The patches remain experiments.
The timing covers a full drain. First-row latency, peak memory, bound
reads and large-file performance remain unmeasured.

## Synchronous and parallel reads

Default runs processed **zero speculative chunks**. The default threshold
is 50 MiB. The stream reader reported 12 workers on the largest fixture
because its size was unknown at construction. It still used no speculative
chunks. The forced setting used four workers, a zero speculation threshold,
and an explicit 512,000-byte window. The 128,000-byte slices left the
three smallest fixtures with no speculative work even then.

Combined experiment with guessed format, ordered by input size.
Each percentage compares the same scheduling mode across builds.

| Bytes | Sync filename | Sync stream | Forced 4 filename | Forced 4 stream | Speculative chunks, filename / stream |
|---:|---:|---:|---:|---:|---:|
| 1,202 | +16% | +12% | +9% | +16% | 0 / 0 |
| 1,213 | +5% | +6% | +3% | +5%* | 0 / 0 |
| 59,377 | +39% | +30% | +48% | +47% | 0 / 0 |
| 252,969 | +42% | +39% | +28% | +29% | 2 / 2 |
| 445,029 | +20% | +21% | +17% | +13% | 4 / 4 |
| 884,990 | +23% | +21% | +21% | +13% | 8 / 7 |

With an explicit format, two forced four-worker cases lost throughput in
both repetitions and both run orders. Clean filename reads lost 6.1%
and multiline stream reads lost 3.4%. The individual patches did not
reliably isolate the cause. Explicit synchronous results ranged from
−5.7% to +3.7%. All negative synchronous results changed direction with
run order or repetition. The scripts below print all 72 cases per build.

## Measurement conditions

- Windows 11 Home 10.0.26300, Core i5-12400, 6 cores and 12 logical CPUs.
  MSVC 19.51.36260 x64 Release, C++20, `/O2 /MD /EHsc /arch:AVX2 /MP`,
  AVX2 scanner, threads enabled.
- Warm filesystem cache. Repeated opens in persistent processes.
  Timing covers the filename or binary `ifstream` open, reader setup
  including any inference, streaming row and field counts, reader
  destruction and file close. Format construction, process startup,
  verification, diagnostics and result printing are outside the timer.
- Each case verifies ordered decoded values against Python's CSV reader
  with a 64-bit FNV-1a checksum before timing. Every batch checks total
  rows and fields. All checks passed. The header is excluded. Tiny
  inputs contain integers 1 through 300. Larger inputs use the standard
  [eight-column generator](../../scripts/generate_8col_dataset.py).
- After verification and a calibration batch, the runner shuffles cases
  each round and alternates which binary runs first within each case.
  Both sides read each file equally often. [Raw results](results/)
  include file hashes, counts, diagnostics and the initial baseline.
  The regression measurements followed the exploratory study.

## Reproduction

Use the benchmark files in this worktree with the library at `3842813f6a1969945d4b896262c92c830e230e6d`.
Run in PowerShell from the repository root with a clean `include/` tree.
Each patch applies independently. The combined build applies all three.

```powershell
$case = "benchmarks/internal/small_files"
cmake -S benchmarks -B build/small -DCSV_BENCH_SMOKE_ONLY=ON "-DCMAKE_CXX_FLAGS=/EHsc /MP" -DCSV_ENABLE_EXCEPTIONS=ON

function Build-SmallFileCase($label, $changes) {
    $patches = @($changes | ForEach-Object { "$case/$_.patch" })
    if ($patches.Count) {
        git apply @patches
        if ($LASTEXITCODE) { throw "Could not apply $label" }
    }
    try {
        cmake --build build/small --config Release --target csv_parser_small_files
        if ($LASTEXITCODE) { throw "Could not build $label" }
        Copy-Item build/small/Release/csv_parser_small_files.exe "build/small/$label.exe"
    } finally {
        if ($patches.Count) {
            git apply -R @patches
            if ($LASTEXITCODE) { throw "Could not revert $label" }
        }
    }
}

Build-SmallFileCase base @()
$changes = @("local", "guess", "batch")
foreach ($label in $changes) { Build-SmallFileCase $label @($label) }
Build-SmallFileCase combined $changes

python "$case/run.py" initial --rounds 4 --ms 4
foreach ($label in $changes) { python "$case/run.py" $label $label }
python "$case/run.py" combined combined --rounds 12 --ms 12
python "$case/run.py" repeat combined --rounds 12 --ms 12 --seed 1220
foreach ($label in $changes) {
    python "$case/run.py" "${label}_repeat" $label --seed 1220
}
python "$case/summarize.py" local guess batch combined
```

The runner regenerates the fixtures and writes to `results/<name>.json`.
Choose other output names to keep the archived samples.
Each `ns` entry records total batch nanoseconds in execution order.
Divide by `repeats` for a single read. The two values under `verified` are
the worker count reported by the reader and speculative chunks processed.
The summary pools the paired runs and marks changes in direction across run orders or repetitions with `*`.
