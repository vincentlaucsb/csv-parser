# Should a bound read save the rest of a block?

The [explorer](../../../tools/trace/README.md) uses one separator loop
for bounded and unbounded scans. Serial SIMD bindings now save unused
masks at the row limit. The first row of a new window, trimming and
scalar builds still use the DFA. The measurements below predate that
change. Their “default” and “experimental” labels refer to the builds
at the listed commits.

## Shared loop at dbdd4da3

On short CSV, removing the extra field walk cost the experimental
one-worker owning projection 15.6% and 8.3% on repeat versus e66c2f48.
Counting 256 rows per call gained 47.6% on the same input. That benchmark
now exercises block parsing across the batch, which the earlier initial
parse_prefix call skipped. Neither figure predicts default throughput.

Default versus master 2b90d39 was noisy. Four cases lost ground twice.
Each had opposite signs by run order in at least one trial.

| Default, one worker | First | Repeat |
|---|---:|---:|
| Short borrowed projection | −8.3% | −2.8% |
| Quoted 256-row scan | −6.2% | −9.8% |
| Quoted owning rows | −3.3% | −5.4% |
| Wide multiline 256-row scan | −7.7% | −5.1% |

The four-worker quoted projection swung from −9.6% to +16.0%.
Recheck on a quiet host before drawing a performance conclusion.

[Raw times in ns](results/shared-loop.json) use fixture/case/workers
keys. Use the [driver](resume.cpp) and [fixtures](resume.py) here for
all four builds. On Debian 13, AMD EPYC 9V74, GCC 14.2, compile the
driver and a unity source including the internal .cpp files in this
order with g++ -std=c++17 -O3 -DNDEBUG -mavx2 -pthread -Iinclude.

    col_names csv_format csv_reader csv_row csv_utility
    parser/driver parser/guessing parser/mmap

Define CSV_EXPERIMENTAL_RESUME=1 only for oldpr and final. Run each
executable with file, case, workers, row count and delimiter. Pin to
CPU 2 for serial and 2–5 for four workers. Each group warmed the file
and builds once, then ran eight pairs in alternating order. Odd pairs
ran master, default, oldpr, final. Even pairs reversed that order.
Repeats started in reverse order. Report the median paired change
100 × (baseline time / candidate time − 1). Counts and workload
checksums matched. The four-worker CSVs processed speculative chunks.

## Earlier short record experiment

The measurements below predate consolidation. In the original trial
counting short records gained 23% while filling an owning struct lost
13.8%. A follow-up at `f5c1f9f` added a separate walk for unquoted
rows with increasing sparse columns. It recovered throughput on that
input but duplicated field traversal. We removed it along with the
extra dispatch in the binding.

| AVX2, one worker | Base GB/s | Candidate GB/s | Paired change | Repeat | Matrix |
|---|---:|---:|---:|---:|---:|
| Short CSV, sparse owning | 0.200 | 0.214 | +9.2% | +9.6% | +18.9% |
| Short CSV, sparse borrowed | 0.210 | 0.228 | +7.1% | +10.1% | +4.8% |
| Short CSV, one row at a time, counting | 0.528 | 0.575 | +12.2% | +14.7% | +8.0% |
| Short CSV, unbounded scanner | 1.121 | 1.424 | +21.8% | +12.9% | +7.7% |
| Quoted CSV, sparse owning | 0.166 | 0.169 | +0.6% | −4.2% | +12.2% |
| Wide TSV, sparse owning | 0.450 | 0.454 | +0.0% | +3.2% | −0.5% |
| Small quoted CSV, sparse owning | 0.011 | 0.011 | −6.0% | −4.5% | −3.2% |

Rates come from the first 12 pairs. Repeat used another 12, then the
matrix ran eight pairs for each of the 63 AVX2 cases. Short owning
reads improved in both run orders in all three runs. Individual pairs
ranged from −13.9% to +55.8% in the first run and +1.5% to +37.4% on
repeat. Treat the magnitude with caution. The small input has just 128
quoted rows and includes opening the file. Its quoted fields preclude
the former plain row path.

