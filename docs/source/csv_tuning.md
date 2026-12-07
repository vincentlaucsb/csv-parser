@page csv_tuning CSV Tuning

# CSV Tuning

`csv_tuning` compares chunk sizes, speculative parser worker counts, and
bound-read prefetch for your machine and dataset.

It is useful when:

- your CSV files are large enough that parser throughput matters
- you want to compare 2, 4, 8, or automatic worker counts
- you want to see whether smaller or larger chunks help a specific workload
- you want speculative parsing diagnostics such as chunk count and repairs

## What It Measures

`csv_tuning` repeatedly parses one input file with a matrix of:

- chunk sizes
- requested speculative parser worker counts
- optional read-ahead settings
- optional repeated passes

The output is CSV so it can be pasted into a spreadsheet, plotted, or compared
between machines.

Example output columns include:

- `chunk_bytes`
- `requested_threads`
- `parser_threads`
- `seconds`
- `MiB_per_s`
- `rows`
- `columns`
- speculative diagnostics such as `spec_chunks`, `ambiguous`, and `repairs`
- `workflow` and `read_ahead` at the end of each result row

## Usage

```sh
csv_tuning large.csv
```

Useful options:

```sh
csv_tuning large.csv --chunks 4M,8M,10M,16M --threads 1,2,4,8,0 --passes 3
csv_tuning large.csv --workflow bound --read-ahead both --chunks 8M,16M --threads 2,4,8 --passes 3
csv_tuning large.csv --workflow bound --no-speculative --threads 1
```

`--chunks` specifies total input budgets for the reader. The tuner supplies
each size explicitly, including the sizes in its built-in sweep.
`--threads 0` means "choose automatically", matching
`CSVFormat::speculative_parallel_threads(0)`.

`--workflow chunk` is the default. It drains ordinary `CSVRow` batches using
`read_chunk()`, with up to `--batch-rows` rows in each batch. `--workflow bound`
reads one record at a time and binds the first physical column to a
`std::string`. Both workflows report the reader's consumed row count and
inferred column count. Compare timings within a workflow since they produce
different outputs.

`--read-ahead on` and `--read-ahead off` configure
`CSVFormat::read_ahead(bool)`. `--read-ahead both` measures off and then on
for each configuration on every pass. With the option omitted, the tool uses
the library default of `off`. Both workflows can parse ahead within the
current input window when enabled.
`--no-speculative` disables runtime threading and gives a serial baseline for
either workflow.

## Interpreting Results

For most workloads, start with the defaults:

- 10,000,000 bytes of input per parser worker (40 MB total with four workers)
- speculative parsing enabled for large files
- automatic worker count

Then look for the smallest configuration that reaches near-peak throughput.
Using every hardware thread is not always best for medium-sized files; fewer
workers may reduce scheduling overhead and leave more CPU for downstream ETL
work.

For example, the table shows median seconds over three interleaved MSVC Release
runs on a Windows desktop with a Core i5-12400. The input was `vehicles.csv`
(1,447,955,215 bytes, 426,880 data rows) with a 10,000,000-byte input budget.
Both read-ahead settings use the same persistent coordinator. The chunk case
returns up to 50,000 `CSVRow` objects per call.
The bound case reads the first column into a string.

| Workflow | Parser workers | Read-ahead off | Read-ahead on |
| --- | ---: | ---: | ---: |
| Chunk | 4 | 0.882 s | 1.024 s |
| Chunk | 12 | 0.867 s | 1.296 s |
| Bound | 4 | 0.727 s | 0.800 s |
| Bound | 12 | 0.667 s | 0.944 s |

Read-ahead trades smaller parse batches for overlap with the caller. At 12
workers on this file it produced 3,480 speculative slices, up from 1,738 on
demand. Compare settings with the work your application does between reads.

The library default enables speculative parsing at 50MB when runtime threading
is enabled. You can lower or raise that threshold:

```cpp
csv::CSVFormat format;
format.speculative_parallel_min_bytes(50 * 1024 * 1024)
      .speculative_parallel_threads(4);
```

For tiny CSVs, use `threading(false)` or set a higher threshold. For bulk ETL on
large files, lower thresholds and explicit worker counts may be worth testing.
