# Indexed editor

## Editing and saving with `csv::Document`

Use the native benchmark with an existing rectangular, comma-delimited CSV.
It expects a header on the first row, at least one data row and an unused
`csv_bench_status` column name. The Python 3.11+ runner creates two temporary
outputs per run in the scratch directory and removes them after verification.
Allow space for both copies and the extra column. Only the JSON report is kept.

Run from the repository root in a Visual Studio developer PowerShell with
Ninja and exceptions enabled. Substitute your own input paths as needed.

```powershell
cmake -S benchmarks -B build/document-bench -G Ninja -DCSV_BENCH_SMOKE_ONLY=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/document-bench --target csv_document_bench
$case = "benchmarks/internal/indexed_editor"
$exe = "build/document-bench/csv_document_bench.exe"
$scratch = "build/document-bench/scratch"
$data = "build/benchmarks/data"
$quoted = "$data/bench_8col_quoted_500000_rows_standard.csv"
$multiline = "$data/bench_8col_multiline_5000000_rows_standard.csv"
if (!(Test-Path $quoted)) { python benchmarks/scripts/generate_8col_dataset.py $quoted --rows 500000 --profile quoted }
if (!(Test-Path $multiline)) { python benchmarks/scripts/generate_8col_dataset.py $multiline --rows 5000000 --profile multiline }
python "$case/measure_document.py" $exe $quoted $multiline --scratch $scratch --output build/document-bench/document.json
python "$case/measure_document.py" $exe path/to/vehicles.csv --warmups 0 --runs 1 --scratch $scratch --output build/document-bench/vehicles.json
```

Each process opens one document and times the following operations in order.

1. Read the first 500 data rows and check that the index covers only that page.
   Both the first page and the exact count (`n_rows()`) are timed from open.
   The exact count includes the first page. These times exclude UI rendering.
2. Edit the first cell of the last row, then export to a new file with
   `write()`. This sparse save can copy unchanged record ranges.
3. Insert a column at position 1 with a default of `pending`. Override the
   first row with `reviewed` and insert a row in the middle. The insertion
   timers exclude the override and construction of the new row's values.
4. Export the cumulative edits to a second file. This save projects the
   new layout across all rows. Both saves use buffered I/O and exclude
   rebasing the document or forcing data to stable storage.

After timing, three sequential `CSVReader` instances compare the original
with both exports. The driver checks the headers, row counts and every decoded
field, including the inserted row, default values and overrides. A mismatch
fails the run before the runner records a result.

## Measurements

The native measurements use csv-parser `583764ad` on a Core i5-12400,
Windows 11 x64 (build 26300), MSVC 19.51, C++20 Release with `/O2 /arch:AVX2`,
one parser worker and explicit CSV settings. Inputs and outputs shared a drive.
The runner reads each file to compute its SHA-256 before starting. OS caches
were left enabled and disk activity varied. These are elapsed times for one
implementation. No baseline or speedup is implied.

| Input | Data rows | First 500 (ms) | Full index (ms) | Edit last cell (ms) | Sparse save (s) | Insert column (ms) | Insert row (ms) | Projected save (s) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Quoted | 500,000 | 26.98 | 167.3 | 0.2694 | 0.060 | 0.0280 | 0.0199 | 1.683 |
| Multiline | 5,000,000 | 39.59 | 1581.6 | 0.2497 | 2.898 | 0.0176 | 0.0094 | 15.818 |
| Vehicles¹ | 426,880 | 7.33 | 1650.5 | 0.2188 | 30.051 | 0.0514 | 0.0070 | 34.645 |

Quoted (42.5 MB) and multiline (445.4 MB) show per-operation medians from
three measured runs each after one warm-up. See the [individual samples
and fixture hashes](results/document.json). The five-million-row projected
save ranged from 11.5 to 53.9 seconds. Treat the timings as observations,
especially for I/O, and repeat locally before setting any performance target.

¹ The [1.45 GB Craigslist input](../../comparisons/vehicle_ids/README.md)
had [one verified run](results/vehicles.json) without a warm-up while
other build and test work was active.

All exports passed verification. The small insertion times assume an
already completed index. Calling `insert_column()` on a partially indexed
document finishes scanning it first to determine the physical width.

## Low-level index probe

Build `csv_parser_indexed_bench` with the standalone benchmark project.
Passing `-DCSV_BENCH_SMOKE_ONLY=ON` skips downloading comparison libraries.
Run `csv_parser_indexed_bench input.csv` on a CSV with a header and data rows.
It reports elapsed milliseconds to the first 64 readable records, elapsed
milliseconds to the complete index, and latency of editing one cell in the
last row. The benchmark leaves the input file untouched.

Run from the repository root in PowerShell.

```powershell
cmake -S benchmarks -B build/indexed-bench -DCSV_BENCH_SMOKE_ONLY=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/indexed-bench --config Release --target csv_parser_indexed_bench
& build/indexed-bench/Release/csv_parser_indexed_bench.exe path/to/input.csv
```