All 33 negative matrix medians were rerun over eight more pairs.
Twenty remained negative. Short four-worker owning reads fell 1.9%
and 8.3% despite gains in both earlier checks. Serial quoted callbacks
fell 5.3% and 8.4%. The unbounded wide scan lost 13.2% and 13.7%,
with a strong run-order effect. Neither callbacks nor the unbounded
scan uses the new staging call. Small quoted owning reads reversed
to +2.6% with opposite signs by order. The same file's 256-row
scanner lost 13.1% and 12.8%. Code layout and machine load remain
possible confounders. These results do not justify enabling this
experimental dispatch in the library.

The [follow-up archive](results/short-resume.json) uses the same format
as the original. `span` tried known field ends and `quick` added a
retained-window shortcut. Both were exploratory runs below seven pairs.
`light` and `pin-light` removed the span change and tested the shortcut
with and without CPU affinity. `plain` added whole-row staging.
`simple` removed the window shortcut and shared the pause logic.
The final version also preserves the DFA's zero offset for empty fields.
`project`, `project-repeat`, `project-matrix` and `project-rerun` use
that same final executable with no recorder. All runs checked row counts
and workload checksums. Other work on the machine included documentation
and browser checks during the matrix. The follow-up changes compile
only for experimental SIMD. The original scalar and default comparisons
remain below.

To reproduce the matrix, add `project='f5c1f9f'` to the revision map
and loop below. Give `project` the same experimental flag as `after`.
Use `--candidate project --pairs 8` with `resume.py` and limit
`--only` to the AVX2 cases from the first run. Repeat negative cases
with the same executable.

## Original experiment

The clean checkout, local master and remote master all pointed to
`2b90d39`. We built the [driver](resume.cpp) at `9dc1a5e` before editing
the scanner. We kept those executables for both comparisons. The first
candidate was `7ac6649` with `CSV_EXPERIMENTAL_RESUME` defined. The
second was the default library at `b260261`. The same C++ driver ran
every time. Neither build included the recorder.

| AVX2 input and work | Workers | Base GB/s | Experiment GB/s | Paired change | Repeat |
|---|---:|---:|---:|---:|---:|
| Short CSV, one row at a time, counting | 1 | 0.353 | 0.425 | +23.0% | — |
| Quoted CSV, one row at a time, counting | 1 | 0.400 | 0.593 | +48.4% | — |
| Wide TSV, one row at a time, counting | 1 | 4.548 | 6.570 | +49.2% | — |
| Short CSV, unbounded scanner | 1 | 1.319 | 1.131 | −12.5% | −12.5% |
| Short CSV, sparse owning | 1 | 0.154 | 0.133 | −13.8% | −5.7% |
| Wide TSV, sparse owning | 1 | 0.437 | 0.427 | −3.5% | −8.7% |
| Quoted CSV, void callback | 1 | 0.567 | 0.505 | −5.3% | −7.5% |
| Quoted CSV, dense mixed | 4 | 0.153 | 0.145 | −4.6% | +3.2% |
| Quoted CSV, sparse borrowed | 4 | 0.174 | 0.162 | −7.6% | −2.9% |
| Short CSV, dense numeric | 4 | 0.357 | 0.361 | +0.9% | — |

The dense mixed loss reversed. The borrowed result remained negative
but depended on run order on repeat. Neither parallel result establishes
a gain or a loss. More importantly, even the unlimited counting path
moved. The experimental executable grew from 371,200 to 375,296 bytes
of x64 code. We isolated the changed declarations and traversal behind
the developer switch. We did not establish a register spill or a
particular instruction as the cause.

## Default build check

The final benchmark executable's entire PE `.text` section matched
the baseline byte for byte in each backend. The AVX2 SHA-256 was
`000f2b3505c802cc42bdd6c88288fc602124f4315c9c9602ef59654c5d67530a`.
The scalar section was 333,824 bytes with SHA-256
`e6f8339bee59060632832510a8789a17efe58bb84b185f49f640c52b7704684a`.
Neither default library had recorder or cursor symbols. This is evidence
about these binaries. Other compilers can make different choices.

