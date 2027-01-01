# CSV read APIs and tuning {#csv_tuning}

Start with a [range-based `for`](@ref row_iterators) and the defaults.
Before you reach for the thread count, look at which fields you're
keeping. A program that sums one column has a different job from one
that saves every string.

## Choose a read API {#reading_apis}

| What you need | Start with |
| --- | --- |
| The whole row, or a schema you haven't seen before | Iterate over csv::CSVReader. Copy any csv::CSVRow you want to keep. |
| Decoded fields just long enough to inspect them | Visit a [borrowed row](@ref row_callbacks) with `for_each_row()`. |
| A few known columns | [Bind local variables](@ref bound_column_reads) once. |
| A record you can pass to a function | Use `reader.rows<Trade>()` with a [mapped struct](@ref customizing_reflection). |
| Several records at once | [Read batches](@ref row_batches) or [collect the rest](@ref collect_rows) in a vector. |

Both bindings and mapped structs let the parser skip building values
for columns you don't use. Both can live on the stack. Pick whichever
fits your code. On the [numeric workloads below](@ref read_comparisons),
the two were within 2.4% of each other by paired median throughput.

### How long do you need the text?

- **Only during this iteration.** Use `csv::string_view` in a binding or
  struct, or call `row[i].get_sv()`. Copying a view does not extend its lifetime.
  A bound view expires on the next successful read into that binding or when
  the binding is replaced or destroyed. A struct's views can expire on the
  next successful direct typed read or when the reader is destroyed.
- **As part of a complete row.** Save a copy of the `CSVRow`. It shares
  ownership of the decoded storage and survives reader destruction. Keep the
  saved row alive while using views into it. Retaining one row can keep its
  entire storage block alive.
- **Independently of the row.** Use `std::string` for the fields you need.
  If you reuse a destination, save its contents before the next read overwrites it.

## Bind selected columns {#bound_column_reads}

Here's the same trade total as in the quick start, this time reading
only `price` and `quantity`. Bind them once on an open reader. A successful
read updates `unit_price` and `shares` even if the file lists them in
the opposite order.

\snippet{trimleft} tests/bound_reads/test_bound_reads.cpp Local trade variables

[Replay a bound read](trace.html) to see why the comma in `"Fig, red"`
stays in one field. Switch between two native recordings to compare
scalar and SIMD scanning. Step through **Pause** and **Reuse** to see
how two rows share one block. Open **Summary** to find where the SIMD
scanner hands a field back to the state machine.

You can bind members of an existing object too. For instance,
`csv::column("ticker", trade.symbol)` reads `ticker` into `trade.symbol`.
To select the first few columns in order, pass destinations directly to
`bind_columns()`. Use `csv::column(index, destination)` for specific
zero-based positions.

Files and streams use the reader's resolved delimiter and header. Named
bindings look up the column names once. Positional reads skip the inferred
header too. For headerless files, use `CSVFormat::no_header()` to keep the
first record or `CSVFormat::column_names(...)` to supply your own names.

Keep the destinations alive while reading. A successful read assigns
values in binding order. A conversion or width error leaves every
destination unchanged. In either exception mode, you can use
`reader.try_bind_columns(error, ...)` and `reader.try_read_row(binding, error)`.
Check `error` after binding and after the loop. A false read with a clear
error means EOF.

## Borrowed row callbacks {#row_callbacks}

Looking for one record? This example takes a path or stream named
`source` with the columns `id,name`. It copies the first name with ID 2
and stops. The enclosing function returns a `csv::CSVError`.

\snippet{trimleft} tests/test_row_callback.cpp row callback

The callback receives decoded text in input order on the calling thread.
`row[i]` requires `i < row.size()`. Use `row.try_field(i, error)` or
`row.try_field("name", error)` for checked access. `row.try_get(i, out)`
returns false if the index is missing or conversion fails. Copy any text
you want to keep. Copies of the view still expire when the callback returns.

The callback must return exactly one of these types.

| Return type | Continue | Finish |
|---|---|---|
| `void` | Every accepted row | End of input |
| `bool` | `true` | `false` stops successfully |
| `CSVError` | Empty error | Populated error stops and propagates |

Traversal returns an empty `CSVError` at EOF or after a successful stop.
Check the result in both compiler exception modes. A callback exception
propagates unchanged. Errors and exceptions are terminal for the reader.
Do not read from, move or destroy the same reader inside a callback.

