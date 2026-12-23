# Ordered row callbacks in v5.11.0-beta

Compare the public `CSVReader::for_each_row` and `CSVReader::try_read_row` APIs
on the same build. Both feed eight decoded fields to the repository's
[profile aggregator](../../comparisons/analysis/analysis.cpp).
A single consumer runs on the calling thread. This measures file open,
header handling, parsing, aggregation and teardown. It excludes startup,
output formatting and verification.

See the [member traversal measurements](traversal/README.md) for the
master (v5.10.2) comparison, stop intervals, ordered SonicSV and historical
experiments. The original measurements below predate compact parallel batches.

## Original results

Median decimal MB/s over eight paired rounds. Gain is the median of
100 × (reader seconds / callback seconds − 1) within each round. The
range shows the smallest and largest paired gain. [Final samples](release.csv)
include the order of each pair, fixture hashes and speculative chunk counts.

| Input | Workers | Reader | Callback | Gain | Range | Chunks |
|---|---:|---:|---:|---:|---:|---:|
| Clean 500K | 1 | 275.4 | 413.6 | +53.8% | +28.7 to +72.0 | 0 |
| Clean 500K | 4 | 430.6 | 461.4 | +11.3% | −4.2 to +27.0 | 3 |
| Clean 500K | 12 | 473.2 | 498.0 | +2.0% | −3.8 to +20.6 | 3 |
| Multiline 500K | 1 | 411.2 | 567.9 | +40.5% | +23.9 to +70.3 | 0 |
| Multiline 500K | 4 | 360.1 | 377.5 | +4.9% | −12.6 to +24.2 | 8 |
| Multiline 500K | 12 | 442.1 | 466.5 | +6.2% | −13.3 to +17.3 | 5 |
| Quoted 5M | 1 | 385.9 | 543.4 | +41.0% | +3.2 to +70.5 | 0 |
| Quoted 5M | 4 | 533.3 | 564.0 | +5.5% | −1.4 to +20.6 | 87 |
| Quoted 5M | 12 | 672.8 | 687.4 | +2.9% | −5.6 to +11.0 | 87 |

Serial profiles improved consistently. Direct delivery skips packing
and queuing data rows. Parallel reads in this earlier build packed rows and validated
speculation. The callback borrows these rows in place and avoids a
second descriptor array in the reader. All parallel ranges include
losses. The small inputs offer too few chunks to saturate 12 workers.
The 12-worker clean and quoted results changed direction by pair order.
Treat parallel performance as inconclusive.

The [first run](samples.csv) left consumed batches populated until
replacement. At 12 workers the clean, multiline and quoted medians were
−5.9%, −4.1% and −0.8% relative to iteration. Replacing the old batch
could release many shared references while holding the queue lock.
The final version clears consumed rows before the next detach. The
change keeps that work outside the lock. These runs were separate and
absolute rates varied, so they cannot isolate the effect of cleanup.

All 342 processes across both runs matched Python's complete profile
(row and column counts, total bytes, empty counts and maxima). The
[tests](../../../tests/test_row_callback.cpp) separately compare decoded
bytes, source order, raw lengths and offsets on mmap and streams. The
benchmark uses a void callback. Early stop, checked conversions, guessed
formats and callbacks returning errors are outside these timings.

## Reproduction

Windows 11, Core i5-12400, MSVC 19.51 x64, C++20, Release, AVX2, threads
enabled, bundled fast_float. Based on upstream 1ba67e8f. The runner uses
a fresh process for each measurement, warms both modes and shuffles
the order then reverses it in the next round. Serial runs use logical
processor 6. Parallel runs use the original affinity. Both adapters now
check the speculative chunk count after traversal.

From x64 Developer PowerShell at the repository root with Python 3.11+
and Ninja, run the following commands. Use a fresh output CSV each time.
The default `callback` mode visits all rows with a void callback. Pass
`--mode bool` or `--mode error` for always-continuing stoppable callbacks.
`--mode stop100` and `--mode stop10000` resume the same reader after each
group of 100 or 10,000 accepted records.

```powershell
$b = 'benchmarks/internal/row_callback'
$a = 'benchmarks/comparisons/analysis'
$d = 'build/callback'
cmake -S . -B $d -G Ninja -DCMAKE_BUILD_TYPE=Release -DCSV_FORCE_AVX2=ON -DCSV_ENABLE_THREADS=ON -DCSV_CXX_STANDARD=20 -DCSV_BUILD_TESTS=OFF
cmake --build $d --target csv
cl /nologo /std:c++20 /MD /O2 /Ob2 /DNDEBUG /EHsc /arch:AVX2 /DCSV_ENABLE_THREADS=1 '/DCLASSIFY_SCALAR_FLOAT_BACKEND_HEADER="csv_fast_float_backend.hpp"' /Iinclude /Ithird_party/fast_float "/I$a" /bigobj "/Fo$d/" "$b/measure.cpp" "$a/analysis.cpp" "$d/include/internal/csv.lib" "/Fe$d/measure.exe"
foreach ($name in 'clean','multiline') {
    python benchmarks/scripts/generate_8col_dataset.py "$d/$name.csv" --profile $name --rows 500000
}
python benchmarks/scripts/generate_8col_dataset.py "$d/quoted.csv" --profile quoted --rows 5000000
python "$b/run.py" "$d/measure.exe" $d "$d/results.csv"
```
