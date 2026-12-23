@page reading_apis Choosing a CSV read API

Start with what you need to keep after each read. If you already know the
columns, both local variables and a struct let the parser skip materializing
unselected fields. A `CSVRow` keeps all decoded fields together and lets you
decide which ones to use after reading the row.

| What you want to do | Start with | Example |
| --- | --- | --- |
| Compute a running total | [Bound local variables](@ref bound_column_reads) | Bind price and quantity once, then multiply them in the loop. |
| Hand a trade to another function | [A mapped struct](@ref typed_record_reads) | Reuse a `Trade` and pass it to `process(trade)`. |
| Inspect decoded fields during a callback | [CSVRowView](@ref row_callbacks) | Find a matching record and copy one field before returning. |
| Inspect arbitrary columns or save complete rows | [CSVRow](@ref row_iterators) | Scan each field and save a copy of any row that needs review. |

Both a struct and separate variables can live on the stack. Choose the form
that makes your code easier to use. On the numeric workloads below, the two
were within 2.4% of each other by paired median throughput.

## How long do you need the text?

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

@section row_callbacks Borrowed row callbacks

Call `CSVReader::for_each_row` on an open reader. Use the usual
constructor or `CSVReader::try_open` for a file or stream. The example
saves the first name matching ID 2.

\snippet tests/test_row_callback.cpp row callback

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

Immediate processing can still save work compared with owning each row.
For example, in a beta benchmark on five million quoted rows with twelve
workers, stopping every 100 rows and immediately resuming reached
1,030 MB/s. Owning rows reached 951 MB/s and uninterrupted `void` callbacks
reached 1,360 MB/s. These desktop results include full decoded profiling.
Measure your own stop interval and worker count on representative data.

The comparisons below measure the original three read APIs.

## Reading numbers and mixed fields

The first workload sums one integer ID. The second reads a note as a view,
quantity as an integer and amount as a double. It sums note lengths,
quantities and the products of quantity and amount. Selecting just the ID
gave the largest advantage to bound variables and the struct.

@htmlonly
<a href="reader-numeric.svg"><img src="reader-numeric.svg" style="width:100%;max-width:920px;height:auto" alt="At 12 workers, summing IDs reached 1,316.6 MB/s with locals, 1,293.5 with a struct and 787.7 with CSVRow. Both typed APIs also led on mixed fields."></a>
@endhtmlonly

## Reading text as views

The three text columns are city, category and note. The six-column case adds
state, quantity and amount, all read as text. The consumer sums the lengths
and first bytes of the selected fields. When it could use views, both typed
APIs beat `CSVRow` in every paired round.

@htmlonly
<a href="reader-views.svg"><img src="reader-views.svg" style="width:100%;max-width:920px;height:auto" alt="With six views and 12 workers, locals reached 852.0 MB/s, the struct 834.6 and CSVRow 663.5. Both typed APIs led at every worker count."></a>
@endhtmlonly

## Copying text into strings

Here each API fills three or six reusable `std::string` objects before
performing the same checks. Even the `CSVRow` consumer copies each selected
field into a separate string.

@htmlonly
<a href="reader-strings.svg"><img src="reader-strings.svg" style="width:100%;max-width:920px;height:auto" alt="Typed reads led with one worker. CSVRow led with four and twelve workers, reaching 560.0 MB/s for six strings at twelve workers versus 409.6 for locals and 399.8 for the struct."></a>
@endhtmlonly

**For several owning strings and parallel parsing, try CSVRow.** At 12
workers, copying six strings reached 560 MB/s with `CSVRow`, 410 MB/s with
locals and 400 MB/s with a struct. With six strings, `CSVRow` won all 12
rounds against each typed API at both 4 and 12 workers.
With three strings at 4 workers the lead was smaller and some rounds went
the other way. With one worker, the typed APIs won every round.

Parallel typed reads stage strings in queued records. The packed row path
queues decoded bytes together and lets the consumer reuse its strings.
Separate allocation checks found far fewer allocations on that path with
multiple workers. Field lengths and your allocator can affect this tradeoff.

## How to read the charts

These are warm-cache streaming reads of five million eight-column records
with quoted commas and doubled quotes. One consumer processes each record
and discards it. Measure collection and repeated access separately if
your application saves the rows. Select any chart to enlarge it.

Each bar shows input megabytes divided by median elapsed seconds from file
open through reader teardown. All six API orders ran once per workload and
worker count, with a second set for owning strings. The comparisons above
pair timings within each round. The desktop ran Windows 11 on a Core i5-12400
with an MSVC Release AVX2 build of the packed row implementation.

See [CSV tuning](@ref csv_tuning) for worker settings and the
[benchmark archive](https://github.com/vincentlaucsb/csv-parser/tree/master/benchmarks/internal/reader_api)
for raw timings, output checks and reproduction commands.
