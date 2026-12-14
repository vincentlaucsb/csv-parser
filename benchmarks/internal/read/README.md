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
