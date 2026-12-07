# CSV Parser Comparison Benchmarks

This directory is intentionally standalone. It is not referenced by the
top-level build, so comparison benchmarking remains opt-in and cannot slow
normal developer or CI builds.

## Compare csv-parser versions

Use Python 3.12+, Git, and CMake with a C++20 compiler on an AVX2-capable
x86 machine. The runner builds Release binaries from local Git refs and
working trees named with `--source LABEL=DIR`. It measures the same mmap
`CSVReader::read_row` loop across versions and verifies counts and active
workers. `--require-speculation` also checks that every multi-worker pass
used speculative parsing. Build artifacts are cached in
`build/version-compare/`.

The run used an Intel Core i5-12400 on Windows x64 (build 26300.9974) with
MSVC 19.51.36260.0 and C++20 Release/AVX2 builds. It counted rows and fields
from the 1.45 GB vehicle listings fixture (1,447,955,215 bytes) with
a comma delimiter and a header. Every pass returned 426,880 data rows and
11,098,880 fields. Each parallel sample reported 144 speculative chunks.
One worker used serial parsing. The runner warmed the file cache, discarded
one warm-up round, and shuffled case order in each of 13 measured rounds.

All three builds used the effective default input budget of 10,000,000 bytes
per parser worker. The candidate builds use commit
`838d7c64` with read-ahead disabled. The per-window control changes
only the threaded scheduler class, including compatibility methods for the
current scheduler interface. Comparing the two candidates isolates
coordinator reuse across source windows. The comparison with 5.0.0 also
includes the other reader changes since that release.

Throughput is input bytes divided by median elapsed time, in decimal GB/s.
The percentage columns compare the persistent coordinator with each baseline.

| Workers | 5.0.0 GB/s | Per-window GB/s | Persistent GB/s | vs. 5.0.0 | vs. per-window |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 0.906 | 0.905 | 0.895 | -1.3% | -1.2% |
| 4 | 1.916 | 1.965 | 2.005 | +4.7% | +2.0% |
| 8 | 2.620 | 2.763 | 2.801 | +6.9% | +1.4% |
| 12 | 2.897 | 2.978 | 3.061 | +5.6% | +2.8% |

![Median count throughput for csv-parser 5.0.0, the per-window control, and the persistent coordinator](../docs/assets/vehicles-count-versions.svg)

Across 4, 8, and 12 workers, median throughput was 4.7Ã¢â‚¬â€œ6.9% higher than
5.0.0. The persistent scheduler finished faster than the release in
12/13, 12/13, and 11/13 rounds, respectively. Against the per-window
control, the median gains were 2.0%, 1.4%, and 2.8% and the persistent
scheduler finished faster in 6/13, 8/13, and 9/13 rounds. The observed time
ranges overlapped at every worker count, so treat the scheduler-only
gains as tentative.

With one worker, both candidate builds take the same serial scheduling
path. The persistent build was 1.2% slower than the control and 1.3%
slower than the release by median throughput. Their observed ranges were
1,547Ã¢â‚¬â€œ1,681 ms, 1,551Ã¢â‚¬â€œ1,701 ms, and 1,532Ã¢â‚¬â€œ1,797 ms, respectively.

[Raw samples, input SHA-256, and build metadata](results/version_compare_vehicles_default_budget.json)
Ã‚Â· [Per-window control patch](version_compare/per-window-scheduler.patch)

Run this from the repository root in PowerShell with two fresh output
directories. Export the same candidate revision used for the benchmark, then
apply the per-window scheduler patch to one copy. The runner records raw
and LF-normalized source hashes. Use the LF-normalized hashes to compare Git
exports across checkout line-ending settings.

```powershell
git fetch origin tag 5.0.0
$candidate = '838d7c643dab93d3592e0c46530b0e25d65c818a'
$cache = 'build/version-compare'
$archive = "$cache/vehicles-repro-candidate.tar"
$persistent = "$cache/vehicles-repro-persistent"
$control = "$cache/vehicles-repro-per-window"
New-Item -ItemType Directory -Path $persistent, $control -ErrorAction Stop | Out-Null
git archive --format=tar --output=$archive $candidate
if ($LASTEXITCODE -ne 0) { throw 'Could not archive the candidate revision' }
foreach ($source in @($persistent, $control)) {
    tar -xf $archive -C $source
    if ($LASTEXITCODE -ne 0) { throw 'Could not extract the candidate revision' }
}
git apply --directory=$control benchmarks/version_compare/per-window-scheduler.patch
if ($LASTEXITCODE -ne 0) { throw 'Could not apply the control patch' }
python benchmarks/scripts/compare_csv_parser_versions.py 'path/to/vehicles.csv' 5.0.0 `
    --source "persistent=$persistent" --source "per-window=$control" `
    --workers 1 4 8 12 --rounds 13 --seed 359 --require-speculation `
    --expected-rows 426880 --expected-fields 11098880 `
    --output build/version-compare/vehicles-default-budget.json
```

To redraw the chart, compile [plot_count.cpp](version_compare/plot_count.cpp)
with C++20 and the svgplot include path. Pass the points file and desired
SVG path to the executable. To generate the points from the archived JSON
in PowerShell, run the following from the repository root.

