# Benchmark charts

From the repository root, run these commands with CMake 3.20+ and a C++23
compiler to regenerate all three README graphs from the archived samples.

```sh
cmake -S . -B build/benchmark-charts -DCSV_BUILD_BENCHMARK_CHARTS=ON -DCSV_BUILD_TESTS=OFF -DCSV_BUILD_PROGRAMS=OFF
cmake --build build/benchmark-charts --config Release --target generate_benchmark_charts
```

The default inputs are the archived struct measurements, checksum timings and
peak working sets, and vehicle ID aggregation samples. To render a single
graph, run the built `render_benchmark_charts` executable from the repository
root with `--chart structs`, `--chart checksum`, or `--chart vehicles`. Pass
`--results FILE` to plot fresh results and `--output FILE` to choose a different
SVG destination. The structs chart also accepts `--zsv-results FILE` when libzsv
ran in a separate session. Each archived graph names its CPU, input drive,
compilers, workload, and cache condition. Use `--subtitle TEXT` to describe a fresh run.

For the structs chart, supply explicit direct-vector samples from
`BM_csv_parser_collect_trade_vector_8col` at 1, 4 and 12 workers.
Peer readers keep their `collect_trade_8col` cases. The renderer requires
the vector samples so an old iterator report cannot silently replace them.

The vehicle chart uses 16 measured rounds for a full rotation in both
directions. The `--results` option also accepts older eight-round reports.

The generator uses decimal MB/s if more than half the libraries in a chart
have a best displayed throughput below 1 GB/s before rounding. Each library
counts once, using its fastest displayed worker configuration. All other
charts use decimal GB/s.

## Archived inputs

- [Native-struct collection](../comparisons/native_structs/results/25000000_rows/quoted/native_structs_vector.json)
- [All-column checksum and peak memory](../comparisons/all_columns_checksum/results/25000000_rows/quoted/all_columns_checksum.json)
- [Vehicle ID aggregation](../comparisons/vehicle_ids/results/vehicle-id-aggregation.csv)

The [version comparison](../internal/version_compare/README.md) describes how to render its separate vehicle count chart.
