# Load a 300-value CSV

Each reader opens the same 1,202-byte file, matches the three columns by
name and collects all 100 rows into a fresh `std::vector<Record>` of three
integers per record. All three use a known comma delimiter and a header.
Each timed read includes opening and closing the file, setup, parsing,
conversion and reader destruction. After timing, the harness checks every
integer in order against 1 through 300 and destroys the vector.

| Reader | Run 1 µs/file | Run 2 µs/file | Median µs/file | MB/s |
|---|---:|---:|---:|---:|
| Glaze 7.5.0 | 35.7 | 35.3 | 35.4 | 33.94 |
| csv-parser `3c81fdbe` | 46.7 | 45.0 | 46.1 | 26.07 |
| fast-cpp-csv-parser `574a9fe4` | 574.8 | 452.4 | 462.1 | 2.60 |

The [samples](results/100x3.csv) cover two processes with 24 rounds each.
Each process warms up with 20 reads per library. Each measured round runs
250 reads per library, rotating through all six execution orders. The table
uses the median of the batch means. MB/s divides input size by that median.
The chart pools the two runs, numbering the second from 24 to 47.

- csv-parser uses the vector constructor and default scheduling. The whole
  file fits in one preview, so it runs on the caller. The column order
  matches the [typed binding](../../internal/small_files/ordered.md).
- Glaze reads a file buffer inside the timer and uses its column-wise
  header mode to populate the vector.
- fast-cpp-csv-parser uses its filename constructor, double-quote handling
  and `CSV_IO_NO_THREAD`, appending each parsed row to the vector.

The results measure repeated opens with a warm filesystem cache. See the
[separate small-file study](../../internal/small_files/preview.md) for
format guessing, streaming and larger inputs.

## Reproduce on Windows

Windows 11 build 26300, i5-12400, WD40EZAZ HDD, MSVC 19.51 x64 Release,
`/O2 /MD /EHsc /arch:AVX2`, C++23 benchmark and C++20 library. Run in
PowerShell from the repository root. The file uses CRLF line endings
and SHA-256 `b6fefd88ae64dc9b57f515e63c7957baf541db06e4372c53dd72d9dbf0e0ed4d`.

```powershell
cmake -S benchmarks -B build/peers -DCSV_BENCH_FETCH_RAPIDCSV=OFF "-DCMAKE_CXX_FLAGS=/EHsc /MP4"
cmake --build build/peers --config Release --target small_file_comparison
python -c "import csv; f=open('build/peers/100x3.csv','w',newline=''); w=csv.writer(f); w.writerow(['c0','c1','c2']); w.writerows(range(i,i+3) for i in range(1,301,3)); f.close()"
$rows = foreach ($run in 0,1) {
    $samples = build/peers/Release/small_file_comparison.exe build/peers/100x3.csv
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
