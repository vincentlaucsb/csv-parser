# Flat storage for escaped CSVRow fields

A 5 MB input window per worker leaves room for a lazily allocated decoding
buffer on large reads. It does not cap process RAM or record size. Fields
without doubled quotes still refer to the input. The reader can retry a
record with the full automatic budget. Keep explicitly configured windows
and bound reads unchanged.

## Import profiling

The baseline is PR #363 at `4b043d6db57cd5d233344289e9e36e705d086f16`.
The candidate uses the smaller request on streams and files larger than the
full input budget. It avoids splitting a known file that fits in one window.
The benchmark discovers the columns, visits every decoded field using
`CSVRow::to_sv_range()`, and checks the per-column counts, lengths and byte
totals against the saved profile. Timings include open, header handling,
the consumer and reader destruction. They exclude result validation.

| Input | Workers | Baseline MB/s | Candidate MB/s | Median paired change | Wins | Median peak RSS, MiB |
|---|---:|---:|---:|---:|---:|---:|
| Generated quoted | 1 | 322.4 | 416.0 | +32.8% | 8/8 | 60.0 → 35.8 |
| Generated quoted | 4 | 414.1 | 449.9 | +7.1% | 6/8 | 189.6 → 107.0 |
| Generated quoted | 12 | 454.8 | 537.6 | +13.6% | 7/8 | 515.3 → 282.3 |
| California payroll | 1 | 471.6 | 536.4 | +12.5% | 8/8 | 46.3 → 25.0 |
| California payroll | 4 | 523.4 | 543.6 | +3.5% | 4/8 | 130.4 → 76.7 |
| California payroll | 12 | 676.7 | 611.0 | −3.6% | 8/16 | 169.6 → 169.4 |

The four- and twelve-worker payroll comparisons were inconclusive. At 12,
the median by execution order was −8.3% and +5.2%. A previous variant always
halved the window, splitting the 73.56 MB file across two windows at 12
workers. It lost 13 of 18 pairs. A four-way control also slowed down with
the original arena and a 60 MB window. On this input the smaller window
increased the observed speculative chunk count from 8 to 15. Keeping the
file together restored 8 chunks and retained the original peak RSS.

The generated fixture has an unusually high frequency of doubled quotes.
An exploratory comparison at equal 5 MB per worker showed +16.7%, +9.6%
and +8.6% at 1, 4 and 12 workers for the flat prototype over the current
arena. The smaller input request alone does not explain the gains.
Retaining many rows may pin many buffers. Linux RSS does not measure peak
Windows commit or the total virtual address space reserved by the process.

## Method

Debian 13, Xeon Platinum 8573C, 9 visible CPUs, GCC 14.2, C++23 Release,
`-O3 -DNDEBUG -mavx2`, threads enabled. One worker ran synchronously pinned
to CPU 4. Twelve workers oversubscribed the shared host. These are local
experimental results, separate from the desktop comparisons.

Use the explicit comma and header row 0 with the speculation threshold at
zero, a warm file cache and a fresh process per observation. Run one warmup
per build, then balance the order of baseline and candidate. MB/s uses
decimal file size divided by median elapsed time per build. Paired changes
are the median of `100 * (baseline_seconds / candidate_seconds - 1)`.
Peak RSS is the process high-water mark from Linux `getrusage`.

Generate the 431,812,901-byte file with
`python3 benchmarks/scripts/generate_8col_dataset.py 5m.csv --rows 5000000 --profile quoted`.
The payroll fixture is `tests/data/real_data/2015_StateDepartment.csv`.
Both input digests are recorded in the comparison suite's analysis results.

## Windows desktop comparison

A is PR #363 at `4b043d6d`. B is `fe462d63`, which adds the smaller
automatic CSVRow request and a lazy flat array with a block fallback.
C is `820db4eb`. It keeps B’s window policy and uses one contiguous array
for every size, including bound views. Only unpublished DataFrame construction
may relocate it. On Windows with exception support, large arrays reserve
their address range and commit the used prefix in 256 KiB increments.

[Raw samples, fixture digests, output references and build metadata](results/flat_quotes.json)
include warmups and every rerun. The three columns in each group follow
**A / B / C** order. Changes are median paired throughput changes with C’s
wins in parentheses. MB/s uses decimal bytes divided by median wall time.
Memory columns give the median of process peaks in MiB.

