# Owning CSVRow storage on Windows

The comparison isolates replacing per-field metadata and a separate quote arena with
an immutable record of width, cumulative offsets and concatenated decoded bytes.
The [field journey](../../../../include/internal/JOURNEY_OF_A_CSV_FIELD.md) describes
how rows keep a block alive without pinning a source window.

## Escaped-quote decoder

The [decoder study](decoder.zip) includes the patch against `cfb1911a`,
raw timings, harness and reproduction commands. Apply just
`quote-decoder.patch` to that revision to reproduce the parser used
for the refreshed import, frequency, native struct and vehicle charts.
The separate SSE2 build patch is only for the SSE2 comparison.

With standard quotes, the decoder uses bounded vector loads for escaped
fields of 16–64 bytes. It locates adjacent quotes and copies each span
through the first quote, skipping its mate. Other sizes and custom quotes
use the scalar loop. The scanner and source bytes stay unchanged.

| Quoted input, paired throughput gain | 1 worker | 4 workers | 12 workers |
|---|---:|---:|---:|
| AVX2 import vs packed control | +16.8% | +11.8% | +6.4% |
| SSE2 import vs packed control | +16.8% | +6.1% | +6.9% |
| AVX2 vector construction vs clean master | +11.7% | +5.6% | −2.9% |

The decoder won 18/18 AVX2 and 24/24 SSE2 quoted import pairs against
the packed reader. Inputs without escaped quotes showed mixed results.
For example, four-worker AVX2 payroll lost 2.8% across 18 pairs.
The vector comparison includes both packed storage and the decoder.
It stops before traversal. The storage and access studies below predate
the decoder, so their gains cannot be added to these figures.

## Clean master and production

[Raw samples](production.csv) compare unmodified `55f0652c` (M) to `b2e57387` (P).
Both use mmap and the reader's automatic 10,000,000-byte input budget per worker.
A new process timed each warm-cache sample. Round zero warmed each configuration.
The harness rotated worker counts, reversed order on alternate rounds and ran
the existing libzsv adapter (Z) once per profile round. Every gain here is
`median(M seconds / P seconds - 1)` over matched rounds, expressed as a percentage.
Rates are independent medians of decimal input MB/s. The last two columns split
pairs by which implementation ran first.

| Work | Workers | M | P | Gain | Wins | M first | P first |
|---|---:|---:|---:|---:|---:|---:|---:|
| quoted profile | 1 | 345.1 | 370.0 | +6.9% | 8/8 | +6.9% | +6.9% |
| quoted profile | 4 | 534.7 | 591.0 | +11.5% | 8/8 | +12.1% | +10.4% |
| quoted profile | 12 | 687.1 | 799.0 | +16.2% | 8/8 | +19.6% | +13.0% |
| payroll profile | 1 | 410.4 | 467.9 | +12.1% | 8/8 | +12.1% | +11.1% |
| payroll profile | 4 | 663.8 | 793.5 | +18.3% | 8/8 | +21.7% | +15.5% |
| payroll profile | 12 | 798.1 | 1028.8 | +26.5% | 8/8 | +28.6% | +25.9% |
| vehicle IDs | 1 | 1821.4 | 1772.5 | +0.4% | 2/4 | +0.4% | +1.5% |
| vehicle IDs | 4 | 3403.0 | 3398.0 | -1.8% | 1/4 | -1.8% | -7.5% |
| vehicle IDs | 12 | 4444.8 | 4364.4 | -3.0% | 2/4 | +0.3% | -3.0% |
| native structs | 1 | 301.6 | 315.2 | +6.7% | 3/4 | +8.1% | +6.7% |
| native structs | 4 | 665.6 | 656.7 | -0.2% | 2/4 | +0.3% | -1.3% |
| native structs | 12 | 774.6 | 755.0 | -1.2% | 1/4 | -1.2% | -0.9% |
| CSVRow vector | 1 | 434.9 | 391.1 | -11.0% | 0/4 | -10.2% | -11.2% |
| CSVRow vector | 4 | 758.5 | 699.6 | -7.7% | 0/4 | -9.5% | -6.4% |
| CSVRow vector | 12 | 1147.2 | 1022.7 | -12.0% | 0/4 | -11.3% | -12.0% |
| editable DataFrame | 1 | 396.0 | 340.3 | -14.2% | 1/4 | -16.0% | -3.5% |
| editable DataFrame | 4 | 638.4 | 618.2 | -4.2% | 0/4 | -4.7% | -4.2% |
| editable DataFrame | 12 | 942.8 | 872.8 | -8.1% | 0/4 | -6.0% | -13.4% |

