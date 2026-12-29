# Iterator measurements

Build the [C++20 benchmark](iterators.cpp) from the repository root with
exceptions and threads enabled. The [driver](run.py) takes two executable
paths and an output file. It creates one temporary CSV, warms both builds,
then alternates their order. It checks ordered field contents and rejects
missing or mismatched results.

```sh
cmake -S benchmarks -B build/bench -G Ninja -DCMAKE_BUILD_TYPE=Release -DCSV_BENCH_SMOKE_ONLY=ON
cmake --build build/bench --target csv_parser_iterators
python benchmarks/internal/iterators/run.py /path/to/master/csv_parser_iterators build/bench/csv_parser_iterators build/samples.csv
```

For a baseline predating this target, compile the branch's benchmark
against both libraries. In an x64 Visual Studio developer prompt at the
branch root, with a master worktree in `..\master`, save these commands as
a batch file. Run it once with `..\master` and once with `.` as the argument.

```bat
set "TREE=%~1"
cmake -S "%TREE%" -B "%TREE%\build\lib" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCSV_CXX_STANDARD=20 -DCSV_BUILD_TESTS=OFF -DCSV_BUILD_PROGRAMS=OFF
cmake --build "%TREE%\build\lib" --target csv
cl /nologo /std:c++20 /O2 /Ob2 /MD /DNDEBUG /EHsc /permissive- /arch:AVX2 /W4 /WX ^
  /DCSV_ENABLE_THREADS=1 /DCLASSIFY_SCALAR_FLOAT_BACKEND_HEADER=\"csv_fast_float_backend.hpp\" ^
  /I"%TREE%\include" /external:I"%TREE%\third_party\fast_float" /external:W0 /Ibenchmarks\shared ^
  benchmarks\internal\iterators\iterators.cpp "%TREE%\build\lib\include\internal\csv.lib" ^
  /Fo"%TREE%\build\iterators.obj" /Fe"%TREE%\build\iterators.exe"
```

Run `python benchmarks/internal/iterators/run.py ../master/build/iterators.exe build/iterators.exe build/samples.csv`.
Add `--pairs 8` with a separate output path for the repeat.

## Scope

The fixture has 500,001 rows, eight columns and 31,316,735 bytes. It mixes
numeric fields, empty strings, quoted commas, doubled quotes and multiline
records. Its SHA-256 is
`03879aebb9908a9be4d145643635879e5608631abdc510ce5211f1146036f4ec`.
All cases time the FNV checksum of field lengths and all bytes. Counts and
digest comparisons take place after timing.

- Retained scans exclude reading and traverse 4,000,008 fields. The strings
  case materializes a vector of owning strings per row. Reverse uses the
  library's reverse arrow operator. Standard reverse uses `std::views::reverse`.
- Each column case scans the name column four times. Views use `get_sv(i)`,
  cells use range-for, and postfix uses `it++` with arrow access. Sparse
  edits replace every 499th name with long text. Mapped scans also hide
  the ID column. Edited scans additionally replace every fifth name.
  Frame construction and edits are outside the timer.
- End-to-end scans include opening the file, reader setup, iteration,
  checksum, reading diagnostics and teardown. All use an explicit comma
  delimiter, double quotes, a header and 10,000,000-byte windows. A single
  worker reads synchronously. Four workers use speculative parsing with
  a one-byte minimum. The executable checks that only parallel reads
  processed speculative chunks. Indexed controls use `row[i]`.

## After the #401 merge

The [12-pair comparison](after401.csv) uses master `9a6cb2df` and
`79b8eac8`, including the short-row recovery fix and inherited cell
reads. Reproduce it with `--pairs 12`. The machine, build flags and input
match the earlier experiment below. All 26 cases matched checksums.
Each row gives median elapsed times and the median within-pair change
in throughput. Pair zero is excluded.

| Case | Master ms | Branch ms | Change | Master first | Branch first |
|---|---:|---:|---:|---:|---:|
| indexed | 93.81 | 94.24 | -2.3% | -2.2% | -2.8% |
| forward | 138.33 | 104.35 | +31.1% | +33.5% | +30.4% |
| subscript | 157.37 | 95.19 | +64.5% | +66.6% | +61.5% |
| strings | 216.48 | 97.29 | +121.8% | +121.8% | +117.4% |
| reverse | 190.98 | 129.87 | +45.9% | +44.0% | +45.9% |
| standard_reverse | 174.61 | 134.32 | +28.6% | +29.2% | +24.9% |
| clean_views | 48.96 | 47.00 | +0.5% | +6.4% | -0.3% |
| clean_cells | 53.59 | 46.31 | +14.6% | +19.4% | +12.8% |
| clean_postfix | 76.33 | 45.91 | +67.5% | +76.3% | +56.4% |
| sparse_views | 52.57 | 47.07 | +9.5% | +9.5% | +11.2% |
| sparse_cells | 56.14 | 47.02 | +18.7% | +20.9% | +8.4% |
| sparse_postfix | 69.77 | 47.37 | +51.3% | +60.2% | +37.3% |
| mapped_views | 53.21 | 48.51 | +7.0% | +5.2% | +7.7% |
| mapped_cells | 56.90 | 47.27 | +17.7% | +14.1% | +24.3% |
| mapped_postfix | 81.77 | 47.88 | +66.1% | +74.3% | +64.8% |
| edited_views | 94.15 | 88.87 | +7.4% | +10.2% | +7.2% |
| edited_cells | 125.10 | 89.87 | +36.2% | +36.2% | +36.2% |
| edited_postfix | 158.45 | 93.33 | +68.8% | +77.4% | +68.5% |
| fields_mmap_1 | 207.79 | 181.51 | +12.2% | +14.2% | +12.0% |
| indexed_mmap_1 | 168.40 | 166.46 | +0.6% | +0.6% | +0.4% |
| fields_mmap_4 | 185.48 | 151.83 | +25.6% | +26.9% | +24.1% |
| indexed_mmap_4 | 144.21 | 138.19 | +3.5% | +3.8% | +2.8% |
| fields_stream_1 | 221.31 | 184.46 | +17.8% | +20.6% | +15.5% |
| indexed_stream_1 | 172.75 | 167.78 | +4.2% | +1.1% | +6.9% |
| fields_stream_4 | 203.31 | 168.78 | +19.9% | +20.9% | +19.0% |
| indexed_stream_4 | 153.31 | 154.21 | -1.6% | +0.1% | -1.9% |

