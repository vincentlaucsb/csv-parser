# Materialization and multi-pass aggregation

Each library materializes CSV into reusable rows and runs repeated aggregation passes. The comparisons use one parser worker. csv-parser retains `CSVRow` data, fast-cpp-csv-parser fills named-field structs and Glaze deserializes reflected structs with native numeric fields.

From the repository root in PowerShell, use the [standalone build and generated fixture](../../README.md).

```powershell
$file = "build/benchmarks/data/bench_8col_quoted_500000_rows_standard.csv"
cmake --build build/benchmarks --config Release --target csv_parser_multi_pass_bench fast_cpp_csv_parser_multi_pass_bench glaze_csv_multi_pass_bench
foreach ($target in "csv_parser_multi_pass_bench", "fast_cpp_csv_parser_multi_pass_bench", "glaze_csv_multi_pass_bench") {
    & "build/benchmarks/Release/$target.exe" --benchmark_filter=materialize --benchmark_format=json $file
}
```

## fast-cpp-csv-parser

### Materialization Throughput

This table compares the one-pass row materialization benchmarks:

- `csv-parser`: `materialize_csvrow_8col`
- `fast-cpp-csv-parser`: `materialize_struct_8col`

Lower is better.

| Dataset | csv-parser | fast-cpp-csv-parser | Winner |
| --- | ---: | ---: | --- |
| 500K clean | 156.8 ms | 218.8 ms | csv-parser |
| 500K quoted | 211.1 ms | 301.9 ms | csv-parser |
| 500K multiline | 207.4 ms | unsupported | csv-parser |
| 5M clean | 739.6 ms | 2,105 ms | csv-parser |
| 5M quoted | 930.6 ms | 2,489 ms | csv-parser |
| 5M multiline | 827.1 ms | unsupported | csv-parser |

### Materialize + Aggregation Throughput

This table compares the closest apples-to-apples ETL benchmark:

- `csv-parser`: `materialize_and_multi_pass_csvrow_8col`
- `fast-cpp-csv-parser`: `materialize_and_multi_pass_struct_8col`

Lower is better.

| Dataset | csv-parser | fast-cpp-csv-parser | Winner |
| --- | ---: | ---: | --- |
| 500K clean | 215.4 ms | 237.1 ms | csv-parser |
| 500K quoted | 262.9 ms | 280.7 ms | csv-parser |
| 500K multiline | 287.5 ms | unsupported | csv-parser |
| 5M clean | 1,251 ms | 2,252 ms | csv-parser |
| 5M quoted | 1,517 ms | 3,090 ms | csv-parser |
| 5M multiline | 1,372 ms | unsupported | csv-parser |

## Glaze

### Materialization Throughput

This table compares one-pass materialization into each library's natural row
representation:

- `csv-parser`: reusable `CSVRow` objects backed by parser-owned row data
- Glaze: reflected row structs through `glz::read<glz::opts_csv>`

| Dataset | csv-parser | Glaze | Winner |
| --- | ---: | ---: | --- |
| 500K clean | 156.8 ms | 209.8 ms | csv-parser |
| 500K quoted | 211.1 ms | 267.1 ms | csv-parser |
| 500K multiline | 207.4 ms | 282.9 ms | csv-parser |
| 5M clean | 739.6 ms | 1,972 ms | csv-parser |
| 5M quoted | 930.6 ms | 2,930 ms | csv-parser |
| 5M multiline | 827.1 ms | 2,492 ms | csv-parser |

### Materialize + Aggregation Throughput

Both libraries use their own numeric conversion/deserialization paths for the
numeric fields in this benchmark.

| Dataset | csv-parser | Glaze | Winner |
| --- | ---: | ---: | --- |
| 500K clean | 215.4 ms | 232.6 ms | csv-parser |
| 500K quoted | 262.9 ms | 283.1 ms | csv-parser |
| 500K multiline | 287.5 ms | 287.7 ms | effectively tied |
| 5M clean | 1,251 ms | 2,084 ms | csv-parser |
| 5M quoted | 1,517 ms | 3,381 ms | csv-parser |
| 5M multiline | 1,372 ms | 2,649 ms | csv-parser |

The [archived Google Benchmark reports](results/) contain the per-profile measurements.