```powershell
python -c "import json; r=json.load(open('benchmarks/results/version_compare_vehicles_default_budget.json')); print('\n'.join('%s %d %.8f' % (s['ref'],s['workers'],s['gb_per_s']) for s in r['summary']))" | Set-Content build/version-compare/count-points.txt -Encoding ascii
```

### Collecting mapped records into a vector

On the 2.186 GB quoted fixture, both methods read all 25 million records
into a single vector. Each element retains a decoded string, an integer and
a double. The iterator case constructs the vector from move iterators over
`rows<T>()`. The chunk case calls `read_chunk(out, out.max_size())` once on
the same reader configuration. Neither case reserves using the known row
count. Timing includes file open and reader teardown. Vector destruction and
the independent ordered checksum are outside the timed region.

| Workers | Previous iterator (s) | Current iterator (s) | Typed chunk (s) | Typed chunk (GB/s) | Gain vs. current iterator |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 9.461 | 10.177 | 9.722 | 0.225 | +4.7% |
| 4 | 5.236 | 5.291 | 4.785 | 0.457 | +10.6% |
| 8 | 4.444 | 4.696 | 4.246 | 0.515 | +10.6% |
| 12 | 3.814 | 3.998 | 3.700 | 0.591 | +8.0% |

These are warm-cache wall-clock medians on an Intel Core i5-12400, using
MSVC 19.51, C++20 Release/AVX2 and Google Benchmark 1.8.5. The candidate
used seven randomly interleaved repetitions at each worker count for each
method. The previous iterator used five repetitions on commit `8097c28b`
in two runs bracketing the candidate. The percentage compares methods in
the same executable. The reader used the default 10 MB per worker and
read-ahead off. Each independent validation returned the ordered checksum
`2409521572366396405`. Single-threaded validation reported zero speculative
chunks and parallel validation reported 219. [Raw measurements and build metadata](results/25000000_rows/quoted/native_structs_read_chunk.json)

The initial single-thread iterator median was 7.6% slower than the previous
commit. In a follow-up targeting only that iterator, five pairs of fresh
processes alternated the old and new binaries. Medians were 9.543 s before
and 9.084 s after, and the current build finished first in three pairs.
The initial serial regression did not reproduce.

Use the Google Benchmark executable and quoted input from the file-to-native-struct
benchmark. On Windows, the following runs both methods at all four worker counts.

```powershell
& $exe '--benchmark_filter=BM_csv_parser_collect_trade(_chunk)?_8col/(1|4|8|12)/real_time$' `
    --benchmark_min_time=1x --benchmark_repetitions=7 --benchmark_enable_random_interleaving=true $file
```

## Indexed editor

Build `csv_parser_indexed_bench` with the standalone benchmark project.
Passing `-DCSV_BENCH_SMOKE_ONLY=ON` skips downloading comparison libraries.
Run `csv_parser_indexed_bench input.csv` on a CSV with a header and data rows.
It reports elapsed milliseconds to the first 64 readable records, elapsed
milliseconds to the complete index, and latency of editing one cell in the
last row. The benchmark leaves the input file untouched.

## Executive Summary

These benchmarks were run on:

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

The short version:

- `fast-cpp-csv-parser` remains a strong single-parser-worker baseline,
  especially on smaller raw read loops.
- With positional access and 4+ parser workers, `csv-parser` overtakes
  `fast-cpp-csv-parser` on clean and quoted read workloads.
- `csv-parser` beats Glaze's CSV reader on the mixed string/numeric/quoted
  workloads shown below, including the no-background-thread path.
- `csv-parser` wins the materialization and materialize+aggregation ETL
  benchmarks shown below, while also supporting multiline CSV that
  `fast-cpp-csv-parser` cannot parse.
- `csv-parser` beats `rapidcsv` for both DataFrame load and edited load+save
  workflows at 500K and 5M rows.

The file-to-struct and all-column checksum comparisons use Google Benchmark's
real-time clock for every library. The standalone rust-csv comparisons measure
wall time inside each executable.

## Scope

- `bound_read_bench` compares positional rows, bound reads, and Strasser using
  the same caller-owned destination types on a single thread. The three workloads
  select city/quantity/amount, note/quantity/amount, or all eight columns. Run on
  the clean and quoted fixtures with the same command-line flags as the other
  read benchmarks. The row count and checksum let you compare results across
  modes for each workload.

- `csv_parser_read_bench`: read benchmarks for this library, using the filename
  constructor and therefore the native mmap parser where supported.
- `csv_parser_multi_pass_bench` includes materialization, multi-pass ETL,
  file-to-struct collection, and single-pass checksums over all eight columns.
- `csv_parser_fast_cpp_read_bench`: one-binary positional-read comparison
  between this library, `fast-cpp-csv-parser`, and Glaze. It labels scheduling
  explicitly: `csv-parser` no-background-thread, `csv-parser` SPSC
  producer/consumer, `csv-parser` speculative parallel parsing, and
  `fast-cpp-csv-parser` SPSC-style background I/O.
- `fast_cpp_csv_parser_read_bench`: read-focused benchmarks for
  `fast-cpp-csv-parser`.
- `fast_cpp_csv_parser_multi_pass_bench`: single-parser-worker materialization
  and multi-pass ETL-style benchmarks for `fast-cpp-csv-parser`, materializing
  into named-field row structs before running repeated passes.
- `glaze_csv_read_bench`: read-focused benchmarks for Glaze's CSV reader,
  materializing into reflected row structs through `glz::read<glz::opts_csv>`.
- `glaze_csv_multi_pass_bench`: single-parser-worker materialization and
  multi-pass ETL-style benchmarks for Glaze, using reflected row structs with
  native numeric deserialization for the aggregation fields.
- `dataframe_rapidcsv_roundtrip_bench`: table/round-trip-oriented benchmarks
  comparing this library's `DataFrame` workflow with `rapidcsv`, including
  load-only and edited full round-trip cases.

The rapidcsv round-trip benchmark uses `rapidcsv::Document::Save()` for the
rapidcsv write side. The csv-parser benchmark writes through this library's
`CSVWriter`, so benchmark names call that out explicitly.

## Configure

From the repository root:

```powershell
cmake -S benchmarks -B build/benchmarks -DCMAKE_BUILD_TYPE=Release
cmake --build build/benchmarks --config Release
```

By default, CMake uses `FetchContent` for Google Benchmark and the comparison
libraries if they are not already available. For offline or pinned dependency
work, provide local include directories instead:

```powershell
cmake -S benchmarks -B build/benchmarks `
  -DFAST_CPP_CSV_PARSER_INCLUDE_DIR=C:/src/fast-cpp-csv-parser `
  -DGLAZE_INCLUDE_DIR=C:/src/glaze/include `
  -DRAPIDCSV_INCLUDE_DIR=C:/src/rapidcsv/src
```