| Workload | Workers | MB/s | C vs A | C vs B | Working set | Private commit |
|---|---:|---:|---:|---:|---:|---:|
| Quoted | 1 | 286.1 / 281.9 / 298.9 | +4.9% (3/4) | +1.3% (2/4) | 61.2 / 33.0 / 33.0 | 39.8 / 24.2 / 20.2 |
| Quoted | 4 | 516.5 / 531.0 / 501.9 | -2.4% (2/12) | -4.0% (2/12) | 188.4 / 97.0 / 97.1 | 113.2 / 69.8 / 57.7 |
| Quoted | 12 | 612.8 / 637.6 / 634.3 | +2.4% (5/8) | -0.7% (4/8) | 510.3 / 259.2 / 259.5 | 290.4 / 179.0 / 148.1 |
| Payroll | 1 | 398.3 / 391.3 / 392.5 | -3.5% (4/12) | -0.5% (5/12) | 47.5 / 26.3 / 26.3 | 25.4 / 13.3 / 13.3 |
| Payroll | 4 | 602.6 / 619.1 / 610.9 | -1.0% (3/8) | +0.7% (4/8) | 129.6 / 75.2 / 75.2 | 57.2 / 33.8 / 33.8 |
| Payroll | 12 | 771.2 / 758.1 / 807.4 | -3.7% (3/12) | +4.5% (9/12) | 166.6 / 166.6 / 166.5 | 94.6 / 94.6 / 94.5 |
| DataFrame | 1 | 311.0 / 309.0 / 327.2 | +3.0% (3/4) | +6.6% (3/4) | 152.6 / 150.1 / 150.2 | 130.6 / 144.3 / 128.2 |
| DataFrame | 12 | 633.2 / 644.6 / 634.7 | +0.1% (2/4) | +1.7% (2/4) | 160.0 / 160.0 / 160.0 | 136.3 / 154.0 / 136.3 |
| Trade | 1 | 287.2 / 294.2 / 308.3 | +1.8% (7/12) | -0.9% (3/12) | 66.8 / 66.8 / 66.8 | 59.2 / 59.2 / 59.2 |
| Trade | 12 | 595.4 / 609.1 / 639.2 | +4.9% (6/8) | +1.9% (5/8) | 125.9 / 125.9 / 125.9 | 106.6 / 106.6 / 106.6 |
| Vehicle IDs | 1 | 1762.8 / 1672.7 / 1726.3 | -1.0% (2/4) | +0.7% (2/4) | 14.4 / 14.4 / 14.4 | 1.3 / 1.3 / 1.3 |
| Vehicle IDs | 12 | 3872.7 / 3876.2 / 3815.5 | -1.3% (2/4) | -1.6% (2/4) | 122.4 / 122.2 / 122.3 | 5.0 / 4.8 / 5.0 |

### Interpretation

- On quoted input, C roughly halves both memory peaks and improves median
  throughput at 1 and 12 workers. The 12-worker gain is modest (5/8 wins).
  At 4 workers the slowdown recurred in all three sets. A used 44 speculative
  chunks and both B and C used 87. C also lost 10 of 12 rounds against B,
  so the extra windows alone cannot explain the loss.
- The payroll input has no decoded fields containing a quote, verified by
  reading all fields with Python’s CSV reader. The quote buffer is never
  needed. At 1 and 4 workers smaller requests reduce memory. At 12 all three
  builds fit the file into one window and use eight speculative chunks.
  C lost 9/12 against A but won 9/12 against B. The last four rounds changed
  direction against A. The cause remains unresolved. Treat the loss as a risk.
- A preliminary C build using `new[]` for the entire slice changed quoted
  throughput by 8.1%, −0.5% and 8.4% versus A at 1, 4 and 12 workers.
  Retaining 500K DataFrame rows increased private commit from 130.6 to
  144.3 MiB at 1 worker and from 136.2 to 154.0 MiB at 12. The final Windows
  implementation recovered this memory. The preliminary build and the final
  build ran in separate sessions. Their absolute rates are not paired.
- Keep C for its memory savings, stable spans and simpler ownership.
  It removes the only use of the generic block arena. The Trade and vehicle
  sanity checks showed no repeatable slowdown against A. The public
  cross-library charts remain tied to their original measurements.

