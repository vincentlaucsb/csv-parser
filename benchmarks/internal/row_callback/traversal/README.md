# Member traversal and stopping costs

Windows 11 desktop, Intel Core i5-12400, MSVC 19.51 x64, C++20,
`/O2 /Ob2 /GS- /DNDEBUG /MD /EHsc /arch:AVX2`, threads and bundled
fast_float. Each standard eight-column file has five million data rows.
The readers used comma, double quote, header zero and strict width checks.
One worker ran synchronously on logical CPU 6. At 4 and 12 workers the
speculation threshold was zero and the original affinity was restored.

## Matched beta comparison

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
