# Field-level conversion and complete records

The binding selects a converter for each mapped physical column. The scanner
can advance directly over an unquoted scalar even when the mapping skips
other columns or encounters quoted text. Complete one-to-one mappings can
also use the whole-record reader. Both use the same typed conversions.

## Regression baseline — v5.10.1

The [release comparison](release.csv) uses v5.10.1 (`5749e7bc`) as A
and this branch (`8a015ad9`) as B. Positive paired changes mean higher
throughput on this branch. An asterisk marks opposite signs for the two
run orders. Treat these results as inconclusive.

| File to vector, explicit format | 1 worker | 4 workers | 12 workers |
|---|---:|---:|---:|
| Mixed, 500,000 rows | +130.2% | +68.1% | +37.6% |
| Trade, clean, 500,000 rows | −1.7%\* | +3.3% | −5.6%\* |
| Trade, quoted, 500,000 rows | +4.2% | −2.6%\* | −1.5%\* |
| Trade, multiline, 500,000 rows | +3.6% | +1.0% | +2.4% |

Fully mapped mixed records took 280.5 → 124.0 ms at one worker,
152.0 → 90.6 ms at four and 100.7 → 73.1 ms at twelve. The [repeat
at twelve workers](release_repeat.csv) gave +2.8%, +1.5% and −0.6%
for explicit clean, quoted and multiline Trade inputs. Each changed
sign by pair order. With format guessing the twelve-worker quoted
and multiline results were −1.5% and −5.2%, then −3.7% and −2.6%
on repeat. The in-memory scanner changed +8.5%, +0.6%\* and +3.6%
on clean, quoted and multiline.

| Default scheduling | v5.10.1 | Hybrid | v5.10.1 repeat | Hybrid repeat |
|---|---:|---:|---:|---:|
| 30 mixed rows | 254.2 µs | 58.8 µs | 238.1 µs | 49.4 µs |
| 1,177 mixed rows | 1,287.4 µs | 520.0 µs | 1,118.6 µs | 436.1 µs |

Each tiny-file sample averages 250 timed file reads after ten warm-ups.
Every field is verified outside the timer, so the checksum column is unused.
The probe includes all 260 reads. The release comparison includes the
change in scheduling for inputs that fit in the preview. The [separate
master comparison](tinymaster.csv) gave 51.3 → 46.2 µs and 522.7 → 521.0 µs.
Use the [three-library chart](../../../comparisons/small_files/README.md)
for measurements collected together with Glaze and fast-cpp-csv-parser.

## Why keep both paths?

A [field-only experiment](fields.csv) removed the whole-record reader.
It improved serial throughput on 25 million quoted Trade rows by 10.3%
but reduced throughput for 500,000 fully mapped mixed rows by 30.9%,
18.3% and 14.9% at 1, 4 and 12 workers. We compared that implementation
directly against the hybrid on the same 500,000-row inputs.

| Hybrid vs field-only | 1 worker | 4 workers | 12 workers |
|---|---:|---:|---:|
| Mixed, all ten columns | +36.5% | +12.4% | +16.7% |
| Trade, three of eight, quoted | −1.5% | −3.1%\* | +0.4%\* |

Every [paired comparison](control.csv) favored the hybrid for full mixed
records. The sparse result changed direction between blocks. A failed
whole-record attempt can still cost a partial re-read of that record.
The scanner takes over and advances eligible fields individually. On this
path, a failed prefix causes span conversion for only that field.

## Master vs hybrid at 25 million rows

The table gives median elapsed seconds per file and median paired throughput
change for vector collection. Positive changes favor the hybrid. An asterisk
marks opposite signs for the two run orders.

| Mapping | Workers | Master | Hybrid | Paired change |
|---|---:|---:|---:|---:|
| Trade | 1 | 7.098 | 6.488 | +11.3% |
| Trade | 4 | 3.437 | 3.412 | +0.5%\* |
| Trade | 12 | 2.493 | 2.476 | +2.9% |
| Mixed | 1 | 4.098 | 4.117 | +0.3%\* |
| Mixed | 4 | 2.941 | 2.814 | +3.9% |
| Mixed | 12 | 2.344 | 2.295 | +0.7%\* |

Serial Trade improved in both blocks. At twelve workers its two block
estimates were −1.9% and +4.8%. The small parallel changes are less
conclusive. These 25-million-row results compare against master (`6b9364e0`)
only. The release baseline uses the 500,000-row matrix above.

