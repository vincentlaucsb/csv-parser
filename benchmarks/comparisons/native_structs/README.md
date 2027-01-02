# File to native structs

The top-level README ranks file-to-struct throughput on one 2.19 GB CSV in
decimal MB/s. Each median is the input byte count divided by the median
wall time in seconds and by 1,000,000. The times come from the
`csv_parser_multi_pass_bench` Google Benchmark executable.

All six libraries read the same eight-column file. Each row retains an owned
`note` string, integer `quantity`, and double `amount`.
C++ fills a `std::vector<Trade>` and Rust a `Vec<Trade>`. csv-parser uses
`std::vector<Trade>(reader)` with a comma delimiter and header row zero.
The [C++20 desktop study](../../internal/native_structs/desktop.md) compares
the iterator, chunk and direct collectors on the same inputs. The
[paired AVX2 study](../../internal/native_structs/README.md#windows-desktop-confirmation)
isolates the effect of reusing SIMD masks.
rust-csv uses Serde and runs in-process through a native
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
Apache Arrow C++ 24.0.0 projects the three columns as UTF-8 text,
32-bit integers and doubles. The timed code reads a table, reserves the
vector and copies each decoded note into an owning string. It releases
the Arrow table before returning the vector. String null inference and
UTF-8 validation are disabled. Quoted line breaks are enabled.

All samples were recorded together with csv-parser `a859f3e3` on an
i5-12400 with a WD40EZAZ HDD. The Glaze-enabled driver used MSVC 19.51
x64 Release, AVX2 and C++23 with the C++20 library. The other peers
were rustc 1.95.0, rust-csv 1.4.0, Glaze v7.5.0 and fast-cpp-csv-parser
at `574a9fe4`.

The deterministic fixture has **25,000,000 rows and 2,186,286,530 bytes**.
We chose the standard-width quoted profile by its middle file size at a fixed
row count. At 2.5 million rows, clean, quoted, and multiline averaged 59, 86,
and 89 input bytes per record, respectively. The larger quoted file averages
87 bytes per record and includes commas and doubled quotes in the retained
string. All six readers can consume it unchanged.

Each case ran once to warm the cache. Google Benchmark then randomly interleaved
five measured repetitions of all ten configurations in one process. csv-parser
used its default budget of 10,000,000 bytes per parser worker and read-ahead off.
The parallel cases used the persistent coordinator. Timing includes file open, parsing,
string ownership, and reader teardown. It pauses before the vector and its
strings are destroyed.
Every ranked configuration returned 25 million rows with the same order-sensitive
checksum, `2409521572366396405`. The CSV's SHA-256 is
`142fa31521ff90f758b700f28162ead88445cbc6327dd4a53277779e4cc57637`.
[Google Benchmark samples](results/25000000_rows/quoted/native_structs_vector.json) · [Independent checks](results/25000000_rows/quoted/native_structs_vector_checks.json)

| Reader | Median seconds | Median GB/s | Run range (GB/s) | Throughput CV |
|---|---:|---:|---:|---:|
| csv-parser, 12 workers | 2.135 | 1.024 | 0.887–1.122 | 10.3% |
| csv-parser, 4 workers | 2.575 | 0.849 | 0.804–0.895 | 4.7% |
| Apache Arrow C++, 12 workers | 3.166 | 0.690 | 0.592–0.733 | 8.9% |
| Apache Arrow C++, 4 workers | 3.256 | 0.671 | 0.598–0.747 | 8.6% |
| Apache Arrow C++, 1 thread | 5.659 | 0.386 | 0.376–0.392 | 1.6% |
| csv-parser, 1 thread | 6.141 | 0.356 | 0.329–0.366 | 4.1% |
| libzsv compat, 1 thread | 6.229 | 0.351 | 0.342–0.356 | 1.8% |
| rust-csv, 1 thread | 6.572 | 0.333 | 0.321–0.358 | 4.4% |
| fast-cpp-csv-parser, 1 thread | 7.483 | 0.292 | 0.263–0.316 | 6.8% |
| Glaze, 1 thread | 8.400 | 0.260 | 0.248–0.272 | 3.4% |

Arrow had the lowest median time with one thread. Its highest median
throughput was 690.5 MB/s with twelve workers. csv-parser reached
848.9 MB/s with four workers and 1,024.1 MB/s with twelve. All ten
parallel csv-parser runs finished sooner than Arrow's fastest run.

The throughput CV is the sample standard deviation divided by the mean
across the five repetitions. Previous measurements used iterator collection.
[Earlier seven configurations](results/25000000_rows/quoted/native_structs_per_worker.json) ·
[Earlier six configurations](results/25000000_rows/quoted/native_structs.json) · [Earlier libzsv run](results/25000000_rows/quoted/native_structs_zsv.json)

## Earlier 2.5-million-row results

The earlier iterator runs on smaller fixtures also measure clean records and quoted fields with embedded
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

## Reproduce the Google Benchmark run

Set up [Arrow and `$arrowArgs`](../../README.md#apache-arrow-c-comparisons).
From the repository root in PowerShell, generate the quoted file and run the
existing Google Benchmark collection cases. Supply `$zsvInclude` and
`$zsvLibrary` as absolute paths to the include directory and link library
for [libzsv v1.4.4](https://github.com/liquidaty/zsv/releases/tag/v1.4.4).
For a shared build, put its DLL beside the benchmark executable or on
`PATH` before running it.

```powershell
cmake -S benchmarks -B build/google-structs -A x64 @arrowArgs -DCSV_CXX_STANDARD=20 -DCSV_ENABLE_THREADS=ON -DCSV_FORCE_AVX2=ON `
  "-DCMAKE_CXX_FLAGS_RELEASE=/MD /O2 /Ob2 /DNDEBUG" `
  -DCSV_BENCH_RUST_CSV=ON -DCSV_BENCH_ZSV=ON `
  "-DZSV_INCLUDE_DIR=$zsvInclude" "-DZSV_LIBRARY=$zsvLibrary" -DCMAKE_BUILD_TYPE=Release
cmake --build build/google-structs --config Release --target csv_parser_multi_pass_bench
$exe = "build/google-structs/Release/csv_parser_multi_pass_bench.exe"
$file = "build/rust-comparison-data/bench_8col_quoted_25000000_rows_standard.csv"
python benchmarks/scripts/generate_8col_dataset.py $file --rows 25000000 --profile quoted --row-shape standard
foreach ($peer in "arrow1", "arrow4", "arrow12", "glaze", "strasser", "zsv") {
    & $exe --verify-trade-peer $peer $file
    if ($LASTEXITCODE -ne 0) { throw "Invalid $peer output" }
}
$filter = '^(BM_csv_parser_collect_trade_vector_8col/(1|4|12)|BM_arrow_collect_trade_8col/(1|4|12)|BM_(rust_csv|strasser|glaze|zsv)_collect_trade_8col)/real_time$'
& $exe "--benchmark_filter=$filter" --benchmark_min_time=1x $file | Out-Null
if ($LASTEXITCODE -ne 0) { throw "Warmup failed" }
& $exe "--benchmark_filter=$filter" --benchmark_min_time=1x --benchmark_repetitions=5 `
  --benchmark_enable_random_interleaving=true --benchmark_display_aggregates_only=true `
  "--benchmark_context=profile=quoted,input_bytes=$((Get-Item $file).Length),fixture_rows=25000000" `
  --benchmark_out_format=json --benchmark_out=build/native_structs_vector.json $file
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

## Standalone Rust comparison

Each `Trade` keeps the decoded `note` string, an integer
`quantity`, and a double `amount`. The archived C++ run constructed
a `std::vector<Trade>` from move iterators over `reader.rows<Trade>()`. Rust uses Serde and collects the
deserialized records into a `Vec<Trade>`. Both vectors grew as records arrived.
The quoted and multiline profiles put the escapes and line breaks in `note`,
so the benchmark pays to decode and retain them. [rust-csv](https://github.com/BurntSushi/rust-csv)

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
| Owned collection | Clean | 0.292 | 0.231 | 0.392 | 0.460 |
| Owned collection | Quoted | 0.330 | 0.249 | 0.459 | 0.586 |
| Owned collection | Multiline | 0.333 | 0.253 | 0.442 | 0.541 |

With 12 workers, C++ collected 1.58–1.77× as many input bytes per second as single-threaded Rust. The Python runner independently checks an order-sensitive checksum over every retained string, quantity, and double. [Raw samples](../../shared/rust-csv/rust-csv-samples.csv)

### Reproduce the standalone comparison

The current runner selects `collect-vector` for C++ and `collect` for Rust.
The historical table above used `collect` for both. To reproduce that run,
use the runner from `886cc48`.

From the repository root, build the two executables and generate the three
2.5-million-row inputs. Cargo builds the Rust executable.

```powershell
cmake -S benchmarks -B build/rust-comparison -DCSV_BENCH_SMOKE_ONLY=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/rust-comparison --config Release --target csv_parser_collection_bench
cargo build --release --locked --manifest-path benchmarks/shared/rust-csv/Cargo.toml

$data = "build/rust-comparison-data"
foreach ($profile in "clean", "quoted", "multiline") {
    python benchmarks/scripts/generate_8col_dataset.py `
      "$data/bench_8col_${profile}_2500000_rows_standard.csv" --rows 2500000 --profile $profile
}
python benchmarks/shared/rust-csv/compare_rust_csv.py `
  --cpp build/rust-comparison/Release/csv_parser_collection_bench.exe `
  --rust benchmarks/shared/rust-csv/target/release/rust-csv-bench.exe `
  --vehicles "path/to/vehicles.csv" --data-dir $data --output build/rust-comparison-samples.csv
```

With a single-config CMake generator, the C++ executable is directly under
`build/rust-comparison`. Use the native executable paths on your platform.
`--rows`, `--runs`, and `--workers` override the generated input size, measured
repetitions, and C++ worker counts. The Rust reader always runs on one thread.

### Verify the ordered checksum

Use the standalone executables from the previous section and set `$file`
to the 25-million-row quoted fixture.

```powershell
benchmarks/shared/rust-csv/target/release/rust-csv-bench.exe collect $file 1
foreach ($workers in 1, 4, 12) {
    build/rust-comparison/Release/csv_parser_collection_bench.exe collect-vector $file $workers
}
```

[Regenerate the README charts](../../charts/README.md) · [Compare csv-parser iterator and chunk collection](../../internal/native_structs/README.md)
