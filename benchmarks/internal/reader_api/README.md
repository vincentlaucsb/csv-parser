# Streaming read APIs

The [read API guide](../../../docs/source/reading_apis.md) compares bound
variables, a reused struct and packed `CSVRow` on the same five million
records. The [desktop archive](desktop.zip) includes both benchmark
programs, the decoder patch, verification logs and raw samples. It contains
no executables or input fixture.

## Regenerate the charts

Run from the repository root with Python 3.11 or newer. The script uses the
standard library and reads the archive directly.

```sh
python benchmarks/internal/reader_api/plot.py
```

| Chart | Input in the archive | Selected fields |
| --- | --- | --- |
| [Numeric and mixed](../../../docs/assets/reader-numeric.svg) | `previous/runs.csv` | Integer ID, or note view with integer quantity and double amount |
| [Views](../../../docs/assets/reader-views.svg) | `runs.csv` | City, category and note, optionally adding state, quantity and amount as text |
| [Strings](../../../docs/assets/reader-strings.svg) | `runs.csv` and `repeat.csv` | Same text fields copied into reusable strings |

Each sample streamed a warm memory-mapped file with an explicit comma
delimiter, header row zero, a 10 MB input budget per worker and one
consumer. The harness checked worker activation and compared every row
count and aggregate with a Python CSV reference. Allocation checks in
`counts.csv` ran separately.

Exclude round zero and the separate text control. Each group of six
rounds covers all six API orders. Pool both runs for owning strings,
keeping rounds paired within each run. The 54 bars use 432 timings.
Each rate is 431.812901 decimal MB divided by median wall time from file
open through reader teardown. A paired gain for A over B is the median of
`100 * (seconds_B / seconds_A - 1)` within matched rounds. Small differences
that change direction with execution order are inconclusive.

## Reproduce the measurements

The desktop ran Windows 11 on a Core i5-12400 with a WD40EZAZ HDD.
The measured source was `cfb1911ae8e39512d5aa44d670eedda31916e0d2`
plus the archived shared quote decoder, before subsequent cleanup.
Use an x64 Visual Studio developer shell with MSVC 19.51, C++23 Release,
AVX2, CMake, Ninja and Python 3.11+. Extract the archive in a scratch
directory. In a separate checkout at that revision, apply
`quote-decoder.patch` once and generate the fixture.

```sh
python benchmarks/scripts/generate_8col_dataset.py build/quoted.csv --rows 5000000 --profile quoted
```

Follow `previous/README.md` inside the archive for the numeric and mixed
program and the archive's top-level `README.md` for the text program.
Both include the compiler commands, fixture hash, validation steps and
results split by execution order. Use fresh filenames to preserve the
original samples.
