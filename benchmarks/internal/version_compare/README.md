# Compare csv-parser versions

## Import profiling in 5.0.0 and 5.10.0

The [quoted CSV](../../../docs/assets/import-quoted-5.0-5.10.svg) and
[California payroll](../../../docs/assets/import-payroll-5.0-5.10.svg)
charts compare the same consumer across releases. It visits every
decoded field. The [desktop archive](results/import-5.0-5.10.zip)
contains the benchmark, reproduction commands and raw timings for
`aa2e5237` and `0ff06f45`. Run
`python benchmarks/internal/version_compare/plot_import.py` from the
repository root to regenerate both charts.

Each bar shows the median of eight warm-cache samples. Gains use the
median of the eight paired throughput changes. Four pairs ran each
version first. The harness checks every profile and verifies the ordered
field digest in the warmup. The effective budget was 10 MB per worker.
The 5.0.0 reader multiplies the configured size by the worker count.
The 5.10.0 reader treats an explicit size as the total across workers.

## Vehicle row counts

Use Python 3.12+, Git, and CMake with a C++20 compiler on an AVX2-capable
x86 machine. The runner builds Release binaries from local Git refs and
working trees named with `--source LABEL=DIR`. It measures the same mmap
`CSVReader::read_row` loop across versions and verifies counts and active
workers. `--require-speculation` also checks that every multi-worker pass
used speculative parsing. Build artifacts are cached in
`build/version-compare/`.

The run used an Intel Core i5-12400 on Windows x64 (build 26300.9974) with
MSVC 19.51.36260.0 and C++20 Release/AVX2 builds. It counted rows and fields
from the 1.45 GB vehicle listings fixture (1,447,955,215 bytes) with
a comma delimiter and a header. Every pass returned 426,880 data rows and
11,098,880 fields. Each parallel sample reported 144 speculative chunks.
One worker used serial parsing. The runner warmed the file cache, discarded
one warm-up round, and shuffled case order in each of 13 measured rounds.

All three builds used the effective default input budget of 10,000,000 bytes
per parser worker. The candidate builds use commit
`838d7c64` with read-ahead disabled. The per-window control changes
only the threaded scheduler class, including compatibility methods for the
current scheduler interface. Comparing the two candidates isolates
coordinator reuse across source windows. The comparison with 5.0.0 also
includes the other reader changes since that release.

Throughput is input bytes divided by median elapsed time, in decimal GB/s.
The percentage columns compare the persistent coordinator with each baseline.

| Workers | 5.0.0 GB/s | Per-window GB/s | Persistent GB/s | vs. 5.0.0 | vs. per-window |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 0.906 | 0.905 | 0.895 | -1.3% | -1.2% |
| 4 | 1.916 | 1.965 | 2.005 | +4.7% | +2.0% |
| 8 | 2.620 | 2.763 | 2.801 | +6.9% | +1.4% |
| 12 | 2.897 | 2.978 | 3.061 | +5.6% | +2.8% |

![Median count throughput for csv-parser 5.0.0, the per-window control, and the persistent coordinator](../../../docs/assets/vehicles-count-versions.svg)

Across 4, 8, and 12 workers, median throughput was 4.7Ã¢â‚¬â€œ6.9% higher than
5.0.0. The persistent scheduler finished faster than the release in
12/13, 12/13, and 11/13 rounds, respectively. Against the per-window
control, the median gains were 2.0%, 1.4%, and 2.8% and the persistent
scheduler finished faster in 6/13, 8/13, and 9/13 rounds. The observed time
ranges overlapped at every worker count, so treat the scheduler-only
gains as tentative.

With one worker, both candidate builds take the same serial scheduling
path. The persistent build was 1.2% slower than the control and 1.3%
slower than the release by median throughput. Their observed ranges were
1,547Ã¢â‚¬â€œ1,681 ms, 1,551Ã¢â‚¬â€œ1,701 ms, and 1,532Ã¢â‚¬â€œ1,797 ms, respectively.

[Raw samples, input SHA-256, and build metadata](results/version_compare_vehicles_default_budget.json)
Ã‚Â· [Per-window control patch](per-window-scheduler.patch)

Run this from the repository root in PowerShell with two fresh output
directories. Export the same candidate revision used for the benchmark, then
apply the per-window scheduler patch to one copy. The runner records raw
and LF-normalized source hashes. Use the LF-normalized hashes to compare Git
exports across checkout line-ending settings.

```powershell
git fetch origin tag 5.0.0
$candidate = '838d7c643dab93d3592e0c46530b0e25d65c818a'
$cache = 'build/version-compare'
$archive = "$cache/vehicles-repro-candidate.tar"
$persistent = "$cache/vehicles-repro-persistent"
$control = "$cache/vehicles-repro-per-window"
New-Item -ItemType Directory -Path $persistent, $control -ErrorAction Stop | Out-Null
git archive --format=tar --output=$archive $candidate
if ($LASTEXITCODE -ne 0) { throw 'Could not archive the candidate revision' }
foreach ($source in @($persistent, $control)) {
    tar -xf $archive -C $source
    if ($LASTEXITCODE -ne 0) { throw 'Could not extract the candidate revision' }
}
git apply --directory=$control benchmarks/internal/version_compare/per-window-scheduler.patch
if ($LASTEXITCODE -ne 0) { throw 'Could not apply the control patch' }
python benchmarks/internal/version_compare/compare_csv_parser_versions.py 'path/to/vehicles.csv' 5.0.0 `
    --source "persistent=$persistent" --source "per-window=$control" `
    --workers 1 4 8 12 --rounds 13 --seed 359 --require-speculation `
    --expected-rows 426880 --expected-fields 11098880 `
    --output build/version-compare/vehicles-default-budget.json
```

To redraw the chart, compile [plot_count.cpp](plot_count.cpp)
with C++20 and the svgplot include path. Pass the points file and desired
SVG path to the executable. To generate the points from the archived JSON
in PowerShell, run the following from the repository root.

```powershell
python -c "import json; r=json.load(open('benchmarks/internal/version_compare/results/version_compare_vehicles_default_budget.json')); print('\n'.join('%s %d %.8f' % (s['ref'],s['workers'],s['gb_per_s']) for s in r['summary']))" | Set-Content build/version-compare/count-points.txt -Encoding ascii
```

[Earlier seven-round vehicle count run](results/version_compare_vehicles_5.0.0.json) compares revisions `aa2e5237` and `9b83b543` with one and eight workers.
