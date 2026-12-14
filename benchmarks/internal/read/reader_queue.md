# PR #363 reader queue experiment

On 2026-12-13 we compared `9617e2e1` with the runtime queue change on a
Core i5-12400 (6 cores, 12 logical processors), Windows x64, MSVC
19.51.36260, C++23 Release (`/O2 /Ob2 /DNDEBUG /arch:AVX2`), threading
enabled. The input was the standard quoted eight-column generator output
with 500,000 records and 42,478,074 bytes. Both readers used an explicit
comma and header row 0. One worker ran synchronously.

For each case warm both executables once, then run four pairs in AB, BA,
AB, BA order. Each Google Benchmark process ran one wall-clock iteration
(`--benchmark_min_time=1x --benchmark_repetitions=1`). MB/s below uses
decimal input bytes and median elapsed time per build. The last column
is the median of the four individual throughput changes, computed as
`100 * (old_ms / new_ms - 1)`.

| Operation | Workers | Old → new MB/s | Pair changes (%) | Median |
|---|---:|---:|---|---:|
| Count rows and fields | 1 | 235.6 → 330.5 | +32.75, +35.63, +45.28, +57.89 | +40.46% |
| CSVRow checksum | 1 | 164.9 → 222.0 | +26.91, +27.19, +39.31, +40.23 | +33.25% |
| CSVRow checksum | 12 | 327.7 → 326.4 | −3.38, −1.95, +4.51, +1.33 | −0.31% |

Each count returned 4,000,000 fields. Every checksum covered 500,000
rows in physical order and returned FNV-64 `3670573715619797626`.
We recorded `speculative_diagnostics().chunks` after scanning. Twelve
workers produced five chunks per scan, one worker produced zero.
[Per-run counters and timings](results/queue_selection.json) include warmups.

Keep the queue change. Synchronous readers now share one implementation
across builds. The comparison includes both removing synchronization and
using a reusable vector in the local queue, so it cannot isolate lock cost.
Both synchronous workloads improved in all pairs. The parallel result
split two wins each with no consistent direction.

## Binding experiment

The second comparison uses the queue commit `0565d696` as A and the
binding change in this commit as B. The same builds run both checksum APIs.
This keeps the one- and twelve-worker controls paired with the new binary.
The timing includes opening the file, binding or constructing a row, reading,
hashing each decoded field in physical order with `Fnv64::add_field`, and
destroying the reader. Diagnostics are sampled once before destruction.
Each API produced the same 500,000 rows and checksum `3670573715619797626`.
Worker counts 1, 4 and 12 produced 0, 4 and 5 speculative chunks respectively.

| Operation | Workers | A → B MB/s | Pair changes (%) | Median |
|---|---:|---:|---|---:|
| CSVRow checksum | 1 | 225.2 → 229.6 | +4.90, −0.06, +2.07, −2.85 | +1.01% |
| CSVRow checksum | 4 | 308.8 → 312.4 | −7.20, +3.66, +7.28, −3.26 | +0.20% |
| CSVRow checksum | 12 | 328.1 → 338.3 | −3.29, +2.73, −0.70, +9.62 | +1.01% |
| Eight bound views | 1 | 227.4 → 258.7 | +6.26, +17.26, +17.24, +7.06 | +12.15% |
| Eight bound views | 4 | 204.2 → 302.8 | +61.52, +49.03, +43.89, +47.12 | +48.07% |
| Eight bound views | 12 | 211.4 → 322.8 | +48.23, +49.34, +55.83, +61.48 | +52.58% |
| Vehicle IDs | 1 | 1865.9 → 1760.3 | +0.97, −3.88, −5.42, −7.37 | −4.65% |
| Vehicle IDs | 12 | 4031.9 → 4021.5 | +1.15, +2.42, −4.56, −1.06 | +0.04% |

Keep the binding change. It won all 12 view pairs. Each CSVRow control
split 2–2. Comparing separate median times across APIs, bound views went
from +1.0%, −33.9%, −35.6% relative to CSVRow to +12.7%, −3.1%, −4.6%
at 1, 4 and 12 workers. These descriptive ratios support the staging-cost
hypothesis. The remaining parallel gap is small relative to pair variation.
This experiment changes both copying and queued record size. It cannot
attribute the gain to either one alone.

The numeric check used the existing 1,447,955,215-byte `vehicles.csv`.
All runs returned 426,880 IDs, min 7207408119, max 7317101084, sum
3121127414417683, and 0 or 144 speculative chunks. The first one-worker
result prompted four more pairs in BA, AB, BA, AB order. Those changes
were −0.77%, −17.98%, −0.99%, +9.67% (median −0.88%). Both binaries
varied from roughly 760 to 940 ms in the repeat. The pooled median was
−2.44% with six losses in eight pairs. A small serial numeric cost is
possible. Numeric records have no view owner or quote arena allocation,
but the shared scanner checks whether a sink needs views on resume and row
completion. The data do not establish a cause. Twelve-worker IDs split 2–2.