The Trade input stores integer text in both numeric columns, even though
the destination for amount is a double. It also binds quantity as an integer
and note as an owned string. All timed runs matched the ordered checksum
`2409521572366396405`. Parallel reads processed 219 speculative chunks.
The mixed file repeats 500,000 data rows 50 times under a single header.
Every mixed value is checked against the fixture generator's formula.

## Master vs hybrid at 500,000 rows

These are paired throughput changes for file-to-vector reads. Explicit
format fixes the comma delimiter and first-row header. Guessed format
includes format inference inside the timer.

| Mapping and data | Format | 1 worker | 4 workers | 12 workers |
|---|---|---:|---:|---:|
| Trade, clean | Explicit | +12.9% | +5.1% | −7.6% |
| Trade, clean | Guessed | +9.6% | +4.0%\* | +0.3%\* |
| Trade, quoted | Explicit | +12.9% | −0.2%\* | −5.0%\* |
| Trade, quoted | Guessed | +12.8% | +2.2% | +5.6% |
| Trade, multiline | Explicit | +11.0% | +2.2% | +2.0% |
| Trade, multiline | Guessed | +11.0% | +0.6%\* | +3.2% |
| Mixed, all columns | Explicit | +1.2% | −0.2%\* | +2.5% |

Only three to six speculative chunks fit in the smaller inputs.
The requested twelve workers cannot all stay busy. On [repeat](repeat.csv),
explicit clean throughput at twelve workers fell 7.4%, consistent with
the original 7.6% drop against master. Explicit quoted throughput went
from −5.0% to +8.8%, so its direction is inconclusive.

The single-threaded in-memory scanner benchmark skips the header,
counts every row and field, and converts only amount and quantity.
Each sample averages five calls to `BoundScanner::parse_chunk` after
one warm-up. It checks complete byte consumption, count and numeric sum.
It excludes scanner setup, format inference, file I/O, string copies
and vector construction.

| Input | Master, ms | Hybrid, ms | Paired change |
|---|---:|---:|---:|
| Clean | 47.48 | 42.86 | +8.7% |
| Quoted | 61.38 | 52.62 | +17.1% |
| Multiline | 57.07 | 49.87 | +12.0% |

## Verification and reproduction

[Raw samples](times.csv) contain elapsed seconds in run order, including
one excluded warm-up per revision. A is master at `6b9364e0` and B is
the hybrid at `8a015ad9`. In `control.csv`, A is the field-only version
at `b21c1ea4`. In `fields.csv`, A is master and B is field-only. Compare
only within each study. System load varied across sessions.

The order was ABBA then BAAB, repeated twice for the main 500,000-row
matrix. Worker and fixture order reversed with each block. Each adjacent
pair contributes `100 × (A seconds / B seconds − 1)`. The median paired
change can differ from the ratio of the displayed median times.

Before timing, we instrumented a separate build to count successful whole
records and individual field advances by zero-based physical column. Counts
include partial-window retries, speculative repairs and all six scans in the
scanner case. On Trade data, only positions 4 and 5 advanced directly.
For complete mixed records the whole-record reader handled nearly all rows.
Positions 0–7 and 9 also advanced individually on scanner fallback, covering
signed and unsigned integers, three floating-point types, boolean, timestamp,
date and balance. Position 8 is an owned string. Counters were absent from
the timed builds.

The end-to-end timer covers file open, reader construction, collection via
`std::vector<Row>(reader)` and reader destruction. Ordered hashing, per-field
mixed validation and vector destruction happen afterward. Parallel runs
must process speculative chunks.

Run from the repository root in an x64 MSVC developer shell with Python,
CMake, Ninja and Git. The [runner](run.py) creates a fresh
`build/field-cursor` with fixtures, snapshots, probes and measurements.
It reproduces the archived tables except the historical `fields.csv`.

```sh
python benchmarks/internal/small_files/field_cursor/run.py
```

Measured with a warm file cache on a Core i5-12400 (6 cores, 12 logical
processors), Windows 11 build 26300, MSVC 19.51.36260, C++20, AVX2 and
bundled fast_float. Release flags include `/MD /O2 /Ob2 /DNDEBUG /EHsc /arch:AVX2`.
