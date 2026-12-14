# Vector capacity with inferred and explicit formats

The [Windows desktop study](desktop.md) compares the two estimators,
checks the parallel results and measures direct collection against rust-csv.

Both `std::vector<Trade>(reader)` and `std::vector<csv::CSVRow>(reader)` reuse
the winning delimiter's scan with the default `CSVFormat::guess_csv()`.
This removes a second pass over the preview. Opening the reader still pays
for delimiter and header inference.

[Individual times, capacity probes and checksums](results/vector_capacity.json)
cover both formats. The [earlier study](vector_collection.md) measured only
an explicit delimiter and header.

## What changed

[Delimiter scoring](../../../include/internal/parser/guessing.cpp) already
visits each logical record for every candidate delimiter. The scanner saves
the complete byte prefix and the number of nonempty records before scoring
the unterminated tail. The winning sample includes all nonempty widths so
variable-width rows still contribute. Header handling subtracts nonempty
preamble and header records. The driver's byte offset accounts for the BOM
and all consumed header bytes, including blank lines.

If the caller supplies both the delimiter and header, the reader usually
skips guessing. The [capacity estimate](../../../include/internal/parser/driver.cpp)
then scans at most 64 KiB of the remaining preview. Custom quote and trim
settings also use this fallback because they can change record boundaries.
Setting just the delimiter can still trigger header inference.

For at least 64 complete nonempty data records, the calculation is

```cpp
const size_t mean = sample.bytes / sample.rows;
const size_t hint = remaining_bytes / (std::max)(sizeof(Record), mean);
```

Integer division rounds down the mean. The denominator limits the requested
allocation to the remaining file size in bytes. A short sample can still
overestimate or underestimate. The vector grows as needed. Streams, readers
that have consumed data and files that fit in the preview skip the initial
reservation. The default preview limit is 500,000 bytes.

## Cost of the estimate

On the 25,000-row fixture, the file has 2,077,577 bytes, including a 50-byte
header. Each Trade is 48 bytes. The two samples give different estimates.

| Format | Complete data bytes | Rows sampled | Mean used | Slots before | Slots after | Before (ms) | After (ms) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Guessed | 499,870 | 6,151 | 81 | 25,648 | 25,648 | 0.542 | <0.001 |
| Explicit | 65,487 | 827 | 79 | 25,648 | 26,297 | 0.756 | 0.072 |

This probe times only `record_capacity_hint(sizeof(Trade))` on a warm,
single-worker file reader after consuming the header. Each value is the
median of 11 batch means, with 32 calls per batch after one warmup call.
The two baseline calls do the same work. Their different timings illustrate
the noise on the VM. The timings exclude guessing, allocation and collection.

On the 4,000-row file both builds returned zero for both formats. At
25 million rows the guessed hint stayed at 26,991,191. The shorter explicit
sample raised it to 27,674,512, about 31 MiB of additional requested Trade
storage. That is a capacity difference. Actual resident memory depends on
the allocator and pages touched.

## End-to-end results

### Paired checks

The clearest improvement was on the 25,000-row, one-worker Trade case.
With guessing, the new direct vector finished faster in 10 of 12 pairs.
With an explicit format it finished faster in 11. The chunk control also
moved, even for the explicit format where it performs no estimation.
Treat the percentages as observations from this VM.

| Rows | Workers | Format | Method | Before (ms) | After (ms) | Paired throughput | Faster pairs |
| ---: | ---: | --- | --- | ---: | ---: | ---: | ---: |
| 25,000 | 1 | Guessed | Vector | 13.09 | 11.47 | +14.8% | 10/12 |
| 25,000 | 1 | Guessed | Chunk | 12.51 | 12.06 | +4.0% | 7/12 |
| 25,000 | 1 | Explicit | Vector | 10.48 | 8.99 | +14.1% | 11/12 |
| 25,000 | 1 | Explicit | Chunk | 9.78 | 9.25 | +7.1% | 9/12 |
| 250,000 | 4 | Guessed | Vector | 88.64 | 77.03 | +20.8% | 6/8 |
| 250,000 | 4 | Explicit | Vector | 74.98 | 70.07 | +7.5% | 5/8 |
| 250,000 | 12 | Guessed | Vector | 76.82 | 71.55 | +7.2% | 6/8 |
| 250,000 | 12 | Explicit | Vector | 67.52 | 77.59 | -8.2% | 3/8 |
| 1,000,000 | 1 | Explicit | Vector | 373.11 | 408.15 | -0.2% | 3/6 |
| 1,000,000 | 4 | Explicit | Vector | 322.53 | 331.28 | -3.6% | 2/6 |

Each pair runs both builds in separate processes on the same input.
The before and after columns show the median of each build's process
medians. Paired throughput is the median of `before / after - 1` computed
within each pair. The last column counts pairs where the new build was
faster. We ran the following subsets of the main filter.

| Rows | Pairs | Repetitions per case per process | Cases |
| ---: | ---: | ---: | --- |
| 25,000 | 12 | 7 | Trade chunk and vector, both formats, 1 worker |
| 250,000 | 8 | 5 | Trade vector, both formats, 4 and 12 workers |
| 1,000,000 | 6 | 3 | Trade vector, explicit format, 1 and 4 workers |

