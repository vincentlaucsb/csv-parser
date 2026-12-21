# Load 300 mixed values into a vector

Each library opens [the same CSV](mixed30.csv), matches the header by name
and returns a fresh vector of 30 [typed records](../../shared/mixed_record.hpp).
The timer includes file open and close, setup, conversion, vector construction
and reader teardown. Field verification and vector destruction happen afterward.

| Reader | Median elapsed time per file | Total elapsed time for 24,000 reads |
|---|---:|---:|
| Glaze 7.5.0 | 39.35 µs | 0.962 s |
| csv-parser `e30fbc63` | 42.59 µs | 1.049 s |
| fast-cpp-csv-parser\* `574a9fe4` | 421.5 µs | 10.156 s |

\* fast-cpp-csv-parser rounded the prices in rows 4 through 7 to an adjacent
`double` on MSVC. For example, it returned `-4.124999999999999` for `-4.125`.
The harness accepts a difference of one representable value only for this
reader’s price field. Every other field must match exactly. Glaze and
csv-parser matched all 300 values exactly.

The [samples](results/mixed30.csv) cover four processes with 24 rounds each.
Each process warms up with 20 reads per library. Each round measures 250 reads
per library, rotating through all six execution orders. The chart shows the
median of the 96 round means for each library. The total sums elapsed time
over all measured reads. `rounded_prices` counts inexact prices per round.
The renderer marks a reader with an asterisk if any round reports a difference.

## Conversion and scheduling

All three readers use one thread, a known comma delimiter and a warm file cache.
Each row includes signed and unsigned integers, a float, a double, a long double
in exponent notation, a boolean, a UTC timestamp, a date and an owned string.
The timestamp is stored in milliseconds and the date in hours since the Unix epoch.

- csv-parser uses the vector constructor and default scheduling. The file
  fits in the initial preview and the [binding](../../internal/small_files/cursor.md)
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
`/O2 /MD /EHsc /arch:AVX2`, C++23 benchmark and C++20 library. The input
uses CRLF line endings and contains 2,325 bytes. Its SHA-256 is
`f5beb277a940e373b6ed2af61cfaef31e4fbd28c018b0e78ca85305a2e6b290e`.
Run in PowerShell from the repository root.

```powershell
cmake -S benchmarks -B build/peers -DCSV_BENCH_FETCH_RAPIDCSV=OFF "-DCMAKE_CXX_FLAGS=/EHsc /MP4"
cmake --build build/peers --config Release --target small_file_comparison
$rows = foreach ($run in 0..3) {
    $samples = build/peers/Release/small_file_comparison.exe benchmarks/comparisons/small_files/mixed30.csv
    if ($LASTEXITCODE) { throw 'Small-file comparison failed' }
    $samples | ConvertFrom-Csv | ForEach-Object {
        $_.round = [int]$_.round + 24 * $run
        $_
    }
}
$rows | Export-Csv -NoTypeInformation -Encoding ascii build/peers/results.csv
```

Use the [chart renderer](../../charts/README.md) with
`--chart small-files --results build/peers/results.csv --output build/peers/small-files.svg`.