The Glaze benchmark targets are compiled with C++23 flags because current Glaze
headers use C++23 library facilities. The rest of the benchmark project remains
configured as C++20.

## Datasets

The benchmark programs expect a CSV file with this 8-column schema:

```text
id,city,state,category,amount,quantity,flag,note
```

Three payload profiles are supported:

- `clean`: deterministic scalar fields with no embedded commas, quotes, or
  line breaks.
- `quoted`: quoted commas and doubled quotes in the `note` column, but no
  embedded line breaks.
- `multiline`: quoted commas, doubled quotes, and embedded line breaks in the
  `note` column.

Two row shapes are supported:

- `standard`: the original compact schema values
- `wide`: longer string values across the same 8 columns

Use enough rows to cross csv-parser's 10 MB chunk boundary when measuring
reader behavior. At least 500K rows is the project baseline for large-file
coverage.

## How To Run

Example run:

```powershell
build/benchmarks/Release/csv_parser_read_bench.exe --benchmark_format=json data/bench_8col_500k.csv
build/benchmarks/Release/csv_parser_multi_pass_bench.exe --benchmark_format=json data/bench_8col_500k.csv
build/benchmarks/Release/csv_parser_fast_cpp_read_bench.exe --benchmark_format=json data/bench_8col_500k.csv
build/benchmarks/Release/bound_read_bench.exe --benchmark_format=json data/bench_8col_500k.csv
build/benchmarks/Release/fast_cpp_csv_parser_read_bench.exe --benchmark_format=json data/bench_8col_500k.csv
build/benchmarks/Release/fast_cpp_csv_parser_multi_pass_bench.exe --benchmark_format=json data/bench_8col_500k.csv
build/benchmarks/Release/glaze_csv_multi_pass_bench.exe --benchmark_format=json data/bench_8col_500k.csv
build/benchmarks/Release/dataframe_rapidcsv_roundtrip_bench.exe --benchmark_format=json data/bench_8col_500k.csv
```

Or use the helper script, which generates the default 500K-row dataset, builds
the standalone benchmark tree, and runs any benchmark executables that were
available in the build:

```powershell
benchmarks/scripts/run_benchmarks.ps1
```

For Python reader comparisons against stdlib `csv.reader`, build the Python
binding and run:

```powershell
python python/benchmarks/compare_readers.py path/to/input.csv
```

The Python helper prints one tab-separated line per available variant with file
path, file size, rows, columns, elapsed seconds, MiB/s, and rows/s. The matrix
compares stdlib `csv.reader`, `csvpy.reader`, stdlib `csv.DictReader`, and
`csvpy.DictReader`, with separate `csvpy` string-only and `cast=True` runs.

The script writes JSON results to
`benchmarks/results/<row-count>_rows/<profile>/<benchmark-name>.json` and also
copies the exact input CSV locally to
`benchmarks/results/<row-count>_rows/<profile>/benchmark_input.csv`.

By default it runs `clean`, `quoted`, and `multiline` payloads at 500K rows and
5M rows. The helper skips the `fast-cpp-csv-parser` benchmarks on `multiline`
payloads because that library does not support quoted line breaks.

## csv-parser vs rust-csv

### File to native structs

The top-level README ranks file-to-struct throughput on one 2.19 GB CSV in
decimal MB/s. Each bar is the input byte count divided by the median
wall time in seconds and by 1,000,000. The times come from the
`csv_parser_multi_pass_bench` Google Benchmark executable.

All five libraries read the same eight-column file. Each row retains an owned
`note` string, integer `quantity`, and double `amount`.
C++ fills a `std::vector<Trade>` and Rust a `Vec<Trade>`. csv-parser uses
`rows<Trade>()`. rust-csv uses Serde and runs in-process through a native
library. Glaze maps the named fields using its metadata API and skips the
other five. Its timed read includes loading the file into the buffer Glaze
parses. Ben Strasser's fast-cpp-csv-parser resolves the three headers once
and writes directly into the struct members passed to `read_row`. Its
background I/O thread is disabled for the single-thread comparison.
To qualify, each reader must decode the CSV quoting before storing the
string in the struct. For example, the CSV field `"Phoenix ""alpha"" intake, batch 0"`
must produce the string `Phoenix "alpha" intake, batch 0`. That decoding
is part of the timed read.