### Initial decision to continue

In the initial A/B run B won every quoted pair at 1 and 12 workers while
substantially reducing both memory peaks. Four-worker quoted throughput
regressed. The extra rounds for payroll and vehicle IDs varied in direction.

| Workload | Workers | MB/s A / B | B vs A (wins) | Working set A / B | Private commit A / B |
|---|---:|---:|---:|---:|---:|
| Quoted | 1 | 326.9 / 347.7 | +6.2% (4/4) | 61.2 / 33.0 | 39.8 / 24.2 |
| Quoted | 4 | 539.3 / 523.0 | -2.4% (3/12) | 188.4 / 97.1 | 113.5 / 69.7 |
| Quoted | 12 | 614.8 / 667.8 | +5.0% (4/4) | 510.3 / 259.2 | 290.8 / 178.9 |
| Payroll | 1 | 442.3 / 430.8 | -0.5% (4/8) | 47.5 / 26.3 | 25.4 / 13.3 |
| Payroll | 4 | 628.2 / 647.8 | +1.7% (2/4) | 129.6 / 75.2 | 57.1 / 33.9 |
| Payroll | 12 | 831.2 / 802.5 | -3.5% (5/12) | 166.5 / 166.5 | 94.5 / 94.5 |
| Trade | 1 | 288.9 / 296.9 | +0.1% (2/4) | 66.8 / 66.8 | 59.2 / 59.2 |
| Trade | 4 | 559.0 / 568.7 | +1.6% (2/4) | 120.3 / 120.3 | 102.6 / 102.6 |
| Trade | 12 | 624.0 / 626.8 | -0.1% (2/4) | 125.8 / 125.9 | 106.5 / 106.6 |
| Vehicle IDs | 1 | 1859.5 / 1802.0 | -1.1% (2/4) | 14.4 / 14.4 | 1.3 / 1.3 |
| Vehicle IDs | 4 | 3508.1 / 3468.9 | -1.6% (5/12) | 44.3 / 44.4 | 2.8 / 2.7 |
| Vehicle IDs | 12 | 4864.7 / 4828.7 | -0.2% (2/4) | 122.4 / 122.3 | 5.1 / 4.9 |

### Validation and scope

All five CTest targets passed in each local configuration (Release AVX2).
These cover the protected DFA fingerprint, explicit errors, reader, writer
and DataFrame. The table shows Catch2 case counts. The C++11 configuration
uses MSVC’s C++14 language mode.

| Configuration | Reader | Writer | DataFrame |
|---|---:|---:|---:|
| C++23 threaded | 322 | 33 | 87 |
| C++23 exceptions disabled | 72 | 12 | 12 |
| C++11 configured, threading disabled | 278 | 29 | 86 |

Regression tests exercise a retained binding across escaped fields and a
record over 10 MB on mmap and non-seekable streams, concurrent reads of a
published range, and offset stability during private DataFrame growth.
The production and build diff from A is +109/−255, including the MinGW
deleter constructor fix after timing and the removal of the 210-line
block arena. Tests and their CMake registration account for +174/−13.
MSVC ASan needed the large-slice view regression in its own translation
unit to stay below the object section limit.

### Reproduction

Windows 11 build 26300, Core i5-12400 (6 cores, 12 logical processors),
MSVC 19.51.36260 x64, Release C++23, AVX2 and threading enabled.
Build each revision in a separate checkout with the same drivers below.
Use the explicit comma format, header row 0, automatic input budgets and
speculation threshold zero. One worker runs synchronously. Validate zero
speculative chunks there and positive counts at 4 and 12 workers.

