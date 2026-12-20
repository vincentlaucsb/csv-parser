# First coordinator optimization for small CSVs

This historical measurement covers the [ordinary-row change](coordinator.patch).
The [current preview design](preview.md) also covers bound reads.

On the 300-value inputs, default filename reads took **48–54 µs** with
format guessing. The baseline took 170–209 µs. The implementation allocates
the ordinary row queue once, after the parser has resolved the preview and
worker count. If the preview contains the whole input and there is one
parser worker, the caller parses the rows synchronously. Bound reads
retain their existing scheduling policy.

This comparison uses the first coordinator implementation against
`3842813f6a1969945d4b896262c92c830e230e6d`. It excludes the delimiter and
batching patches from the [exploratory study](README.md). The reader can
now finish parsing a complete preview before returning the first row.
The measurements below cover full reads only.

## Small files

Default scheduling with guessed format, warm cache. Median µs per read and
median paired throughput change over two runs of 12 pairs each.

| Data rows × columns | Bytes | Filename µs, base → change | Throughput | Stream µs, base → change | Throughput |
|---|---:|---:|---:|---:|---:|
| 100 × 3 | 1,202 | 209 → 54 | +257% | 205 → 55 | +268% |
| 10 × 30 | 1,213 | 170 → 48 | +247% | 164 → 46 | +254% |
| 750 × 8 quoted | 59,377 | 739 → 429 | +66% | 705 → 416 | +67% |
| 3,000 × 8 multiline | 252,969 | 2,309 → 1,586 | +47% | 2,430 → 1,583 | +51% |
| 8,400 × 8 clean | 445,029 | 4,367 → 2,725 | +55% | 3,998 → 2,601 | +60% |
| 10,800 × 8 quoted | 884,990 | 6,268 → 6,078 | +1%\* | 6,377 → 6,509 | −2%\* |

An asterisk marks a result whose direction changed between run orders or
repetitions. The largest fixture exceeds the 500,000-byte preview and keeps
the coordinator. With an explicit comma and header, the two tiny filename
cases took 38–39 µs, down from 160–186 µs.

The two 300-value fixtures and the 59 KB fixture produced zero speculative
chunks even when configured for four workers. In that forced configuration
two guessed-format results slowed consistently, by 3.1% for the 10 × 30
file and 2.3% for the 59 KB stream. Neither uses the new local queue.
For the three larger inputs, the forced runs processed 2, 4 and 7–8 chunks.
All decreases with active speculation and all synchronous decreases were
sensitive to run order or repetition.

[Small-file pairs](results/coordinator.json) and [second run](results/coordinator_repeat.json)
include the verification checksums, workers and chunks for each setting.

## Large-file regressions

The [first matrix](results/regression.json) and [repeat](results/regression_repeat.json)
each contain six measured pairs per case. These are the repository's
`mmap_count_rows_workers` and `checksum_row_8col` benchmarks, with an explicit
comma and header. One worker runs synchronously. Four and twelve workers
use a zero speculation threshold with the automatic input budget.

Each cell shows baseline → current MB/s, calculated from median time, and
the median paired throughput change. The two statistics can differ. No
decrease kept the same sign in both orders of both runs. The negative
medians still warrant attention, especially the 5M multiline cases. At 12
workers those lost 2.7% and 1.9% in the two runs, with a change in direction
by run order in the first. The quoted checksum losses from the first run
reversed in the second. These results do not establish a large-file speedup.

| Profile | Workload | Rows | 1 worker | 4 workers | 12 workers |
|---|---|---:|---:|---:|---:|
| Clean | Count | 500K | 387 → 377 (-3.6%\*) | 544 → 566 (+4.4%\*) | 579 → 584 (+3.5%\*) |
| Clean | Checksum | 500K | 208 → 216 (+2.8%\*) | 278 → 283 (+1.8%\*) | 282 → 279 (-1.2%\*) |
| Clean | Count | 5M | 413 → 420 (+0.2%\*) | 670 → 656 (-2.3%\*) | 842 → 910 (+5.2%) |
| Quoted | Count | 500K | 386 → 428 (+10.7%) | 499 → 529 (+6.5%\*) | 708 → 706 (+4.3%\*) |
| Quoted | Checksum | 500K | 261 → 257 (-1.3%\*) | 320 → 317 (+0.5%\*) | 349 → 352 (+0.4%\*) |
| Quoted | Count | 5M | 439 → 447 (+4.3%\*) | 688 → 702 (+1.4%\*) | 916 → 886 (-2.9%\*) |
| Multiline | Count | 500K | 457 → 474 (+2.3%) | 422 → 426 (+1.7%\*) | 587 → 611 (+5.5%\*) |
| Multiline | Checksum | 500K | 264 → 271 (+1.9%\*) | 320 → 323 (+2.1%) | 356 → 361 (+2.2%\*) |
| Multiline | Count | 5M | 449 → 436 (-1.6%\*) | 662 → 647 (-1.1%\*) | 949 → 902 (-2.2%\*) |

