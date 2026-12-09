# Row and column checksum paths

On the 25-million-row quoted fixture, `read_row()` was faster than direct
`chunk_parallel_apply()` for the file-order checksum in every paired run.
At 12 parser workers, the respective demand-only medians were 0.374 and
0.283 GB/s. The independent column checksum reached 0.444 GB/s.
[Read-ahead experiment and raw samples](../read_ahead/README.md)

The opt-in Google Benchmark cases run the same file-order checksum through
`CSVReader::read_row()` and `chunk_parallel_apply()`. The direct chunk case
keeps eight column views and visits their fields in row order. The buffered
case first gathers field views by column. Both feed the same FNV-1a state in
the same order as the [cross-library benchmark](../../comparisons/all_columns_checksum/README.md).

A separate case lets each column callback maintain its own FNV-1a state
across chunks, then combines the eight digests in header order. A Rust
`csv::ByteRecord` pass verifies both checksums. The runner checks the row
count and the appropriate digest for every timed pass.

The chunk cases use the default 50,000 rows per batch. At 4, 8, and 12
parser workers, the benchmark supplies a separate executor with 4, 7, and 7
column workers respectively. The default executor on this machine configures
12 workers and runs eight column callbacks on the caller thread. It took
7.433 s to compute the independent column hashes.
Giving that work seven executor workers reduced the time to 4.927 s.

Run from the repository root in PowerShell. The runner enables
`CSV_BENCH_CHUNK_CHECKSUM=1` for its child processes and uses a standalone
Rust executable to verify the checksums.

```powershell
cmake -S benchmarks -B build/internal-bench -DCSV_BENCH_INTERNAL_ONLY=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/internal-bench --config Release --target csv_parser_multi_pass_bench
$exe = "build/internal-bench/Release/csv_parser_multi_pass_bench.exe"
$file = "build/rust-comparison-data/bench_8col_quoted_25000000_rows_standard.csv"
python benchmarks/scripts/generate_8col_dataset.py $file --rows 25000000 --profile quoted
cargo build --release --locked --manifest-path benchmarks/shared/rust-csv/Cargo.toml --target-dir build/checksum-oracle
$oracle = "build/checksum-oracle/release/rust-csv-bench.exe"
python benchmarks/internal/checksum/compare_chunk_apply_checksum.py $exe $oracle $file build/chunk-checksum.json `
  --expected-rows 25000000 --expected-row-checksum 0xaa191d605448819e `
  --workers 1 4 12 --ordered-chunk direct --runs 5
```

[25M quoted samples](results/chunk_apply_checksum_quoted_25m.json) · [2.5M clean samples](results/chunk_apply_checksum_clean_2_5m.json) · [2.5M multiline samples](results/chunk_apply_checksum_multiline_2_5m.json)
