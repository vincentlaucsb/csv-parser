# Member traversal and stopping costs

Windows 11 desktop, Intel Core i5-12400, MSVC 19.51 x64, C++20,
`/O2 /Ob2 /GS- /DNDEBUG /MD /EHsc /arch:AVX2`, threads and bundled
fast_float. Each standard eight-column file has five million data rows.
The readers used comma, double quote, header zero and strict width checks.
One worker ran synchronously on logical CPU 6. At 4 and 12 workers the
speculation threshold was zero and the original affinity was restored.

## Release comparison against master

The [raw samples](master.csv) compare v5.10.2 on master (`1ba67e8f`,
`rel5102`), PR #374 (`711461c2`, `rel511`) and SonicSV (`571ed1f8`,
`relSonic`). Master has no row callback. Its baseline is owning
`CSVReader::read_row` with `to_sv_range()`. The PR's owning path uses
the same loop. Other PR modes use `CSVReader::for_each_row`. SonicSV
runs ordered with `parallel_unordered = false`. All modes skip the header
and feed the eight decoded fields by index to the same
[profile aggregator](../../../comparisons/analysis/analysis.cpp).
Stops resume immediately. Times include file open through reader
destruction and exclude process creation and result verification.

Use the standard quoted fixture (431,812,901 bytes, SHA-256
`3918971be12ab3bfc67a1b18529b653eeb8067fa8b5f11d982817566c46eb051`).
At each worker count run each mode once for warmup (round −1). Then
shuffle with Python's `random.Random(511)` on even rounds and reverse
on odd rounds. Run a fresh process per sample. All 216 profiles matched
the Python reference for rows, width, longest record, empty counts,
maximum field lengths and total decoded bytes per column. The last raw
column records the longest record. Speculative chunk counts were
positive for all parallel csv-parser runs and zero for serial runs.

Rates are median decimal MB/s. Gain is the median of
`100 × (master time / measured time − 1)` within each round. MAD is the
median absolute deviation of the gains in percentage points. Wins count
pairs faster than master. Peak working set includes mapped pages and
was sampled only in the warmup process.

| Workers | Mode | MB/s | Gain vs master | MAD | Wins | Peak MiB |
|---:|---|---:|---:|---:|---:|---:|
| 1 | master CSVRow | 436 | — | — | — | 18.6 |
| 1 | PR CSVRow | 513 | +15.3% | 7.2 | 8/8 | 18.6 |
| 1 | PR void | 751 | +73.3% | 4.3 | 8/8 | 14.5 |
| 1 | PR true | 524 | +25.8% | 3.9 | 8/8 | 14.5 |
| 1 | PR empty error | 544 | +24.7% | 2.0 | 8/8 | 14.5 |
| 1 | PR stop 10,000 | 554 | +25.3% | 5.0 | 8/8 | 14.5 |
| 1 | PR stop 100 | 543 | +25.6% | 2.9 | 8/8 | 14.5 |
| 1 | SonicSV ordered | 634 | +45.4% | 2.9 | 8/8 | 416.5 |
| 4 | master CSVRow | 687 | — | — | — | 61.0 |
| 4 | PR CSVRow | 867 | +28.6% | 6.0 | 8/8 | 61.6 |
| 4 | PR void | 1,582 | +130.9% | 5.1 | 8/8 | 76.6 |
| 4 | PR true | 1,041 | +52.6% | 3.5 | 8/8 | 57.0 |
| 4 | PR empty error | 1,071 | +56.5% | 4.7 | 8/8 | 57.2 |
| 4 | PR stop 10,000 | 999 | +44.7% | 2.5 | 8/8 | 63.8 |
| 4 | PR stop 100 | 1,010 | +46.7% | 6.0 | 8/8 | 64.0 |
| 4 | SonicSV ordered | 1,651 | +144.6% | 9.9 | 8/8 | 433.9 |
| 12 | master CSVRow | 929 | — | — | — | 170.8 |
| 12 | PR CSVRow | 1,056 | +15.1% | 3.6 | 8/8 | 170.5 |
| 12 | PR void | 1,592 | +72.2% | 7.1 | 8/8 | 264.4 |
| 12 | PR true | 1,332 | +41.0% | 6.9 | 8/8 | 152.3 |
| 12 | PR empty error | 1,351 | +47.3% | 1.1 | 8/8 | 155.4 |
| 12 | PR stop 10,000 | 1,177 | +26.9% | 3.9 | 8/8 | 158.4 |
| 12 | PR stop 100 | 1,115 | +21.9% | 1.8 | 8/8 | 159.6 |
| 12 | SonicSV ordered | 1,971 | +115.0% | 8.1 | 8/8 | 471.1 |

The PR's owning reader was faster in all eight pairs at every worker
count. Borrowing adds a further benefit here, with the highest csv-parser
rates from unconditional traversal. Its twelve-worker throughput was
nearly flat relative to four workers, while its warmup working set rose
from 77 to 264 MiB. Ordered SonicSV led both parallel medians.

## Historical experiment against the earlier beta

[Process samples](api.csv) and [all medians](api_summary.csv) compare
`visit0` (`5bd26fd0`) and `visit1` (member traversal, before adding a check for a pending worker exception at pipeline startup). One warmup per
variant preceded eight measured pairs. Each two rounds shuffled then
reversed execution order. Times include opening and reading the input
and exclude process startup, printing and verification. Peak working set
is sampled in MiB during warmup only and includes mapped pages. Zero on
timed rows means memory was not sampled.

