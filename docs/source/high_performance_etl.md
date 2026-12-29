@page high_performance_etl High Performance ETL

# High Performance ETL

This page covers the highest-leverage ETL-oriented APIs in `csv-parser`:

- `csv::CSVReader::read_chunk()`
- `csv::CSVReader::read_row(T&)`, `rows<T>()`, and `bind_columns()`
- `csv::DataFrame`
- `csv::DataFrameExecutor`
- `csv::chunk_parallel_apply()`

The library supports both low-level batch control and a higher-level chunked
parallel helper. Which one you choose mainly depends on whether you need to
mutate a batch before analysis.

For help choosing between local variables, typed records and `CSVRow`,
see [Choosing a CSV read API](@ref reading_apis).

## Reading typed records {#typed_record_reads}

`reader.read_row(trade)` fills an existing record. `reader.rows<Trade>()`
uses the same mapping and can feed any container with an input-iterator
constructor. The [README Quick Start](https://github.com/vincentlaucsb/csv-parser#quick-start)
shows both forms with a `Trade` whose `symbol` is an owning `std::string`.

Without reflection, map the columns explicitly with `csv::record_traits`.
This works in C++11 and later. With C++26 reflection enabled, an explicit
specialization takes precedence over the automatic mapping by member name.

Specialize `csv::record_traits<Trade>` and provide a
`template<class Bind> static void columns(Bind bind)` member. Call `bind`
once with the columns to map. Use `csv::column("price", &Trade::price)` to
select by header or `csv::column(0, &Trade::price)` to select by physical
position. Members omitted from the mapping keep their values in an existing
destination.

The specialization below maps the CSV header `ticker` to the C++ member `symbol`
and selects `quantity` by its zero-based position.

\snippet tests/bound_reads/test_typed_reads.cpp Typed trade declaration

\snippet tests/bound_reads/test_typed_reads.cpp Typed trade column mapping

`rows<Trade>()` is single-pass and requires a default-constructible, copyable
record. Keep the reader alive while using the range or its iterators. Starting
or advancing the range consumes a row from the same cursor used by direct,
explicitly bound, and ordinary reads. In exception-enabled builds the iterator
propagates read and conversion failures to the caller.

To keep all remaining records in order, construct a vector directly from an
open reader. With the `TypedTrade` mapping above, this consumes the reader
from its current position and returns an empty vector at EOF.

\snippet tests/bound_reads/test_typed_reads.cpp Typed vector construction

This explicit conversion requires exceptions and owning mapped text. A failed
read throws and leaves the reader advanced. Use `try_read_chunk` if you need
the successfully converted prefix. For a fresh file reader, the conversion
can estimate initial capacity from complete records in the existing file
preview. The default reader reuses the winning delimiter's statistics.
With an explicit delimiter and header, the reader samples up to 64 KiB
after the header. It also uses this bounded sample for custom quoting or
trimming. The estimate never limits how many records are returned. Streams,
partially consumed readers and files that fit in the preview skip this
initial reservation.

For all columns, the same explicit conversion accepts `csv::CSVRow` as
the element type. These rows own decoded records in shared blocks
and remain valid after the reader is destroyed. Retaining the vector keeps
the decoded data alive while input windows can be reused or unmapped.

\snippet tests/bound_reads/test_typed_reads.cpp CSVRow vector construction

Use `read_chunk` to fill a vector of owning records directly. Pass the same
vector on successive calls to reuse its capacity. Each call replaces its
contents, leaving the last, possibly shorter batch available to process.

```cpp
std::vector<Trade> trades;
while (reader.read_chunk(trades, 4096)) {
    for (const auto& trade : trades) {
        process(trade);
    }
}
```

To collect the rest of the file into one vector, call
`reader.read_chunk(trades, trades.max_size())`. The limit caps the row count.
The vector grows as rows arrive. Each element starts with the record's
defaults and receives the mapped fields. Use `std::string` for mapped text
you want to retain. A mapping containing `csv::string_view` produces
`InvalidArgument` before the first row is consumed.

The checked overload, `reader.try_read_chunk(trades, limit, error)`, works with
exceptions disabled. On a CSV error it returns false and leaves the accepted
prefix in the vector. At ordinary EOF it returns false with an empty vector
and a clear error.

In any build, including builds without exceptions, use the checked overload
with a reader opened successfully for the same `Trade` mapping.

```cpp
csv::CSVError error;
Trade trade{};
while (reader.try_read_row(trade, error)) {
    // Process trade.
}
if (error) {
    std::cerr << error.message() << '\n';
}
```

A false result with a clear error means EOF. EOF and CSV errors preserve the
destination. `rows<Trade>()` and `read_row(trade)` require exceptions to be
enabled. See @ref no_exceptions for checked reader creation.

Members of type `csv::string_view` borrow bytes from the reader. The next
successful direct typed read, including an iterator advance, can invalidate
those views. In `*it++`, the borrowed text refers to the previous record and
stays valid until the following successful direct typed read. Destroying the
reader state also invalidates the views. Use owning strings for records retained
across reads, including records collected in a vector or deque.

## Reading selected columns into variables {#bound_column_reads}

With a reader open on the Quick Start's `trades.csv`, bind two local variables
and calculate the total value of the trades. Only `price` and `quantity` are
selected. Each successful read writes into `unit_price` and `shares`.

\snippet tests/bound_reads/test_bound_reads.cpp Local trade variables

You can also pass members of an existing object as destinations. For the first
physical columns in order, pass destinations directly to `bind_columns()`.
Use `csv::column(index, destination)` for specific zero-based positions.
File and stream bindings follow the reader's speculative parsing settings. Named
and positional reads share its header and delimiter resolution. Named bindings resolve once against the reader's
inferred or explicitly supplied column names. Positional reads skip the
inferred header just as ordinary reads do. Configure `CSVFormat::no_header()`
to read the first record as data. Use `CSVFormat::column_names(...)` to
supply names for named bindings on headerless input.
Bindings and ordinary rows consume the same single-pass cursor.

In explicit-error builds, use `reader.try_bind_columns(error, ...)` and
`reader.try_read_row(binding, error)`. A false read with a clear error means EOF.
A successful read commits staged values in binding argument order. A CSV
conversion or width error preserves every destination. Keep the destinations
alive while reading. A bound string view remains valid until the next successful
read into its binding, or until the binding is replaced or destroyed.

### Matching headers to differently named members {#binding_header_names}

In C++11 and later, `csv::column("ticker", &TypedTrade::symbol)` in the
`record_traits` example above maps a header to a differently named member.
For a single binding, `csv::column("ticker", trade.symbol)` selects the same
header and writes to that object's member.

With C++26 reflection enabled, `bind_record(trade)` matches public direct
members by name. Pass `csv::rename` for each header that differs. In this
example `id` and `symbol` match automatically, and `Unit Price ($)` supplies
`price`. The test uses the checked form with a `csv::CSVError error`.

\snippet tests/bound_reads/test_bound_reads.cpp Reflected trade declaration

\snippet tests/bound_reads/test_bound_reads.cpp Reflected trade header override

## Keyed DataFrames and grouping {#dataframe_keys}

A keyed frame lets you look up or edit a row by an identifier. In an
integer-keyed frame, `employees[12345]` looks up an employee ID and
`employees.at(0)` selects the first row by position.

```cpp
csv::DataFrameOptions options;
options.set_key_column("employee_id")
       .set_duplicate_key_policy(csv::DataFrameOptions::DuplicateKeyPolicy::KEEP_FIRST);
csv::DataFrame<int> employees("employees.csv", options);
if (employees.contains(12345)) {
    employees[12345]["salary"] = "95000";
}
```

The default duplicate-key policy is `OVERWRITE`. Use `KEEP_FIRST` to retain
the first row or `THROW` to report duplicates. To skip rows with missing or
invalid key values, set `options.set_throw_on_missing_key(false)`.

You can also supply a function that derives a key from multiple columns.
Here a two-letter location code and an employee ID together identify a row.

```cpp
csv::CSVReader reader("employees.csv");
csv::DataFrame<std::string> by_location(reader, [](const csv::CSVRow& row) {
    return row["location_code"].get<std::string>() + row["employee_id"].get<std::string>();
});
auto department = by_location["NY12345"]["department"].get<std::string>();
```

`group_by()` returns row positions for each group. Read the current values
through `at()` so edits are included in the totals.

```cpp
for (const auto& group : employees.group_by("department")) {
    double total = 0;
    for (auto index : group.second) {
        total += employees.at(index)["salary"].get<double>();
    }
    std::cout << group.first << ' ' << total << '\n';
}
```

To group by a computed value in C++11, pass a lambda with the frame's row type.

```cpp
auto salary_bands = employees.group_by([](csv::DataFrame<int>::row_type row) {
    return row["salary"].get<double>() < 50000 ? 0 : 1;
});
```

## Two Common ETL Shapes

### 1. Read chunk -> build a batch `DataFrame` -> edit -> analyze

This is the most flexible path.

Use it when you want to:

- keep memory bounded
- apply sparse edits to a batch before analysis
- perform row-wise ETL tasks such as null-ish value coercion
- run `group_by()`, `column()`, or `column_parallel_apply()` on just the rows
  in the current chunk

\snippet tests/data_frame/test_data_frame_etl.cpp High Performance ETL Batch Bridge Example

The example above shows a very common ETL shape:

- read a bounded chunk from an in-memory or file-backed source
- apply sparse overlay edits to normalize selected cells
- normalize null-ish values to empty strings
- schedule work only for the columns that matter
- keep the result in explicit worker-owned state

This pattern works well because `DataFrame` is a short-lived batch bridge:

- `CSVReader` streams rows into a caller-owned `std::vector<CSVRow>`
- `DataFrame` wraps that batch
- sparse overlay edits are applied only where needed
- parallel analysis runs against the edited view
- the batch is discarded before the next chunk

That design avoids many of the lifetime and aliasing problems that show up when
parallelism is layered onto a long-lived mutable table.

### 2. Use `chunk_parallel_apply()` directly

This is the common-case helper when you do not need to mutate each batch before
processing.

`chunk_parallel_apply()`:

- reads from `CSVReader` in bounded chunks
- wraps each chunk in a temporary `DataFrame`
- runs a per-column callback using `DataFrameExecutor`
- can either accumulate results in one explicit state object per column or let
  you manage output storage externally via `DataFrameColumn::index()`
- can target all columns or just a selected subset by column index

This is usually the shortest path for:

- schema inference
- column summaries
- frequency counts
- per-column aggregation passes

This example counts nonempty cells across the whole input. Each column keeps
its own accumulator between batches.

\snippet tests/data_frame/test_data_frame_etl.cpp Chunked Column Summary

## Choosing Between `read_chunk()` and `chunk_parallel_apply()`

Use `read_chunk()` when:

- you need to edit the batch before analysis
- you want to filter or promote only some rows into a `DataFrame`
- you need custom batch-level orchestration

Use `chunk_parallel_apply()` when:

- the chunk can be treated as read-only
- you want the simplest path to chunked parallel column processing
- one state object per column is a natural fit for the workload

## Thread-Safety Notes

`DataFrameExecutor` is designed around batch-scoped `DataFrame` objects, which
keeps the parallel story much cleaner than a long-lived shared table.

Safe patterns:

- reading from the provided `column` view
- reading from explicit references to batch state captured by the caller
- updating only the worker's own per-column state object
- applying sparse-overlay cell edits through `DataFrameRow` / `DataFrameCell`
  when workers are updating row data in place

Unsafe pattern:

- structural mutation during parallel work, such as `erase()`
- relying on conflicting concurrent writes to the same cells unless
  last-write-wins behavior is acceptable

For simple cell updates, the row-local overlay lock is there to make rare
collisions boring rather than catastrophic. For structural changes, stay on the
caller thread.

## Why This Matters

Many ETL workflows fundamentally look like this:

1. read a chunk
2. materialize usable row objects
3. perform a small number of transformations or edits
4. aggregate or emit

`csv-parser` is optimized for exactly that shape. It is not just a parser; it
also provides the batch-bridge and parallel column-processing pieces that would
otherwise need to be hand-rolled on top of a lower-level CSV reader.
