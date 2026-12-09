# Positional and mixed CSV reads

From the repository root in PowerShell, use the [standalone build and generated fixture](../../README.md).

```powershell
$file = "build/benchmarks/data/bench_8col_quoted_500000_rows_standard.csv"
cmake --build build/benchmarks --config Release --target csv_parser_read_bench fast_cpp_csv_parser_read_bench csv_parser_fast_cpp_read_bench
& build/benchmarks/Release/csv_parser_read_bench.exe --benchmark_format=json $file
& build/benchmarks/Release/fast_cpp_csv_parser_read_bench.exe --benchmark_format=json $file
& build/benchmarks/Release/csv_parser_fast_cpp_read_bench.exe --benchmark_format=json $file
```

## fast-cpp-csv-parser

Median real time, 8-column datasets.

| Dataset | csv-parser count | fast-cpp count | csv-parser read | fast-cpp read |
| --- | ---: | ---: | ---: | ---: |
| 500K clean | 146.5 ms | 81.8 ms | 164.9 ms | 82.8 ms |
| 500K quoted | 197.2 ms | 118.8 ms | 223.5 ms | 136.2 ms |
| 5M clean | 547.6 ms | 881.5 ms | 1,087 ms | 944.2 ms |
| 5M quoted | 665.4 ms | 1,153 ms | 1,140 ms | 1,164 ms |

`fast-cpp-csv-parser` wins
the smaller raw throughput tests on the inputs it supports, while the mmap path
is faster on the current 5M-row count runs.

It is also worth noting that `csv-parser` supports a more dynamic row model by
default. If users choose positional access, which is much closer to the access
pattern `fast-cpp-csv-parser` effectively pushes users toward, the mmap path
changes the picture. In this table, `csv-parser SPSC` means one background
producer/parser worker feeding the foreground consumer through the reader queue;
`spec-N` means speculative parallel parsing with N parser workers.
`fast-cpp-csv-parser SPSC` means its default background block reader plus one
foreground parser.

New runs of `csv_parser_fast_cpp_read_bench` also include
`csv_parser_no_background_thread_read_8col`, which disables the background
`CSVReader` worker at runtime.

The no-background-thread result is useful for constrained environments and
extremely cheap caller loops. If user code does almost nothing per row, the
background producer/consumer layer has little downstream work to hide and may
not improve raw throughput. The SPSC-style mode is still the better default for
general use because it decouples parser progress from caller-side work, and it
helps speculative parsing keep the parser side busy while the foreground
consumer performs conversions, filtering, aggregation, or other row handling.

| Dataset | csv-parser no background | csv-parser SPSC | csv-parser spec-2 | csv-parser spec-4 | csv-parser spec-8 | fast-cpp SPSC read |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 500K clean | 155.4 ms | 154.5 ms | 123.9 ms | 76.6 ms | 77.7 ms | 88.0 ms |
| 500K quoted | 192.9 ms | 196.3 ms | 117.6 ms | 89.3 ms | 83.1 ms | 119.1 ms |
| 5M clean | 1,390 ms | 1,442 ms | 975.8 ms | 702.2 ms | 605.0 ms | 915.1 ms |
| 5M quoted | 1,712 ms | 1,889 ms | 1,331 ms | 977.0 ms | 819.9 ms | 1,320 ms |

Positional reads overtook `fast-cpp-csv-parser` with four parser workers on these clean and quoted runs.

## Glaze

Glaze was added because its reflected struct API is a natural comparison point
for users who want typed CSV deserialization. Its CSV reader is much smaller and
simpler than csv-parser's parser core, which is a reasonable tradeoff for a
general serialization library. These results measure a mixed workload with
strings, quoted fields, numeric fields, and row-oriented access. A dense
number-heavy CSV may move the relative numbers, but this mixed workload is a
realistic target for csv-parser.

This table comes from the same `csv_parser_fast_cpp_read_bench` bundle used in
the fast-cpp comparison. It reports positional string access for csv-parser,
caller-owned strings for `fast-cpp-csv-parser`, and reflected row structs for
Glaze.

| Dataset | csv-parser no background | csv-parser SPSC | csv-parser spec-8 | Glaze read |
| --- | ---: | ---: | ---: | ---: |
| 500K clean | 155.4 ms | 154.5 ms | 77.7 ms | 243.0 ms |
| 500K quoted | 192.9 ms | 196.3 ms | 83.1 ms | 302.5 ms |
| 5M clean | 1,390 ms | 1,442 ms | 605.0 ms | 2,418 ms |
| 5M quoted | 1,712 ms | 1,889 ms | 819.9 ms | 3,122 ms |

[Read comparison results](results/) · [csv-parser mmap results](../../internal/read/results/)
