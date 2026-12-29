# Checked CSV writing

Run the standalone C++20 benchmark from the repository root.

```sh
cmake -S benchmarks -B build/write -G Ninja -DCMAKE_BUILD_TYPE=Release -DCSV_BENCH_SMOKE_ONLY=ON
cmake --build build/write --target csv_parser_checked_write
build/write/csv_parser_checked_write
```

[The benchmark](checked_write.cpp) prepares 500,000 four-field rows in memory.
The clean fixture has plain text. The quoted fixture includes a comma, doubled
quotes and an embedded newline. Both use sequential IDs. Each case warms the
writer and output stream with a full pass, then times a second pass through
`try_flush`. Auto-flush is off. Parsing, DataFrame construction, file I/O and
verification are outside the timer. Each pass must reproduce every input byte,
including the header only for `try_write_frame`.

## Direct checked writes versus master

The [samples](samples.csv) compare master `1da4befa` with `a35d2a66` on a
Core i5-12400 running Windows 11 Home build 26300. Both used MSVC 19.51 x64,
C++20 Release, AVX2, exceptions and threading enabled. Writing ran on the
caller thread. Fixture setup disabled parser threading.

| API | Clean master ms | Clean branch ms | Throughput change | Quoted master ms | Quoted branch ms | Throughput change |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `try_write_row` | 56.36 | 49.32 | +18.4% | 70.17 | 64.34 | +11.2% |
| `try_write_rows` | 50.49 | 46.92 | +12.5% | 65.81 | 60.48 | +6.7% |
| `try_write_frame` | 71.01 | 64.56 | +17.5% | 89.37 | 75.40 | +17.4% |
| `write_rows` control | 83.52 | 80.83 | +3.2% | 92.46 | 92.21 | +2.8% |

Times are medians. Each percentage is the median of
`100 * (master_ns / branch_ns - 1)` across 16 pairs, alternating which
executable ran first. The second eight pairs repeat the first eight.
Median throughput improved for all checked cases in both sets and both
run orders. The unchanged control also varied by about 3% overall, and
individual samples varied more.
Treat the percentages as estimates for this machine and in-memory workload.

To reproduce the comparison, use the same benchmark source with both
libraries. Run these commands in an x64 Visual Studio developer prompt with
Ninja on PATH and the two source trees at `..\csv-parser` (master) and `.`
(branch). The CSV contains nanoseconds in execution order.

```bat
set OPT=-G Ninja -DCMAKE_BUILD_TYPE=Release -DCSV_CXX_STANDARD=20 -DCSV_BUILD_TESTS=OFF -DCSV_BUILD_PROGRAMS=OFF
cmake -S ..\csv-parser -B build/master %OPT%
cmake -S . -B build/branch %OPT%
cmake --build build/master --target csv
cmake --build build/branch --target csv
set FLAGS=/nologo /std:c++20 /O2 /Ob2 /MD /DNDEBUG /EHsc /permissive- /arch:AVX2 /W4 /DCSV_ENABLE_THREADS=1 /DCLASSIFY_SCALAR_FLOAT_BACKEND_HEADER=\"csv_fast_float_backend.hpp\"
set SRC=benchmarks\internal\write\checked_write.cpp
cl %FLAGS% /I..\csv-parser\include /I..\csv-parser\third_party\fast_float %SRC% build\master\include\internal\csv.lib /Fobuild\master.obj /Febuild\master.exe
cl %FLAGS% /Iinclude /Ithird_party\fast_float %SRC% build\branch\include\internal\csv.lib /Fobuild\branch.obj /Febuild\branch.exe
for /L %i in (1,1,8) do (build\master.exe & build\branch.exe & build\branch.exe & build\master.exe)
```
