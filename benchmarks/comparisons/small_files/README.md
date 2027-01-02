# Load small CSV files into native structs

Each library opens a CSV, matches the header by name and returns a fresh
vector of [typed records](../../shared/mixed_record.hpp). The timer includes
file open and close, setup, conversion, vector construction and reader teardown.
Field verification and vector destruction happen afterward.

| Reader | 30 rows, median per file | 1,177 rows, median per file | 30 rows, total | 1,177 rows, total |
|---|---:|---:|---:|---:|
| csv-parser | 30.98 µs | 208.3 µs | 0.823 s | 5.432 s |
| Glaze 7.5.0 | 30.44 µs | 281.8 µs | 0.777 s | 7.092 s |
| fast-cpp-csv-parser\* `574a9fe4` | 408.4 µs | 705.9 µs | 9.883 s | 17.516 s |

\* fast-cpp-csv-parser rounded 4 prices in the smaller file and 100 in
the larger file to an adjacent `double` on MSVC. For example, it returned
`-4.124999999999999` for `-4.125`. The harness accepts a difference of one
representable value only for this reader’s price field. Every other field
must match exactly. Glaze and csv-parser matched all fields in both files.

The [samples](results/mixed.csv) cover four processes with 24 rounds each.
Each process warms up with 20 reads per library and file. Each round measures
250 reads per library and file. All six reader orders occur twice with each
file first per process. The chart shows the median of 96 round means per
library and file. Each total sums 24,000 timed reads. `rounded_prices` counts
inexact prices per round. The renderer marks a reader with an asterisk if
any round reports a difference.

On 30 rows, Glaze and csv-parser each had the lowest median in two of
the four processes. Their overall medians differed by about half a
microsecond. On 1,177 rows, csv-parser led in all four processes.

The [30-row input](mixed30.csv) is a byte-for-byte prefix
of the larger file. The larger file is the first to cross 100,000 bytes
using the [mixed fixture generator](../../internal/small_files/run.py).

## Conversion and scheduling

All three readers use one thread, a known comma delimiter and a warm file cache.
Each row includes signed and unsigned integers, a float, a double, a long double
in exponent notation, a boolean, a UTC timestamp, a date and an owned string.
The timestamp is stored in milliseconds and the date in hours since the Unix epoch.

- csv-parser uses the vector constructor and default scheduling. Both files
  fit in the initial preview and the [binding](../../internal/small_files/field_cursor/README.md)
  covers every column in order.
- Glaze reads a file buffer inside the timer and uses its column-wise header
  mode. Its CSV reader supports float and double, so the adapter reads the
  exponent column as double and assigns it to long double. Both have the
  same precision on MSVC. All values in that column are exact in double.
- fast-cpp-csv-parser uses its filename constructor, double-quote handling
  and `CSV_IO_NO_THREAD`. It appends each parsed row to the vector.

The [benchmark](collect.cpp) uses classify_scalar for the ISO date and timestamp
in both peer libraries and for booleans in fast-cpp-csv-parser. These adapters
run inside the timer. Glaze and fast-cpp-csv-parser use their own numeric parsers.

## Reproduce on Windows

Windows 11 build 26300, i5-12400, WD40EZAZ HDD, MSVC 19.51 x64 Release,
`/O2 /MD /EHsc /arch:AVX2`, C++23 benchmark and C++20 library. The parser
source matches `a859f3e3`. We pinned each process to logical CPU 6.
Both inputs use CRLF line endings.

| Rows | Bytes | SHA-256 |
|---:|---:|---|
| 30 | 2,325 | `f5beb277a940e373b6ed2af61cfaef31e4fbd28c018b0e78ca85305a2e6b290e` |
| 1,177 | 100,029 | `d7df9b2c70dbdcab3c1968cb51afb47bc98d36e6fce6069f179a9fca5e67c60a` |

Run in PowerShell from the repository root.

```powershell
cmake -S benchmarks -B build/peers -DCSV_BENCH_FETCH_RAPIDCSV=OFF -DCSV_CXX_STANDARD=20 -DCSV_FORCE_AVX2=ON
cmake --build build/peers --config Release --target small_file_comparison
python -c "import sys; sys.path.insert(0, 'benchmarks/internal/small_files'); import run; run.mixed_fixture(1177)"
$small = 'benchmarks/comparisons/small_files/mixed30.csv'
$large = 'build/small/data/mixed1177.csv'
$process = Get-Process -Id $PID
$original = $process.ProcessorAffinity
try {
    $process.ProcessorAffinity = 64
    $rows = foreach ($run in 0..3) {
        $samples = build/peers/Release/small_file_comparison.exe $small $large
        if ($LASTEXITCODE) { throw 'Small-file comparison failed' }
        $samples | ConvertFrom-Csv | ForEach-Object {
            $_.round = [int]$_.round + 24 * $run
            $_
        }
    }
}
finally {
    $process.ProcessorAffinity = $original
}
$rows | Export-Csv -NoTypeInformation -Encoding ascii build/peers/results.csv
```

Use the [chart renderer](../../charts/README.md) with
`--chart small-files --results build/peers/results.csv --output build/peers/small-files.svg`.
