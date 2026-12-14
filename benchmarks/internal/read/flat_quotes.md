# Flat storage for escaped CSVRow fields

A 5 MB input window per worker leaves room for a lazily allocated decoding
buffer on large reads. It does not cap process RAM or record size. Fields
without doubled quotes still refer to the input. The reader can retry a
record with the full automatic budget. Keep explicitly configured windows
and bound reads unchanged.

## Import profiling

The baseline is PR #363 at `4b043d6db57cd5d233344289e9e36e705d086f16`.
The candidate uses the smaller request on streams and files larger than the
full input budget. It avoids splitting a known file that fits in one window.
The benchmark discovers the columns, visits every decoded field using
`CSVRow::to_sv_range()`, and checks the per-column counts, lengths and byte
totals against the saved profile. Timings include open, header handling,
the consumer and reader destruction. They exclude result validation.

| Input | Workers | Baseline MB/s | Candidate MB/s | Median paired change | Wins | Median peak RSS, MiB |
|---|---:|---:|---:|---:|---:|---:|
| Generated quoted | 1 | 322.4 | 416.0 | +32.8% | 8/8 | 60.0 → 35.8 |
| Generated quoted | 4 | 414.1 | 449.9 | +7.1% | 6/8 | 189.6 → 107.0 |
| Generated quoted | 12 | 454.8 | 537.6 | +13.6% | 7/8 | 515.3 → 282.3 |
| California payroll | 1 | 471.6 | 536.4 | +12.5% | 8/8 | 46.3 → 25.0 |
| California payroll | 4 | 523.4 | 543.6 | +3.5% | 4/8 | 130.4 → 76.7 |
| California payroll | 12 | 676.7 | 611.0 | −3.6% | 8/16 | 169.6 → 169.4 |

The four- and twelve-worker payroll comparisons were inconclusive. At 12,
the median by execution order was −8.3% and +5.2%. A previous variant always
halved the window, splitting the 73.56 MB file across two windows at 12
workers. It lost 13 of 18 pairs. A four-way control also slowed down with
the original arena and a 60 MB window. On this input the smaller window
increased the observed speculative chunk count from 8 to 15. Keeping the
file together restored 8 chunks and retained the original peak RSS.

The generated fixture has an unusually high frequency of doubled quotes.
An exploratory comparison at equal 5 MB per worker showed +16.7%, +9.6%
and +8.6% at 1, 4 and 12 workers for the flat prototype over the current
arena. The smaller input request alone does not explain the gains.
Retaining many rows may pin many buffers. Linux RSS does not measure peak
Windows commit or the total virtual address space reserved by the process.

## Method

Debian 13, Xeon Platinum 8573C, 9 visible CPUs, GCC 14.2, C++23 Release,
`-O3 -DNDEBUG -mavx2`, threads enabled. One worker ran synchronously pinned
to CPU 4. Twelve workers oversubscribed the shared host. These are local
experimental results, separate from the desktop comparisons.

Use the explicit comma and header row 0 with the speculation threshold at
zero, a warm file cache and a fresh process per observation. Run one warmup
per build, then balance the order of baseline and candidate. MB/s uses
decimal file size divided by median elapsed time per build. Paired changes
are the median of `100 * (baseline_seconds / candidate_seconds - 1)`.
Peak RSS is the process high-water mark from Linux `getrusage`.

Generate the 431,812,901-byte file with
`python3 benchmarks/scripts/generate_8col_dataset.py 5m.csv --rows 5000000 --profile quoted`.
The payroll fixture is `tests/data/real_data/2015_StateDepartment.csv`.
Both input digests are recorded in the comparison suite's analysis results.
