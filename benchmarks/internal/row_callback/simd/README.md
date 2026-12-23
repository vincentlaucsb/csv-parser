# BoltOnSIMDParser backend comparison

The beta at `9295362f` ran the block parser only on AVX2. The new loader
combines one 32-byte or two 16-byte classifications per half of its 64-byte
mask. Quote state, ordered field emission, DFA fallback and worker scheduling
are unchanged. The shared loader also compiles on ARM64. The timings here
measure only MSVC x64 on an i5-12400, Windows 11.

## End-to-end reads

[Raw process timings](comparison.csv) on the standard quoted fixture with
five million rows, eight columns and 431,812,901 bytes. Median decimal MB/s
in the `follow` series. The final column is the median of the paired
baseline time divided by candidate time, minus one.

| SSE2 API | Workers | Original DFA | Shared block parser | Paired gain |
|---|---:|---:|---:|---:|
| for_each_row | 1 | 570 | 730 | +27.5% |
| for_each_row | 4 | 940 | 1,428 | +51.6% |
| for_each_row | 12 | 1,156 | 1,381 | +16.3% |
| CSVRow | 1 | 403 | 483 | +14.6% |
| CSVRow | 4 | 625 | 808 | +28.0% |
| CSVRow | 12 | 843 | 988 | +17.4% |

On five million clean records the SSE2 callback gained 35.3% at one
worker and 16.3% at twelve. On multiline records the gains were 19.2%
and 18.7%. These four-pair controls are in `confirm`.

AVX2 already used the block parser. Its paired callback changes were
−0.7%, −0.3% and −0.5% at 1, 4 and 12 workers. The corresponding CSVRow
changes were −0.6%, −4.5% and −2.3%. In a ten-pair repeat (`avxrepeat`),
the two parallel changes were −0.7% and +4.4%. The parallel losses did
not repeat at the original magnitude. We infer no AVX2 speedup.

The earlier `peer` series tested `wide`, a loop stepping by native
vector width. All SSE2 medians improved, but the AVX2 serial CSVRow
workload lost 7.5% across six pairs. We kept the two-half implementation
(`pair`) to preserve AVX2's original two loads.

## Measurement details

The [callback comparison](../integrated.md) describes the fixture,
profile and compiler flags. MSVC 19.51 used the default x64 SSE2 target
or `/arch:AVX2` throughout each binary. Read `base` as `9295362f`.
Use the [analysis adapters](../../../comparisons/analysis/README.md)
to reproduce the two workloads with `callbackN` and `cppN`. The internal
driver used the same decoded profile with indexed field access, one
ordered consumer and a fixed scratch array. The `profile` case calls
`for_each_row`. The `reader` case passes `CSVRow::to_sv_range()` to the
same consumer. Timing includes open through teardown. Process startup,
printing and verification are excluded.

One warmup (round −1) per variant precedes six measured rounds unless
specified above. Each pair of rounds shuffles the order then reverses it.
Single-worker runs use logical CPU 6. The parser validates width and
the runner compares every profile statistic against the Python reference.
The reader control also verifies speculative activity for parallel runs.
Callbacks do not report a chunk count. All 420 processes passed.

## Scanner-only control

[Initial runs](scanner.csv) used 500,000 data rows in memory and a counting
output policy on CPU 6. Each process ran a warmup and averaged three scans.
The driver checked full input consumption, row count including the header
and a signature of field count, field lengths and escaped-field count
against the DFA. Median MB/s and paired gains over six measured rounds
follow. These exclude row construction, decoding and profiling.

| Input | SSE2 base → shared | Gain | AVX2 base → shared | Gain |
|---|---:|---:|---:|---:|
| Quoted | 1,046 → 2,652 | +146.8% | 3,057 → 2,966 | −3.8% |
| Clean | 1,155 → 2,750 | +142.4% | 2,793 → 3,080 | +1.6% |
| Multiline | 1,174 → 2,678 | +129.8% | 3,431 → 2,891 | −7.8% |

AVX2 times varied substantially. In a [16-pair repeat](repeat.csv),
quoted changed by −3.1%, clean by +4.4% and multiline by −0.9%.
Both backends returned the canonical all-field checksum
`0xaa191d605448819e` for 25 million quoted records with 1 and 12 workers.

## DFA experiments kept out of the branch

[Separate AVX2 trials](dfa.csv) used the `wide` prototype as the control.
Trimming a byte absent from the 500,000-row inputs forced the DFA while
preserving field values. The `standard` quoted runs allowed block parsing.
The `profile` sink here sums decoded lengths, empty counts and maximum
length across ordinary rows. The scanner sink is the one described above.
All 336 processes agreed on row counts and signatures per input and sink.

* `simple` merged terminal CR handling with newline completion and used
  shared quote classification after one bounds check. With the DFA forced,
  quoted row throughput changed by −6.3%, +2.9% and +2.0% at 1, 4 and
  12 workers. Clean input lost 6.2% at four workers and multiline lost
  5.6% at twelve.
* `hit` skipped the scalar recheck after a confirmed SIMD hit in
  `parse_field`. Clean rows gained 7.2%, 5.7% and 9.5% with the DFA
  forced. Quoted rows lost 3.0% at one worker and multiline lost 2.3%
  at twelve.

Neither change improved every workload. The protected loop, its
fingerprint and the scalar tail check remain unchanged.
