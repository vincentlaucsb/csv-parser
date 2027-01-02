# Vehicle listing ID aggregation

Each reader opens the same 1.45 GB Craigslist `vehicles.csv`, locates `id` by
name, and computes its count, minimum, maximum, and sum. The table shows
file size divided by median elapsed time in decimal MB/s.

| Reader | Threads or parser workers | Median seconds | MB/s |
|---|---:|---:|---:|
| csv-parser | 12 | 0.274 | 5293.5 |
| csv-parser | 4 | 0.362 | 4000.3 |
| Apache Arrow C++ | 4 | 0.472 | 3069.4 |
| Apache Arrow C++ | 12 | 0.481 | 3011.9 |
| Apache Arrow C++ | 1 | 0.561 | 2580.4 |
| csv-parser | 1 | 0.646 | 2242.6 |
| Glaze | 1 | 1.046 | 1384.2 |
| rust-csv | 1 | 1.371 | 1056.3 |
| fast-cpp-csv-parser | 1 | 1.414 | 1024.3 |
| libzsv compat | 1 | 3.237 | 447.3 |

The file has **426,880 listings** and 26 columns. The minimum ID is
7,207,408,119, the maximum is 7,317,101,084, and their sum is
3,121,127,414,417,683. The runner checks all four aggregates against
Python’s CSV reader after every pass. Each configuration gets one warmup
and ten timed passes, one process at a time. Each pair of rounds rotates
the ten configurations and reverses the order. Timing covers opening the
input, parsing, aggregating IDs and releasing the reader.
[All 100 samples](results/vehicle-id-aggregation.csv)

The Windows 11 host used an Intel Core i5-12400 and a WD40EZAZ SATA HDD.
The direct collection driver and library (`a859f3e3`) used C++20. The
Glaze-enabled comparison driver used C++23. Both used MSVC 19.51 x64
Release with AVX2. The rust-csv 1.4.0 driver used rustc 1.95.0 in release mode.
The 1,447,955,215-byte input has SHA-256
`54c60e20aa494a73f7f9170bff1e38b4800472b767cab8f9dab7da5dcc261a5c`.

csv-parser binds the ID directly to a 64-bit integer. rust-csv reuses a
`ByteRecord`. Glaze v7.5.0 scans a memory-mapped buffer and converts only
the ID. libzsv v1.4.4 uses its compatibility parser and a row callback.
Apache Arrow C++ 24.0.0 projects unsigned 64-bit IDs by name, loads a
table and visits its batches. fast-cpp-csv-parser selects the ID by name, with
double-quote handling enabled and its background I/O thread disabled.

fast-cpp-csv-parser returns the correct result on this file. Its 7,115
multiline listings contain embedded carriage returns. All 426,881 LF
bytes terminate records. On a separate quoted CRLF fixture, Strasser’s
parser rejected the record as an unterminated quoted field.

To reproduce the table, configure the comparison build with Arrow and libzsv as
described under [the native-struct build](../native_structs/README.md#reproduce-the-google-benchmark-run).

```powershell
cmake --build build/google-structs --config Release --target csv_parser_multi_pass_bench csv_parser_collection_bench
cargo build --release --locked --manifest-path benchmarks/shared/rust-csv/Cargo.toml
python benchmarks/shared/rust-csv/compare_rust_csv.py --vehicles-only --vehicles "path/to/vehicles.csv" `
  --cpp build/google-structs/Release/csv_parser_collection_bench.exe `
  --rust benchmarks/shared/rust-csv/target/release/rust-csv-bench.exe `
  --vehicle-peers build/google-structs/Release/csv_parser_multi_pass_bench.exe `
  --vehicle-engines arrow glaze zsv strasser --runs 10 --output build/vehicle-id-aggregation.csv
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
