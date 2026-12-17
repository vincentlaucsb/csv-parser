# Import profiling and frequency analysis

These workloads answer two common questions about an unfamiliar CSV.
How much space does each column need, and how often does each value occur?

## Desktop results

Median input MB/s on a warm cache, higher is better. Each cell uses four
timed processes after a warmup. The figures include opening the CSV,
reading its header, parsing, aggregating and destroying the reader.
The completed profile or two maps remain live when the timer stops.

| Reader | Quoted profile | Payroll profile | Quoted frequencies | Payroll frequencies |
|---|---:|---:|---:|---:|
| csv-parser, 1 worker | 446.2 | 494.8 | 384.1 | 457.8 |
| csv-parser, 4 workers | 666.8 | 832.1 | 605.1 | 712.7 |
| csv-parser, 12 workers | 825.7 | 1120.7 | 643.5 | 877.0 |
| rust-csv | 594.2 | 623.8 | 431.9 | 550.1 |
| libzsv compat | 687.5 | 632.1 | 511.6 | 575.1 |
| fast-cpp-csv-parser | — | — | 416.6 | 458.3 |
| Glaze | 129.5 | 142.6 | 121.1 | 141.4 |
| rapidcsv | 104.0 | 109.4 | 102.8 | 103.5 |

With 12 workers, csv-parser led both profiles. At four workers it led
libzsv on payroll and trailed on the quoted file. rust-csv beat the
single-worker csv-parser runs in all four comparisons. All aggregation
ran on one consumer thread. See the [paired storage comparison](compact/README.md)
for master results, memory use and the cost of retaining and revisiting rows.

The csv-parser samples in all four columns were refreshed for PR #368,
which copies short fields with one fixed 32-byte store. Both result archives
record the head revision under `csv_parser_update`; peer samples remain from
the archived runs. A paired base/head desktop A/B supported the profile
improvement. Some frequency values differ from the earlier archive because
the refresh session had run-to-run variation on those workloads.

- [Quoted results](results/quoted.json) cover 5,000,000 records, eight columns
  and 431,812,901 bytes. The longest decoded record was 85 bytes. There were
  eight states and 97 distinct quantities.
- [California payroll results](results/payroll.json) cover 246,497 records,
  28 columns and 73,564,712 bytes from `2015_StateDepartment.csv` in
  [the test data submodule](../../../tests/data). The longest decoded
  record was 341 bytes. There were 149 entities and 4,759 positions.

## What the readers do

**Import profile.** Discover the width from the header and visit every
decoded field of every data record. Count empty fields, maximum byte
length and total bytes per column. Count rows and columns, and retain the
largest sum of field lengths in any record. Exclude header bytes, CSV
delimiters, surrounding quotes and record terminators. Each decoded
double quote counts as one byte. The JSON `stats` entries are triples
of empty count, maximum length and total bytes in physical column order.

**Frequency tables.** Resolve two column names once from the header and
materialize independent ordered maps. Payroll uses `Entity Name` and
`Position` as text. The quoted file uses `state` as text and `quantity`
as an unsigned 64-bit integer. [The shared C++ implementation](analysis.cpp)
uses transparent lookup to copy a text key only on insertion. All readers
pass decoded numeric text through the same `std::from_chars` call and
require complete consumption.

**Adapters.** csv-parser uses `CSVRow::to_sv_range()` for the runtime
schema and binds two string views for frequencies. The input format is
explicit, with a comma delimiter, header row zero and quoted fields.
One worker runs synchronously. At both four and twelve workers each file
produced speculative chunks. Quoted profiling used 87 chunks and payroll
profiling used 15 at four workers or eight at 12. Bound frequencies used
44 on quoted input and eight on payroll at either parallel count.
rust-csv reuses a `ByteRecord` and calls the C++ accumulator once per
row over FFI. This comparison includes that boundary cost. libzsv uses
the compatibility parser and row callbacks. Glaze reads a file buffer
and decodes dynamically sized rows of strings. rapidcsv builds an editable
document and reads borrowed field views. fast-cpp-csv-parser reads two
named columns as text with background I/O disabled. Its compile-time width
requirement excludes it from dynamic schema profiling.

**Verification.** [The runner](measure.py) computes an independent Python
CSV reference before timing. It preserves individual bytes with Latin-1,
checks row widths and compares every column statistic and every sorted
key/count pair after each process finishes. Text keys are hex-encoded
for transport. The archives record input SHA-256, reference digests,
profile values, unique key counts and each timing in execution order.
Round zero warms each reader. Rounds one and two use opposite orders.
Rounds three and four do the same after rotating the first reader.
Each round has one process per reader. Rates use decimal file size
divided by median wall time. FNV remains available for [ordered checksum
research](../all_columns_checksum/README.md).

## Reproduce

The profile and frequency runs used `cfb1911a` plus the
[escaped-quote decoder](compact/README.md#escaped-quote-decoder).
The desktop ran Windows 11 with
an i5-12400 (6 cores, 12 logical processors), WD40EZAZ HDD and MSVC
19.51.36260 x64 Release with AVX2. C++23 adapters linked the C++23
library. The Cargo integration built rust-csv 1.4.0 with rustc 1.95.0
in release mode. Peers were libzsv 1.4.4, Glaze `8b60d82c`,
rapidcsv `e6f23a07` and fast-cpp-csv-parser `574a9fe4`.

Use an x64 Visual Studio developer shell, CMake, Ninja, Rust and
Python 3.11+. Set `$zsvInclude` and `$zsvLibrary` to the include
directory and import library and place the matching DLL on PATH.
The [standalone build](../../README.md#configure) also supports local
dependency directories. The runner accepts an explicit `--engines`
list for builds with fewer libraries. The smoke test checks a reordered
header, escaped and empty fields, repeated keys, leading zeroes and invalid
or overflowing quantities.

```powershell
git submodule update --init tests/data
cmake -S benchmarks -B build/analysis -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DCSV_CXX_STANDARD=23 -DCSV_ENABLE_THREADS=ON -DCSV_FORCE_AVX2=ON `
  -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded "-DCMAKE_CXX_FLAGS_RELEASE=/O2 /Ob2 /DNDEBUG /arch:AVX2" `
  -DCSV_BENCH_RUST_CSV=ON -DCSV_BENCH_ZSV=ON `
  "-DZSV_INCLUDE_DIR=$zsvInclude" "-DZSV_LIBRARY=$zsvLibrary"
cmake --build build/analysis --target csv_parser_multi_pass_bench
$exe = "build/analysis/csv_parser_multi_pass_bench.exe"
$runner = "benchmarks/comparisons/analysis/measure.py"
python -B benchmarks/comparisons/analysis/smoke.py $exe
$file = "build/analysis/quoted.csv"
python benchmarks/scripts/generate_8col_dataset.py $file --rows 5000000 --profile quoted
python $runner $exe quoted $file build/analysis/quoted.json
python $runner $exe payroll tests/data/real_data/2015_StateDepartment.csv build/analysis/payroll.json
```