[Binding samples](results/views_selection.json) and the
[ID repeat](results/probe_selection.json) retain warmups, order, unrounded
wall times, outputs and counters. The earlier queue results use the same
format. This short experiment does not refresh the published graphs.

## Reproduction

Use one clean checkout and build directory per revision. In a scratch
folder copy `benchmarks/comparisons/all_columns_checksum/all_columns_checksum_bench.cpp`
to `checksum.cpp` and `benchmarks/shared/scan_fields.hpp` beside it. To
record speculation in this single-threaded harness, declare
`inline std::size_t observed_chunks = 0;` in the header's `csv_bench`
namespace, set it to `reader.speculative_diagnostics().chunks` just before
returning the row count, and set
`state.counters["speculative_chunks"] = static_cast<double>(csv_bench::observed_chunks);`
after `benchmark_checksum`. Save this additional case as `views.cpp`.

```cpp
#include "bench_common.hpp"
#include "field_checksum.hpp"
#include "trade_collection_bench_common.hpp"

namespace {
    void BM_csv_parser_bound_views(benchmark::State& state) {
        const auto workers = static_cast<std::size_t>(state.range(0));
        const auto format = csv_bench::trade_collection_format(workers);
        std::size_t chunks = 0;
        csv_bench::benchmark_checksum(state, [&](const std::string& path) {
            csv_bench::Fnv64 hash;
            csv::CSVReader reader(path, format);
            csv_bench::check_workers(reader, workers);
            if (reader.get_col_names().size() != 8) throw std::runtime_error("Expected eight columns");
            csv::string_view f[8];
            auto binding = reader.bind_columns(f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7]);
            std::uint64_t rows = 0;
            while (reader.read_row(binding)) {
                for (const auto field : f) hash.add_field(field);
                ++rows;
            }
            chunks = reader.speculative_diagnostics().chunks;
            return csv_bench::ChecksumResult{rows, hash.value()};
        });
        state.counters["speculative_chunks"] = static_cast<double>(chunks);
    }

    BENCHMARK(BM_csv_parser_bound_views)->Arg(1)->Arg(4)->Arg(12)
        ->UseRealTime()->Unit(benchmark::kMillisecond);
}
```

Use this scratch `CMakeLists.txt` with Google Benchmark 1.8.5. For the
queue-only comparison omit the last four lines. The read benchmark
provides the single Google Benchmark main.

```cmake
cmake_minimum_required(VERSION 3.20)
project(queue_comparison LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_subdirectory("${ROOT}" parser EXCLUDE_FROM_ALL)
set(BENCHMARK_ENABLE_TESTING OFF)
set(BENCHMARK_ENABLE_INSTALL OFF)
add_subdirectory("${GOOGLE_BENCHMARK}" benchmark EXCLUDE_FROM_ALL)
add_executable(quick "${ROOT}/benchmarks/internal/read/csv_parser_read_bench.cpp" checksum.cpp)
target_include_directories(quick PRIVATE "${ROOT}/benchmarks/shared")
target_link_libraries(quick PRIVATE csv benchmark::benchmark)
target_sources(quick PRIVATE views.cpp)
add_executable(vehicle "${ROOT}/benchmarks/internal/native_structs/csv_parser_collection_bench.cpp")
target_include_directories(vehicle PRIVATE "${ROOT}/benchmarks/shared")
target_link_libraries(vehicle PRIVATE csv)
```

From an x64 Visual Studio developer shell set `$src`, `$gb`, `$build` to
the parser checkout, Google Benchmark source and output paths. Set
`$file` and `$vehicles` to the dataset paths. Generate the quoted file once.
For each pair run the same command in both build directories in the
order above. Use the exact case and worker count from the tables.

```powershell
python "$src/benchmarks/scripts/generate_8col_dataset.py" $file --rows 500000 --profile quoted
cmake -S . -B $build -G Ninja "-DROOT=$src" "-DGOOGLE_BENCHMARK=$gb" `
  -DCMAKE_BUILD_TYPE=Release -DCSV_ENABLE_THREADS=ON -DCSV_CXX_STANDARD=23 `
  -DCSV_FORCE_AVX2=ON -DCSV_BUILD_PROGRAMS=OFF -DCSV_BUILD_TESTS=OFF `
  "-DCMAKE_CXX_FLAGS_RELEASE=/O2 /Ob2 /DNDEBUG /arch:AVX2"
cmake --build $build --target quick
# $case is mmap_count_rows_workers, checksum_all_8col or bound_views
& "$build/quick.exe" "--benchmark_filter=^BM_csv_parser_${case}/$workers/real_time$" `
  --benchmark_min_time=1x --benchmark_repetitions=1 --benchmark_format=json $file
# Binding experiment only
cmake --build $build --target vehicle
& "$build/vehicle.exe" id $vehicles $workers
```