The parallel results were mixed. The main sweep showed a drop for
250,000 Trades at four workers in both formats. In the paired check, the
new build finished faster in six of eight guessed pairs and five of eight
explicit pairs. With 12 workers and explicit settings, the paired median
throughput was 8.2% lower. That case merits a rerun on a machine with at
least 12 hardware threads. The one-million-row explicit slowdown in the
main sweep was smaller in the paired check. Median paired throughput
changed by −0.2% with one worker and −3.6% with four. The results leave
some uncertainty about parallel performance on the desktop.

### Main sweep

Each cell shows the old and new median wall times in milliseconds for
direct construction, before any paired follow-up. The archive includes
the corresponding chunk controls. Compare times within a column. Trade
owns three decoded values, while CSVRow retains all eight fields for
later access.

| Rows | Workers | Trade guessed | Trade explicit | CSVRow guessed | CSVRow explicit |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 4,000 | 1 | 2.19 → 2.17 | 1.14 → 1.11 | 2.80 → 2.57 | 1.58 → 1.52 |
| 4,000 | 4 | 2.94 → 2.62 | 1.41 → 1.38 | 4.32 → 3.69 | 2.77 → 2.55 |
| 4,000 | 12 | 2.77 → 2.48 | 1.55 → 1.46 | 3.69 → 3.66 | 2.56 → 2.51 |
| 25,000 | 1 | 9.54 → 7.62 | 6.09 → 6.03 | 10.75 → 9.94 | 10.69 → 8.55 |
| 25,000 | 4 | 10.62 → 9.83 | 8.80 → 8.66 | 19.48 → 18.20 | 18.47 → 15.37 |
| 25,000 | 12 | 11.64 → 11.27 | 8.11 → 7.71 | 23.35 → 16.42 | 22.13 → 15.57 |
| 250,000 | 1 | 76.66 → 57.42 | 69.88 → 54.84 | 93.97 → 76.24 | 101.96 → 74.22 |
| 250,000 | 4 | 55.86 → 63.96 | 54.75 → 79.44 | 58.40 → 74.47 | 51.03 → 61.65 |
| 250,000 | 12 | 58.15 → 61.36 | 55.53 → 68.48 | 67.76 → 58.76 | 65.69 → 74.00 |
| 1,000,000 | 1 | 301.71 → 301.95 | 227.53 → 313.10 | 326.29 → 373.37 | 368.49 → 398.46 |
| 1,000,000 | 4 | 248.89 → 258.69 | 255.37 → 277.25 | 277.29 → 283.02 | 275.76 → 278.21 |
| 1,000,000 | 12 | 264.71 → 237.75 | 278.16 → 233.91 | 199.68 → 196.87 | 217.75 → 178.56 |

The 4,000-row file fits in the preview. Neither version reserves from a
sample on that file. Timing differences there illustrate process variation
and any change in guesser bookkeeping. The 25,000-row file also used zero
speculative chunks at every worker setting. Additional workers can add
coordination costs even on a file too small to split.

## How to reproduce

Use the [internal benchmark build](README.md#reproduce-the-comparison) and
the [fixture generator](vector_collection.md#reproduce-the-timings). To
measure the previous version, use the same benchmark sources with the
library and headers from [bbde0b4](https://github.com/vincentlaucsb/csv-parser/commit/bbde0b4abbcb6d1c967a361cf7f7bcbe1a9798fc).
The following PowerShell filter selects all 24 cases per file.

```powershell
$filter = '^BM_csv_parser_collect_(trade|csvrow)_(chunk|vector)(_guess)?_8col/(1|4|12)/real_time$'
& $exe "--benchmark_filter=$filter" --benchmark_min_time=1x $file | Out-Null
if ($LASTEXITCODE -ne 0) { throw "Warmup failed" }
& $exe "--benchmark_filter=$filter" --benchmark_min_time=1x "--benchmark_repetitions=$reps" `
    --benchmark_enable_random_interleaving=true --benchmark_display_aggregates_only=true `
    --benchmark_out_format=json "--benchmark_out=$output" $file
if ($LASTEXITCODE -ne 0) { throw "Benchmark failed" }
```

- Linux, Intel Xeon Platinum 8573C, 9 vCPUs, GCC 14.2, libstdc++, C++20,
  `-O3 -DNDEBUG -mavx2`, bundled fast_float and Google Benchmark 1.8.5.
  Twelve workers oversubscribe the VM.
- Use standard-width quoted eight-column inputs. Set `$file` to the input
  and `$output` to a unique JSON path per run. Set `$reps` to 11 for
  4,000 and 25,000 records, 7 for 250,000 and 5 for one million.
- For each file, run the baseline, candidate, candidate and baseline.
  Warm up separately before each process. Pool individual wall times
  by case and build for the main sweep. The focused reruns use fresh
  process pairs and alternate which build goes first.
- Time opening, format inference where enabled, collection and reader
  teardown. Exclude output destruction and verification. No case receives
  a row count. The chunk control calls `read_chunk` once on an empty vector.
  Both formats throw on width errors and allow speculation from zero bytes.
- Outside timing, compare the ordered checksums with the iterator reference.
  At every size and worker setting, both formats and both paths agreed on
  the three Trade values. The CSVRow paths also agreed on all eight fields.
