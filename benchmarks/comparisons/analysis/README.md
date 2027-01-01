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
| csv-parser, 1 worker | 569.3 | 783.6 | 201.1 | 485.8 |
| csv-parser, 4 workers | 1275.5 | 1436.5 | 443.7 | 869.7 |
| csv-parser, 12 workers | 1249.5 | 1218.7 | 458.8 | 890.3 |
| Apache Arrow C++, 1 worker | 359.5 | 405.8 | 266.3 | 505.6 |
| Apache Arrow C++, 4 workers | 732.0 | 696.9 | 388.0 | 598.5 |
| Apache Arrow C++, 12 workers | 738.1 | 661.7 | 433.8 | 646.4 |
| rust-csv | 443.9 | 515.8 | 234.2 | 478.5 |
| libzsv compat | 522.5 | 576.9 | 233.3 | 435.7 |
| fast-cpp-csv-parser | — | — | 175.2 | 424.7 |
| Glaze | 104.4 | 132.8 | 58.9 | 124.9 |
| CSVRow control, 1 worker | 434.6 | 607.3 | — | — |
| CSVRow control, 4 workers | 705.7 | 939.7 | — | — |
| CSVRow control, 12 workers | 836.5 | 1201.2 | — | — |

The first three rows use ordered callbacks for profiles and named
bindings for frequencies. The final three rows repeat the profiles with
owning rows. All aggregations run on one consumer thread. See the
[storage comparison](compact/README.md) for the cost of retaining rows.

Four workers gave the highest median callback throughput on both files.
With twelve workers the payroll profile reached 1,218.7 MB/s, close to
the CSVRow control at 1,201.2 MB/s. On the quoted file the callback
reached 1,249.5 MB/s and the control reached 836.5 MB/s. Both processed
15 speculative chunks on payroll and 87 on the quoted file in each
parallel run.

Arrow led both frequency tests with one worker. With twelve workers,
csv-parser reached 458.8 MB/s on the quoted file and 890.3 MB/s on
payroll. Arrow reached 433.8 and 646.4 MB/s, respectively.

In a [repeat of the payroll comparison](results/payroll-repeat.json),
the twelve-worker callback reached 1,386.2 MB/s, compared with
1,359.9 MB/s for the CSVRow control. The twelve-worker frequency
test reached 948.5 MB/s.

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

**Adapters.** The csv-parser profile uses `CSVReader::for_each_row` with an ordered
callback. The results also record `CSVRow::to_sv_range()` as a control.
Frequencies bind two string views. Each mode uses a comma delimiter,
header row zero and quoted fields. One worker runs synchronously.
The reader, binding and member callback adapters report speculative
chunk counts. Older callback results and Arrow report zero when unavailable.

Apache Arrow C++ uses its native TableReader. For profiling, generated
column names let us request text for every column of both fixtures
(up to 28 columns). The adapter discovers the actual width from the
table and skips the header record. For frequencies it projects the two
named columns as text. UTF-8 validation and string null inference are off.
Each batch supplies decoded views to the same C++ accumulator.

rust-csv reuses a `ByteRecord` and calls the C++ accumulator once per
row over FFI. This comparison includes that boundary cost. libzsv uses
the compatibility parser and row callbacks. Glaze reads a file buffer
and decodes dynamically sized rows of strings. fast-cpp-csv-parser reads two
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

We measured the library at `a859f3e3` on Windows 11, Intel i5-12400
(6 cores, 12 logical processors), WD40EZAZ HDD and MSVC 19.51 x64
Release with AVX2. The Glaze-enabled driver uses C++23 and the library
uses C++20. Peers were Apache Arrow 24.0.0, rust-csv 1.4.0 with rustc
1.95.0, libzsv 1.4.4, Glaze `8b60d82c` and fast-cpp-csv-parser `574a9fe4`.
Set up [Arrow and `$arrowArgs`](../../README.md#apache-arrow-c-comparisons)
before configuring.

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
  @arrowArgs -DCSV_CXX_STANDARD=20 -DCSV_ENABLE_THREADS=ON -DCSV_FORCE_AVX2=ON `
  "-DCMAKE_CXX_FLAGS_RELEASE=/MD /O2 /Ob2 /DNDEBUG" `
  -DCSV_BENCH_RUST_CSV=ON -DCSV_BENCH_ZSV=ON `
  "-DZSV_INCLUDE_DIR=$zsvInclude" "-DZSV_LIBRARY=$zsvLibrary"
cmake --build build/analysis --target csv_parser_multi_pass_bench
$exe = "build/analysis/csv_parser_multi_pass_bench.exe"
$runner = "benchmarks/comparisons/analysis/measure.py"
$engines = "cpp1","arrow4","callback12","rust","cpp4","arrow12","callback1","glaze","cpp12","arrow1","callback4","zsv","strasser"
python -B benchmarks/comparisons/analysis/smoke.py $exe --engines @engines
$file = "build/analysis/quoted.csv"
python benchmarks/scripts/generate_8col_dataset.py $file --rows 5000000 --profile quoted
python $runner $exe quoted $file build/analysis/quoted.json --engines @engines
python $runner $exe payroll tests/data/real_data/2015_StateDepartment.csv build/analysis/payroll.json --engines @engines
```