Packed rows won all 48 profile pairs. **libzsv 1.4.4** reached 677.5 MB/s on
quoted data and 650.0 MB/s on payroll in these rounds. The 12-worker reader
beat both rates. At four workers it trailed on quoted data and led on payroll.
At one worker it trailed on both. The [multi-library chart](../README.md)
uses a separate four-round run with a larger set of readers.

The ID and native-struct adapters take a separate bound path. A second
[eight-pair ID check](id-repeat.csv) measured −0.7%, −2.9% and +2.0% at 1, 4 and
12 workers. The small four-worker loss repeated. The other differences changed
sign. There is no demonstrated link to the record writer. The native test
uses the five-million-row fixture for a quick check. The larger native chart
in the main README uses 25 million rows.

The vector and editable DataFrame tests retain all five million quoted rows.
These stop the timer after reader teardown, before result destruction or the
ordered field checksum. Packing copies ordinary bytes during construction and
removes work from later access. A vector build alone lost all 12 pairs.
The separate [editable round trip](../../dataframe_roundtrip/README.md) includes
destruction and, in the second workload, edits and writing.

## Retained rows and subsequent access

[Raw samples](access.csv) and [all medians, wins and order splits](access.md)
cover six measured rounds and one warmup. Each round ran all three builds
in the same worker and workload group. Every permutation of master (M),
production (P) and a short-copy trial (Q) occurred once.

Each process constructs `std::vector<CSVRow>(reader)` with an explicit comma
format, then destroys the reader. A fresh vector is used for the single-column
test. It reads column 1 (zero-based), `city` or `Entity Type`. The other process
measures construction, the first full traversal and all five full traversals
from the same build. Totals sum measured durations within a sample before
pairing. Each pass uses one consumer thread and `row[i].get_sv()` to accumulate
lengths and count empty fields. A volatile function pointer dispatches once
per traversal. Each pass returns its own observable counts. Every count is
checked against the Python CSV profile. The timed loop has no hashing,
conversion, output or allocation.

| Dataset | Workers | Build | + one column | + all once | + all five times |
|---|---:|---:|---:|---:|---:|
| Quoted | 1 | +0.2% | −2.6% | +6.1% | +13.3% |
| Quoted | 4 | −7.4% | −6.8% | +3.2% | +14.0% |
| Quoted | 12 | −10.3% | −8.3% | +3.5% | +16.3% |
| Payroll | 1 | −4.7% | −4.8% | +6.9% | +15.6% |
| Payroll | 4 | −2.7% | −6.8% | +9.6% | +17.2% |
| Payroll | 12 | −8.4% | −6.3% | +6.6% | +14.5% |

A single-column pass left the packed implementation behind in every median.
One complete pass recovered the construction cost in 31/36 pairs with a
positive median in both orders for every combination. Five passes won 36/36.
The first full pass alone gained 20.1–27.7% and won 36/36. The new one-worker
quoted construction result split by order (+5.8% vs −5.4%). Keep that
uncertainty alongside the earlier construction-only losses.

In the same experiment Q improved payroll construction at one worker by
5.3% (6/6) but at four and twelve workers its payroll build gains were
−0.9% and +0.2%. Q gained 0.5% and 3.0% for parallel quoted builds.
Across both inputs no parallel build plus full traversal gained more
than 1.2% from Q. Keep the simpler production copy for now.

## Separate implementation trials

[Short copies](short.patch) copy eight bytes for short untrimmed fields when
both spans have room, then publish only the actual length. This trades
variable-size copies for checks, potentially earlier block rollover and
extra writes. In the [initial check](short.csv) it improved quoted vector
construction 7.4% at one worker, with −0.3% and −0.7% at four and twelve.
[Smaller handles](handle.patch) use block-relative offsets to reduce the
x64 row from 40 to 32 bytes. [That trial](handle.csv) gained 7.8%, 1.3% and
4.9% on construction. The payroll profile changed by −4.5%, −1.5% and +0.1%.
The short and handle CSVs use M for production and P for the isolated trial.
Neither patch is part of the library. Apply each independently to `b2e57387`
in a scratch worktree. Both patches are experimental and have only been
checked on these inputs.

## Desktop prototype

[Four-way samples](prototype.csv) and [all order splits and verification](prototype.txt)
use the supplied instrumented baseline. M and P use mmap. F and B use
experimental fread for ordinary and packed storage respectively. The harness
sets the total input window explicitly to 10,000,000 bytes times worker count.
It uses the same dynamic profile consumer for all four, rotates and reverses
execution order and checks ordered field digests separately. No smaller-window
results are included. Peak process working set includes resident mapped pages,
output and other memory. Windows `RSS_KiB` is divided by 1024 for MiB.