Use a fresh process per sample. Warm each configuration once per build.
Run AB, BA, AB, BA for the initial comparison. Use ABC, CBA, BCA, ACB for
the three-way comparison. Repeat suspected losses with CAB, BAC, CBA, ABC.
Warm again before each four-round set. The JSON preserves execution order.
Retrieve [Windows process peaks](https://learn.microsoft.com/en-us/windows/win32/api/psapi/ns-psapi-process_memory_counters)
from the process handle after exit with `GetProcessMemoryInfo`, using
`PeakWorkingSetSize` and `PeakPagefileUsage` for peak private commit.
These include verification. Timings exclude it.

Use the generated 5M quoted and payroll files described above for import
profiling. Compare the complete profile against the saved per-column results
under `benchmarks/comparisons/analysis/results`. Use a 500K quoted fixture
for Trade and editable DataFrame loads. Verify the ordered note, quantity
and amount checksum across all rows outside the timer, keeping the collection
alive. For the [vehicle file](README.md), check row count, min, max and sum.

Use these three files in an empty driver directory. The native collector
and vehicle driver come directly from each checkout.

<details><summary>Reproduction drivers</summary>

`CMakeLists.txt`

```cmake
cmake_minimum_required(VERSION 3.20)
project(flat_comparison LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_subdirectory("${ROOT}" parser EXCLUDE_FROM_ALL)
set(BENCH "${ROOT}/benchmarks")
add_executable(profile main.cpp "${BENCH}/comparisons/analysis/analysis.cpp" "${BENCH}/comparisons/analysis/readers.cpp")
add_executable(collect "${BENCH}/internal/native_structs/csv_parser_collection_bench.cpp")
add_executable(frame frame.cpp)
foreach(target profile collect frame)
    target_include_directories(${target} PRIVATE "${BENCH}/shared")
    target_link_libraries(${target} PRIVATE csv)
endforeach()
```

`main.cpp`

```cpp
#include "comparison_commands.hpp"
#include <exception>
#include <iostream>

int main(int argc, char** argv) try {
    if (argc != 3) return 2;
    csv_bench::benchmark_analysis(argv[1], "profile", argv[2]);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
```

`frame.cpp`

```cpp
#include "trade_collection_bench_common.hpp"
#include <chrono>
#include <iomanip>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    const auto workers = std::stoul(argv[2]);
    const auto format = csv_bench::trade_collection_format(workers);
    using clock = std::chrono::steady_clock;
    std::size_t chunks = 0;
    const auto start = clock::now();
    const auto frame = [&] {
        csv::CSVReader reader(argv[1], format);
        csv_bench::check_workers(reader, workers);
        csv::DataFrame<> frame(reader);
        chunks = reader.speculative_diagnostics().chunks;
        return frame;
    }();
    const auto secs = std::chrono::duration<double>(clock::now() - start).count();
    csv_bench::Fnv64 hash;
    if (frame.n_cols() != 8) return 3;
    for (std::size_t i = 0; i < frame.size(); ++i) {
        const auto& row = frame.at(i).get_underlying_row();
        csv_bench::add_trade_checksum(hash, row[7].get_sv(), row[5].get<int>(), row[4].get<double>());
    }
    std::cout << std::setprecision(17) << "{\"seconds\":" << secs << ",\"rows\":" << frame.size()
              << ",\"chunks\":" << chunks << ",\"checksum\":" << hash.value() << "}\n";
}
```

</details>

Run from an x64 Developer PowerShell with `$src` and `$build` set per
checkout and `$workers` set to the applicable worker count. Generate each
quoted fixture once. Set `$inputFile` to the quoted or payroll file and
`$vehicles` to the full vehicle file.

```powershell
python "$src/benchmarks/scripts/generate_8col_dataset.py" quoted.csv --rows 5000000 --profile quoted
python "$src/benchmarks/scripts/generate_8col_dataset.py" trade.csv --rows 500000 --profile quoted
cmake -S . -B $build -G Ninja "-DROOT=$src" -DCMAKE_BUILD_TYPE=Release `
  -DCSV_ENABLE_THREADS=ON -DCSV_CXX_STANDARD=23 -DCSV_FORCE_AVX2=ON `
  -DCSV_BUILD_PROGRAMS=OFF -DCSV_BUILD_INDEXED_EDITOR=OFF -DCSV_BUILD_TESTS=OFF `
  -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded "-DCMAKE_CXX_FLAGS_RELEASE=/O2 /Ob2 /DNDEBUG /arch:AVX2"
cmake --build $build --target profile collect frame --parallel 7
& "$build/profile.exe" "cpp$workers" $inputFile
& "$build/frame.exe" trade.csv $workers
& "$build/collect.exe" collect-vector trade.csv $workers
& "$build/collect.exe" id $vehicles $workers
```
