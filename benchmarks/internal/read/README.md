# Mmap row and field counts

See the [PR #363 queue and binding experiments](reader_queue.md) for the short paired desktop comparisons.
The [flat quote buffer study](flat_quotes.md) compares throughput and peak memory on Linux and Windows.

If you only need to know how many data rows a CSV contains and how many
columns each row has, this is the throughput we measured for that job.
The caller counts each `CSVRow` and adds `row.size()` to a running field total.
The parser already knows each row's width when it delivers the row. Quoted
line breaks stay inside their fields, and the header is excluded from the count.
Timing runs from opening the file through reader destruction. This gives
workflows that also inspect or convert field values a baseline for comparison.

The reproducible quoted fixture has 25 million eight-column records averaging
87 input bytes each. The 1.45 GB `vehicles.csv` has 426,880 listings averaging
3,392 input bytes each. Of those listings, 7,115 contain an embedded line break.
Together the files show how bytes per record affect both input throughput and
the number of rows delivered per second. [Craigslist Used Cars, version 7](https://www.kaggle.com/austinreese/craigslist-carstrucks-data/version/7)

| Input | Workers | Seconds | GB/s | Million rows/s | Peak MiB |
|---|---:|---:|---:|---:|---:|
| Vehicles | 1 | 1.600 | 0.905 | 0.267 | 37.2 |
| Vehicles | 4 | 0.741 | 1.955 | 0.576 | 113.1 |
| Vehicles | 12 | 0.453 | 3.195 | 0.942 | 296.4 |
| Quoted | 1 | 8.809 | 0.248 | 2.838 | 69.8 |
| Quoted | 4 | 3.930 | 0.556 | 6.362 | 191.0 |
| Quoted | 12 | 2.668 | 0.819 | 9.370 | 513.3 |

Each value is the median of five passes on Windows 11 with a Core i5-12400.
Both files were read once to prime the file cache. Each round ran the six configurations in shuffled order,
one fresh process per pass. Peak memory is the Windows process peak working
set. Every pass verified the data row count and total field count (11,098,880
for vehicles and 200,000,000 for quoted). The archive includes the input file
hashes, speculative chunk counts, elapsed times, and memory samples.
[All 30 observations](results/row_count_vehicles_and_quoted.json)

We disqualified both fast-mode runs of the zsv v1.4.4 Windows CLI from the
`vehicles.csv` count comparison because they failed the basic correctness
check. The file contains **426,880 data rows**. `zsv count --parser fast`
reported **433,565** on one thread, and `zsv count --parser fast --parallel`
reported **433,560**. The default `zsv count` returned the expected **426,880**.

Run from the repository root in PowerShell. Set `$file` to the vehicles
fixture or generate the quoted fixture with the command below.

```powershell
cmake -S benchmarks -B build/internal-bench -DCSV_BENCH_INTERNAL_ONLY=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/internal-bench --config Release --target csv_parser_read_bench
$file = "build/rust-comparison-data/bench_8col_quoted_25000000_rows_standard.csv"
python benchmarks/scripts/generate_8col_dataset.py $file --rows 25000000 --profile quoted
& build/internal-bench/Release/csv_parser_read_bench.exe --benchmark_filter=mmap_count_rows_workers `
  --benchmark_min_time=1x --benchmark_repetitions=5 --benchmark_enable_random_interleaving=true $file
```

## Timing overhead

On the i5-12400, we checked timing overhead on `vehicles.csv` by calling
the same 12-worker scan function from Google Benchmark and from a plain
`std::chrono::steady_clock` timer in the same executable. Over 20
interleaved warm-cache rounds at revision `9b83b543`, counting rows and
fields took a median 502 ms with Google Benchmark and 491 ms with the plain
timer. The public `get_file_info` operation took 503 ms and 501 ms,
respectively. These times exclude process startup and result printing.
Compare timings for the same operation and report best runs separately
from medians.

## Scanner and reader by dialect

Compared `7f7fb2ff` with `9d764ea4` on Windows 11, Core i5-12400, MSVC
19.51 x64 C++20 with `/O2 /Ob2 /MD /arch:AVX2`. Both builds used an
explicit comma or tab, double quotes, no trimming and a first-row header.
Each cell shows the median throughput change in the [first run](results/simd-dialects.json)
and the [repeat](results/simd-dialects-repeat.json), in that order.
Positive values mean higher throughput. A † marks an inconclusive result
where the direction changed between runs or depended on which build ran first.

| Input | Scanner | Reader, 1 worker | Reader, 4 workers |
|---|---:|---:|---:|
| Clean CSV, 8 columns | +1.9% / -0.9%† | +9.6% / +7.3% | +0.4% / +8.9%† |
| Wide clean CSV | -1.3% / -3.8%† | +0.4% / +1.8%† | +3.2% / -0.6%† |
| Quoted CSV, 8 columns | +1.6% / -0.4%† | +3.4% / +3.3% | +8.0% / -0.7%† |
| Wide quoted CSV | +21.4% / +8.0% | +11.5% / +9.1% | +7.8% / +7.3% |
| Multiline CSV, 8 columns | +5.1% / -2.3%† | +4.8% / +3.5% | +0.7% / +3.7%† |
| Wide multiline CSV | +9.6% / +12.5% | +15.5% / +9.3% | +6.6% / +3.1% |
| State Department | -7.1% / -3.8% | +1.6% / -5.5%† | -0.9% / +3.7%† |
| August sample | +0.7% / -2.4%† | +3.7% / +1.2%† | +7.3% / +0.9% |
| Clean CSV, 4 columns | +3.3% / +2.3%† | +1.8% / -4.7%† | +0.0% / -1.0%† |
| Quoted CSV, 4 columns | -3.0% / -6.4%† | -0.4% / -2.9%† | -1.7% / +1.8%† |
| Multiline CSV, 4 columns | +2.4% / +1.9% | +10.0% / +4.4% | +2.6% / +3.8%† |
| Clean TSV, 4 columns | +139.4% / +139.9% | +13.8% / +12.8% | +19.4% / +13.1% |
| Quoted TSV, 4 columns | +251.5% / +231.8% | +25.7% / +22.0% | +22.6% / +24.1% |
| Multiline TSV, 4 columns | +110.0% / +110.2% | +20.2% / +25.0% | +17.5% / +16.9% |
| Plain 4 KiB fields | +19.6% / +25.9% | -1.5% / +1.3%† | -1.4% / +1.9%† |
| Quoted 4 KiB fields | +63.2% / +72.5% | +5.5% / +0.6% | +3.1% / +4.6%† |

The scanner timed one `CSVScanner::parse_chunk` on bytes already in memory
with a counting sink. Setup was outside the timer. The mapped reader timed
opening the file, counting data rows and fields, and destroying the reader.
We set the parallel size threshold to zero and checked that each four-worker
read processed speculative chunks. All 768 measured pairs passed the counts.
The scanner also consumed the full input, including the header.

Each run excluded a warmup pair, shuffled the cases each round and timed
eight pairs per case with each build first four times. We calculated
`100 × (master time / PR time − 1)` for each pair before taking the median.
The archives include both warmups and timed samples, run order and input hashes.

The four-column files contain 600,000 records each. Each CSV and TSV pair
uses identical fields, including any embedded commas, quotes and line breaks.
In the 4 KiB cases, every sixteenth row has a long field. The quoted version
includes commas and line breaks. The State Department and August files
come from [the data submodule](https://github.com/vincentlaucsb/csv-data/tree/d20bd6d8db5f07e9652da773b8116aa5f5225efb/real_data).

To reproduce the six eight-column inputs, run this from the repository root.

```powershell
foreach ($shape in 'standard', 'wide') {
    foreach ($kind in 'clean', 'quoted', 'multiline') {
        python benchmarks/scripts/generate_8col_dataset.py "build/$shape-$kind.csv" --rows 500000 --profile $kind --row-shape $shape
    }
}
```
