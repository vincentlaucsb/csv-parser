# PR #363 on Windows x64

**Direct construction narrowed the serial gap with rust-csv.** On 25 million
quoted records, the candidate took 7.958 s with one worker, against 9.081 s
for move iterators and 6.935 s for Serde. Direct throughput was 14.1% higher
than the iterator's and 12.9% below Rust's. The two commits already support
direct construction. Their difference measures the new estimator and
associated bookkeeping.

## Owning Trade records

Candidate median seconds on the 2,186,286,530-byte fixture. Throughput is
decimal input GB/s. CV is the sample standard deviation of throughput divided
by its mean. The last column compares explicit vectors across commits.

| Workers | Iterator | Chunk | Guessed chunk | Vector | Guessed vector | Vector GB/s | Vector CV | Vector vs bbde0b4 |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 9.081 | 8.774 | 8.742 | 7.958 | 8.251 | 0.275 | 5.3% | +0.1% |
| 2 | 7.233 | 6.975 | 7.014 | 6.052 | 6.266 | 0.361 | 5.3% | +2.9% |
| 4 | 5.172 | 4.993 | 5.134 | 4.234 | 4.263 | 0.516 | 2.4% | +1.7% |
| 8 | 4.478 | 4.241 | 4.290 | 3.449 | 3.488 | 0.634 | 9.2% | +2.1% |
| 12 | 4.089 | 3.816 | 3.916 | 3.099 | 3.213 | 0.705 | 10.1% | +0.1% |

Rust ran on one thread in each executable. Its candidate median was 0.315 GB/s
(CV 5.5%). At 2.5M rows the one-worker explicit vector and Rust took 457/444 ms
on clean, 686/561 ms on quoted and 675/574 ms on multiline. The speedup over
iteration held across these inputs. Most of the large-file improvement was
already available with the old estimator.

## Did the Linux findings carry over?

In fresh alternating pairs, take each process median, then the median of
`100 × (baseline / candidate − 1)` within pairs. The time columns are medians
of process medians, so their ratio can differ. Chunk uses the same format
without the capacity hint.

| Rows | Workers | Format | Vector before/after (ms) | Paired change | Faster pairs | Chunk change |
| ---: | ---: | --- | ---: | ---: | ---: | ---: |
| 25K | 1 | Explicit | 7.79 / 7.27 | +6.7% | 11/12 | −2.7% |
| 25K | 1 | Guessed | 9.57 / 8.85 | +7.3% | 11/12 | −1.3% |
| 250K | 12 | Explicit | 47.75 / 49.14 | −1.0% | 4/8 | −1.5% |
| 1M | 4 | Explicit | 148.02 / 142.21 | +3.0% | 7/8 | +0.2% |

The 25K direction repeated at about half the Linux magnitude. The nine-sample
sweep alone gave +17.6% explicit and +29.1% guessed, with baseline CVs of
19.6% and 16.8%. Prefer the paired estimates. Neither the −8.2% nor the
−3.6% Linux loss held up. At 250K/12 the two execution orders gave +1.7%
and −5.2%, with only three speculative chunks. At 1M/4 both orders favored
the candidate and both builds used eight chunks.

At 250K, explicit vectors lost 5.5% and 6.9% at two and eight workers in
the mixed paired run. Isolating each worker count and type gave +0.6% and
+6.0%, and +4.9% at 12. The eight-worker explicit chunk moved from +1.4%
to −5.9%. A 25M four-worker guessed chunk loss of 4.6% became +1.5%
in six pairs. No consistent parallel Trade penalty emerged from these checks.

## Reservation and memory

After header processing on 25K rows, the explicit estimate dropped from
0.621 to 0.082 ms and guessed from 0.665 to under 0.001 ms. These are
medians of 11 batches of 32 calls on one warm reader after a warmup.
Opening and inference still cost time. On 25M, guessed capacity stayed at
26,991,191 slots. The 64 KiB sample raised explicit capacity from 26,991,191
to 27,674,512, **683,321 × 48 bytes = 31.28 MiB**. One-worker peak process
commit rose from 2,915.5 to 2,946.8 MiB while peak working set stayed at
2,770.8 MiB. Iterator and chunk peaked at 2,810 MiB and Rust at 2,355 MiB.

Keep the 500,000-byte bypass for now. Both formats returned zero hints at
4K and 6K (487,469 bytes at 6K). At 6,250 rows (508,110 bytes) explicit and
guessed direct construction reserved 6,431 and 6,272 slots against 8,092
final chunk slots. Across 12 candidate processes the median within-process
direct advantage over chunk was −0.9%/+0.6% at 6K, +4.2%/+5.8% at 6,250,
+8.3%/+7.1% at 10K and +11.0%/+9.6% at 25K (explicit/guessed). No
speculative chunks appeared through 100K. Raising the cutoff would give up
measured wins. These inputs do not establish an optimal lower cutoff or test
the independent minimum of 64 complete records.