The delivered row counts toward `n_rows()` even when it stops traversal.
After a successful stop, call `for_each_row` again, read a row or chunk,
or use a column binding. All start with the next unread record. Pending
rows from earlier lookahead or reads are visited first.

`CSVFormat::threading(false)` selects synchronous parsing. With multiple
parser workers the callback sees only validated rows, in source order.
A stream may have been read ahead when traversal stops. Continue through
the same reader so buffered bytes remain available on non-seekable input.

### Choosing a callback return type

Use `void` when every row should be visited. It allows the serial reader
to process a whole window with the SIMD block parser on eligible input.
Parallel file reads can prefetch one more window during delivery.

A `bool` or `CSVError` callback can stop at any row. Even if it always
continues, serial parsing checks one record at a time, and parallel reads
request windows on demand. Parallel workers can still scan whole blocks.
A stop waits for work already in flight. The reader can retain a window
and decoded batches until you resume or destroy it. Switching to ordinary
or typed reads can require parsing the unread part of that window again.

Stopping and resuming can still save work over building an owning
row every time. Try your own stop interval and worker count. The
[callback benchmarks](https://github.com/vincentlaucsb/csv-parser/tree/master/benchmarks/internal/row_callback/traversal)
include a full scan and a stop every 100 rows.

## Read batches or collect the file {#row_batches}

If you're writing to a database in batches, reuse the same vector.
`read_chunk` replaces its contents on every call and delivers the final
partial batch too. With the [TypedTrade mapping](@ref typed_record_reads)
and your own `insert_batch` function, the loop looks like this.

```cpp
std::vector<TypedTrade> trades;
while (reader.read_chunk(trades, 4096)) {
    insert_batch(trades);
}
```

The limit counts rows. The parser's [input budget](@ref input_budgets)
counts bytes. Changing one leaves the other alone. Use `std::vector<csv::CSVRow>`
instead if you need every column, or [wrap each batch in a DataFrame](@ref high_performance_etl)
to edit it before you write it out.

Each mapped record starts with its defaults. Use `std::string` for text.
A mapped `csv::string_view` gives `InvalidArgument` before the first read.
`try_read_chunk(trades, limit, error)` works in both exception modes.
A CSV error returns false and leaves the accepted prefix in the vector.
Ordinary EOF returns false with an empty vector and a clear error.

### When everything fits in memory

[Direct vector construction](@ref collect_rows) consumes the remaining
records in order and returns an empty vector at EOF. It requires exceptions.
Mapped records must be default-constructible and movable or copyable.
A failed read throws and leaves the reader advanced. Use `try_read_chunk`
if you need the successfully converted prefix.

For a fresh file, the vector can reserve space based on complete records
in the initial preview. Automatic detection reuses the sample for the
winning delimiter. With an explicit delimiter and header, custom quoting
or trimming, the reader samples up to 64 KiB after the header. The
estimate never caps the result. Streams, partially consumed readers and
files that fit in the preview skip this initial reservation.

## Compare read performance {#read_comparisons}

These charts compare a loop over `CSVRow` with bound locals and a reused
struct. All three read the same five million eight-column records with
quoted commas and doubled quotes. Each consumer processes one record at
a time and discards it. Measure collection separately if you keep the rows.
Select a chart to enlarge it.

### Numbers and mixed fields

Only need an integer ID? That's where selecting columns helped most.
The mixed case reads a note as a view, quantity as an integer and amount
as a double. It sums note lengths, quantities and the products of
quantity and amount.

@htmlonly
<a href="reader-numeric.svg"><img src="reader-numeric.svg" style="width:100%;max-width:920px;height:auto" alt="At 12 workers, summing IDs reached 1,316.6 MB/s with locals, 1,293.5 with a struct and 787.7 with CSVRow. Both typed APIs also led on mixed fields."></a>
@endhtmlonly

### String views

The three text columns are city, category and note. The six-column
case adds state, quantity and amount, all read as text. The consumer
sums the lengths and first bytes of the selected fields.

@htmlonly
<a href="reader-views.svg"><img src="reader-views.svg" style="width:100%;max-width:920px;height:auto" alt="With six views and 12 workers, locals reached 852.0 MB/s, the struct 834.6 and CSVRow 663.5. Both typed APIs led at every worker count."></a>
@endhtmlonly

### Owning strings

**Copying several strings with multiple parser workers? Try `CSVRow`.**
Each API fills three or six reusable `std::string` objects before
performing the same checks.

@htmlonly
<a href="reader-strings.svg"><img src="reader-strings.svg" style="width:100%;max-width:920px;height:auto" alt="Typed reads led with one worker. CSVRow led with four and twelve workers, reaching 560.0 MB/s for six strings at twelve workers versus 409.6 for locals and 399.8 for the struct."></a>
@endhtmlonly

Parallel typed reads stage strings in queued records. The row path
queues decoded bytes together and lets the consumer reuse its strings.
Separate allocation checks found far fewer allocations on that path
with multiple workers. Field lengths and your allocator can change
the result. With three strings and four workers, some rounds went the
other way.

### How we measured

Each bar shows input megabytes divided by median elapsed seconds from
file open through reader teardown, with a warm cache. All six API
orders ran once per workload and worker count, with a second set for
owning strings. The comparisons pair timings within each round. The
desktop ran Windows 11 on a Core i5-12400 with an MSVC Release AVX2
build. See the [benchmark archive](https://github.com/vincentlaucsb/csv-parser/tree/master/benchmarks/internal/reader_api)
for raw timings, output checks and reproduction commands.

## Threading and input budgets {#input_budgets}

With threading enabled, a background thread normally feeds the reader while
the caller consumes rows. If the initial preview (up to 500,000 bytes) holds
the entire input and only one parser worker is selected, ordinary and bound
reads run on the caller. A stream must signal EOF during the preview read to
qualify. The reader still decodes records on demand, so opening a small file
doesn't force all its records into memory as rows.

On large files and streams, the parser also uses a pool of workers. The default
threshold is 50 MiB. For streams of unknown size, parallel parsing can begin
after that many bytes have been read.

Here the reader can use four parser workers on files of at least
64 MiB, with a total input budget of 32 MiB.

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

Passing `chunk_size(10000000)` explicitly fixes the total at 10,000,000
bytes even with four workers. A record can span workers but must fit in
the total window. Row metadata, decoded values and any rows you retain
also contribute to peak memory. Use `reader.parse_worker_count()` to
inspect the worker count and `reader.speculative_diagnostics()` for
chunk and repair counters.

To keep all parsing on the calling thread, disable threading for that reader.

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

## Try the csv_tuning program {#tuning_program}

Run `csv_tuning` on a file you actually use. Build the program from
a source checkout with exceptions enabled.

```sh
cmake -S . -B build/tuner -DCSV_DEVELOPER=ON -DCSV_BUILD_TESTS=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build build/tuner --config Release --target csv_tuning
```

You'll find it in `build/tuner/programs` or its `Release` subdirectory.
With that directory on your path, run the built-in sweep or pick your
own combinations.

```sh
csv_tuning large.csv
csv_tuning large.csv --chunks 4M,8M,10M,16M --threads 1,2,4,8,0 --passes 3
csv_tuning large.csv --workflow bound --chunks 8M,16M --threads 2,4,8 --passes 3
csv_tuning large.csv --workflow bound --no-speculative --threads 1
```

- `--workflow chunk` (the default) drains `CSVRow` batches with `read_chunk()`.
  `--batch-rows` sets the batch limit, initially 50,000.
- `--workflow bound` binds the first physical column to a `std::string`
  and reads one record at a time. Compare times within each workflow
  because they do different work.
- `--chunks` sets total input budgets. The tuner sets them explicitly,
  even in the built-in sweep. `8M` means 8 MiB.
- `--threads 0` asks the parser to pick the worker count. The tuner
  lowers the parallel threshold to one byte, so even small files can
  exercise the worker pool. Use `--no-speculative` to disable threading
  entirely for a serial baseline.

### Read the results

The first line lists the file and run settings. Skip it when importing
the CSV table that follows. Check `rows`, `columns` and `workflow` before
comparing `seconds` or `MiB_per_s`. Compare `requested_threads` with
`parser_threads` and check `spec_chunks` to see whether any windows
actually split. `ambiguous` and `repairs` tell you how often workers had
to resolve uncertain record boundaries.

Start with the smallest `chunk_bytes` and worker count that come close
to peak throughput. Run your whole job with those settings. You may
want to leave a few cores free for whatever comes after parsing.
