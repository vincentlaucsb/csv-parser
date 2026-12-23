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

The vehicle chart uses ten measured rounds with alternating direction.
The results override also accepts older eight- and sixteen-round reports.
The archived native and analysis charts require Arrow at 1, 4 and 12
workers. The import profile uses ordered callbacks and the JSON records
CSVRow iteration as a control. Custom reports can omit Arrow. Profiles
without callback samples use CSVRow iteration.

The DataFrame chart shows seconds. Each bar starts at zero, changes color
at the median load time and ends at the median round-trip time. Use the
[split-timing harness](../comparisons/dataframe_roundtrip/README.md#reproduce-on-windows)
for new results.

The small-file chart shows the 30-row and 1,177-row inputs side by side.
Both panels use the same reader order and elapsed-time scale. The axis
is logarithmic when the slowest time is
more than ten times the fastest. An asterisk flags rounded prices in the
[recorded samples](../comparisons/small_files/README.md).

The native-struct, analysis, vehicle and small-file charts use
[svgplot 2.5.0 box plots](https://github.com/vincentlaucsb/svgplot/tree/2.5.0#box-and-whisker-plots).
The whiskers cover the entire observed range. The box spans the 25th
through 75th percentiles and the line marks the median. For percentile
fraction p, interpolate between sorted times at zero-based position
p × (n − 1). For throughput, divide the input size by each time
percentile and reverse the endpoints. This keeps the middle mark equal
to file size divided by median elapsed time. The small-file chart uses
each round's mean elapsed time per read.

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