## CSVRow results

CSVRow retains the storage for all eight fields and defers decoding. Its
numbers belong in a separate comparison. At 25M/4, peak working set was
about 6,697 MiB for both direct builds. All parallel chunk counts matched
across revisions. The 25M cases used 218 chunks with two workers and 219
with four, eight or twelve.

At 1M/2 the explicit vector fell 14.6% in the sweep, 13.7% in eight mixed
pairs and 3.8% in eight isolated pairs. The isolated explicit chunk also
fell 4.0%, and the guessed vector fell 0.8%. At 1M/4 the guessed vector's
paired −5.0% became +1.9% in isolation. At 2.5M/4 quoted, the initial
explicit −10.0% became effectively flat. Multiline at eight workers showed
−3.4% for explicit vectors and −5.1% for chunks in six pairs.

At 25M/12, explicit direct throughput appeared to drop 41.7% in the
sweep (CV 47–48%) but only 1.3% in six pairs with three wins. At **25M/4**
the loss persisted. The sweep showed −14.5%, mixed pairs −6.8% (0/6 wins),
and six new pairs restricted to explicit four-worker CSVRow showed −4.4%
(2/6 wins) against −1.6% for chunk (0/6 wins). Guessed vectors also lost
5.8% in the mixed pairs with identical capacity. Neither the change in
reserved slots nor the sub-millisecond scan alone explains these results.
Profile the shared parallel CSVRow path before changing the estimate.
These runs establish a risk on this desktop without identifying a cause.

## Reproduction and data

- Windows 11, i5-12400 (6 cores, 12 logical), Balanced plan, MSVC
  19.51.36260 x64 Release C++20 AVX2, threads on, bundled fast_float 9.0.0,
  Google Benchmark 1.8.5, rustc/Cargo 1.95.0, csv 1.4.0 and Serde 1.0.228.
  Separate worktrees at `bbde0b4` and `886cc48` used the latter's benchmark
  sources. No parser edits. The DLL used the project's locked Cargo release build.
- Standard-width eight-column mmap inputs, 10,000,000 bytes per worker,
  speculation threshold zero. The iterator uses explicit settings. Each case
  opens, collects and closes the reader without a supplied row count. Vector
  destruction is paused. Rust collects a complete Serde Vec via its buffered reader.
- Each build ran all cases once to warm up. Two randomly interleaved blocks
  of five and four one-iteration repetitions reversed build order, alternating
  the starting build across inputs. Pool the nine individual wall times.
  At 25M, Trade and CSVRow ran separately. Extra cutoff fixtures used one worker.
- Each build and configuration also ran in a fresh verification process.
  Ordered FNV hashes covered note, quantity and amount bits, plus all eight
  decoded fields for CSVRow. Every 25M result had 25,000,000 records and
  Trade hash `2409521572366396405`. All-field hash `12256860160433619358`.
  Capacity, speculative chunks and Windows peak working set are separate
  observations. Process peaks include mapped pages. Available memory was
  checked during runs and stayed above 8.4 GiB. The 25M input SHA-256 was
  `142fa31521ff90f758b700f28162ead88445cbc6327dd4a53277779e4cc57637`.
- Follow-ups covered parallel cases losing at least 3% with both block
  comparisons negative, matching controls, the Linux concerns and cutoff
  probes. Each process had a separate warmup. Up to 25K used 12 pairs × 7
  repetitions, 100K–1M used 8 × 3, 2.5M used 6 × 3 and 25M used 6 × 2.
  Isolated checks used 8 × 5 or 6 × 3 at 25M. These exploratory checks
  are kept separate from the primary results.
- [Trade and Rust](results/desktop/trade.csv), [CSVRow](results/desktop/csvrow.csv),
  [paired](results/desktop/pairs.csv), [focused](results/desktop/focus.csv)
  and [large-file follow-up](results/desktop/large.json).
  The [archive](results/desktop/desktop.zip) includes raw Google Benchmark
  JSON, probes, hashes, machine metadata, commands and analysis scripts.
  Extract it outside a fresh checkout, then from that checkout run
  `& C:\path\to\extracted\reproduce.ps1` in PowerShell 7. Use a fresh
  output directory and unused worktree names. The script assumes VS 2026
  Community, Python 3.11+ and the MSVC Rust toolchain. Adjust the VS path
  in the probe scripts for other editions.
