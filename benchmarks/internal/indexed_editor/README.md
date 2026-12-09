# Indexed editor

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
