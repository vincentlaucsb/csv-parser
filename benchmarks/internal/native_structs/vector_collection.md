# How file size and worker count affect vector collection

This study used an explicit comma and header row zero with the original
full-preview estimate. The [follow-up study](vector_capacity.md) measures
the default guesser and the shorter explicit-format sample.

On this Linux VM, one worker gave the lowest median for direct collection
through 100,000 rows, for both element types. At 250,000 rows, several
workers helped. The best choice of collector also depended on the input.
For example, at 25,000 rows the typed chunk finished ahead of the direct
vector at all four settings, even though the direct vector avoided 32,767
record moves.

See the [25-million-row comparison](README.md#direct-vector-construction)
and [per-run measurements](results/vector_collection.json). The archive
includes individual wall times, fixture hashes, ordered output checksums,
constructor counts, capacities and speculative chunk counts.

## Smaller files

Each entry is median wall time in milliseconds for a complete file read.
Compare the three Trade columns with each other and the two CSVRow columns
with each other. A Trade owns three decoded values. A CSVRow keeps access to
all eight fields and retains the backing storage. Field access and decoding
can be deferred until after collection.

| Rows | Workers | Trade iterator | Trade chunk | Trade vector | CSVRow chunk | CSVRow vector |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 4,000 | 1 | 1.11 | 1.10 | 1.08 | 1.54 | 1.49 |
| 4,000 | 2 | 1.54 | 1.41 | 1.44 | 2.47 | 2.48 |
| 4,000 | 4 | 1.49 | 1.45 | 1.43 | 2.43 | 2.69 |
| 4,000 | 12 | 1.47 | 1.38 | 1.46 | 2.58 | 2.67 |
| 25,000 | 1 | 5.61 | 5.72 | 5.90 | 7.15 | 7.59 |
| 25,000 | 2 | 6.56 | 6.58 | 7.03 | 12.85 | 13.53 |
| 25,000 | 4 | 6.61 | 6.49 | 7.04 | 12.61 | 13.31 |
| 25,000 | 12 | 6.80 | 6.61 | 7.02 | 12.64 | 13.57 |
| 100,000 | 1 | 22.00 | 22.03 | 22.00 | 32.55 | 33.49 |
| 100,000 | 2 | 26.09 | 24.64 | 25.03 | 51.13 | 52.03 |
| 100,000 | 4 | 26.38 | 25.20 | 25.66 | 51.38 | 51.61 |
| 100,000 | 12 | 26.02 | 25.57 | 24.65 | 50.90 | 52.66 |
| 250,000 | 1 | 54.13 | 52.50 | 53.09 | 72.36 | 73.21 |
| 250,000 | 2 | 45.75 | 45.87 | 45.45 | 52.57 | 49.76 |
| 250,000 | 4 | 42.40 | 37.10 | 40.20 | 47.78 | 36.39 |
| 250,000 | 12 | 37.60 | 37.54 | 36.18 | 42.84 | 42.88 |
| 1,000,000 | 1 | 230.82 | 235.94 | 226.55 | 312.92 | 305.63 |
| 1,000,000 | 2 | 228.65 | 228.99 | 218.25 | 226.78 | 231.30 |
| 1,000,000 | 4 | 154.60 | 146.45 | 142.50 | 158.18 | 155.61 |
| 1,000,000 | 12 | 106.88 | 105.80 | 115.04 | 103.61 | 105.43 |
| 2,500,000 | 1 | 636.53 | 608.10 | 551.61 | 933.03 | 886.19 |
| 2,500,000 | 2 | 608.29 | 499.74 | 547.04 | 537.77 | 707.74 |
| 2,500,000 | 4 | 423.13 | 439.02 | 342.32 | 437.80 | 399.00 |
| 2,500,000 | 12 | 316.51 | 336.13 | 284.33 | 287.59 | 287.54 |

The requested worker count can overstate the amount of parallel work.
The benchmark allows speculative parsing from zero bytes. The library's
default minimum is 50 MiB. Even with the override, both collectors reported
zero speculative chunks through 100,000 rows. At 250,000 rows, the 2, 4
and 12 worker settings produced 2, 3 and 3 speculative chunks respectively.
Thread coordination still costs time on short inputs.

At one million rows, direct Trade throughput relative to the chunk case
changed by +4.1%, +4.9%, +2.8% and −8.0% at 1, 2, 4 and 12 workers.
The 12-worker case oversubscribes the 9-vCPU VM. These results are useful
for choosing cases to benchmark locally. They give no universal file-size
threshold for switching collectors.

At 2.5 million rows the two-worker CSVRow result stood out. The chunk and
direct medians were 537.77 and 707.74 ms. A separate nine-repetition run
limited to two workers gave 710.84 and 539.09 ms respectively.
The corresponding Trade chunk and direct medians in the follow-up were
652.30 and 514.64 ms. Both comparisons reversed direction, so the table
keeps this follow-up separate.

## What reserve saves

The iterator and typed chunk controls grow their vectors as needed. Direct
construction estimates capacity from complete logical records in the
existing file preview, then calls the same batch reader. A file that fits
in the 500,000-byte preview skips estimation. Streams and partially read
inputs also skip it. The estimate is a hint and can be wrong if row lengths
change. CSVRow batches already reserve space from the actual batch size.

| Rows | File size (MB) | Trade chunk moves | Trade vector moves | Moves avoided | Direct capacity |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 4,000 | 0.32 | 8,095 | 8,095 | 0 | 4,096 |
| 25,000 | 2.08 | 57,767 | 25,000 | 32,767 | 25,648 |
| 100,000 | 8.37 | 231,071 | 100,000 | 131,071 | 103,331 |
| 250,000 | 21.16 | 512,143 | 250,000 | 262,143 | 261,209 |
| 1,000,000 | 85.12 | 2,048,575 | 1,000,000 | 1,048,575 | 1,050,841 |
| 2,500,000 | 215.13 | 6,694,303 | 2,500,000 | 4,194,303 | 2,655,868 |

These counts were identical at all four worker settings. Growth relocates
already collected records in the consumer's vector. In this build, the
250,000-row chunk collector made 250,000 moves into the vector and another
262,143 during growth. Direct construction reserved 261,209 slots and only
made the insertion moves. An untimed control with the exact row count
reserved also made one move per record. Neither batch case copied a Trade.

`std::move` is a cast. The counters measure record constructor calls.
They exclude assignments and internal staging. They also tell us nothing
about the number of bytes copied or the time spent moving strings. Vector
growth policies, the preview scan, scheduling and allocation costs all
affect elapsed time.

A separate warm-cache probe measured the capacity estimate alone. After
header parsing, we timed 11 batches of 32 calls on the same preview and
took the median of the per-call batch means. The estimate took 0.54–0.57 ms
on files larger than the preview. On the 25,000-row file this is about a
tenth of the single-worker direct read. This diagnostic cannot be subtracted
from the end-to-end timings to predict a different implementation.

## Method and checks

- Linux on an Intel Xeon Platinum 8573C with 9 vCPUs. GCC 14.2, libstdc++,
  C++20, `-O3 -DNDEBUG -mavx2`, bundled fast_float and Google Benchmark 1.8.5.
- All inputs use the standard-width quoted eight-column generator. Timed
  cases receive no row count. Open, preview, parsing, collection and reader
  teardown are timed. Output vector destruction and verification are excluded.
- One warmup per case, then one iteration per randomly interleaved repetition.
  For each size through 250,000, the table pools 11 samples from each of two
  processes. For one million it pools 7 from each. For 2.5 million it uses
  one process with 5 repetitions. Pool individual samples before taking the
  median. The archive labels these series `sweep` and `repeat`. The separate
  `pilot` and `typed_only` runs are excluded.
- The 25-million-row measurements use the typed collector at
  [941043e](https://github.com/vincentlaucsb/csv-parser/commit/941043e7c5a28dc13c2583a9f6a36bc4506e3c05).
  They have their own serial and parallel repetition counts. The published
  Windows peer comparison is a separate experiment. Rust was unavailable
  on this VM.
- Outside the timed runs, the two CSVRow paths agreed on an ordered hash
  of all eight decoded fields at each size and worker count in the table.
  Projecting those rows to note, quantity and amount also matched the
  Trade checksum. Capacities are single observations and can vary with
  batch boundaries.

## Reproduce the timings

Build the [internal benchmark executables](README.md#reproduce-the-comparison).
Run from the repository root in PowerShell. The same filter selects all
five collectors. No Rust dependency is needed for this sweep.

```powershell
$exe = "build/internal-bench/Release/csv_parser_multi_pass_bench.exe"
$filter = '^BM_csv_parser_collect_(trade(_chunk|_vector)?|csvrow_(chunk|vector))_8col/(1|2|4|12)/real_time$'
foreach ($n in 4000, 25000, 100000, 250000, 1000000, 2500000) {
    $file = "build/internal-bench/quoted-$n.csv"
    python benchmarks/scripts/generate_8col_dataset.py $file --rows $n --profile quoted --row-shape standard
    if ($LASTEXITCODE -ne 0) { throw "Generation failed for $n" }
    $reps = if ($n -eq 2500000) { 5 } elseif ($n -eq 1000000) { 7 } else { 11 }
    $runs = if ($n -eq 2500000) { 1 } else { 2 }
    foreach ($run in 1..$runs) {
        & $exe "--benchmark_filter=$filter" --benchmark_min_time=1x $file | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "Warmup failed for $n" }
        & $exe "--benchmark_filter=$filter" --benchmark_min_time=1x "--benchmark_repetitions=$reps" `
            --benchmark_enable_random_interleaving=true --benchmark_display_aggregates_only=true `
            --benchmark_out_format=json "--benchmark_out=build/internal-bench/vector-$n-$run.json" $file
        if ($LASTEXITCODE -ne 0) { throw "Benchmark failed for $n" }
    }
}
```

<details>
<summary>Reproduce constructor counts separately from timing</summary>

Use the same build flags and include paths as the collection benchmark
and link with the csv library. This diagnostic reuses the Trade mapping
and batch collectors. The counters are absent from the timed executable.

```cpp
#include "trade_collection_bench_common.hpp"
#include <atomic>
#include <iostream>
#include <utility>

struct CountedTrade : csv_bench::Trade {
    inline static std::atomic<std::size_t> moves{0}, copies{0};
    CountedTrade() = default;
    CountedTrade(CountedTrade&& other) noexcept
        : csv_bench::Trade(std::move(other)) { ++moves; }
    CountedTrade(const CountedTrade& other)
        : csv_bench::Trade(other) { ++copies; }
    CountedTrade& operator=(CountedTrade&&) = default;
    CountedTrade& operator=(const CountedTrade&) = default;
};
static_assert(sizeof(CountedTrade) == sizeof(csv_bench::Trade));
template<> struct csv::record_traits<CountedTrade>
    : csv::record_traits<csv_bench::Trade> {};

template<bool Direct>
void count(const std::string& path, std::size_t workers) {
    CountedTrade::moves = CountedTrade::copies = 0;
    auto format = csv_bench::trade_collection_format(workers);
    std::size_t chunks = 0;
    auto rows = csv_bench::collect_batch<CountedTrade, Direct>(path, format, workers, &chunks);
    std::cout << rows.size() << ' ' << workers << ' ' << Direct << ' '
              << rows.capacity() << ' ' << CountedTrade::moves << ' '
              << CountedTrade::copies << ' ' << chunks << '\n';
}

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        for (unsigned workers : {1u, 2u, 4u, 12u}) {
            count<false>(argv[i], workers);
            count<true>(argv[i], workers);
        }
    }
}
```

</details>