All four end-to-end field scans improved in both run orders. The retained
indexed control was 2.3% slower. The parallel indexed stream control was
1.6% slower overall and changed sign with run order. Both controls were
slightly faster in the earlier series. Treat these small differences as
inconclusive. The field iterator and column postfix improvements held
across series.

## Earlier measurements before #401

The [first 16 pairs](samples.csv) and [eight-pair repeat](repeat.csv) compare `a0dd43e6` on master with `8e9e5ae9`
on a Core i5-12400 running Windows 11 Home build 26300. Both used MSVC
19.51 x64, C++20 Release, AVX2 and the bundled fast_float backend.
Each CSV lists elapsed nanoseconds in run order, with the side and pair
number in each column heading. Pair zero is a warm-up in each file.
Times below are separate medians in milliseconds across 24
measured pairs. Gains use the median of `100 × (master_ns / branch_ns − 1)`
within each pair. Positive values indicate higher throughput. The order
columns show the same statistic for the 12 pairs in each order.

All four end-to-end field iteration cases improved in both series and
both run orders. The two builds agreed on every checksum. Treat small
differences on the indexed controls as inconclusive. In particular,
single-worker indexed mmap reads went from −4.2% to +7.9% on the repeat.

Column postfix improved consistently. Ordinary column iteration was
most reliable on the heavily edited case. The clean result failed to
repeat and the mapped case changed sign by order in the first series.
The strings case benefits from reserving the known width before copying
text. Its magnitude varied substantially with run order.

| Case | Master ms | Branch ms | All pairs | First 16 | Repeat | Master first | Branch first |
|---|---:|---:|---:|---:|---:|---:|---:|
| indexed | 94.12 | 92.83 | +1.7% | +1.6% | +2.1% | +0.9% | +2.7% |
| forward | 136.46 | 105.90 | +29.7% | +29.7% | +29.4% | +30.4% | +28.4% |
| subscript | 156.79 | 96.10 | +64.1% | +63.0% | +65.8% | +62.0% | +66.5% |
| strings | 322.09 | 101.18 | +230.5% | +215.9% | +232.7% | +157.6% | +309.3% |
| reverse | 183.79 | 125.88 | +48.2% | +49.3% | +46.8% | +47.5% | +48.6% |
| standard_reverse | 171.37 | 133.03 | +29.0% | +29.3% | +28.7% | +29.4% | +28.5% |
| clean_views | 47.35 | 47.42 | +1.7% | +3.3% | -4.0% | +4.3% | -1.0% |
| clean_cells | 52.65 | 47.47 | +11.6% | +14.9% | -0.1% | +21.9% | +1.7% |
| clean_postfix | 75.97 | 48.45 | +49.7% | +52.0% | +48.3% | +51.2% | +49.7% |
| sparse_views | 49.76 | 47.82 | +2.0% | +3.5% | +0.7% | +6.8% | +0.5% |
| sparse_cells | 55.53 | 50.09 | +10.7% | +10.1% | +11.9% | +11.9% | +10.7% |
| sparse_postfix | 81.64 | 49.61 | +64.0% | +69.6% | +58.8% | +75.3% | +57.1% |
| mapped_views | 49.61 | 46.83 | +8.2% | +8.2% | +5.3% | +4.5% | +8.9% |
| mapped_cells | 51.18 | 48.64 | +8.6% | +5.1% | +8.8% | +11.3% | +1.5% |
| mapped_postfix | 77.82 | 48.00 | +58.2% | +60.7% | +56.9% | +60.7% | +57.6% |
| edited_views | 90.50 | 86.51 | +5.8% | +5.8% | +6.3% | +4.4% | +7.0% |
| edited_cells | 111.43 | 89.64 | +21.3% | +20.0% | +25.3% | +19.8% | +24.0% |
| edited_postfix | 157.36 | 91.98 | +72.4% | +74.4% | +69.5% | +70.1% | +77.9% |
| fields_mmap_1 | 200.87 | 173.35 | +15.3% | +15.3% | +19.2% | +13.3% | +15.9% |
| indexed_mmap_1 | 160.32 | 156.30 | -0.1% | -4.2% | +7.9% | -4.2% | +3.3% |
| fields_mmap_4 | 187.73 | 147.62 | +26.4% | +20.7% | +29.6% | +28.5% | +20.7% |
| indexed_mmap_4 | 138.66 | 137.48 | +1.2% | +1.2% | +1.3% | +1.9% | +0.0% |
| fields_stream_1 | 219.00 | 179.10 | +18.7% | +18.7% | +18.9% | +17.5% | +22.2% |
| indexed_stream_1 | 169.89 | 167.42 | +1.7% | +1.4% | +2.3% | -1.1% | +3.8% |
| fields_stream_4 | 198.46 | 165.74 | +19.3% | +19.3% | +19.1% | +17.1% | +19.9% |
| indexed_stream_4 | 153.61 | 150.99 | +1.1% | +1.1% | +1.9% | +1.1% | +2.8% |
