# Reading complete previews

The file and stream adapters return their first owned `CSVSourceWindow`.
The driver uses its `exhausted` flag and resolved worker count to choose
one scheduling mode for ordinary and bound reads. A complete preview
with one worker needs no further source I/O or coordinator. Opening the
reader still leaves data records available for the requested read API.
When the caller requests multiple active parser workers, the shared queue
remains available for speculative chunks.

This comparison starts from the [first coordinator implementation](coordinator.md)
on `3842813f6a1969945d4b896262c92c830e230e6d`. It already handled ordinary
rows locally on complete single-worker previews. The current change removes
66 net lines of library code relative to that baseline.

## Default small-file reads

Guessed format, warm cache. Each cell gives median µs before → after and
median paired throughput change. Bound reads select the first three columns
as string views. Ordinary reads count rows and fields. Each workload ran
twice with ten balanced pairs per input and API. An asterisk means the
direction varied with run order or repetition.

| Fixture | Bytes | Bound filename | Bound stream | Ordinary filename | Ordinary stream |
|---|---:|---:|---:|---:|---:|
| 100 × 3 | 1,202 | 202 → 55 (+266%) | 194 → 55 (+258%) | 58 → 59 (−2%\*) | 54 → 53 (+3%\*) |
| 10 × 30 | 1,213 | 170 → 49 (+230%) | 171 → 47 (+264%) | 47 → 48 (+2%\*) | 47 → 47 (−1%\*) |
| Quoted | 59,377 | 569 → 391 (+46%) | 579 → 384 (+52%) | 445 → 421 (+1%\*) | 430 → 427 (0%\*) |
| Multiline | 252,969 | 1,796 → 1,459 (+23%) | 1,748 → 1,470 (+22%) | 1,616 → 1,599 (0%\*) | 1,709 → 1,578 (+6%\*) |
| Clean | 445,029 | 3,112 → 2,344 (+32%) | 3,242 → 2,414 (+32%) | 2,652 → 2,687 (−6%\*) | 2,711 → 2,735 (0%\*) |
| Quoted | 884,990 | 4,269 → 4,373 (+2%\*) | 4,678 → 4,501 (0%\*) | 6,264 → 6,373 (−2%) | 6,199 → 6,254 (+1%\*) |

The 884,990-byte fixture exceeds the preview cap. Its default reads still
use the coordinator. All checks against Python's decoded values passed.
The [bound samples](results/preview_bindings.json), [bound repeat](results/preview_bindings_repeat.json),
[ordinary samples](results/preview_ordinary.json) and [ordinary repeat](results/preview_ordinary_repeat.json)
include explicit and guessed formats. The ordinary runs include synchronous
and forced four-worker controls.


A [longer follow-up](results/preview_control.json) ran 12 additional pairs
per ordinary case. The quoted 885 KB filename case lost 0.6% with default
settings after losing 2.1% in the main comparison. The 253 KB multiline
filename case with an explicit format and four workers lost 4.8% in the
main runs and 2.2% in the follow-up, where the sign varied by run order.
The clean 445 KB default filename result was also order-sensitive (−1.9%
in the follow-up). None of the synchronous drops held across both main
runs and both orders.

## Large-file regression benchmarks

The [first run](results/preview_regression.json) and
[repeat](results/preview_regression_repeat.json) each used six balanced
pairs per case after warmup. Both benchmarks use the filename API with
an explicit comma delimiter and header. One worker runs synchronously.
Four and twelve use a zero speculation threshold. The table shows MB/s
from median times and the median paired throughput change. An asterisk
marks a change of direction between orders or runs within this table.

Every row and field count matched. Parallel count cases processed 3–8
speculative chunks for 500K rows and 60–89 for 5M. Synchronous counts
processed zero. The ordered digests matched across builds, workers and
repetitions. All 5M count results and all 500K checksum results varied
in direction.

| Profile | Workload | Rows | 1 worker | 4 workers | 12 workers |
|---|---|---:|---:|---:|---:|
| Clean | Count | 500K | 403 → 385 (-4.8%) | 547 → 575 (+9.3%) | 599 → 572 (-1.9%\*) |
| Clean | Checksum | 500K | 230 → 232 (+0.1%\*) | 290 → 287 (-0.9%\*) | 291 → 291 (+0.2%\*) |
| Clean | Count | 5M | 425 → 430 (+0.3%\*) | 676 → 665 (-0.1%\*) | 923 → 922 (+0.1%\*) |
| Quoted | Count | 500K | 441 → 441 (+0.1%\*) | 538 → 553 (+2.5%\*) | 791 → 782 (+0.1%\*) |
| Quoted | Checksum | 500K | 264 → 269 (+1.0%\*) | 333 → 330 (+0.8%\*) | 366 → 362 (+0.1%\*) |
| Quoted | Count | 5M | 458 → 450 (-1.3%\*) | 722 → 704 (-1.8%\*) | 915 → 934 (-0.7%\*) |
| Multiline | Count | 500K | 452 → 436 (-1.3%\*) | 424 → 416 (-1.1%) | 622 → 598 (-1.4%\*) |
| Multiline | Checksum | 500K | 267 → 272 (-0.1%\*) | 323 → 326 (+0.9%\*) | 361 → 367 (+4.0%\*) |
| Multiline | Count | 5M | 475 → 460 (-1.7%\*) | 678 → 677 (-0.5%\*) | 956 → 979 (+0.7%\*) |