Timing identical code showed substantial noise. The first default
comparison had 68 negative medians out of 126 cases. We repeated all
of them, including drops smaller than 2%. Treat timing differences
as inconclusive. For example, the four-worker quoted callback moved
from -8.8% to +5.4% on repeat. The four-worker numeric case moved from
-2.6% to +8.1%. Four-worker sparse reads on short rows measured -5.0%
and -1.4% even with identical executable code. The machine was in use during measurement, including
other builds. CPU load was 33% at setup. No cores were pinned.

## Data and checks

The [raw archive](results/resumption.json) uses keys of the form
`run/backend/file/work/workers`. Each sample stores the pair number,
build, nanoseconds and speculative chunk count in execution order.
Pair zero warms the file cache for both builds. Subsequent pairs alternate AB and BA.
`rates_and_changes` contains both median GB/s rates, median paired
percentage, minimum, maximum and the AB and BA medians. Each change is
`100 × (before_ns / after_ns − 1)`. The archive includes the initial
baseline, two-pair smoke, experiment (`pairs` and `repeat`), an
intermediate default check (`stock`) and the final comparison
(`final` and `final-repeat`). No samples were discarded.

Windows 11 Home 10.0.26300, Core i5-12400, MSVC 19.51.36260, Visual
Studio 18 x64 Release, C++20, /O2, NDEBUG, bundled fast_float. The
SIMD build used /arch:AVX2 and the scalar control used CSV_NO_SIMD.
The [generator](resume.py) uses deterministic row numbers with no
random seed. It records byte sizes and SHA-256. Both sustained CSVs
have 500,000 rows. TSV has 45,000 wide multiline rows. The small file
has 128 quoted rows. The final record has no newline.

- Each process reads the file before timing. The scanner starts with
  flags, sink and bytes ready. It counts widths including the header,
  checks the last raw offset, and finishes the unterminated row.
  `batch` starts a fresh 256-row prefix. `one` resumes in place.
- Readers use an explicit delimiter, header row zero and one or four
  workers. The timer includes open and destruction. Streaming work
  hashes the ordered projected values or row offsets and widths.
  Vector collection copies projected records and hashes and destroys
  the vector after timing. Dense numeric reads three integers. Mixed
  reads two integers and text. Sparse reads skip the middle integer.
  The bool callback returns true throughout. Four-worker runs reported
  speculative chunks on the sustained files.
- The native trace verifies example dispatch separately. It does not
  provide per-column dispatch counters for every timing case. The
  JavaScript bridge never calls the experimental resume path, so these
  results make no claim about WebAssembly throughput.

## Repeat on Windows

Use separate build directories. To recreate the exact parser snapshots
without changing your checkout, unpack each revision into a fresh build
folder. The benchmark tree is excluded from Git archives, so copy the
same driver into each snapshot. Run in PowerShell at the repository root.

```powershell
foreach ($version in 'before','after','final') {
    $revision = @{before='9dc1a5e'; after='7ac6649'; final='b260261'}[$version]
    $source = "build/source-$version"
    New-Item -ItemType Directory -Force $source
    git archive --format=tar -o "$source.tar" $revision
    tar -xf "$source.tar" -C $source
    Copy-Item benchmarks "$source/benchmarks" -Recurse
    $extra = @()
    if ($version -eq 'after') { $extra = @('-DCMAKE_CXX_FLAGS=/EHsc /DCSV_EXPERIMENTAL_RESUME') }
    foreach ($mode in 'simd','scalar') {
        $dir = "build/$version-$mode"
        cmake -S "$source/benchmarks" -B $dir -DCSV_BENCH_SMOKE_ONLY=ON -DCSV_DEVELOPER=OFF "-DCSV_NO_SIMD=$($mode -eq 'scalar')" @extra
        cmake --build $dir --config Release --target csv_parser_resume
    }
}
$bench = 'benchmarks/internal/read'
python "$bench/resume.py" build/baseline.csv
python "$bench/resume.py" build/pairs.csv --pairs 7
$cases = python "$bench/paired.py" build/pairs.csv --rerun
python "$bench/resume.py" build/repeat.csv --pairs 7 --only $cases
python "$bench/resume.py" build/final.csv --candidate final --pairs 7
$cases = python "$bench/paired.py" build/final.csv --rerun
python "$bench/resume.py" build/final-repeat.csv --candidate final --pairs 7 --only $cases
python "$bench/paired.py" build/final.csv
```
