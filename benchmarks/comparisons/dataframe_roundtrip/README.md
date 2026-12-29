# Load, edit and save with DataFrame and rapidcsv

On five million quoted records, **twelve workers cut the median load time
roughly in half**. Editing, saving and cleanup took longer in those runs,
so a single worker had the shortest median round trip. Times are in seconds.

| Editable document | Load | Load, edit two cells and save |
|---|---:|---:|
| csv-parser, 1 worker | 0.85 | 2.77 |
| csv-parser, 12 workers | 0.42 | 2.85 |
| rapidcsv, 1 thread | 3.62 | 10.97 |

![Seconds to load an editable document and to complete the full round trip](../../../docs/assets/dataframe-roundtrip.svg)

The bottom of each stack shows the median time until the document is
ready to edit. The full height shows the median round trip. The upper
segment connects those two medians. Each sample also records the actual
time after loading, including document destruction. The blue speedup
labels divide rapidcsv’s median round-trip time by csv-parser’s median
for each worker count, before rounding.

Both libraries load the entire document with a comma delimiter, a header
and quoted line breaks enabled. As soon as the document constructor
returns, the benchmark records the load time and sets `city` to
`Newark` and `note` to `edited, "quoted"` in the first data row by column
name. The quoted edit exercises both escaping and delimiters. The timer
includes opening the source, loading, any edits, writing the complete
document with `CSVWriter << frame` or `Document::Save`, closing the file
and destroying the document. It excludes process startup and verification.
The output goes to a fresh temporary directory on the input drive.
This measures buffered file output without a disk durability barrier.
Throughput counts input bytes once per round trip.

## Desktop measurements

Windows 11, Core i5-12400, WD40EZAZ HDD, MSVC 19.51.36260 x64 Release
C++20 driver and library at `4ebfda30` with AVX2,
rapidcsv `e6f23a07`, Google Benchmark 1.8.5. One warmup and six measured
passes per case covered all six execution orders. Each process timed one
iteration. The 12-worker loads processed 87 speculative chunks.
Single-worker loads ran synchronously. The table and chart show the
[first full run](results/desktop-split.json).

We [repeated all six orders](results/desktop-split-repeat.json) because
time after loading varied across runs. The median loads were 0.88 s with
one worker, 0.43 s with twelve and 3.75 s with rapidcsv. The respective
round trips took 3.53 s, 3.79 s and 11.79 s. Both runs show a similar
benefit from parallel loading. The full round-trip ranges overlap for
the two csv-parser configurations.

The standard quoted input was 431,812,901 bytes. Outside the timer the
runner uses Python's CSV codec to construct the edited first record. It
includes the original header and every remaining input byte in the expected
SHA-256. All 42 saved files, including warmups, matched that reference
(431,812,885 bytes). The byte check relies on the writers preserving the
generator's CRLF and quoting on Windows.

## Reproduce on Windows

From an x64 Visual Studio developer shell with Ninja, CMake and Python 3.11+,
use the repository root as the working directory.

```powershell
$file = "build/benchmarks/data/bench_8col_quoted_5000000_rows_standard.csv"
python benchmarks/scripts/generate_8col_dataset.py $file --rows 5000000 --profile quoted
cmake -S benchmarks -B build/documents -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DCSV_ENABLE_THREADS=ON -DCSV_FORCE_AVX2=ON -DCSV_CXX_STANDARD=20 `
  "-DCMAKE_CXX_FLAGS_RELEASE=/MD /O2 /Ob2 /DNDEBUG"
cmake --build build/documents --target dataframe_rapidcsv_roundtrip_bench
python benchmarks/comparisons/dataframe_roundtrip/measure_frame.py `
  build/documents/dataframe_rapidcsv_roundtrip_bench.exe $file build/documents/desktop-split.json
```

## Earlier measurements

The [previous desktop comparison](results/desktop.json) used separate
load-only and round-trip runs. Its load times included destruction of
the document, so they measure a different interval.

These historical runs used the older per-row writer harness. They are
retained separately from the verified whole-document comparison.

### 500K Rows

Median real time, lower is better.

| Dataset | csv-parser load | rapidcsv load | csv-parser load+save | rapidcsv load+save |
| --- | ---: | ---: | ---: | ---: |
| clean | 156.7 ms | 244.7 ms | 310.5 ms | 683.0 ms |
| quoted | 211.6 ms | 330.1 ms | 409.8 ms | 890.5 ms |
| multiline | 220.4 ms | 325.2 ms | 412.7 ms | 905.8 ms |

### 5M Rows

Median real time, lower is better.

| Dataset | csv-parser load | rapidcsv load | csv-parser load+save | rapidcsv load+save |
| --- | ---: | ---: | ---: | ---: |
| clean | 666.3 ms | 2,587 ms | 2,070 ms | 7,140 ms |
| quoted | 951.6 ms | 3,450 ms | 2,910 ms | 10,425 ms |
| multiline | 771.1 ms | 3,494 ms | 2,515 ms | 8,987 ms |

### Headline Ratios

Some representative median ratios:

| Workflow | Dataset | Result |
| --- | --- | ---: |
| Load | 500K clean | csv-parser 1.56x faster |
| Load+save | 500K quoted | csv-parser 2.17x faster |
| Load | 5M multiline | csv-parser 4.53x faster |
| Load+save | 5M clean | csv-parser 3.45x faster |
| Load+save | 5M quoted | csv-parser 3.58x faster |

[Raw round-trip results](results/)