The libzsv v1.4.4 fast engine is disqualified on this fixture. The Windows
release returned raw quoted values in the last column, including with a
column filter initialized before parsing. The ranked libzsv result uses
its single-threaded compatibility engine, which passed verification.
Its row callback resolves the
three headers once, converts the numeric fields with `std::from_chars`,
and copies the decoded note into the destination vector.
The Release build used MSVC 19.51 with C++23 for the Glaze-enabled executable,
rustc 1.95.0, rust-csv 1.4.0, Glaze v7.5.0, and fast-cpp-csv-parser at
[`574a9fe`](https://github.com/ben-strasser/fast-cpp-csv-parser/tree/574a9fe4d323ba63416877a4a5fe59088d37aa34).

The deterministic fixture has **25,000,000 rows and 2,186,286,530 bytes**.
We chose the standard-width quoted profile by its middle file size at a fixed
row count. At 2.5 million rows, clean, quoted, and multiline averaged 59, 86,
and 89 input bytes per record, respectively. The larger quoted file averages
87 bytes per record and includes commas and doubled quotes in the retained
string. All five readers can consume it unchanged.

Each case ran once to warm the cache. Google Benchmark then randomly interleaved
nine measured repetitions of all seven configurations in one process. csv-parser
used its default budget of 10,000,000 bytes per parser worker and read-ahead off.
The parallel cases used the persistent coordinator. Timing includes file open, parsing,
string ownership, and reader teardown. It pauses before the vector and its
strings are destroyed.
Every ranked configuration returned 25 million rows with the same order-sensitive
checksum, `2409521572366396405`. The CSV's SHA-256 is
`142fa31521ff90f758b700f28162ead88445cbc6327dd4a53277779e4cc57637`.
[Google Benchmark samples](results/25000000_rows/quoted/native_structs_per_worker.json)

| Reader | Median seconds | Median GB/s | Run range (GB/s) | Throughput CV |
|---|---:|---:|---:|---:|
| csv-parser, 12 workers | 4.117 | 0.531 | 0.489–0.565 | 5.8% |
| csv-parser, 4 workers | 5.688 | 0.384 | 0.381–0.412 | 3.0% |
| libzsv v1.4.4 compat, 1 thread | 6.659 | 0.328 | 0.301–0.356 | 5.6% |
| rust-csv, 1 thread | 6.894 | 0.317 | 0.301–0.337 | 3.8% |
| fast-cpp-csv-parser, 1 thread | 7.599 | 0.288 | 0.274–0.312 | 4.0% |
| Glaze, 1 thread | 9.261 | 0.236 | 0.215–0.248 | 4.0% |
| csv-parser, 1 thread | 9.662 | 0.226 | 0.219–0.240 | 2.5% |

The throughput CV is the sample standard deviation divided by the mean across
the nine repetitions. The earlier run on this fixture is archived separately.
[Earlier six configurations](results/25000000_rows/quoted/native_structs.json) · [Earlier libzsv run](results/25000000_rows/quoted/native_structs_zsv.json)

#### Earlier 2.5-million-row results

The smaller fixtures also measure clean records and quoted fields with embedded
newlines. Strasser's reader ends each record at a physical line break, so it
has no multiline result. [Clean](results/2500000_rows/clean/native_structs.json)
· [Quoted](results/2500000_rows/quoted/native_structs.json) · [Multiline](results/2500000_rows/multiline/native_structs.json)

Median throughput in GB/s, using the full input file size:

| Reader | Clean | Quoted | Multiline |
|---|---:|---:|---:|
| csv-parser, 12 workers | 0.460 | 0.547 | 0.482 |
| csv-parser, 4 workers | 0.399 | 0.443 | 0.406 |
| rust-csv, 1 thread | 0.306 | 0.337 | 0.326 |
| fast-cpp-csv-parser, 1 thread | 0.289 | 0.291 | Unsupported |
| Glaze, 1 thread | 0.260 | 0.220 | 0.224 |
| csv-parser, 1 thread | 0.240 | 0.212 | 0.234 |

#### Reproduce the README graphs

From the repository root in PowerShell, generate the quoted file and run the
existing Google Benchmark collection cases. Supply `$zsvInclude` and
`$zsvLibrary` as absolute paths to the include directory and link library
for [libzsv v1.4.4](https://github.com/liquidaty/zsv/releases/tag/v1.4.4).
For a shared build, put its DLL beside the benchmark executable or on
`PATH` before running it.

```powershell
cmake -S benchmarks -B build/google-structs -DCSV_BENCH_RUST_CSV=ON -DCSV_BENCH_ZSV=ON `
  "-DZSV_INCLUDE_DIR=$zsvInclude" "-DZSV_LIBRARY=$zsvLibrary" -DCMAKE_BUILD_TYPE=Release
cmake --build build/google-structs --config Release --target csv_parser_multi_pass_bench
$exe = "build/google-structs/Release/csv_parser_multi_pass_bench.exe"
$file = "build/rust-comparison-data/bench_8col_quoted_25000000_rows_standard.csv"
python benchmarks/scripts/generate_8col_dataset.py $file --rows 25000000 --profile quoted --row-shape standard
foreach ($peer in "glaze", "strasser", "zsv") {
    & $exe --verify-trade-peer $peer $file
    if ($LASTEXITCODE -ne 0) { throw "Invalid $peer output" }
}
& $exe --benchmark_filter=collect_trade --benchmark_min_time=1x $file | Out-Null
if ($LASTEXITCODE -ne 0) { throw "Warmup failed" }
& $exe --benchmark_filter=collect_trade --benchmark_min_time=1x --benchmark_repetitions=9 `
  --benchmark_enable_random_interleaving=true --benchmark_display_aggregates_only=true `
  "--benchmark_context=profile=quoted,input_bytes=$((Get-Item $file).Length),fixture_rows=25000000" `
  --benchmark_out_format=json --benchmark_out=build/native_structs.json $file
if ($LASTEXITCODE -ne 0) { throw "Measurement failed" }
```

The Windows measurement uses the v1.4.4 release's x64 MinGW archive. To
link it into an MSVC benchmark, unpack the archive and set `$zsvRoot` to
the absolute path of the unpacked directory containing `include` and `lib`.
Run this in an x64 Visual Studio Developer PowerShell with MinGW-w64's
`gcc` on `PATH`. The DLL wraps the upstream archive using its C exports.

```powershell
@'
LIBRARY zsv-bench
EXPORTS
    zsv_new
    zsv_delete
    zsv_parse_more
    zsv_finish
    zsv_cell_count
    zsv_get_cell
    zsv_set_row_handler
    zsv_abort
'@ | Set-Content "$zsvRoot/zsv-bench.def"
gcc -shared -static-libgcc -o "$zsvRoot/zsv-bench.dll" "$zsvRoot/zsv-bench.def" "$zsvRoot/lib/libzsv.a"
lib.exe /nologo "/def:$zsvRoot/zsv-bench.def" /machine:x64 "/out:$zsvRoot/zsv-bench.lib"
$zsvInclude = "$zsvRoot/include"
$zsvLibrary = "$zsvRoot/zsv-bench.lib"
$env:PATH = "$zsvRoot;$env:PATH"
```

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

The generator uses decimal MB/s if more than half the libraries in a chart
have a best displayed throughput below 1 GB/s before rounding. Each library
counts once, using its fastest displayed worker configuration. All other
charts use decimal GB/s.

To reproduce the checksum for Rust and
each C++ worker count, build the standalone executables below and use the same
25-million-row file.

```powershell
benchmarks/rust-csv/target/release/rust-csv-bench.exe collect $file 1
foreach ($workers in 1, 4, 12) {
    build/rust-comparison/Release/csv_parser_collection_bench.exe collect $file $workers
}
```

### Streaming checksum and peak memory

Each reader opens the same 2.19 GB quoted CSV used for the struct comparison and
hashes all **200 million fields** in file order. The first CSV record supplies
the header. Each data field contributes its decoded byte length as a little-endian
64-bit integer, followed by its decoded bytes, to one FNV-1a 64-bit checksum.
Empty fields still contribute a length, doubled quotes decode to literal quotes,
and numeric fields retain their original text. Every pass produced 25,000,000
rows and `0xaa191d605448819e`. We also computed this checksum independently
from the fixture generator's row values.

| Reader | Median seconds | GB/s | Median peak MiB | Highest peak MiB |
|---|---:|---:|---:|---:|
| csv-parser, 12 workers | 5.588 | 0.391 | 513.3 | 513.6 |
| rust-csv, 1 thread | 6.330 | 0.345 | 5.8 | 5.8 |
| csv-parser, 4 workers | 6.704 | 0.326 | 191.2 | 191.4 |
| fast-cpp-csv-parser, 1 thread | 7.236 | 0.302 | 8.1 | 8.1 |
| csv-parser, 1 thread | 11.275 | 0.194 | 69.6 | 69.7 |
| Glaze, 1 thread | 15.320 | 0.143 | 2,090.2 | 2,090.2 |
| rapidcsv, 1 thread | 25.017 | 0.087 | 8,688.6 | 8,688.7 |

csv-parser uses `CSVRow::to_sv_range()` and hashes the decoded field views on
the consumer thread. rust-csv reuses a single `ByteRecord`. fast-cpp-csv-parser
reads eight pointers into its row buffer with its background I/O thread disabled.
Glaze reads the file into one input buffer and hashes each decoded row as it is
emitted. rapidcsv 8.97 loads its `Document`, then hashes borrowed views of its
cells. All five compute the checksum without writing an output file.

One full pass per configuration warmed the file cache. Each of five measured
rounds ran every configuration once in shuffled order on Windows 11 with a
Core i5-12400 and 32 GB of RAM. A fresh process handled each pass.
The Release executable used MSVC 19.51 (C++23, AVX2) and rustc 1.95.0.
Google Benchmark times file open, reading, decoding, hashing, and reader
destruction. Throughput uses the input's 2,186,286,530 bytes
divided by median elapsed seconds in decimal GB/s. Windows records the process
peak working set over its lifetime, including resident mapped pages, parser
buffers, and the executable. The two memory columns show the median and largest
of the five process peaks in MiB (1,048,576 bytes). The JSON pairs each elapsed
time with its process peak. [All samples](results/25000000_rows/quoted/all_columns_checksum.json)

Use the Release executable and fixture from **Reproduce the README graphs**
above. The runner discovers the checksum cases included in the build and checks
the row count and digest after every pass.

```powershell
& $exe --benchmark_filter=checksum_all_8col --benchmark_min_time=1x $file | Out-Null
if ($LASTEXITCODE -ne 0) { throw "Warmup failed" }
python benchmarks/scripts/measure_checksum_memory.py $exe $file build/all_columns_checksum.json `
  --runs 5 --expected-rows 25000000 --expected-checksum 0xaa191d605448819e
```

For a quick correctness check, generate the same quoted profile with `--rows 10`
and run with `--runs 1 --expected-rows 10 --expected-checksum 0x005872ef8d4a25eb`.
For a multiline fixture, use `--case-filter '^(?!BM_strasser_)'` with the
memory runner. fast-cpp-csv-parser ends a record at a physical line break and
cannot read quoted embedded newlines.

#### Comparing row and column checksum paths

On the 25-million-row quoted fixture, `read_row()` was faster than direct
`chunk_parallel_apply()` for the file-order checksum in every paired run.
At 12 parser workers, the respective demand-only medians were 0.374 and
0.283 GB/s. The independent column checksum reached 0.444 GB/s.
[Read-ahead experiment and raw samples](experiments/read_ahead.md)

The opt-in Google Benchmark cases run the same file-order checksum through
`CSVReader::read_row()` and `chunk_parallel_apply()`. The direct chunk case
keeps eight column views and visits their fields in row order. The buffered
case first gathers field views by column. Both feed the same FNV-1a state in
the same order as the cross-library benchmark.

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

To run the comparison in PowerShell, use the Google Benchmark executable and
quoted fixture from above. The runner enables `CSV_BENCH_CHUNK_CHECKSUM=1`
for its child processes.

```powershell
cargo build --release --locked --manifest-path benchmarks/rust-csv/Cargo.toml --target-dir build/checksum-oracle
$oracle = "build/checksum-oracle/release/rust-csv-bench.exe"
python benchmarks/scripts/compare_chunk_apply_checksum.py $exe $oracle $file build/chunk-checksum.json `
  --expected-rows 25000000 --expected-row-checksum 0xaa191d605448819e `
  --workers 1 4 12 --ordered-chunk direct --runs 5
```

### Vehicle listing ID aggregation

Each reader opens the same 1.45 GB Craigslist `vehicles.csv`, locates `id` by
name, and computes its count, minimum, maximum, and sum. The table shows
file size divided by median elapsed time in decimal MB/s.

| Reader | Threads or parser workers | Median seconds | MB/s |
|---|---:|---:|---:|
| csv-parser | 12 | 0.482 | 3004.7 |
| csv-parser | 4 | 0.646 | 2239.9 |
| Glaze | 1 | 1.316 | 1100.6 |
| csv-parser | 1 | 1.471 | 984.4 |
| rust-csv | 1 | 1.672 | 865.8 |
| fast-cpp-csv-parser | 1 | 1.772 | 817.3 |
| libzsv compat | 1 | 3.971 | 364.7 |
| rapidcsv | 1 | 6.335 | 228.6 |

The file has **426,880 listings** and 26 columns. The minimum ID is
7,207,408,119, the maximum is 7,317,101,084, and their sum is
3,121,127,414,417,683. The runner checks all four aggregates against
Python’s CSV reader after every pass. Each configuration gets one warmup
and eight timed passes in rotating, reversed order, one process at a time.
Timing covers opening the input, parsing and aggregating IDs, and releasing
the reader. [All 64 samples](results/vehicle-id-aggregation.csv)

The Windows 11 host used an Intel Core i5-12400 and a WD40EZAZ SATA HDD.
The csv-parser executable used MSVC 19.51 and C++20. The C++ adapters used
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
described under [Reproduce the README graphs](#reproduce-the-readme-graphs).

```powershell
cmake --build build/google-structs --config Release --target csv_parser_multi_pass_bench csv_parser_collection_bench
cargo build --release --locked --manifest-path benchmarks/rust-csv/Cargo.toml
python benchmarks/scripts/compare_rust_csv.py --vehicles-only --vehicles "path/to/vehicles.csv" `
  --cpp build/google-structs/Release/csv_parser_collection_bench.exe `
  --rust benchmarks/rust-csv/target/release/rust-csv-bench.exe `
  --vehicle-peers build/google-structs/Release/csv_parser_multi_pass_bench.exe `
  --vehicle-engines glaze rapidcsv zsv strasser --runs 8 --output build/vehicle-id-aggregation.csv
```

### Standalone workloads

- **ID aggregation.** C++ binds the named `id` column to a 64-bit integer. Rust
  looks up `id` in the header once and reuses a `ByteRecord`, converting just that
  field. Both compute the row count, minimum, maximum, and sum. The vehicle file
  has 426,880 data rows, 26 columns, and 1,447,955,215 bytes.
  [Craigslist Used Cars dataset](https://www.kaggle.com/austinreese/craigslist-carstrucks-data/version/7)
- **Owned collection.** Each `Trade` keeps the decoded `note` string, an integer
  `quantity`, and a double `amount`. C++ constructs a `std::vector<Trade>` from
  move iterators over `reader.rows<Trade>()`. Rust uses Serde and collects the
  deserialized records into a `Vec<Trade>`. Both vectors grow as records arrive.
  The quoted and multiline profiles put the escapes and line breaks in `note`,
  so the benchmark pays to decode and retain them. [rust-csv](https://github.com/BurntSushi/rust-csv)

### Throughput

The unit is decimal GB/s of input, computed from file size divided by median
elapsed seconds. Each configuration ran once to warm the file cache and eight
more times for measurement. The runner rotated and reversed the executable order
within each workload. Timings include opening the file, processing the header,
reading all records, and closing the reader. Collection timing also includes vector
growth and string ownership. Checksum calculation and vector destruction happen
after the timer stops.

The machine ran Windows 11 on an Intel Core i5-12400 (6 cores, 12 logical CPUs).
C++ used MSVC 19.51 in C++20 Release mode with AVX2 and memory-mapped input.
Rust used rustc 1.95.0, Cargo's default release profile, and the buffered file reader
in `csv` 1.4.0. Both single-thread cases read on the calling thread. The parallel
columns use C++ speculative parsing with a configured pool of 4 or 12 workers.
The benchmark sets the speculative file-size threshold to zero so shorter custom
fixtures can also use those workers. Every published file exceeds the library's
default 50 MiB threshold. The runner checks the speculative chunk count after each read.

| Workload | Input | rust-csv, 1 thread | csv-parser, 1 thread | csv-parser, 4 workers | csv-parser, 12 workers |
|---|---|---:|---:|---:|---:|
| ID aggregation | Vehicles | 1.024 | 1.164 | 2.495 | 3.782 |
| ID aggregation | Clean | 0.610 | 0.424 | 0.887 | 1.269 |
| ID aggregation | Quoted | 0.625 | 0.463 | 1.101 | 1.278 |
| ID aggregation | Multiline | 0.642 | 0.479 | 0.871 | 1.377 |
| Owned collection | Clean | 0.292 | 0.231 | 0.392 | 0.460 |
| Owned collection | Quoted | 0.330 | 0.249 | 0.459 | 0.586 |
| Owned collection | Multiline | 0.333 | 0.253 | 0.442 | 0.541 |

On the vehicle file, single-threaded C++ finished ahead in all eight paired runs.
Its median was 1.244 s against Rust's 1.414 s, or 14% more throughput. The
12-worker median was 0.383 s. On the three generated files, Rust led both
single-threaded workloads. Four C++ workers overtook Rust on all three, including
collection with embedded newlines. With 12 workers, C++ collected 1.58–1.77×
as many input bytes per second as single-threaded Rust.

The Python runner independently reads each input with the standard-library CSV reader.
It verifies the ID aggregates and an order-sensitive checksum over every retained
string, quantity, and double. The raw samples include elapsed seconds, input bytes,
validated results, execution order, and C++ chunk counts. [Raw samples](results/rust-csv-samples.csv)

### Reproduce the comparison

From the repository root, build the two executables and generate the three
2.5-million-row inputs. Cargo builds the Rust executable.

```powershell
cmake -S benchmarks -B build/rust-comparison -DCSV_BENCH_SMOKE_ONLY=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/rust-comparison --config Release --target csv_parser_collection_bench
cargo build --release --locked --manifest-path benchmarks/rust-csv/Cargo.toml

$data = "build/rust-comparison-data"
foreach ($profile in "clean", "quoted", "multiline") {
    python benchmarks/scripts/generate_8col_dataset.py `
      "$data/bench_8col_${profile}_2500000_rows_standard.csv" --rows 2500000 --profile $profile
}
python benchmarks/scripts/compare_rust_csv.py `
  --cpp build/rust-comparison/Release/csv_parser_collection_bench.exe `
  --rust benchmarks/rust-csv/target/release/rust-csv-bench.exe `
  --vehicles "path/to/vehicles.csv" --data-dir $data --output build/rust-comparison-samples.csv
```

With a single-config CMake generator, the C++ executable is directly under
`build/rust-comparison`. Use the native executable paths on your platform.
`--rows`, `--runs`, and `--workers` override the generated input size, measured
repetitions, and C++ worker counts. The Rust reader always runs on one thread.

## csv-parser vs fast-cpp-csv-parser

### What To Compare

There are two very different stories here:

1. **Raw parsing throughput**
   - Count rows
   - Read rows
   - Minimal downstream work

2. **Actual ETL / aggregation work**
   - Materialize rows into a reusable row structure
   - Run repeated passes over the data
   - Pay the cost of turning bytes into something you can work with

`fast-cpp-csv-parser` is excellent at the first category. These benchmarks are
included because that speed is real and worth acknowledging.

The second category is where `csv-parser` pulls ahead in these runs. It is
faster on the materialize and materialize+multi-pass workloads shown below, and
it supports multiline CSV files that `fast-cpp-csv-parser` cannot parse.

One more important point: the materialization and multi-pass ETL comparisons
below are intentionally single-parser-worker runs to stay as apples-to-apples
as possible.
In real use, `fast-cpp-csv-parser` stops at parsing. The caller owns row
materialization, repeated-pass analysis, and any thread-pool or chunk-parallel
orchestration.
`csv-parser` ships those higher-level pieces out of the box, including
`chunk_parallel_apply()`, so the benchmark is conservative with respect to the
actual library surface each user gets.

### Raw Parse Throughput

Median real time, 8-column datasets.

| Dataset | csv-parser count | fast-cpp count | csv-parser read | fast-cpp read |
| --- | ---: | ---: | ---: | ---: |
| 500K clean | 146.5 ms | 81.8 ms | 164.9 ms | 82.8 ms |
| 500K quoted | 197.2 ms | 118.8 ms | 223.5 ms | 136.2 ms |
| 5M clean | 547.6 ms | 881.5 ms | 1,087 ms | 944.2 ms |
| 5M quoted | 665.4 ms | 1,153 ms | 1,140 ms | 1,164 ms |

That is the honest "bytes in, rows out" picture. `fast-cpp-csv-parser` wins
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

That is the core performance story for modern `csv-parser`: positional reads
scale with worker threads and overtake `fast-cpp-csv-parser` by 4 threads on
these clean and quoted runs.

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

### Takeaway

- `fast-cpp-csv-parser` is still a strong single-parser-worker raw-read
  baseline on the inputs it supports.
- `csv-parser` wins the positional-read comparison once 4 parser workers are
  available.
- `csv-parser` wins the materialization and ETL-style tables above.
- `csv-parser` handles quoted line breaks; `fast-cpp-csv-parser` does not.

## csv-parser vs Glaze

Glaze was added because its reflected struct API is a natural comparison point
for users who want typed CSV deserialization. Its CSV reader is much smaller and
simpler than csv-parser's parser core, which is a reasonable tradeoff for a
general serialization library. These results measure a mixed workload with
strings, quoted fields, numeric fields, and row-oriented access. A dense
number-heavy CSV may move the relative numbers, but this mixed workload is a
realistic target for csv-parser.

### Raw Mixed Read Throughput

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

## csv-parser vs rapidcsv

The benchmark edits two columns before save paths, so the test is not merely
"load a file and dump it back unchanged." Both libraries are asked to do small,
realistic table mutation work.

These rapidcsv comparisons are single-threaded table load/save benchmarks. They
do not include a speculative parallel `CSVReader`, `DataFrameExecutor`,
`column_parallel_apply()`, or `chunk_parallel_apply()`; using those primitives
would likely widen the gap for real ETL workloads.

### 500K Rows

Median real time, lower is better.

| Dataset | csv-parser load | rapidcsv load | csv-parser load+save | rapidcsv load+save |
| --- | ---: | ---: | ---: | ---: |
| clean | 156.7 ms | 244.7 ms | 310.5 ms | 683.0 ms |
| quoted | 211.6 ms | 330.1 ms | 409.8 ms | 890.5 ms |
| multiline | 220.4 ms | 325.2 ms | 412.7 ms | 905.8 ms |

### 5M Rows

Median real time, lower is better.

| Dataset | csv-parser load | rapidcsv load | csv-parser load+save | rapidcsv load+save |
| --- | ---: | ---: | ---: | ---: |
| clean | 666.3 ms | 2,587 ms | 2,070 ms | 7,140 ms |
| quoted | 951.6 ms | 3,450 ms | 2,910 ms | 10,425 ms |
| multiline | 771.1 ms | 3,494 ms | 2,515 ms | 8,987 ms |

### Headline Ratios

Some representative median ratios:

| Workflow | Dataset | Result |
| --- | --- | ---: |
| Load | 500K clean | csv-parser 1.56x faster |
| Load+save | 500K quoted | csv-parser 2.17x faster |
| Load | 5M multiline | csv-parser 4.53x faster |
| Load+save | 5M clean | csv-parser 3.45x faster |
| Load+save | 5M quoted | csv-parser 3.58x faster |

## Notes On Interpretation

- These are Windows/MSVC results. The relative ordering may shift on different
  compilers, CPUs, or storage setups.
- Google Benchmark adds its own harness overhead, so absolute runtimes here are
  not the same as a minimal hand-timed production loop. Real-world throughput is
  often somewhat better, especially for the shortest benchmarks.
- The Strasser and Glaze thread-count comparisons are Google Benchmark tests too. They are useful
  for relative comparisons, but a dedicated application loop will usually give a
  cleaner view of peak throughput.
- Some row-count benchmarks showed noisy count-only means on the 5M datasets, so
  the tables above use **median real time** instead of means.
- The `multiline` profile matters. Many CSV libraries look great until quoted
  line breaks appear.
- "Faster parser" and "faster ETL tool" are not the same claim. This directory
  intentionally measures both.

## Result Files

Raw JSON outputs for the current benchmark runs live under:

```text
benchmarks/results/
```

The repository tracks the benchmark JSON files. The generated CSV inputs are
kept out of git because they are large and reproducible.

Each profile directory may contain:

- `benchmark_input.csv`: the exact generated input used for the run, ignored by
  git
- `csv_parser_read_bench.json`
- `csv_parser_multi_pass_bench.json`
- `csv_parser_fast_cpp_read_bench.json` where applicable; includes the
  side-by-side csv-parser, fast-cpp-csv-parser, and Glaze read comparison when
  those dependencies are available
- `bound_read_bench.json` for clean and quoted profiles when fast-cpp-csv-parser
  is available
- `fast_cpp_csv_parser_read_bench.json` where applicable
- `fast_cpp_csv_parser_multi_pass_bench.json` where applicable
- `glaze_csv_read_bench.json` where applicable
- `glaze_csv_multi_pass_bench.json` where applicable
- `dataframe_rapidcsv_roundtrip_bench.json`
