# Ordered typed batches on Windows

This study measures the first ordered batch implementation. The
[later cursor study](cursor.md) covers the current conversion path.

The binding plan now records whether its destinations are in physical
column order. For matching widths, a serial batch can collect the fields
of one row from a complete preview and convert them in binding order.
This avoids per-field callbacks and returns to the reader less often.
The scanner, integer conversion and transactional publication rules are
unchanged. Reordering, trimming and partial previews use the general
reader. Doubled quotes and width mismatches switch back at that record.

## Results

Each file contains three named integer columns. The default filename
reader used one worker. Times are median microseconds per complete read
with a known comma delimiter and header. The last two rows are controls.

| Rows | Bytes | Before | Ordered batches | Default throughput | Sync throughput | Forced four | Chunks with four |
|---|---:|---:|---:|---:|---:|---:|---:|
| 100 | 1,202 | 49.8 | 43.9 | +20.5% | +16.2% | +0.7%* | 0 |
| 1,000 | 14,903 | 163.5 | 108.3 | +52.2% | +55.5% | +0.7%* | 0 |
| 20,000 | 368,904 | 2,855.7 | 1,650.9 | +70.6% | +69.6% | +4.8%* | 3 |
| 40,000 | 768,905 | 6,195.2 | 6,245.2 | −3.3%* | +3.0%* | +2.3%* | 7 |
| 20,000 reversed | 368,904 | 2,828.5 | 2,805.2 | +0.2%* | −0.1%* | +7.4%* | 3 |

An asterisk marks a change that reversed direction by run or order.
The four-worker runs use a 512,000-byte budget and a zero speculation
threshold. They always use the queued reader. The two smallest inputs
fit in one slice and produced no speculative chunks. The 40,000-row
file exceeds the 500,000-byte preview limit.

For the three matching inputs that fit, default stream throughput rose
15.9%, 51.1% and 69.4% respectively. Default filename reads with format
guessing gained 12.5%, 16.0% and 26.4%. The [peer comparison](../../comparisons/small_files/README.md)
uses a separate run. Compare libraries within that run.

## Method

Windows 11 build 26300, i5-12400, MSVC 19.51 x64 Release, C++20,
`/O2 /Ob2 /MD /EHsc /arch:AVX2`, warm cache. Compare library revisions
`0af404f8` and `3c81fdbe` with the same benchmark. The runner times file
open, reader construction, header resolution, collection into a fresh
vector and reader teardown. It prepares the requested format before
timing and checks every value and destroys the vector afterward.
Untimed checks compare ordered digests, row counts and field counts.

After calibration, each of two runs used 16 shuffled rounds alternating
which build went first per case. Throughput is the median of
`100 × (before time / after time − 1)` over equal-work pairs. It can
differ from the ratio of the two medians. See the [samples](results/ordered.json)
and [repeat](results/ordered_repeat.json) for file hashes, worker and
chunk counts, reads per batch and timings in nanoseconds.

## Reproduce

Run from the repository root in PowerShell with fresh build directories.

```powershell
$case = 'benchmarks/internal/small_files'
git worktree add --detach build/order-ref 0af404f8
Copy-Item "$case/read.cpp" "build/order-ref/$case/"
Copy-Item benchmarks/shared/small_file_record.hpp build/order-ref/benchmarks/shared/
New-Item -ItemType Directory -Force build/small
foreach ($name in 'previous','matched') {
    $src = if ($name -eq 'previous') { 'build/order-ref' } else { '.' }
    cmake -S "$src/benchmarks" -B "build/order-$name" -DCSV_BENCH_SMOKE_ONLY=ON "-DCMAKE_CXX_FLAGS=/EHsc /MP4"
    cmake --build "build/order-$name" --config Release --target csv_parser_small_files
    Copy-Item "build/order-$name/Release/csv_parser_small_files.exe" "build/small/$name.exe"
}
python "$case/run.py" ordered matched --baseline previous --vector --rounds 16 --ms 12 --seed 376
python "$case/run.py" ordered_repeat matched --baseline previous --vector --rounds 16 --ms 12 --seed 1220
python "$case/summarize.py" ordered
```