| Dataset | Workers | M → P MB/s | Paired gain | Wins | M first / P first | Peak working set MiB |
|---|---:|---:|---:|---:|---:|---:|
| Quoted | 1 | 311.1 → 363.8 | +15.5% | 8/8 | +12.1 / +18.6% | 61.9 → 32.0 |
| Quoted | 4 | 533.8 → 633.6 | +18.7% | 8/8 | +19.9 / +16.5% | 188.9 → 116.6 |
| Quoted | 12 | 655.2 → 770.2 | +16.2% | 8/8 | +16.2 / +16.2% | 510.4 → 329.5 |
| Payroll | 1 | 417.0 → 464.1 | +9.9% | 7/8 | +8.6 / +15.8% | 48.2 → 27.0 |
| Payroll | 4 | 663.4 → 754.1 | +11.7% | 6/8 | +7.2 / +16.0% | 130.2 → 91.8 |
| Payroll | 12 | 743.0 → 994.4 | +30.7% | 8/8 | +32.1 / +30.5% | 167.3 → 163.4 |

Packed storage won 45/48 mmap and 48/48 fread pairs. At 12 workers
packed fread lost 4.8% on quoted data and 15.0% on payroll against packed
mmap. We kept mmap. The production comparison above omits the experimental
I/O switching code entirely.

## Prior Linux research

The supplied [Linux samples](linux.csv) came from a shared Xeon Platinum
8573C host with GCC 14.2, C++23 Release AVX2. At one worker, packed mmap
increased quoted throughput from 325.0 to 402.6 MB/s (+24.0% paired) and
payroll from 395.4 to 478.2 MB/s (+20.4%). Peak RSS fell 57% and 46%.
Packed storage won all 32 one-worker comparisons across both I/O paths.
Linux RSS and Windows peak working set have different accounting.

## Reproduce

Windows 11, Core i5-12400 (six cores, twelve logical processors), x64
Visual Studio developer shell, MSVC 19.51.36260, Ninja, Python 3.14
(3.11+ required). CMake C++23 selected `/std:c++latest` for the library
and profiling. The stock collection and editable comparison drivers use
C++20. Both revisions used the same Release and AVX2 flags.

In a separate fresh extraction of `CSVRow-desktop.zip`, run the following.
The local run used local clones for the repo and data submodule at
`d20bd6d8`, and refreshed the timestamp of the extracted CMake file.
No timed code changed. The supplied `rows.patch` SHA-256 starts with
`be25cf443f8d` and `fread.patch` with `e3652e7b4bd9`.

```powershell
$env:CMAKE_GENERATOR = "Ninja"
$env:CXXFLAGS = "/arch:AVX2"
python setup.py
python measure.py 1 4 12
python summary.py runs.csv
```

For production, start at the PR root. Use a fresh output directory and
absolute paths for the three libzsv inputs, the two hash-checked fixtures
above and [vehicles.csv](../../vehicle_ids/README.md). The standalone
[benchmark setup](../../../README.md) describes dependencies. Keep the
matching zsv DLL beside the executables. Avoid other builds during timing.

```powershell
$tools = (Resolve-Path benchmarks/comparisons/analysis/compact).Path
git worktree add --detach build/clean 55f0652c
& "$tools/build.ps1" build/clean build/M $zsvInclude $zsvLibrary $zsvDll
& "$tools/build.ps1" . build/P $zsvInclude $zsvLibrary $zsvDll
python "$tools/paired.py" build/M build/P $quoted $payroll $vehicles build/production.csv
python "$tools/paired.py" build/M build/P $quoted $payroll $vehicles build/id-repeat.csv --cases id --rounds 8
python "$tools/summary.py" build/production.csv build/id-repeat.csv
git worktree add --detach build/trial b2e57387
git -C build/trial apply "$tools/short.patch"
& "$tools/build.ps1" build/trial build/Q $zsvInclude $zsvLibrary $zsvDll
python "$tools/paired.py" build/P build/Q $quoted $payroll $vehicles build/short.csv --cases vector quoted payroll --rounds 4
python -B "$tools/access.py" build/M build/P $quoted $payroll build/access.csv --short build/Q
python "$tools/access_summary.py" build/access.csv
```

Omit `--short build/Q` for a two-way comparison. Repeat the trial steps
with a fresh worktree and `handle.patch` for the handle measurements.
[paired.py](paired.py) checks input SHA-256, worker speculation, complete
profile digests, vehicle count/min/max/sum, the native vector checksum
cross-checked with rust-csv and ordered field checksums for the retained
rows. [summary.py](summary.py) also accepts the four-way prototype CSVs.
