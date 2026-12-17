# Vehicle listing ID aggregation

Each reader opens the same 1.45 GB Craigslist `vehicles.csv`, locates `id` by
name, and computes its count, minimum, maximum, and sum. The table shows
file size divided by median elapsed time in decimal MB/s.

| Reader | Threads or parser workers | Median seconds | MB/s |
|---|---:|---:|---:|
| csv-parser | 12 | 0.336 | 4309.1 |
| csv-parser | 4 | 0.422 | 3428.1 |
| csv-parser | 1 | 0.788 | 1837.6 |
| Glaze | 1 | 1.117 | 1296.1 |
| rust-csv | 1 | 1.404 | 1031.6 |
| fast-cpp-csv-parser | 1 | 1.475 | 981.6 |
| libzsv compat | 1 | 3.345 | 432.9 |
| rapidcsv | 1 | 5.188 | 279.1 |

The file has **426,880 listings** and 26 columns. The minimum ID is
7,207,408,119, the maximum is 7,317,101,084, and their sum is
3,121,127,414,417,683. The runner checks all four aggregates against
Python’s CSV reader after every pass. Each configuration gets one warmup
and 16 timed passes, one process at a time. The csv-parser samples were
refreshed at PR #368 head (`d96d9d4`) with balanced rotations of the 1/4/12
worker cases; peer samples remain from the archived eight-reader rotation.
Timing covers opening the input, parsing and aggregating IDs, and releasing
the reader. [All 128 samples](results/vehicle-id-aggregation.csv)

The Windows 11 host used an Intel Core i5-12400 and a WD40EZAZ SATA HDD.
The C++20 collection driver linked the C++23 library at `cfb1911a` plus the
[escaped-quote decoder](../analysis/compact/README.md#escaped-quote-decoder)
for the archived peer run. The refreshed csv-parser samples use PR #368
head (`d96d9d4`). The C++ adapters used
MSVC 19.51 and C++23, and rust-csv 1.4.0 used rustc 1.95.0 in release mode.
The 1,447,955,215-byte input has SHA-256
`54c60e20aa494a73f7f9170bff1e38b4800472b767cab8f9dab7da5dcc261a5c`.

csv-parser binds the ID directly to a 64-bit integer. rust-csv reuses a
`ByteRecord`. Glaze v7.5.0 scans a memory-mapped buffer and converts only
the ID. libzsv v1.4.4 uses its compatibility parser and a row callback.
rapidcsv 8.97 loads the document with quoted line breaks enabled, then
reads the ID column. fast-cpp-csv-parser selects the ID by name, with
double-quote handling enabled and its background I/O thread disabled.

fast-cpp-csv-parser returns the correct result on this file. Its 7,115
multiline listings contain embedded carriage returns. All 426,881 LF
bytes terminate records. On a separate quoted CRLF fixture, Strasser’s
parser rejected the record as an unterminated quoted field.

To reproduce the table, configure the opt-in comparison build with libzsv as
described under [the native-struct build](../native_structs/README.md#reproduce-the-google-benchmark-run).

```powershell
cmake --build build/google-structs --config Release --target csv_parser_multi_pass_bench csv_parser_collection_bench
cargo build --release --locked --manifest-path benchmarks/shared/rust-csv/Cargo.toml
python benchmarks/shared/rust-csv/compare_rust_csv.py --vehicles-only --vehicles "path/to/vehicles.csv" `
  --cpp build/google-structs/Release/csv_parser_collection_bench.exe `
  --rust benchmarks/shared/rust-csv/target/release/rust-csv-bench.exe `
  --vehicle-peers build/google-structs/Release/csv_parser_multi_pass_bench.exe `
  --vehicle-engines glaze rapidcsv zsv strasser --runs 16 --output build/vehicle-id-aggregation.csv
```

## Earlier standalone Rust comparison

C++ binds the named `id` column to a 64-bit integer. Rust
looks up `id` in the header once and reuses a `ByteRecord`, converting just that
field. Both compute the row count, minimum, maximum, and sum. The vehicle file
has 426,880 data rows, 26 columns, and 1,447,955,215 bytes.
[Craigslist Used Cars dataset](https://www.kaggle.com/austinreese/craigslist-carstrucks-data/version/7)

Each case ran once to warm the file cache and eight more times for measurement. The runner rotated and reversed the order and verified the aggregates against Python’s CSV reader. Throughput is file size divided by median elapsed time, in decimal GB/s.

| Workload | Input | rust-csv, 1 thread | csv-parser, 1 thread | csv-parser, 4 workers | csv-parser, 12 workers |
|---|---|---:|---:|---:|---:|
| ID aggregation | Vehicles | 1.024 | 1.164 | 2.495 | 3.782 |
| ID aggregation | Clean | 0.610 | 0.424 | 0.887 | 1.269 |
| ID aggregation | Quoted | 0.625 | 0.463 | 1.101 | 1.278 |
| ID aggregation | Multiline | 0.642 | 0.479 | 0.871 | 1.377 |

On the vehicle file, single-threaded C++ finished ahead in all eight paired runs.
Its median was 1.244 s against Rust's 1.414 s, or 14% more throughput. The
12-worker median was 0.383 s. On the three generated files, Rust led the single-threaded workload and four C++ workers overtook it. [Raw samples](../../shared/rust-csv/rust-csv-samples.csv) · [Runner and generated fixtures](../native_structs/README.md#reproduce-the-standalone-comparison)
