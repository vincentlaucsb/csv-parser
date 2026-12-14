# PR #363 reader queue experiment

On 2026-12-13 we compared `9617e2e1` with the runtime queue change on a
Core i5-12400 (6 cores, 12 logical processors), Windows x64, MSVC
19.51.36260, C++23 Release (`/O2 /Ob2 /DNDEBUG /arch:AVX2`), threading
enabled. The input was the standard quoted eight-column generator output
with 500,000 records and 42,478,074 bytes. Both readers used an explicit
comma and header row 0. One worker ran synchronously.

For each case warm both executables once, then run four pairs in AB, BA,
AB, BA order. Each Google Benchmark process ran one wall-clock iteration
(`--benchmark_min_time=1x --benchmark_repetitions=1`). MB/s below uses
decimal input bytes and median elapsed time per build. The last column
is the median of the four individual throughput changes, computed as
`100 * (old_ms / new_ms - 1)`.

| Operation | Workers | Old → new MB/s | Pair changes (%) | Median |
|---|---:|---:|---|---:|
| Count rows and fields | 1 | 235.6 → 330.5 | +32.75, +35.63, +45.28, +57.89 | +40.46% |
| CSVRow checksum | 1 | 164.9 → 222.0 | +26.91, +27.19, +39.31, +40.23 | +33.25% |
| CSVRow checksum | 12 | 327.7 → 326.4 | −3.38, −1.95, +4.51, +1.33 | −0.31% |

Each count returned 4,000,000 fields. Every checksum covered 500,000
rows in physical order and returned FNV-64 `3670573715619797626`.
We recorded `speculative_diagnostics().chunks` after scanning. Twelve
workers produced five chunks per scan, one worker produced zero.
[Per-run counters and timings](results/queue_selection.json) include warmups.

Keep the queue change. Synchronous readers now share one implementation
across builds. The comparison includes both removing synchronization and
using a reusable vector in the local queue, so it cannot isolate lock cost.
Both synchronous workloads improved in all pairs. The parallel result
split two wins each with no consistent direction.