Every count matched the expected rows and eight fields per row. Parallel
count runs reported 3–8 speculative chunks for 500K rows and 60–89 for 5M.
The synchronous runs reported zero. The checksum benchmark reports workers
and digests. All digests matched the baseline across worker counts and
repeats. The quoted digest also matched the archived
[queue benchmark](../read/reader_queue.md).

## Background coordinator control

A separate [eight-pair run](results/background.json) used 500,000 quoted
rows (42,478,074 bytes). The default reader used a coordinator and processed
zero speculative chunks. This checks the path that still needs the shared
queue when speculation is inactive. The synchronous mode used
`threading(false)`. Each number is the change against the same mode in
the baseline.

| Input | Default, explicit | Default, guessed | Synchronous, explicit | Synchronous, guessed |
|---|---:|---:|---:|---:|
| Filename | −0.3%\* | −0.9% | −2.0% | +2.6% |
| Stream | −1.1%\* | +1.5%\* | −0.2%\* | +0.4%\* |

The stream results varied with run order. The largest observed change for
the default filename reader was −0.9%.

A [ten-pair clean control](results/background_clean.json) followed up
the 500K clean count loss. With an explicit format, synchronous filename
throughput fell 2.2% by paired median, even though the separate median
time improved from 66.8 to 63.0 ms. This is a possible small serial cost.
The corresponding default read changed by +0.6% with mixed signs.
Synchronous guessed-format stream reads lost 4.5% in this control.
All four default clean cases were within 2.8% of baseline.

## Method and reproduction

Windows 11 Home build 26300, Core i5-12400 (6 cores, 12 logical CPUs),
MSVC 19.51.36260 x64 Release, C++20, AVX2, `/O2 /MD /EHsc`, threads and
exceptions enabled. MSVC parallel compilation used `/MP` for the original
small-file binary, `/MP6` for the baseline Google Benchmark targets and
`/MP4` for the implementation. These settings control build concurrency.
All binaries used the same optimization and instruction set flags.

Both builds warmed the files before measurement. Each pair runs the same
workload in alternating order. Case order is shuffled each round. Timing
includes open, reader setup, any inference, reading, and destruction.
It excludes process startup. Changes are medians of
`100 × (baseline time / candidate time − 1)` across equal-work pairs.
The small harness checks decoded fields against Python before timing
and verifies counts after each timed batch. The Google Benchmark 1.8.5
cases each time one complete pass per process. Counts include all
data fields, and the checksum case hashes them in order during timing.

Run from this worktree in PowerShell with fresh build and baseline
directories. The baseline needs the new benchmark target and its source.
Use other output labels to avoid overwriting the archived samples.

```powershell
$case = 'benchmarks/internal/small_files'
git worktree add --detach build/ref 3842813f6a1969945d4b896262c92c830e230e6d
Copy-Item benchmarks/CMakeLists.txt build/ref/benchmarks/
Copy-Item benchmarks/shared/small_file_record.hpp build/ref/benchmarks/shared/
New-Item -ItemType Directory -Path "build/ref/$case"
Copy-Item "$case/read.cpp" "build/ref/$case/"
New-Item -ItemType Directory -Force -Path build/small
foreach ($label in 'base','head') {
    $source = if ($label -eq 'base') { 'build/ref' } else { '.' }
    $bin = if ($label -eq 'base') { 'base' } else { 'coordinator' }
    cmake -S "$source/benchmarks" -B "build/reg-$label" -DCSV_BENCH_INTERNAL_ONLY=ON "-DCMAKE_CXX_FLAGS=/EHsc /MP4"
    cmake --build "build/reg-$label" --config Release --target csv_parser_small_files csv_parser_read_bench csv_parser_multi_pass_bench
    Copy-Item "build/reg-$label/Release/csv_parser_small_files.exe" "build/small/$bin.exe"
}
$data = 'build/benchmarks/data'
foreach ($profile in 'clean','quoted','multiline') {
    foreach ($rows in 500000,5000000) {
        python benchmarks/scripts/generate_8col_dataset.py "$data/bench_8col_${profile}_${rows}_rows_standard.csv" --rows $rows --profile $profile
    }
}
python "$case/run.py" coordinator coordinator --rounds 12 --ms 10
python "$case/run.py" coordinator_repeat coordinator --rounds 12 --ms 10 --seed 1220
python "$case/regression.py" regression $data 1220
python "$case/run.py" background coordinator --rounds 8 --input "$data/bench_8col_quoted_500000_rows_standard.csv"
python "$case/regression.py" regression_repeat $data 376
python "$case/run.py" background_clean coordinator --rounds 10 --seed 1220 --input "$data/bench_8col_clean_500000_rows_standard.csv"
python "$case/summarize.py" coordinator background background_clean
python "$case/regression.py" regression regression_repeat
```