* `profile` is an unconditional void callback. For `bool`, the original
  callback returned the continue enumerator and the member returned true.
  Both `error` callbacks returned success. `periodic` compares stopping
  every 10,000 rows and resuming against the old uninterrupted continue
  control. The original API couldn't resume. `reader` iterates CSVRows.
* These five modes feed all decoded fields by index through a fixed cell
  array to [Analysis::add](../../../comparisons/analysis/analysis.cpp).
  The runner checks row count, maximum record length, empty counts,
  longest fields and total bytes against a Python reference after timing.
* `trade` collects the existing native Trade struct (owning note, integer
  quantity and double amount) into a vector. This three-of-eight projection
  checks an ordered checksum against the serial baseline outside timing.
  It leaves the dense full-schema path unmeasured. The row and typed
  controls verified speculative activity. Zero callback chunks in this
  series means the original harness had no counter.

Quoted data, median decimal MB/s, beta → member. Gains use the median
paired time ratio minus one. The summary files report median absolute
deviation (MAD) of those gains in percentage points and wins out of eight.

| Workload | 1 worker | 4 workers | 12 workers |
|---|---:|---:|---:|
| Void | 648 → 665 (+2.9%) | 1,260 → 1,272 (+0.7%) | 1,269 → 1,287 (+1.2%) |
| Always continue | 476 → 490 (+5.0%) | 962 → 942 (−2.4%) | 1,107 → 1,133 (+0.7%) |
| Empty CSVError | 509 → 508 (−1.9%) | 959 → 931 (−4.1%) | 1,162 → 1,146 (+0.2%) |
| Stop every 10,000 | 508 → 506 (+0.8%) | 879 → 818 (−5.8%) | 1,128 → 1,007 (−10.7%) |
| CSVRow | 420 → 414 (−1.0%) | 755 → 753 (−0.4%) | 886 → 828 (−3.2%) |
| Trade | 245 → 249 (+1.8%) | 487 → 488 (−0.1%) | 584 → 574 (−1.1%) |

All 972 processes including warmups validated. Across clean, quoted and
multiline inputs the void path changed by −1.4% to +3.0%. Uninterrupted
stoppable callbacks saw losses up to 6.1% on clean input. The largest
ordinary-row loss was 4.1% on clean input at four workers. The native
projection stayed within 2.1% of baseline. These runs include consumption
accounting and checks for pending rows. They cannot isolate either cost.

At twelve workers the quoted void run used about 275 → 254 MiB. The
stoppable control used 151 → 152 MiB and periodic stops used 151 → 159
MiB. Stoppable parallel traversal works on demand. It avoids prefetching
a second window. An early return can keep the current input and its
validated batches alive until the reader advances or is destroyed.

## Cost of choosing a stoppable callback

[Same-build runs](intervals.csv) and [comparisons against owning
rows](intervals_summary.csv) use the [member adapter](../measure.cpp)
with all six modes interleaved. Use the [reproduction commands](../README.md#reproduction)
with five million rows per file. The adapter iterates fields, resumes
immediately after each successful stop, checks `n_rows()` and reports
speculative chunk counts. Each group uses one warmup and eight measured
rounds. Compare modes within a group as absolute rates vary between runs.

All 486 processes validated. Median MB/s by mode follows. Percentages in
the last two columns are paired gains against CSVRow. The timings include
500 or 50,000 stops per file. No application delay was added between calls.

| File | Workers | CSVRow | Void | True | Empty error | Every 10,000 | Every 100 |
|---|---:|---:|---:|---:|---:|---:|---:|
| Quoted | 1 | 471 | 712 | 533 | 530 | 519 (+11.9%) | 514 (+11.0%) |
| Quoted | 4 | 805 | 1,344 | 948 | 952 | 915 (+14.7%) | 907 (+13.2%) |
| Quoted | 12 | 951 | 1,360 | 1,157 | 1,132 | 1,037 (+7.6%) | 1,030 (+6.7%) |
| Clean | 1 | 447 | 736 | 530 | 535 | 547 (+17.3%) | 488 (+6.3%) |
| Clean | 4 | 758 | 1,348 | 932 | 936 | 951 (+25.4%) | 932 (+21.7%) |
| Clean | 12 | 929 | 1,346 | 1,089 | 1,135 | 1,118 (+26.5%) | 1,178 (+29.0%) |
| Multiline | 1 | 486 | 781 | 565 | 566 | 563 (+14.6%) | 549 (+14.1%) |
| Multiline | 4 | 766 | 1,343 | 956 | 924 | 913 (+19.1%) | 913 (+20.2%) |
| Multiline | 12 | 998 | 1,519 | 1,236 | 1,264 | 1,097 (+7.4%) | 1,142 (+16.6%) |

## Interpreting the results

Return void for a full scan. A stoppable callback checks after each row.
Serial parsing uses bounded prefixes instead of the unbounded block
scanner. Parallel parsing still uses the block scanner but requests
windows on demand and joins the producer before returning. A mode change
can reparse the unread suffix. No benchmark here alternates modes in
the timed loop.

Both stop intervals had higher median paired throughput than owning rows
on all nine input and worker combinations in this run. This supports
keeping resumption for consumers that can finish with each row before
returning. It does not establish a general speedup for applications that
must retain or copy the data. The interval comparisons include the cost
of ending and reentering traversal. They do not include application work
between calls.
