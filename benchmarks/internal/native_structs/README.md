# Collecting mapped records and CSVRow objects into vectors

The [Windows desktop study](desktop.md) compares the two estimators,
checks the parallel results and measures direct collection against rust-csv.

On the 2.186 GB quoted fixture, all three methods read all 25 million records
into a single vector. Each element retains a decoded string, an integer and
a double. The iterator case constructs the vector from move iterators over
`rows<T>()`. The chunk case calls `read_chunk(out, out.max_size())` once on
the same reader configuration. The direct vector case uses
`std::vector<Trade>(reader)` and estimates capacity from the file preview.
None of the cases receives the known row count. Timing includes file open,
capacity estimation and reader teardown. Vector destruction and
the independent ordered checksum are outside the timed region.

## AVX2 mask reuse

The reader now saves both the structural mask and the quote mask from each
32-byte block. We compared direct `std::vector<Trade>` collection against
[886cc48](https://github.com/vincentlaucsb/csv-parser/commit/886cc4870083ab1df6325076232bda22b6c504bd),
which already uses the capacity estimator and the original AVX2 skip. The
subsequent desktop and test changes through `99f97f8` left those parser
sources unchanged. The Windows desktop results above predate mask reuse.

Each cell reports the median paired throughput change across ten pairs.
Positive values favor mask reuse. All ordered Trade checksums matched.

| Input | Rows | 1 worker | 4 workers | 12 workers |
| --- | ---: | ---: | ---: | ---: |
| Clean | 500,000 | +2.6% | −41.2% | −1.2% |
| Quoted | 500,000 | +4.5% | +3.9% | +6.9% |
| Multiline | 500,000 | +11.0% | −8.7% | +1.5% |
| Wide multiline | 125,000 | +27.2% | +17.1% | +14.8% |

The four-worker clean result stood out. Individual reads ranged from
69 to 318 ms. A separate 16-pair check interleaved the three cases that
slowed down. The paired change on clean was −0.5% at four workers
(8 of 16 faster) and +2.0% at twelve (10 of 16 faster). Multiline at four
workers changed by +4.8% (10 of 16 faster). The large initial drop did
not repeat. Wide multiline reads showed the most consistent improvement.

The [individual wall times, file hashes and checksums](results/simd_masks.json)
include the initial sweep and the separate rerun. GCC 14.2 on Linux with
`-O3 -DNDEBUG -mavx2`, C++20, bundled fast_float, 9 vCPUs and a Xeon Platinum
8573C. Twelve workers oversubscribe this VM. The clean file split into just
three speculative chunks with either four or twelve workers.

To repeat the comparison, use the eight-column generator with the listed
profiles and standard rows, except for `--profile multiline --row-shape wide`
in the last case. In each fresh process, construct the format with
`trade_collection_format(workers, true)` and time only
`collect_batch<Trade, true>(path, format, workers, &chunks)` with
`steady_clock`. This includes format inference, open and reader teardown.
Verify the result and destroy the vector outside timing. Warm both builds
once for each case. Alternate which build goes first in each pair and take
the median of `100 × (before_ms / after_ms − 1)`. The Google Benchmark
equivalent for the collection path is `BM_csv_parser_collect_trade_vector_guess_8col`.

### Windows desktop confirmation

**Keep AVX2 mask reuse.** The largest gain came from aggregating the vehicle
ID column. The 12-worker run improved by 23.4% and won nine of
ten pairs. On quoted input, explicit vector construction and hashing all
fields improved at every worker count. The two small losses on clean
input did not repeat.

These are median paired throughput changes from `99f97f80` to `30794052`
on Windows 11, i5-12400, MSVC 19.51 x64 Release, C++20, AVX2 and threads
enabled. Both builds used the same benchmark sources and bundled fast_float.

| Workload | Rows | 1 worker | 4 workers | 12 workers |
| --- | ---: | ---: | ---: | ---: |
| Clean, guessed Trade | 500,000 | +6.0% | −1.9% | −0.7% |
| Quoted, guessed Trade | 500,000 | +5.8% | +5.6% | +4.3% |
| Multiline, guessed Trade | 500,000 | +7.8% | +3.9% | +1.3% |
| Wide multiline, guessed Trade | 125,000 | +20.2% | +11.6% | +12.7% |
| Quoted, explicit Trade | 2,500,000 | +8.0% | +7.5% | +2.7% |
| Quoted, all-field checksum | 2,500,000 | +4.2% | +11.9% | +4.0% |
| Vehicle IDs | 426,880 | +65.0% | +47.9% | +23.4% |

A separate ten-pair check used the full 25M quoted fixture. Explicit
Trade collection improved **5.25%, 2.11% and 1.47%** at one, four and
twelve workers, winning 10, 7 and 9 pairs respectively. Both builds
reserved 27,674,512 slots. The 12-worker all-field checksum improved
**4.74%** and won nine pairs. The [README chart run](../../comparisons/native_structs/README.md)
used a separate C++23 build with peer readers. Its 12-worker throughput
fell from 706 to 658 MB/s across sessions, but all four peers also
slowed down. Use the paired runs to assess the effect of mask reuse.

The 500K clean file used just three speculative chunks. In 12 new pairs
at four and twelve workers the changes were +1.9% and +6.5%, with eight
wins each. On 2.5M clean rows the changes at one, four and twelve workers
were +4.3%, +1.1% and +1.7%. The parallel results changed sign by build
order, so treat them as inconclusive. On 2.5M multiline rows, the respective
gains were +7.3%, +5.4% and +6.9%, each winning ten of twelve pairs.

[Paired samples and verification data](results/simd_masks_msvc.json)
include input hashes, individual times, capacities and chunk counts where
available. Use the [desktop build](desktop.md#reproduction-and-data) at
the two commits above. Follow the guessed Trade method above, passing
`false` to `trade_collection_format` for the explicit case. For the other
workloads run `BM_csv_parser_checksum_all_8col/<workers>/real_time` once
per process and `csv_parser_collection_bench id vehicles.csv <workers>`.
Warm each build once per case. Shuffle cases each round and alternate
build order within each case for ten pairs. The clean and multiline
confirmation used twelve pairs, and the 25M check used ten.
All ordered digests and ID aggregates matched. Trade capacities and
speculative chunk counts agreed across builds.

## Direct vector construction

For the current capacity estimator, see the [guessed and explicit format
benchmarks](vector_capacity.md). The measurements below predate that change
and use an explicit comma and header row zero.

On a Linux VM with GCC 14.2 and 9 vCPUs, the direct vector had the lowest
median wall time at all three worker counts on the 25-million-row file.
Throughput gains use `baseline time / direct time - 1`.

| Workers | Repetitions | Iterator (s) | Typed chunk (s) | Direct vector (s) | Gain vs. iterator | Gain vs. chunk |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 5 | 12.255 | 9.885 | 8.682 | +41.2% | +13.9% |
| 4 | 3 | 6.431 | 7.122 | 5.559 | +15.7% | +28.1% |
| 12 | 3 | 4.963 | 5.873 | 4.732 | +4.9% | +24.1% |

The largest gain over iterators came with one worker. The largest gain
over typed chunks came with four. The VM varied substantially between
runs, and 12 workers oversubscribed it. An earlier serial pilot put the
gain over iterators at 4.7%. These measurements do not establish a
speedup over rust-csv or predict the results on a desktop.

The [file-size and worker-count study](vector_collection.md) includes
separate `CSVRow` results, counts of record moves, and reproduction commands.
The [individual samples](results/vector_collection.json) include both runs
and the smaller files. The Windows numbers below use a different machine.

## Earlier iterator and chunk results

| Workers | Previous iterator (s) | Current iterator (s) | Typed chunk (s) | Typed chunk (GB/s) | Gain vs. current iterator |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 9.461 | 10.177 | 9.722 | 0.225 | +4.7% |
| 4 | 5.236 | 5.291 | 4.785 | 0.457 | +10.6% |
| 8 | 4.444 | 4.696 | 4.246 | 0.515 | +10.6% |
| 12 | 3.814 | 3.998 | 3.700 | 0.591 | +8.0% |

These are warm-cache wall-clock medians on an Intel Core i5-12400, using
MSVC 19.51, C++20 Release/AVX2 and Google Benchmark 1.8.5. The candidate
used seven randomly interleaved repetitions at each worker count for each
method. The previous iterator used five repetitions on commit `8097c28b`
in two runs bracketing the candidate. The percentage compares methods in
the same executable. The reader used the default 10 MB per worker and
read-ahead off. Each independent validation returned the ordered checksum
`2409521572366396405`. Single-threaded validation reported zero speculative
chunks and parallel validation reported 219. [Raw measurements and build metadata](results/25000000_rows/quoted/native_structs_read_chunk.json)

The initial single-thread iterator median was 7.6% slower than the previous
commit. In a follow-up targeting only that iterator, five pairs of fresh
processes alternated the old and new binaries. Medians were 9.543 s before
and 9.084 s after, and the current build finished first in three pairs.
The initial serial regression did not reproduce.

## Reproduce the comparison

Generate `$file` using the [file-to-native-struct benchmark](../../comparisons/native_structs/README.md#reproduce-the-google-benchmark-run).
These PowerShell commands check the direct vector result and time all three
typed collectors at five worker counts.

```powershell
cmake -S benchmarks -B build/internal-bench -DCSV_BENCH_INTERNAL_ONLY=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/internal-bench --config Release --target csv_parser_multi_pass_bench csv_parser_collection_bench
$check = "build/internal-bench/Release/csv_parser_collection_bench.exe"
foreach ($workers in 1, 2, 4, 8, 12) {
    $result = & $check collect-vector $file $workers | ConvertFrom-Json
    if ($LASTEXITCODE -ne 0 -or $result.rows -ne 25000000 -or $result.checksum -ne 2409521572366396405) {
        throw "Unexpected vector result with $workers workers"
    }
}
$exe = "build/internal-bench/Release/csv_parser_multi_pass_bench.exe"
& $exe '--benchmark_filter=BM_csv_parser_collect_trade(_chunk|_vector)?_8col/(1|2|4|8|12)/real_time$' `
    --benchmark_min_time=1x --benchmark_repetitions=7 --benchmark_enable_random_interleaving=true $file
```

## First ordinary byte

The DFA calls `parse_field()` only for an in-bounds byte classified as
`NOT_SPECIAL`. Advancing once after saving the field start avoids checking
that byte again on AVX2, SSE2, NEON and scalar. The reviewed loop and
fingerprint stay intact. The scalar cleanup handles tails. Removing it in
a separate GCC experiment hurt small files without consistent additional
reader gains. The shared newline experiment was reverted before this study.

[Paired samples, file hashes and checks](results/first_byte_msvc.json)
cover two explicit-format comparisons on Windows 11, Core i5-12400,
MSVC 19.51 x64 Release C++20 with threads. Each case used a warm cache and
alternating execution order. We report the median of
`100 × (baseline time / candidate time − 1)` across pairs. These results
isolate the change. The [published comparison](../../comparisons/native_structs/README.md)
uses a C++23 peer executable and different timing conditions.

- Against `e00c9470`, 25M quoted records gave single-worker Trade gains of
  4.00% on AVX2 and 4.06% on scalar (9/10 wins each). All-field checksum
  improved 2.86% and 2.37%. The initial 12-worker AVX2 vehicle loss of
  2.04% became a 1.08% gain over 20 more pairs. The old SSE2 path lost
  2.71% on short numeric records (50 pairs). MSVC emitted a cursor store
  before an out-of-line search that still scanned a full lane.
- After shared mask traversal landed, `41c64371` versus `d395a857`
  on 500K quoted records gave +1.84%, +0.53% and −1.90% for AVX2 Trade
  at 1, 4 and 12 workers (20 pairs each). The 12-worker estimate warrants
  caution. Only five speculative chunks ran, and the split was −0.09%
  baseline-first versus −4.09% candidate-first. SSE2 numeric Trade was
  inconclusive (+1.15%, 11/20 wins). Do not pool the two revisions.
- With flags, input and a counting sink prepared before timing
  `CSVScanner::parse_chunk`, AVX2 changed −0.81% on quoted input
  (inconclusive) and +4.70% on multiline. Scalar gained 21.75% on the
  short numeric scan. Every scan consumed the full input and counted
  eight fields per record including the header. Disassembly confirmed
  YMM masks, XMM masks and neither for the three builds respectively.
  NEON throughput was not measured on this host.

For the reader check, generate the standard profiles with
[the generator](../../scripts/generate_8col_dataset.py) and use the same
MSVC build in both worktrees. Use `/arch:AVX2` for AVX2, remove the
automatic AVX2 options from generated Ninja files for SSE2, or configure
`-DCSV_NO_SIMD=ON` for scalar. Run the existing collector once per process
as below. It checks the complete vector after timing. Compare the row
count, ordered checksum and speculative chunk count to the archive.

```powershell
python benchmarks/scripts/generate_8col_dataset.py quoted.csv --rows 500000 --profile quoted
foreach ($workers in 1,4,12) {
    & "$build/Release/csv_parser_collection_bench.exe" collect-vector quoted.csv $workers
}
```
