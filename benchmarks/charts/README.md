# Benchmark charts

From the repository root, run these commands with CMake 3.20+ and a C++23
compiler to regenerate the README graphs from the archived samples.

```sh
cmake -S . -B build/benchmark-charts -DCSV_BUILD_BENCHMARK_CHARTS=ON -DCSV_BUILD_TESTS=OFF -DCSV_BUILD_PROGRAMS=OFF
cmake --build build/benchmark-charts --config Release --target generate_benchmark_charts
```

The default generates the editable document, native structs, import profile,
payroll frequencies, quoted frequencies, vehicle ID and small-file charts. From the
repository root use `render_benchmark_charts --chart dataframe` for the
document chart. Other selectors are `structs`, `import-profile`,
`payroll-frequency`, `quoted-frequency`, `vehicles` and `small-files`. Use `--chart checksum`
to render the historical checksum and peak memory comparison separately.
Pass `--results FILE` to plot fresh results and `--output FILE` to choose a different
SVG destination. The structs chart also accepts `--zsv-results FILE` when libzsv
ran in a separate session. Each archived graph names its CPU, input drive,
compilers, workload, and cache condition. Use `--subtitle TEXT` to describe a fresh run.

For the structs chart, supply explicit direct-vector samples from
`BM_csv_parser_collect_trade_vector_8col` at 1, 4 and 12 workers.
Peer readers keep their `collect_trade_8col` cases. The renderer requires
the vector samples so an old iterator report cannot silently replace them.

The vehicle chart uses 16 measured rounds for a full rotation in both
directions. The `--results` option also accepts older eight-round reports.

The DataFrame chart shows seconds. Each bar starts at zero, changes color
at the median load time and ends at the median round-trip time. Use the
[split-timing harness](../comparisons/dataframe_roundtrip/README.md#reproduce-on-windows)
for new results.

The small-file chart pairs 30 and 1,177 rows for each library on a shared
elapsed-time axis. An asterisk flags a reader with rounded prices in the
[recorded samples](../comparisons/small_files/README.md).

The throughput charts use decimal MB/s if more than half the libraries in a chart
have a best displayed throughput below 1 GB/s before rounding. Each library
counts once, using its fastest displayed worker configuration. Otherwise
the chart uses decimal GB/s.

## Archived inputs

- [DataFrame vs rapidcsv](../comparisons/dataframe_roundtrip/results/desktop-split.json)
- [Quoted file profiling and frequencies](../comparisons/analysis/results/quoted.json)
- [California payroll frequencies](../comparisons/analysis/results/payroll.json)
- [Native-struct collection](../comparisons/native_structs/results/25000000_rows/quoted/native_structs_vector.json)
- [All-column checksum and peak memory](../comparisons/all_columns_checksum/results/25000000_rows/quoted/all_columns_checksum.json)
- [Small CSV reads](../comparisons/small_files/results/mixed.csv)
- [Vehicle ID aggregation](../comparisons/vehicle_ids/results/vehicle-id-aggregation.csv)

The [version comparison](../internal/version_compare/README.md) describes how to render its separate vehicle count chart.
The [streaming read API comparison](../internal/reader_api/README.md) includes a Python renderer for the three Doxygen charts.
