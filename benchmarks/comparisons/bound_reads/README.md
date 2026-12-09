# Bound reads with fast-cpp-csv-parser

The benchmark compares positional rows, bound reads, and fast-cpp-csv-parser with the same caller-owned destination types on one thread. The workloads select city/quantity/amount, note/quantity/amount, or all eight columns. Use the reported row count and checksum to verify equivalence within each workload. Use clean or quoted fixtures.

From the repository root in PowerShell, use the [standalone build and generated fixture](../../README.md).

```powershell
$file = "build/benchmarks/data/bench_8col_quoted_500000_rows_standard.csv"
cmake --build build/benchmarks --config Release --target bound_read_bench
& build/benchmarks/Release/bound_read_bench.exe --benchmark_format=json $file
```
