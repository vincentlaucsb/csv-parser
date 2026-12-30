# CSV Parser Benchmarks

The standalone benchmark build is opt-in. Run commands from the repository root. Each case includes its workload, run commands, and any archived results.

## csv-parser measurements

| Case | Workload |
| --- | --- |
| [Version comparison](internal/version_compare/README.md) | Count rows and fields across releases and scheduler implementations |
| [Indexed editor](internal/indexed_editor/README.md) | Time the first page, index, row and column edits, and sparse and structural saves with `csv::Document` |
| [Small CSV reads](internal/small_files/preview.md) | Measure full reads under 1 MB and check large-file throughput after skipping the coordinator for complete previews |
| [Mmap row and field counts](internal/read/README.md) | Count rows and fields and measure peak working set |
| [Streaming read APIs](internal/reader_api/README.md) | Compare bound locals, a reused struct and CSVRow for numbers, string views and owning strings |
| [Iterators](internal/iterators/README.md) | Traverse retained fields, read files and streams, and scan clean and edited DataFrame columns |
| [DataFrame column experiments](internal/data_frame/README.md) | Compare direct field access, column caching and the cost of tracking edits |
| [Checked writing](internal/write/README.md) | Write individual rows, batches and DataFrames to memory and verify the bytes |
| [Checksum paths](internal/checksum/README.md) | Compare row reads with ordered and independent column hashing |
| [Vector collection](internal/native_structs/README.md) | Compare iterators, typed chunks and direct vectors across file sizes and worker counts, with separate CSVRow results |
| [Read-ahead experiment](internal/read_ahead/README.md) | Compare demand-only buffering with read-ahead |

## Library comparisons

| Case | Workload |
| --- | --- |
| [Small files](comparisons/small_files/README.md) | Time vector reads of 30 and 1,177 mixed records with csv-parser, Glaze and fast-cpp-csv-parser |
| [File to native structs](comparisons/native_structs/README.md) | Decode and retain a string, integer and double per row |
| [Import profiling and frequency analysis](comparisons/analysis/README.md) | Inspect every column or build two frequency tables using the same C++ accumulator |
| [All-column checksum research](comparisons/all_columns_checksum/README.md) | Hash every decoded field and measure peak working set |
| [Vehicle ID aggregation](comparisons/vehicle_ids/README.md) | Reduce one named integer column to count, min, max and sum |
| [Positional and mixed reads](comparisons/read/README.md) | Read and count records using fast-cpp-csv-parser and Glaze |
| [Multi-pass aggregation](comparisons/multi_pass/README.md) | Materialize records and run repeated passes |
| [DataFrame round-trip](comparisons/dataframe_roundtrip/README.md) | Load, edit and save with rapidcsv |
| [Bound reads](comparisons/bound_reads/README.md) | Compare direct typed bindings and positional access with fast-cpp-csv-parser |
| [Schema inspection](comparisons/schema_info/README.md) | Inspect CSV schemas with DuckDB |

[Regenerate the benchmark charts](charts/README.md).

## Configure

Build from the repository root.

```powershell
cmake -S benchmarks -B build/benchmarks -DCMAKE_BUILD_TYPE=Release
cmake --build build/benchmarks --config Release
```

Use `-DCSV_BENCH_INTERNAL_ONLY=ON` to build csv-parser's benchmarks with
Google Benchmark and without external parser dependencies. Use
`-DCSV_BENCH_SMOKE_ONLY=ON` for the standalone smoke, indexed editor, and
collection executables without Google Benchmark.

By default, CMake uses `FetchContent` for Google Benchmark and the comparison
libraries if they are not already available. For offline or pinned dependency
builds, provide local include directories.

```powershell
cmake -S benchmarks -B build/benchmarks `
  -DFAST_CPP_CSV_PARSER_INCLUDE_DIR=C:/src/fast-cpp-csv-parser `
  -DGLAZE_INCLUDE_DIR=C:/src/glaze/include `
  -DRAPIDCSV_INCLUDE_DIR=C:/src/rapidcsv/src
