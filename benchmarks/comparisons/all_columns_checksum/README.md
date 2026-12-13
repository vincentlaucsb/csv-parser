# All-column checksum and peak memory

Each reader opens the same 2.19 GB quoted CSV used for the struct comparison and
hashes all **200 million fields** in file order. The first CSV record supplies
the header. Each data field contributes its decoded byte length as a little-endian
64-bit integer, followed by its decoded bytes, to one FNV-1a 64-bit checksum.
Empty fields still contribute a length, doubled quotes decode to literal quotes,
and numeric fields retain their original text. Every pass produced 25,000,000
rows and `0xaa191d605448819e`. We also computed this checksum independently
from the fixture generator's row values.

| Reader | Median seconds | GB/s | Median peak MiB | Highest peak MiB |
|---|---:|---:|---:|---:|
| csv-parser, 12 workers | 5.937 | 0.368 | 512.2 | 512.5 |
| rust-csv, 1 thread | 6.378 | 0.343 | 6.3 | 6.3 |
| csv-parser, 4 workers | 6.533 | 0.335 | 190.6 | 191.0 |
| fast-cpp-csv-parser, 1 thread | 7.948 | 0.275 | 8.6 | 8.6 |
| csv-parser, 1 thread | 11.650 | 0.188 | 70.4 | 70.5 |
| Glaze, 1 thread | 15.499 | 0.141 | 2,090.6 | 2,090.6 |
| rapidcsv, 1 thread | 26.736 | 0.082 | 8,689.1 | 8,689.2 |

csv-parser uses `CSVRow::to_sv_range()` and hashes the decoded field views on
the consumer thread. rust-csv reuses a single `ByteRecord`. fast-cpp-csv-parser
reads eight pointers into its row buffer with its background I/O thread disabled.
Glaze reads the file into one input buffer and hashes each decoded row as it is
emitted. rapidcsv 8.97 loads its `Document`, then hashes borrowed views of its
cells. All five compute the checksum without writing an output file.

One full pass per configuration warmed the file cache. Each of nine measured
rounds ran every configuration once in shuffled order on Windows 11 with a
Core i5-12400 and 32 GB of RAM. A fresh process handled each pass.
The input was on a WD40EZAZ HDD. The Release executable at `41c64371`
used MSVC 19.51 (C++23, AVX2) and rustc 1.95.0.
Google Benchmark times file open, reading, decoding, hashing, and reader
destruction. Throughput uses the input's 2,186,286,530 bytes
divided by median elapsed seconds in decimal GB/s. Windows records the process
peak working set over its lifetime, including resident mapped pages, parser
buffers, and the executable. The two memory columns show the median and largest
of the nine process peaks in MiB (1,048,576 bytes). The JSON pairs each elapsed
time with its process peak. [All samples](results/25000000_rows/quoted/all_columns_checksum.json)

Use the Release executable and fixture from [the native-struct run](../native_structs/README.md#reproduce-the-google-benchmark-run). The runner discovers the checksum cases included in the build and checks
the row count and digest after every pass.

```powershell
python benchmarks/comparisons/all_columns_checksum/measure_checksum_memory.py $exe $file build/checksum-warm.json `
  --runs 1 --expected-rows 25000000 --expected-checksum 0xaa191d605448819e
if ($LASTEXITCODE -ne 0) { throw "Warmup failed" }
python benchmarks/comparisons/all_columns_checksum/measure_checksum_memory.py $exe $file build/all_columns_checksum.json `
  --runs 9 --expected-rows 25000000 --expected-checksum 0xaa191d605448819e
```

For a quick correctness check, generate the same quoted profile with `--rows 10`
and run with `--runs 1 --expected-rows 10 --expected-checksum 0x005872ef8d4a25eb`.
For a multiline fixture, use `--case-filter '^(?!BM_strasser_)'` with the
memory runner. fast-cpp-csv-parser ends a record at a physical line break and
cannot read quoted embedded newlines.

[Compare csv-parser row and column checksum paths](../../internal/checksum/README.md)
