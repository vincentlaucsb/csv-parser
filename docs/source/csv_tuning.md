@page csv_tuning CSV Tuning

# CSV Tuning

`csv_tuning` compares chunk sizes and speculative parser worker counts for
ordinary row batches and bound reads on your machine and dataset.

It is useful when:

- your CSV files are large enough that parser throughput matters
- you want to compare 2, 4, 8, or automatic worker counts
- you want to see whether smaller or larger chunks help a specific workload
- you want speculative parsing diagnostics such as chunk count and repairs

## Threading and input budgets

With threading enabled, a background thread normally feeds the reader while
the caller consumes rows. If the initial preview (up to 500,000 bytes) holds
the entire input and only one parser worker is selected, ordinary and bound
reads run on the caller. A stream must signal EOF during the preview read to
qualify. The reader still decodes records on demand, so opening a small file
doesn't force all its records into memory as rows.

On large files and streams, the parser also uses a pool of workers. The default
threshold is 50 MiB. For streams of unknown size, parallel parsing can begin
after that many bytes have been read.

To choose a worker count, threshold, or total input budget for a reader:

```cpp
csv::CSVFormat format;
format.speculative_parallel_threads(4)
      .speculative_parallel_min_bytes(64 * 1024 * 1024)
      .chunk_size(32 * 1024 * 1024);
csv::CSVReader reader("large.csv", format);
```

Without an explicit `chunk_size()`, the reader allows up to 10,000,000
input bytes per parser worker, subject to the supported maximum. Ordinary
`CSVRow` reads normally request half that amount to leave space for decoded
records. Files that fit in the full budget can be read in one window.
If a record needs more room, the reader retries with the full budget.
Bound reads can use the full input budget from the start.

The example fixes the total at 32 MiB. A record can span workers but must fit
in the total window. Row metadata, decoded values and any rows retained by the
caller also contribute to peak memory. Use `reader.parse_worker_count()` to
inspect the worker count and
`reader.speculative_diagnostics()` for chunk and repair counters.

To read synchronously on the caller's thread, disable threading for that reader:

```cpp
csv::CSVFormat format;
format.threading(false);
csv::CSVReader reader("small.csv", format);
```

To disable threading for the whole build, configure CMake with
`-DCSV_ENABLE_THREADS=OFF`. For a standalone header build, define
`CSV_ENABLE_THREADS=0` consistently in every translation unit before including
any csv-parser header. CMake disables threading automatically if it cannot
find a thread library.

## What It Measures

`csv_tuning` repeatedly parses one input file with a matrix of:

- chunk sizes
- requested speculative parser worker counts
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
- `workflow` identifies the read API used in each run

## Usage

```sh
csv_tuning large.csv
```

Useful options:

```sh
csv_tuning large.csv --chunks 4M,8M,10M,16M --threads 1,2,4,8,0 --passes 3
csv_tuning large.csv --workflow bound --chunks 8M,16M --threads 2,4,8 --passes 3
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

`--no-speculative` disables runtime threading and gives a serial baseline for
either workflow.

## Interpreting Results

Start with the defaults, then look for the smallest configuration that reaches near-peak throughput.
Using every hardware thread is not always best for medium-sized files; fewer
workers may reduce scheduling overhead and leave more CPU for downstream ETL
work.

For small inputs, `threading(false)` keeps all reads on the caller. Raising
the threshold only affects speculative parsing. For bulk ETL on large files,
lower thresholds and explicit worker counts may be worth testing.