```

The Glaze benchmark targets are compiled with C++23 flags because current Glaze
headers use C++23 library facilities. The rest of the benchmark project remains
configured as C++20.

### Apache Arrow C++ comparisons

The [optional adapter](shared/arrow_reader.cpp) uses the native CSV
TableReader. The desktop run linked Arrow 24.0.0 from the Windows PyArrow
wheel. Python locates the SDK and runs the comparisons outside the timers.
Set up an x64 developer shell with the matching wheel installed.

```powershell
$arrow = python -c "from pathlib import Path; import pyarrow; print(Path(pyarrow.__file__).parent)"
$env:Path = "$arrow;$arrow/../pyarrow.libs;$env:Path"
$arrowArgs = @("-DCSV_BENCH_ARROW=ON", "-DARROW_INCLUDE_DIR=$arrow/include", "-DARROW_LIBRARY=$arrow/arrow.lib")
```

Pass `@arrowArgs` to the CMake configure step. A standalone Arrow C++ SDK
also works with its own header directory, shared library and runtime path.
The option defaults to off and only affects `csv_parser_multi_pass_bench`.

[Native structs](comparisons/native_structs/README.md),
[profiling and frequencies](comparisons/analysis/README.md) and
[vehicle IDs](comparisons/vehicle_ids/README.md) request 1, 4 and 12 workers.
One worker disables Arrow's parallel CSV reader. Higher settings limit its
CPU thread pool. Both libraries can use fewer threads on short inputs.
Parsing, temporary table construction, conversion to the requested result
and reader teardown are timed. Both readers accept quoted newlines.
The DataFrame comparison retains rapidcsv to measure editable documents.
The other refreshed comparisons omit rapidcsv to shorten the benchmark run.

## Datasets

The generated fixtures use the following eight columns. The row-count benchmark
also accepts other schemas, including the 26-column Craigslist vehicle listings.

```text
id,city,state,category,amount,quantity,flag,note
```

The generator supports three payload profiles.

- `clean`: deterministic scalar fields with no embedded commas, quotes, or
  line breaks.
- `quoted`: quoted commas and doubled quotes in the `note` column, but no
  embedded line breaks.
- `multiline`: quoted commas, doubled quotes, and embedded line breaks in the
  `note` column.

The generator supports two row shapes.

- `standard`: the original compact schema values
- `wide`: longer string values across the same 8 columns

Use enough rows to cross csv-parser's 10 MB chunk boundary when measuring
reader behavior. At least 500K rows is the project baseline for large-file
coverage.

Generate the sample used by the case commands.

```powershell
python benchmarks/scripts/generate_8col_dataset.py build/benchmarks/data/bench_8col_quoted_500000_rows_standard.csv --rows 500000 --profile quoted
```

The case commands use the Visual Studio generator’s `Release` directory. With a
single-config generator, use the executables directly under the build directory.

## Run the matrix

The [PowerShell runner](scripts/run_benchmarks.ps1) generates the fixtures, builds the standalone project, and runs the targets available in the build. By default it uses 500K and 5M rows for the clean, quoted and multiline profiles. It skips fast-cpp-csv-parser on multiline inputs.

```powershell
benchmarks/scripts/run_benchmarks.ps1
```

By default, the runner writes JSON to
`<case>/results/<row-spec>/<profile>/<executable>.json` and stores each input
once under `-DataDir` (default `build/benchmarks/data`). An explicit
`-ResultsDir` writes the complete matrix under one directory and copies
`benchmark_input.csv` into each input's profile directory.
The default layout splits results from `csv_parser_multi_pass_bench` by
workload. With `-ResultsDir`, that executable writes one combined report per
fixture. The [vehicle ID runner](comparisons/vehicle_ids/README.md) uses the
Craigslist input and writes its own samples.

Historical results ship with their cases. The repository tracks JSON measurements.
Reproducible CSV inputs stay outside version control.

The Python bindings have a separate suite for stdlib readers, pandas, and
PyArrow. [Python benchmark commands](../python/docs/benchmarks.md)

## Baseline environment

The original 500K- and 5M-row comparison matrix used the following environment.

- Windows 11 Home 25H2 (`OS build 26200.8246`)
- Visual Studio 2026 / MSVC 19.50
- Windows SDK `10.0.26100.0`
- C++20
- AVX2 enabled
- `CSV_ENABLE_THREADS=ON`
- Google Benchmark 1.8.5
- 12th Gen Intel(R) Core(TM) i5-12400
- 12 logical CPUs at ~2.5 GHz
- Samsung 990 EVO SSD storage

The file-to-struct and all-column checksum comparisons use Google Benchmark's
real-time clock for every library. The standalone rust-csv comparisons measure
wall time inside each executable. Each case records its measurement conditions. The historical read tables use median real time because some means on the 5M-row datasets were noisy.