A separate [20-pair count check](results/preview_counts.json) repeated
all three 500K profiles. Synchronous clean throughput again decreased,
by 4.2% (405 → 382 MB/s) following 4.8% in the main runs. The clean
four-worker gain reversed to −3.7%. The multiline four-worker decrease
was 1.9% but varied by order. Synchronous multiline counts lost 5.1%
in the check, though direction varied in the main runs. The clearest
regression is the synchronous clean case. These files all exceed the
preview limit and use the usual refill path.

## Synchronous shortcut experiment

I also tried restoring the old four-line branch that bypassed the scheduler
for local queues. Against the [original coordinator](results/preview_sync_vs_before.json)
it narrowed the 500K clean synchronous gap to 0.7% (order-sensitive).
But all three 12-worker counts fell by 3.8–4.3% in that 20-pair run.
Parallel reads use a shared queue and never enter the shortcut, so these
timings cannot isolate the cost of executing that branch.

The [direct comparison](results/preview_sync.json) and
[repeat](results/preview_sync_repeat.json) use the restored shortcut
as the baseline and the simpler implementation as the candidate.
With one worker on clean data, the simpler implementation lost 3.1%
in the first comparison and gained 0.6% in the second. Across 40
pairs it lost 1.4% on quoted data with four workers and gained 2.4%
on multiline data with twelve. All other directions varied. I kept the
simpler implementation because the shortcut did not reliably recover
the synchronous loss and the parallel results were mixed.

## Reproduction

Use the [same machine settings, timing boundaries, and data generator](coordinator.md#method-and-reproduction)
as the first study. MSVC 19.51 Release, C++20, AVX2, `/O2 /MD /EHsc /MP4`,
threads and exceptions on. Windows 11 build 26300, Core i5-12400.
The throughput changes are medians of `100 × (before time / after time − 1)`
across equal-work pairs. They can differ from ratios of median times.

Run in PowerShell from the repository root with fresh output directories.
Set `$data` to the directory of six standard fixtures from the first study.

```powershell
$case = 'benchmarks/internal/small_files'
$data = 'build/benchmarks/data'
git worktree add --detach build/preview-ref 3842813f6a1969945d4b896262c92c830e230e6d
git -C build/preview-ref apply (Resolve-Path "$case/coordinator.patch").Path
Copy-Item benchmarks/CMakeLists.txt build/preview-ref/benchmarks/
Copy-Item benchmarks/shared/small_file_record.hpp build/preview-ref/benchmarks/shared/
New-Item -ItemType Directory "build/preview-ref/$case"
Copy-Item "$case/read.cpp" "build/preview-ref/$case/"
New-Item -ItemType Directory -Force build/small
foreach ($label in 'before','head') {
    $source = if ($label -eq 'before') { 'build/preview-ref' } else { '.' }
    $bin = if ($label -eq 'before') { 'before' } else { 'after' }
    cmake -S "$source/benchmarks" -B "build/reg-$label" -DCSV_BENCH_INTERNAL_ONLY=ON "-DCMAKE_CXX_FLAGS=/EHsc /MP4"
    cmake --build "build/reg-$label" --config Release --target csv_parser_small_files csv_parser_read_bench csv_parser_multi_pass_bench
    Copy-Item "build/reg-$label/Release/csv_parser_small_files.exe" "build/small/$bin.exe"
}
foreach ($kind in 'bindings','ordinary') {
    $flags = @()
    if ($kind -eq 'bindings') { $flags += '--bound' }
    foreach ($seed in 376,1220) {
        $label = "preview_$kind"
        if ($seed -eq 1220) { $label += '_repeat' }
        python "$case/run.py" $label after --baseline before --rounds 10 --ms 8 --seed $seed @flags
    }
}
python "$case/summarize.py" preview_bindings preview_ordinary
python "$case/regression.py" preview_regression $data 1220 before
python "$case/regression.py" preview_regression_repeat $data 376 before
python "$case/regression.py" preview_regression preview_regression_repeat
python "$case/run.py" preview_control after --baseline before --rounds 12 --ms 15 --seed 123
python "$case/summarize.py" preview_control
python "$case/regression.py" preview_counts $data 123 before --count-control
```

For the scheduling experiment, copy the current sources into an isolated
directory. In its `CSVReader::request_rows`, insert the following block
immediately before `read_scheduler_.run`, then build the row-count target.

```cpp
if (!queue.shared()) {
    parse();
    return true;
}
```

```powershell
cmake -S build/sync-ref/benchmarks -B build/reg-sync -DCSV_BENCH_INTERNAL_ONLY=ON "-DCMAKE_CXX_FLAGS=/EHsc /MP4"
cmake --build build/reg-sync --config Release --target csv_parser_read_bench
python "$case/regression.py" preview_sync $data 123 sync --count-control
python "$case/regression.py" preview_sync_vs_before $data 376 before sync --count-control
python "$case/regression.py" preview_sync_repeat $data 1220 sync --count-control
python "$case/regression.py" preview_sync preview_sync_repeat
```
