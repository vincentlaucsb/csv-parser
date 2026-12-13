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
